#include "clip_timeline_widget.h"

#include <common-qt/equalizer_button.h>
#include <common-qt/equalizer_panel.h>
#include <common-qt/icons.h>
#include <common-qt/popover_card.h>
#include <common-qt/snapshot_undo_command.h>
#include <common-qt/small_button.h>
#include <common-qt/text_utils.h>
#include <common-qt/theme.h>

#include <QContextMenuEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QIcon>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QResizeEvent>
#include <QStyle>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr int kTrackHeaderMinWidth = 88;
constexpr int kRulerHeight = 26;
constexpr int kClipHeaderHeight = 22;
constexpr int kScrollBarThickness = 10;
constexpr int kMinTrackHeight = 60;
constexpr int kDefaultTrackHeight = 112;
constexpr int kTrackResizeHitBand = 5;
constexpr int kTrackNameHeight = 18;
constexpr int kClipPadY = 3;
constexpr int kHandleWidth = 7;
constexpr double kSnapThresholdPx = 8.0;
constexpr double kMinPixelsPerSecond = 0.01;
constexpr double kMaxPixelsPerSecond = 8000.0;

const QIcon &trackMuteIcon(bool muted) {
  static const QIcon unmutedIcon = CommonUi::Icons::themeIcon(
      {QStringLiteral("audio-volume-high")}, QStyle::SP_MediaVolume);
  static const QIcon mutedIcon = CommonUi::Icons::themeIcon(
      {QStringLiteral("audio-volume-muted")}, QStyle::SP_MediaVolumeMuted);
  return muted ? mutedIcon : unmutedIcon;
}

QString formatTimecode(double seconds, bool showMillis) {
  if (seconds < 0.0) {
    seconds = 0.0;
  }
  const qint64 whole = static_cast<qint64>(seconds);
  const QString base = CommonUi::Text::formatClockSeconds(whole);
  if (!showMillis) {
    return base;
  }
  const int ms = qRound((seconds - static_cast<double>(whole)) * 1000.0) % 1000;
  return QStringLiteral("%1.%2").arg(base).arg(ms, 3, 10, QLatin1Char('0'));
}

double niceTickSeconds(double pixelsPerSecond) {
  const double candidates[] = {0.01, 0.02, 0.05, 0.1, 0.25, 0.5, 1.0, 2.0,
                               5.0,  10.0, 15.0, 30.0, 60.0, 120.0, 300.0};
  for (double step : candidates) {
    if (step * pixelsPerSecond >= 76.0) {
      return step;
    }
  }
  return 600.0;
}

int closestNodeIndex(const QList<StretchCurveNode> &nodes, double u) {
  if (nodes.isEmpty()) {
    return -1;
  }
  int best = 0;
  double bestDist = std::abs(nodes[0].position - u);
  for (int i = 1; i < nodes.size(); ++i) {
    const double dist = std::abs(nodes[i].position - u);
    if (dist < bestDist) {
      bestDist = dist;
      best = i;
    }
  }
  return best;
}

QPainterPath buildStretchCurvePath(const QList<QPointF> &pts, const QRectF &wr) {
  QPainterPath path;
  if (pts.isEmpty()) {
    return path;
  }
  const int n = pts.size();
  QList<qreal> h(std::max(1, n - 1), 1.0);
  QList<qreal> d(std::max(1, n - 1), 0.0);
  for (int i = 0; i < n - 1; ++i) {
    h[i] = std::max<qreal>(1e-3, pts[i + 1].x() - pts[i].x());
    d[i] = (pts[i + 1].y() - pts[i].y()) / h[i];
  }
  QList<qreal> m(n, 0.0);
  if (n >= 2) {
    m[0] = d[0];
    m[n - 1] = d[n - 2];
    for (int i = 1; i < n - 1; ++i) {
      if (d[i - 1] * d[i] > 0.0) {
        const qreal w1 = 2.0 * h[i] + h[i - 1];
        const qreal w2 = h[i] + 2.0 * h[i - 1];
        m[i] = (w1 + w2) / (w1 / d[i - 1] + w2 / d[i]);
      }
    }
  }

  path.moveTo(wr.left(), pts.first().y());
  path.lineTo(pts.first());
  for (int i = 0; i < n - 1; ++i) {
    const qreal dx = pts[i + 1].x() - pts[i].x();
    const QPointF c1(pts[i].x() + dx / 3.0, pts[i].y() + (m[i] * h[i]) / 3.0);
    const QPointF c2(pts[i + 1].x() - dx / 3.0, pts[i + 1].y() - (m[i + 1] * h[i]) / 3.0);
    path.cubicTo(c1, c2, pts[i + 1]);
  }
  path.lineTo(wr.right(), pts.last().y());
  return path;
}

} // namespace

ClipTimelineWidget::ClipTimelineWidget(TimelineDocument *timeline, QWidget *parent)
    : QWidget(parent), m_timeline(timeline) {
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setMinimumHeight(240);

  m_hScrollBar = new QScrollBar(Qt::Horizontal, this);
  connect(m_hScrollBar, &QScrollBar::valueChanged, this, [this](int value) {
    const qint64 sr = m_timeline ? m_timeline->sampleRate() : 48000;
    m_scrollOffsetFrames = qRound64((static_cast<double>(value) / m_pixelsPerSecond) * sr);
    update();
  });

  m_vScrollBar = new QScrollBar(Qt::Vertical, this);
  m_vScrollBar->hide();
  connect(m_vScrollBar, &QScrollBar::valueChanged, this, [this](int value) {
    m_verticalScrollPx = value;
    syncTrackControls();
    update();
  });

  if (m_timeline) {
    m_activeTrackId = m_timeline->defaultTrackId();
    connect(m_timeline, &TimelineDocument::timelineChanged, this, [this]() {
      m_cachedTrackHeaderWidth = -1;
      if (m_activeTrackId == 0 || !m_timeline->trackById(m_activeTrackId)) {
        m_activeTrackId = m_timeline->defaultTrackId();
        emit activeTrackChanged(m_activeTrackId);
      }
      if (m_dragMode != DragMode::None && m_dragClipId != 0 &&
          !m_timeline->clipById(m_dragClipId)) {
        m_dragMode = DragMode::None;
        m_dragClipId = 0;
        m_dragMoveIds.clear();
        m_dragMoveOrigins.clear();
        m_dragCustomFadeIndex = -1;
        m_dragActiveNodeIdx = -1;
      }
      QList<quint64> selected;
      for (quint64 clipId : m_selectedClipIds) {
        if (m_timeline->clipById(clipId)) {
          selected.append(clipId);
        }
      }
      quint64 primaryClipId = m_selectedClipId;
      if (!selected.contains(primaryClipId)) {
        if (!selected.isEmpty()) {
          primaryClipId = selected.first();
        } else if (!m_timeline->clips().isEmpty()) {
          primaryClipId = m_timeline->clips().first().id;
          selected.append(primaryClipId);
        } else {
          primaryClipId = 0;
        }
      }
      setClipSelection(selected, primaryClipId);
      QList<quint64> selectedTracks;
      for (quint64 trackId : m_selectionTrackIds) {
        if (m_timeline->trackById(trackId)) {
          selectedTracks.append(trackId);
        }
      }
      if (hasSelection() && selectedTracks.isEmpty() && m_activeTrackId != 0) {
        selectedTracks.append(m_activeTrackId);
      }
      if (selectedTracks != m_selectionTrackIds) {
        setSelection(m_selectionStartFrame, m_selectionEndFrame, selectedTracks);
      }
      updateScrollBars();
      syncTrackControls();
      update();
    });
  }

  syncTrackControls();
}

ClipTimelineWidget::~ClipTimelineWidget() {
  if (m_openEqPopover) {
    m_openEqPopover->removeEventFilter(this);
    delete m_openEqPopover;
    m_openEqPopover = nullptr;
  }
}

bool ClipTimelineWidget::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_openEqPopover && (event->type() == QEvent::Hide || event->type() == QEvent::Close)) {
    if (m_timeline && m_openEqTrackId != 0) {
      if (const AudioTrack *t = m_timeline->trackById(m_openEqTrackId)) {
        if (t->effects != m_openEqBeforeEffects) {
          m_timeline->commitTrackEffects(m_openEqTrackId, m_openEqBeforeEffects);
        }
      }
      m_openEqTrackId = 0;
      m_openEqPopover = nullptr;
      syncTrackControls();
    }
  }
  return QWidget::eventFilter(watched, event);
}

QSize ClipTimelineWidget::sizeHint() const {
  return QSize(900, 340);
}

QFont ClipTimelineWidget::trackLabelFont() const {
  QFont labelFont = font();
  labelFont.setPixelSize(CommonUi::scalePx(10));
  labelFont.setWeight(QFont::DemiBold);
  labelFont.setCapitalization(QFont::SmallCaps);
  return labelFont;
}

int ClipTimelineWidget::trackHeaderWidth() const {
  if (m_cachedTrackHeaderWidth >= 0) {
    return m_cachedTrackHeaderWidth;
  }
  const QFontMetrics metrics(trackLabelFont());
  int labelWidth = 0;
  if (m_timeline) {
    for (const AudioTrack &track : m_timeline->tracks()) {
      labelWidth = std::max(labelWidth, metrics.horizontalAdvance(track.name));
    }
  }
  m_cachedTrackHeaderWidth =
      std::max(CommonUi::scalePx(kTrackHeaderMinWidth), labelWidth + CommonUi::scalePx(16));
  return m_cachedTrackHeaderWidth;
}

std::optional<int> ClipTimelineWidget::trackBoundaryIndexAtY(int y) const {
  const QList<TrackLayout> layouts = computeTrackLayouts();
  const int hitBand = CommonUi::scalePx(kTrackResizeHitBand);
  std::optional<int> nearest;
  int nearestDistance = hitBand + 1;
  for (int i = 0; i < layouts.size(); ++i) {
    const int boundaryY = layouts.at(i).sectionRect.bottom() + 1;
    const int distance = std::abs(y - boundaryY);
    if (distance <= hitBand && distance < nearestDistance) {
      nearest = i;
      nearestDistance = distance;
    }
  }
  return nearest;
}

QRect ClipTimelineWidget::rulerRect() const {
  const int left = trackHeaderWidth();
  const int vBarW = m_vScrollBar->isVisibleTo(this) ? CommonUi::scalePx(kScrollBarThickness) : 0;
  return QRect(left, 0, std::max(0, width() - left - vBarW), CommonUi::scalePx(kRulerHeight));
}

QRect ClipTimelineWidget::tracksAreaRect() const {
  const int top = CommonUi::scalePx(kRulerHeight);
  const int vBarW = m_vScrollBar->isVisibleTo(this) ? CommonUi::scalePx(kScrollBarThickness) : 0;
  const int bottom = height() - CommonUi::scalePx(kScrollBarThickness);
  return QRect(0, top, std::max(0, width() - vBarW), std::max(0, bottom - top));
}

QRect ClipTimelineWidget::lanesAreaRect() const {
  const int left = trackHeaderWidth();
  const QRect area = tracksAreaRect();
  return QRect(left, area.top(), std::max(0, area.width() - left), area.height());
}

qint64 ClipTimelineWidget::xToFrame(double x) const {
  const QRect lanes = lanesAreaRect();
  const int sr = m_timeline ? m_timeline->sampleRate() : 48000;
  const double relSeconds = (x - lanes.left()) / m_pixelsPerSecond;
  return std::max<qint64>(0, m_scrollOffsetFrames + qRound64(relSeconds * sr));
}

double ClipTimelineWidget::frameToX(qint64 frame) const {
  const QRect lanes = lanesAreaRect();
  const int sr = m_timeline ? m_timeline->sampleRate() : 48000;
  const double relSeconds = static_cast<double>(frame - m_scrollOffsetFrames) / sr;
  return lanes.left() + relSeconds * m_pixelsPerSecond;
}

void ClipTimelineWidget::setLastPlayStartFrame(std::optional<qint64> frame) {
  if (frame.has_value() && m_timeline) {
    frame = std::clamp<qint64>(*frame, 0, m_timeline->totalFrames());
  }
  m_lastPlayStartFrame = frame;
  m_currentSeekAnchor = frame;
  update();
}

void ClipTimelineWidget::clearLastPlayStartFrame() {
  m_lastPlayStartFrame.reset();
  m_currentSeekAnchor.reset();
  update();
}

void ClipTimelineWidget::recordSeekAnchor(qint64 frame) {
  const qint64 maxFrame = m_timeline ? m_timeline->totalFrames() : 0;
  const qint64 clamped = std::clamp<qint64>(frame, 0, maxFrame);
  m_lastPlayStartFrame = clamped;
  m_currentSeekAnchor = clamped;
  update();
}

qint64 ClipTimelineWidget::displayedSelectionStartFrame() const {
  return m_dragMode == DragMode::MoveRange ? m_rangeMoveStartFrame + m_dragPreviewDeltaFrames
                                           : m_selectionStartFrame;
}

qint64 ClipTimelineWidget::displayedSelectionEndFrame() const {
  return m_dragMode == DragMode::MoveRange ? m_rangeMoveEndFrame + m_dragPreviewDeltaFrames
                                           : m_selectionEndFrame;
}

bool ClipTimelineWidget::beginRangeMoveIfSelected(quint64 trackId, qint64 frame,
                                                  Qt::KeyboardModifiers modifiers) {
  if ((modifiers & (Qt::ControlModifier | Qt::ShiftModifier)) != Qt::NoModifier ||
      !hasSelection() || !m_selectionTrackIds.contains(trackId) ||
      frame < m_selectionStartFrame || frame > m_selectionEndFrame) {
    return false;
  }
  m_dragMode = DragMode::MoveRange;
  m_dragAnchorFrame = frame;
  m_rangeMoveStartFrame = m_selectionStartFrame;
  m_rangeMoveEndFrame = m_selectionEndFrame;
  m_dragPreviewDeltaFrames = 0;
  m_dragMoveOccurred = false;
  m_snapGuideFrame.reset();
  setCursor(Qt::ClosedHandCursor);
  return true;
}

