#include "watchlist/view/watchlistwidget.h"
#include "watchlist/controller/watchlistservices.h"
#include "catalogue/cataloguecontroller.h"
#include "watchlist/view/itemdetailswidget.h"
#include "watchlist/controller/watchlistactioncontroller.h"
#include "seriesgraph/seriesgraphdialog.h"
#include "app/styles.h"
#include "watchlist/related/relateditemsdelegate.h"
#include "watchlist/related/relateditemsmodel.h"
#include "watchlist/related/relatedpanelcontroller.h"
#include "api/watchlistclient.h"
#include "watchlist/view/watchlistlanpanel.h"
#include "watchlist/view/watchlistdelegate.h"

#include <common-qt/ui.h>
#include <common-qt/browser_launcher.h>
#include <common-qt/inset_panel.h>
#include <common-qt/preview_dialog.h>
#include <common-qt/widgets.h>

#include <QMenu>
#include <QPointer>
#include <QSignalBlocker>
#include <QToolTip>

#include "watchlist/view/watchlistwidgetuiinternal.h"

using namespace watchlistui_detail;

void WatchlistWidget::setupDetailsPane() {
  m_detailsWidget = new ItemDetailsWidget(
      m_model, this, m_actions, m_client, m_catalogue, m_seriesGraphLoader,
      m_services->streamAssignments());
  m_detailsWidget->setAvailableTags(m_config.availableTags);
  m_detailsWidget->setSeriesGraphDisabledIds(m_config.disabledSeriesGraphIds);
  m_detailsWidget->setHistoryProvider(
      [this](const QString &imdbId) { return historyMenuItems(imdbId); });

  connect(m_detailsWidget, &ItemDetailsWidget::goToMainTitleClicked, this,
          [this](const QString &watchlistId) { selectAndRevealItem(watchlistId); });
  connect(m_detailsWidget, &ItemDetailsWidget::markWatchedClicked, this,
          &WatchlistWidget::toggleSelectedWatched);
  connect(m_detailsWidget, &ItemDetailsWidget::updateProgressClicked, this,
          &WatchlistWidget::updateSelectedProgress);
  connect(m_detailsWidget, &ItemDetailsWidget::backlogClicked, this,
          &WatchlistWidget::toggleSelectedBacklog);
  connect(m_detailsWidget, &ItemDetailsWidget::ignoreClicked, this,
          &WatchlistWidget::toggleSelectedIgnored);
  connect(m_detailsWidget, &ItemDetailsWidget::trackNextSeasonToggled, this,
          &WatchlistWidget::setTrackNextSeasonForSelected);
  connect(m_detailsWidget, &ItemDetailsWidget::watchOrderTrackingToggled, this, [this](bool track) {
    // The checkbox names the side the title is not.
    const MediaItem *s = detailsItem();
    if (!s) {
      return;
    }
    QStringList &tracked = (s->isManga() || s->isNovel()) ? m_config.watchOrderTrackAnime
                                                          : m_config.watchOrderTrackManga;
    tracked.removeAll(s->id);
    if (track) {
      tracked.append(s->id);
    }
    m_config.save();
    // The daemon reads the tracking flags from config.json when it computes the
    // NEW badges, so the cached records must be fetched again.
    m_client->fetchWatchOrders();
    m_detailsWidget->setWatchOrderTracking(
        m_config.watchOrderTrackAnime.contains(s->id, Qt::CaseInsensitive),
        m_config.watchOrderTrackManga.contains(s->id, Qt::CaseInsensitive));
  });
  connect(m_detailsWidget, &ItemDetailsWidget::addRelatedShowRequested, this,
          [this](const QString &title, const QString &format) {
            showAddDialog(title, QString(), format);
          });
  connect(m_detailsWidget, &ItemDetailsWidget::viewWatchlistItemRequested, this,
          [this](const QString &watchlistId) { selectAndRevealItem(watchlistId); });
  connect(m_detailsWidget, &ItemDetailsWidget::fullyIgnoreClicked, this,
          &WatchlistWidget::fullyIgnoreSelected);
  connect(m_detailsWidget, &ItemDetailsWidget::refreshDataClicked, this,
          &WatchlistWidget::refreshSelectedData);
  connect(m_detailsWidget, &ItemDetailsWidget::deleteClicked, this,
          &WatchlistWidget::handleDeleteButton);
  connect(m_detailsWidget, &ItemDetailsWidget::permanentDeleteClicked, this,
          &WatchlistWidget::permanentlyDeleteSelected);
  connect(m_detailsWidget, &ItemDetailsWidget::openImdbClicked, this,
          &WatchlistWidget::openSelectedInImdb);
  connect(m_detailsWidget, &ItemDetailsWidget::providerRatingClicked, this,
          [](const QString &url) { CommonUi::openUrlInBrowser(url); });
  connect(m_detailsWidget, &ItemDetailsWidget::seriesGraphClicked, this,
          &WatchlistWidget::openSeriesGraph);
  connect(m_detailsWidget, &ItemDetailsWidget::itemContextMenuRequested, this,
          &WatchlistWidget::showItemContextMenu);
  connect(m_detailsWidget, &ItemDetailsWidget::seriesGraphPanelActivated, this, [this]() {
    m_seriesGraphLoader->cancel();
    if (m_seriesGraphDialog) {
      m_seriesGraphDialog->close();
    }
  });
  connect(m_detailsWidget, &ItemDetailsWidget::recommendationsClicked, this,
          &WatchlistWidget::openRecommendations);
  connect(m_detailsWidget, &ItemDetailsWidget::relatedClicked, this,
          &WatchlistWidget::openRelatedTitles);
  connect(m_detailsWidget, &ItemDetailsWidget::playHistoryPathClicked, this,
          &WatchlistWidget::playHistoryPath);
  connect(m_detailsWidget, &ItemDetailsWidget::playNextEpisodeRequested, this,
          &WatchlistWidget::playNextEpisode);
  connect(m_detailsWidget, &ItemDetailsWidget::streamAssignmentsRequested, this,
          &WatchlistWidget::streamAssignmentsRequested);
  connect(m_detailsWidget, &ItemDetailsWidget::streamAssignmentPlayRequested, this,
          &WatchlistWidget::streamAssignmentPlayRequested);
  connect(m_detailsWidget, &ItemDetailsWidget::revealHistoryPathRequested, this,
          [this](const QString &path) { openMediaTreeAt(path, path); });

  connect(m_detailsWidget, &ItemDetailsWidget::posterClicked, this, [this]() {
    const MediaItem *s = detailsItem();
    if (s) {
      QPixmap pm = m_catalogue->cachedPoster(s->id);
      if (!pm.isNull()) {
        CommonUi::PreviewDialog::showPreview(pm, m_catalogue->cacheFilePath(s->id), this);
      }
    }
  });

  m_synopsisHover = new CommonUi::HoverActionController(this);
  m_synopsisHover->setDelayMs(500);
  m_synopsisHover->setCallback([this](const QPoint &pos) {
    if (m_detailsWidget && m_detailsWidget->posterLabel() &&
        m_detailsWidget->posterLabel()->isVisible()) {
      const QString tip = m_detailsWidget->posterLabel()->toolTip();
      if (!tip.isEmpty()) {
        showSynopsisPopover(tip, pos);
      }
    }
  });

  connect(m_detailsWidget, &ItemDetailsWidget::synopsisHovered, this,
          [this]() { m_synopsisHover->start(QCursor::pos()); });
  connect(m_detailsWidget, &ItemDetailsWidget::synopsisHoverLeft, this,
          [this]() { hideSynopsisPopover(); });

  m_masterDetail->setDetailWidget(m_detailsWidget);
  m_masterDetail->setInitialSplitterSizes({470, 650});
  if (QSplitter *splitter = m_masterDetail->splitter()) {
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
  }
  m_masterDetail->enableStatePersistence(QStringLiteral("mymedia"),
                                         QStringLiteral("watchlist_split_v2"));
}

