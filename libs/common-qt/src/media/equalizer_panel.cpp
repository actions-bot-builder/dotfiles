#include "common-qt/equalizer_panel.h"

#include "common-qt/badge_button.h"
#include "common-qt/dialog_helpers.h"
#include "common-qt/effect_slider_popover.h"
#include "common-qt/icons.h"
#include "common-qt/small_button.h"
#include "common-qt/style_contract.h"
#include "common-qt/theme.h"

#include <QComboBox>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSlider>
#include <QVBoxLayout>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <functional>

namespace CommonUi {

namespace {

constexpr int kGainMinDb = -12;
constexpr int kGainMaxDb = 12;

QLabel *captionLabel(const QString &text, QWidget *parent) {
  auto *label = new QLabel(text, parent);
  setTextStyle(label, {ColorRole::SecondaryText, FontScale::Xs, true});
  return label;
}

QString gainText(int db) {
  if (db > 0) {
    return QStringLiteral("+%1").arg(db);
  }
  return QString::number(db);
}

} // namespace

class EqualizerCurveWidget final : public QWidget {
  Q_OBJECT
public:
  explicit EqualizerCurveWidget(QWidget *parent = nullptr) : QWidget(parent) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_gains = QList<double>(equalizerBands().size(), 0.0);
  }

  void setGains(const QList<double> &gains) {
    const int count = static_cast<int>(equalizerBands().size());
    QList<double> normalized(count, 0.0);
    for (int i = 0; i < count && i < gains.size(); ++i) {
      normalized[i] = std::clamp(gains.at(i), static_cast<double>(kGainMinDb),
                                 static_cast<double>(kGainMaxDb));
    }
    if (m_gains == normalized) {
      return;
    }
    m_gains = std::move(normalized);
    update();
  }

  void setOnGainsChanged(std::function<void(const QList<double> &)> callback) {
    m_onGainsChanged = std::move(callback);
  }

  QSize minimumSizeHint() const override {
    return QSize(scalePx(320), scalePx(130));
  }

