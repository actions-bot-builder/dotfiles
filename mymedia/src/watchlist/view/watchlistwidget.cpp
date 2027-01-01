#include "watchlist/view/watchlistwidget.h"
#include "watchlist/controller/watchlistservices.h"
#include "catalogue/cataloguecontroller.h"
#include <common-qt/core.h>
#include <common-qt/in_app_toast.h>
#include <common-qt/issue_log.h>
#include <common-qt/ui.h>
#include <common-qt/media.h>
#include "watchlist/view/untrackedmediadialog.h"
#include "catalogue/addshowdialog.h"
#include <common-qt/heap_footprint.h>
#include <common-qt/perf_timer.h>
#include "bookmarks/import/bookmarkimportdialog.h"
#include "kindle/kindlecontroller.h"
#include "bookmarks/sync/bookmarkservice.h"
#include "kindle/kindleimportdialog.h"
#include "kindle/kindlelibrary.h"
#include "kindle/posterreviewdialog.h"
#include "catalogue/recommendationsdialog.h"
#include "watchorder/watchordermodels.h"
#include "rules/rulebuilderwidget.h"
#include "seriesgraph/seriesgraphdialog.h"
#include "app/styles.h"
#include "watchlist/view/tvmazesyncdialog.h"
#include "rules/watchlistrule.h"
#include "watchlist/controller/watchlistdaemonstatus.h"
#include "api/watchlistpoller.h"
#include "watchlist/controller/remoteplaybackcontroller.h"
#include "watchlist/related/relateditemsmodel.h"
#include "api/watchlistclient.h"
#include "watchlist/related/relatedpanelcontroller.h"
#include "watchlist/controller/watchlistactioncontroller.h"
#include "watchlist/view/watchlistlanpanel.h"
#include "watchlist/view/watchlistrowmenu.h"
#include "media/playback/foldermanager.h"
#include "watchlist/view/itemdetailswidget.h"
#include "media/tree/mediatreepopup.h"
#include "media/playback/playbackresolver.h"
#include "media/tree/mediatreewidget.h"

#include <common-qt/code_view_dialog.h>

#include <common-qt/widgets.h>
#include <QDesktopServices>
#include <QSignalBlocker>
#include <QToolTip>

/// Rows whose cards are on screen right now. Empty when the view is hidden, so
/// a background tab never keeps stale thumbnails pinned.
static QList<QModelIndex> visibleRows(QListView *view, const QAbstractItemModel *model) {
  QList<QModelIndex> rows;
  if (!view || !model || !view->isVisible() || !view->viewport() ||
      view->viewport()->height() <= 0 || model->rowCount() <= 0) {
    return rows;
  }

  const int probeX = view->viewport()->width() / 2;
  int top = 0;
  int bottom = view->viewport()->height() - 1;
  QModelIndex first;
  QModelIndex last;
  while (top <= bottom && !first.isValid()) {
    first = view->indexAt(QPoint(probeX, top++));
  }
  while (bottom >= 0 && !last.isValid()) {
    last = view->indexAt(QPoint(probeX, bottom--));
  }
  if (!first.isValid() || !last.isValid()) {
    return rows;
  }

  const int firstRow = first.row();
  const int lastRow = std::max(firstRow, last.row());
  for (int row = firstRow; row <= lastRow && row < model->rowCount(); ++row) {
    rows.append(model->index(row, 0));
  }
  return rows;
}

static QSet<QString> visibleImdbIds(QListView *view, const QAbstractItemModel *model) {
  QSet<QString> ids;
  for (const QModelIndex &index : visibleRows(view, model)) {
    const QString id = index.data(WatchlistModel::ImdbIdRole).toString();
    if (!id.isEmpty()) {
      ids.insert(id);
    }
  }
  return ids;
}
QStringList WatchlistWidget::mediaRoots() const {
  return m_localRoots;
}

