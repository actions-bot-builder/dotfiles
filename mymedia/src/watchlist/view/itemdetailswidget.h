#pragma once

#include "core/anilistmodels.h"
#include "core/models.h"
#include "streaming/core/streamassignments.h"
#include "watchlist/model/watchhistory.h"
#include <common-qt/auto_save_buffer.h>
#include <common-qt/inline_label_edit.h>
#include <common-qt/job_queue.h>

#include <QUrl>

#include <functional>
#include <memory>
#include <optional>

#include <QPersistentModelIndex>
#include <QCheckBox>
#include <QSet>
#include <QPixmap>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QWidget>

// Watchlist item detail panel and history resolution helpers.

class WatchlistModel;
class WatchlistActionController;
class WatchlistClient;
class CatalogueController;
class ItemDetailsPresenter;
class InlineWatchOrderWidget;
class SeriesGraphPanel;
class SeriesGraphLoader;
class StreamAssignmentService;
class QMenu;
class QBoxLayout;
class QSpacerItem;
class QVBoxLayout;

namespace CommonUi {
class AsyncVideoFrameExtractor;
class HoverActionController;
class ResizableTextEdit;
class ScoreBadge;
class TagChipEditor;
class TextPopover;
class SmallButton;
}
/// Everything the history-path resolution needs, captured on the GUI thread.
/// Relocating a recorded file walks its show folder, and a reveal target
/// canonicalizes every marked root: on a sleeping or synced mount both can stall
/// for seconds, so the details pane never reads the filesystem on its own thread.
struct HistoryResolutionInput {
  QString itemId;
  QString recordedPath;
  QString localPath;
  QStringList markedFolders;
  std::optional<double> positionSeconds;
  /// The peer's copy and URL prefix when the title lives on the LAN.
  QString peerFolder;
  QString streamBase;
};

struct HistoryResolution {
  QString itemId;
  QString historyPath;
  bool hasHistoryFile = false;
  QString revealTarget;
  std::optional<double> positionSeconds;
  /// The frame's URL when the file is not on this disk.
  QString streamUrl;
  /// The sibling episode a local history file advances to, when both the
  /// current and next names carry a valid season/episode.
  QString nextEpisodePath;
  /// True only when chapter/EOF analysis verified the recorded episode finished.
  bool currentEpisodeFinished = false;
};

class ItemDetailsWidget : public QWidget {
  Q_OBJECT
public:
  explicit ItemDetailsWidget(WatchlistModel *model, QWidget *parent = nullptr,
                             WatchlistActionController *actions = nullptr,
                             WatchlistClient *client = nullptr,
                             CatalogueController *catalogue = nullptr,
                             SeriesGraphLoader *seriesGraphLoader = nullptr,
                             StreamAssignmentService *streamAssignments = nullptr);
  ~ItemDetailsWidget() override;

  void setAvailableTags(const QStringList &tags);
  /// Supplies the newest plays for the history button's dropdown; the host
  /// resolves them against this machine before returning.
  void setHistoryProvider(std::function<QList<HistoryMenuItem>(const QString &)> provider);
  void setMarkedFolders(const QStringList &folders);
  /// Which watch order side of the selected title is tracked; drives the
  /// inline watch order's "Track animes"/"Track mangas" checkbox.
  void setWatchOrderTracking(bool trackAnime, bool trackManga);
  /// Selection-settling delay before the inline panel fetches; tests that only
  /// wait for the fetch shorten it.
  void setSeriesGraphLoadDelay(int msec);
  void resumeSeriesGraphPanelLoading();
  /// Titles whose SeriesGraph fetching is turned off from the row menu.
  void setSeriesGraphDisabledIds(const QStringList &ids);
  bool isSeriesGraphDisabled(const QString &imdbId) const;
  void setItem(const QModelIndex &index);
  /// Selects the title by id; the index may come from another view over the
  /// same watchlist data (the latest-watched panel).
  void setItemById(const QString &imdbId);
  /// The LAN copy of `itemId`, so the recorded file previews over the network.
  void setRemoteSource(const QString &itemId, const QString &peerFolder,
                       const QString &streamBase);
  void setConfirmingDelete(bool confirming);

  void flushPendingSaves();
  void prepareForShutdown();