  QSize sizeHint() const override {
    return QSize(scalePx(380), scalePx(160));
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    paintInsetSurface(&painter, QRectF(rect()), themeColor(ColorRole::Surface), scalePx(5));

    const QRectF graph = graphRect();
    if (graph.width() <= 8.0 || graph.height() <= 8.0) {
      return;
    }

    const QList<EqualizerBand> &bands = equalizerBands();
    const int count = static_cast<int>(bands.size());
    if (count <= 0) {
      return;
    }

    QFont labelFont = font();
    labelFont.setPixelSize(std::max(9, scalePx(10)));
    const QFontMetrics fm(labelFont);

    // Horizontal dB grid lines.
    for (int db : {12, 6, 0, -6, -12}) {
      const qreal y = gainToY(db, graph);
      if (db == 0) {
        painter.setPen(QPen(themeColor(ColorRole::Border), 1.0, Qt::SolidLine));
      } else {
        painter.setPen(QPen(themeColor(ColorRole::BorderSubtle), 1.0, Qt::DashLine));
      }
      painter.drawLine(QPointF(graph.left(), y), QPointF(graph.right(), y));
    }

    // Left dB axis labels.
    painter.setFont(labelFont);
    painter.setPen(themeColor(ColorRole::SecondaryText));
    for (int db : {12, 0, -12}) {
      const qreal y = gainToY(db, graph);
      const QString text = db > 0 ? QStringLiteral("+%1").arg(db) : QString::number(db);
      painter.drawText(QRectF(scalePx(4), y - fm.height() / 2.0, graph.left() - scalePx(8),
                              fm.height()),
                       Qt::AlignRight | Qt::AlignVCenter, text);
    }

    QList<QPointF> pts;
    pts.reserve(count);
    for (int i = 0; i < count; ++i) {
      const qreal x = bandX(i, count, graph);
      const double db = i < m_gains.size() ? m_gains.at(i) : 0.0;
      const qreal y = gainToY(db, graph);
      pts.append(QPointF(x, y));

      const bool highlighted = (i == m_hoverBand || i == m_activeBand);
      painter.setPen(QPen(highlighted ? themeColor(ColorRole::Border) : themeColor(ColorRole::BorderSubtle),
                          1.0));
      painter.drawLine(QPointF(x, graph.top()), QPointF(x, graph.bottom()));
    }

    // Monotone cubic Hermite tangents prevent overshoot between steep steps.
    QList<qreal> slopes(count, 0.0);
    if (count >= 2) {
      QList<qreal> diffs(count - 1, 0.0);
      for (int i = 0; i < count - 1; ++i) {
        diffs[i] = pts[i + 1].y() - pts[i].y();
      }
      slopes[0] = diffs[0];
      slopes[count - 1] = diffs[count - 2];
      for (int i = 1; i < count - 1; ++i) {
        if (diffs[i - 1] * diffs[i] > 0.0) {
          slopes[i] = (2.0 * diffs[i - 1] * diffs[i]) / (diffs[i - 1] + diffs[i]);
        }
      }
    }

    QPainterPath curvePath;
    curvePath.moveTo(graph.left(), pts[0].y());
    curvePath.lineTo(pts[0]);
    for (int i = 0; i < count - 1; ++i) {
      const qreal dx = pts[i + 1].x() - pts[i].x();
      const QPointF c1(pts[i].x() + dx / 3.0, pts[i].y() + slopes[i] / 3.0);
      const QPointF c2(pts[i + 1].x() - dx / 3.0, pts[i + 1].y() - slopes[i + 1] / 3.0);
      curvePath.cubicTo(c1, c2, pts[i + 1]);
    }
    curvePath.lineTo(graph.right(), pts[count - 1].y());

    const qreal zeroY = gainToY(0.0, graph);
    QPainterPath fillPath = curvePath;
    fillPath.lineTo(graph.right(), zeroY);
    fillPath.lineTo(graph.left(), zeroY);
    fillPath.closeSubpath();

    QColor fillTint = themeColor(ColorRole::Accent);
    fillTint.setAlpha(46);
    painter.fillPath(fillPath, fillTint);

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(themeColor(ColorRole::Accent), std::max<qreal>(1.5, scalePx(2)),
                        Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(curvePath);

    // Control nodes, top dB values, and bottom frequency labels.
    const qreal colWidth = graph.width() / count;
    const qreal topRowY = scalePx(4);
    const qreal bottomRowY = height() - fm.height() - scalePx(4);

    for (int i = 0; i < count; ++i) {
      const QPointF &pt = pts[i];
      const bool highlighted = (i == m_hoverBand || i == m_activeBand);
      const int roundedDb = qRound(i < m_gains.size() ? m_gains.at(i) : 0.0);

      if (highlighted) {
        QColor halo = themeColor(ColorRole::Accent);
        halo.setAlpha(72);
        painter.setPen(Qt::NoPen);
        painter.setBrush(halo);
        painter.drawEllipse(pt, scalePx(8), scalePx(8));
      }

      const qreal nodeRadius = highlighted ? scalePx(5) : scalePx(4);
      painter.setPen(QPen(highlighted ? themeColor(ColorRole::PrimaryText) : themeColor(ColorRole::Surface),
                          1.5));
      painter.setBrush(highlighted ? themeColor(ColorRole::AccentHover) : themeColor(ColorRole::Accent));
      painter.drawEllipse(pt, nodeRadius, nodeRadius);

      QFont itemFont = labelFont;
      itemFont.setBold(highlighted || roundedDb != 0);
      painter.setFont(itemFont);
      painter.setPen(highlighted ? themeColor(ColorRole::AccentText)
                                 : (roundedDb != 0 ? themeColor(ColorRole::PrimaryText)
                                                   : themeColor(ColorRole::SecondaryText)));
      painter.drawText(QRectF(pt.x() - colWidth / 2.0, topRowY, colWidth, fm.height()),
                       Qt::AlignCenter, gainText(roundedDb));

      itemFont.setBold(highlighted);
      painter.setFont(itemFont);
      painter.setPen(highlighted ? themeColor(ColorRole::AccentText) : themeColor(ColorRole::SecondaryText));
      painter.drawText(QRectF(pt.x() - colWidth / 2.0, bottomRowY, colWidth, fm.height()),
                       Qt::AlignCenter, QString::fromLatin1(bands.at(i).label));
    }
  }

  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() != Qt::LeftButton) {
      QWidget::mousePressEvent(event);
      return;
    }
    const QRectF graph = graphRect();
    const int count = static_cast<int>(equalizerBands().size());
    if (count <= 0 || graph.height() <= 0.0) {
      return;
    }
    const QPointF pos = event->position();
    const int band = xToBand(pos.x(), count, graph);
    const int db = yToGain(pos.y(), graph);
    m_dragging = true;
    m_activeBand = band;
    m_hoverBand = band;
    m_lastY = pos.y();
    const bool changed = setBandGain(band, db);
    update();
    if (changed && m_onGainsChanged) {
      m_onGainsChanged(m_gains);
    }
    event->accept();
  }

  void mouseMoveEvent(QMouseEvent *event) override {
    const QRectF graph = graphRect();
    const int count = static_cast<int>(equalizerBands().size());
    if (count <= 0 || graph.height() <= 0.0) {
      return;
    }
    const QPointF pos = event->position();
    const int band = xToBand(pos.x(), count, graph);
    m_hoverBand = band;

    if (m_dragging && (event->buttons() & Qt::LeftButton)) {
      const int prevBand = m_activeBand >= 0 ? m_activeBand : band;
      const qreal prevY = m_activeBand >= 0 ? m_lastY : pos.y();
      const int step = (band >= prevBand) ? 1 : -1;
      bool changed = false;
      for (int b = prevBand; b != band + step; b += step) {
        const double t = (band == prevBand)
                             ? 1.0
                             : static_cast<double>(b - prevBand) / static_cast<double>(band - prevBand);
        const qreal y = prevY + t * (pos.y() - prevY);
        changed = setBandGain(b, yToGain(y, graph)) || changed;
      }
      m_activeBand = band;
      m_lastY = pos.y();
      update();
      if (changed && m_onGainsChanged) {
        m_onGainsChanged(m_gains);
      }
      event->accept();
      return;
    }

    update();
    QWidget::mouseMoveEvent(event);
  }

  void mouseReleaseEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton && m_dragging) {
      m_dragging = false;
      m_activeBand = -1;
      update();
      event->accept();
      return;
    }
    QWidget::mouseReleaseEvent(event);
  }

  void mouseDoubleClickEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton) {
      const QRectF graph = graphRect();
      const int count = static_cast<int>(equalizerBands().size());
      if (count > 0) {
        const int band = xToBand(event->position().x(), count, graph);
        if (setBandGain(band, 0)) {
          update();
          if (m_onGainsChanged) {
            m_onGainsChanged(m_gains);
          }
        }
      }
      event->accept();
      return;
    }
    QWidget::mouseDoubleClickEvent(event);
  }

  void leaveEvent(QEvent *event) override {
    if (!m_dragging) {
      m_hoverBand = -1;
      update();
    }
    QWidget::leaveEvent(event);
  }

