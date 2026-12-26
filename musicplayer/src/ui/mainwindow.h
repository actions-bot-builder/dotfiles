#pragma once

#include "../models/library_filter_proxy.h"
#include "../models/play_history.h"
#include "../models/playlist_manager.h"
#include "../models/track_model.h"
#include "../scrobbler/listenbrainz_scrobbler.h"
#include "ab_repeat_widget.h"
#include "config.h"
#include "cover_art.h"
#include "track_table.h"
#include "volume_popover.h"
#include <common-qt/audio_effects.h>
#include <common-qt/audio_engine.h>
#include <common-qt/mpris_service.h>
#include <common-qt/navigation_history.h>
#include <common-qt/search_bar.h>
#include <common-qt/small_button.h>
#include <common-qt/waveform_bar.h>
#include <QLabel>
#include <QAction>
#include <QHash>
#include <QList>
#include <QListView>
#include <QPoint>
#include <QPointer>
#include <QPushButton>
#include <QPersistentModelIndex>
#include <QSet>
#include <QSplitter>
#include <QStringList>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTimer>
#include <QThreadPool>
#include <QWidget>
#include <atomic>
#include <memory>
#include <random>

class QMoveEvent;
class QVBoxLayout;

namespace CommonUi {
class ButtonGroup;
class ColumnPersistence;
class EqualizerPanel;
class GripSplitter;
class LoggingNetworkAccessManager;
class PersistedSplitter;
class SearchHighlighter;
class NetworkImageCache;
} // namespace CommonUi

class EqualizerButton;
class SettingsDialog;
class SpotifyCoverSearch;

class PlaylistListDelegate : public QStyledItemDelegate {
  Q_OBJECT
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;
  QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};

/// The player window: library and playlist views, playback controls, and the
/// session it restores on the next launch.
class MainWindow : public QWidget {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "org.dotfiles.musicplayer")

public:
  explicit MainWindow(QWidget *parent = nullptr);
  ~MainWindow() override;
  /// Sets the initial state before the app bootstrap performs its first show().
  void prepareMinimizedStartup();
  /// Publishes the plasmoid D-Bus service, retrying while a previous instance
  /// still owns the name. `attempt` is the retry number, 0 on the first call.
  void registerPlasmoidDbus(int attempt = 0);

  /// Plays files handed over by a file manager. Songs already in the library
  /// continue into the surrounding Ctrl+1 queue; when any file is outside the
  /// library, only the opened selection is shown in a transient in-memory table
  /// and played. Nothing is written to playlists or the library folders.
  void openFilesFromFileManager(const QStringList &filePaths);
  const QList<TrackItem> &activePlayQueue() const { return m_activePlayQueue; }
  int activeQueueIndex() const { return m_activeQueueIndex; }
  const QList<PlayHistoryEntry> &playHistory() const { return m_playHistory.entries(); }
  CommonUi::AudioEngine *audioEngine() const { return m_audio; }
  QString currentPlaylistName() const;
  QString selectedTrackPath() const;
  /// Saves playlist, search, A-B markers and position before an external
  /// termination (SIGTERM from `make install`, SIGINT, SIGHUP).
  void prepareForSignalExit();