void ClipTimelineWidget::setPlayheadFrame(qint64 frame) {
  const qint64 maxFrame = m_timeline ? m_timeline->totalFrames() : 0;
  const qint64 clamped = std::clamp<qint64>(frame, 0, maxFrame);
  if (clamped == m_playheadFrame) {
    return;
  }
  const qint64 previousFrame = m_playheadFrame;
  m_playheadFrame = clamped;

  const QRect lanes = lanesAreaRect();
  const double x = frameToX(m_playheadFrame);
  if (lanes.width() > 40 && (x < lanes.left() || x > lanes.right())) {
    const int sr = m_timeline ? m_timeline->sampleRate() : 48000;
    const qint64 visibleFrames = qRound64((lanes.width() / m_pixelsPerSecond) * sr);
    m_scrollOffsetFrames = std::max<qint64>(0, m_playheadFrame - visibleFrames / 4);
    updateScrollBars();
    update();
    return;
  }

  // Playback moves the playhead every audio poll (40 Hz). Repaint only the
  // old and new playhead columns instead of the whole timeline, otherwise
  // the per-clip waveform painting starves the audio feed timer.
  constexpr int kPlayheadStripPad = 8;
  const auto repaintPlayheadStrip = [this](qreal frameX) {
    const int stripX = qRound(frameX) - kPlayheadStripPad;
    update(QRect(stripX, 0, 2 * kPlayheadStripPad + 1, height()));
  };
  repaintPlayheadStrip(frameToX(previousFrame));
  repaintPlayheadStrip(x);
}

void ClipTimelineWidget::selectClip(quint64 clipId) {
  setClipSelection(clipId == 0 ? QList<quint64>{} : QList<quint64>{clipId}, clipId);
}

void ClipTimelineWidget::setClipSelection(const QList<quint64> &clipIds,
                                          quint64 primaryClipId) {
  QList<quint64> selected;
  for (quint64 clipId : clipIds) {
    if (clipId != 0 && !selected.contains(clipId) &&
        (!m_timeline || m_timeline->clipById(clipId))) {
      selected.append(clipId);
    }
  }
  if (!selected.contains(primaryClipId)) {
    primaryClipId = selected.isEmpty() ? 0 : selected.first();
  }

  const bool changed = selected != m_selectedClipIds || primaryClipId != m_selectedClipId;
  if (!changed) {
    return;
  }

  m_selectedClipIds = selected;
  const bool primaryChanged = primaryClipId != m_selectedClipId;
  m_selectedClipId = primaryClipId;
  if (m_timeline && m_selectedClipId != 0) {
    if (const AudioClip *clip = m_timeline->clipById(m_selectedClipId)) {
      setActiveTrackId(clip->trackId);
    }
  }
  if (primaryChanged) {
    emit selectedClipChanged(m_selectedClipId);
  }
  emit selectedClipsChanged(m_selectedClipIds);
  update();
}

void ClipTimelineWidget::selectClipWithModifiers(quint64 clipId,
                                                 Qt::KeyboardModifiers modifiers) {
  QList<quint64> selected = m_selectedClipIds;
  if (modifiers & Qt::ControlModifier) {
    const int index = selected.indexOf(clipId);
    if (index >= 0) {
      selected.removeAt(index);
    } else {
      selected.append(clipId);
    }
  } else if ((modifiers & Qt::ShiftModifier) && !selected.contains(clipId)) {
    selected.append(clipId);
  }

  const quint64 primaryClipId =
      selected.contains(clipId) ? clipId
      : selected.contains(m_selectedClipId) ? m_selectedClipId
                                           : (selected.isEmpty() ? 0 : selected.last());
  setClipSelection(selected, primaryClipId);
}

void ClipTimelineWidget::setActiveTrackId(quint64 trackId) {
  if (trackId == 0 || m_activeTrackId == trackId) {
    return;
  }
  if (m_timeline && !m_timeline->trackById(trackId)) {
    return;
  }
  m_activeTrackId = trackId;
  emit activeTrackChanged(trackId);
  update();
}

quint64 ClipTimelineWidget::trackIdAt(const QPoint &pos) const {
  for (const TrackLayout &tl : computeTrackLayouts()) {
    if (tl.sectionRect.contains(pos)) {
      return tl.trackId;
    }
  }
  return 0;
}

qint64 ClipTimelineWidget::frameAt(const QPoint &pos) const {
  return xToFrame(pos.x());
}

void ClipTimelineWidget::setSelection(qint64 startFrame, qint64 endFrame) {
  QList<quint64> trackIds;
  if (m_activeTrackId != 0) {
    trackIds.append(m_activeTrackId);
  }
  setSelection(startFrame, endFrame, trackIds);
}

void ClipTimelineWidget::setSelection(qint64 startFrame, qint64 endFrame,
                                      const QList<quint64> &trackIds) {
  const qint64 maxFrame = m_timeline ? m_timeline->totalFrames() : 0;
  const qint64 s = std::clamp<qint64>(std::min(startFrame, endFrame), 0, maxFrame);
  const qint64 e = std::clamp<qint64>(std::max(startFrame, endFrame), s, maxFrame);
  QList<quint64> selectedTracks;
  for (quint64 trackId : trackIds) {
    if (trackId != 0 && !selectedTracks.contains(trackId) &&
        (!m_timeline || m_timeline->trackById(trackId))) {
      selectedTracks.append(trackId);
    }
  }
  if (e > s && selectedTracks.isEmpty() && m_activeTrackId != 0) {
    selectedTracks.append(m_activeTrackId);
  }
  if (s == m_selectionStartFrame && e == m_selectionEndFrame &&
      selectedTracks == m_selectionTrackIds) {
    return;
  }
  m_selectionStartFrame = s;
  m_selectionEndFrame = e;
  m_selectionTrackIds = std::move(selectedTracks);
  emit selectionChanged(s, e);
  update();
}

void ClipTimelineWidget::clearSelection() {
  setSelection(0, 0, {});
}

QList<quint64> ClipTimelineWidget::trackIdsForVerticalSelection(quint64 anchorTrackId,
                                                                 int y) const {
  const QList<TrackLayout> layouts = computeTrackLayouts();
  int anchorIndex = -1;
  for (int i = 0; i < layouts.size(); ++i) {
    if (layouts.at(i).trackId == anchorTrackId) {
      anchorIndex = i;
      break;
    }
  }
  if (anchorIndex < 0) {
    return anchorTrackId == 0 ? QList<quint64>{}
                              : QList<quint64>{anchorTrackId};
  }

  int targetIndex = anchorIndex;
  if (y > layouts.at(anchorIndex).sectionRect.center().y()) {
    for (int i = anchorIndex + 1; i < layouts.size(); ++i) {
      if (y < layouts.at(i).sectionRect.center().y()) {
        break;
      }
      targetIndex = i;
    }
  } else {
    for (int i = anchorIndex - 1; i >= 0; --i) {
      if (y > layouts.at(i).sectionRect.center().y()) {
        break;
      }
      targetIndex = i;
    }
  }

  const int first = std::min(anchorIndex, targetIndex);
  const int last = std::max(anchorIndex, targetIndex);
  QList<quint64> trackIds;
  for (int i = first; i <= last; ++i) {
    trackIds.append(layouts.at(i).trackId);
  }
  return trackIds;
}

void ClipTimelineWidget::setPixelsPerSecond(double pps, int anchorViewX) {
  const double next = std::clamp(pps, kMinPixelsPerSecond, kMaxPixelsPerSecond);
  if (std::abs(next - m_pixelsPerSecond) < 1e-6) {
    return;
  }

  const QRect lanes = lanesAreaRect();
  const int anchorX = anchorViewX >= lanes.left() ? anchorViewX : lanes.center().x();
  const qint64 anchorFrame = xToFrame(anchorX);
  const int sr = m_timeline ? m_timeline->sampleRate() : 48000;

  m_pixelsPerSecond = next;
  const double anchorSec = static_cast<double>(anchorX - lanes.left()) / m_pixelsPerSecond;
  m_scrollOffsetFrames = std::max<qint64>(0, anchorFrame - qRound64(anchorSec * sr));

  updateScrollBars();
  update();
}

void ClipTimelineWidget::zoomIn() {
  setPixelsPerSecond(m_pixelsPerSecond * 1.4);
}

void ClipTimelineWidget::zoomOut() {
  setPixelsPerSecond(m_pixelsPerSecond / 1.4);
}

void ClipTimelineWidget::zoomToFit() {
  const QRect lanes = lanesAreaRect();
  const double dur = m_timeline ? m_timeline->totalSeconds() : 0.0;
  if (lanes.width() <= 20 || dur <= 0.0) {
    return;
  }
  m_scrollOffsetFrames = 0;
  setPixelsPerSecond(std::max(kMinPixelsPerSecond, (lanes.width() - 24) / dur), lanes.left());
}

void ClipTimelineWidget::fitTracksToWindow() {
  if (!m_timeline) {
    return;
  }

  const QList<AudioTrack> tracks = m_timeline->tracks();
  if (tracks.isEmpty()) {
    return;
  }

  const ViewState before = viewState();
  ViewState after = before;
  const int availableH = tracksAreaRect().height();
  const int trackCount = static_cast<int>(tracks.size());
  const int targetTrackH = std::max(1, availableH / trackCount);
  const int remainder = std::max(0, availableH - trackCount * targetTrackH);
  for (int i = 0; i < trackCount; ++i) {
    after.trackHeights.insert(tracks.at(i).id, targetTrackH + (i < remainder ? 1 : 0));
  }
  after.verticalScrollPx = 0;
  after.scrollOffsetFrames = 0;

  const int totalTracksH = trackCount * targetTrackH + remainder;
  const bool needsVScroll = totalTracksH > availableH;
  const int vBarW = needsVScroll ? CommonUi::scalePx(kScrollBarThickness) : 0;
  const int lanesW = std::max(0, width() - trackHeaderWidth() - vBarW);
  const double duration = m_timeline->totalSeconds();
  if (lanesW > 20 && duration > 0.0) {
    after.pixelsPerSecond = std::clamp((lanesW - 24) / duration,
                                       kMinPixelsPerSecond, kMaxPixelsPerSecond);
  }

  if (after.pixelsPerSecond == before.pixelsPerSecond &&
      after.scrollOffsetFrames == before.scrollOffsetFrames &&
      after.verticalScrollPx == before.verticalScrollPx &&
      after.trackHeights == before.trackHeights) {
    return;
  }

  const QPointer<ClipTimelineWidget> guard(this);
  m_timeline->undoStack()->push(new CommonUi::SnapshotUndoCommand<ViewState>(
      before, after,
      [guard](const ViewState &state) {
        if (guard) {
          guard->applyViewState(state);
        }
      },
      QStringLiteral("Fit tracks to window"), {}, /*applyOnFirstRedo=*/true));
}

void ClipTimelineWidget::resetTrackHeights() {
  if (!m_timeline || m_timeline->tracks().isEmpty()) {
    return;
  }

  const ViewState before = viewState();
  ViewState after = before;
  after.trackHeights.clear();
  after.verticalScrollPx = 0;
  if (after.trackHeights == before.trackHeights &&
      after.verticalScrollPx == before.verticalScrollPx) {
    return;
  }

  const QPointer<ClipTimelineWidget> guard(this);
  m_timeline->undoStack()->push(new CommonUi::SnapshotUndoCommand<ViewState>(
      before, after,
      [guard](const ViewState &state) {
        if (guard) {
          guard->applyViewState(state);
        }
      },
      QStringLiteral("Reset track heights"), {}, /*applyOnFirstRedo=*/true));
}

void ClipTimelineWidget::zoomToSelection() {
  if (!hasSelection() || !m_timeline) {
    return;
  }
  const QRect lanes = lanesAreaRect();
  const double dur =
      static_cast<double>(m_selectionEndFrame - m_selectionStartFrame) / m_timeline->sampleRate();
  if (lanes.width() <= 20 || dur <= 0.001) {
    return;
  }
  m_scrollOffsetFrames = m_selectionStartFrame;
  setPixelsPerSecond((lanes.width() - 20) / dur, lanes.left());
}

void ClipTimelineWidget::toggleClipPitchCurve(quint64 clipId) {
  if (!m_timeline) {
    return;
  }
  const AudioClip *clip = m_timeline->clipById(clipId);
  if (!clip) {
    return;
  }
  const CurveMode next = (clip->activeCurve == CurveMode::Pitch) ? CurveMode::None : CurveMode::Pitch;
  m_timeline->setClipCurveMode(clipId, next);
}

void ClipTimelineWidget::toggleClipTempoCurve(quint64 clipId) {
  if (!m_timeline) {
    return;
  }
  const AudioClip *clip = m_timeline->clipById(clipId);
  if (!clip) {
    return;
  }
  const CurveMode next = (clip->activeCurve == CurveMode::Tempo) ? CurveMode::None : CurveMode::Tempo;
  m_timeline->setClipCurveMode(clipId, next);
}