  /// Notes/title autosave delay, three seconds in the app. Tests that only
  /// need the save to fire shorten it so a debounce wait cannot dominate the
  /// suite; the debounce contract itself is unaffected.
  void setSaveDebounceInterval(int msec);
  int saveDebounceInterval() const;

  QString currentImdbId() const { return m_activeImdbId; }
  QLabel *posterLabel() const { return m_posterLabel; }
  /// The watch-history button and its dropdown; exposed for tests.
  CommonUi::SmallButton *watchHistoryButton() const { return m_watchHistoryBtn; }
  QMenu *watchHistoryMenu() const { return m_watchHistoryMenu; }
  /// The icon-only next-episode action; exposed for tests.
  CommonUi::SmallButton *nextEpisodeButton() const { return m_nextEpisodeBtn; }
  QString nextEpisodePath() const { return m_nextEpisodePath; }
  /// The playlist multiselect button in the action column; exposed for tests.
  QPushButton *playlistsButton() const { return m_playlistsBtn; }
  /// Hover popover over the frame preview; exposed for tests.
  CommonUi::TextPopover *framePathPopover() const { return m_framePopover; }
  /// Timestamp badge overlaid on the bottom-right of the frame preview; exposed for tests.
  QLabel *frameTimestampLabel() const { return m_frameTimestampLabel; }
  /// Exposed for tests.
  QString frameStreamPath() const { return m_frameInput; }

signals:
  /// Requests revealing the recorded playback path in the media tree popup.
  void revealHistoryPathRequested(const QString &path);

  void goToMainTitleClicked(const QString &watchlistId);
  void markWatchedClicked();
  void updateProgressClicked();
  void backlogClicked();
  void trackNextSeasonToggled(bool track);
  void watchOrderTrackingToggled(bool track);
  /// The inline watch order's Add button: open the add dialog for `title` in
  /// the tab `format` belongs to (manga, light novel, movie/TV).
  void addRelatedShowRequested(const QString &title, const QString &format);
  void viewWatchlistItemRequested(const QString &watchlistId);
  void ignoreClicked();
  void fullyIgnoreClicked();
  void refreshDataClicked();
  void deleteClicked();
  void permanentDeleteClicked();

  void openImdbClicked();
  /// A provider rating badge was clicked; the URL names the rating's source.
  void providerRatingClicked(const QString &url);
  void seriesGraphClicked();
  void seriesGraphPanelActivated();
  void recommendationsClicked();
  /// The daemon's cached narrative relations for a non-anime film or series.
  void relatedClicked();
  void playHistoryPathClicked();
  /// Plays `path` from the beginning and records it as the title's newest
  /// playback. Only emitted while a resolved sibling episode exists.
  void playNextEpisodeRequested(const QString &path);
  /// The details panel's Stream button: opens the assignment tab for the
  /// selected show or movie, with one target per season and watch-order movie.
  void streamAssignmentsRequested(const QString &title, const QString &itemID,
                                  const QList<StreamAssignmentTarget> &targets);
  /// A watch-order row's Play button: open the assignment dialog for the title
  /// and immediately stream the torrent saved under `targetKey`.
  void streamAssignmentPlayRequested(const QString &title, const QString &itemID,
                                     const QList<StreamAssignmentTarget> &targets,
                                     const QString &targetKey);

  void posterClicked();
  void synopsisHovered();
  void synopsisHoverLeft();
  /// A right-click on details-pane background asks for the current title's row menu.
  void itemContextMenuRequested(const QString &imdbId, const QPoint &globalPos);

