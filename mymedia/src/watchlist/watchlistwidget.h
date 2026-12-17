#pragma once

#include "core/config.h"
#include "core/imdbapi.h"
#include "core/models.h"
#include "media/remoteplayback.h"
#include "media/streamassignments.h"
#include "watchlist/mediaissuesdialog.h"
#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistdelegate.h"
#include "watchlist/watchhistory.h"
#include "watchlist/watchlistmodel.h"
#include <common-qt/button_group.h>
#include <common-qt/issue_log.h>
#include <common-qt/focus_navigator.h>
#include <common-qt/lazy_reloader.h>
#include <common-qt/navigation_history.h>
#include <common-qt/search_line_edit.h>
#include <common-qt/selection_keeper.h>
#include <common-qt/small_button.h>
#include <common-qt/status_controller.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>

#include <functional>
#include <memory>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

class OpenLibraryClient;
struct KindleBook;
class QToolButton;
namespace CommonUi {
class TextPopover;
}

class QShortcut;
class ItemDetailsWidget;
class QMenu;
class MediaTreePopup;
class SeriesGraphDialog;
class SeriesGraphLoader;
class RelatedItemsDelegate;
class RelatedItemsModel;
class WatchlistDaemonStatus;
class WatchlistPoller;
class WatchlistRowMenu;
class BookmarkService;

using NavigationHistory = CommonUi::NavigationHistory<QString>;

namespace CommonUi {
class DeletableItemController;
class FilterPillBar;
class FooterPanel;
class HoverActionController;
class InsetPanel;
class UndoToast;
class MasterDetailView;
class ThumbnailManager;
}
class WatchlistWidget : public QWidget {
  Q_OBJECT
public:
  explicit WatchlistWidget(const Config &config, ImdbApi *api, QWidget *parent = nullptr,
                           CommonUi::ThumbnailManager *thumbMgr = nullptr,
                           BookmarkService *bookmarkService = nullptr);
  ~WatchlistWidget() override;

  /// Status footer for the application window to place below its tabs.
  CommonUi::FooterPanel *footerPanel() const { return m_statusRow; }

  void initialize();
  void focusSearch();
  void refreshLocalRoots(const QStringList &roots);
  void refresh();
  void updateConfig(const Config &config);
  void prepareForShutdown();
  void openAddDialogForImdb(const QString &imdbId, const QString &title = QString());
  /// Opens a tracked title from an external mymedia://<id>/view request.
  void openItemById(const QString &imdbId);
  void updateLazyLoadedItems();
  QString currentlyOpenedImdbId() const;
  CommonUi::IssueLog *issueLog() const { return m_issueLog; }
  /// Chip that opens the untracked-media dialog; hidden while nothing is
  /// untracked.
  CommonUi::SmallButton *untrackedButton() const { return m_untrackedButton; }
  int untrackedMediaCount() const { return m_untrackedCount; }
  CommonUi::SmallButton *mediaIssuesButton() const { return m_mediaIssuesBtn; }
  void openMediaIssuesDialog();
  void refreshMediaIssuesButton();
  QList<MediaIssueItem> currentMediaIssues() const;
  bool isAnilistIssueIgnored(const QString &idOrTitle) const;
  void setAnilistIssueIgnored(const QString &idOrTitle, bool ignored);
  /// Rescans the marked roots and updates the chip. The scheduled path debounces
  /// the bursts of model updates.
  void refreshUntrackedMedia();
  bool sortByAddedDate() const { return m_model->sortByAddedDate(); }
  void setSortByAddedDate(bool enable);
  bool sortByRecentlyWatched() const { return m_model->sortByRecentlyWatched(); }
  void setSortByRecentlyWatched(bool enable);
  bool sortByModifiedDate() const { return m_model->sortByModifiedDate(); }
  void setSortByModifiedDate(bool enable);
  bool showLocalOnly() const { return m_model->showLocalOnly(); }
  void setShowLocalOnly(bool enable);
  bool showAvailableAnywhere() const { return m_model->showAvailableAnywhere(); }
  void setShowAvailableAnywhere(bool enable);
  bool serveOnLAN() const { return m_lanConnectButton && m_lanConnectButton->isChecked(); }
  void refreshLANPeers();
  /// Media tree popup reached from a local card or the details panel's
  /// last-watched link; null until first opened.
  MediaTreePopup *mediaTreePopup() const { return m_mediaTreePopup; }
  /// Exposed for tests.
  ItemDetailsWidget *detailsWidget() const { return m_detailsWidget; }
  bool isMediaTreePopupVisible() const;
  /// Releases the duplicate-playback guard after a torrent resume fails or mpv exits.
  void torrentResumeFinished(const QString &itemID);
  /// Closes the popup if it is up; true when it was showing, so the window's
  /// Escape handler can tell whether it consumed the press.
  bool closeMediaTreePopup();
  void setCategoryFilter(int category);
  int categoryFilter() const { return m_model->categoryFilter(); }
  void selectAndRevealItem(const QString &imdbId);
  WatchlistClient *watchlistClient() const { return m_client; }