void ClipTimelineWidget::updateScrollBars() {
  const int hBarH = CommonUi::scalePx(kScrollBarThickness);
  const int vBarW = CommonUi::scalePx(kScrollBarThickness);
  const int headerW = trackHeaderWidth();
  const int rulerH = CommonUi::scalePx(kRulerHeight);

  const QList<AudioTrack> tracks = m_timeline ? m_timeline->tracks() : QList<AudioTrack>{};
  const int availH = std::max(0, height() - rulerH - hBarH);
  int totalV = 0;
  for (const AudioTrack &t : tracks) {
    totalV += m_trackHeights.value(t.id, CommonUi::scalePx(kDefaultTrackHeight));
  }
  const int maxV = std::max(0, totalV - availH);

  m_vScrollBar->setVisible(maxV > 0);
  m_vScrollBar->setGeometry(width() - vBarW, rulerH, vBarW, availH);
  {
    const QSignalBlocker blocker(m_vScrollBar);
    m_vScrollBar->setRange(0, maxV);
    m_vScrollBar->setPageStep(std::max(1, availH));
    m_verticalScrollPx = std::clamp(m_verticalScrollPx, 0, maxV);
    m_vScrollBar->setValue(m_verticalScrollPx);
  }

  const int activeVBarW = (maxV > 0) ? vBarW : 0;
  m_hScrollBar->setGeometry(headerW, height() - hBarH,
                            std::max(0, width() - headerW - activeVBarW), hBarH);

  const QRect lanes = lanesAreaRect();
  const double totalSec = m_timeline ? m_timeline->totalSeconds() : 0.0;
  const int totalPx = qRound(totalSec * m_pixelsPerSecond) + 60;
  const int pagePx = std::max(1, lanes.width());
  const int maxScroll = std::max(0, totalPx - pagePx);

  const int sr = m_timeline ? m_timeline->sampleRate() : 48000;
  const int currentPx = qRound((static_cast<double>(m_scrollOffsetFrames) / sr) * m_pixelsPerSecond);

  const QSignalBlocker blocker(m_hScrollBar);
  m_hScrollBar->setRange(0, maxScroll);
  m_hScrollBar->setPageStep(pagePx);
  m_hScrollBar->setValue(std::clamp(currentPx, 0, maxScroll));
}

void ClipTimelineWidget::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  updateScrollBars();
  syncTrackControls();
}

void ClipTimelineWidget::changeEvent(QEvent *event) {
  switch (event->type()) {
  case QEvent::FontChange:
  case QEvent::ApplicationFontChange:
  case QEvent::StyleChange:
  case QEvent::ThemeChange:
  case QEvent::ScreenChangeInternal:
    m_cachedTrackHeaderWidth = -1;
    break;
  default:
    break;
  }
  QWidget::changeEvent(event);
}

QList<ClipTimelineWidget::TrackLayout> ClipTimelineWidget::computeTrackLayouts() const {
  QList<TrackLayout> layouts;
  const QList<AudioTrack> tracks = m_timeline ? m_timeline->tracks() : QList<AudioTrack>{};
  if (tracks.isEmpty()) {
    return layouts;
  }

  const QRect area = tracksAreaRect();
  const int headerW = trackHeaderWidth();
  const int padY = CommonUi::scalePx(kClipPadY);
  const int hdrH = CommonUi::scalePx(kClipHeaderHeight);
  const int nameH = CommonUi::scalePx(kTrackNameHeight);

  int y = area.top() - m_verticalScrollPx;
  for (const AudioTrack &track : tracks) {
    const int trackH = m_trackHeights.value(track.id, CommonUi::scalePx(kDefaultTrackHeight));
    TrackLayout tl;
    tl.trackId = track.id;
    tl.sectionRect = QRect(2, y, std::max(0, area.width() - 4), trackH);
    tl.headerRect = QRect(2, y, std::max(0, headerW - 2), trackH);
    tl.laneRect = QRect(headerW, y, std::max(0, area.width() - headerW - 2), trackH);
    tl.nameRect = QRect(tl.headerRect.left() + CommonUi::scalePx(6),
                        y + CommonUi::scalePx(4),
                        std::max(0, tl.headerRect.width() - CommonUi::scalePx(12)), nameH);
    tl.waveTop = tl.laneRect.top() + padY + hdrH;
    tl.waveBottom = tl.laneRect.bottom() - padY;
    layouts.append(tl);
    y += trackH;
  }
  return layouts;
}

ClipTimelineWidget::ViewState ClipTimelineWidget::viewState() const {
  return {m_pixelsPerSecond, m_scrollOffsetFrames, m_verticalScrollPx, m_trackHeights};
}

void ClipTimelineWidget::applyViewState(const ViewState &state) {
  m_pixelsPerSecond = state.pixelsPerSecond;
  m_scrollOffsetFrames = state.scrollOffsetFrames;
  m_verticalScrollPx = state.verticalScrollPx;
  m_trackHeights = state.trackHeights;
  updateScrollBars();
  syncTrackControls();
  update();
}

void ClipTimelineWidget::syncTrackControls() {
  if (!m_timeline) {
    return;
  }

  const QList<TrackLayout> trackLayouts = computeTrackLayouts();
  QSet<quint64> liveIds;
  for (const TrackLayout &tl : trackLayouts) {
    liveIds.insert(tl.trackId);
  }

  for (auto it = m_trackControls.begin(); it != m_trackControls.end();) {
    if (!liveIds.contains(it.key())) {
      delete it.value().muteBtn;
      delete it.value().eqBtn;
      it = m_trackControls.erase(it);
    } else {
      ++it;
    }
  }

  const QRect area = tracksAreaRect();
  const int btnW = CommonUi::scalePx(32);
  const int btnH = CommonUi::smallControlHeight();
  const int gap = CommonUi::scalePx(4);

  for (const TrackLayout &tl : trackLayouts) {
    const AudioTrack *track = m_timeline->trackById(tl.trackId);
    if (!track) {
      continue;
    }

    TrackControls &ctrl = m_trackControls[tl.trackId];
    if (!ctrl.muteBtn) {
      ctrl.muteBtn = new CommonUi::SmallButton(QString(), this);
      ctrl.muteBtn->setObjectName(QStringLiteral("trackMuteButton"));
      ctrl.muteBtn->setCheckable(true);
      ctrl.muteBtn->setProperty("trackId", QVariant::fromValue(tl.trackId));
      connect(ctrl.muteBtn, &QPushButton::clicked, this, [this, id = tl.trackId](bool checked) {
        setActiveTrackId(id);
        if (m_timeline) {
          m_timeline->setTrackMuted(id, checked);
        }
      });
    }
    if (!ctrl.eqBtn) {
      ctrl.eqBtn = new CommonUi::EqualizerButton(this);
      ctrl.eqBtn->setObjectName(QStringLiteral("trackEqualizerButton"));
      ctrl.eqBtn->setCheckable(true);
      ctrl.eqBtn->setProperty("trackId", QVariant::fromValue(tl.trackId));
      connect(ctrl.eqBtn, &QPushButton::clicked, this, [this, id = tl.trackId]() {
        setActiveTrackId(id);
        openTrackEqualizer(id);
      });
    }

    const int totalW = btnW * 2 + gap;
    const int x0 = tl.headerRect.left() + std::max(2, (tl.headerRect.width() - totalW) / 2);
    const int controlsTop = tl.nameRect.bottom() + CommonUi::scalePx(4);
    const int controlsHeight = std::max(0, tl.headerRect.bottom() - controlsTop + 1);
    const int y0 = controlsTop + std::max(0, (controlsHeight - btnH) / 2);
    ctrl.muteBtn->setGeometry(x0, y0, btnW, btnH);
    ctrl.eqBtn->setGeometry(x0 + btnW + gap, y0, btnW, btnH);

    const bool inBounds = (y0 >= area.top()) && (y0 + btnH <= area.bottom());
    ctrl.muteBtn->setVisible(inBounds);
    ctrl.eqBtn->setVisible(inBounds);

    const QSignalBlocker muteBlocker(ctrl.muteBtn);
    ctrl.muteBtn->setChecked(track->muted);
    ctrl.muteBtn->setIcon(trackMuteIcon(track->muted));
    ctrl.muteBtn->setToolTip(track->muted ? QStringLiteral("Unmute track")
                                          : QStringLiteral("Mute track"));
    if (track->muted) {
      CommonUi::setStyleVariant(ctrl.muteBtn, CommonUi::StyleVariant::Danger);
    } else {
      CommonUi::clearStyleVariant(ctrl.muteBtn);
    }

    const QSignalBlocker eqBlocker(ctrl.eqBtn);
    ctrl.eqBtn->setChangesPending(!track->effects.isDefault());
    ctrl.eqBtn->setChecked(m_openEqTrackId == tl.trackId);
    ctrl.eqBtn->setToolTip(track->effects.isDefault()
                               ? QStringLiteral("Track equalizer")
                               : QStringLiteral("Track equalizer (modified)"));
  }
}

void ClipTimelineWidget::openTrackEqualizer(quint64 trackId) {
  if (!m_timeline) {
    return;
  }
  const AudioTrack *track = m_timeline->trackById(trackId);
  if (!track || !m_trackControls.contains(trackId)) {
    return;
  }
  CommonUi::EqualizerButton *eqBtn = m_trackControls.value(trackId).eqBtn;
  if (!eqBtn) {
    return;
  }

  if (m_openEqPopover) {
    m_openEqPopover->removeEventFilter(this);
    m_openEqPopover->deleteLater();
    m_openEqPopover = nullptr;
  }

  m_openEqBeforeEffects = track->effects;
  m_openEqTrackId = trackId;
  syncTrackControls();

  auto *popover = new CommonUi::PopoverCard(this);
  popover->setObjectName(QStringLiteral("trackEqualizerPopover"));
  popover->setAttribute(Qt::WA_DeleteOnClose);
  popover->installEventFilter(this);
  m_openEqPopover = popover;

  auto *layout = new QVBoxLayout(popover);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  CommonUi::EqualizerPanel::Options eqOptions;
  eqOptions.showTempo = false;
  eqOptions.showPitch = false;
  eqOptions.showDownload = false;

  auto *panel = new CommonUi::EqualizerPanel(track->effects, eqOptions, popover);
  panel->setObjectName(QStringLiteral("trackEqualizerPanel"));
  layout->addWidget(panel);

  const QSize hint = panel->sizeHint();
  popover->setFixedSize(hint);

  connect(panel, &CommonUi::EqualizerPanel::effectsChanged, this,
          [this, trackId](const CommonUi::AudioEffects &effects) {
            if (m_timeline) {
              m_timeline->setTrackEffects(trackId, effects, /*undoable=*/false);
            }
          });

  const QPoint anchor = eqBtn->mapToGlobal(QPoint(eqBtn->width() + 4, 0));
  popover->showAt(anchor);
}