void WatchlistWidget::setupLatestWatchedPane(QVBoxLayout *rootLayout) {
  auto *latestPane = new QWidget(this);
  latestPane->setMinimumWidth(0);
  auto *paneLayout = new QVBoxLayout(latestPane);
  paneLayout->setContentsMargins(0, 0, 0, 0);
  paneLayout->setSpacing(0);

  // The related list sits below the latest watched one, but a show with many
  // released relations needs more than an even split: the boundary is a
  // splitter, and either side collapses.
  m_relatedItemsSplitter = new CommonUi::GripSplitter(Qt::Vertical, latestPane);
  m_relatedItemsSplitter->setObjectName(QStringLiteral("watchlistRelatedSplitter"));
  m_relatedItemsSplitter->setChildrenCollapsible(true);

  auto *latestSection = new QWidget();
  latestSection->setMinimumHeight(0);
  auto *latestLayout = new QVBoxLayout(latestSection);
  latestLayout->setContentsMargins(0, 0, 0, 0);
  latestLayout->setSpacing(4);

  const auto stylePanelHeader = [](QLabel *label) {
    CommonUi::setStyleVariant(label, CommonUi::StyleVariant::Muted);
    QFont font = label->font();
    font.setPointSize(9);
    font.setBold(true);
    label->setFont(font);
  };

  m_latestWatchedHeader = new QLabel(QStringLiteral("Latest watched shows:"), latestSection);
  m_latestWatchedHeader->setObjectName(QStringLiteral("watchlistLatestWatchedHeader"));
  stylePanelHeader(m_latestWatchedHeader);
  latestLayout->addWidget(m_latestWatchedHeader);

  m_latestWatchedModel = new LatestWatchedModel(m_model, this);
  m_latestWatchedDelegate = new WatchlistDelegate(m_catalogue, this);
  m_latestWatchedDelegate->setSearchHighlighter(m_highlighter);
  m_latestWatchedDelegate->setShowNotes(false);
  m_latestWatchedDelegate->setShowOpenButton(false);
  m_latestWatchedDelegate->setShowPosterAction(false);
  m_latestWatchedDelegate->setHoverCursorForPlayableCards(true);
  m_latestWatchedDelegate->setDimUpToDate(true);
  m_latestWatchedView = new QListView(latestSection);
  m_latestWatchedView->setObjectName(QStringLiteral("watchlistLatestWatched"));
  m_latestWatchedView->setUniformItemSizes(true);
  m_latestWatchedView->setLayoutMode(QListView::SinglePass);
  m_latestWatchedView->setSelectionMode(QAbstractItemView::NoSelection);
  // Without ClickFocus a launched player leaves focus in the middle list.
  m_latestWatchedView->setFocusPolicy(Qt::ClickFocus);
  m_latestWatchedView->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_latestWatchedView->setMouseTracking(true);
  m_latestWatchedView->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_latestWatchedView, &QListView::customContextMenuRequested, this,
          [this](const QPoint &pos) { showContextMenu(m_latestWatchedView, pos, false); });
  m_latestWatchedView->setModel(m_latestWatchedModel);
  m_latestWatchedView->setItemDelegate(m_latestWatchedDelegate);
  m_highlighter->attachView(m_latestWatchedView);
  m_latestWatchedView->viewport()->installEventFilter(this);
  latestLayout->addWidget(m_latestWatchedView, 1);

  connect(m_latestWatchedView, &QListView::clicked, this,
          &WatchlistWidget::showLatestWatchedDetails);
  // A double click plays the card; handled in eventFilter so the single-click
  // handler can release the middle list's row first.
  connect(m_latestWatchedModel, &QAbstractItemModel::rowsInserted, this,
          [this]() { requestLatestWatchedThumbnails(); });
  connect(m_latestWatchedModel, &QAbstractItemModel::modelReset, this,
          [this]() { requestLatestWatchedThumbnails(); });
  connect(m_latestWatchedModel, &QAbstractItemModel::layoutChanged, this,
          [this]() { requestLatestWatchedThumbnails(); });
  connect(m_latestWatchedView->verticalScrollBar(), &QScrollBar::valueChanged, this,
          [this](int) { requestLatestWatchedThumbnails(); });

  auto *relatedSection = new QWidget();
  relatedSection->setMinimumHeight(0);
  auto *relatedLayout = new QVBoxLayout(relatedSection);
  relatedLayout->setContentsMargins(0, 0, 0, 0);
  relatedLayout->setSpacing(4);

  m_relatedItemsModeGroup = new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, relatedSection);
  m_relatedItemsModeGroup->setObjectName(QStringLiteral("watchlistRelatedItemsMode"));
  m_relatedItemsRelatedButton =
      m_relatedItemsModeGroup->addButton(QStringLiteral("Related (0)"), 0);
  m_relatedItemsRelatedButton->setObjectName(QStringLiteral("watchlistRelatedItemsRelated"));
  m_relatedItemsRelatedButton->setToolTip(QStringLiteral("Released related titles"));
  m_relatedItemsPremieresButton =
      m_relatedItemsModeGroup->addButton(QStringLiteral("Premieres (0)"), 1);
  m_relatedItemsPremieresButton->setObjectName(
      QStringLiteral("watchlistRelatedItemsPremieres"));
  m_relatedItemsPremieresButton->setToolTip(
      QStringLiteral("Upcoming and recently aired premieres"));
  m_relatedItemsModeGroup->setCheckedId(1);
  relatedLayout->addWidget(m_relatedItemsModeGroup, 0, Qt::AlignLeft);

  m_relatedItemsModel = m_relatedPanelController->itemsModel();
  const auto updateCounts = [this]() {
    if (!m_relatedPanelController) {
      return;
    }
    m_relatedItemsRelatedButton->setText(m_relatedPanelController->relatedTabLabel());
    m_relatedItemsPremieresButton->setText(m_relatedPanelController->premieresTabLabel());
  };
  connect(m_relatedItemsModel, &RelatedItemsModel::countsChanged, this, updateCounts);
  connect(m_relatedItemsModeGroup, &CommonUi::ButtonGroup::buttonClicked, this,
          [this](int id) {
            if (!m_relatedPanelController) {
              return;
            }
            m_relatedPanelController->setMode(id == 1 ? RelatedItemsModel::Premieres
                                                      : RelatedItemsModel::Related);
            requestRelatedItemThumbnails();
          });
  updateCounts();
  m_relatedItemsDelegate = new RelatedItemsDelegate(m_catalogue, this);
  m_relatedItemsView = new QListView(relatedSection);
  m_relatedItemsView->setObjectName(QStringLiteral("watchlistRelatedItems"));
  m_relatedItemsView->setUniformItemSizes(true);
  m_relatedItemsView->setLayoutMode(QListView::SinglePass);
  // A row must not move the details pane off the main selection.
  m_relatedItemsView->setSelectionMode(QAbstractItemView::NoSelection);
  m_relatedItemsView->setFocusPolicy(Qt::ClickFocus);
  m_relatedItemsView->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_relatedItemsView->setMouseTracking(true);
  m_relatedItemsView->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_relatedItemsView, &QListView::customContextMenuRequested, this,
          &WatchlistWidget::showRelatedItemsContextMenu);
  m_relatedItemsView->setModel(m_relatedItemsModel);
  m_relatedItemsView->setItemDelegate(m_relatedItemsDelegate);
  m_relatedItemsView->viewport()->installEventFilter(this);
  relatedLayout->addWidget(m_relatedItemsView, 1);

  connect(m_relatedItemsView, &QListView::clicked, this, [this](const QModelIndex &index) {
    if (!m_relatedPanelController || !index.isValid()) {
      return;
    }
    const QString targetId = m_relatedPanelController->targetIdAt(index.row());
    if (!targetId.isEmpty()) {
      selectAndRevealItem(targetId);
    }
  });
  connect(m_relatedItemsModel, &QAbstractItemModel::modelReset, this,
          [this]() { requestRelatedItemThumbnails(); });
  connect(m_relatedItemsModel, &QAbstractItemModel::rowsRemoved, this,
          [this]() { requestRelatedItemThumbnails(); });
  connect(m_relatedItemsView->verticalScrollBar(), &QScrollBar::valueChanged, this,
          [this](int) { requestRelatedItemThumbnails(); });

  m_relatedItemsSplitter->addWidget(latestSection);
  m_relatedItemsSplitter->addWidget(relatedSection);
  m_relatedItemsSplitter->setStretchFactor(0, 1);
  m_relatedItemsSplitter->setStretchFactor(1, 1);
  m_relatedItemsSplitter->setSizes({300, 300});
  paneLayout->addWidget(m_relatedItemsSplitter, 1);

  m_latestWatchedSplitter = new CommonUi::GripSplitter(Qt::Horizontal, this);
  m_latestWatchedSplitter->setObjectName(QStringLiteral("watchlistLatestSplitter"));
  m_latestWatchedSplitter->setChildrenCollapsible(true);
  m_latestWatchedSplitter->addWidget(latestPane);
  m_latestWatchedSplitter->addWidget(m_leftPane);
  m_latestWatchedSplitter->setStretchFactor(0, 0);
  m_latestWatchedSplitter->setStretchFactor(1, 1);
  m_latestWatchedSplitter->setSizes({320, 900});
  rootLayout->addWidget(m_latestWatchedSplitter, 1);
}

