#include "common-qt/waveform_bar.h"

#include "common-qt/audio_peaks.h"
#include "common-qt/icons.h"
#include "common-qt/qt_queued_callable.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>

#include <QApplication>
#include <QFontDatabase>
#include <QFontInfo>
#include <QLinearGradient>
#include <QPainterPath>

namespace CommonUi {

namespace {

constexpr int kBarCount = 340;

QString formatTimestamp(qint64 ms) {
  if (ms <= 0) {
    return QStringLiteral("0:00");
  }
  const qint64 totalSeconds = ms / 1000;
  const qint64 minutes = totalSeconds / 60;
  const qint64 seconds = totalSeconds % 60;
  return QStringLiteral("%1:%2").arg(minutes).arg(seconds, 2, 10, QLatin1Char('0'));
}

}
void WaveformBar::clearCache(const QString &filePath) {
  AudioPeaks::clearCache(filePath);
}

WaveformBar::WaveformBar(QWidget *parent) : QWidget(parent) {
  // One worker, owned by the bar: the destructor cancels the decode and waits
  // for it, which the shared global pool cannot promise.
  m_pool = new QThreadPool(this);
  m_pool->setMaxThreadCount(1);
  setFixedHeight(76);
  setCursor(Qt::PointingHandCursor);
  setMouseTracking(true);

  m_applyBtn = new QPushButton(this);
  m_applyBtn->setIcon(
      Icons::themeIcon({"dialog-ok", "emblem-checked"}, QStyle::SP_DialogApplyButton));
  // The shared `success` control: a green fill lifting to its hover step, with
  // the icon re-inked for contrast. A glyph-sized box keeps the sheet's 2px
  // corner instead of the full control radius.
  setStyleVariant(m_applyBtn, StyleVariant::Success);
  setInstanceRadius(m_applyBtn, 2);
  m_applyBtn->setFixedSize(24, 24);
  m_applyBtn->hide();

  m_discardBtn = new QPushButton(this);
  m_discardBtn->setIcon(
      Icons::themeIcon({"window-close", "dialog-cancel"}, QStyle::SP_DialogCancelButton));
  setStyleVariant(m_discardBtn, StyleVariant::Danger);
  setInstanceRadius(m_discardBtn, 2);
  m_discardBtn->setFixedSize(24, 24);
  m_discardBtn->hide();

  connect(m_applyBtn, &QPushButton::clicked, this, &WaveformBar::applyEditsRequested);
  connect(m_discardBtn, &QPushButton::clicked, this, &WaveformBar::discardEditsRequested);
}

WaveformBar::~WaveformBar() {
  if (m_cancelToken) {
    m_cancelToken->store(true);
  }
  // The decode loop polls the token between reads. Drain it before QObject
  // teardown so no worker can race the widget's lifetime.
  m_pool->waitForDone();
}

void WaveformBar::setHasUnsavedEdits(bool has) {
  m_applyBtn->setVisible(has);
  m_discardBtn->setVisible(has);
}

void WaveformBar::setTimestampVisible(bool visible) {
  if (m_timestampVisible != visible) {
    m_timestampVisible = visible;
    update();
  }
}

QString WaveformBar::displayedTimestamp() const {
  const qint64 displayedMs =
      (m_hoverX >= 0 && m_durationMs > 0) ? positionAt(m_hoverX) : m_positionMs;
  return formatTimestamp(displayedMs);
}

void WaveformBar::setRangeSelectionEnabled(bool enabled) {
  m_rangeSelectionEnabled = enabled;
  if (!enabled) {
    clearSelectionRange();
  }
}

void WaveformBar::clearSelectionRange() {
  m_selectionStartMs = -1;
  m_selectionEndMs = -1;
  m_isSelecting = false;
  update();
}

void WaveformBar::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  if (m_discardBtn && m_applyBtn) {
    const int btnY = height() - 28;
    const int btnX = width() - 28;
    m_discardBtn->move(btnX, btnY);
    m_applyBtn->move(btnX - 28, btnY);
  }
}

void WaveformBar::setDuration(qint64 durationMs) {
  if (m_durationMs != durationMs) {
    m_durationMs = durationMs;
    update();
  }
}