QList<ClipTimelineWidget::ClipLayout> ClipTimelineWidget::computeClipLayouts() const {
  QList<ClipLayout> layouts;
  if (!m_timeline) {
    return layouts;
  }

  const QList<TrackLayout> trackLayouts = computeTrackLayouts();
  const QList<AudioTrack> tracks = m_timeline->tracks();
  const int trackCount = static_cast<int>(tracks.size());
  QHash<quint64, TrackLayout> byTrack;
  QHash<quint64, int> trackIndexById;
  for (const TrackLayout &tl : trackLayouts) {
    byTrack.insert(tl.trackId, tl);
  }
  for (int i = 0; i < trackCount; ++i) {
    trackIndexById.insert(tracks.at(i).id, i);
  }
  const quint64 fallbackTrack = trackLayouts.isEmpty() ? 0 : trackLayouts.first().trackId;
  const int padY = CommonUi::scalePx(kClipPadY);
  const int hdrH = CommonUi::scalePx(kClipHeaderHeight);

  for (const AudioClip &clip : m_timeline->clips()) {
    quint64 trackId = byTrack.contains(clip.trackId) ? clip.trackId : fallbackTrack;
    qint64 startF = clip.timelineStartFrame;
    qint64 countF = clip.timelineFrameCount();
    qint64 fadeInF = clip.fadeInFrames;
    qint64 fadeOutF = clip.fadeOutFrames;
    double fadeInInt = clip.fadeInIntensity;
    double fadeOutInt = clip.fadeOutIntensity;
    QList<ClipFadeRegion> customFades = clip.customFades;

    if (m_dragMode == DragMode::MoveClip && m_dragMoveOrigins.contains(clip.id)) {
      const ClipMoveOrigin origin = m_dragMoveOrigins.value(clip.id);
      startF = origin.timelineStartFrame + m_dragPreviewDeltaFrames;
      const int originTrackIndex = trackIndexById.value(origin.trackId, -1);
      if (originTrackIndex >= 0 && !tracks.isEmpty()) {
        const int targetTrackIndex =
            std::clamp(originTrackIndex + m_dragPreviewTrackDelta, 0, trackCount - 1);
        trackId = tracks.at(targetTrackIndex).id;
      }
    } else if (m_dragMode != DragMode::None && clip.id == m_dragClipId) {
      if (m_dragMode == DragMode::TrimLeft || m_dragMode == DragMode::TrimRight) {
        startF = m_dragPreviewStart;
        countF = clip.hasStretch()
                     ? std::max<qint64>(1, qRound64(m_dragPreviewSourceCount / clip.tempoRatio))
                     : m_dragPreviewSourceCount;
      } else if (m_dragMode == DragMode::FadeIn) {
        fadeInF = m_dragPreviewFadeIn;
        fadeInInt = m_dragPreviewFadeIntensity;
      } else if (m_dragMode == DragMode::FadeOut) {
        fadeOutF = m_dragPreviewFadeOut;
        fadeOutInt = m_dragPreviewFadeIntensity;
      } else if (m_dragMode == DragMode::CustomFade && m_dragCustomFadeIndex >= 0 &&
                 m_dragCustomFadeIndex < customFades.size()) {
        customFades[m_dragCustomFadeIndex].startFrame = m_dragPreviewFadeIn;
        customFades[m_dragCustomFadeIndex].endFrame = m_dragPreviewFadeOut;
        customFades[m_dragCustomFadeIndex].intensity = m_dragPreviewFadeIntensity;
      }
    }

    if (!byTrack.contains(trackId)) {
      continue;
    }
    const TrackLayout &tl = byTrack[trackId];
    const qreal top = tl.laneRect.top() + padY;
    const qreal bottom = tl.laneRect.bottom() - padY;
    if (bottom <= top + hdrH) {
      continue;
    }

    const qreal x1 = frameToX(startF);
    const qreal x2 = std::max(x1 + 4.0, frameToX(startF + countF));

    ClipLayout cl;
    cl.clipId = clip.id;
    cl.trackId = trackId;
    cl.stackOrder = clip.stackOrder;
    cl.outerRect = QRectF(x1, top, x2 - x1, bottom - top);
    cl.headerRect = QRectF(x1, top, x2 - x1, hdrH);
    const qreal btnH = hdrH - 6.0;
    const qreal btnY = top + 3.0;
    const qreal btnW = std::min<qreal>(CommonUi::scalePx(18), std::max<qreal>(14.0, (x2 - x1) * 0.12));
    constexpr qreal btnGap = 3.0;
    const qreal availW = x2 - x1;

    if (availW >= CommonUi::scalePx(72)) {
      cl.muteButtonRect = QRectF(x2 - btnW - 4.0, btnY, btnW, btnH);
      cl.tempoButtonRect = QRectF(cl.muteButtonRect.left() - btnW - btnGap, btnY, btnW, btnH);
      cl.pitchButtonRect = QRectF(cl.tempoButtonRect.left() - btnW - btnGap, btnY, btnW, btnH);
    } else if (availW >= CommonUi::scalePx(48)) {
      cl.muteButtonRect = QRectF(x2 - btnW - 4.0, btnY, btnW, btnH);
      cl.tempoButtonRect = QRectF(cl.muteButtonRect.left() - btnW - btnGap, btnY, btnW, btnH);
      cl.pitchButtonRect = QRectF();
    } else if (availW >= CommonUi::scalePx(24)) {
      cl.muteButtonRect = QRectF(x2 - btnW - 4.0, btnY, btnW, btnH);
      cl.tempoButtonRect = QRectF();
      cl.pitchButtonRect = QRectF();
    } else {
      cl.muteButtonRect = QRectF();
      cl.tempoButtonRect = QRectF();
      cl.pitchButtonRect = QRectF();
    }
    qreal titleRight = x2;
    if (cl.pitchButtonRect.isValid()) {
      titleRight = cl.pitchButtonRect.left();
    } else if (cl.tempoButtonRect.isValid()) {
      titleRight = cl.tempoButtonRect.left();
    } else if (cl.muteButtonRect.isValid()) {
      titleRight = cl.muteButtonRect.left();
    }
    const qreal titleLeft = x1 + 8.0;
    cl.titleRect = QRectF(titleLeft, top, std::max<qreal>(0.0, titleRight - titleLeft - 4.0),
                          hdrH);
    cl.waveRect = QRectF(x1, top + hdrH, x2 - x1, bottom - (top + hdrH));
    cl.leftTrimRect = QRectF(x1 - 2.0, top + hdrH, kHandleWidth + 2.0, cl.waveRect.height());
    cl.rightTrimRect =
        QRectF(x2 - kHandleWidth, top + hdrH, kHandleWidth + 2.0, cl.waveRect.height());

    const qreal fadeInX = frameToX(startF + fadeInF);
    const qreal fadeOutX = frameToX(startF + countF - fadeOutF);
    const qreal handleS = CommonUi::scalePx(12);
    cl.fadeInHandleRect = QRectF(fadeInX - handleS / 2.0, cl.waveRect.top(), handleS, handleS);
    cl.fadeOutHandleRect = QRectF(fadeOutX - handleS / 2.0, cl.waveRect.top(), handleS, handleS);

    if (fadeInF > 0 && fadeInX > cl.waveRect.left() + 1.0) {
      const qreal depthY =
          std::max(cl.waveRect.top() + CommonUi::scalePx(10),
                   cl.waveRect.top() + std::clamp(fadeInInt, 0.0, 1.0) * cl.waveRect.height());
      cl.fadeInPoly << QPointF(cl.waveRect.left(), cl.waveRect.top())
                    << QPointF(fadeInX, cl.waveRect.top())
                    << QPointF(cl.waveRect.left(), depthY);
    }
    if (fadeOutF > 0 && cl.waveRect.right() - fadeOutX > 1.0) {
      const qreal depthY =
          std::max(cl.waveRect.top() + CommonUi::scalePx(10),
                   cl.waveRect.top() + std::clamp(fadeOutInt, 0.0, 1.0) * cl.waveRect.height());
      cl.fadeOutPoly << QPointF(fadeOutX, cl.waveRect.top())
                     << QPointF(cl.waveRect.right(), cl.waveRect.top())
                     << QPointF(cl.waveRect.right(), depthY);
    }
    for (const ClipFadeRegion &reg : customFades) {
      const qreal rx1 = frameToX(startF + reg.startFrame);
      const qreal rx2 = frameToX(startF + reg.endFrame);
      if (rx2 - rx1 > 1.0) {
        const qreal depthY =
            std::max(cl.waveRect.top() + CommonUi::scalePx(10),
                     cl.waveRect.top() + std::clamp(reg.intensity, 0.0, 1.0) * cl.waveRect.height());
        QPolygonF poly;
        poly << QPointF(rx1, cl.waveRect.top()) << QPointF(rx2, cl.waveRect.top())
             << QPointF(reg.fadeIn ? rx1 : rx2, depthY);
        cl.customFadePolys.append(poly);
      } else {
        cl.customFadePolys.append(QPolygonF());
      }
    }
    layouts.append(cl);
  }
  std::stable_sort(layouts.begin(), layouts.end(),
                   [](const ClipLayout &a, const ClipLayout &b) {
                     return a.stackOrder < b.stackOrder;
                   });
  return layouts;
}

QList<ClipTimelineWidget::ClipLayout>
ClipTimelineWidget::clipLayoutsAt(const QPoint &pos) const {
  const QList<ClipLayout> layouts = computeClipLayouts();
  QList<ClipLayout> hits;
  for (auto it = layouts.crbegin(); it != layouts.crend(); ++it) {
    if (it->outerRect.contains(pos)) {
      hits.append(*it);
    }
  }
  std::stable_sort(hits.begin(), hits.end(), [this](const ClipLayout &a,
                                                    const ClipLayout &b) {
    return m_selectedClipIds.contains(a.clipId) &&
           !m_selectedClipIds.contains(b.clipId);
  });
  return hits;
}

void ClipTimelineWidget::paintEvent(QPaintEvent *event) {
  const QRect paintRect = event->rect();
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);

  const QColor windowBg = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
  painter.fillRect(paintRect, windowBg);

  const QRect ruler = rulerRect();
  if (ruler.intersects(paintRect)) {
    drawRuler(painter, ruler);
  }

  const QRect tracksArea = tracksAreaRect();
  const QRect lanesArea = lanesAreaRect();
  const QList<TrackLayout> trackLayouts = computeTrackLayouts();
  const QList<ClipLayout> clipLayouts = computeClipLayouts();

  painter.save();
  painter.setClipRect(tracksArea);
  for (const TrackLayout &tl : trackLayouts) {
    if (!tl.sectionRect.intersects(paintRect)) {
      continue;
    }
    if (const AudioTrack *track = m_timeline->trackById(tl.trackId)) {
      drawTrackSection(painter, *track, tl);
    }
  }
  painter.restore();

  painter.save();
  painter.setClipRect(lanesArea);

  for (const TrackLayout &tl : trackLayouts) {
    if (!tl.laneRect.intersects(paintRect)) {
      continue;
    }
    painter.save();
    painter.setClipRect(tl.laneRect.intersected(lanesArea));

    for (const ClipLayout &cl : clipLayouts) {
      if (cl.trackId != tl.trackId) {
        continue;
      }
      if (const AudioClip *clip = m_timeline->clipById(cl.clipId)) {
        drawClip(painter, *clip, cl, tl.laneRect, paintRect);
      }
    }
    drawCrossjoinOverlaps(painter, tl, clipLayouts);

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::Accent),
                        CommonUi::scalePx(2)));
    for (const ClipLayout &cl : clipLayouts) {
      if (cl.trackId == tl.trackId && m_selectedClipIds.contains(cl.clipId)) {
        painter.drawRoundedRect(cl.outerRect.adjusted(1.0, 1.0, -1.0, -1.0),
                                CommonUi::scalePx(5), CommonUi::scalePx(5));
      }
    }

    if (hasSelection() && m_selectionTrackIds.contains(tl.trackId)) {
      const qreal sx1 = std::max<qreal>(tl.laneRect.left(),
                                        frameToX(displayedSelectionStartFrame()));
      const qreal sx2 = std::min<qreal>(tl.laneRect.right(),
                                        frameToX(displayedSelectionEndFrame()));
      if (sx2 > sx1) {
        QColor selColor = CommonUi::themeColor(CommonUi::ColorRole::Accent);
        selColor.setAlpha(48);
        painter.fillRect(QRectF(sx1, tl.laneRect.top(), sx2 - sx1, tl.laneRect.height()),
                         selColor);
        painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::Accent), 1.0));
        painter.drawLine(QPointF(sx1, tl.laneRect.top()), QPointF(sx1, tl.laneRect.bottom()));
        painter.drawLine(QPointF(sx2, tl.laneRect.top()), QPointF(sx2, tl.laneRect.bottom()));
      }
    }

    painter.restore();
  }

  if (m_timeline && m_timeline->isEmpty() && !trackLayouts.isEmpty() &&
      trackLayouts.first().laneRect.intersects(paintRect)) {
    painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));
    painter.drawText(
        trackLayouts.first().laneRect, Qt::AlignCenter,
        QStringLiteral("Open an audio file (Ctrl+O) or drop MP3 / WAV / FLAC files here"));
  }

  if (m_snapGuideFrame.has_value()) {
    const qreal snapX = frameToX(*m_snapGuideFrame);
    if (snapX >= lanesArea.left() && snapX <= lanesArea.right()) {
      painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::Warning), 1.5, Qt::DashLine));
      painter.drawLine(QPointF(snapX, lanesArea.top()), QPointF(snapX, lanesArea.bottom()));
    }
  }

  if (m_lastPlayStartFrame.has_value()) {
    const qreal lastStartX = frameToX(*m_lastPlayStartFrame);
    if (lastStartX >= lanesArea.left() && lastStartX <= lanesArea.right()) {
      QColor lastStartColor = CommonUi::themeColor(CommonUi::ColorRole::DimText);
      lastStartColor.setAlpha(190);
      painter.setPen(QPen(lastStartColor, 1.0));
      painter.drawLine(QPointF(lastStartX, lanesArea.top()),
                       QPointF(lastStartX, lanesArea.bottom()));
    }
  }

  const qreal playX = frameToX(m_playheadFrame);
  if (playX >= lanesArea.left() && playX <= lanesArea.right()) {
    painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::ErrorText), 1.5));
    painter.drawLine(QPointF(playX, lanesArea.top()), QPointF(playX, lanesArea.bottom()));
  }

  painter.restore();
}

void ClipTimelineWidget::drawTrackSection(QPainter &painter, const AudioTrack &track,
                                          const TrackLayout &layout) const {
  if (layout.sectionRect.isEmpty()) {
    return;
  }

  const bool isActive = (track.id == m_activeTrackId);

  painter.save();

  // Track sections meet at a thin border; their shared edge is the resize handle.
  const QColor headerBg = track.muted
                              ? CommonUi::themeColor(CommonUi::ColorRole::PressedSurface)
                              : CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface);
  painter.fillRect(layout.headerRect, headerBg);

  CommonUi::paintInsetSurface(&painter, QRectF(layout.laneRect),
                              CommonUi::themeColor(CommonUi::ColorRole::Surface), 0.0);

  const QFont labelFont = trackLabelFont();
  painter.setFont(labelFont);
  painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
  const QFontMetrics labelMetrics(labelFont);
  painter.drawText(layout.nameRect, Qt::AlignCenter | Qt::TextSingleLine,
                   labelMetrics.elidedText(track.name, Qt::ElideRight,
                                           layout.nameRect.width()));

  // The only edge left is the active track's notch, in the accent blue.
  if (isActive) {
    painter.fillRect(QRectF(layout.headerRect.left(), layout.headerRect.top(), 3.0,
                            layout.headerRect.height()),
                     CommonUi::themeColor(CommonUi::ColorRole::Accent));
  }

  painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::BorderSubtle), 1.0));
  painter.drawLine(layout.headerRect.topRight(), layout.headerRect.bottomRight());

  const qreal waveH = std::max<qreal>(1.0, layout.waveBottom - layout.waveTop);
  const qreal midY = layout.waveTop + waveH / 2.0;
  painter.drawLine(QPointF(layout.laneRect.left(), midY), QPointF(layout.laneRect.right(), midY));
  painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::BorderSubtle), 1.0));
  painter.drawLine(layout.sectionRect.bottomLeft(), layout.sectionRect.bottomRight());

  painter.restore();
}

