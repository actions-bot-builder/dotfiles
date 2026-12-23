#pragma once

#include "../audio/clip_playback_engine.h"
#include "../audio/clip_timeline.h"
#include "../audio/tag_metadata.h"
#include "../project/project_file.h"
#include "../project/session_store.h"
#include "config.h"

#include <common-qt/recent_values.h>

#include <QHash>
#include <QList>
#include <QWidget>

#include <functional>
#include <memory>

// Audio editor main window state and last-applied effects.

class ClipInspectorBar;
class ClipTimelineWidget;
class QAction;
class QCloseEvent;
class QComboBox;
class QDragEnterEvent;
class QDropEvent;
class QLabel;
class QMenu;
class QPushButton;
class QSlider;
class QTemporaryDir;

namespace CommonUi {
class ShortcutMap;
class SmallButton;
}

class MainWindow : public QWidget {
  Q_OBJECT

public:
  explicit MainWindow(QWidget *parent = nullptr);
  ~MainWindow() override;

  /// First file opens as a fresh project when empty (or prompts if dirty);
  /// additional files append onto the timeline so crossjoining is one action.
  void openOrAppendFiles(const QStringList &filePaths);
  void openFile(const QString &filePath, std::function<void()> done = {});
  void appendClipFile(const QString &filePath, quint64 targetTrackId = 0,
                      qint64 targetFrame = -1, bool createNewTrack = false,
                      std::function<void()> done = {}, bool deferViewUpdate = false);

  TimelineDocument *timeline() const { return m_timeline; }
  ClipTimelineWidget *timelineWidget() const { return m_timelineWidget; }
  ClipPlaybackEngine *playbackEngine() const { return m_playback; }
  bool isOriginalSourceFile(const QString &filePath) const;
  Q_INVOKABLE void exportToPath(const QString &outputPath, bool overwritingOriginal = false);

  /// `.mue` project archives. Opening extracts and decodes the embedded audio
  /// asynchronously and reports through projectOpened/projectOpenFailed.
  /// A `recoveredSession` is a journal copy, not a file the user saved: it
  /// stays unsaved so closing offers to write it somewhere permanent.
  bool openProject(const QString &filePath, bool recoveredSession = false);
  bool saveProjectTo(const QString &filePath);
  QString projectPath() const { return m_projectPath; }

  /// Edits that only exist in memory: the undo stack is dirty, or the timeline
  /// was restored from a crashed session's journal and never saved as a project.
  bool hasUnsavedWork() const;

  /// Folder and file name offered by "Open Project…" and "Save As…": the last
  /// project folder, else the last audio folder, else Documents.
  QString projectDialogDirectory() const;
  QString defaultProjectFileName() const;

  SessionStore *sessionStore() const { return m_session; }

signals:
  void projectOpened(const QString &filePath);
  void projectOpenFailed(const QString &filePath, const QString &error);

protected:
  void closeEvent(QCloseEvent *event) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dropEvent(QDropEvent *event) override;

private slots:
  void onOpenClicked();
  void onOpenProjectClicked();
  void onAddClipClicked();
  void onAddTrackWithAudioClicked();
  void onSaveProjectClicked();
  void onSaveProjectAsClicked();
  void onExportAsClicked();
  void onSettingsClicked();
  void onRenameClip(quint64 clipId);
  void onRenameTrackSection(quint64 trackId);
  void onSplitAtLastClick();
  void onCopySelection();
  void onCutSelection();
  void onPasteSelection();
  void onDeleteSelection(bool ripple);
  void onAmplifyDialog();
  void onRemoveSilenceDialog();
  void onAmplifySilenceDialog();
  void onRemoveClippingDialog();
  void onSpacePressed();
  void onRepeatLastEffect();
  void onClipFadesDialog(quint64 clipId);
  void onCrossjoinRequested(quint64 clipId);
  void onTimelineContextMenu(const QPoint &globalPos, qint64 timelineFrame, quint64 clipId,
                             quint64 trackId);
  void onOfferSessionRecovery();

private:
  void appendFilesAsTracks(const QStringList &filePaths, int index);
  void setupUi();
  void setupMenuBar();
  void setupTransportToolbar();
  void setupShortcuts();
  void rebuildRecentMenu();
  void updateStatusText();
  void updateWindowTitle();
  void updateTransportButtons();
  void refreshMetadataSourceCombo();
  void setMetadataSourcePath(const QString &path, bool forceRefresh = false);