WatchlistWidget::WatchlistWidget(Config &config, WatchlistServices *services,
                                 QWidget *parent, CommonUi::ThumbnailManager *thumbMgr,
                                 BookmarkService *bookmarkService,
                                 const QStringList &localRoots)
    : QWidget(parent), m_config(config), m_thumbMgr(thumbMgr),
      m_services(services), m_bookmarkService(bookmarkService),
      m_model(new WatchlistModel(this)), m_localRoots(localRoots) {
  Q_ASSERT(m_services);
  m_model->setMarkedFolders(m_localRoots);
  if (qApp) {
    qApp->installEventFilter(this);
  }
  m_catalogue = m_services->catalogue();
  m_client = m_services->client();
  m_seriesGraphLoader = new SeriesGraphLoader(this);
  m_seriesGraphLoader->setController(m_client);
  m_actions = m_services->createActionController(m_model, this);
  m_kindleController = new KindleController(m_model, m_catalogue, m_client, m_config, this);
  m_relatedPanelController =
      m_services->createRelatedPanelController(m_model, this);
  // Title ids are compared case-insensitively; the decoder is free to change
  // the case of a provider id between responses.
  m_navigationHistory.setComparator([](const QString &left, const QString &right) {
    return left.compare(right, Qt::CaseInsensitive) == 0;
  });
  m_navigationHistory.installMouseFilter(this, [this](bool forward) {
    if (forward) {
      navigateForward();
    } else {
      navigateBack();
    }
  });
  setupUi();
  connect(m_kindleController, &KindleController::warningRequested, this,
          [this](const QString &text) {
            if (m_statusController) {
              m_statusController->showWarning(text);
            }
          });
  connect(m_kindleController, &KindleController::successRequested, this,
          [this](const QString &text) {
            if (m_statusController) {
              m_statusController->showSuccess(text);
            }
          });
  connect(m_kindleController, &KindleController::coverReviewChanged, this,
          &WatchlistWidget::refreshReviewPostersButton);
  m_detailsWidget->setMarkedFolders(m_localRoots);
  m_issueLog = new CommonUi::IssueLog(this);
  connect(m_client, &WatchlistClient::requestFailed, m_issueLog,
          [log = m_issueLog](const ApiErrorInfo &error) { log->reportApiError(error); });
  // LAN peers and daemon health are polled on a worker thread: they are
  // decoration refreshed every few seconds, so waiting on an unreachable or
  // sleeping daemon must not stall painting.
  m_poller = new WatchlistPoller(this);
  m_poller->setApiRoot(QUrl(m_config.resolvedWatchlistApiUrl()));
  m_remotePlayback = new RemotePlaybackController(m_model, m_poller, this);
  connect(m_remotePlayback, &RemotePlaybackController::remoteSourceResolved, this,
          [this](const QString &itemId, const QString &peerFolder, const QString &streamBase) {
            if (m_detailsWidget) {
              m_detailsWidget->setRemoteSource(itemId, peerFolder, streamBase);
            }
          });
  connect(m_remotePlayback, &RemotePlaybackController::remotePlayRequested, this,
          &WatchlistWidget::remotePlayRequested);
  connect(m_remotePlayback, &RemotePlaybackController::openRemoteFolderRequested, this,
          &WatchlistWidget::openRemoteFolderRequested);
  connect(m_remotePlayback, &RemotePlaybackController::noServerAvailable, this,
          &WatchlistWidget::showNoServerTooltip);
  // The daemon's health, peer count and failing-job warnings are decoration
  // the list never reads: one collaborator owns the subscriptions and the
  // issue keys, the widget only shows the issue button it feeds.
  m_daemonStatus = new WatchlistDaemonStatus(m_poller, m_issueLog, nullptr, this);
  connect(m_daemonStatus, &WatchlistDaemonStatus::peersUpdated, m_lanPanel,
          &WatchlistLANPanel::updatePeers);
  m_daemonStatus->reportPeers({});
  connect(m_daemonStatus, &WatchlistDaemonStatus::backgroundJobsReported, this,
          [this](const QList<WatchlistJobHealth> &) { refreshMediaIssuesButton(); });
  connect(m_issueLog, &CommonUi::IssueLog::changed, this, &WatchlistWidget::updateIssueIndicator);
  updateIssueIndicator();
  connect(m_client, &WatchlistClient::showsLoaded, this,
          &WatchlistWidget::onShowsLoaded);
  const auto reloadWatchOrders = [this] {
    m_model->setWatchOrderRecordsById(m_client->cachedWatchOrdersById());
  };
  connect(m_client, &WatchlistClient::watchOrderUpdated, this,
          [reloadWatchOrders](const QString &, const WatchOrderRecord &) { reloadWatchOrders(); });
  connect(m_client, &WatchlistClient::watchOrdersUpdated, this,
          reloadWatchOrders);
  connect(m_client, &WatchlistClient::synopsisLoaded, this,
          [this](const QString &id, const QString &synopsis) {
            m_model->updateSynopsis(id, synopsis);
            const QModelIndex cur = m_listView->currentIndex();
            if (cur.isValid() &&
                cur.data(WatchlistModel::ImdbIdRole).toString().compare(id, Qt::CaseInsensitive) ==
                    0) {
              if (!synopsis.isEmpty() && m_detailsWidget->posterLabel()) {
                m_detailsWidget->posterLabel()->setToolTip(synopsis);
              }
            }
          });
}