void ClipTimelineWidget::drawRuler(QPainter &painter, const QRect &rect) const {
  if (rect.isEmpty()) {
    return;
  }
  painter.save();
  painter.setClipRect(rect);
  painter.fillRect(rect, CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface));

  const int sr = m_timeline ? m_timeline->sampleRate() : 48000;
  const double startSec = static_cast<double>(m_scrollOffsetFrames) / sr;
  const double endSec = startSec + static_cast<double>(rect.width()) / m_pixelsPerSecond;
  const double step = niceTickSeconds(m_pixelsPerSecond);
  const bool showMillis = step < 1.0;

  const qint64 firstTick = static_cast<qint64>(std::floor(startSec / step));
  const qint64 lastTick = static_cast<qint64>(std::ceil(endSec / step));

  QFont tickFont = font();
  tickFont.setPixelSize(CommonUi::scalePx(10));
  painter.setFont(tickFont);

  for (qint64 t = firstTick; t <= lastTick; ++t) {
    const double sec = t * step;
    if (sec < 0.0) {
      continue;
    }
    const qreal x = rect.left() + (sec - startSec) * m_pixelsPerSecond;
    painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::Border));
    painter.drawLine(QPointF(x, rect.bottom() - 8), QPointF(x, rect.bottom()));

    painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));
    painter.drawText(QRectF(x + 3, rect.top() + 2, 68, rect.height() - 8),
                     Qt::AlignLeft | Qt::AlignVCenter, formatTimecode(sec, showMillis));
  }

  if (hasSelection()) {
    const qreal sx1 = std::max<qreal>(rect.left(), frameToX(displayedSelectionStartFrame()));
    const qreal sx2 = std::min<qreal>(rect.right(), frameToX(displayedSelectionEndFrame()));
    if (sx2 > sx1) {
      QColor selTint = CommonUi::themeColor(CommonUi::ColorRole::Accent);
      selTint.setAlpha(72);
      painter.fillRect(QRectF(sx1, rect.bottom() - 4, sx2 - sx1, 4), selTint);
    }
  }

  const qreal playX = frameToX(m_playheadFrame);
  if (playX >= rect.left() && playX <= rect.right()) {
    QPainterPath cap;
    cap.moveTo(playX - 6, rect.top() + 3);
    cap.lineTo(playX + 6, rect.top() + 3);
    cap.lineTo(playX, rect.bottom() - 1);
    cap.closeSubpath();
    painter.setPen(Qt::NoPen);
    painter.setBrush(CommonUi::themeColor(CommonUi::ColorRole::ErrorText));
    painter.drawPath(cap);
  }
  painter.restore();
}

void ClipTimelineWidget::drawClip(QPainter &painter, const AudioClip &clip,
                                  const ClipLayout &layout, const QRect &clipLaneRect,
                                  const QRect &paintRect) const {
  if (!layout.outerRect.intersects(QRectF(clipLaneRect))) {
    return;
  }

  const AudioTrack *track = m_timeline ? m_timeline->trackById(layout.trackId) : nullptr;
  const bool effectivelyMuted = clip.muted || (track && track->muted);
  const bool selected = m_selectedClipIds.contains(clip.id);
  const bool processing = clip.stretchPending;
  const qreal radius = CommonUi::scalePx(5);
  const QColor baseFill =
      processing
          ? CommonUi::tintedSurface(CommonUi::themeColor(CommonUi::ColorRole::Warning), 0.28)
          : (effectivelyMuted ? CommonUi::themeColor(CommonUi::ColorRole::PressedSurface)
                              : CommonUi::themeColor(CommonUi::ColorRole::RaisedSurface));
  const QColor borderColor =
      processing ? CommonUi::themeColor(selected ? CommonUi::ColorRole::WarningText
                                                 : CommonUi::ColorRole::Warning)
                 : (selected ? CommonUi::themeColor(CommonUi::ColorRole::Accent)
                             : CommonUi::themeColor(CommonUi::ColorRole::Border));

  painter.save();
  QPainterPath clipPath;
  clipPath.addRoundedRect(layout.outerRect, radius, radius);
  painter.setClipPath(clipPath, Qt::IntersectClip);

  painter.fillRect(layout.outerRect, baseFill);

  const QColor headerFill =
      processing
          ? CommonUi::tintedSurface(CommonUi::themeColor(CommonUi::ColorRole::Warning),
                                    selected ? 0.45 : 0.36)
          : (selected ? CommonUi::themeColor(CommonUi::ColorRole::Selection)
                      : CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface));
  painter.fillRect(layout.headerRect, headerFill);

  QStringList tags;
  if (std::abs(clip.gainDb) >= 0.05) {
    tags << QStringLiteral("%1%2 dB")
                .arg(clip.gainDb > 0 ? QStringLiteral("+") : QString())
                .arg(clip.gainDb, 0, 'f', 1);
  }
  if (std::abs(clip.tempoRatio - 1.0) > 1e-3) {
    tags << QStringLiteral("%1%").arg(qRound(clip.tempoRatio * 100.0));
  }
  if (std::abs(clip.pitchSemitones) >= 0.05) {
    tags << QStringLiteral("%1%2 st")
                .arg(clip.pitchSemitones > 0 ? QStringLiteral("+") : QString())
                .arg(clip.pitchSemitones, 0, 'f', 1);
  }
  if (clip.stretchPending) {
    tags << QStringLiteral("Stretching…");
  }

  QString title = clip.name;
  if (!tags.isEmpty()) {
    title += QStringLiteral("  [") + tags.join(QStringLiteral(" · ")) + QStringLiteral("]");
  }

  QFont hdrFont = font();
  hdrFont.setBold(true);
  hdrFont.setPixelSize(CommonUi::scalePx(10));
  painter.setFont(hdrFont);
  painter.setPen(effectivelyMuted ? CommonUi::themeColor(CommonUi::ColorRole::DimText)
                                  : CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
  const QFontMetrics fm(hdrFont);
  painter.drawText(layout.titleRect,
                   Qt::AlignLeft | Qt::AlignVCenter,
                   fm.elidedText(title, Qt::ElideRight, qRound(layout.titleRect.width())));

  QFont btnFont = font();
  btnFont.setBold(true);
  btnFont.setPixelSize(CommonUi::scalePx(9));

  if (layout.pitchButtonRect.isValid() && layout.pitchButtonRect.width() >= 14.0) {
    const bool active = (clip.activeCurve == CurveMode::Pitch);
    const QColor pBg = active ? CommonUi::themeColor(CommonUi::ColorRole::Success)
                              : CommonUi::themeColor(CommonUi::ColorRole::ButtonSurface);
    const QColor pInk = active ? CommonUi::contrastTextColor(pBg)
                               : CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
    painter.setPen(Qt::NoPen);
    painter.setBrush(pBg);
    painter.drawRoundedRect(layout.pitchButtonRect, 3.0, 3.0);
    painter.setPen(pInk);
    painter.setFont(btnFont);
    painter.drawText(layout.pitchButtonRect, Qt::AlignCenter, QStringLiteral("P"));
  }

  if (layout.tempoButtonRect.isValid() && layout.tempoButtonRect.width() >= 14.0) {
    const bool active = (clip.activeCurve == CurveMode::Tempo);
    const QColor tBg = active ? CommonUi::themeColor(CommonUi::ColorRole::Warning)
                              : CommonUi::themeColor(CommonUi::ColorRole::ButtonSurface);
    const QColor tInk = active ? CommonUi::contrastTextColor(tBg)
                               : CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
    painter.setPen(Qt::NoPen);
    painter.setBrush(tBg);
    painter.drawRoundedRect(layout.tempoButtonRect, 3.0, 3.0);
    painter.setPen(tInk);
    painter.setFont(btnFont);
    painter.drawText(layout.tempoButtonRect, Qt::AlignCenter, QStringLiteral("T"));
  }

  if (layout.muteButtonRect.isValid() && layout.muteButtonRect.width() >= 14.0) {
    const QColor muteBg = clip.muted ? CommonUi::themeColor(CommonUi::ColorRole::Error)
                                     : CommonUi::themeColor(CommonUi::ColorRole::ButtonSurface);
    const QColor muteInk = clip.muted ? CommonUi::contrastTextColor(muteBg)
                                      : CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
    painter.setPen(Qt::NoPen);
    painter.setBrush(muteBg);
    painter.drawRoundedRect(layout.muteButtonRect, 3.0, 3.0);
    painter.setPen(muteInk);
    painter.setFont(btnFont);
    painter.drawText(layout.muteButtonRect, Qt::AlignCenter, QStringLiteral("M"));
  }

  const QRectF wr = layout.waveRect;
  const qreal chHeight = wr.height() / 2.0;
  const qreal centerL = wr.top() + chHeight * 0.5;
  const qreal centerR = wr.top() + chHeight * 1.5;
  const qreal ampScale = chHeight * 0.45;

  const QColor waveColor =
      effectivelyMuted
          ? CommonUi::themeColor(CommonUi::ColorRole::DimText)
          : (processing
                 ? CommonUi::themeColor(CommonUi::ColorRole::Warning)
                 : (selected ? CommonUi::themeColor(CommonUi::ColorRole::AccentText)
                             : CommonUi::themeColor(CommonUi::ColorRole::Accent)));
  const QColor clipRed = CommonUi::themeColor(CommonUi::ColorRole::ErrorText);

  int visLeft = std::max(clipLaneRect.left(), paintRect.left());
  int visRight = std::min(clipLaneRect.right() + 1, paintRect.right() + 1);
  visLeft = std::max(visLeft, static_cast<int>(std::floor(wr.left())));
  visRight = std::min(visRight, static_cast<int>(std::ceil(wr.right())));

  const qint64 clipStart = (m_dragMode == DragMode::MoveClip && clip.id == m_dragClipId)
                               ? m_dragPreviewStart
                               : clip.timelineStartFrame;

  AudioClip previewClip = clip;
  previewClip.timelineStartFrame = clipStart;
  if (m_dragMode == DragMode::FadeIn && clip.id == m_dragClipId) {
    previewClip.fadeInFrames = m_dragPreviewFadeIn;
    previewClip.fadeInIntensity = m_dragPreviewFadeIntensity;
  } else if (m_dragMode == DragMode::FadeOut && clip.id == m_dragClipId) {
    previewClip.fadeOutFrames = m_dragPreviewFadeOut;
    previewClip.fadeOutIntensity = m_dragPreviewFadeIntensity;
  } else if (m_dragMode == DragMode::CustomFade && clip.id == m_dragClipId &&
             m_dragCustomFadeIndex >= 0 && m_dragCustomFadeIndex < previewClip.customFades.size()) {
    previewClip.customFades[m_dragCustomFadeIndex].startFrame = m_dragPreviewFadeIn;
    previewClip.customFades[m_dragCustomFadeIndex].endFrame = m_dragPreviewFadeOut;
    previewClip.customFades[m_dragCustomFadeIndex].intensity = m_dragPreviewFadeIntensity;
  } else if (m_dragMode == DragMode::StretchCurveDrag && clip.id == m_dragClipId) {
    previewClip.stretchCurve = m_dragPreviewStretchCurve;
  }

  // Resolve the pixel-to-frame mapping once per clip. Calling xToFrame() per
  // pixel re-measured every track label (HarfBuzz shaping) and pinned the GUI
  // thread during playback.
  const QRect lanes = lanesAreaRect();
  const int sampleRate = m_timeline ? m_timeline->sampleRate() : 48000;
  const double pps = m_pixelsPerSecond;
  const qint64 scrollFrames = m_scrollOffsetFrames;
  const auto frameAtX = [lanes, sampleRate, pps, scrollFrames](int x) {
    const double relSeconds = (x - lanes.left()) / pps;
    return std::max<qint64>(0, scrollFrames + qRound64(relSeconds * sampleRate));
  };

  QList<QLineF> waveLines;
  QList<QLineF> clippingLines;
  if (visRight > visLeft) {
    const int lineCount = 2 * (visRight - visLeft);
    waveLines.reserve(lineCount);
    clippingLines.reserve(lineCount);
  }
  for (int px = visLeft; px < visRight; ++px) {
    const qint64 fStart = frameAtX(px);
    const qint64 fEnd = std::max(fStart + 1, frameAtX(px + 1));
    const PeakSample p = previewClip.peakForTimelineRange(fStart, fEnd);

    const auto appendChannel = [&](qreal centerY, float minVal, float maxVal) {
      const float clampedMin = std::clamp(minVal, -1.0f, 1.0f);
      const float clampedMax = std::clamp(maxVal, -1.0f, 1.0f);
      const qreal yTop = centerY - clampedMax * ampScale;
      const qreal yBot = centerY - clampedMin * ampScale;
      const bool clipping =
          !effectivelyMuted && (std::abs(minVal) > 1.0f || std::abs(maxVal) > 1.0f);
      QLineF line(QPointF(px + 0.5, yTop), QPointF(px + 0.5, std::max(yTop + 1.0, yBot)));
      (clipping ? clippingLines : waveLines).append(line);
    };
    appendChannel(centerL, p.minL, p.maxL);
    appendChannel(centerR, p.minR, p.maxR);
  }
  painter.setPen(waveColor);
  painter.drawLines(waveLines);
  painter.setPen(clipRed);
  painter.drawLines(clippingLines);

  const QColor fadeShade(10, 12, 16, 110);
  const QColor fadeLine = CommonUi::themeColor(CommonUi::ColorRole::Warning);

  const qreal fadeInPx =
      std::max<qreal>(0.0, frameToX(clipStart + previewClip.fadeInFrames) - wr.left());
  const qreal fadeOutPx =
      std::max<qreal>(0.0, wr.right() - frameToX(clipStart + previewClip.timelineFrameCount() -
                                                 previewClip.fadeOutFrames));

  if (fadeInPx > 1.0) {
    const qreal depthY =
        wr.top() + std::clamp(previewClip.fadeInIntensity, 0.0, 1.0) * wr.height();
    QPainterPath mask;
    mask.moveTo(wr.left(), wr.top());
    mask.lineTo(wr.left() + fadeInPx, wr.top());
    mask.lineTo(wr.left(), depthY);
    mask.closeSubpath();
    painter.fillPath(mask, fadeShade);
    painter.setPen(QPen(fadeLine, 1.4));
    painter.drawLine(QPointF(wr.left(), depthY), QPointF(wr.left() + fadeInPx, wr.top()));
  }
  if (fadeOutPx > 1.0) {
    const qreal depthY =
        wr.top() + std::clamp(previewClip.fadeOutIntensity, 0.0, 1.0) * wr.height();
    QPainterPath mask;
    mask.moveTo(wr.right() - fadeOutPx, wr.top());
    mask.lineTo(wr.right(), wr.top());
    mask.lineTo(wr.right(), depthY);
    mask.closeSubpath();
    painter.fillPath(mask, fadeShade);
    painter.setPen(QPen(fadeLine, 1.4));
    painter.drawLine(QPointF(wr.right() - fadeOutPx, wr.top()), QPointF(wr.right(), depthY));
  }

  for (const ClipFadeRegion &reg : previewClip.customFades) {
    const qreal rx1 = frameToX(clipStart + reg.startFrame);
    const qreal rx2 = frameToX(clipStart + reg.endFrame);
    if (rx2 - rx1 <= 1.0) {
      continue;
    }
    const qreal depthY = wr.top() + std::clamp(reg.intensity, 0.0, 1.0) * wr.height();
    QPainterPath mask;
    mask.moveTo(rx1, wr.top());
    mask.lineTo(rx2, wr.top());
    mask.lineTo(reg.fadeIn ? rx1 : rx2, depthY);
    mask.closeSubpath();
    painter.fillPath(mask, fadeShade);
    painter.setPen(QPen(fadeLine, 1.4));
    if (reg.fadeIn) {
      painter.drawLine(QPointF(rx1, depthY), QPointF(rx2, wr.top()));
    } else {
      painter.drawLine(QPointF(rx1, wr.top()), QPointF(rx2, depthY));
    }
  }

  painter.setPen(Qt::NoPen);
  painter.setBrush(fadeLine);
  painter.drawEllipse(layout.fadeInHandleRect.center(), 3.5, 3.5);
  painter.drawEllipse(layout.fadeOutHandleRect.center(), 3.5, 3.5);

  if (previewClip.activeCurve != CurveMode::None && wr.width() > 8.0) {
    QList<StretchCurveNode> curve = previewClip.stretchCurve;
    if (curve.isEmpty()) {
      previewClip.ensurePredefinedNodes();
      curve = previewClip.stretchCurve;
    }
    const bool isPitch = (previewClip.activeCurve == CurveMode::Pitch);
    const QColor curveColor = isPitch ? CommonUi::themeColor(CommonUi::ColorRole::Success)
                                      : CommonUi::themeColor(CommonUi::ColorRole::Warning);
    const QColor curveBright = isPitch ? CommonUi::themeColor(CommonUi::ColorRole::SuccessText)
                                       : CommonUi::themeColor(CommonUi::ColorRole::WarningText);

    const qreal waveHalfH = std::max<qreal>(4.0, wr.height() * 0.42);
    const qreal waveCenterY = wr.center().y();

    painter.save();
    painter.setPen(QPen(QColor(curveColor.red(), curveColor.green(), curveColor.blue(), 75), 1.0,
                        Qt::DashLine));
    painter.drawLine(QPointF(wr.left(), waveCenterY), QPointF(wr.right(), waveCenterY));
    painter.restore();

    QList<QPointF> curvePts;
    curvePts.reserve(curve.size());
    for (const StretchCurveNode &node : curve) {
      const qreal nx = wr.left() + std::clamp(node.position, 0.0, 1.0) * wr.width();
      double normY = 0.0;
      if (isPitch) {
        normY = std::clamp(node.pitchSemitones / 24.0, -1.0, 1.0);
      } else {
        normY = std::clamp(std::log2(std::max(0.25, node.tempoRatio)) / 2.0, -1.0, 1.0);
      }
      const qreal ny = waveCenterY - normY * waveHalfH;
      curvePts.append(QPointF(nx, ny));
    }
    const QPainterPath curvePath = buildStretchCurvePath(curvePts, wr);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(curveColor, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(curvePath);

    for (int i = 0; i < curvePts.size(); ++i) {
      const bool active = (m_dragMode == DragMode::StretchCurveDrag && m_dragClipId == clip.id &&
                           m_dragActiveNodeIdx == i);
      const qreal r = active ? 6.0 : 4.0;
      painter.setPen(QPen(curveBright, 1.5));
      painter.setBrush(active ? curveBright : curveColor);
      painter.drawEllipse(curvePts[i], r, r);
    }

    if (m_dragMode == DragMode::StretchCurveDrag && m_dragClipId == clip.id &&
        m_dragActiveNodeIdx >= 0 && m_dragActiveNodeIdx < curve.size()) {
      QString label;
      if (isPitch) {
        const double val = curve[m_dragActiveNodeIdx].pitchSemitones;
        label = QStringLiteral("%1%2 st")
                    .arg(val > 0.0 ? QStringLiteral("+") : QString())
                    .arg(val, 0, 'f', 1);
      } else {
        const double val = curve[m_dragActiveNodeIdx].tempoRatio;
        label = QStringLiteral("%1%").arg(qRound(val * 100.0));
      }

      painter.save();
      QFont valFont = font();
      valFont.setBold(true);
      valFont.setPixelSize(CommonUi::scalePx(10));
      painter.setFont(valFont);
      const QFontMetrics vfm(valFont);
      const int txtW = vfm.horizontalAdvance(label) + 8;
      const int txtH = vfm.height() + 2;
      const QPointF pt = curvePts[m_dragActiveNodeIdx];
      const qreal tipY = (pt.y() - txtH - 8 >= wr.top()) ? (pt.y() - txtH - 8) : (pt.y() + 8);
      const QRectF tipRect(std::clamp<qreal>(pt.x() - txtW / 2.0, wr.left(), wr.right() - txtW),
                          tipY, txtW, txtH);
      painter.setPen(Qt::NoPen);
      painter.setBrush(CommonUi::themeColor(CommonUi::ColorRole::Surface));
      painter.drawRoundedRect(tipRect, 3.0, 3.0);
      painter.setPen(QPen(curveBright, 1.0));
      painter.drawRoundedRect(tipRect, 3.0, 3.0);
      painter.setPen(curveBright);
      painter.drawText(tipRect, Qt::AlignCenter, label);
      painter.restore();
    }
  }

  painter.restore();

  painter.save();
  painter.setPen(QPen(borderColor, selected ? 1.8 : 1.0));
  painter.setBrush(Qt::NoBrush);
  painter.drawRoundedRect(layout.outerRect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
  painter.restore();
}

void ClipTimelineWidget::drawCrossjoinOverlaps(QPainter &painter, const TrackLayout &trackLayout,
                                               const QList<ClipLayout> &layouts) const {
  QList<ClipLayout> trackClips;
  for (const ClipLayout &cl : layouts) {
    if (cl.trackId == trackLayout.trackId) {
      trackClips.append(cl);
    }
  }
  if (trackClips.size() < 2) {
    return;
  }
  for (int i = 0; i < trackClips.size(); ++i) {
    for (int j = i + 1; j < trackClips.size(); ++j) {
      const QRectF overlap = trackClips[i].waveRect.intersected(trackClips[j].waveRect);
      if (overlap.width() <= 2.0) {
        continue;
      }
      QColor tint = CommonUi::themeColor(CommonUi::ColorRole::Warning);
      tint.setAlpha(36);
      painter.fillRect(overlap.intersected(QRectF(trackLayout.laneRect)), tint);
      painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::Warning), 1.2, Qt::DashLine));
      painter.drawLine(overlap.topLeft(), overlap.bottomRight());
      painter.drawLine(overlap.bottomLeft(), overlap.topRight());
    }
  }
}