private:
  QRectF graphRect() const {
    QFont labelFont = font();
    labelFont.setPixelSize(std::max(9, scalePx(10)));
    const QFontMetrics fm(labelFont);
    const qreal leftPad = fm.horizontalAdvance(QStringLiteral("+12")) + scalePx(10);
    const qreal rightPad = scalePx(8);
    const qreal topPad = fm.height() + scalePx(12);
    const qreal bottomPad = fm.height() + scalePx(12);
    return QRectF(leftPad, topPad, std::max<qreal>(1.0, width() - leftPad - rightPad),
                  std::max<qreal>(1.0, height() - topPad - bottomPad));
  }

  static qreal bandX(int index, int count, const QRectF &graph) {
    return graph.left() + ((index + 0.5) / static_cast<qreal>(count)) * graph.width();
  }

  static int xToBand(qreal x, int count, const QRectF &graph) {
    const double norm = (x - graph.left()) / std::max<qreal>(1.0, graph.width());
    return std::clamp(static_cast<int>(std::floor(norm * count)), 0, count - 1);
  }

  static qreal gainToY(double db, const QRectF &graph) {
    const double clamped = std::clamp(db, static_cast<double>(kGainMinDb),
                                      static_cast<double>(kGainMaxDb));
    const double frac = (kGainMaxDb - clamped) / static_cast<double>(kGainMaxDb - kGainMinDb);
    return graph.top() + frac * graph.height();
  }

  static int yToGain(qreal y, const QRectF &graph) {
    const double frac = std::clamp((y - graph.top()) / std::max<qreal>(1.0, graph.height()), 0.0, 1.0);
    return std::clamp(qRound(kGainMaxDb - frac * (kGainMaxDb - kGainMinDb)), kGainMinDb, kGainMaxDb);
  }

  bool setBandGain(int index, int db) {
    if (index < 0 || index >= m_gains.size()) {
      return false;
    }
    const double val = static_cast<double>(std::clamp(db, kGainMinDb, kGainMaxDb));
    if (qFuzzyCompare(m_gains.at(index) + 100.0, val + 100.0)) {
      return false;
    }
    m_gains[index] = val;
    return true;
  }

  QList<double> m_gains;
  std::function<void(const QList<double> &)> m_onGainsChanged;
  bool m_dragging = false;
  int m_activeBand = -1;
  int m_hoverBand = -1;
  qreal m_lastY = 0.0;
};