  enum class LastEffectKind {
    None,
    Amplify,
    Normalize,
    FadeIn,
    FadeOut,
  };

  struct LastEffect {
    LastEffectKind kind = LastEffectKind::None;
    double gainDb = 0.0;
    double targetPeakDb = -1.0;
    FadeCurve fadeCurve = FadeCurve::Linear;
  };

  /// Applies an effect and remembers it so Ctrl+R can repeat it on the next
  /// selection. Only effects that take parameters worth repeating are stored.
  void applyAmplifyEffect(double gainDb);
  void applyNormalizeEffect(double targetPeakDb, quint64 clipId = 0);
  void applyFadeEffect(bool fadeIn, FadeCurve curve);
  void updateRepeatEffectAction();
  void updateSelectionActions();
  void resetLastEffect();
  bool confirmDiscardIfDirty();
  /// Frames the crossjoin overlaps the two clips by: the selected range when
  /// there is one, otherwise the neutral default.
  qint64 crossjoinOverlapFrames() const;
  void discardRestoredSessionDirectory();
  void releaseEmbeddedProjectState();
  ProjectData currentProjectData() const;
  void warnIfSourceExceedsFullScale(const std::shared_ptr<const AudioSource> &source);

  EditorConfig m_config;
  CommonUi::RecentValues m_recentFiles;
  TimelineDocument *m_timeline = nullptr;
  ClipPlaybackEngine *m_playback = nullptr;
  CommonUi::ShortcutMap *m_shortcuts = nullptr;
  SessionStore *m_session = nullptr;

  ClipTimelineWidget *m_timelineWidget = nullptr;
  ClipInspectorBar *m_inspector = nullptr;
  QMenu *m_recentMenu = nullptr;
  QAction *m_repeatEffectAction = nullptr;
  QAction *m_amplifySilenceAction = nullptr;
  QAction *m_bringClipsForwardAction = nullptr;
  QAction *m_sendClipsBackwardAction = nullptr;
  LastEffect m_lastEffect;
  RemoveSilenceOptions m_lastRemoveSilenceOptions;
  AmplifySilenceOptions m_lastAmplifySilenceOptions;
  RemoveClippingOptions m_lastRemoveClippingOptions;

  QPushButton *m_playPauseBtn = nullptr;
  QPushButton *m_stopBtn = nullptr;
  CommonUi::SmallButton *m_loopBtn = nullptr;
  QSlider *m_volumeSlider = nullptr;
  QLabel *m_timeLabel = nullptr;
  QLabel *m_timeTotalLabel = nullptr;
  QLabel *m_statusLabel = nullptr;
  QLabel *m_clipWarningLabel = nullptr;
  QComboBox *m_metadataSourceCombo = nullptr;

  QString m_primaryFilePath;
  QString m_metadataSourcePath;
  QString m_savedMetadataSourcePath;
  TrackMetadata m_savedProjectMetadata;
  QString m_projectPath;
  bool m_recoveredSession = false;
  /// Extracted .mue audio lives only while this project is open.
  std::shared_ptr<QTemporaryDir> m_embeddedAudioDir;
  QHash<QString, QString> m_embeddedSourceEntries;
  /// Session directory offered for recovery that should disappear once its
  /// project has been loaded into this window.
  QString m_restoredSessionDirectory;
  TrackMetadata m_projectMetadata;
  int m_currentClippingPolicy = 0;
  int m_exportBitDepth = 0;
  QList<AudioClip> m_clipboardClips;
  QList<quint64> m_clipboardTrackIds;
};
