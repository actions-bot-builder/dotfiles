#include "imagediffview.h"

#include <common-qt/button_group.h>
#include <common-qt/path_utils.h>
#include <common-qt/small_button.h>
#include <common-qt/theme.h>
#include <common-qt/ui.h>

#include <QBuffer>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QSlider>
#include <QVBoxLayout>

namespace {

struct DecodedImage {
  QImage image;
  QString error;
};

QString tooLargeMessage(const QSize &size) {
  return QStringLiteral("Image is too large to preview (%1×%2; maximum %3×%3 and %4 megapixels).")
      .arg(size.width())
      .arg(size.height())
      .arg(ImageDiffView::kMaxImageDimension)
      .arg(ImageDiffView::kMaxImagePixels / 1000000);
}

bool exceedsLimits(const QSize &size) {
  return size.width() > ImageDiffView::kMaxImageDimension ||
         size.height() > ImageDiffView::kMaxImageDimension ||
         static_cast<qint64>(size.width()) * size.height() > ImageDiffView::kMaxImagePixels;
}

DecodedImage decodeImageBytes(const QByteArray &data, const QString &filePath) {
  if (data.isEmpty()) {
    return {};
  }
  QBuffer buffer;
  buffer.setData(data);
  if (!buffer.open(QIODevice::ReadOnly)) {
    return {{}, QStringLiteral("Could not open image data for decoding.")};
  }
  QImageReader reader(&buffer);
  // Always go through QImageReader so EXIF-rotated JPEGs are oriented the
  // same way as the rest of the image pipeline.
  reader.setAutoTransform(true);
  const QString ext = QFileInfo(filePath).suffix().toLower();
  if (ext == QLatin1String("svg") || ext == QLatin1String("svgz")) {
    reader.setFormat("svg");
  }
  // Reject oversized headers before decode allocates their pixel buffers.
  const QSize declaredSize = reader.size();
  if (declaredSize.isValid() && exceedsLimits(declaredSize)) {
    return {{}, tooLargeMessage(declaredSize)};
  }
  QImage image = reader.read();
  if (image.isNull()) {
    const QString reason = reader.errorString().trimmed();
    return {{}, reason.isEmpty() ? QStringLiteral("Could not decode image.")
                                 : QStringLiteral("Could not decode image: %1").arg(reason)};
  }
  if (exceedsLimits(image.size())) {
    return {{}, tooLargeMessage(image.size())};
  }
  return {image, {}};
}

void computeDifferenceImages(const QImage &oldImage, const QImage &newImage,
                             QImage *diffImage, int *diffPixelCount) {
  *diffImage = QImage();
  *diffPixelCount = 0;
  if (oldImage.isNull() || newImage.isNull()) {
    return;
  }
  const int w = qMax(oldImage.width(), newImage.width());
  const int h = qMax(oldImage.height(), newImage.height());
  if (static_cast<qint64>(w) * h > ImageDiffView::kMaxImagePixels) {
    return;
  }
  const QImage oldConv = oldImage.format() == QImage::Format_ARGB32_Premultiplied
                             ? oldImage
                             : oldImage.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  const QImage newConv = newImage.format() == QImage::Format_ARGB32_Premultiplied
                             ? newImage
                             : newImage.convertToFormat(QImage::Format_ARGB32_Premultiplied);

  QImage diff(w, h, QImage::Format_ARGB32_Premultiplied);
  diff.fill(Qt::black);
  QPainter p(&diff);
  p.drawImage(0, 0, oldConv);
  p.setCompositionMode(QPainter::CompositionMode_Difference);
  p.drawImage(0, 0, newConv);
  p.end();

  int diffCount = 0;
  for (int y = 0; y < h; ++y) {
    auto *line = reinterpret_cast<QRgb *>(diff.scanLine(y));
    for (int x = 0; x < w; ++x) {
      const QRgb pixel = line[x];
      const int r = qRed(pixel);
      const int g = qGreen(pixel);
      const int b = qBlue(pixel);
      if (r > 0 || g > 0 || b > 0) {
        ++diffCount;
        const int nr = qMin(255, r * 3 + 60);
        const int ng = qMin(255, g * 3 + 60);
        const int nb = qMin(255, b * 3 + 60);
        line[x] = qRgba(nr, ng, nb, 255);
      } else {
        line[x] = qRgba(30, 30, 30, 255);
      }
    }
  }
  *diffImage = diff;
  *diffPixelCount = diffCount;
}

void drawCheckerPattern(QPainter &painter, const QRect &rect) {
  static const QPixmap checker = []() {
    QPixmap pm(16, 16);
    QPainter p(&pm);
    p.fillRect(0, 0, 8, 8, QColor(36, 36, 40));
    p.fillRect(8, 0, 8, 8, QColor(50, 50, 56));
    p.fillRect(0, 8, 8, 8, QColor(50, 50, 56));
    p.fillRect(8, 8, 8, 8, QColor(36, 36, 40));
    p.end();
    return pm;
  }();
  painter.drawTiledPixmap(rect, checker);
}

} // namespace