public slots:
  void onPlayPauseClicked();
  void onNextClicked();
  void onPrevClicked();
  /// Transport commands for the plasmoids. They are separate from the private
  /// ``on*Clicked`` handlers so the widgets never depend on MPRIS object paths.
  void togglePlayPause();
  /// Ensures playback is running without pausing a track that is already
  /// playing; used by `--play` handoffs and deferred plasmoid start requests.
  void startPlayback();
  void stopPlayback();
  /// Brings the window forward and opens the settings dialog.
  void openSettings();
  void onLibraryViewRequested();
  QString plasmoidStatusJson();
  /// Read-only D-Bus method; keep it in slots for the plasmoid interface.
  QString plasmoidTracksJson(const QString &playlistName) const; // clazy:exclude=const-signal-or-slot
  void requestPlasmoidArtwork(const QString &filePath);
  void playTrackFromPlasmoid(const QString &playlistName, int row, const QString &filePath);
  void setPlasmoidLibrarySort(int column, int order);
  void setPlasmoidSearchQuery(const QString &query);
  void openSpotifyArtist(const QString &url);
  /// Selects a playlist in the running player; a slot so the plasmoids can
  /// switch playlists over D-Bus.
  void selectPlaylist(const QString &name);
  void focusCurrentTrackInList();
  /// Selects the first row of the result table and gives it the focus; false
  /// when the current search/view has no rows. Bound to Arrow Down in the
  /// search box, the counterpart of Arrow Up on the first row.
  bool focusFirstTrackRow();
  void navigateHistoryBack();
  void navigateHistoryForward();
  void handleDeletePressed();
  void cancelPendingTrash();
  void playRow(int row);
  void playTrackByPath(const QString &filePath);
  void seekMs(qint64 positionMs);
  void seekRelative(qint64 deltaMs);
  void toggleLoopAt(qint64 positionMs);
  void toggleShuffle();
  void cycleRepeatMode();
  void setRepeatMode(int mode);
  void exportPlasmoidStatus();
  void publishPlasmoidTracks();

signals:
  void plasmoidStatusChanged(const QString &statusJson);
  void plasmoidTracksChanged(const QString &tracksJson);
  void plasmoidArtistLinksChanged();
  void plasmoidArtworkReady(const QString &filePath, const QString &artUrl);