  NavigationHistory *navigationHistory() { return &m_navigationHistory; }
  bool navigateBack();
  bool navigateForward();
  bool canNavigateBack() const { return m_navigationHistory.canGoBack(); }
  bool canNavigateForward() const { return m_navigationHistory.canGoForward(); }
  QLabel *posterLabel() const;
  NotesPopover *synopsisPopover() const { return m_synopsisPopover; }
  void showSynopsisPopover(const QString &synopsis, const QPoint &globalPos);
  void hideSynopsisPopover();
  /// Imports one Kindle book (progress, last read date) and tries to give it the
  /// cover of its first confident OpenLibrary match, flagging the rest. Always
  /// searches again, so re-importing the same device books can fix a cover that
  /// was missing or wrong.
  void importKindleBook(const KindleBook &book);
  /// Opens the OpenLibrary book search and applies the chosen cover to the
  /// existing item, leaving its title, progress and collection alone.
  void setPosterForItem(const QString &id);
  /// Files `ids` into `name` (empty removes them) and repaints the list.
  void assignCollection(const QStringList &ids, const QString &name);
  /// Sets the item's cover without any dialog: the item keeps every other field.
  /// `fallback` is used when the model does not know the item yet, which is the
  /// case for a cover that arrives while its import is still settling.
  bool applyCoverToItem(const QString &id, const QString &coverUrl,
                        const MediaItem *fallback = nullptr);
  OpenLibraryClient *openLibraryClient();
  /// Builds the row menu for `index` without showing it; collection creation
  /// asks m_collectionNamePrompt, which tests replace with a canned answer.
  QMenu *buildRowMenu(QListView *view, const QModelIndex &index, bool allowReorder);
  void setCollectionNamePrompt(std::function<QString()> prompt);
  /// Lists the books whose automatic cover match was uncertain, so each can be
  /// searched and fixed by hand.
  void openPosterReview();
  int posterReviewCount() const;
  QStringList posterReviewIds() const;

signals:
  /// `startSeconds` is where the daemon last saw playback stop, and `itemID` the
  /// title whose file it is, so the player resumes exactly there and reports its
  /// own stop back against the same item.
  void playLocalFileRequested(const QString &filePath, const QString &itemID, double startSeconds);
  /// A title's row menu asked for a torrent stream; the main window owns the
  /// stream dialog so the watchlist never has to know about the engine.
  void streamTorrentRequested(const QString &title, const QString &itemID);
  /// The details panel's Stream button: open the assignment tab for the title,
  /// with the seasons and watch-order movies it can assign a torrent to.
  void streamAssignmentsRequested(const QString &title, const QString &itemID,
                                  const QList<StreamAssignmentTarget> &targets);
  /// A watch-order row's Play button: open the title's assignments and stream
  /// the saved torrent for `targetKey` immediately.
  void streamAssignmentPlayRequested(const QString &title, const QString &itemID,
                                     const QList<StreamAssignmentTarget> &targets,
                                     const QString &targetKey);
  /// Resume the newest torrent playback; no file id opens the torrent window.
  void resumeTorrentRequested(const QString &title, const QString &itemID,
                              const QList<StreamAssignmentTarget> &targets,
                              const QString &source, const QString &hash, qint64 fileID,
                              const QString &fileName, double positionSeconds);
  void openRemoteFolderRequested(const QString &url);
  /// `remotePath` is reported as history so the entry stays resolvable there.
  void remotePlayRequested(const QString &streamUrl, const QString &remotePath,
                           const QString &itemID, double startSeconds,
                           const QString &nextStreamUrl, const QString &nextRemotePath);
  void availableTagsChanged(const QStringList &tags);

protected:
  bool eventFilter(QObject *obj, QEvent *event) override;
  void showEvent(QShowEvent *event) override;

private slots:
  void onShowsLoaded(const QList<MediaItem> &shows);
  void onSelectionChanged();
  void openAddDialog();
  void openBookmarkImportDialog();
  void openKindleImportDialog();
  void refreshLatestPanel();
  void refreshReviewPostersButton();
  void openTagFilterPopup();
  void openPlaylistFilterPopup();
  void openSeasonWatchedPopup(const MediaItem *s);
  void openSelectedInImdb();
  void openSelectedInAnnasArchive();
  void toggleSelectedWatched();
  void updateSelectedProgress();
  void toggleSelectedBacklog();
  void setTrackNextSeasonForSelected(bool track);
  void toggleSelectedIgnored();
  void fullyIgnoreSelected();
  /// `imdbId` targets a specific title; empty means the list's current row.
  /// Both take the id by value: it usually comes from model-owned data, and
  /// these paths mutate the model before they are done with it.
  void deleteSelected(QString imdbId = QString());
  void permanentlyDeleteSelected();
  void restoreSelected(QString imdbId = QString());
  void refreshSelectedData();
  void openTvmazeSyncDialog();
  void openSeriesGraph();
  void applyFilter(const QString &forceTargetId = QString());
  void copySelectedTitles();
  void exportFilteredTitles();
  void openRuleBuilder();
  void openRecommendations();
  void openRelatedTitles();
  void showIssuesDialog();
  void updateLanPeerUi(const QList<WatchlistLANPeer> &peers);
  void playHistoryPath();
  /// Plays what Enter on a list row asks for: the recorded file, or the next
  /// episode when playback stopped inside the current file's credits chapter.
  void playSelectedMedia();

private:
  void setupUi();
  void setupHeader();
  void setupActionButtons();
  void setupCategoryBar(QVBoxLayout *rootLayout);
  void setupFilterBar();
  void setupMasterList();
  void setupDetailsPane();
  void setupLatestWatchedPane(QVBoxLayout *rootLayout);
  void setupTransactions(QVBoxLayout *rootLayout);
  void setupShortcuts();
  void updateDetails();
  const MediaItem *currentItem() const;
  /// Title currently shown in ItemDetailsWidget (may come from the
  /// latest-watched panel when the middle list has no current row).
  const MediaItem *detailsItem() const;
  /// Resolves `imdbId` (or detailsItem() when empty) and ensures it is not deleted.
  const MediaItem *activeDetailsItem(const QString &imdbId = QString()) const;
  void finishDetailsMutation(const QString &id);
  void clearLatestWatchedIfMatching(const QString &id);
  bool showAddDialog(const QString &query = QString(), const QString &preferredImdbId = QString(),
                     const QString &format = QString());
  void updateIssueIndicator();
  void refreshTagFilterOptions();
  void refreshPlaylistFilterOptions();
  /// Loads the card thumbnails of the "latest watched" panel, which is not
  /// driven by the main list's lazy-loading scroll handler.
  void requestLatestWatchedThumbnails();
  void refreshRelatedItems();
  void requestRelatedItemThumbnails();
  /// A related row names a tracked title and one of its relations: a click
  /// opens the tracked (original) title's details, adding the relation is a
  /// menu action instead.
  void openRelatedItem(const QModelIndex &index);
  /// Open in IMDb / Add to watchlist / Ignore for the related row under `pos`.
  void showRelatedItemsContextMenu(const QPoint &pos);
  /// Asks the daemon to keep the title out of the feed (the menu's Ignore).
  void hideRelatedItem(const QString &relatedId);
  /// Pins thumbnails for rows currently visible in the latest-watched and
  /// filtered panels so cache eviction cannot blank a visible card.
  void updatePinnedThumbnails();
  /// Shows a latest-watched card in the details pane without selecting it in
  /// the filtered list.
  void showLatestWatchedDetails(const QModelIndex &index);
  /// Plays the latest-watched card from a local or LAN copy; nothing happens
  /// when the title is unavailable.
  void playLatestWatchedItem(const QModelIndex &index);
  /// The row menu shared by the filtered list and the fixed latest-watched
  /// panel. `allowReorder` is false for the latter: its order is derived from
  /// history, so the reorder action is shown disabled instead of acting on it.
  void showContextMenu(QListView *view, const QPoint &pos, bool allowReorder);
  WatchlistRowMenu *rowMenu();
  void reorderToFirstInCategory(const QString &imdbId);
  /// Same actions as the selected-row slots below, but targeting `imdbId`. The
  /// latest-watched panel has no selection, so its menu cannot go through the
  /// main list's current row.
  void openInAnnasArchive(const QString &imdbId);
  void setBacklogFor(const QString &imdbId);
  void setIgnoredFor(const QString &imdbId);
  void fullyIgnoreShowFor(const QString &imdbId);
  void playMediaById(const QString &imdbId, QWidget *focusReturnWidget = nullptr);
  bool tryPlayRecordedEpisode(const MediaItem &item);
  bool openFocusedMediaTree();
  void updateStatusRowVisibility();
  void hideStatusMessage();
  void onPermanentDeleteFinished(const QString &title, MutationOutcome outcome);
  void requestRestore(QString id);
  /// Two explicit confirmations, because the trash copy is not recoverable.
  bool confirmPermanentDeletion(const MediaItem &item);