void WaveformBar::setPosition(qint64 positionMs) {
  const bool dragCancelled =
      m_dragging && !QApplication::mouseButtons().testFlag(Qt::LeftButton);
  if (dragCancelled) {
    m_dragging = false;
    m_isSelecting = false;
    m_selectionStartMs = -1;
    m_selectionEndMs = -1;
  }
  if (m_positionMs != positionMs && !m_dragging) {
    m_positionMs = positionMs;
    update();
  } else if (dragCancelled) {
    update();
  }
}

void WaveformBar::setLoopPoints(qint64 aMs, qint64 bMs) {
  m_loopAMs = aMs;
  m_loopBMs = bMs;
  update();
}

void WaveformBar::setAudioFile(const QString &filePath) {
  if (m_loadedPath == filePath) {
    return;
  }
  m_loadedPath = filePath;
  m_peaks.clear();
  update();

  // A new file supersedes the previous decode, even one still running.
  if (m_cancelToken) {
    m_cancelToken->store(true);
  }
  m_cancelToken.reset();
  if (filePath.isEmpty()) {
    return;
  }

  auto cancelled = std::make_shared<std::atomic_bool>(false);
  m_cancelToken = cancelled;
  QPointer<WaveformBar> self(this);
  m_pool->start(
      QRunnable::create(detail::QtQueuedCallable{[self, cancelled, filePath]() {
        const QVector<float> peaks = computePeaks(filePath, cancelled);
        if (peaks.isEmpty() || !qApp) {
          return;
        }
        // qApp outlives the widget, so the delivery slot survives a window that
        // is closed while the decode is still running; the QPointer drops the
        // result.
        QMetaObject::invokeMethod(
            qApp, detail::QtQueuedCallable{[self, filePath, peaks]() {
              if (self && self->m_loadedPath == filePath) {
                self->m_peaks = peaks;
                self->update();
              }
            }},
            Qt::QueuedConnection);
      }}));
}

QVector<float> WaveformBar::computePeaks(const QString &filePath,
                                         const CancelToken &cancelled) {
  return AudioPeaks::compute(filePath, kBarCount, cancelled).peaks;
}

qint64 WaveformBar::positionAt(int x) const {
  if (m_durationMs <= 0 || width() <= 0) {
    return -1;
  }
  const double ratio = std::clamp(static_cast<double>(x) / static_cast<double>(width()), 0.0, 1.0);
  return static_cast<qint64>(ratio * m_durationMs);
}

void WaveformBar::handleSeekAt(int x) {
  const qint64 targetMs = positionAt(x);
  if (targetMs < 0) {
    return;
  }
  m_positionMs = targetMs;
  update();
  emit seekRequested(targetMs);
}

void WaveformBar::mousePressEvent(QMouseEvent *event) {
  if (event->button() == Qt::MiddleButton) {
    // Middle click feeds the A/B loop transition; it never seeks.
    event->accept();
    const qint64 targetMs = positionAt(event->pos().x());
    if (targetMs >= 0) {
      emit loopPointRequested(targetMs);
    }
  } else if (event->button() == Qt::LeftButton) {
    m_pressX = event->pos().x();
    m_pressTimeMs = QDateTime::currentMSecsSinceEpoch();
    m_selectionAnchorMs = positionAt(m_pressX);
    m_isSelecting = false;
    m_dragging = true;
    m_selectionStartMs = -1;
    m_selectionEndMs = -1;
    update();
  }
}