protected:
  void closeEvent(QCloseEvent *event) override;
  void moveEvent(QMoveEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
  void onPlayTrack(const QModelIndex &index);
  void onTrackFinished();
  void onPositionChanged(qint64 posMs);
  void onDurationChanged(qint64 durMs);
  void onPlaybackStateChanged(CommonUi::PlaybackState state);
  void onSearchTextChanged(const QString &text);
  void onPlaylistSelectionChanged();
  void onPlaylistContextMenu(const QPoint &pos);
  void onNewPlaylistClicked();
  void onSettingsClicked();
  void onVolumeClicked();
  void onHistoryClicked();
  /// Shows the equalizer deck beside the track table, or destroys it again to
  /// return its memory and the full table width.
  void onEqualizerClicked();
  void playHistoryEntry(int index);
  void onTrackContextMenu(const QPoint &pos);
  void onNowPlayingContextMenu(const QPoint &pos);
  /// Right click on the waveform: the context menu of the song that is open in
  /// the player.
  void onWaveformContextMenu(const QPoint &globalPos);
  void onAddCoverArtClicked();
  void onEditTagsSelected(const TrackItem &item);
  void refreshSpotifyFollowedArtists();
  void onAdjustVolumeSelected(const QList<TrackItem> &items);
  /// Prompts for one date and applies it to the file modification time of
  /// every selected song, keeping each file's time of day.
  void onSetModificationDateSelected(const QList<TrackItem> &items);
  void onSyncPlaylistsClicked();
  void onSortIndicatorChanged(int column, Qt::SortOrder order);
  void onReorderDragStarted();
  void onTracksDropped(const QStringList &sourcePaths, const QString &destinationPath,
                       bool beforeDestination);
  void onFilesDropped(const QStringList &filePaths);

private:
  // The startup regression test checks that library loading leaves no Spotify
  // jobs queued.
  friend class PlayQueueTest;

  void setupUi();
  void setupTopBar(QVBoxLayout *rootLayout);
  void setupNavBar(QVBoxLayout *rootLayout);
  void setupLibraryPane();
  void setupTrackTable();
  void setupFooter(QVBoxLayout *rootLayout);
  void setupTrackSplitter(QVBoxLayout *rootLayout);
  void setupShortcuts();
  void setupPlaylistModelSync();
  void addDroppedFilesToPlaylist(const QStringList &filePaths, const QString &playlistName);
  void setPlaylistDropTarget(const QModelIndex &index);
  bool pathIsInConfiguredFolders(const QString &filePath) const;
  void showFolderNotConfiguredToast(const QString &filePath);
  void updatePlayQueueFromView(int currentRow = -1);
  /// Rebuilds the shuffled queue order, putting `currentIndex` first so the
  /// very next track is drawn from the rest of the queue.
  void rebuildShuffleOrder(int currentIndex);
  /// Next/previous index in the shuffled order; -1 when the queue is exhausted
  /// and repeat is off.
  int nextShuffledIndex();
  int previousShuffledIndex();
  /// True once a track has been started from a view, i.e. next/prev have a
  /// queue to walk. Merely browsing another view must leave it alone.
  bool hasLoadedPlaybackQueue() const {
    return !m_activePlayQueue.isEmpty() && m_activeQueueIndex >= 0;
  }
  void scanMusicLibrary();
  void updateCoverArt(const QString &filePath);
  void updateTrackDuration(const QString &filePath, qint64 durationMs, bool persist = false);
  void onFindAlbumArtOnline(const QList<TrackItem> &items);
  void onAlbumArtChanged(const QString &filePath);
  void setNowPlayingText(const QString &text);
  /// Sets the title line and the artist avatars beside it from one track.
  void setNowPlayingTrack(const TrackItem &item);
  void updateNowPlayingLabel();
  void playTrackItem(const TrackItem &item);
  void recordPlayHistory(const TrackItem &track);
  /// The library entry (or freshly read metadata) of the file the engine has
  /// open; empty when nothing is loaded.
  TrackItem nowPlayingTrack() const;
  /// True when the track list owns the keyboard focus, i.e. Space and Enter
  /// mean "act on the selected track" rather than the global shortcut.
  bool trackTableHasFocus() const;
  /// Reveals the selected track in the file manager. False when nothing is
  /// selected, so Space can fall back to toggling playback.
  bool revealSelectedTrack();
  void playSelectedTrack();
  void updatePlayPauseButton();
  void updateVolumeButtonIcon();
  void updateShuffleButton();
  void updateEqualizerButton();
  void toggleAudioEffectsBypass();
  void showEqualizerPanel();
  void hideEqualizerPanel();
  void onAudioEffectsChanged(const CommonUi::AudioEffects &effects);
  void scheduleEffectsTempRender();
  void startEffectsTempRender();
  void clearRenderedEffectsTemp(bool deleteFile = true);
  void onTrackLoadedForEffects(const QString &filePath);
  /// Prompts for a destination and renders the current effects into a copy.
  void onDownloadAudioEffects();
  void applyColumnConfiguration();
  void saveColumnConfiguration();
  void saveMachineConfig();
  void applyViewSort();
  void adoptStoredHeaderSort();
  void restorePlaybackSession(qint64 savedLoopA = -1, qint64 savedLoopB = -1);
  /// Re-applies the crash-recovered A-B markers on the engine.
  void applyRestoredLoop(qint64 savedLoopA, qint64 savedLoopB);
  void restorePlaylistView();
  void ensurePlayQueueInitialized();
  void updateTimeLabelWidth(qint64 durationMs);
  QString spotifyArtistImagePath(const QString &artistName) const;
  QString spotifyArtistThumbnailPath(const QString &artistName) const;
  void syncPlaylistsWithM3u8(bool interactive);
  /// GUI-thread half of the sync: prompt for the divergences the worker found.
  void handleM3u8Conflicts(const QList<PlaylistSyncChange> &conflicts, bool interactive);
  void refreshPlaylistLibraryIndex();
  void updatePlaylistMembershipHighlights();
  QList<TrackItem> selectedTracks(const QModelIndex &fallback) const;
  int currentViewRowForFile(const QString &filePath) const;
  QStringList libraryArtistNames() const;
  void showArtistContextMenu(const TrackTable::ArtistCircleTarget &target,
                             const QString &trackTitle, const QPoint &globalPos);
  void onAliasArtistSelected(const QString &artistName);
  void setArtistAlias(const QString &aliasArtist, const QString &targetArtist);
  void showTrackContextMenuForItems(const QList<TrackItem> &items, const QPoint &globalPos,
                                    bool includeFocusPlaying = false);
  void linkSpotifyArtist(const QString &artistName, const QString &songTitle = {});
  void applySpotifyArtistLink(const QString &artistName, const QString &url,
                              const QString &imageUrl);
  void removeSpotifyArtistLink(const QString &artistName);
  void showAddArtistPopover(const QStringList &missingAuthors, const QString &songTitle,
                            const QPoint &globalPos);
  void reindexSpotifyArtist(const QString &artistName,
                            const QStringList &preferredTitles = {});
  void reindexAllSpotifyArtists(bool includeLinked);
  void processNextAutoIndexJob();
  void followSpotifyArtist(const QString &artistName, const QString &spotifyUrl);
  void setSpotifyArtistFollowing(const QString &artistName, const QString &spotifyUrl,
                                 bool following, SettingsDialog *settingsDialog = nullptr);
  TrackTable::ArtistLinkInfo artistLinkInfoFor(const QString &artistName);

  void startPendingTrash(const QList<int> &sourceRows);
  void confirmPendingTrash();
  void trashTracks(const QList<TrackItem> &tracks);
  void restoreTracks(const QList<TrackItem> &tracks);
  void applyTrackTrashState(const QString &filePath, bool isTrashed, const QString &trashPath);
  QString trashPathForFile(const QString &filePath) const;

  enum class PlaybackOrigin { Library, Playlist, Transient };
  struct ViewHistoryEntry {
    LibraryFilterProxy::ViewMode viewMode = LibraryFilterProxy::LibraryView;
    QString playlistName;
    bool operator==(const ViewHistoryEntry &other) const {
      return viewMode == other.viewMode && playlistName == other.playlistName;
    }
  };
  void recordViewHistory(LibraryFilterProxy::ViewMode mode, const QString &playlistName);
  void applyHistoryEntry(const ViewHistoryEntry &entry);
  void updateMprisTrack(const TrackItem &item);
  void wireMprisRequests();

  PlayerConfig m_config;
  ArtistLinksConfig m_artistLinks;
  MachineConfig m_machineConfig;
  CommonUi::NetworkImageCache *m_spotifyArtistImageCache = nullptr;
  QSet<QString> m_spotifyArtistImagesBeingNormalized;
  CommonUi::LoggingNetworkAccessManager *m_spotifyNetwork = nullptr;
  QHash<QString, QList<QPointer<QAction>>> m_spotifyArtistImageActions;
  SpotifyCoverSearch *m_spotifyArtistMatcher = nullptr;
  struct ArtistIndexJob {
    QString artistName;
    QStringList songTitles;
    int titleIndex = 0;
    bool overwriteExisting = false;
    bool interactive = false;
  };
  QList<ArtistIndexJob> m_autoIndexQueue;
  bool m_autoIndexInFlight = false;
  QSet<QString> m_attemptedAutoIndexKeys;
  CommonUi::AudioEngine *m_audio = nullptr;
  PlaylistManager *m_playlistMgr = nullptr;
  CommonUi::MprisService *m_mpris = nullptr;
  ListenBrainzScrobbler *m_scrobbler = nullptr;

  TrackModel *m_libraryModel = nullptr;
  LibraryFilterProxy *m_proxyModel = nullptr;

  QList<TrackItem> m_activePlayQueue;
  int m_activeQueueIndex = -1;

  std::mt19937 m_shuffleRng;
  QList<int> m_shuffleOrder;
  int m_shufflePosition = -1;

  qint64 m_trackStartedEpochSec = 0;
  qint64 m_accumulatedListenMs = 0;
  qint64 m_lastPosSampleMs = 0;
  bool m_scrobbledCurrent = false;

  CommonUi::SearchBar *m_searchEdit = nullptr;
  CommonUi::SearchHighlighter *m_highlighter = nullptr;
  TrackTable *m_trackTable = nullptr;
  QListView *m_playlistView = nullptr;
  QPersistentModelIndex m_playlistDropTarget;
  CommonUi::PersistedSplitter *m_splitter = nullptr;
  QWidget *m_playbackControlsWidget = nullptr;
  CommonUi::SmallButton *m_libraryBtn = nullptr;
  QPushButton *m_playPauseBtn = nullptr;
  QPushButton *m_prevBtn = nullptr;
  QPushButton *m_nextBtn = nullptr;
  CommonUi::SmallButton *m_volumeBtn = nullptr;
  CommonUi::SmallButton *m_historyBtn = nullptr;
  CommonUi::ButtonGroup *m_navButtonGroup = nullptr;
  QPushButton *m_shuffleBtn = nullptr;
  EqualizerButton *m_equalizerBtn = nullptr;
  CommonUi::EqualizerPanel *m_equalizerPanel = nullptr;
  CommonUi::GripSplitter *m_contentSplitter = nullptr;
  CommonUi::AudioEffects m_audioEffects = CommonUi::AudioEffects::flat();
  bool m_audioEffectsBypassed = false;
  CommonUi::WaveformBar *m_waveSeekBar = nullptr;
  AbRepeatWidget *m_abWidget = nullptr;
  QLabel *m_timeLabel = nullptr;
  QLabel *m_nowPlayingLabel = nullptr;
  QLabel *m_coverArtLabel = nullptr;
  CoverPreviewHelper *m_coverPreviewHelper = nullptr;
  QString m_nowPlayingText;
  bool m_hasCoverArt = false;

  PlaybackOrigin m_playbackOrigin = PlaybackOrigin::Library;
  QString m_playbackOriginPlaylist;
  PlayHistory m_playHistory;

  CommonUi::NavigationHistory<ViewHistoryEntry> m_history;
  bool m_navigatingHistory = false;

  bool m_isPendingTrash = false;
  bool m_updatingPendingTrashRows = false;
  QList<int> m_pendingTrashSourceRows;
  QTimer *m_pendingTrashTimer = nullptr;

  QTimer *m_saveSessionTimer = nullptr;
  QTimer *m_plasmoidStatusTimer = nullptr;
  QString m_plasmoidArtworkFile;
  QString m_plasmoidArtworkUrl;
  QHash<QString, QString> m_plasmoidTrackArtwork;
  QSet<QString> m_plasmoidArtworkInFlight;
  QSet<QString> m_plasmoidArtworkResolved;
  QThreadPool m_plasmoidArtworkPool;
  bool m_plasmoidDbusServiceRegistered = false;
  QTimer *m_plasmoidTracksTimer = nullptr;
  QTimer *m_effectsApplyTimer = nullptr;
  QTimer *m_effectsRenderDebounceTimer = nullptr;
  std::shared_ptr<std::atomic_bool> m_effectsRenderCancel;
  quint64 m_effectsRenderGeneration = 0;
  QString m_effectsRenderedTempFile;
  QString m_effectsRenderedSourceFile;
  bool m_playingRenderedEffectsTemp = false;
  QTimer *m_positionCheckpointTimer = nullptr;
  QTimer *m_playlistSyncTimer = nullptr;
  qint64 m_lastCheckpointedPositionMs = -1;
  QList<TrackItem> m_cachedLibraryTracks;
  QSet<QString> m_followedSpotifyArtistIds;
  bool m_spotifyFollowStatusLoaded = false;
  bool m_spotifyFollowStatusRefreshInFlight = false;
  SettingsDialog *m_spotifySettingsDialog = nullptr;
  CommonUi::ColumnPersistence *m_columnPersistence = nullptr;
  bool m_restoringColumns = false;
  bool m_restoringSession = false;
  bool m_closingCleanly = false;
  bool m_exitingOnSignal = false;
  bool m_applyingSort = false;
  bool m_syncDialogOpen = false;
  bool m_m3u8SyncInFlight = false;
  QSet<QString> m_suppressedSyncConflicts;
  QString m_previousPlaylistName;
};