  void titleEditStarted();
  void titleEditFinished();
  void titleEditCancelled();

protected:
  bool eventFilter(QObject *obj, QEvent *event) override;
  void contextMenuEvent(QContextMenuEvent *event) override;

private slots:
  void queueNotesSave();
  void saveCurrentNotes();
  void queueTitleSave();
  void savePendingTitle();
  void commitNotes(const QString &imdbId, const QString &notes);
  void commitTitle(const QString &imdbId, const QString &title);
  void beginTitleEdit();
  void finishTitleEdit();
  void cancelTitleEdit();
  void cancelPendingTitleSave();

private:
  void setupUi();
  void setupPosterRow(QVBoxLayout *detailsLayout);
  /// The playlist multiselect button beside the tags row.
  void setupPlaylistsPanel(QBoxLayout *container);
  /// Updates the playlist button label and enabled state from cached playlists.
  void refreshPlaylistPanel();
  void openPlaylistsPopup();
  void showPlaylistContextMenu(const QPoint &pos);
  void addPlaylistInteractively();
  void deletePlaylistInteractively(const QString &name);
  /// Width the artwork needs to stay at its own aspect ratio in the current
  /// row height.
  int posterWidthForHeight(int height) const;
  void setupTitleRow(QVBoxLayout *detailsLayout);
  void setupTagsRow(QVBoxLayout *detailsLayout);
  void setupSeasonsRow(QVBoxLayout *detailsLayout);
  /// Rebuilds the dropdown from the host's resolved history and shows it under
  /// the button.
  void showWatchHistoryMenu();
  void rebuildWatchHistoryMenu();
  void setupLowerPane(QVBoxLayout *detailsLayout);
  void setupActionButtons(QVBoxLayout *actionColumn);
  void updateDetails();
  void updateTitleEditor(const MediaItem &item);
  void updateNotesEditor(const MediaItem &item, bool isItemDeleted);
  /// Fits the cached poster to the card's current room, whose height is the
  /// notes block's, so the art ends where the notes end.
  void applyPosterPixmap();
  /// Shows the frame at the last playback position of the newest history file.
  /// Without a playable file the panel names the recorded file instead; with
  /// no history at all it hides. Reloads only when path/position actually
  /// change, since details refresh on every model update.
  void updateFramePreview(const QString &historyPath, bool playable,
                          std::optional<double> positionSeconds,
                          const QString &streamUrl = QString());
  /// No local file to extract from; the panel names the stream and resumes it.
  void showTorrentFramePreview(const QString &torrentFileName,
                               const QString &episodeCode = QString());
  int torrentSeasonForItem(const MediaItem &item) const;
  /// Resolves the recorded path to the file the frame panel should show, off
  /// the GUI thread; a no-op when the selection did not move.
  void resolveHistoryPath(const QString &recordedPath, const QString &localPath,
                          std::optional<double> positionSeconds);
  void applyHistoryResolution(const HistoryResolution &resolution);
  /// Drops the resolved history path and restarts resolution on the next
  /// selection.
  void clearHistoryResolution();
  /// Empties the frame panel without touching the resolution key.
  void resetFramePreview();
  void showFramePathPopover(const QPoint &globalPos);
  void hideFramePathPopover();
  /// Shows the recorded file as one elided line when no video frame can be
  /// rendered, so dot-separated release names are not clipped by word wrap.
  void showFrameTextFallback();
  void applyFramePixmap();
  void applyFrameTimestampBadge();
  void resetActionButtons();
  /// Stores the sibling episode resolved for the current history, then lets
  /// the button reflect whether the selected title may still play it.
  void setNextEpisodePath(const QString &path);
  void updateNextEpisodeButton();
  /// Appends AniList's next air date to an airing anime's summary: the item's
  /// own dates are season-level, so they cannot name the next episode.
  void updateAiringSuffix(const MediaItem *item, bool isItemDeleted);
  void applyAiringSuffix();
  /// Shows the title's provider scores where a series would show its graph,
  /// and hides each badge when its provider knows no score for the title.
  void updateRatings(const MediaItem &item, bool isItemDeleted);
  /// The watch order's AniList page for the season the badge's score belongs
  /// to; the catalogue URL is the fallback when no record carries one.
  QString anilistRatingUrl(const MediaItem &item) const;
  void setBacklogButton(bool active, const QString &activeTooltip, const QString &inactiveTooltip);
  void requestStreamAssignments();
  void playStreamAssignment(const QString &targetKey);
  const MediaItem *currentItem() const;

  WatchlistModel *m_model = nullptr;
  ItemDetailsPresenter *m_presenter = nullptr;
  SeriesGraphLoader *m_seriesGraphLoader = nullptr;
  WatchlistClient *m_client = nullptr;
  StreamAssignmentService *m_streamAssignments = nullptr;