WatchlistWidget::~WatchlistWidget() {
  prepareForShutdown();
  // The media tree popup is parented to the window, not to this widget, so the
  // window's teardown can destroy it while this widget is already half gone.
  // Its `closed` signal reachable through `this` would then touch members of a
  // QObject whose dynamic type is no longer WatchlistWidget.
  if (m_mediaTreePopup) {
    disconnect(m_mediaTreePopup, nullptr, this, nullptr);
  }
  hideSynopsisPopover();
  if (m_synopsisPopover) {
    delete m_synopsisPopover;
    m_synopsisPopover = nullptr;
  }
  if (qApp) {
    qApp->removeEventFilter(this);
  }
}

void WatchlistWidget::initialize() {
  if (m_initialized) {
    return;
  }
  m_initialized = true;

  // Start the fetch first: the row the cache selects then knows a refresh is
  // already on its way and does not fetch the same records itself. The watch
  // orders are an independent snapshot, so start them alongside the items
  // instead of waiting for /api/items to finish first.
  m_client->fetchShows();
  m_client->fetchWatchOrders();
  m_client->loadCachedShows();
  connect(m_client, &WatchlistClient::playlistsUpdated, this, [this]() {
    const QString targetId = currentlyOpenedImdbId();
    refreshPlaylistFilterOptions();
    applyFilter(targetId);
  });
  refreshPlaylistFilterOptions();
  // The playlist panel fetches the client's copy when the details widget is
  // built; the row menus then read that same copy without a second startup GET.
  m_relatedPanelController->refreshRelatedItems();
  m_relatedPanelController->refreshPremiereItems();

  connect(m_client, &WatchlistClient::requestFailed, this,
          [this](const ApiErrorInfo &error) {
    QString issueLabel;
    CommonUi::ToastSeverity toastSeverity =
        error.httpStatus == 0 || error.httpStatus >= 500 ? CommonUi::ToastSeverity::Error
                                                         : CommonUi::ToastSeverity::Warning;
    if (m_issueLog) {
      const QString endpoint = error.endpoint.isEmpty()
                                   ? QStringLiteral("(unknown endpoint)")
                                   : error.endpoint;
      const QString issueKey = QStringLiteral("api:%1 %2").arg(error.method, endpoint);
      for (const CommonUi::IssueEntry &issue : m_issueLog->issues()) {
        if (issue.key != issueKey) {
          continue;
        }
        const QString severity = issue.severity == CommonUi::IssueSeverity::Error
                                     ? QStringLiteral("Error")
                                     : QStringLiteral("Warning");
        toastSeverity = issue.severity == CommonUi::IssueSeverity::Error
                            ? CommonUi::ToastSeverity::Error
                            : CommonUi::ToastSeverity::Warning;
        issueLabel = QStringLiteral("[%1] %2").arg(severity, issue.summary);
        break;
      }
    }
    if (issueLabel.size() > 60) {
      issueLabel = issueLabel.left(60) + QChar(0x2026);
    }
    CommonUi::InAppToast::postStacked(
        this, error.message.isEmpty() ? QStringLiteral("Request failed") : error.message,
        issueLabel, toastSeverity);
  });

  connect(m_catalogue, &CatalogueController::posterLoaded, this, [this](const QString &id, const QPixmap &) {
    m_listView->viewport()->update();
    const QModelIndex cur = m_listView->currentIndex();
    if (cur.isValid() && cur.data(WatchlistModel::ImdbIdRole).toString() == id) {
      updateDetails();
    }
    // A related row paints from thumbnails cut out of the poster just saved.
    requestRelatedItemThumbnails();
  });
  connect(m_catalogue, &CatalogueController::thumbnailLoaded, this, [this](const QString &) {
    m_listView->viewport()->update();
    if (m_latestWatchedView && m_latestWatchedView->viewport()) {
      m_latestWatchedView->viewport()->update();
    }
    if (m_relatedItemsView && m_relatedItemsView->viewport()) {
      m_relatedItemsView->viewport()->update();
    }
  });

  connect(m_model, &WatchlistModel::customOrderChanged, m_client,
          &WatchlistClient::setCustomOrder);
  m_client->fetchCustomOrder(
      [this](const QStringList &order) { m_model->setCustomOrder(order); });

  m_healthTimer = new QTimer(this);
  m_healthTimer->setInterval(60'000);
  connect(m_healthTimer, &QTimer::timeout, m_poller, &WatchlistPoller::pollHealth);
  m_healthTimer->start();
  m_poller->pollHealth();

  m_lanPeersTimer = new QTimer(this);
  m_lanPeersTimer->setInterval(15'000);
  connect(m_lanPeersTimer, &QTimer::timeout, this, &WatchlistWidget::refreshLANPeers);
  m_lanPeersTimer->start();
  refreshLANPeers();
}

void WatchlistWidget::openItemById(const QString &imdbId) {
  const QString requestedId = imdbId.trimmed();
  if (requestedId.isEmpty()) {
    return;
  }

  if (m_model->showById(requestedId)) {
    m_pendingOpenImdbId.clear();
    selectAndRevealItem(requestedId);
    return;
  }

  m_pendingOpenImdbId = requestedId;
  if (!m_initialized) {
    initialize();
    return;
  }

  // The target may be absent from the first-paint cache. Refresh so the
  // pending request can be applied when the daemon's current list arrives.
  m_client->fetchShows();
}

void WatchlistWidget::refresh() {
  if (m_client) {
    m_client->fetchShows();
    if (m_relatedPanelController) {
      m_relatedPanelController->refreshRelatedItems();
    }
  }
}

bool WatchlistWidget::serveOnLAN() const {
  return m_lanPanel && m_lanPanel->serveOnLAN();
}

void WatchlistWidget::refreshLANPeers() {
  if (m_remotePlayback) {
    m_remotePlayback->refreshLANPeers();
  }
}

void WatchlistWidget::updateConfig(const Config &config) {
  if (&config != &m_config) {
    m_config = config;
  }
  m_config.availableTags = sortTagList(normalizeTags(m_config.availableTags));
  m_client->setConfig(m_config);
  if (m_kindleController) {
    m_kindleController->setConfig(m_config);
  }
  if (m_poller) {
    m_poller->setApiRoot(QUrl(m_config.resolvedWatchlistApiUrl()));
  }
  if (m_detailsWidget) {
    m_detailsWidget->setSeriesGraphDisabledIds(m_config.disabledSeriesGraphIds);
  }
  refreshTagFilterOptions();
  refreshPlaylistFilterOptions();
  applyFilter();
  refreshUntrackedMedia();
}

void WatchlistWidget::applyModelToggle(QAbstractButton *check, bool enable,
                                       void (WatchlistModel::*setter)(bool)) {
  if (check) {
    check->setChecked(enable);
  } else {
    (m_model->*setter)(enable);
    applyFilter();
  }
}

void WatchlistWidget::setSortByAddedDate(bool enable) {
  if (m_sortCombo) {
    m_sortCombo->setCurrentIndex(enable ? 2 : 0);
  } else {
    m_model->setSortByAddedDate(enable);
  }
}

void WatchlistWidget::setSortByRecentlyWatched(bool enable) {
  m_model->setSortByRecentlyWatched(enable);
}

void WatchlistWidget::setSortByModifiedDate(bool enable) {
  if (m_sortCombo) {
    m_sortCombo->setCurrentIndex(enable ? 1 : 0);
  } else {
    m_model->setSortByModifiedDate(enable);
  }
}

void WatchlistWidget::setShowLocalOnly(bool enable) {
  applyModelToggle(m_showLocalOnlyCheck, enable, &WatchlistModel::setShowLocalOnly);
}

void WatchlistWidget::setShowAvailableAnywhere(bool enable) {
  applyModelToggle(m_showAvailableAnywhereCheck, enable, &WatchlistModel::setShowAvailableAnywhere);
}

void WatchlistWidget::setCategoryFilter(int category) {
  if (m_categoryBar) {
    m_categoryBar->setCheckedId(category);
  }
  m_model->setCategoryFilter(category);
  applyFilter();
  refreshLatestPanel();
  updateDetails();
}

void WatchlistWidget::refreshTagFilterOptions() {
  if (m_detailsWidget) {
    m_detailsWidget->setAvailableTags(m_config.availableTags);
  }
  const QString noTagsFilter = QString::fromLatin1(WatchlistModel::kNoTagsFilter);
  for (int i = m_activeTagFilters.size() - 1; i >= 0; --i) {
    if (m_activeTagFilters[i].compare(noTagsFilter, Qt::CaseInsensitive) == 0)
      continue;
    if (!m_config.availableTags.contains(m_activeTagFilters[i], Qt::CaseInsensitive)) {
      m_activeTagFilters.removeAt(i);
    }
  }

  if (m_activeTagFilters.isEmpty()) {
    m_tagFilterButton->setText(QStringLiteral("Filter tags"));
  } else {
    m_tagFilterButton->setText(QStringLiteral("Filter tags (%1)").arg(m_activeTagFilters.size()));
  }
}

void WatchlistWidget::refreshLocalRoots(const QStringList &roots) {
  m_localRoots = roots;
  const QString selectedImdbId =
      m_listView->currentIndex().data(WatchlistModel::ImdbIdRole).toString();
  QScrollBar *verticalBar = m_listView->verticalScrollBar();
  const int previousScrollValue = verticalBar->value();
  m_model->setMarkedFolders(roots);
  if (m_detailsWidget) {
    m_detailsWidget->setMarkedFolders(roots);
  }
  // The daemon owns path resolution, so re-fetch the items to pick up paths in
  // the folders that were just marked.
  m_client->fetchShows();
  reselectImdbId(selectedImdbId);
  updateDetails();
  verticalBar->setValue(previousScrollValue);
  refreshUntrackedMedia();
}

void WatchlistWidget::focusSearch() {
  m_search->setFocus();
  m_search->selectAll();
}

void WatchlistWidget::openRuleBuilder() {
  RuleBuilderDialog dlg(this);
  if (dlg.exec() == QDialog::Accepted) {
    applyFilter();
  }
}

void WatchlistWidget::onShowsLoaded(const QList<MediaItem> &shows) {
  CommonUi::PerfTimer timer("WatchlistWidget::onShowsLoaded", "MYMEDIA_PERF");
  timer.detail("items", shows.size());
  const quint64 generation = ++m_showsLoadedGeneration;
  if (m_detailsWidget) {
    m_detailsWidget->flushPendingSaves();
  }
  if (generation != m_showsLoadedGeneration) {
    // A pending title/notes save emitted a newer snapshot while we flushed;
    // applying this older one afterwards would roll the edited row back.
    return;
  }
  if (m_delegate) {
    m_delegate->hideNotesPopover();
  }
  QScrollBar *verticalBar = m_listView->verticalScrollBar();
  const int previousScrollValue = verticalBar->value();
  m_model->setWatchOrderRecordsById(m_client->cachedWatchOrdersById());
  QStringList availableTags = m_config.availableTags;
  for (const MediaItem &show : shows) {
    availableTags.append(show.tags);
  }
  availableTags = sortTagList(normalizeTags(availableTags));
  if (availableTags != m_config.availableTags) {
    m_config.availableTags = availableTags;
    // Tag options are derived from the current list; keep the UI consistent
    // while the remote contract check is still running. Config::save() is a
    // sparse overlay that preserves unknown keys from newer versions.
    m_config.save();
    refreshTagFilterOptions();
    emit availableTagsChanged(m_config.availableTags);
  }

  // Details owned by the latest-watched pane must never select a middle row.
  QString targetId = m_listView->currentIndex().isValid()
                         ? m_listView->currentIndex().data(WatchlistModel::ImdbIdRole).toString()
                         : QString();
  if (targetId.isEmpty() && m_latestWatchedDetailsId.isEmpty() && m_detailsWidget) {
    targetId = m_detailsWidget->currentImdbId();
  }

  m_model->setShows(shows);
  if (m_relatedPanelController) {
    m_relatedPanelController->refreshPremiereItems();
  }
  timer.detail("rows", m_model->rowCount());
  refreshMediaIssuesButton();
  refreshReviewPostersButton();

  const bool preserveScrollPosition = m_pendingAddedImdbId.isEmpty() && !targetId.isEmpty();
  if (!m_pendingAddedImdbId.isEmpty()) {
    m_search->clear();
    m_activeTagFilters.clear();
    refreshTagFilterOptions();
    targetId = m_pendingAddedImdbId;
    m_pendingAddedImdbId.clear();
  }

  applyFilter(targetId);
  if (preserveScrollPosition) {
    verticalBar->setValue(previousScrollValue);
  }

  const QString requestedId = m_pendingOpenImdbId;
  if (!requestedId.isEmpty() && m_model->showById(requestedId)) {
    m_pendingOpenImdbId.clear();
    selectAndRevealItem(requestedId);
  }
  CommonUi::releaseFreeHeap();
}

void WatchlistWidget::updatePinnedThumbnails() {
  if (!m_catalogue) {
    return;
  }

  QSet<QString> pinned = visibleImdbIds(m_latestWatchedView, m_latestWatchedModel);
  pinned.unite(visibleImdbIds(m_listView, m_model));
  for (const QModelIndex &index : visibleRows(m_relatedItemsView, m_relatedItemsModel)) {
    const QString sourceId = index.data(RelatedItemsModel::SourceIdRole).toString();
    const QString relatedId = index.data(RelatedItemsModel::RelatedIdRole).toString();
    if (!sourceId.isEmpty()) {
      pinned.insert(sourceId);
    }
    if (!relatedId.isEmpty()) {
      pinned.insert(relatedId);
    }
  }

  if (m_listView) {
    const QModelIndex current = m_listView->currentIndex();
    if (current.isValid()) {
      const QString id = current.data(WatchlistModel::ImdbIdRole).toString();
      if (!id.isEmpty()) {
        pinned.insert(id);
      }
    }
  }

  if (pinned == m_pinnedThumbnailIds) {
    return;
  }
  m_pinnedThumbnailIds = pinned;
  m_catalogue->setPinnedThumbnails(pinned);
}

void WatchlistWidget::requestLatestWatchedThumbnails() {
  if (!m_latestWatchedModel || !m_catalogue) {
    return;
  }
  // Pin the cards that are on screen before loading anything else; a model
  // rebuild must not let the main list's fetches evict them.
  updatePinnedThumbnails();
  const int rowCount = m_latestWatchedModel->rowCount();
  int firstRow = 0;
  int lastRow = std::min(rowCount - 1, 39);
  if (m_latestWatchedView && m_latestWatchedView->isVisible() && m_latestWatchedView->viewport() &&
      m_latestWatchedView->viewport()->height() > 0) {
    const int probeX = m_latestWatchedView->viewport()->width() / 2;
    int top = 0;
    int bottom = m_latestWatchedView->viewport()->height() - 1;
    QModelIndex first;
    QModelIndex last;
    while (top <= bottom && !first.isValid()) {
      first = m_latestWatchedView->indexAt(QPoint(probeX, top++));
    }
    while (bottom >= 0 && !last.isValid()) {
      last = m_latestWatchedView->indexAt(QPoint(probeX, bottom--));
    }
    if (first.isValid() && last.isValid()) {
      firstRow = std::max(0, first.row() - 10);
      lastRow = std::min(rowCount - 1, last.row() + 10);
    }
  }
  for (int row = firstRow; row <= lastRow; ++row) {
    const QString id =
        m_latestWatchedModel->index(row, 0).data(WatchlistModel::ImdbIdRole).toString();
    if (!id.isEmpty()) {
      m_catalogue->requestThumbnail(id);
    }
  }
}

void WatchlistWidget::requestRelatedItemThumbnails() {
  if (!m_relatedPanelController || !m_relatedItemsModel || !m_catalogue) {
    return;
  }
  updatePinnedThumbnails();
  m_relatedPanelController->requestThumbnails(
      visibleRows(m_relatedItemsView, m_relatedItemsModel));
}

void WatchlistWidget::updateLazyLoadedItems() {
  if (!m_model || m_model->rowCount() == 0 || !m_catalogue) {
    return;
  }
  // This runs before the new thumbnails are requested, so the cards that stay
  // visible on the latest-watched panel are already protected from eviction.
  updatePinnedThumbnails();
  CommonUi::PerfTimer timer("WatchlistWidget::updateLazyLoadedItems", "MYMEDIA_PERF");

  int firstVisible = 0;
  int lastVisible = 19;

  if (m_listView && m_listView->viewport() && m_listView->viewport()->height() > 0) {
    const QModelIndex topIndex = m_listView->indexAt(QPoint(10, 10));
    if (topIndex.isValid()) {
      firstVisible = topIndex.row();
    }
    const QModelIndex bottomIndex =
        m_listView->indexAt(QPoint(10, m_listView->viewport()->height() - 10));
    if (bottomIndex.isValid()) {
      lastVisible = bottomIndex.row();
    } else {
      const int rowHeight = 52;
      const int visibleRows = std::max(1, m_listView->viewport()->height() / rowHeight);
      lastVisible = firstVisible + visibleRows;
    }
  }

  if (lastVisible < firstVisible) {
    lastVisible = firstVisible + 19;
  }

  const int preload = std::max(0, m_config.watchlistPreloadCount);
  const int postload = std::max(0, m_config.watchlistPostloadCount);
  const int startRow = std::max(0, firstVisible - preload);
  const int endRow = std::min(m_model->rowCount() - 1, lastVisible + postload);
  const int thumbnailStartRow = std::max(0, firstVisible - 10);
  const int thumbnailEndRow = std::min(m_model->rowCount() - 1, lastVisible + 10);

  QSet<QString> activeIds;
  int posterRequests = 0;
  int thumbnailRequests = 0;
  for (int row = startRow; row <= endRow; ++row) {
    const MediaItem *s = m_model->showAt(row);
    if (s && !s->id.isEmpty() && !s->isDeleted && !m_model->isSessionDeleted(s->id)) {
      activeIds.insert(s->id);
      // Offscreen rows only paint 64x88 thumbnails. Loading a full 360px
      // poster for every preload row wastes tens of MiB for pixels no widget
      // draws; the details panel requests the full poster for its one item.
      if (row >= thumbnailStartRow && row <= thumbnailEndRow) {
        m_catalogue->requestThumbnail(s->id);
        ++thumbnailRequests;
      }
    }
  }

  const QModelIndex cur = m_listView->currentIndex();
  const MediaItem *selectedShow = cur.isValid() ? m_model->showAt(cur.row()) : nullptr;
  if (selectedShow && !selectedShow->id.isEmpty()) {
    activeIds.insert(selectedShow->id);
    m_catalogue->ensurePosterFor(*selectedShow);
    ++posterRequests;
    m_catalogue->requestThumbnail(selectedShow->id);
  }

  m_catalogue->pruneMemoryCache(activeIds);
  timer.detail("posterRequests", posterRequests);
  timer.detail("thumbnailRequests", thumbnailRequests);
}

void WatchlistWidget::prepareForShutdown() {
  ++m_untrackedRequest;
  if (m_untrackedTimer) {
    m_untrackedTimer->stop();
  }
  if (m_detailsWidget) {
    m_detailsWidget->prepareForShutdown();
  }
  if (m_client) {
    m_client->flushPendingRequests();
  }
}

const MediaItem *WatchlistWidget::currentItem() const {
  if (!m_listView || !m_model) {
    return nullptr;
  }
  const QModelIndex current = m_listView->currentIndex();
  return current.isValid() ? m_model->showAt(current.row()) : nullptr;
}

const MediaItem *WatchlistWidget::detailsItem() const {
  const QString panelId = m_detailsWidget ? m_detailsWidget->currentImdbId() : QString();
  if (!panelId.isEmpty() && m_model) {
    return m_model->showById(panelId);
  }
  return currentItem();
}

const MediaItem *WatchlistWidget::activeDetailsItem(const QString &imdbId) const {
  const MediaItem *s = imdbId.isEmpty() ? detailsItem() : m_model->showById(imdbId);
  if (!s || s->isDeleted || m_model->isSessionDeleted(s->id)) {
    return nullptr;
  }
  return s;
}

void WatchlistWidget::finishDetailsMutation(const QString &id) {
  if (m_latestWatchedDetailsId.isEmpty()) {
    reselectImdbId(id);
  }
  updateDetails();
}

void WatchlistWidget::clearLatestWatchedIfMatching(const QString &id) {
  if (m_latestWatchedDetailsId.compare(id, Qt::CaseInsensitive) == 0) {
    m_latestWatchedDetailsId.clear();
    if (m_latestWatchedDelegate) {
      m_latestWatchedDelegate->setOpenedImdbId(QString());
    }
  }
}

QString WatchlistWidget::currentlyOpenedImdbId() const {
  return m_detailsWidget ? m_detailsWidget->currentImdbId() : QString();
}

QLabel *WatchlistWidget::posterLabel() const {
  return m_detailsWidget ? m_detailsWidget->posterLabel() : nullptr;
}

void WatchlistWidget::updateDetails() {
  const MediaItem *s = currentItem();
  const QString activeId = s ? s->id : m_latestWatchedDetailsId;

  if (m_detailsWidget) {
    // Set before the item so the watch order renders with the tracked side.
    m_detailsWidget->setWatchOrderTracking(
        !activeId.isEmpty() &&
            m_config.watchOrderTrackAnime.contains(activeId, Qt::CaseInsensitive),
        !activeId.isEmpty() &&
            m_config.watchOrderTrackManga.contains(activeId, Qt::CaseInsensitive));
    if (s) {
      m_detailsWidget->setItem(m_listView->currentIndex());
    } else {
      m_detailsWidget->setItemById(m_latestWatchedDetailsId);
    }
    m_detailsWidget->setConfirmingDelete(
        !m_confirmDeleteImdbId.isEmpty() && !activeId.isEmpty() &&
        m_confirmDeleteImdbId.compare(activeId, Qt::CaseInsensitive) == 0);
  }

  // A remote-only title previews its LAN copy.
  if (const MediaItem *detail = detailsItem()) {
    if (m_remotePlayback) {
      m_remotePlayback->ensureRemoteSource(*detail);
    }
  }

  if (m_delegate) {
    m_delegate->setOpenedImdbId(s ? s->id : QString());
  }
  if (m_listView && m_listView->viewport()) {
    m_listView->viewport()->update();
  }
}

/// The latest panel follows the category: playback history for video, and the
/// Kindle reading log for books.
void WatchlistWidget::refreshLatestPanel() {
  const bool reading = m_model->categoryFilter() == 2;
  if (m_latestWatchedHeader) {
    m_latestWatchedHeader->setText(reading ? QStringLiteral("Latest read books:")
                                           : QStringLiteral("Latest watched shows:"));
  }
  if (m_latestWatchedModel) {
    m_latestWatchedModel->refresh();
  }
}

void WatchlistWidget::openTagFilterPopup() {
  // The sentinel must be the first option: TagPopupBox pins the leading item
  // and alphabetises the tags that follow it.
  QStringList filterOptions{QString::fromLatin1(WatchlistModel::kNoTagsFilter)};
  filterOptions.append(sortTagList(normalizeTags(m_config.availableTags)));
  auto *popup = new CommonUi::TagPopupBox(filterOptions, m_activeTagFilters, this, false,
                                          QStringLiteral("Filter by Tag"), 1,
                                          /*showAllOption=*/true);
  connect(popup, &CommonUi::TagPopupBox::tagsChanged, this, [this](const QStringList &tags) {
    m_activeTagFilters = tags;
    refreshTagFilterOptions();
    applyFilter();
  });
  const QPoint globalPos =
      m_tagFilterButton->mapToGlobal(QPoint(0, m_tagFilterButton->height() + 2));
  popup->move(globalPos);
  popup->show();
  popup->focusSearch();
}

void WatchlistWidget::refreshPlaylistFilterOptions() {
  const QList<PlaylistEntry> playlists = m_client->cachedPlaylists();
  QStringList availablePlaylists;
  for (const PlaylistEntry &playlist : playlists) {
    if (!playlist.name.trimmed().isEmpty()) {
      availablePlaylists.append(playlist.name);
    }
  }

  for (int i = m_activePlaylistFilters.size() - 1; i >= 0; --i) {
    if (!availablePlaylists.contains(m_activePlaylistFilters.at(i), Qt::CaseInsensitive)) {
      m_activePlaylistFilters.removeAt(i);
    }
  }

  // Selecting several playlists includes titles from any of them. The model
  // intersects this set with search, tags, category and availability filters.
  QSet<QString> matchingItemIds;
  for (const PlaylistEntry &playlist : playlists) {
    if (!m_activePlaylistFilters.contains(playlist.name, Qt::CaseInsensitive)) {
      continue;
    }
    for (const QString &id : playlist.itemIds) {
      const QString clean = id.trimmed().toCaseFolded();
      if (!clean.isEmpty()) {
        matchingItemIds.insert(clean);
      }
    }
  }
  m_model->setPlaylistFilter(matchingItemIds, !m_activePlaylistFilters.isEmpty());

  if (m_activePlaylistFilters.isEmpty()) {
    m_playlistsFilterButton->setText(QStringLiteral("Playlists"));
  } else {
    m_playlistsFilterButton->setText(
        QStringLiteral("Playlists (%1)").arg(m_activePlaylistFilters.size()));
  }
}

void WatchlistWidget::openPlaylistFilterPopup() {
  QStringList availablePlaylists;
  const QList<PlaylistEntry> playlists = m_client->cachedPlaylists();
  for (const PlaylistEntry &playlist : playlists) {
    if (!playlist.name.trimmed().isEmpty()) {
      availablePlaylists.append(playlist.name);
    }
  }
  auto *popup = new CommonUi::SelectionPopupBox(
      availablePlaylists, m_activePlaylistFilters, this, false,
      QStringLiteral("Filter by Playlist"), QStringLiteral("Filter playlists..."),
      /*showClearOption=*/true, QStringLiteral("All Playlists"));
  connect(popup, &CommonUi::SelectionPopupBox::selectionChanged, this,
          [this](const QStringList &playlists) {
            const QString targetId = currentlyOpenedImdbId();
            m_activePlaylistFilters = playlists;
            refreshPlaylistFilterOptions();
            applyFilter(targetId);
          });
  const QPoint globalPos =
      m_playlistsFilterButton->mapToGlobal(QPoint(0, m_playlistsFilterButton->height() + 2));
  popup->move(globalPos);
  popup->show();
  popup->focusSearch();
}
