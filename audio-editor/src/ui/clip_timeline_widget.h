#pragma once

#include "../audio/clip_timeline.h"

#include <QHash>
#include <QFont>
#include <QList>
#include <QPointer>
#include <QPolygonF>
#include <QScrollBar>
#include <QWidget>

#include <optional>

namespace CommonUi {
class EqualizerButton;
class PopoverCard;
class SmallButton;
}

/// Audacity-style multi-track stacked waveform timeline supporting zoom/pan,
/// range selection, cross-track clip drag-and-snap, edge trimming, fade corner
/// handles, mid-clip fade overlays, per-track mute & equalizer popups, and
/// playhead scrubbing.
class ClipTimelineWidget : public QWidget {
  Q_OBJECT

public:
  explicit ClipTimelineWidget(TimelineDocument *timeline, QWidget *parent = nullptr);
  ~ClipTimelineWidget() override;

  void setPlayheadFrame(qint64 frame);
  qint64 playheadFrame() const { return m_playheadFrame; }

  void setLastPlayStartFrame(std::optional<qint64> frame);
  void clearLastPlayStartFrame();
  std::optional<qint64> lastPlayStartFrame() const { return m_lastPlayStartFrame; }

  quint64 selectedClipId() const { return m_selectedClipId; }
  const QList<quint64> &selectedClipIds() const { return m_selectedClipIds; }
  void selectClip(quint64 clipId);

  quint64 activeTrackId() const { return m_activeTrackId; }
  void setActiveTrackId(quint64 trackId);

  void setIsPlayingCallback(std::function<bool()> callback) { m_isPlayingCallback = std::move(callback); }
  bool isAudioPlaying() const { return m_isPlayingCallback ? m_isPlayingCallback() : false; }

  quint64 trackIdAt(const QPoint &pos) const;
  qint64 frameAt(const QPoint &pos) const;

  bool hasSelection() const { return m_selectionEndFrame > m_selectionStartFrame; }
  qint64 selectionStartFrame() const { return m_selectionStartFrame; }
  qint64 selectionEndFrame() const { return m_selectionEndFrame; }
  const QList<quint64> &selectionTrackIds() const { return m_selectionTrackIds; }
  void setSelection(qint64 startFrame, qint64 endFrame);
  void setSelection(qint64 startFrame, qint64 endFrame,
                    const QList<quint64> &trackIds);
  void clearSelection();

  void toggleClipPitchCurve(quint64 clipId);
  void toggleClipTempoCurve(quint64 clipId);

  double pixelsPerSecond() const { return m_pixelsPerSecond; }
  void setPixelsPerSecond(double pps, int anchorViewX = -1);
  void zoomIn();
  void zoomOut();
  void zoomToFit();
  void fitTracksToWindow();
  void resetTrackHeights();
  void zoomToSelection();