class ImageDiffCanvas final : public QWidget {
public:
  explicit ImageDiffCanvas(QWidget *parent = nullptr) : QWidget(parent) {
    setObjectName(QStringLiteral("imageDiffCanvas"));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setCursor(Qt::PointingHandCursor);
  }

  void setData(const QImage &oldImg, const QImage &newImg, const QImage &diffImg,
               ImageDiffView::Mode mode, int opacity, const QString &oldLbl,
               const QString &newLbl) {
    m_oldImage = oldImg;
    m_newImage = newImg;
    m_diffImage = diffImg;
    m_mode = mode;
    m_opacity = opacity;
    m_oldLabel = oldLbl;
    m_newLabel = newLbl;
    updateGeometry();
    update();
  }

  void toggleFlip() {
    m_flipped = !m_flipped;
    update();
  }

  QSize sizeHint() const override {
    if (m_mode == ImageDiffView::Mode::SideBySide) {
      const int w = m_oldImage.width() + m_newImage.width() + 48;
      const int h = qMax(m_oldImage.height(), m_newImage.height()) + 64;
      return QSize(qBound(360, w, 1200), qBound(220, h, 800));
    }
    const int w = qMax(m_oldImage.width(), m_newImage.width()) + 32;
    const int h = qMax(m_oldImage.height(), m_newImage.height()) + 48;
    return QSize(qBound(320, w, 1000), qBound(220, h, 800));
  }

protected:
  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton && m_mode == ImageDiffView::Mode::Overlay) {
      toggleFlip();
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }

  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QRect area = rect().adjusted(8, 8, -8, -8);
    if (area.width() <= 0 || area.height() <= 0) {
      return;
    }

    if (m_mode == ImageDiffView::Mode::SideBySide) {
      paintSideBySide(painter, area);
    } else if (m_mode == ImageDiffView::Mode::Overlay) {
      paintOverlay(painter, area);
    } else if (m_mode == ImageDiffView::Mode::Difference) {
      paintDifference(painter, area);
    }
  }