  void applyModelToggle(QCheckBox *check, bool enable, void (WatchlistModel::*setter)(bool));
  void selectListIndex(const QModelIndex &index, bool scrollTo = true);
  void reselectImdbId(const QString &imdbId, bool scrollTo = true);
  void scheduleSelectionResync();
  void scheduleUntrackedRefresh();
  void applyUntrackedMedia(const QList<UntrackedMediaEntry> &entries);
  void openUntrackedMediaDialog();
  void openMediaTreeAt(const QString &path, const QString &lastPlayedPath = QString(),
                       QWidget *focusReturnWidget = nullptr);
  /// Marked media folders, falling back to marked_folders.json on disk.
  QStringList mediaRoots() const;
  /// Direct children of the marked folders whose names match a tracked title,
  /// keyed by folder path. The popup shows the title instead of the release
  /// folder name; nested folders keep their names.
  QHash<QString, QString> mediaTreeChildTitles(const QStringList &roots) const;
  void openRemoteItem(const QString &imdbId);
  /// Resolves the peer's copy once per title and pushes it to the details panel.
  void ensureRemoteSource(const MediaItem &item);
  /// An invalid source means no discovered peer serves `item`.
  void requestRemoteSource(const MediaItem &item,
                           std::function<void(const RemoteMediaSource &)> ready);
  /// Resolves the peer's copy and hands the current item and source to `then`.
  void withRemoteSource(const QString &imdbId,
                        std::function<void(const MediaItem &, const RemoteMediaSource &)> then);
  void probeRemoteHosts(const QList<WatchlistLANPeer> &serving, int index, const QString &itemId,
                        std::function<void(const RemoteMediaSource &)> ready);
  /// The successor when the position sits in the credits.
  void playRemoteItem(const MediaItem &item, const RemoteMediaSource &source);
  /// Plays the recorded file inside a peer's copy; an empty relative path opens
  /// the peer's folder instead. `position` applies to that file only.
  void playRemoteItemAt(const MediaItem &item, const RemoteMediaSource &source,
                        const QString &recordedPath, std::optional<double> position);
  /// The details pane's watch history: the newest plays, resolved to this machine.
  QList<HistoryMenuItem> historyMenuItems(const QString &imdbId);
  void playHistoryTorrent(const MediaItem &item, const ViewHistoryEntry &entry);
  void playHistoryRemote(const MediaItem &item, const ViewHistoryEntry &entry);
  void openRemoteFolder(const RemoteMediaSource &source);
  /// Drops copies discovery no longer advertises at that address and port.
  void pruneRemoteSources(const QList<WatchlistLANPeer> &peers);
  void showNoServerTooltip(const QStringList &hosts);
  void handleDeleteButton();
  /// Refreshes the AniList watch order for one anime title, or every anime in
  /// the watchlist, so NEW/badges and saved order stay current.
  void refreshWatchOrderFor(const MediaItem &item);
  void refreshAllWatchOrders();
  /// Warns when a season/movie is started before an earlier release in its
  /// AniList franchise is marked watched. True means the user chose to continue.
  bool confirmWatchOrderPredecessors(const MediaItem &item, quint32 season);

