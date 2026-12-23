#pragma once

#include "audio_clip.h"
#include "audio_repair.h"
#include "timeline_command.h"
#include "timeline_state.h"

#include <QHash>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QUndoStack>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>

// Timeline editing operations for silence removal, amplification and clip layout.

struct SilenceRegion {
  qint64 startFrame = 0;
  qint64 endFrame = 0;

  qint64 frameCount() const { return std::max<qint64>(0, endFrame - startFrame); }
  bool operator==(const SilenceRegion &other) const = default;
};

struct RemoveSilenceOptions {
  QList<quint64> selectedTrackIds;
  double thresholdDb = -40.0;
  double minSilenceMs = 50.0;
  double analysisWindowMs = 10.0;
  double offsetMs = 0.0;
  double paddingMs = 0.0;
  double edgeFadeMs = 0.0;
  bool useRms = false;
  bool ignoreEdgeSilence = false;
  qint64 rangeStartFrame = 0;
  qint64 rangeEndFrame = -1; // -1 = end of selected tracks
};

struct RemoveSilenceResult {
  QList<SilenceRegion> regions;
  qint64 totalFramesRemoved = 0;
};

struct AmplifySilenceOptions {
  QList<quint64> selectedTrackIds;
  qint64 rangeStartFrame = 0;
  qint64 rangeEndFrame = 0;
  double thresholdDb = -24.0;
  double targetBaselineDb = -12.0;
  double floorDb = -80.0;
  double maxGainDb = 36.0;
  double minDurationMs = 30.0;
  double analysisWindowMs = 20.0;
  bool useRms = false;
};

struct AmplifySilenceResult {
  int regionsModified = 0;
  int clipsModified = 0;
  double maxBoostAppliedDb = 0.0;
};

struct RemoveClippingOptions {
  QList<quint64> selectedTrackIds;
  qint64 rangeStartFrame = 0;
  qint64 rangeEndFrame = -1; // -1 = end of selected tracks
  ClipRepairOptions repair;
};

/// Non-destructive multi-track, multi-clip audio timeline with snapshot
/// undo/redo, thread-safe per-track mixing/EQ, cross-track snapping, mid-clip
/// fades, and background Rubber Band R3 stretching.
class TimelineDocument : public QObject {
  Q_OBJECT

public:
  /// A command's before/after image; kept as an alias so the document reads the
  /// same whether the state is pushed onto the stack or written to a project.
  using Snapshot = TimelineState;

  explicit TimelineDocument(QObject *parent = nullptr);
  ~TimelineDocument() override;

  int sampleRate() const { return m_sampleRate; }
  void setSampleRate(int sampleRate);

  QUndoStack *undoStack() { return &m_undoStack; }
  const QUndoStack *undoStack() const { return &m_undoStack; }

  TimelineState state() const { return TimelineState{m_tracks, m_clips}; }
  quint64 nextTrackId() const { return m_nextTrackId; }
  quint64 nextClipId() const { return m_nextClipId; }

  /// Replaces the whole document (project load / crash recovery): the undo
  /// stack starts over and the id counters keep new clips unique.
  void restoreState(const TimelineState &state, int sampleRate, quint64 nextTrackId,
                    quint64 nextClipId);

  const QList<AudioTrack> &tracks() const { return m_tracks; }
  const AudioTrack *trackById(quint64 trackId) const;
  quint64 defaultTrackId() const;
  quint64 addTrack(const QString &name = QString());
  bool removeTrack(quint64 trackId);
  bool setTrackName(quint64 trackId, const QString &name);
  bool setTrackMuted(quint64 trackId, bool muted);
  bool setTrackEffects(quint64 trackId, const CommonUi::AudioEffects &effects,
                       bool undoable = true);
  void commitTrackEffects(quint64 trackId, const CommonUi::AudioEffects &beforeEffects);

  const QList<AudioClip> &clips() const { return m_clips; }
  QList<AudioClip> clipsOnTrack(quint64 trackId) const;
  const AudioClip *clipById(quint64 clipId) const;
  const AudioClip *clipAtFrame(qint64 timelineFrame, quint64 trackId = 0) const;
  bool setClipName(quint64 clipId, const QString &name);

  qint64 totalFrames() const;
  qint64 trackEndFrame(quint64 trackId) const;
  double totalSeconds() const;
  bool isEmpty() const { return m_clips.isEmpty(); }