private:
  void paintSideBySide(QPainter &painter, const QRect &area) {
    const int spacing = 16;
    const int labelHeight = 22;
    const int halfWidth = (area.width() - spacing) / 2;
    const int contentHeight = area.height() - labelHeight;
    if (halfWidth <= 0 || contentHeight <= 0) {
      return;
    }

    const QRect leftBox(area.left(), area.top(), halfWidth, contentHeight);
    const QRect rightBox(area.left() + halfWidth + spacing, area.top(), halfWidth, contentHeight);

    QFont font = painter.font();
    font.setBold(true);
    painter.setFont(font);
    painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));

    if (!m_oldImage.isNull()) {
      const QSize targetSize = m_oldImage.size().scaled(leftBox.size(), Qt::KeepAspectRatio);
      const QRect targetRect(leftBox.center().x() - targetSize.width() / 2,
                             leftBox.center().y() - targetSize.height() / 2,
                             targetSize.width(), targetSize.height());
      drawCheckerPattern(painter, targetRect);
      painter.drawImage(targetRect, m_oldImage);
      painter.drawRect(targetRect.adjusted(0, 0, -1, -1));
      const QRect labelRect(leftBox.left(), leftBox.bottom() + 2, leftBox.width(), labelHeight);
      painter.drawText(labelRect, Qt::AlignCenter,
                       QStringLiteral("%1 (%2×%3)").arg(m_oldLabel).arg(m_oldImage.width()).arg(m_oldImage.height()));
    } else {
      painter.drawText(leftBox, Qt::AlignCenter, QStringLiteral("(None)"));
    }

    if (!m_newImage.isNull()) {
      const QSize targetSize = m_newImage.size().scaled(rightBox.size(), Qt::KeepAspectRatio);
      const QRect targetRect(rightBox.center().x() - targetSize.width() / 2,
                             rightBox.center().y() - targetSize.height() / 2,
                             targetSize.width(), targetSize.height());
      drawCheckerPattern(painter, targetRect);
      painter.drawImage(targetRect, m_newImage);
      painter.drawRect(targetRect.adjusted(0, 0, -1, -1));
      const QRect labelRect(rightBox.left(), rightBox.bottom() + 2, rightBox.width(), labelHeight);
      painter.drawText(labelRect, Qt::AlignCenter,
                       QStringLiteral("%1 (%2×%3)").arg(m_newLabel).arg(m_newImage.width()).arg(m_newImage.height()));
    } else {
      painter.drawText(rightBox, Qt::AlignCenter, QStringLiteral("(Deleted)"));
    }
  }

  void paintOverlay(QPainter &painter, const QRect &area) {
    const int maxW = qMax(m_oldImage.width(), m_newImage.width());
    const int maxH = qMax(m_oldImage.height(), m_newImage.height());
    if (maxW <= 0 || maxH <= 0) {
      return;
    }

    const QSize targetSize = QSize(maxW, maxH).scaled(area.size(), Qt::KeepAspectRatio);
    const QRect targetRect(area.center().x() - targetSize.width() / 2,
                           area.center().y() - targetSize.height() / 2,
                           targetSize.width(), targetSize.height());

    drawCheckerPattern(painter, targetRect);

    painter.save();
    painter.setClipRect(targetRect);

    const qreal opacity = m_flipped ? (m_opacity > 50 ? 0.0 : 1.0) : (m_opacity / 100.0);
    if (!m_oldImage.isNull()) {
      painter.drawImage(targetRect, m_oldImage);
    }
    if (!m_newImage.isNull()) {
      painter.setOpacity(opacity);
      painter.drawImage(targetRect, m_newImage);
    }
    painter.restore();

    painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::BorderSubtle));
    painter.drawRect(targetRect.adjusted(0, 0, -1, -1));
  }

  void paintDifference(QPainter &painter, const QRect &area) {
    if (m_diffImage.isNull()) {
      painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));
      painter.drawText(area, Qt::AlignCenter, QStringLiteral("No pixel differences"));
      return;
    }

    const QSize targetSize = m_diffImage.size().scaled(area.size(), Qt::KeepAspectRatio);
    const QRect targetRect(area.center().x() - targetSize.width() / 2,
                           area.center().y() - targetSize.height() / 2,
                           targetSize.width(), targetSize.height());

    drawCheckerPattern(painter, targetRect);
    painter.drawImage(targetRect, m_diffImage);
    painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::BorderSubtle));
    painter.drawRect(targetRect.adjusted(0, 0, -1, -1));
  }

  QImage m_oldImage;
  QImage m_newImage;
  QImage m_diffImage;
  ImageDiffView::Mode m_mode = ImageDiffView::Mode::SideBySide;
  int m_opacity = 50;
  QString m_oldLabel;
  QString m_newLabel;
  bool m_flipped = false;
};