  Config m_config;
  ImdbApi *m_imdbApi;
  NavigationHistory m_navigationHistory;
  bool m_navigatingHistory = false;
  CommonUi::ThumbnailManager *m_thumbMgr = nullptr;
  WatchlistClient *m_client;
  BookmarkService *m_bookmarkService = nullptr;
  WatchlistPoller *m_poller = nullptr;
  WatchlistModel *m_model;
  WatchlistDelegate *m_delegate;
  bool m_initialized = false;

  CommonUi::SearchLineEdit *m_search = nullptr;
  CommonUi::SearchHighlighter *m_highlighter = nullptr;
  QComboBox *m_sortCombo = nullptr;
  QCheckBox *m_showLocalOnlyCheck = nullptr;
  QCheckBox *m_showAvailableAnywhereCheck = nullptr;
  CommonUi::InsetPanel *m_lanPanel = nullptr;
  QLabel *m_lanDotLabel = nullptr;
  QLabel *m_lanCountLabel = nullptr;
  QFrame *m_lanConnectDivider = nullptr;
  CommonUi::SmallButton *m_lanConnectButton = nullptr;
  CommonUi::TextPopover *m_lanPopover = nullptr;
  QList<WatchlistLANPeer> m_cachedLanPeers;
  bool m_lanConnecting = false;
  bool m_lanConnectFailed = false;
  QTimer *m_lanPeersTimer = nullptr;
  QPushButton *m_playlistsFilterButton = nullptr;
  QPushButton *m_tagFilterButton = nullptr;
  CommonUi::ButtonGroup *m_actionGroup = nullptr;
  QStringList m_activePlaylistFilters;
  QStringList m_activeTagFilters;
  QPushButton *m_addShowBtn = nullptr;
  CommonUi::SmallButton *m_exportTitlesBtn = nullptr;
  CommonUi::SmallButton *m_rulesBtn = nullptr;
  QPushButton *m_importBookmarksBtn = nullptr;
  QPushButton *m_importKindleBtn = nullptr;
  QPushButton *m_syncAllBtn = nullptr;
  CommonUi::FooterPanel *m_statusRow = nullptr;
  QLabel *m_statusLabel = nullptr;
  QToolButton *m_statusDismissButton = nullptr;
  CommonUi::StatusController *m_statusController = nullptr;
  QToolButton *m_issueButton = nullptr;
  CommonUi::IssueLog *m_issueLog = nullptr;
  WatchlistDaemonStatus *m_daemonStatus = nullptr;
  QTimer *m_healthTimer = nullptr;
  CommonUi::FocusNavigator *m_focusNavigator = nullptr;