void WatchlistWidget::showRelatedItemsContextMenu(const QPoint &pos) {
  if (!m_relatedItemsView || !m_relatedItemsModel ||
      m_relatedItemsModel->mode() != RelatedItemsModel::Related) {
    return;
  }
  const QModelIndex index = m_relatedItemsView->indexAt(pos);
  if (!index.isValid()) {
    return;
  }
  const RelatedItem *related = m_relatedItemsModel->itemAt(index.row());
  if (!related || related->id.isEmpty()) {
    return;
  }
  const RelatedItem item = *related;

  QMenu menu(this);
  QAction *openImdb = menu.addAction(CommonUi::Icons::web(), QStringLiteral("Open in IMDb"));
  connect(openImdb, &QAction::triggered, this, [id = item.id]() {
    CommonUi::openUrlInBrowser(MediaItem::providerUrlForId(id));
  });

  QAction *addToWatchlist =
      menu.addAction(CommonUi::Icons::themeIcon({QStringLiteral("list-add")}),
                     QStringLiteral("Add to watchlist"));
  connect(addToWatchlist, &QAction::triggered, this, [this, item]() {
    // What the row's click used to do: reveal the tracked title, or add the
    // relation through the add dialog.
    const MediaItem *tracked = m_model->showById(item.id);
    if (tracked && !tracked->isDeleted && !m_model->isSessionDeleted(tracked->id)) {
      selectAndRevealItem(item.id);
      return;
    }
    showAddDialog(item.title, item.id, item.type);
  });

  QAction *ignore =
      menu.addAction(CommonUi::Icons::themeIcon({QStringLiteral("edit-delete")}),
                     QStringLiteral("Ignore"));
  connect(ignore, &QAction::triggered, this, [this, id = item.id]() {
    if (m_relatedPanelController) {
      m_relatedPanelController->hideRelatedItem(id);
    }
  });

  menu.exec(m_relatedItemsView->viewport()->mapToGlobal(pos));
}