ImageDiffView::ImageDiffView(QWidget *parent) : QFrame(parent) {
  setObjectName(QStringLiteral("imageDiffView"));
  CommonUi::setStyleVariant(this, CommonUi::StyleVariant::Panel);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(8, 8, 8, 8);
  rootLayout->setSpacing(6);

  m_headerWidget = new QWidget(this);
  m_headerWidget->setObjectName(QStringLiteral("imageDiffHeader"));
  auto *headerLayout = new QHBoxLayout(m_headerWidget);
  headerLayout->setContentsMargins(0, 0, 0, 0);
  headerLayout->setSpacing(8);

  m_titleLabel = new QLabel(m_headerWidget);
  m_titleLabel->setObjectName(QStringLiteral("imageDiffTitle"));
  CommonUi::setTextStyle(m_titleLabel, CommonUi::TextStyles::Section);
  headerLayout->addWidget(m_titleLabel);

  m_infoLabel = new QLabel(m_headerWidget);
  m_infoLabel->setObjectName(QStringLiteral("imageDiffInfo"));
  CommonUi::setTextStyle(m_infoLabel, {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs});
  headerLayout->addWidget(m_infoLabel);

  headerLayout->addStretch(1);

  m_modeButtons = new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, m_headerWidget);
  m_modeButtons->setObjectName(QStringLiteral("imageDiffModeButtons"));
  QPushButton *sideBtn = m_modeButtons->addButton(QStringLiteral("Side by side"), 0);
  sideBtn->setObjectName(QStringLiteral("imageDiffSideBySideBtn"));
  QPushButton *overlayBtn = m_modeButtons->addButton(QStringLiteral("Overlay"), 1);
  overlayBtn->setObjectName(QStringLiteral("imageDiffOverlayBtn"));
  QPushButton *diffBtn = m_modeButtons->addButton(QStringLiteral("Difference"), 2);
  diffBtn->setObjectName(QStringLiteral("imageDiffDifferenceBtn"));
  m_modeButtons->setCheckedId(0);
  connect(m_modeButtons, &CommonUi::ButtonGroup::buttonClicked, this, &ImageDiffView::onModeButtonClicked);
  headerLayout->addWidget(m_modeButtons);

  m_overlayControls = new QWidget(m_headerWidget);
  m_overlayControls->setObjectName(QStringLiteral("imageDiffOverlayControls"));
  auto *overlayLayout = new QHBoxLayout(m_overlayControls);
  overlayLayout->setContentsMargins(0, 0, 0, 0);
  overlayLayout->setSpacing(6);

  m_toggleButton = new CommonUi::SmallButton(QStringLiteral("Toggle"), m_overlayControls);
  m_toggleButton->setObjectName(QStringLiteral("imageDiffToggleBtn"));
  m_toggleButton->setToolTip(QStringLiteral("Toggle between old and new image (or click image)"));
  CommonUi::setStyleVariant(m_toggleButton, CommonUi::StyleVariant::Muted);
  connect(m_toggleButton, &QPushButton::clicked, this, &ImageDiffView::onToggleClicked);
  overlayLayout->addWidget(m_toggleButton);

  m_opacityLabel = new QLabel(QStringLiteral("Opacity:"), m_overlayControls);
  CommonUi::setStyleVariant(m_opacityLabel, CommonUi::StyleVariant::Muted);
  overlayLayout->addWidget(m_opacityLabel);

  m_opacitySlider = new QSlider(Qt::Horizontal, m_overlayControls);
  m_opacitySlider->setObjectName(QStringLiteral("imageDiffOpacitySlider"));
  m_opacitySlider->setRange(0, 100);
  m_opacitySlider->setValue(50);
  m_opacitySlider->setFixedWidth(100);
  m_opacitySlider->setToolTip(QStringLiteral("Adjust overlay opacity (0% = Old, 100% = New)"));
  connect(m_opacitySlider, &QSlider::valueChanged, this, &ImageDiffView::onOpacitySliderChanged);
  overlayLayout->addWidget(m_opacitySlider);

  m_opacityValueLabel = new QLabel(QStringLiteral("50%"), m_overlayControls);
  m_opacityValueLabel->setObjectName(QStringLiteral("imageDiffOpacityValue"));
  m_opacityValueLabel->setFixedWidth(36);
  CommonUi::setStyleVariant(m_opacityValueLabel, CommonUi::StyleVariant::Muted);
  overlayLayout->addWidget(m_opacityValueLabel);

  m_overlayControls->hide();
  headerLayout->addWidget(m_overlayControls);

  rootLayout->addWidget(m_headerWidget);

  m_scrollArea = new QScrollArea(this);
  m_scrollArea->setObjectName(QStringLiteral("imageDiffScrollArea"));
  m_scrollArea->setWidgetResizable(true);
  CommonUi::makeFlat(m_scrollArea);

  m_canvas = new ImageDiffCanvas(m_scrollArea);
  m_scrollArea->setWidget(m_canvas);
  rootLayout->addWidget(m_scrollArea, 1);
}