  QListView *m_listView = nullptr;
  QWidget *m_leftPane = nullptr;
  QHBoxLayout *m_filterBar = nullptr;
  CommonUi::FilterPillBar *m_categoryBar = nullptr;
  CommonUi::LazyReloader *m_lazyReloader = nullptr;

  /// Fixed, options-free view left of the filtered list: the latest watched
  /// titles (or latest read books on the Books & Manga tab), newest first.
  QSplitter *m_latestWatchedSplitter = nullptr;
  /// Divides the fixed left column between the latest watched and related
  /// lists, so either can be given more room.
  QSplitter *m_relatedItemsSplitter = nullptr;
  QLabel *m_latestWatchedHeader = nullptr;
  QListView *m_latestWatchedView = nullptr;
  LatestWatchedModel *m_latestWatchedModel = nullptr;
  WatchlistDelegate *m_latestWatchedDelegate = nullptr;
  QLabel *m_relatedItemsHeader = nullptr;
  QListView *m_relatedItemsView = nullptr;
  RelatedItemsModel *m_relatedItemsModel = nullptr;
  RelatedItemsDelegate *m_relatedItemsDelegate = nullptr;
  QSet<QString> m_pinnedThumbnailIds;
  OpenLibraryClient *m_openLibrary = nullptr;
  CommonUi::SmallButton *m_reviewPostersBtn = nullptr;
  CommonUi::SmallButton *m_mediaIssuesBtn = nullptr;
  QList<WatchlistJobHealth> m_lastReportedJobs;
  QStringList m_lastAnimeFailures;
  std::function<QString()> m_collectionNamePrompt;
  /// Title shown in the details pane from the latest-watched panel, while the
  /// filtered list has no current row.
  QString m_latestWatchedDetailsId;
  QString m_pendingOpenImdbId;


