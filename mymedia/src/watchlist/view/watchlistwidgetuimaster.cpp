#include "watchlist/view/watchlistwidget.h"
#include "catalogue/cataloguecontroller.h"
#include "api/watchlistclient.h"
#include "watchlist/view/watchlistlanpanel.h"
#include "watchlist/controller/remoteplaybackcontroller.h"
#include "watchlist/view/itemdetailswidget.h"
#include "seriesgraph/seriesgraphdialog.h"
#include "app/styles.h"
#include "watchlist/view/watchlistdelegate.h"

#include <common-qt/ui.h>
#include <common-qt/preview_dialog.h>
#include <common-qt/widgets.h>

#include <QSignalBlocker>
#include <QToolTip>

#include "watchlist/view/watchlistwidgetuiinternal.h"

using namespace watchlistui_detail;

void WatchlistWidget::setupMasterList() {
  m_lazyReloader = new CommonUi::LazyReloader(20, [this]() { updateLazyLoadedItems(); }, this);

  m_deleteConfirmTimer = new QTimer(this);
  m_deleteConfirmTimer->setSingleShot(true);
  connect(m_deleteConfirmTimer, &QTimer::timeout, this, [this]() {
    m_confirmDeleteImdbId.clear();
    updateDetails();
  });

  m_listView = m_masterDetail->listView();
  m_listView->setObjectName("watchlistItems");
  m_listView->setMinimumWidth(470);
  m_listView->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_listView->setUniformItemSizes(true);
  m_listView->setLayoutMode(QListView::SinglePass);
  m_listView->setMouseTracking(true);
  m_listView->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_listView, &QListView::customContextMenuRequested, this,
          [this](const QPoint &pos) { showContextMenu(m_listView, pos, true); });

  m_delegate = new WatchlistDelegate(m_catalogue, this);
  m_delegate->setSearchHighlighter(m_highlighter);
  m_highlighter->attachView(m_listView);
  m_delegate->setHoverCursorForPlayableCards(true);
  connect(m_delegate, &WatchlistDelegate::openLocallyClicked, this, [this](const QString &path) {
    const MediaItem *s = currentItem();
    openMediaTreeAt(path, s ? m_model->lastWatchedPath(s->id) : QString());
  });
  connect(m_delegate, &WatchlistDelegate::openRemoteClicked, this,
          [this](const QString &imdbId) {
            if (m_remotePlayback) {
              m_remotePlayback->openRemoteItem(imdbId);
            }
          });
  connect(m_delegate, &WatchlistDelegate::posterClicked, this, [this](const QString &imdbId) {
    if (!imdbId.isEmpty()) {
      QPixmap pm = m_catalogue->cachedPoster(imdbId);
      if (!pm.isNull()) {
        CommonUi::PreviewDialog::showPreview(pm, m_catalogue->cacheFilePath(imdbId), this);
      }
    }
  });
  m_listView->setItemDelegate(m_delegate);
  m_masterDetail->setModel(m_model);
  m_selectionKeeper = new CommonUi::SelectionKeeper(
      m_listView,
      [](const QModelIndex &index) { return index.data(WatchlistModel::ImdbIdRole).toString(); },
      this);

  m_focusNavigator = new CommonUi::FocusNavigator(m_search, m_listView, this);
  CommonUi::FocusNavigator::Options focusOptions;
  focusOptions.searchTabToList = false;
  focusOptions.listTabToSearch = false;
  focusOptions.listUpToSearch = false;
  focusOptions.selectFirstRowWhenFocusing = true;
  m_focusNavigator->setOptions(focusOptions);
  m_focusNavigator->addFocusSource(m_playlistsFilterButton);
  m_focusNavigator->addFocusSource(m_tagFilterButton);
  m_focusNavigator->addFocusSource(m_importBookmarksBtn);
  m_focusNavigator->addFocusSource(m_importKindleBtn);
  m_focusNavigator->addFocusSource(m_addShowBtn);
  m_focusNavigator->addFocusSource(m_syncAllBtn);
  m_focusNavigator->addFocusSource(findChild<QPushButton *>(QStringLiteral("watchlistMaintenance")));
  m_focusNavigator->addFocusSource(m_sortCombo);
  m_focusNavigator->addFocusSource(m_showLocalOnlyCheck);
  m_focusNavigator->addFocusSource(m_showAvailableAnywhereCheck);
  m_focusNavigator->addFocusSource(m_lanPanel ? m_lanPanel->connectButton() : nullptr);

  // A row rebuild invalidates the current index without a model reset.
  connect(m_model, &QAbstractItemModel::rowsInserted, this,
          [this](const QModelIndex &, int, int) { scheduleSelectionResync(); });
  connect(m_model, &QAbstractItemModel::rowsRemoved, this,
          [this](const QModelIndex &, int, int) { scheduleSelectionResync(); });
  connect(m_model, &QAbstractItemModel::modelReset, this, [this]() { scheduleSelectionResync(); });

  connect(m_client, &WatchlistClient::showsLoaded, this,
          &WatchlistWidget::scheduleUntrackedRefresh);

  connect(m_model, &QAbstractItemModel::modelAboutToBeReset, this, [this]() {
    if (m_listView->verticalScrollBar()) {
      m_rebuildScrollValue = m_listView->verticalScrollBar()->value();
    }
  });
  connect(m_model, &QAbstractItemModel::modelReset, this, [this]() {
    m_selectionKeeper->restore();
    if (m_listView->verticalScrollBar()) {
      m_listView->verticalScrollBar()->setValue(m_rebuildScrollValue);
    }
  });

  m_listView->setDragEnabled(true);
  m_listView->setAcceptDrops(true);
  m_listView->setDropIndicatorShown(true);
  m_listView->setDragDropMode(QAbstractItemView::InternalMove);
  m_listView->setDefaultDropAction(Qt::MoveAction);
  m_listView->setAutoScroll(false);
  m_listView->setAutoScrollMargin(56);
  m_listView->installEventFilter(this);
  m_listView->viewport()->installEventFilter(this);
  if (auto *scroller = CommonUi::DragAutoScroller::install(m_listView)) {
    scroller->setEdgeMargin(56);
  }
  connect(m_listView->selectionModel(), &QItemSelectionModel::currentChanged, this,
          [this](const QModelIndex &, const QModelIndex &) { onSelectionChanged(); });
  connect(m_listView, &QListView::clicked, this, [this](const QModelIndex &idx) {
    if (idx.isValid()) {
      updateDetails();
    }
  });
  connect(m_listView, &QListView::activated, this, &WatchlistWidget::playSelectedMedia);
  connect(m_listView->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int) {
    if (m_delegate) {
      m_delegate->hideNotesPopover();
    }
    updatePinnedThumbnails();
    m_lazyReloader->trigger();
  });

  m_leftPane = new QWidget(this);
  auto *leftPaneLayout = new QVBoxLayout(m_leftPane);
  leftPaneLayout->setContentsMargins(0, 0, 0, 0);
  leftPaneLayout->setSpacing(8);
  leftPaneLayout->addLayout(m_filterBar);
  leftPaneLayout->addWidget(m_masterDetail, 1);
}