ImageDiffView::~ImageDiffView() = default;

ImageDiffData ImageDiffView::prepareImageDiffData(const QByteArray &oldData,
                                                  const QByteArray &newData,
                                                  const QString &filePath) {
  ImageDiffData data;
  data.oldByteCount = oldData.size();
  data.newByteCount = newData.size();
  const DecodedImage oldDecoded = decodeImageBytes(oldData, filePath);
  const DecodedImage newDecoded = decodeImageBytes(newData, filePath);
  QStringList errors;
  if (!oldDecoded.error.isEmpty()) {
    errors.append(oldDecoded.error);
  }
  if (!newDecoded.error.isEmpty() && !errors.contains(newDecoded.error)) {
    errors.append(newDecoded.error);
  }
  if (!errors.isEmpty()) {
    data.error = errors.join(QStringLiteral(" "));
    return data;
  }
  data.oldImage = oldDecoded.image;
  data.newImage = newDecoded.image;
  if (!data.oldImage.isNull() && !data.newImage.isNull()) {
    const int combinedWidth = qMax(data.oldImage.width(), data.newImage.width());
    const int combinedHeight = qMax(data.oldImage.height(), data.newImage.height());
    if (exceedsLimits(QSize(combinedWidth, combinedHeight))) {
      data.error = tooLargeMessage(QSize(combinedWidth, combinedHeight));
      data.oldImage = QImage();
      data.newImage = QImage();
      return data;
    }
    computeDifferenceImages(data.oldImage, data.newImage, &data.diffImage,
                            &data.diffPixelCount);
  }
  return data;
}

namespace {

ImageDiffLoadResult loadImageDiffImpl(
    const ImageDiffRequest &request, const std::atomic_bool *cancelled,
    const CommonUi::ProcessRunner::CancelToken &cancelToken) {
  ImageDiffLoadResult result;
  result.identity = request.identity;
  result.filePath = request.item.filePath;
  if (request.repositoryRoot.isEmpty() || request.item.filePath.isEmpty()) {
    result.error = QStringLiteral("Cannot load image diff: repository or file path is empty.");
    return result;
  }
  const auto isCancelled = [&]() {
    return (cancelled && cancelled->load()) || (cancelToken && cancelToken->load());
  };
  if (isCancelled()) {
    return result;
  }

  QString pairError;
  const GitQuery::ImageDiffPair pair = GitQuery::getImageDiffPair(
      request.repositoryRoot, request.item, &pairError, request.scope, cancelToken);
  result.isImage = pair.isImage;
  if (!pair.isImage) {
    return result;
  }
  result.oldLabel = pair.oldLabel;
  result.newLabel = pair.newLabel;
  if (isCancelled()) {
    return result;
  }
  if (!pairError.isEmpty()) {
    result.error = pairError;
  } else {
    result.data = ImageDiffView::prepareImageDiffData(pair.oldBytes, pair.newBytes,
                                                       request.item.filePath);
    result.data.oldByteCount = pair.oldBytes.size();
    result.data.newByteCount = pair.newBytes.size();
  }
  if (isCancelled()) {
    return result;
  }

  if (request.includeTextDiff) {
    if (request.item.workingTree) {
      QString textError;
      const QString diff = GitQuery::getWorkingTreeDiff(request.repositoryRoot, request.item,
                                                        &textError);
      if (!textError.isEmpty()) {
        result.textDiff = QStringLiteral("/* Error retrieving working-tree diff: %1 */")
                              .arg(textError);
      } else if (!diff.trimmed().isEmpty()) {
        result.textDiff = diff;
      } else {
        result.textDiff = QStringLiteral("/* No changes against HEAD. */");
      }
    } else {
      QString textError;
      const QString diff = GitQuery::getFileDiff(request.repositoryRoot, request.item, &textError);
      result.textDiff = textError.isEmpty()
                            ? diff
                            : QStringLiteral("/* Error retrieving diff: %1 */").arg(textError);
    }
  }
  return result;
}

} // namespace