  CommonUi::MasterDetailView *m_masterDetail = nullptr;
  ItemDetailsWidget *m_detailsWidget = nullptr;
  MediaTreePopup *m_mediaTreePopup = nullptr;
  QPointer<QWidget> m_popupOriginWidget = nullptr;
  QPointer<QWidget> m_contextMenuOriginWidget = nullptr;
  bool m_popupClosedByFileActivation = false;
  QSet<QString> m_activeTorrentResumes;
  /// Resolved copies by watchlist id, dropped when discovery stops seeing them.
  QHash<QString, RemoteMediaSource> m_remoteSources;
  /// Waiters on the lookup in flight per title.
  QHash<QString, QList<std::function<void(const RemoteMediaSource &)>>> m_remoteLookups;
  WatchlistRowMenu *m_rowMenu = nullptr;
  /// Watchlist delete; disabled while the media tree popup owns Delete.
  QShortcut *m_deleteShortcut = nullptr;
  QStringList m_localRoots;

  bool m_selectionResyncPending = false;
  CommonUi::SmallButton *m_untrackedButton = nullptr;
  QTimer *m_untrackedTimer = nullptr;
  quint64 m_untrackedRequest = 0;
  int m_untrackedCount = 0;
  QString m_pendingAddedImdbId;
  QString m_confirmDeleteImdbId;
  CommonUi::SelectionKeeper *m_selectionKeeper = nullptr;
  int m_rebuildScrollValue = 0;
  QTimer *m_deleteConfirmTimer = nullptr;
  CommonUi::HoverActionController *m_synopsisHover = nullptr;

  QPointer<NotesPopover> m_synopsisPopover;
  QPointer<SeriesGraphDialog> m_seriesGraphDialog;
  SeriesGraphLoader *m_seriesGraphLoader = nullptr;

  QWidget *m_toastContainer = nullptr;
  QVBoxLayout *m_toastLayout = nullptr;
  CommonUi::DeletableItemController *m_deleter = nullptr;
};