void ClipTimelineWidget::mousePressEvent(QMouseEvent *event) {
  if (event->button() != Qt::LeftButton || !m_timeline) {
    QWidget::mousePressEvent(event);
    return;
  }

  const QPoint pos = event->pos();
  m_dragPressPos = pos;
  m_rangeDragOccurred = false;
  m_selectionAnchorTrackId = 0;
  m_clipSelectionBeforePress = m_selectedClipIds;
  m_clipSelectionPrimaryBeforePress = m_selectedClipId;
  m_dragMoveOccurred = false;
  m_collapseSelectionOnClick = false;
  m_dragMoveIds.clear();
  m_dragMoveOrigins.clear();
  m_dragPreviewDeltaFrames = 0;
  m_dragPreviewTrackDelta = 0;
  if (rulerRect().contains(pos)) {
    m_dragMode = DragMode::SeekRuler;
    const qint64 frame = xToFrame(pos.x());
    if (!isAudioPlaying()) {
      recordSeekAnchor(frame);
      setPlayheadFrame(frame);
      emit playheadSeekRequested(frame);
    }
    event->accept();
    return;
  }

  if (const auto boundaryIndex = trackBoundaryIndexAtY(pos.y())) {
    const QList<TrackLayout> layouts = computeTrackLayouts();
    const int index = *boundaryIndex;
    m_dragMode = DragMode::ResizeTrack;
    m_resizingTrackId = layouts.at(index).trackId;
    m_dragStartTrackH = m_trackHeights.value(
        m_resizingTrackId, CommonUi::scalePx(kDefaultTrackHeight));
    m_dragStartMouseY = pos.y();
    event->accept();
    return;
  }

  const quint64 hitTrack = trackIdAt(pos);
  if (hitTrack != 0) {
    setActiveTrackId(hitTrack);
  }

  const QList<ClipLayout> hits = clipLayoutsAt(pos);
  for (const ClipLayout &cl : hits) {
    const AudioClip *clip = m_timeline->clipById(cl.clipId);
    if (!clip) {
      continue;
    }

    const Qt::KeyboardModifiers selectionModifiers =
        event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
    if (selectionModifiers) {
      selectClipWithModifiers(clip->id, selectionModifiers);
      event->accept();
      return;
    }

    const qint64 hitFrame = xToFrame(pos.x());
    const bool rangeMoveCandidate = hasSelection() && m_selectionTrackIds.contains(hitTrack) &&
                                    hitFrame >= m_selectionStartFrame &&
                                    hitFrame <= m_selectionEndFrame;
    const bool wasSelected = m_selectedClipIds.contains(clip->id);
    if (!wasSelected || !cl.headerRect.contains(pos)) {
      if (!rangeMoveCandidate) {
        selectClip(clip->id);
      }
    }

    if (cl.muteButtonRect.contains(pos)) {
      m_timeline->setClipMuted(clip->id, !clip->muted);
      event->accept();
      return;
    }
    if (cl.pitchButtonRect.contains(pos)) {
      const CurveMode next =
          (clip->activeCurve == CurveMode::Pitch) ? CurveMode::None : CurveMode::Pitch;
      m_timeline->setClipCurveMode(clip->id, next);
      event->accept();
      return;
    }
    if (cl.tempoButtonRect.contains(pos)) {
      const CurveMode next =
          (clip->activeCurve == CurveMode::Tempo) ? CurveMode::None : CurveMode::Tempo;
      m_timeline->setClipCurveMode(clip->id, next);
      event->accept();
      return;
    }

    if (cl.fadeInHandleRect.contains(pos) ||
        (clip->fadeInFrames > 0 && pos.x() > cl.outerRect.left() + 4.0 &&
         cl.fadeInPoly.containsPoint(QPointF(pos), Qt::OddEvenFill))) {
      m_dragMode = DragMode::FadeIn;
      m_dragClipId = clip->id;
      m_dragAnchorFrame = xToFrame(pos.x());
      m_dragStartMouseY = pos.y();
      m_dragOrigFadeIn = clip->fadeInFrames;
      m_dragPreviewFadeIn = clip->fadeInFrames;
      m_dragOrigFadeIntensity = clip->fadeInIntensity;
      m_dragPreviewFadeIntensity = clip->fadeInIntensity;
      event->accept();
      return;
    }

    if (cl.fadeOutHandleRect.contains(pos) ||
        (clip->fadeOutFrames > 0 && pos.x() < cl.outerRect.right() - 4.0 &&
         cl.fadeOutPoly.containsPoint(QPointF(pos), Qt::OddEvenFill))) {
      m_dragMode = DragMode::FadeOut;
      m_dragClipId = clip->id;
      m_dragAnchorFrame = xToFrame(pos.x());
      m_dragStartMouseY = pos.y();
      m_dragOrigFadeOut = clip->fadeOutFrames;
      m_dragPreviewFadeOut = clip->fadeOutFrames;
      m_dragOrigFadeIntensity = clip->fadeOutIntensity;
      m_dragPreviewFadeIntensity = clip->fadeOutIntensity;
      event->accept();
      return;
    }

    for (int k = 0; k < cl.customFadePolys.size() && k < clip->customFades.size(); ++k) {
      if (!cl.customFadePolys[k].isEmpty() &&
          cl.customFadePolys[k].containsPoint(QPointF(pos), Qt::OddEvenFill)) {
        const ClipFadeRegion &reg = clip->customFades[k];
        m_dragMode = DragMode::CustomFade;
        m_dragClipId = clip->id;
        m_dragCustomFadeIndex = k;
        m_dragAnchorFrame = xToFrame(pos.x());
        m_dragStartMouseY = pos.y();
        m_dragOrigFadeIn = reg.startFrame;
        m_dragOrigFadeOut = reg.endFrame;
        m_dragPreviewFadeIn = reg.startFrame;
        m_dragPreviewFadeOut = reg.endFrame;
        m_dragOrigFadeIntensity = reg.intensity;
        m_dragPreviewFadeIntensity = reg.intensity;
        event->accept();
        return;
      }
    }

    if (clip->activeCurve != CurveMode::None && cl.waveRect.contains(pos) && cl.waveRect.width() > 8.0) {
      AudioClip editableClip = *clip;
      editableClip.ensurePredefinedNodes();
      const double u = std::clamp((pos.x() - cl.waveRect.left()) / cl.waveRect.width(), 0.0, 1.0);
      const int nodeIdx = closestNodeIndex(editableClip.stretchCurve, u);
      if (nodeIdx >= 0 && nodeIdx < editableClip.stretchCurve.size()) {
        m_dragMode = DragMode::StretchCurveDrag;
        m_dragClipId = clip->id;
        m_dragActiveNodeIdx = nodeIdx;
        m_dragLastMousePos = pos;
        m_dragCurveMode = clip->activeCurve;
        m_dragPreviewStretchCurve = editableClip.stretchCurve;
        m_dragOrigStretchCurve = clip->stretchCurve;

        const qreal waveHalfH = std::max<qreal>(4.0, cl.waveRect.height() * 0.42);
        double normY = std::clamp((cl.waveRect.center().y() - pos.y()) / waveHalfH, -1.0, 1.0);
        if (std::abs(normY) < 0.03) {
          normY = 0.0;
        }
        if (m_dragCurveMode == CurveMode::Pitch) {
          m_dragPreviewStretchCurve[nodeIdx].pitchSemitones = std::clamp(normY * 24.0, -24.0, 24.0);
        } else {
          m_dragPreviewStretchCurve[nodeIdx].tempoRatio =
              std::clamp(std::pow(2.0, normY * 2.0), 0.25, 4.0);
        }
        update();
        event->accept();
        return;
      }
    }

    if (cl.leftTrimRect.contains(pos)) {
      m_dragMode = DragMode::TrimLeft;
      m_dragClipId = clip->id;
      m_dragAnchorFrame = xToFrame(pos.x());
      m_dragOrigTimelineStart = clip->timelineStartFrame;
      m_dragOrigSourceStart = clip->sourceStartFrame;
      m_dragOrigSourceCount = clip->sourceFrameCount;
      m_dragPreviewStart = m_dragOrigTimelineStart;
      m_dragPreviewSourceStart = m_dragOrigSourceStart;
      m_dragPreviewSourceCount = m_dragOrigSourceCount;
      event->accept();
      return;
    }

    if (cl.rightTrimRect.contains(pos)) {
      m_dragMode = DragMode::TrimRight;
      m_dragClipId = clip->id;
      m_dragAnchorFrame = xToFrame(pos.x());
      m_dragOrigTimelineStart = clip->timelineStartFrame;
      m_dragOrigSourceStart = clip->sourceStartFrame;
      m_dragOrigSourceCount = clip->sourceFrameCount;
      m_dragPreviewStart = m_dragOrigTimelineStart;
      m_dragPreviewSourceStart = m_dragOrigSourceStart;
      m_dragPreviewSourceCount = m_dragOrigSourceCount;
      event->accept();
      return;
    }

    if (cl.headerRect.contains(pos)) {
      if (beginRangeMoveIfSelected(hitTrack, hitFrame, event->modifiers())) {
        event->accept();
        return;
      }
      m_dragMode = DragMode::MoveClip;
      m_dragClipId = clip->id;
      if (wasSelected) {
        setClipSelection(m_selectedClipIds, clip->id);
        m_collapseSelectionOnClick = true;
      }
      m_dragAnchorFrame = xToFrame(pos.x());
      m_dragOrigTimelineStart = clip->timelineStartFrame;
      m_dragOrigTrackId = clip->trackId;
      m_dragPreviewStart = m_dragOrigTimelineStart;
      m_dragPreviewTrackId = m_dragOrigTrackId;
      const QList<quint64> moveIds =
          m_selectedClipIds.contains(clip->id) ? m_selectedClipIds : QList<quint64>{clip->id};
      for (quint64 moveId : moveIds) {
        if (const AudioClip *movingClip = m_timeline->clipById(moveId)) {
          m_dragMoveIds.append(moveId);
          m_dragMoveOrigins.insert(
              moveId, ClipMoveOrigin{movingClip->timelineStartFrame, movingClip->trackId});
        }
      }
      m_snapGuideFrame.reset();
      event->accept();
      return;
    }

    if (rangeMoveCandidate && beginRangeMoveIfSelected(hitTrack, hitFrame, event->modifiers())) {
      event->accept();
      return;
    }
    break;
  }

  if (beginRangeMoveIfSelected(hitTrack, xToFrame(pos.x()), event->modifiers())) {
    event->accept();
    return;
  }

  if (hitTrack != 0 && lanesAreaRect().contains(pos)) {
    m_dragAnchorFrame = xToFrame(pos.x());
    m_dragMode = DragMode::SelectRange;
    m_selectionAnchorTrackId = hitTrack;
    setSelection(m_dragAnchorFrame, m_dragAnchorFrame, {hitTrack});
    if (!isAudioPlaying()) {
      recordSeekAnchor(m_dragAnchorFrame);
      setPlayheadFrame(m_dragAnchorFrame);
      emit playheadSeekRequested(m_dragAnchorFrame);
    }
    event->accept();
    return;
  }

  QWidget::mousePressEvent(event);
}