  void clear();
  quint64 appendSource(const std::shared_ptr<const AudioSource> &source, quint64 trackId = 0);
  quint64 appendSourceToNewTrack(const std::shared_ptr<const AudioSource> &source);
  quint64 insertSourceAt(const std::shared_ptr<const AudioSource> &source, qint64 timelineFrame,
                         quint64 trackId = 0);

  bool moveClip(quint64 clipId, qint64 newTimelineStartFrame,
                const QString &undoText = QStringLiteral("Move clip"));
  bool moveClipToTrack(quint64 clipId, quint64 newTrackId, qint64 newTimelineStartFrame,
                       const QString &undoText = QStringLiteral("Move clip"));
  bool moveClipsBy(const QList<quint64> &clipIds, qint64 frameDelta, int trackDelta,
                   const QString &undoText = QStringLiteral("Move clips"));
  /// Moves selected clips one layer forward or backward in their track sections.
  bool moveClipsInStack(const QList<quint64> &clipIds, bool forward);
  qint64 snapFrameForMove(quint64 movingClipId, qint64 proposedStartFrame,
                          qint64 toleranceFrames, qint64 *snappedEdgeFrame = nullptr) const;
  qint64 snapFrameForMove(const QList<quint64> &movingClipIds, quint64 anchorClipId,
                          qint64 proposedAnchorStartFrame, qint64 toleranceFrames,
                          qint64 *snappedEdgeFrame = nullptr) const;

  bool trimClip(quint64 clipId, qint64 newTimelineStartFrame, qint64 newSourceStartFrame,
                qint64 newSourceFrameCount);
  bool splitClipAt(quint64 clipId, qint64 timelineFrame);
  bool splitAtSelection(qint64 startFrame, qint64 endFrame, quint64 trackId = 0);
  bool splitAtSelection(qint64 startFrame, qint64 endFrame,
                        const QList<quint64> &trackIds);
  bool removeClip(quint64 clipId);
  bool deleteRange(qint64 startFrame, qint64 endFrame, bool ripple, quint64 trackId = 0);
  bool deleteRange(qint64 startFrame, qint64 endFrame, bool ripple,
                   const QList<quint64> &trackIds);
  QList<SilenceRegion> detectSilenceRegions(const RemoveSilenceOptions &options) const;
  bool removeSilence(const RemoveSilenceOptions &options,
                     RemoveSilenceResult *outResult = nullptr);
  static int previewAmplifySilenceSnapshot(
      const QList<AudioTrack> &tracks, const QList<AudioClip> &clips,
      int sampleRate, const AmplifySilenceOptions &options,
      double *outMaxBoostDb = nullptr, const std::atomic_bool *cancel = nullptr);
  int previewAmplifySilence(const AmplifySilenceOptions &options,
                            double *outMaxBoostDb = nullptr) const;
  bool amplifySilence(const AmplifySilenceOptions &options,
                      AmplifySilenceResult *outResult = nullptr);
  AudioRepair::ScanSummary previewRemoveClipping(const RemoveClippingOptions &options) const;
  bool removeClipping(const RemoveClippingOptions &options,
                      AudioRepair::ScanSummary *outSummary = nullptr);
  /// Moves the audio fragments intersecting a time selection as one undoable
  /// edit. Each fragment stays in its original track section.
  bool moveRangeBy(qint64 startFrame, qint64 endFrame, const QList<quint64> &trackIds,
                   qint64 frameDelta);
  /// Snaps the selected range's leading or trailing edge to a nearby clip edge
  /// on one of its selected tracks.
  qint64 snapDeltaForRangeMove(qint64 startFrame, qint64 endFrame,
                               const QList<quint64> &trackIds, qint64 proposedDelta,
                               qint64 toleranceFrames,
                               qint64 *snappedEdgeFrame = nullptr) const;

  QList<AudioClip> copyRange(qint64 startFrame, qint64 endFrame, quint64 trackId = 0,
                             quint64 fallbackClipId = 0) const;
  QList<AudioClip> copyRange(qint64 startFrame, qint64 endFrame,
                             const QList<quint64> &trackIds,
                             quint64 fallbackClipId = 0) const;
  bool pasteClips(const QList<AudioClip> &clipboardClips, qint64 targetStartFrame,
                  quint64 targetTrackId = 0);