void WatchlistWidget::setupTransactions(QVBoxLayout *rootLayout) {
  m_toastContainer = new QWidget(this);
  m_toastLayout = new QVBoxLayout(m_toastContainer);
  m_toastLayout->setContentsMargins(0, 0, 0, 0);
  m_toastLayout->setSpacing(4);
  rootLayout->addWidget(m_toastContainer);

  m_deleter = new CommonUi::DeletableItemController(
      [this](const QString &id, std::function<void(CommonUi::MutationStatus)> done) {
        m_actions->deleteShow(id, [done = std::move(done)](MutationOutcome outcome) {
          done(outcome == MutationOutcome::Applied   ? CommonUi::MutationStatus::Applied
               : outcome == MutationOutcome::Offline ? CommonUi::MutationStatus::DeferredOffline
                                                     : CommonUi::MutationStatus::Rejected);
        });
      },
      [this](const QString &id, std::function<void(CommonUi::MutationStatus)> done) {
        m_actions->restoreShow(id, [done = std::move(done)](MutationOutcome outcome) {
          done(outcome == MutationOutcome::Applied   ? CommonUi::MutationStatus::Applied
               : outcome == MutationOutcome::Offline ? CommonUi::MutationStatus::DeferredOffline
                                                     : CommonUi::MutationStatus::Rejected);
        });
      },
      [this](const QString &id) {
        const MediaItem *item = m_model->showById(id);
        return item ? item->title : id;
      },
      m_toastContainer, m_toastLayout, {}, this);

  connect(m_deleter, &CommonUi::DeletableItemController::restoreRequested, this,
          [this](const QString &id) {
            // The toast's Undo does not go through requestRestore(), so the row
            // leaves the transient trash here, before the server answers.
            m_model->clearSessionDeleted(id);
            applyFilter(id);
          });

  connect(m_deleter, &CommonUi::DeletableItemController::deleteFinished, this,
          [this](const QString &id, CommonUi::MutationStatus status) {
            const MediaItem *item = m_model->showById(id);
            const QString title = item ? item->title : id;
            switch (status) {
            case CommonUi::MutationStatus::DeferredOffline:
              m_statusController->showWarning(
                  QStringLiteral("Server unreachable: %1 is marked deleted locally.").arg(title));
              break;
            case CommonUi::MutationStatus::Rejected:
              m_statusController->showWarning(
                  QStringLiteral("The server refused the delete for %1; it is marked "
                                 "deleted locally.")
                      .arg(title));
              break;
            case CommonUi::MutationStatus::Applied:
              break;
            }
          });

  connect(m_deleter, &CommonUi::DeletableItemController::restoreFinished, this,
          [this](const QString &id, CommonUi::MutationStatus status) {
            m_model->clearSessionDeleted(id);
            applyFilter(id);
            const MediaItem *item = m_model->showById(id);
            const QString title = item ? item->title : id;
            switch (status) {
            case CommonUi::MutationStatus::Applied:
              m_statusController->showSuccess(QStringLiteral("Restored %1.").arg(title));
              break;
            case CommonUi::MutationStatus::DeferredOffline:
              m_statusController->showWarning(
                  QStringLiteral("Restored %1 locally; the server was unreachable.").arg(title));
              break;
            case CommonUi::MutationStatus::Rejected:
              m_statusController->showWarning(
                  QStringLiteral("The server refused the restore of %1; it is restored "
                                 "locally.")
                      .arg(title));
              // Re-read the server instead of trusting the local restore.
              m_actions->refreshShows();
              break;
            }
          });

  // The left and right groups stay pinned to opposite ends of the footer.
  auto *statusPanel = new CommonUi::FooterPanel(m_toastContainer);
  m_statusRow = statusPanel;
  m_statusRow->setObjectName(QStringLiteral("watchlistStatusRow"));
  auto *statusLeftLayout = statusPanel->leftLayout();
  auto *statusRightLayout = statusPanel->rightLayout();
  const QMargins panelMargins = statusPanel->layout()->contentsMargins();
  const int panelControlHeight = statusPanel->minimumHeight() - panelMargins.top() -
                                 panelMargins.bottom();
  m_statusLabel = new QLabel(QString(), m_statusRow);
  m_statusLabel->setObjectName("watchlistStatusText");
  m_statusLabel->hide();
  statusLeftLayout->addWidget(m_statusLabel);

  m_statusDismissButton = new QToolButton(m_statusRow);
  m_statusDismissButton->setObjectName(QStringLiteral("watchlistStatusDismiss"));
  m_statusDismissButton->setAutoRaise(false);
  m_statusDismissButton->setFixedSize(panelControlHeight, panelControlHeight);
  CommonUi::setCompact(m_statusDismissButton);
  CommonUi::setStyleVariant(m_statusDismissButton, CommonUi::StyleVariant::PanelButton);
  m_statusDismissButton->setCursor(Qt::PointingHandCursor);
  m_statusDismissButton->setText(QStringLiteral("✕"));
  CommonUi::setTextStyle(
      m_statusDismissButton,
      {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xxs, true});
  m_statusDismissButton->setToolTip(QStringLiteral("Dismiss message"));
  m_statusDismissButton->hide();
  statusLeftLayout->addWidget(m_statusDismissButton);

  m_statusController =
      new CommonUi::StatusController(m_statusLabel, CommonUi::TextStyles::Caption, this);
  connect(m_statusController, &CommonUi::StatusController::messageShown, this,
          [this](CommonUi::StatusController::Severity severity) {
            const bool important = severity == CommonUi::StatusController::Severity::Warning ||
                                   severity == CommonUi::StatusController::Severity::Error;
            m_statusLabel->setVisible(important);
            m_statusDismissButton->setVisible(important);
            updateStatusRowVisibility();
          });
  connect(m_statusController, &CommonUi::StatusController::reverted, this,
          &WatchlistWidget::hideStatusMessage);
  connect(m_statusDismissButton, &QToolButton::clicked, this,
          [this]() { m_statusController->revert(); });

  m_issueButton = new QToolButton(m_statusRow);
  m_issueButton->setObjectName("watchlistIssueButton");
  m_issueButton->setAutoRaise(false);
  m_issueButton->setFixedSize(panelControlHeight, panelControlHeight);
  CommonUi::setCompact(m_issueButton);
  m_issueButton->setCursor(Qt::PointingHandCursor);
  m_issueButton->setIconSize(QSize(14, 14));
  CommonUi::setStyleVariant(m_issueButton, CommonUi::StyleVariant::PanelButton);
  m_issueButton->setToolTip("Watchlist issues");
  m_issueButton->setAccessibleName("Watchlist issues");
  m_issueButton->setVisible(false);
  connect(m_issueButton, &QToolButton::clicked, this, &WatchlistWidget::showIssuesDialog);

  m_untrackedButton = new CommonUi::SmallButton(m_statusRow);
  m_untrackedButton->setObjectName("watchlistUntrackedButton");
  m_untrackedButton->setCursor(Qt::PointingHandCursor);
  m_untrackedButton->setToolTip("Review untracked media");
  m_untrackedButton->setFixedHeight(panelControlHeight);
  CommonUi::setTextStyle(
      m_untrackedButton,
      {CommonUi::ColorRole::DimText, CommonUi::FontScale::Xxs, false});
  CommonUi::setStyleVariant(m_untrackedButton, CommonUi::StyleVariant::PanelButton);
  m_untrackedButton->hide();
  connect(m_untrackedButton, &QPushButton::clicked, this,
          &WatchlistWidget::openUntrackedMediaDialog);
  statusRightLayout->addWidget(m_untrackedButton);
  statusRightLayout->addWidget(m_issueButton);
  m_statusRow->hide();
  m_toastLayout->addWidget(m_statusRow);
}