void ClipTimelineWidget::mouseMoveEvent(QMouseEvent *event) {
  const QPoint pos = event->pos();
  if (m_dragMode == DragMode::None) {
    updateHoverCursor(pos);
    return;
  }

  const qint64 frame = xToFrame(pos.x());
  if (m_dragMode == DragMode::SeekRuler) {
    if (!isAudioPlaying()) {
      m_currentSeekAnchor = std::clamp<qint64>(frame, 0, m_timeline ? m_timeline->totalFrames() : 0);
      setPlayheadFrame(frame);
      emit playheadSeekRequested(frame);
    }
  } else if (m_dragMode == DragMode::ResizeTrack) {
    // Only the section above the dragged boundary changes height. Sections
    // below keep their heights and simply shift down/up with it.
    const int deltaY = pos.y() - m_dragStartMouseY;
    const int configuredMinTrackH = CommonUi::scalePx(kMinTrackHeight);
    const int minTrackH = m_dragStartTrackH >= configuredMinTrackH ? configuredMinTrackH : 1;
    m_trackHeights[m_resizingTrackId] = std::max(minTrackH, m_dragStartTrackH + deltaY);
    updateScrollBars();
    syncTrackControls();
    update();
  } else if (m_dragMode == DragMode::MoveRange) {
    if ((pos - m_dragPressPos).manhattanLength() >= CommonUi::scalePx(4)) {
      m_dragMoveOccurred = true;
    }
    const qint64 proposedDelta = frame - m_dragAnchorFrame;
    const int sr = m_timeline ? m_timeline->sampleRate() : 48000;
    const qint64 snapTolerance =
        std::max<qint64>(1, qRound64((kSnapThresholdPx / m_pixelsPerSecond) * sr));
    qint64 snappedEdge = -1;
    m_dragPreviewDeltaFrames = m_timeline
                                   ? m_timeline->snapDeltaForRangeMove(
                                         m_rangeMoveStartFrame, m_rangeMoveEndFrame,
                                         m_selectionTrackIds, proposedDelta, snapTolerance,
                                         &snappedEdge)
                                   : std::max<qint64>(proposedDelta, -m_rangeMoveStartFrame);
    if (snappedEdge >= 0) {
      m_snapGuideFrame = snappedEdge;
    } else {
      m_snapGuideFrame.reset();
    }
    update();
  } else if (m_dragMode == DragMode::SelectRange) {
    if (!m_rangeDragOccurred &&
        (pos - m_dragPressPos).manhattanLength() >= CommonUi::scalePx(4)) {
      m_rangeDragOccurred = true;
      setClipSelection(m_clipSelectionBeforePress, m_clipSelectionPrimaryBeforePress);
      setActiveTrackId(m_selectionAnchorTrackId);
    }
    setSelection(m_dragAnchorFrame, frame,
                 trackIdsForVerticalSelection(m_selectionAnchorTrackId, pos.y()));
  } else if (m_dragMode == DragMode::MoveClip) {
    if ((pos - m_dragPressPos).manhattanLength() >= CommonUi::scalePx(4)) {
      m_dragMoveOccurred = true;
    }
    const qint64 delta = frame - m_dragAnchorFrame;
    const qint64 rawStart = std::max<qint64>(0, m_dragOrigTimelineStart + delta);
    const int sr = m_timeline ? m_timeline->sampleRate() : 48000;
    const qint64 snapTolerance = std::max<qint64>(1, qRound64((kSnapThresholdPx / m_pixelsPerSecond) * sr));
    qint64 snapEdge = -1;
    m_dragPreviewStart = m_timeline->snapFrameForMove(
        m_dragMoveIds, m_dragClipId, rawStart, snapTolerance, &snapEdge);
    m_dragPreviewDeltaFrames = m_dragPreviewStart - m_dragOrigTimelineStart;
    if (snapEdge >= 0) {
      m_snapGuideFrame = snapEdge;
    } else {
      m_snapGuideFrame.reset();
    }

    const quint64 hoveredTrack = trackIdAt(pos);
    if (m_dragMoveIds.size() > 1) {
      // A grouped move keeps every clip in its own track section; vertical
      // travel is used to select the group, not to change its track layout.
      m_dragPreviewTrackDelta = 0;
      m_dragPreviewTrackId = m_dragOrigTrackId;
    } else if (hoveredTrack != 0) {
      const QList<AudioTrack> tracks = m_timeline->tracks();
      const int trackCount = static_cast<int>(tracks.size());
      int anchorTrackIndex = -1;
      int hoveredTrackIndex = -1;
      for (int i = 0; i < trackCount; ++i) {
        if (tracks.at(i).id == m_dragOrigTrackId) {
          anchorTrackIndex = i;
        }
        if (tracks.at(i).id == hoveredTrack) {
          hoveredTrackIndex = i;
        }
      }
      if (anchorTrackIndex >= 0 && hoveredTrackIndex >= 0) {
        const int requestedDelta = hoveredTrackIndex - anchorTrackIndex;
        m_dragPreviewTrackDelta =
            std::clamp(requestedDelta, -anchorTrackIndex, trackCount - 1 - anchorTrackIndex);
        m_dragPreviewTrackId = tracks.at(anchorTrackIndex + m_dragPreviewTrackDelta).id;
      }
    }
    update();
  } else if (m_dragMode == DragMode::FadeIn) {
    if (const AudioClip *clip = m_timeline->clipById(m_dragClipId)) {
      const qint64 deltaF = frame - m_dragAnchorFrame;
      m_dragPreviewFadeIn =
          std::clamp<qint64>(m_dragOrigFadeIn + deltaF, 0, clip->timelineFrameCount());
      qreal waveH = 80.0;
      for (const ClipLayout &cl : computeClipLayouts()) {
        if (cl.clipId == clip->id) {
          waveH = std::max<qreal>(20.0, cl.waveRect.height());
          break;
        }
      }
      const double deltaInt = static_cast<double>(pos.y() - m_dragStartMouseY) / waveH;
      m_dragPreviewFadeIntensity = std::clamp(m_dragOrigFadeIntensity + deltaInt, 0.0, 1.0);
      update();
    }
  } else if (m_dragMode == DragMode::FadeOut) {
    if (const AudioClip *clip = m_timeline->clipById(m_dragClipId)) {
      const qint64 deltaF = frame - m_dragAnchorFrame;
      m_dragPreviewFadeOut =
          std::clamp<qint64>(m_dragOrigFadeOut - deltaF, 0, clip->timelineFrameCount());
      qreal waveH = 80.0;
      for (const ClipLayout &cl : computeClipLayouts()) {
        if (cl.clipId == clip->id) {
          waveH = std::max<qreal>(20.0, cl.waveRect.height());
          break;
        }
      }
      const double deltaInt = static_cast<double>(pos.y() - m_dragStartMouseY) / waveH;
      m_dragPreviewFadeIntensity = std::clamp(m_dragOrigFadeIntensity + deltaInt, 0.0, 1.0);
      update();
    }
  } else if (m_dragMode == DragMode::CustomFade) {
    if (const AudioClip *clip = m_timeline->clipById(m_dragClipId);
        clip && m_dragCustomFadeIndex >= 0 && m_dragCustomFadeIndex < clip->customFades.size()) {
      const ClipFadeRegion &reg = clip->customFades[m_dragCustomFadeIndex];
      const qint64 deltaF = frame - m_dragAnchorFrame;
      const qint64 clipLen = clip->timelineFrameCount();
      if (reg.fadeIn) {
        m_dragPreviewFadeIn = m_dragOrigFadeIn;
        m_dragPreviewFadeOut =
            std::clamp<qint64>(m_dragOrigFadeOut + deltaF, m_dragOrigFadeIn + 1, clipLen);
      } else {
        m_dragPreviewFadeIn =
            std::clamp<qint64>(m_dragOrigFadeIn + deltaF, 0, m_dragOrigFadeOut - 1);
        m_dragPreviewFadeOut = m_dragOrigFadeOut;
      }
      qreal waveH = 80.0;
      for (const ClipLayout &cl : computeClipLayouts()) {
        if (cl.clipId == clip->id) {
          waveH = std::max<qreal>(20.0, cl.waveRect.height());
          break;
        }
      }
      const double deltaInt = static_cast<double>(pos.y() - m_dragStartMouseY) / waveH;
      m_dragPreviewFadeIntensity = std::clamp(m_dragOrigFadeIntensity + deltaInt, 0.0, 1.0);
      update();
    }
  } else if (m_dragMode == DragMode::StretchCurveDrag) {
    if (m_dragActiveNodeIdx >= 0 && !m_dragPreviewStretchCurve.isEmpty()) {
      QRectF wr;
      for (const ClipLayout &cl : computeClipLayouts()) {
        if (cl.clipId == m_dragClipId) {
          wr = cl.waveRect;
          break;
        }
      }
      if (wr.width() > 4.0 && wr.height() > 4.0) {
        const double u = std::clamp((pos.x() - wr.left()) / wr.width(), 0.0, 1.0);
        const int currNodeIdx = closestNodeIndex(m_dragPreviewStretchCurve, u);
        const qreal waveHalfH = std::max<qreal>(4.0, wr.height() * 0.42);

        const int prevNode = m_dragActiveNodeIdx >= 0 ? m_dragActiveNodeIdx : currNodeIdx;
        const qreal prevY = m_dragLastMousePos.y();
        const int step = (currNodeIdx >= prevNode) ? 1 : -1;
        for (int b = prevNode; b != currNodeIdx + step; b += step) {
          const double t = (currNodeIdx == prevNode)
                               ? 1.0
                               : static_cast<double>(b - prevNode) / static_cast<double>(currNodeIdx - prevNode);
          const qreal y = prevY + t * (pos.y() - prevY);
          double normY = std::clamp((wr.center().y() - y) / waveHalfH, -1.0, 1.0);
          if (std::abs(normY) < 0.03) {
            normY = 0.0;
          }
          if (m_dragCurveMode == CurveMode::Pitch) {
            m_dragPreviewStretchCurve[b].pitchSemitones = std::clamp(normY * 24.0, -24.0, 24.0);
          } else if (m_dragCurveMode == CurveMode::Tempo) {
            m_dragPreviewStretchCurve[b].tempoRatio =
                std::clamp(std::pow(2.0, normY * 2.0), 0.25, 4.0);
          }
        }
        m_dragActiveNodeIdx = currNodeIdx;
        m_dragLastMousePos = pos;
        update();
      }
    }
  } else if (m_dragMode == DragMode::TrimLeft) {
    if (const AudioClip *clip = m_timeline->clipById(m_dragClipId)) {
      const qint64 maxDeltaTimeline = std::max<qint64>(0, m_dragOrigSourceCount - 1);
      const qint64 minDeltaTimeline = -std::min(m_dragOrigTimelineStart, m_dragOrigSourceStart);
      const qint64 rawDelta = qRound64((frame - m_dragAnchorFrame) * clip->tempoRatio);
      const qint64 delta = std::clamp(rawDelta, minDeltaTimeline, maxDeltaTimeline);
      m_dragPreviewStart =
          std::max<qint64>(0, m_dragOrigTimelineStart + qRound64(delta / clip->tempoRatio));
      m_dragPreviewSourceStart = m_dragOrigSourceStart + delta;
      m_dragPreviewSourceCount = m_dragOrigSourceCount - delta;
      update();
    }
  } else if (m_dragMode == DragMode::TrimRight) {
    if (const AudioClip *clip = m_timeline->clipById(m_dragClipId); clip && clip->source) {
      const qint64 maxCount = clip->source->totalFrames() - m_dragOrigSourceStart;
      const qint64 delta = qRound64((frame - m_dragAnchorFrame) * clip->tempoRatio);
      m_dragPreviewStart = m_dragOrigTimelineStart;
      m_dragPreviewSourceStart = m_dragOrigSourceStart;
      m_dragPreviewSourceCount = std::clamp<qint64>(m_dragOrigSourceCount + delta, 1, maxCount);
      update();
    }
  }
}