void WaveformBar::contextMenuEvent(QContextMenuEvent *event) {
  event->accept();
  const qint64 targetMs = positionAt(event->pos().x());
  const bool onSelection = m_rangeSelectionEnabled && m_selectionStartMs >= 0 &&
                           m_selectionEndMs > m_selectionStartMs &&
                           targetMs >= m_selectionStartMs && targetMs <= m_selectionEndMs;
  if (!onSelection) {
    // Outside a selection a right click is the host's track menu.
    emit trackMenuRequested(event->globalPos());
    return;
  }

  QMenu menu(this);
  auto *trimAct = menu.addAction(QStringLiteral("Trim Selection (Remove)"));
  auto *cropAct = menu.addAction(QStringLiteral("Crop Selection (Keep Only)"));
  auto *fadeInAct = menu.addAction(QStringLiteral("Fade In"));
  auto *fadeOutAct = menu.addAction(QStringLiteral("Fade Out"));

  QAction *result = menu.exec(event->globalPos());
  if (result == trimAct) {
    emit editRequested(QStringLiteral("Trim"), m_selectionStartMs, m_selectionEndMs);
  } else if (result == cropAct) {
    emit editRequested(QStringLiteral("Crop"), m_selectionStartMs, m_selectionEndMs);
  } else if (result == fadeInAct) {
    emit editRequested(QStringLiteral("Fade In"), m_selectionStartMs, m_selectionEndMs);
  } else if (result == fadeOutAct) {
    emit editRequested(QStringLiteral("Fade Out"), m_selectionStartMs, m_selectionEndMs);
  }
  clearSelectionRange();
}

void WaveformBar::mouseMoveEvent(QMouseEvent *event) {
  m_hoverX = event->pos().x();
  if (m_dragging && m_rangeSelectionEnabled) {
    if (std::abs(event->pos().x() - m_pressX) > 5) {
      m_isSelecting = true;
      const qint64 currentMs = positionAt(event->pos().x());
      m_selectionStartMs = std::min(m_selectionAnchorMs, currentMs);
      m_selectionEndMs = std::max(m_selectionAnchorMs, currentMs);
    }
  }
  update();
}

void WaveformBar::mouseReleaseEvent(QMouseEvent *event) {
  if (event->button() != Qt::LeftButton) {
    return;
  }
  m_dragging = false;
  if (m_isSelecting) {
    if (m_selectionStartMs >= 0 && m_selectionEndMs > m_selectionStartMs) {
      emit rangeSelected(m_selectionStartMs, m_selectionEndMs);
    }
    return;
  }
  if (QDateTime::currentMSecsSinceEpoch() - m_pressTimeMs < 500) {
    handleSeekAt(event->pos().x());
  }
}

void WaveformBar::leaveEvent(QEvent *) {
  m_hoverX = -1;
  update();
}