void WatchlistWidget::setupShortcuts() {
  auto *newShortcut = new QShortcut(QKeySequence("Ctrl+N"), this);
  connect(newShortcut, &QShortcut::activated, this, &WatchlistWidget::openAddDialog);

  auto *sortShortcut = new QShortcut(QKeySequence("Ctrl+1"), this);
  connect(sortShortcut, &QShortcut::activated, this, [this]() {
    m_sortCombo->setFocus(Qt::ShortcutFocusReason);
    m_sortCombo->showPopup();
  });

  const QPair<const char *, QAbstractButton *> toggleShortcuts[] = {
      {"Ctrl+2", m_showLocalOnlyCheck},
      {"Ctrl+3", m_showAvailableAnywhereCheck},
      {"Ctrl+4", m_lanPanel ? m_lanPanel->connectButton() : nullptr},
  };
  for (const auto &[sequence, check] : toggleShortcuts) {
    auto *shortcut = new QShortcut(QKeySequence(QLatin1String(sequence)), this);
    connect(shortcut, &QShortcut::activated, check, [check]() {
      if (!check->isHidden() && check->isEnabled()) {
        check->toggle();
      }
    });
  }

  auto *backShortcut = new QShortcut(QKeySequence::Back, this);
  connect(backShortcut, &QShortcut::activated, this, &WatchlistWidget::navigateBack);
  auto *forwardShortcut = new QShortcut(QKeySequence::Forward, this);
  connect(forwardShortcut, &QShortcut::activated, this, &WatchlistWidget::navigateForward);

  m_deleteShortcut = new QShortcut(QKeySequence(Qt::Key_Delete), this);
  connect(m_deleteShortcut, &QShortcut::activated, this, [this]() {
    const MediaItem *s = currentItem();
    if (s && !s->isDeleted && !m_model->isSessionDeleted(s->id)) {
      deleteSelected();
    }
  });
}