ImageDiffLoadResult loadImageDiff(const ImageDiffRequest &request,
                                  const std::atomic_bool *cancelled) {
  return loadImageDiffImpl(request, cancelled, {});
}

ImageDiffLoadResult loadImageDiff(const ImageDiffRequest &request,
                                  const CommonUi::ProcessRunner::CancelToken &cancelled) {
  return loadImageDiffImpl(request, cancelled.get(), cancelled);
}

void ImageDiffView::clear() {
  m_filePath.clear();
  m_oldLabel.clear();
  m_newLabel.clear();
  m_oldImage = QImage();
  m_newImage = QImage();
  m_diffImage = QImage();
  m_diffPixelCount = 0;
  m_oldByteCount = 0;
  m_newByteCount = 0;
  m_error.clear();
  m_titleLabel->clear();
  m_infoLabel->clear();
  m_canvas->setData(m_oldImage, m_newImage, m_diffImage, m_mode, m_opacity, m_oldLabel, m_newLabel);
}

void ImageDiffView::setImageDiff(const QByteArray &oldData, const QByteArray &newData,
                                 const QString &oldLabel, const QString &newLabel,
                                 const QString &filePath) {
  setImageDiffData(prepareImageDiffData(oldData, newData, filePath), oldLabel, newLabel,
                   filePath);
}

void ImageDiffView::setImageDiffData(const ImageDiffData &data, const QString &oldLabel,
                                     const QString &newLabel, const QString &filePath) {
  m_filePath = filePath;
  m_oldLabel = oldLabel;
  m_newLabel = newLabel;
  m_oldImage = data.oldImage;
  m_newImage = data.newImage;
  m_diffImage = data.diffImage;
  m_diffPixelCount = data.diffPixelCount;
  m_oldByteCount = data.oldByteCount;
  m_newByteCount = data.newByteCount;
  m_error = data.error;
  updateUiForMode();
}

void ImageDiffView::setImageDiffError(const QString &filePath, const QString &error) {
  m_filePath = filePath;
  m_oldLabel.clear();
  m_newLabel.clear();
  m_oldImage = QImage();
  m_newImage = QImage();
  m_diffImage = QImage();
  m_diffPixelCount = 0;
  m_oldByteCount = 0;
  m_newByteCount = 0;
  m_error = error.isEmpty() ? QStringLiteral("Could not load image diff.") : error;
  updateUiForMode();
}

void ImageDiffView::setStackedPresentation(bool stacked) {
  m_stacked = stacked;
  if (m_headerWidget) {
    m_headerWidget->setVisible(!stacked);
  }
  if (stacked) {
    setFixedHeight(260);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  } else {
    setMinimumHeight(0);
    setMaximumHeight(QWIDGETSIZE_MAX);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  }
}