void ClipTimelineWidget::mouseReleaseEvent(QMouseEvent *event) {
  if (event->button() != Qt::LeftButton || m_dragMode == DragMode::None) {
    QWidget::mouseReleaseEvent(event);
    return;
  }

  const DragMode finished = m_dragMode;
  m_dragMode = DragMode::None;
  m_snapGuideFrame.reset();

  if (finished == DragMode::SeekRuler) {
    const qint64 frame = xToFrame(event->pos().x());
    recordSeekAnchor(frame);
    setPlayheadFrame(frame);
    emit playheadSeekRequested(frame);
  } else if (finished == DragMode::SelectRange) {
    const int dragDistance = (event->pos() - m_dragPressPos).manhattanLength();
    if (dragDistance >= CommonUi::scalePx(4)) {
      if (!m_rangeDragOccurred) {
        setClipSelection(m_clipSelectionBeforePress, m_clipSelectionPrimaryBeforePress);
        setActiveTrackId(m_selectionAnchorTrackId);
      }
      m_rangeDragOccurred = true;
      setSelection(m_dragAnchorFrame, xToFrame(event->pos().x()),
                   trackIdsForVerticalSelection(m_selectionAnchorTrackId, event->pos().y()));
    } else if (dragDistance <= 3) {
      const qint64 frame = xToFrame(event->pos().x());
      recordSeekAnchor(frame);
      setPlayheadFrame(frame);
      emit playheadSeekRequested(frame);
    }
  }

  if (m_timeline) {
    if (finished == DragMode::MoveRange) {
      if (m_dragMoveOccurred && m_dragPreviewDeltaFrames != 0 &&
          m_timeline->moveRangeBy(m_rangeMoveStartFrame, m_rangeMoveEndFrame,
                                  m_selectionTrackIds, m_dragPreviewDeltaFrames)) {
        setSelection(m_rangeMoveStartFrame + m_dragPreviewDeltaFrames,
                     m_rangeMoveEndFrame + m_dragPreviewDeltaFrames, m_selectionTrackIds);
      }
    } else if (finished == DragMode::MoveClip) {
      if (m_dragMoveOccurred) {
        const QString undoText = m_dragMoveIds.size() > 1
                                     ? QStringLiteral("Move clips")
                                     : QStringLiteral("Move clip");
        if (m_timeline->moveClipsBy(m_dragMoveIds, m_dragPreviewDeltaFrames,
                                    m_dragPreviewTrackDelta, undoText)) {
          setActiveTrackId(m_dragPreviewTrackId);
        }
      } else if (m_collapseSelectionOnClick) {
        selectClip(m_dragClipId);
      }
    } else if (finished == DragMode::TrimLeft || finished == DragMode::TrimRight) {
      m_timeline->trimClip(m_dragClipId, m_dragPreviewStart, m_dragPreviewSourceStart,
                           m_dragPreviewSourceCount);
    } else if (finished == DragMode::FadeIn) {
      if (const AudioClip *clip = m_timeline->clipById(m_dragClipId)) {
        m_timeline->setClipFades(m_dragClipId, m_dragPreviewFadeIn, clip->fadeOutFrames,
                                 clip->fadeInCurve, clip->fadeOutCurve,
                                 m_dragPreviewFadeIntensity, clip->fadeOutIntensity);
      }
    } else if (finished == DragMode::FadeOut) {
      if (const AudioClip *clip = m_timeline->clipById(m_dragClipId)) {
        m_timeline->setClipFades(m_dragClipId, clip->fadeInFrames, m_dragPreviewFadeOut,
                                 clip->fadeInCurve, clip->fadeOutCurve,
                                 clip->fadeInIntensity, m_dragPreviewFadeIntensity);
      }
    } else if (finished == DragMode::CustomFade) {
      m_timeline->setCustomFade(m_dragClipId, m_dragCustomFadeIndex, m_dragPreviewFadeIn,
                                m_dragPreviewFadeOut, m_dragPreviewFadeIntensity);
    } else if (finished == DragMode::StretchCurveDrag) {
      m_timeline->setClipStretchCurve(m_dragClipId, m_dragPreviewStretchCurve);
    }
  }
  m_dragClipId = 0;
  m_resizingTrackId = 0;
  m_dragMoveIds.clear();
  m_dragMoveOrigins.clear();
  m_dragMoveOccurred = false;
  m_collapseSelectionOnClick = false;
  m_dragCustomFadeIndex = -1;
  m_dragActiveNodeIdx = -1;
  m_dragPreviewStretchCurve.clear();
  updateHoverCursor(event->pos());
  update();
}

void ClipTimelineWidget::mouseDoubleClickEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton && m_timeline) {
    for (const TrackLayout &layout : computeTrackLayouts()) {
      if (!layout.nameRect.contains(event->pos())) {
        continue;
      }
      emit renameTrackRequested(layout.trackId);
      event->accept();
      return;
    }

    const QList<ClipLayout> hits = clipLayoutsAt(event->pos());
    for (const ClipLayout &cl : hits) {
      if (cl.titleRect.contains(event->pos())) {
        emit renameClipRequested(cl.clipId);
        event->accept();
        return;
      }
    }

    for (const ClipLayout &cl : hits) {
      if (const AudioClip *clip = m_timeline->clipById(cl.clipId)) {
        if (clip->activeCurve != CurveMode::None && cl.waveRect.contains(event->pos()) &&
            cl.waveRect.width() > 8.0) {
          AudioClip editable = *clip;
          editable.ensurePredefinedNodes();
          const double u = std::clamp((event->pos().x() - cl.waveRect.left()) /
                                          cl.waveRect.width(),
                                      0.0, 1.0);
          const int nodeIdx = closestNodeIndex(editable.stretchCurve, u);
          if (nodeIdx >= 0 && nodeIdx < editable.stretchCurve.size()) {
            if (clip->activeCurve == CurveMode::Pitch) {
              editable.stretchCurve[nodeIdx].pitchSemitones = 0.0;
            } else {
              editable.stretchCurve[nodeIdx].tempoRatio = 1.0;
            }
            m_timeline->setClipStretchCurve(clip->id, editable.stretchCurve);
            event->accept();
            return;
          }
        }
        selectClip(clip->id);
        setSelection(clip->timelineStartFrame, clip->timelineEndFrame());
        event->accept();
        return;
      }
    }
  }
  QWidget::mouseDoubleClickEvent(event);
}

void ClipTimelineWidget::keyPressEvent(QKeyEvent *event) {
  if (event->modifiers() == Qt::NoModifier && m_timeline && m_selectedClipId != 0) {
    if (event->key() == Qt::Key_P) {
      if (const AudioClip *clip = m_timeline->clipById(m_selectedClipId)) {
        const CurveMode next = (clip->activeCurve == CurveMode::Pitch) ? CurveMode::None : CurveMode::Pitch;
        m_timeline->setClipCurveMode(m_selectedClipId, next);
        event->accept();
        return;
      }
    } else if (event->key() == Qt::Key_T) {
      if (const AudioClip *clip = m_timeline->clipById(m_selectedClipId)) {
        const CurveMode next = (clip->activeCurve == CurveMode::Tempo) ? CurveMode::None : CurveMode::Tempo;
        m_timeline->setClipCurveMode(m_selectedClipId, next);
        event->accept();
        return;
      }
    }
  }
  QWidget::keyPressEvent(event);
}

void ClipTimelineWidget::wheelEvent(QWheelEvent *event) {
  // Ctrl zooms; Shift is optional so Ctrl+Shift+wheel zooms too.
  if (event->modifiers() & Qt::ControlModifier) {
    const double factor = event->angleDelta().y() >= 0 ? 1.25 : 0.8;
    setPixelsPerSecond(m_pixelsPerSecond * factor, qRound(event->position().x()));
    event->accept();
    return;
  }
  if (event->modifiers() & Qt::ShiftModifier) {
    const int delta = event->angleDelta().x() != 0 ? event->angleDelta().x()
                                                   : event->angleDelta().y();
    m_hScrollBar->setValue(m_hScrollBar->value() - delta / 2);
    event->accept();
    return;
  }
  if (m_vScrollBar->isVisibleTo(this)) {
    m_vScrollBar->setValue(m_vScrollBar->value() - event->angleDelta().y() / 2);
  }
  event->accept();
}

void ClipTimelineWidget::contextMenuEvent(QContextMenuEvent *event) {
  const qint64 frame = xToFrame(event->pos().x());
  quint64 hitTrack = trackIdAt(event->pos());
  if (hitTrack != 0) {
    setActiveTrackId(hitTrack);
  } else {
    hitTrack = m_activeTrackId;
  }

  quint64 hitClip = 0;
  const QList<ClipLayout> hits = clipLayoutsAt(event->pos());
  if (!hits.isEmpty()) {
    hitClip = hits.first().clipId;
    hitTrack = hits.first().trackId;
    if (!m_selectedClipIds.contains(hitClip)) {
      selectClip(hitClip);
    }
  }
  emit contextMenuRequested(event->globalPos(), frame, hitClip, hitTrack);
}

void ClipTimelineWidget::updateHoverCursor(const QPoint &pos) {
  if (trackBoundaryIndexAtY(pos.y()).has_value()) {
    setCursor(Qt::SplitVCursor);
    return;
  }
  for (const TrackLayout &tl : computeTrackLayouts()) {
    if (tl.nameRect.contains(pos)) {
      setCursor(Qt::IBeamCursor);
      return;
    }
  }

  const quint64 hoveredTrackId = trackIdAt(pos);
  const bool inTrackLane = hoveredTrackId != 0 && lanesAreaRect().contains(pos);
  const qint64 hoveredFrame = xToFrame(pos.x());
  const bool inSelection =
      hasSelection() && inTrackLane && m_selectionTrackIds.contains(hoveredTrackId) &&
      hoveredFrame >= m_selectionStartFrame && hoveredFrame <= m_selectionEndFrame;

  const QList<ClipLayout> hits = clipLayoutsAt(pos);
  for (const ClipLayout &cl : hits) {
    if (cl.muteButtonRect.contains(pos) || cl.pitchButtonRect.contains(pos) ||
        cl.tempoButtonRect.contains(pos) || cl.fadeInHandleRect.contains(pos) ||
        cl.fadeOutHandleRect.contains(pos) ||
        cl.fadeInPoly.containsPoint(QPointF(pos), Qt::OddEvenFill) ||
        cl.fadeOutPoly.containsPoint(QPointF(pos), Qt::OddEvenFill)) {
      setCursor(Qt::PointingHandCursor);
      return;
    }
    for (const QPolygonF &poly : cl.customFadePolys) {
      if (!poly.isEmpty() && poly.containsPoint(QPointF(pos), Qt::OddEvenFill)) {
        setCursor(Qt::PointingHandCursor);
        return;
      }
    }
    if (cl.leftTrimRect.contains(pos) || cl.rightTrimRect.contains(pos)) {
      setCursor(Qt::SizeHorCursor);
      return;
    }
    const AudioClip *clip = m_timeline ? m_timeline->clipById(cl.clipId) : nullptr;
    if (clip && clip->activeCurve != CurveMode::None && cl.waveRect.contains(pos)) {
      setCursor(Qt::PointingHandCursor);
      return;
    }
    // The selection body is draggable across clip titles and waveforms;
    // controls above keep their own cursors because they consume the click.
    if (inSelection) {
      setCursor(Qt::OpenHandCursor);
      return;
    }
    if (cl.titleRect.contains(pos)) {
      setCursor(Qt::IBeamCursor);
      return;
    }
    if (cl.headerRect.contains(pos)) {
      setCursor(Qt::OpenHandCursor);
      return;
    }
    setCursor(Qt::IBeamCursor);
    return;
  }
  setCursor(inSelection ? Qt::OpenHandCursor
                        : (inTrackLane ? Qt::IBeamCursor : Qt::ArrowCursor));
}