EqualizerPanel::EqualizerPanel(const AudioEffects &initial, QWidget *parent)
    : EqualizerPanel(initial, Options{}, parent) {}

EqualizerPanel::EqualizerPanel(const AudioEffects &initial, const Options &options,
                               QWidget *parent)
    : QFrame(parent), m_effects(initial), m_options(options) {
  if (m_effects.gains.size() != equalizerBands().size()) {
    m_effects.gains = QList<double>(equalizerBands().size(), 0.0);
  }
  if (m_options.presetScope.trimmed().isEmpty()) {
    m_options.presetScope = EqualizerPresets::defaultAppId();
  }
  buildUi();
  reloadPresets();
  syncSliders();
  updateGainLabels();
  updateSaveState();
}

void EqualizerPanel::setEffects(const AudioEffects &effects) {
  m_effects = effects;
  if (m_effects.gains.size() != equalizerBands().size()) {
    m_effects.gains = QList<double>(equalizerBands().size(), 0.0);
  }
  reloadPresets();
  syncSliders();
  updateGainLabels();
  updateSaveState();
}

void EqualizerPanel::buildUi() {
  setStyleVariant(this, StyleVariant::Panel);

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(scalePx(10), scalePx(8), scalePx(10), scalePx(8));
  root->setSpacing(scalePx(8));

  m_headerLayout = new QHBoxLayout();
  m_headerLayout->setContentsMargins(0, 0, 0, 0);
  m_headerLayout->setSpacing(scalePx(6));

  m_presetCombo = new QComboBox(this);
  m_presetCombo->setObjectName(QStringLiteral("equalizerPresetCombo"));
  setStyleVariant(m_presetCombo, StyleVariant::Compact);
  m_presetCombo->setMinimumWidth(scalePx(96));
  m_presetCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  m_presetCombo->setToolTip(QStringLiteral("Equalizer preset"));
  connect(m_presetCombo, &QComboBox::activated, this, &EqualizerPanel::applyPreset);
  m_headerLayout->addWidget(m_presetCombo);

  auto *resetBtn = new SmallButton(QStringLiteral("Reset"), this);
  resetBtn->setObjectName(QStringLiteral("equalizerReset"));
  resetBtn->setToolTip(QStringLiteral("Flat equalizer, tempo and pitch at default"));
  connect(resetBtn, &QPushButton::clicked, this, &EqualizerPanel::reset);
  m_headerLayout->addWidget(resetBtn);

  m_saveAsBtn = new SmallButton(QStringLiteral("Save as..."), this);
  m_saveAsBtn->setObjectName(QStringLiteral("equalizerSaveAs"));
  m_saveAsBtn->setToolTip(QStringLiteral("Store the current bands as a named preset"));
  connect(m_saveAsBtn, &QPushButton::clicked, this, &EqualizerPanel::saveAs);
  m_headerLayout->addWidget(m_saveAsBtn);

  m_headerLayout->addStretch(1);

  if (m_options.showTempo) {
    m_tempoBtn = new BadgeButton(QStringLiteral("Tempo"), this);
    m_tempoBtn->setObjectName(QStringLiteral("equalizerTempoButton"));
    connect(m_tempoBtn, &QPushButton::clicked, this, &EqualizerPanel::showTempoPopover);
    m_headerLayout->addWidget(m_tempoBtn);
  }

  if (m_options.showPitch) {
    m_pitchBtn = new BadgeButton(QStringLiteral("Pitch"), this);
    m_pitchBtn->setObjectName(QStringLiteral("equalizerPitchButton"));
    connect(m_pitchBtn, &QPushButton::clicked, this, &EqualizerPanel::showPitchPopover);
    m_headerLayout->addWidget(m_pitchBtn);
  }

  if (m_options.showDownload) {
    m_downloadBtn = new SmallButton(
        Icons::themeIcon({QStringLiteral("document-save"), QStringLiteral("download")},
                         QStyle::SP_DialogSaveButton),
        QString(), this);
    m_downloadBtn->setToolTip(
        QStringLiteral("Download a copy with the current equalizer, pitch and tempo"));
    m_downloadBtn->setObjectName(QStringLiteral("equalizerDownload"));
    m_downloadBtn->setFixedWidth(scalePx(32));
    connect(m_downloadBtn, &QPushButton::clicked, this, &EqualizerPanel::downloadRequested);
    m_headerLayout->addWidget(m_downloadBtn);
  }

  root->addLayout(m_headerLayout);

  auto *bodyRow = new QHBoxLayout();
  bodyRow->setContentsMargins(0, 0, 0, 0);
  bodyRow->setSpacing(scalePx(8));

  auto *preampCol = new QVBoxLayout();
  preampCol->setContentsMargins(0, 0, 0, 0);
  preampCol->setSpacing(scalePx(2));

  auto *preampValueLabel = new QLabel(this);
  preampValueLabel->setAlignment(Qt::AlignHCenter);
  setTextStyle(preampValueLabel, {ColorRole::PrimaryText, FontScale::Xxs, true});
  m_gainLabels.append(preampValueLabel);
  preampCol->addWidget(preampValueLabel);

  m_preampSlider = new QSlider(Qt::Vertical, this);
  m_preampSlider->setObjectName(QStringLiteral("equalizerPreamp"));
  m_preampSlider->setRange(kGainMinDb, kGainMaxDb);
  m_preampSlider->setValue(qRound(m_effects.preampDb));
  m_preampSlider->setCursor(Qt::PointingHandCursor);
  m_preampSlider->setToolTip(QStringLiteral("Preamp (dB)"));
  preampCol->addWidget(m_preampSlider, 1, Qt::AlignHCenter);

  auto *preampNameLabel = captionLabel(QStringLiteral("Pre"), this);
  preampNameLabel->setAlignment(Qt::AlignHCenter);
  preampCol->addWidget(preampNameLabel);
  bodyRow->addLayout(preampCol);

  m_curveGraph = new EqualizerCurveWidget(this);
  m_curveGraph->setObjectName(QStringLiteral("equalizerCurveGraph"));
  m_curveGraph->setGains(m_effects.gains);
  m_curveGraph->setOnGainsChanged([this](const QList<double> &gains) {
    m_effects.gains = gains;
    updateSaveState();
    emit effectsChanged(m_effects);
  });
  bodyRow->addWidget(m_curveGraph, 1);

  connect(m_preampSlider, &QSlider::valueChanged, this, [this](int value) {
    m_effects.preampDb = value;
    updateGainLabels();
    updateSaveState();
    emit effectsChanged(m_effects);
  });

  root->addLayout(bodyRow, 1);
  updateLiveButtons();
}

