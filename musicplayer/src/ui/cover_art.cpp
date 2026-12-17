#include "cover_art.h"
#include <common-qt/ui.h>

#include "../metadata/tag_reader.h"
#include <common-qt/widgets.h>

#include <QIcon>

namespace CoverArt {
namespace {

// Queried per render, never captured in a namespace-scope static: those run
// before QApplication exists (so the theme file is not loaded yet) and would
// also freeze the colours against a later theme change.
QColor background() { return CommonUi::themeColor(CommonUi::ColorRole::Surface); }

} // namespace

QPixmap nocoverPixmap(int side, qreal dpr, const QColor &color) {
  if (side <= 0 || dpr <= 0) {
    return {};
  }
  static QHash<quint64, QPixmap> cache;
  const quint64 key = (static_cast<quint64>(side) << 32) |
                      (static_cast<quint64>(qRound(dpr * 1000)) << 2) |
                      (color.rgba() & 0x3);
  if (const auto cached = cache.constFind(key); cached != cache.cend()) {
    return cached.value();
  }

  QIcon icon(QStringLiteral(":/musicplayer/icons/nocover.svg"));
  if (icon.isNull()) {
    return {};
  }

  const QPixmap sourcePixmap = icon.pixmap(QSize(side, side), dpr);
  if (sourcePixmap.isNull()) {
    return {};
  }

  QPixmap tinted(sourcePixmap.size());
  tinted.setDevicePixelRatio(sourcePixmap.devicePixelRatio());
  tinted.fill(Qt::transparent);
  QPainter painter(&tinted);
  painter.drawPixmap(0, 0, sourcePixmap);
  painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
  painter.fillRect(tinted.rect(), color);
  painter.end();

  if (cache.size() > 16) {
    cache.clear();
  }
  cache.insert(key, tinted);
  return tinted;
}

QPixmap render(const QImage &art, int size, qreal dpr) {
  if (size <= 0) {
    return {};
  }
  if (dpr <= 0) {
    dpr = 1.0;
  }

  QPixmap pixmap(QSize(qRound(size * dpr), qRound(size * dpr)));
  pixmap.setDevicePixelRatio(dpr);
  pixmap.fill(Qt::transparent);

  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

  const QRectF frame(0, 0, size, size);
  QPainterPath rounded;
  rounded.addRoundedRect(frame, kCornerRadius, kCornerRadius);

  if (art.isNull()) {
    painter.fillPath(rounded, background());
    // Draw the nocover placeholder tinted with #2A3444, centered in the frame
    const QColor nocoverColor(0x2A, 0x34, 0x44);
    const QPixmap placeholder = nocoverPixmap(size, dpr, nocoverColor);
    if (!placeholder.isNull()) {
      painter.save();
      painter.setClipPath(rounded, Qt::IntersectClip);
      painter.drawPixmap(QRect(0, 0, size, size), placeholder);
      painter.restore();
    }
  } else {
    const int side = std::min(art.width(), art.height());
    const QImage cropped =
        art.copy((art.width() - side) / 2, (art.height() - side) / 2, side, side);
    const QImage scaled = cropped.scaled(QSize(qRound(size * dpr), qRound(size * dpr)),
                                         Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    painter.save();
    painter.setClipPath(rounded, Qt::IntersectClip);
    painter.drawImage(frame, scaled);
    painter.restore();
  }

  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::ArtworkBorder), 2));
  painter.drawRoundedRect(frame.adjusted(0.5, 0.5, -0.5, -0.5),
                          kCornerRadius - 1, kCornerRadius - 1);

  painter.end();

  return pixmap;
}

} // namespace CoverArt

CoverPopover::CoverPopover(QWidget *parent) : QWidget(parent) {
  setAttribute(Qt::WA_TransparentForMouseEvents, true);
  setAttribute(Qt::WA_TranslucentBackground, true);
  hide();
}

void CoverPopover::setArt(const QImage &art) {
  if (art.isNull()) {
    clearArt();
    return;
  }

  QWidget *win = parentWidget();
  const QSize maxBounds = win ? win->size() - QSize(60, 60) : QSize(500, 500);
  const int maxDim = std::max(120, std::min({maxBounds.width(), maxBounds.height(), 480}));

  QSize targetSize = art.size();
  const qreal aspect = (art.height() > 0) ? (static_cast<qreal>(art.width()) / art.height()) : 1.0;
  if (aspect >= 1.0) {
    targetSize = QSize(maxDim, std::max(1, qRound(maxDim / aspect)));
  } else {
    targetSize = QSize(std::max(1, qRound(maxDim * aspect)), maxDim);
  }

  const qreal dpr = devicePixelRatioF();
  const QImage scaled =
      art.scaled(targetSize * dpr, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  m_pixmap = QPixmap::fromImage(scaled);
  m_pixmap.setDevicePixelRatio(dpr);

  setFixedSize(targetSize);

  if (win) {
    const QRect winRect = win->rect();
    move((winRect.width() - targetSize.width()) / 2, (winRect.height() - targetSize.height()) / 2);
  }
  raise();
  show();
  update();
}

void CoverPopover::clearArt() {
  m_pixmap = QPixmap();
  hide();
}

void CoverPopover::paintEvent(QPaintEvent *) {
  if (m_pixmap.isNull()) {
    return;
  }

  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);

  const QRectF frame(rect());
  constexpr qreal radius = 8.0;

  QPainterPath rounded;
  rounded.addRoundedRect(frame, radius, radius);

  painter.fillPath(rounded, CommonUi::themeColor(CommonUi::ColorRole::Surface));
  painter.save();
  painter.setClipPath(rounded, Qt::IntersectClip);
  painter.drawPixmap(0, 0, m_pixmap);
  painter.restore();

}

CoverPreviewHelper::CoverPreviewHelper(QWidget *parentWindow)
    : QObject(parentWindow), m_parentWindow(parentWindow) {
  m_hover = new CommonUi::HoverActionController(this);
  m_hover->setDelayMs(500);
  m_hover->setCallback([this](const QPoint &) { onTimeout(); });
}

CoverPreviewHelper::~CoverPreviewHelper() {
  delete m_popover;
  m_popover = nullptr;
}

void CoverPreviewHelper::startHover(const QString &filePath) {
  if (filePath.isEmpty()) {
    cancelHover();
    return;
  }
  if (filePath == m_pendingPath && (m_hover->isPending() || isVisible())) {
    return;
  }
  cancelHover();
  m_pendingPath = filePath;
  m_hover->start(QCursor::pos());
}

void CoverPreviewHelper::cancelHover() {
  m_hover->cancel();
  m_pendingPath.clear();
  if (m_popover) {
    m_popover->clearArt();
  }
}

bool CoverPreviewHelper::isVisible() const {
  return m_popover && m_popover->isVisible() && m_popover->hasArt();
}

void CoverPreviewHelper::onTimeout() {
  if (m_pendingPath.isEmpty()) {
    return;
  }
  const QImage art = TagReader::extractAlbumArt(m_pendingPath);
  if (art.isNull()) {
    cancelHover();
    return;
  }
  if (!m_popover) {
    m_popover = new CoverPopover(m_parentWindow);
  } else if (m_popover->parent() != m_parentWindow) {
    m_popover->setParent(m_parentWindow);
  }
  m_popover->setArt(art);
}