void ImageDiffView::setMode(Mode mode) {
  if (m_mode == mode) {
    return;
  }
  m_mode = mode;
  m_modeButtons->setCheckedId(static_cast<int>(mode));
  updateUiForMode();
  emit modeChanged(mode);
}

void ImageDiffView::setOpacityPercent(int percent) {
  const int clamped = qBound(0, percent, 100);
  if (m_opacity == clamped) {
    return;
  }
  m_opacity = clamped;
  m_opacitySlider->setValue(clamped);
  m_opacityValueLabel->setText(QStringLiteral("%1%").arg(clamped));
  m_canvas->setData(m_oldImage, m_newImage, m_diffImage, m_mode, m_opacity, m_oldLabel, m_newLabel);
  emit opacityChanged(clamped);
}

void ImageDiffView::onModeButtonClicked(int id) {
  setMode(static_cast<Mode>(id));
}

void ImageDiffView::onOpacitySliderChanged(int value) {
  setOpacityPercent(value);
}

void ImageDiffView::onToggleClicked() {
  m_canvas->toggleFlip();
}

void ImageDiffView::updateUiForMode() {
  const bool hasBoth = !m_oldImage.isNull() && !m_newImage.isNull();
  m_modeButtons->setVisible(hasBoth && !m_stacked);
  m_overlayControls->setVisible(hasBoth && m_mode == Mode::Overlay && !m_stacked);
  m_canvas->setData(m_oldImage, m_newImage, m_diffImage, m_mode, m_opacity, m_oldLabel, m_newLabel);
  updateSummaryLabel();
}

void ImageDiffView::updateSummaryLabel() {
  m_titleLabel->setText(QFileInfo(m_filePath).fileName());

  if (!m_error.isEmpty()) {
    m_infoLabel->setText(m_error);
    return;
  }
  if (m_oldImage.isNull() && m_newImage.isNull()) {
    m_infoLabel->setText(QStringLiteral("No image data"));
    return;
  }
  if (m_oldImage.isNull()) {
    m_infoLabel->setText(QStringLiteral("Added · %1×%2 · %3")
                             .arg(m_newImage.width())
                             .arg(m_newImage.height())
                             .arg(CommonUi::PathUtils::formatBytes(m_newByteCount)));
    return;
  }
  if (m_newImage.isNull()) {
    m_infoLabel->setText(QStringLiteral("Deleted · %1×%2 · %3")
                             .arg(m_oldImage.width())
                             .arg(m_oldImage.height())
                             .arg(CommonUi::PathUtils::formatBytes(m_oldByteCount)));
    return;
  }

  const QString oldDim = QStringLiteral("%1×%2").arg(m_oldImage.width()).arg(m_oldImage.height());
  const QString newDim = QStringLiteral("%1×%2").arg(m_newImage.width()).arg(m_newImage.height());
  const QString oldSz = CommonUi::PathUtils::formatBytes(m_oldByteCount);
  const QString newSz = CommonUi::PathUtils::formatBytes(m_newByteCount);

  if (m_mode == Mode::Difference) {
    if (m_diffPixelCount == 0) {
      m_infoLabel->setText(QStringLiteral("Images are identical · %1").arg(newDim));
    } else {
      const qint64 totalPixels = static_cast<qint64>(qMax(m_oldImage.width(), m_newImage.width())) *
                                 qMax(m_oldImage.height(), m_newImage.height());
      const double pct = totalPixels > 0 ? (100.0 * m_diffPixelCount / totalPixels) : 0.0;
      m_infoLabel->setText(QStringLiteral("%1 diff pixels (%2%) · %3 → %4")
                               .arg(m_diffPixelCount)
                               .arg(pct, 0, 'f', 1)
                               .arg(oldDim, newDim));
    }
    return;
  }

  m_infoLabel->setText(QStringLiteral("%1 (%2, %3) → %4 (%5, %6)")
                           .arg(m_oldLabel, oldDim, oldSz, m_newLabel, newDim, newSz));
}