void EqualizerPanel::showTempoPopover() {
  if (!m_tempoBtn) {
    return;
  }
  auto *popover = new EffectSliderPopover(50, 200, /*signedValue=*/false, this);
  popover->setValue(m_effects.tempoPercent);
  connect(popover, &EffectSliderPopover::valueChanged, this, [this](int value) {
    m_effects.tempoPercent = value;
    updateLiveButtons();
    emit effectsChanged(m_effects);
  });
  popover->showAt(m_tempoBtn->mapToGlobal(
      QPoint(m_tempoBtn->width() / 2 - popover->width() / 2, m_tempoBtn->height() + 4)));
}

void EqualizerPanel::showPitchPopover() {
  if (!m_pitchBtn) {
    return;
  }
  auto *popover = new EffectSliderPopover(-50, 50, /*signedValue=*/true, this);
  popover->setValue(m_effects.pitchPercent);
  connect(popover, &EffectSliderPopover::valueChanged, this, [this](int value) {
    m_effects.pitchPercent = value;
    updateLiveButtons();
    emit effectsChanged(m_effects);
  });
  popover->showAt(m_pitchBtn->mapToGlobal(
      QPoint(m_pitchBtn->width() / 2 - popover->width() / 2, m_pitchBtn->height() + 4)));
}

