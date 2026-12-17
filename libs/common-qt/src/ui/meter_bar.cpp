#include "common-qt/meter_bar.h"
#include "common-qt/design_tokens.h"

#include <QAbstractAnimation>
#include <QFontMetricsF>
#include <QHideEvent>
#include <QLinearGradient>
#include <QPainter>
#include <QPropertyAnimation>
#include <QShowEvent>
#include <QSizePolicy>
#include <QtMath>

#include <algorithm>

namespace CommonUi {

namespace {

// A groove, not a band: thick enough for the radius to read, thin enough to
// stay a supporting detail under the caption.
constexpr int kBarThicknessPx = DesignTokens::Meter::Height;
constexpr int kCaptionGapPx = DesignTokens::Meter::CaptionGap;
constexpr int kCaptionElideMarginPx = 2;
constexpr qreal kSlideChunkFraction = 0.3;
constexpr int kSlideDurationMs = DesignTokens::Motion::DurationIndeterminateSlideMs;
constexpr int kPreferredWidthPx = DesignTokens::Meter::PreferredWidth;

// The chunk's top edge catches the light, the same rule the button style
// follows. Small enough to read as a face rather than a gradient.
constexpr int kFaceLightening = 112;

} // namespace

MeterBar::MeterBar(QWidget *parent) : QWidget(parent) {
  setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

void MeterBar::setRange(int minimum, int maximum) {
  if (maximum < minimum) {
    maximum = minimum;
  }
  m_minimum = minimum;
  m_maximum = maximum;
  // A wider range shrinks the same value's chunk, so the paint changes even
  // when the value itself does not.
  m_value = std::clamp(m_value, m_minimum, m_maximum);
  update();
}

void MeterBar::setValue(int value) {
  const int clamped = std::clamp(value, m_minimum, m_maximum);
  if (clamped == m_value) {
    return;
  }
  m_value = clamped;
  update();
}

qreal MeterBar::fraction() const {
  const int span = m_maximum - m_minimum;
  if (span <= 0) {
    return 0.0;
  }
  return std::clamp(qreal(m_value - m_minimum) / span, 0.0, 1.0);
}

void MeterBar::setCaption(const QString &caption) {
  if (m_caption == caption) {
    return;
  }
  m_caption = caption;
  // The caption owns a line of its own, so the hint height changes with it.
  updateGeometry();
  update();
}

void MeterBar::setFillRole(ColorRole role) {
  if (m_fillRole == role) {
    return;
  }
  m_fillRole = role;
  update();
}

void MeterBar::setIndeterminate(bool indeterminate) {
  if (m_indeterminate == indeterminate) {
    return;
  }
  m_indeterminate = indeterminate;
  if (m_indeterminate && isVisible()) {
    startSlide();
  } else {
    stopSlide();
  }
  update();
}

int MeterBar::barThickness() const { return scalePx(kBarThicknessPx); }

QRectF MeterBar::trackRect() const {
  const qreal thickness = barThickness();
  return QRectF(0.0, height() - thickness, width(), thickness);
}

QRectF MeterBar::captionRect() const {
  QFont captionFont = font();
  captionFont.setPixelSize(hintFontPixelSize());
  return QRectF(0.0, 0.0, width(), QFontMetricsF(captionFont).height());
}

QSize MeterBar::sizeHint() const {
  const int preferredHeight = m_caption.isEmpty()
                                  ? barThickness()
                                  : qCeil(captionRect().height()) + scalePx(kCaptionGapPx) +
                                        barThickness();
  return QSize(scalePx(kPreferredWidthPx), preferredHeight);
}

QSize MeterBar::minimumSizeHint() const {
  // The caption elides, so the bar itself only has to stay wide enough to read
  // as a filled track rather than a dot.
  return QSize(barThickness() * 4, sizeHint().height());
}

qreal MeterBar::chunkWidth(const QRectF &track) const {
  if (m_indeterminate) {
    return track.width() * kSlideChunkFraction;
  }
  const qreal full = track.width() * fraction();
  if (full <= 0.0) {
    return 0.0;
  }
  // A sliver keeps a non-zero value visible instead of rounding away to an
  // empty track.
  return std::min(track.width(), std::max(full, track.height()));
}

void MeterBar::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);

  const QRectF track = trackRect();
  const qreal radius = track.height() / 2.0;
  painter.setPen(Qt::NoPen);
  // Darker than the surrounding surface: depth by colour, with no shadow to
  // muddy a bar this thin.
  painter.setBrush(themeColor(ColorRole::PressedSurface));
  painter.drawRoundedRect(track, radius, radius);

  const qreal width = chunkWidth(track);
  if (width > 0.0) {
    QRectF chunk(track.left(), track.top(), std::min(width, track.width()), track.height());
    if (m_indeterminate) {
      chunk.moveLeft(track.left() + m_slidePosition * (track.width() - chunk.width()));
    }
    const QColor fill = themeColor(m_fillRole);
    QLinearGradient face(chunk.topLeft(), chunk.bottomLeft());
    face.setColorAt(0.0, fill.lighter(kFaceLightening));
    face.setColorAt(1.0, fill);
    painter.setBrush(face);
    painter.drawRoundedRect(chunk, radius, radius);
  }

  if (m_caption.isEmpty()) {
    return;
  }

  QFont captionFont = font();
  captionFont.setPixelSize(hintFontPixelSize());
  painter.setFont(captionFont);
  painter.setPen(themeColor(ColorRole::SecondaryText));
  const QFontMetricsF metrics(captionFont);
  const QRectF caption = captionRect().adjusted(kCaptionElideMarginPx, 0,
                                                -kCaptionElideMarginPx, 0);
  painter.drawText(caption, Qt::AlignRight | Qt::AlignVCenter,
                   metrics.elidedText(m_caption, Qt::ElideRight, caption.width()));
}

void MeterBar::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  if (m_indeterminate) {
    startSlide();
  }
}

void MeterBar::hideEvent(QHideEvent *event) {
  QWidget::hideEvent(event);
  stopSlide();
}

void MeterBar::setSlidePosition(qreal position) {
  if (qFuzzyCompare(m_slidePosition, position)) {
    return;
  }
  m_slidePosition = position;
  update();
}

void MeterBar::startSlide() {
  if (!m_slide) {
    m_slide = new QPropertyAnimation(this, "slidePosition", this);
    m_slide->setDuration(kSlideDurationMs);
    m_slide->setStartValue(0.0);
    m_slide->setEndValue(1.0);
    m_slide->setEasingCurve(QEasingCurve::InOutSine);
    m_slide->setLoopCount(-1);
  }
  if (m_slide->state() != QAbstractAnimation::Running) {
    m_slide->start();
  }
}

void MeterBar::stopSlide() {
  if (m_slide && m_slide->state() != QAbstractAnimation::Stopped) {
    m_slide->stop();
  }
  setSlidePosition(0.0);
}

}