void WaveformBar::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);

  const QRect bounds = rect();
  paintInsetSurface(&painter, QRectF(bounds), themeColor(ColorRole::Surface), scalePx(3));

  const int w = width();
  const int h = height();
  const double dur = static_cast<double>(m_durationMs);

  const double currentRatio =
      dur > 0 ? std::clamp(static_cast<double>(m_positionMs) / dur, 0.0, 1.0) : 0.0;
  const int currentX = static_cast<int>(currentRatio * w);

  int xA = -1;
  int xB = -1;
  if (dur > 0 && m_loopAMs >= 0) {
    xA = static_cast<int>(std::clamp(static_cast<double>(m_loopAMs) / dur, 0.0, 1.0) * w);
  }
  if (dur > 0 && m_loopBMs >= 0) {
    xB = static_cast<int>(std::clamp(static_cast<double>(m_loopBMs) / dur, 0.0, 1.0) * w);
  }

  const QColor accent = themeColor(ColorRole::Accent);
  if (xA >= 0 && xB >= 0 && xB > xA) {
    QColor loopFill = accent;
    loopFill.setAlpha(65);
    painter.fillRect(QRect(xA, 0, xB - xA, h), loopFill);
  }

  if (m_selectionStartMs >= 0 && m_selectionEndMs > m_selectionStartMs && dur > 0) {
    const int x1 =
        static_cast<int>(std::clamp(static_cast<double>(m_selectionStartMs) / dur, 0.0, 1.0) * w);
    const int x2 =
        static_cast<int>(std::clamp(static_cast<double>(m_selectionEndMs) / dur, 0.0, 1.0) * w);
    QColor selectionFill = themeColor(ColorRole::Warning);
    selectionFill.setAlpha(50);
    painter.fillRect(QRect(x1, 0, x2 - x1, h), selectionFill);
  }

  const int numBars = !m_peaks.isEmpty() ? static_cast<int>(m_peaks.size()) : kBarCount;
  const double barSlot = static_cast<double>(w) / numBars;
  const double barWidth = std::max(1.0, barSlot * 0.75);

  const QColor activeColor = accent;
  const QColor inactiveColor(themeColor(ColorRole::Selection));

  const int centerY = h / 2;
  const int peakHalfHeight = static_cast<int>(h * 0.4);

  float maxPeak = 0.0f;
  for (const float peak : m_peaks) {
    maxPeak = std::max(maxPeak, peak);
  }
  const double peakScale = peakHalfHeight / (maxPeak > 0.0f ? maxPeak : 1.0f);

  for (int i = 0; i < numBars; ++i) {
    const double barX = i * barSlot;
    const float value = !m_peaks.isEmpty() ? m_peaks[i] : 0.18f;
    const int halfBar = std::max(2, static_cast<int>(value * peakScale));

    const bool played = barX <= currentX;
    painter.setPen(Qt::NoPen);
    painter.setBrush(played ? activeColor : inactiveColor);
    painter.drawRoundedRect(QRectF(barX, centerY - halfBar, barWidth, halfBar * 2), 0.8, 0.8);
  }

  if (m_hoverX >= 0 && m_hoverX != currentX) {
    QColor hoverInk = accent;
    hoverInk.setAlpha(90);
    painter.setPen(QPen(hoverInk, 1.0, Qt::DashLine));
    painter.drawLine(m_hoverX, 4, m_hoverX, h - 4);
  }

  painter.setPen(QPen(themeColor(ColorRole::PrimaryText), 1.8));
  painter.drawLine(currentX, 2, currentX, h - 2);

  const QColor loopMarkerColor(themeColor(ColorRole::Accent));
  if (xA >= 0) {
    painter.setPen(QPen(loopMarkerColor, 2.0));
    painter.drawLine(xA, 0, xA, h);
    QFont markerFont = painter.font();
    markerFont.setBold(true);
    markerFont.setPixelSize(11);
    painter.setFont(markerFont);
    painter.setPen(loopMarkerColor);
    painter.drawText(QRect(xA + 3, 2, 16, 14), Qt::AlignLeft, QStringLiteral("A"));
  }

  if (xB >= 0) {
    painter.setPen(QPen(loopMarkerColor, 2.0));
    painter.drawLine(xB, 0, xB, h);
    QFont markerFont = painter.font();
    markerFont.setBold(true);
    markerFont.setPixelSize(11);
    painter.setFont(markerFont);
    painter.setPen(loopMarkerColor);
    painter.drawText(QRect(xB - 14, 2, 16, 14), Qt::AlignLeft, QStringLiteral("B"));
  }

  if (m_timestampVisible) {
    const QString timestamp = displayedTimestamp();
    QFont timeFont(codeFontFamily());
    timeFont.setStyleHint(QFont::Monospace);
    if (!QFontInfo(timeFont).fixedPitch()) {
      timeFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    }
    timeFont.setPixelSize(std::max(9, scalePx(11)));
    timeFont.setBold(true);
    painter.setFont(timeFont);
    const int rightPad = scalePx(6);
    const int bottomPad = scalePx(4);
    const int textHeight = painter.fontMetrics().height();
    const int textWidth = painter.fontMetrics().horizontalAdvance(timestamp);
    const int visibleTextWidth = std::min(textWidth, std::max(0, w - rightPad));
    const QRect textRect(std::max(0, w - rightPad - visibleTextWidth),
                         std::max(0, h - bottomPad - textHeight), visibleTextWidth, textHeight);

    QColor backdrop = themeColor(ColorRole::Selection);
    backdrop.setAlpha(110);
    painter.setPen(Qt::NoPen);
    painter.setBrush(backdrop);
    const int horizontalPadding = scalePx(4);
    const int verticalPadding = scalePx(2);
    painter.drawRoundedRect(
        QRectF(textRect).adjusted(-horizontalPadding, -verticalPadding, horizontalPadding,
                                  verticalPadding),
        scalePx(4), scalePx(4));

    QColor timeColor = themeColor(ColorRole::PrimaryText);
    timeColor.setAlphaF(0.35);
    painter.setPen(timeColor);
    painter.drawText(textRect, Qt::AlignRight | Qt::AlignBottom, timestamp);
  }

}

}