void EqualizerPanel::updateLiveButtons() {
  if (m_tempoBtn) {
    m_tempoBtn->setChangesPending(m_effects.tempoPercent != 100);
    m_tempoBtn->setToolTip(QStringLiteral("Playback tempo: %1%").arg(m_effects.tempoPercent));
  }
  if (m_pitchBtn) {
    const int pitch = m_effects.pitchPercent;
    m_pitchBtn->setChangesPending(pitch != 0);
    m_pitchBtn->setToolTip(pitch > 0 ? QStringLiteral("Pitch shift: +%1%").arg(pitch)
                                     : QStringLiteral("Pitch shift: %1%").arg(pitch));
  }
}

void EqualizerPanel::reloadPresets(const QString &selectName) {
  m_presets = EqualizerPresets::all(m_options.presetScope);

  const QSignalBlocker blocker(m_presetCombo);
  m_presetCombo->clear();
  int index = -1;
  for (int i = 0; i < m_presets.size(); ++i) {
    m_presetCombo->addItem(m_presets.at(i).name);
    if (!selectName.isEmpty() && m_presets.at(i).name == selectName) {
      index = i;
    }
  }
  if (index < 0) {
    index = matchingPresetIndex();
  }
  m_presetCombo->setCurrentIndex(index);
}