  QSize sizeHint() const override;

signals:
  void selectedClipChanged(quint64 clipId);
  void selectedClipsChanged(const QList<quint64> &clipIds);
  void activeTrackChanged(quint64 trackId);
  void selectionChanged(qint64 startFrame, qint64 endFrame);
  void playheadSeekRequested(qint64 frame);
  void renameClipRequested(quint64 clipId);
  void renameTrackRequested(quint64 trackId);
  void contextMenuRequested(const QPoint &globalPos, qint64 timelineFrame, quint64 clipId,
                            quint64 trackId);

protected:
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void changeEvent(QEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;
  void contextMenuEvent(QContextMenuEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  struct ViewState {
    double pixelsPerSecond = 60.0;
    qint64 scrollOffsetFrames = 0;
    int verticalScrollPx = 0;
    QHash<quint64, int> trackHeights;
  };

  enum class DragMode {
    None,
    SeekRuler,
    SelectRange,
    MoveRange,
    MoveClip,
    TrimLeft,
    TrimRight,
    FadeIn,
    FadeOut,
    CustomFade,
    StretchCurveDrag,
    ResizeTrack,
  };

  struct TrackLayout {
    quint64 trackId = 0;
    QRect sectionRect;
    QRect headerRect;
    QRect laneRect;
    QRect nameRect;
    qreal waveTop = 0.0;
    qreal waveBottom = 0.0;
  };

  struct ClipLayout {
    quint64 clipId = 0;
    quint64 trackId = 0;
    qint64 stackOrder = 0;
    QRectF outerRect;
    QRectF headerRect;
    QRectF titleRect;
    QRectF muteButtonRect;
    QRectF tempoButtonRect;
    QRectF pitchButtonRect;
    QRectF waveRect;
    QRectF leftTrimRect;
    QRectF rightTrimRect;
    QRectF fadeInHandleRect;
    QRectF fadeOutHandleRect;
    QPolygonF fadeInPoly;
    QPolygonF fadeOutPoly;
    QList<QPolygonF> customFadePolys;
  };

  struct TrackControls {
    CommonUi::SmallButton *muteBtn = nullptr;
    CommonUi::EqualizerButton *eqBtn = nullptr;
  };

  struct ClipMoveOrigin {
    qint64 timelineStartFrame = 0;
    quint64 trackId = 0;
  };

  QRect rulerRect() const;
  QRect tracksAreaRect() const;
  QRect lanesAreaRect() const;
  int trackHeaderWidth() const;
  QFont trackLabelFont() const;
  std::optional<int> trackBoundaryIndexAtY(int y) const;

  qint64 xToFrame(double x) const;
  double frameToX(qint64 frame) const;
  QList<TrackLayout> computeTrackLayouts() const;
  QList<ClipLayout> computeClipLayouts() const;
  QList<ClipLayout> clipLayoutsAt(const QPoint &pos) const;
  ViewState viewState() const;
  void applyViewState(const ViewState &state);
  void setClipSelection(const QList<quint64> &clipIds, quint64 primaryClipId = 0);
  void selectClipWithModifiers(quint64 clipId, Qt::KeyboardModifiers modifiers);
  QList<quint64> trackIdsForVerticalSelection(quint64 anchorTrackId, int y) const;
  void updateScrollBars();
  void syncTrackControls();
  void openTrackEqualizer(quint64 trackId);
  void recordSeekAnchor(qint64 frame);
  bool beginRangeMoveIfSelected(quint64 trackId, qint64 frame,
                                Qt::KeyboardModifiers modifiers);
  qint64 displayedSelectionStartFrame() const;
  qint64 displayedSelectionEndFrame() const;
  void updateHoverCursor(const QPoint &pos);
  void drawRuler(QPainter &painter, const QRect &rect) const;
  void drawTrackSection(QPainter &painter, const AudioTrack &track,
                        const TrackLayout &layout) const;
  void drawClip(QPainter &painter, const AudioClip &clip, const ClipLayout &layout,
                const QRect &clipLaneRect, const QRect &paintRect) const;
  void drawCrossjoinOverlaps(QPainter &painter, const TrackLayout &trackLayout,
                             const QList<ClipLayout> &layouts) const;

  TimelineDocument *m_timeline = nullptr;
  QScrollBar *m_hScrollBar = nullptr;
  QScrollBar *m_vScrollBar = nullptr;
  QHash<quint64, TrackControls> m_trackControls;
  quint64 m_openEqTrackId = 0;

  qint64 m_playheadFrame = 0;
  std::optional<qint64> m_lastPlayStartFrame;
  std::optional<qint64> m_currentSeekAnchor;
  quint64 m_selectedClipId = 0;
  QList<quint64> m_selectedClipIds;
  quint64 m_activeTrackId = 0;
  qint64 m_selectionStartFrame = 0;
  qint64 m_selectionEndFrame = 0;
  QList<quint64> m_selectionTrackIds;
  qint64 m_rangeMoveStartFrame = 0;
  qint64 m_rangeMoveEndFrame = 0;

  double m_pixelsPerSecond = 60.0;
  mutable int m_cachedTrackHeaderWidth = -1;
  qint64 m_scrollOffsetFrames = 0;
  int m_verticalScrollPx = 0;

  DragMode m_dragMode = DragMode::None;
  quint64 m_dragClipId = 0;
  qint64 m_dragAnchorFrame = 0;
  qint64 m_dragOrigTimelineStart = 0;
  quint64 m_dragOrigTrackId = 0;
  qint64 m_dragOrigSourceStart = 0;
  qint64 m_dragOrigSourceCount = 0;
  qint64 m_dragOrigFadeIn = 0;
  qint64 m_dragOrigFadeOut = 0;
  qint64 m_dragPreviewStart = 0;
  quint64 m_dragPreviewTrackId = 0;
  qint64 m_dragPreviewSourceStart = 0;
  qint64 m_dragPreviewSourceCount = 0;
  qint64 m_dragPreviewFadeIn = 0;
  qint64 m_dragPreviewFadeOut = 0;
  double m_dragOrigFadeIntensity = 1.0;
  double m_dragPreviewFadeIntensity = 1.0;
  int m_dragCustomFadeIndex = -1;
  int m_dragActiveNodeIdx = -1;
  QPoint m_dragLastMousePos;
  CurveMode m_dragCurveMode = CurveMode::None;
  QList<StretchCurveNode> m_dragPreviewStretchCurve;
  QList<StretchCurveNode> m_dragOrigStretchCurve;
  std::optional<qint64> m_snapGuideFrame;
  QHash<quint64, int> m_trackHeights;
  quint64 m_resizingTrackId = 0;
  int m_dragStartTrackH = 0;
  int m_dragStartMouseY = 0;
  QPoint m_dragPressPos;
  bool m_rangeDragOccurred = false;
  quint64 m_selectionAnchorTrackId = 0;
  QList<quint64> m_clipSelectionBeforePress;
  quint64 m_clipSelectionPrimaryBeforePress = 0;
  bool m_dragMoveOccurred = false;
  bool m_collapseSelectionOnClick = false;
  QList<quint64> m_dragMoveIds;
  QHash<quint64, ClipMoveOrigin> m_dragMoveOrigins;
  qint64 m_dragPreviewDeltaFrames = 0;
  int m_dragPreviewTrackDelta = 0;
  std::function<bool()> m_isPlayingCallback;
  QPointer<CommonUi::PopoverCard> m_openEqPopover;
  CommonUi::AudioEffects m_openEqBeforeEffects;
};