  bool setClipGainDb(quint64 clipId, double gainDb);
  bool amplifyRange(qint64 startFrame, qint64 endFrame, double gainDb, quint64 trackId = 0);
  bool amplifyRange(qint64 startFrame, qint64 endFrame, double gainDb,
                    const QList<quint64> &trackIds);
  bool normalizeClip(quint64 clipId, double targetPeakDb = -1.0);
  bool setClipMuted(quint64 clipId, bool muted);
  bool setClipFades(quint64 clipId, qint64 fadeInFrames, qint64 fadeOutFrames,
                    FadeCurve fadeInCurve, FadeCurve fadeOutCurve,
                    double fadeInIntensity = 1.0, double fadeOutIntensity = 1.0);
  bool setCustomFade(quint64 clipId, int index, qint64 startFrame, qint64 endFrame,
                     double intensity);
  bool applyFadeToRange(qint64 startFrame, qint64 endFrame, bool fadeIn,
                        FadeCurve curve = FadeCurve::Linear, quint64 trackId = 0);
  bool applyFadeToRange(qint64 startFrame, qint64 endFrame, bool fadeIn,
                        FadeCurve curve, const QList<quint64> &trackIds);
  bool setClipStretch(quint64 clipId, double tempoRatio, double pitchSemitones);
  bool setClipStretchCurve(quint64 clipId, const QList<StretchCurveNode> &curve);
  bool setClipCurveMode(quint64 clipId, CurveMode mode);
  bool stretchRange(qint64 startFrame, qint64 endFrame, double tempoRatio, double pitchSemitones,
                    quint64 trackId = 0, quint64 *outPrimaryClipId = nullptr,
                    qint64 *outNewStartFrame = nullptr, qint64 *outNewEndFrame = nullptr);
  bool resetClipEffects(quint64 clipId);

  bool crossjoinClips(quint64 leftClipId, quint64 rightClipId, qint64 overlapFrames);
  bool crossjoinWithNeighbor(quint64 clipId, qint64 overlapFrames);

  /// Thread-safe PCM mixer used both by live `QAudioSink` playback and export.
  void mixBlock(qint64 startFrame, qint64 frameCount, float *outInterleavedStereo,
                bool *clipped = nullptr) const;
  void mixBlockWithTrackProcessor(
      qint64 startFrame, qint64 frameCount,
      const std::function<void(const AudioTrack &track, float *trackStereo, qint64 frames)>
          &trackProcessor,
      float *outInterleavedStereo, bool *clipped = nullptr) const;

  Snapshot mixSnapshot() const;

  bool hasUnsavedChanges() const { return !m_undoStack.isClean(); }
  void markClean() { m_undoStack.setClean(); }

  int activeStretchJobs() const { return m_activeStretchJobs; }
  int activeRepairJobs() const { return m_activeRepairJobs; }

signals:
  void timelineChanged();
  void clipStretchFinished(quint64 clipId);
  void stretchActivityChanged(bool active);
  void clipRepairFinished(quint64 clipId);
  void repairActivityChanged(bool active);

  /// Emitted for every command the undo stack applies or reverts (`Applied`,
  /// `Undone`, `Redone`) and whenever the document is replaced (`Reset`). The
  /// session journal uses it to export state at each step; the undo/redo walk
  /// itself is never added as a command.
  void historyEvent(TimelineHistoryEventKind kind, const QString &text);

private:
  void ensureDefaultTrack();
  void pushSnapshot(const Snapshot &before, const Snapshot &after, const QString &text);
  void applySnapshot(const Snapshot &snapshot);
  void syncMixSnapshot();
  void scheduleStretchForClip(quint64 clipId);
  void cancelAllStretches();
  void scheduleRepairForClip(quint64 clipId);
  void cancelAllRepairs();
  qint64 nextStackOrder(quint64 trackId) const;

  static qint64 findClipIndex(const QList<AudioClip> &clips, quint64 clipId);
  static qint64 findTrackIndex(const QList<AudioTrack> &tracks, quint64 trackId);
  static void sortClipsByStart(QList<AudioClip> &clips);

  int m_sampleRate = 48000;
  quint64 m_nextTrackId = 1;
  quint64 m_nextClipId = 1;
  QList<AudioTrack> m_tracks;
  QList<AudioClip> m_clips;
  QUndoStack m_undoStack;

  mutable QMutex m_mixMutex;
  Snapshot m_mixSnapshot;

  QHash<quint64, std::shared_ptr<std::atomic_bool>> m_stretchCancels;
  QHash<quint64, quint64> m_stretchGenerations;
  quint64 m_nextStretchGen = 1;
  int m_activeStretchJobs = 0;

  QHash<quint64, std::shared_ptr<std::atomic_bool>> m_repairCancels;
  QHash<quint64, quint64> m_repairGenerations;
  quint64 m_nextRepairGen = 1;
  int m_activeRepairJobs = 0;
};