int EqualizerPanel::matchingPresetIndex() const {
  auto matchesEffects = [this](const EqualizerPreset &preset) {
    if (qAbs(preset.preampDb - m_effects.preampDb) > 0.01 ||
        preset.gains.size() != m_effects.gains.size()) {
      return false;
    }
    for (int band = 0; band < preset.gains.size(); ++band) {
      if (qAbs(preset.gains.at(band) - m_effects.gains.at(band)) > 0.01) {
        return false;
      }
    }
    return true;
  };

  // Keep the selected name when two presets happen to share the same curve.
  const int selected = m_presetCombo ? m_presetCombo->currentIndex() : -1;
  if (selected >= 0 && selected < m_presets.size() &&
      matchesEffects(m_presets.at(selected))) {
    return selected;
  }
  for (int i = 0; i < m_presets.size(); ++i) {
    if (matchesEffects(m_presets.at(i))) {
      return i;
    }
  }
  return -1;
}

EqualizerPreset EqualizerPanel::presetFromControls() const {
  EqualizerPreset preset;
  preset.name = m_presetCombo->currentText();
  preset.preampDb = m_effects.preampDb;
  preset.gains = m_effects.gains;
  return preset;
}

void EqualizerPanel::applyPreset(int index) {
  if (index < 0 || index >= m_presets.size()) {
    return;
  }
  const EqualizerPreset &preset = m_presets.at(index);
  m_effects.preampDb = preset.preampDb;
  m_effects.gains = preset.gains;
  syncSliders();
  updateGainLabels();
  updateSaveState();
  emit effectsChanged(m_effects);
}

void EqualizerPanel::reset() {
  m_effects = AudioEffects::flat();
  reloadPresets(QStringLiteral("Default"));
  syncSliders();
  updateGainLabels();
  updateSaveState();
  emit effectsChanged(m_effects);
}

void EqualizerPanel::saveAs() {
  bool accepted = false;
  const QString name =
      QInputDialog::getText(this, QStringLiteral("Save equalizer preset"),
                            QStringLiteral("Preset name:"), QLineEdit::Normal,
                            m_presetCombo->currentText(), &accepted)
          .trimmed();
  if (!accepted || name.isEmpty()) {
    return;
  }
  if (name.compare(QStringLiteral("Default"), Qt::CaseInsensitive) == 0) {
    showWarning(this, QStringLiteral("Name reserved"),
                QStringLiteral("\"Default\" always means the flat settings. "
                               "Choose another name."));
    return;
  }

  if (EqualizerPresets::contains(name, m_options.presetScope)) {
    if (!askConfirmation(
            this, QStringLiteral("Replace preset?"),
            QStringLiteral("\"%1\" already exists. Replace it with the current bands?").arg(name),
            QStringLiteral("Replace"), /*destructive=*/true)) {
      return;
    }
  }

  EqualizerPreset preset = presetFromControls();
  preset.name = name;
  if (!EqualizerPresets::save(preset, m_options.presetScope)) {
    showWarning(this, QStringLiteral("Preset not saved"),
                QStringLiteral("The preset file could not be written."));
    return;
  }
  reloadPresets(name);
  updateSaveState();
}

void EqualizerPanel::addHeaderWidget(QWidget *widget) {
  if (widget && m_headerLayout) {
    m_headerLayout->addWidget(widget);
  }
}

void EqualizerPanel::syncSliders() {
  const QSignalBlocker preampBlocker(m_preampSlider);
  m_preampSlider->setValue(qRound(m_effects.preampDb));
  if (m_curveGraph) {
    m_curveGraph->setGains(m_effects.gains);
  }
  updateLiveButtons();
}

void EqualizerPanel::updateGainLabels() {
  if (!m_gainLabels.isEmpty() && m_preampSlider) {
    m_gainLabels.at(0)->setText(gainText(m_preampSlider->value()));
  }
}

void EqualizerPanel::updateSaveState() {
  const int matchingIndex = matchingPresetIndex();
  if (m_presetCombo && m_presetCombo->currentIndex() != matchingIndex) {
    const QSignalBlocker blocker(m_presetCombo);
    m_presetCombo->setCurrentIndex(matchingIndex);
  }
  m_saveAsBtn->setEnabled(matchingIndex < 0);
}

} // namespace CommonUi

#include "equalizer_panel.moc"