  QString m_activeImdbId;
  bool m_seriesGraphPanelActive = false;
  /// The label describes an up-to-date show: its next-episode suffix names the
  /// wait ("in 6 days") and uses a plain dash, unlike the other summaries.
  bool m_airingSuffixRelative = false;
  QStringList m_markedFolders;
  QStringList m_seriesGraphDisabledIds;
  QString m_historyRevealTarget;
  /// Recorded-or-relocated path of the last watched file; what the frame
  /// panel's context menu copies and reveals.
  QString m_historyPath;
  /// Identity of the resolution in flight, so re-rendering the same selection
  /// does not restart the filesystem walk.
  QString m_historyResolvingKey;
  using HistoryQueue = CommonUi::JobQueue<HistoryResolutionInput, HistoryResolution>;
  std::unique_ptr<HistoryQueue> m_historyQueue;
  bool m_framePlayable = false;
  bool m_frameIsTorrent = false;
  bool m_currentEpisodeFinished = false;
  /// The recorded path unless a LAN peer serves the title.
  QString m_frameInput;
  QString m_remoteItemId;
  QString m_remotePeerFolder;
  QString m_remoteStreamBase;
  CommonUi::HoverActionController *m_frameHover = nullptr;
  CommonUi::TextPopover *m_framePopover = nullptr;

  CommonUi::AutoSaveBuffer<QString> *m_notesSaver = nullptr;
  CommonUi::AutoSaveBuffer<QString> *m_titleSaver = nullptr;
  QString m_titleEditImdbId;

  QPushButton *m_playlistsBtn = nullptr;
  QLabel *m_posterLabel = nullptr;
  QPixmap m_posterSource;
  QPixmap m_posterDisplay;
  QLabel *m_frameLabel = nullptr;
  QLabel *m_frameTimestampLabel = nullptr;
  QPixmap m_frameSource;
  bool m_frameTextFallback = false;
  CommonUi::AsyncVideoFrameExtractor *m_frameLoader = nullptr;
  QString m_framePath;
  double m_framePosition = -1;
  CommonUi::InlineLabelEdit *m_titleEditor = nullptr;
  CommonUi::TagChipEditor *m_tagsEditor = nullptr;
  QLabel *m_seasonsLabel = nullptr;
  QWidget *m_seasonsRow = nullptr;
  QCheckBox *m_trackNextSeasonCheck = nullptr;
  CommonUi::ScoreBadge *m_imdbRatingBadge = nullptr;
  CommonUi::ScoreBadge *m_anilistRatingBadge = nullptr;
  QString m_imdbRatingUrl;
  QString m_anilistRatingUrl;
  QLabel *m_statusInfoLabel = nullptr;
  std::function<QList<HistoryMenuItem>(const QString &)> m_historyProvider;
  CommonUi::SmallButton *m_watchHistoryBtn = nullptr;
  QMenu *m_watchHistoryMenu = nullptr;
  CommonUi::SmallButton *m_nextEpisodeBtn = nullptr;
  QString m_nextEpisodePath;
  CommonUi::ResizableTextEdit *m_notesEdit = nullptr;
  InlineWatchOrderWidget *m_inlineWatchOrder = nullptr;
  SeriesGraphPanel *m_seriesGraphPanel = nullptr;
  /// Airing lookup of the selected anime, keyed by the item it belongs to so a
  /// late reply never lands on another title.
  AniListAiringSchedule m_airing;
  QString m_airingItemId;
  quint64 m_airingRequestedAnilistId = 0;
  QSpacerItem *m_bottomSpacer = nullptr;

  QPushButton *m_goToMainTitleBtn = nullptr;
  QString m_goToMainTitleId;
  QPushButton *m_markWatchedBtn = nullptr;
  QPushButton *m_updateProgressBtn = nullptr;
  QPushButton *m_backlogBtn = nullptr;
  QPushButton *m_ignoreBtn = nullptr;
  QPushButton *m_fullyIgnoreBtn = nullptr;
  QPushButton *m_refreshDataBtn = nullptr;
  QPushButton *m_deleteBtn = nullptr;
  QPushButton *m_permanentDeleteBtn = nullptr;
  QPushButton *m_openImdbBtn = nullptr;
  CommonUi::SmallButton *m_seriesGraphBtn = nullptr;
  QPushButton *m_recommendationsBtn = nullptr;
  QPushButton *m_relatedBtn = nullptr;
  QPushButton *m_streamBtn = nullptr;
  bool m_confirmingDelete = false;
};
