#include "watchlist/watchlistwidget.h"
#include "watchlist/itemdetailswidget.h"
#include "watchlist/seriesgraphdialog.h"
#include "core/styles.h"
#include "watchlist/watchlistdelegate.h"

#include <common-qt/inset_panel.h>
#include <common-qt/ui.h>
#include <common-qt/preview_dialog.h>
#include <common-qt/text_popover.h>
#include <common-qt/widgets.h>

#include <QSignalBlocker>
#include <QMargins>
#include <QPainter>
#include <QPixmap>
#include <QToolTip>

#include <algorithm>

#include "watchlist/watchlistwidgetuiinternal.h"

using namespace watchlistui_detail;

namespace {
int filterRowInset() { return CommonUi::scalePx(8); }

QPixmap lanPeerDot(CommonUi::ColorRole role) {
  const int diameter = CommonUi::scalePx(8);
  QPixmap pixmap(diameter, diameter);
  pixmap.fill(Qt::transparent);

  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(Qt::NoPen);
  painter.setBrush(CommonUi::themeColor(role));
  painter.drawEllipse(QRectF(0.5, 0.5, diameter - 1.0, diameter - 1.0));
  return pixmap;
}
}

void WatchlistWidget::setupUi() {
  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 8, 0, 4);
  rootLayout->setSpacing(8);
  setupHeader();
  setupActionButtons();
  setupCategoryBar(rootLayout);
  setupFilterBar();
  setupMasterList();
  setupDetailsPane();
  auto *panelsLayout = new QVBoxLayout();
  panelsLayout->setContentsMargins(0, 0, 0, 0);
  panelsLayout->setSpacing(4);
  setupLatestWatchedPane(panelsLayout);
  setupTransactions(panelsLayout);
  rootLayout->addLayout(panelsLayout, 1);
  setupShortcuts();
}

void WatchlistWidget::setupHeader() {

  m_masterDetail = new CommonUi::MasterDetailView(this);
  m_masterDetail->splitter()->setObjectName(QStringLiteral("watchlistMasterDetailSplitter"));
  m_masterDetail->setSearchRowContentsMargins(QMargins(filterRowInset(), 0, 0, 0));
  m_masterDetail->setSearchPlaceholder("Type to search all watchlist titles…");
  m_masterDetail->setFilterDebounceInterval(80);
  connect(m_masterDetail, &CommonUi::MasterDetailView::filterChanged, this,
          [this](const QString &) { applyFilter(); });

  m_search = m_masterDetail->searchEdit();
  m_search->setObjectName("watchlistSearch");
  m_search->installEventFilter(this);

  auto *searchBar = m_masterDetail->searchBar();
  searchBar->setGrammarPrefixes({QStringLiteral("title:"), QStringLiteral("notes:"),
                                 QStringLiteral("all:"), QStringLiteral("related:")});
  searchBar->setHelpHtml(watchlistSearchHelpHtml());

  m_highlighter = new CommonUi::SearchHighlighter(this);
  m_highlighter->setParser(&watchlistHighlightSet);
  m_highlighter->attach(m_search);

  m_playlistsFilterButton = new QPushButton("Playlists", this);
  m_playlistsFilterButton->setObjectName("watchlistPlaylistsFilter");
  m_playlistsFilterButton->setToolTip("Filter titles by playlist");
  CommonUi::setStyleVariant(m_playlistsFilterButton, CommonUi::StyleVariant::Primary);
  m_playlistsFilterButton->installEventFilter(this);
  connect(m_playlistsFilterButton, &QPushButton::clicked, this,
          &WatchlistWidget::openPlaylistFilterPopup);
  m_masterDetail->addSearchWidget(m_playlistsFilterButton);

  m_tagFilterButton = new QPushButton("Filter tags", this);
  m_tagFilterButton->setObjectName("watchlistTagFilter");
  m_tagFilterButton->setToolTip("Filter titles by tag");
  CommonUi::setStyleVariant(m_tagFilterButton, CommonUi::StyleVariant::Primary);
  m_tagFilterButton->installEventFilter(this);
  connect(m_tagFilterButton, &QPushButton::clicked, this, &WatchlistWidget::openTagFilterPopup);
  m_masterDetail->addSearchWidget(m_tagFilterButton);
}

void WatchlistWidget::setupActionButtons() {
  m_actionGroup = new CommonUi::ButtonGroup(CommonUi::ButtonSize::M, this);
  m_actionGroup->setObjectName("watchlistActions");

  m_importBookmarksBtn = m_actionGroup->addButton("Bookmarks", 0, /*checkable=*/false);
  m_importBookmarksBtn->setObjectName("watchlistImport");
  m_importBookmarksBtn->setIcon(
      CommonUi::Icons::themeIcon({QStringLiteral("bookmarks")}, QStyle::SP_DirLinkIcon));
  m_importBookmarksBtn->setToolTip("Scan configured bookmark folders for unwatched IMDb titles");
  m_importBookmarksBtn->installEventFilter(this);
  connect(m_importBookmarksBtn, &QPushButton::clicked, this,
          &WatchlistWidget::openBookmarkImportDialog);

  m_importKindleBtn = m_actionGroup->addButton("Kindle", 1, /*checkable=*/false);
  m_importKindleBtn->setObjectName("watchlistImportKindle");
  m_importKindleBtn->setToolTip(
      "Import books and their KOReader reading progress from the connected Kindle");
  m_importKindleBtn->installEventFilter(this);
  connect(m_importKindleBtn, &QPushButton::clicked, this, &WatchlistWidget::openKindleImportDialog);

  m_addShowBtn = m_actionGroup->addButton("Add Title", 2, /*checkable=*/false);
  m_addShowBtn->setObjectName("watchlistAdd");
  m_addShowBtn->setToolTip("Add new title to watchlist (Ctrl+N)");
  m_addShowBtn->installEventFilter(this);
  m_addShowBtn->setIcon(CommonUi::Icons::plus());
  connect(m_addShowBtn, &QPushButton::clicked, this, &WatchlistWidget::openAddDialog);

  m_syncAllBtn = m_actionGroup->addButton("Refresh data", 3, /*checkable=*/false);
  m_syncAllBtn->setObjectName("watchlistSync");
  m_syncAllBtn->setIcon(
      CommonUi::Icons::refresh());
  m_syncAllBtn->installEventFilter(this);
  m_syncAllBtn->setToolTip("Refresh TVmaze data and every anime's AniList watch order");
  connect(m_syncAllBtn, &QPushButton::clicked, this, &WatchlistWidget::openTvmazeSyncDialog);

  auto *maintenance = m_actionGroup->addButton(
      new MenuChevronButton(tr("Daemon actions"), this), 4, /*checkable=*/false);
  maintenance->setObjectName(QStringLiteral("watchlistMaintenance"));
  auto *menu = new QMenu(maintenance);
  const auto addIntent = [this, menu](const QString &label, const QString &intent) {
    connect(menu->addAction(label), &QAction::triggered, this, [this, intent]() {
      QPointer<WatchlistWidget> self(this);
      m_client->runMaintenance(intent, [self](bool ok, const ApiErrorInfo &error) {
        if (!self || !self->m_statusController) {
          return;
        }
        if (ok) {
          self->m_statusController->showSuccess(self->tr("Daemon action queued."));
        } else {
          self->m_statusController->showWarning(error.message);
        }
      });
    });
  };
  addIntent(tr("Force calendar sync"), QStringLiteral("calendar"));
  addIntent(tr("Force TVMaze check"), QStringLiteral("tvmaze"));
  addIntent(tr("Force anime watch-order check"), QStringLiteral("anime"));
  addIntent(tr("Generate snapshot"), QStringLiteral("snapshot"));
  addIntent(tr("Force watch history export"), QStringLiteral("history"));
  addIntent(tr("Refetch related media items"), QStringLiteral("related"));
  maintenance->setMenu(menu);

  m_masterDetail->addSearchWidget(m_actionGroup);
}

void WatchlistWidget::setupCategoryBar(QVBoxLayout *rootLayout) {
  m_categoryBar = new CommonUi::FilterPillBar(this);

  // `label` becomes a button text, so a literal ampersand is doubled: a single
  // `&` is the mnemonic marker and would be swallowed.
  struct CategoryPill {
    const char *label;
    int id;
    const char *tooltip;
  };
  const CategoryPill pills[] = {
      {"All", 0, "Show every medium"},
      {"Video", 1, "Movies and TV shows"},
      {"Books && Manga", 2, "Books, manga and light novels"},
      {"Games", 3, "Video games"},
  };
  for (const CategoryPill &pill : pills) {
    QIcon pillIcon;
    switch (pill.id) {
    case 1:
      pillIcon = CommonUi::Icons::video();
      break;
    case 2:
      pillIcon = CommonUi::Icons::book();
      break;
    case 3:
      pillIcon = CommonUi::Icons::game();
      break;
    default:
      break;
    }
    QPushButton *button = m_categoryBar->addPill(pill.id, QString::fromUtf8(pill.label), pillIcon,
                                                 QString::fromUtf8(pill.tooltip));
    button->setObjectName(QStringLiteral("watchlistCategoryPill%1").arg(pill.id));
  }
  m_categoryBar->setCheckedId(1);
  m_model->setCategoryFilter(1);

  m_rulesBtn = new CommonUi::SmallButton("Rules", this);
  m_rulesBtn->setObjectName("watchlistRulesBtn");
  m_rulesBtn->setToolTip("Configure custom ordering, priority tiers and badge display rules");
  connect(m_rulesBtn, &QPushButton::clicked, this, &WatchlistWidget::openRuleBuilder);
  m_categoryBar->addTrailingWidget(m_rulesBtn);

  m_reviewPostersBtn = new CommonUi::SmallButton("Review book imports", this);
  m_reviewPostersBtn->setObjectName("watchlistReviewPosters");
  m_reviewPostersBtn->setToolTip("Books imported without a certain OpenLibrary cover");
  connect(m_reviewPostersBtn, &QPushButton::clicked, this, &WatchlistWidget::openPosterReview);
  m_categoryBar->addTrailingWidget(m_reviewPostersBtn);

  m_mediaIssuesBtn = new CommonUi::SmallButton(this);
  m_mediaIssuesBtn->setObjectName("watchlistMediaIssuesBtn");
  m_mediaIssuesBtn->setToolTip("View background media check issues from the daemon");
  CommonUi::setStyleVariant(m_mediaIssuesBtn, CommonUi::StyleVariant::Error);
  m_mediaIssuesBtn->hide();
  connect(m_mediaIssuesBtn, &QPushButton::clicked, this, &WatchlistWidget::openMediaIssuesDialog);
  m_categoryBar->addTrailingWidget(m_mediaIssuesBtn);

  m_exportTitlesBtn = new CommonUi::SmallButton("Export titles", this);
  m_exportTitlesBtn->setObjectName("watchlistExportTitles");
  m_exportTitlesBtn->setToolTip("Copy all titles in the filtered list");
  connect(m_exportTitlesBtn, &QPushButton::clicked, this, &WatchlistWidget::exportFilteredTitles);
  m_categoryBar->addTrailingWidget(m_exportTitlesBtn);
  refreshReviewPostersButton();

  connect(m_categoryBar, &CommonUi::FilterPillBar::selectionChanged, this, [this](int id) {
    m_model->setCategoryFilter(id);
    applyFilter();
    refreshLatestPanel();
    updateDetails();
  });
  rootLayout->addWidget(m_categoryBar);
}

void WatchlistWidget::setupFilterBar() {
  m_filterBar = new QHBoxLayout();
  m_filterBar->setContentsMargins(filterRowInset(), 0, 0, 0);
  m_filterBar->setSpacing(12);

  const auto makeFilterCheck = [this](const QString &label, const char *objectName,
                                      const QString &tooltip) {
    auto *check = new QCheckBox(label, this);
    check->setObjectName(QLatin1String(objectName));
    check->setChecked(false);
    check->setToolTip(tooltip);
    check->installEventFilter(this);
    m_filterBar->addWidget(check);
    return check;
  };
  auto setExclusiveToggle = [this](QCheckBox *active, void (WatchlistModel::*setter)(bool),
                                   std::initializer_list<QCheckBox **> group) {
    QList<QCheckBox **> peers(group);
    return [this, active, setter, peers](bool checked) {
      if (checked) {
        for (QCheckBox **peer : peers) {
          if (*peer && *peer != active && (*peer)->isChecked()) {
            (*peer)->setChecked(false);
          }
        }
      }
      (m_model->*setter)(checked);
      applyFilter();
    };
  };

  auto *sortLabel = new QLabel(QStringLiteral("Sort:"), this);
  sortLabel->setObjectName(QStringLiteral("watchlistSortLabel"));
  m_filterBar->addWidget(sortLabel);
  m_sortCombo = new QComboBox(this);
  m_sortCombo->setObjectName(QStringLiteral("watchlistSort"));
  m_sortCombo->addItem(QStringLiteral("Priority rules"), QStringLiteral("priority"));
  m_sortCombo->addItem(QStringLiteral("Modified date"), QStringLiteral("modified"));
  m_sortCombo->addItem(QStringLiteral("Added date"), QStringLiteral("added"));
  m_sortCombo->setToolTip(QStringLiteral("Choose how watchlist titles are ordered (Ctrl+1)"));
  m_sortCombo->installEventFilter(this);
  m_filterBar->addWidget(m_sortCombo);
  connect(m_sortCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
    const QString sort = m_sortCombo->itemData(index).toString();
    m_model->setSortByAddedDate(false);
    m_model->setSortByModifiedDate(false);
    if (sort == QLatin1String("added")) {
      m_model->setSortByAddedDate(true);
    } else if (sort == QLatin1String("modified")) {
      m_model->setSortByModifiedDate(true);
    }
    applyFilter();
    if (m_listView && m_model->rowCount() > 0) {
      const QModelIndex firstResult = m_model->index(0, 0);
      m_listView->setCurrentIndex(firstResult);
      m_listView->scrollTo(firstResult, QAbstractItemView::PositionAtTop);
    }
  });

  m_showLocalOnlyCheck = makeFilterCheck(
      QStringLiteral("Show locally available only"), "watchlistShowLocalOnly",
      QStringLiteral("Filter to titles with locally available media folders (Ctrl+2)"));
  m_showAvailableAnywhereCheck = makeFilterCheck(
      QStringLiteral("Show available anywhere"), "watchlistShowAvailableAnywhere",
      QStringLiteral("Filter to titles available locally on any machine (Ctrl+3)"));
  const auto availGroup = {&m_showLocalOnlyCheck, &m_showAvailableAnywhereCheck};
  connect(m_showLocalOnlyCheck, &QCheckBox::toggled, this,
          setExclusiveToggle(m_showLocalOnlyCheck, &WatchlistModel::setShowLocalOnly, availGroup));
  connect(m_showAvailableAnywhereCheck, &QCheckBox::toggled, this,
          setExclusiveToggle(m_showAvailableAnywhereCheck,
                             &WatchlistModel::setShowAvailableAnywhere, availGroup));

  m_lanPanel = new CommonUi::InsetPanel(this);
  m_lanPanel->setObjectName(QStringLiteral("watchlistLanPanel"));
  auto *lanLayout = m_lanPanel->contentLayout();

  m_lanDotLabel = new QLabel(m_lanPanel);
  m_lanDotLabel->setObjectName(QStringLiteral("watchlistLanDot"));
  m_lanDotLabel->setAlignment(Qt::AlignCenter);
  m_lanDotLabel->setFixedSize(CommonUi::scalePx(10), CommonUi::scalePx(10));
  m_lanDotLabel->setPixmap(lanPeerDot(CommonUi::ColorRole::ErrorText));
  lanLayout->addWidget(m_lanDotLabel, 0, Qt::AlignVCenter);

  m_lanCountLabel = new QLabel(QStringLiteral("No peers"), m_lanPanel);
  m_lanCountLabel->setObjectName(QStringLiteral("watchlistLanCount"));
  m_lanCountLabel->setAlignment(Qt::AlignVCenter);
  CommonUi::setTextStyle(m_lanCountLabel,
                         {CommonUi::ColorRole::DimText, CommonUi::FontScale::Xxs, true});
  lanLayout->addWidget(m_lanCountLabel, 0, Qt::AlignVCenter);

  m_lanConnectDivider = m_lanPanel->addDivider();
  m_lanConnectDivider->setObjectName(QStringLiteral("watchlistLanConnectDivider"));
  m_lanConnectDivider->hide();

  m_lanConnectButton = new CommonUi::SmallButton(QStringLiteral("Connect"), m_lanPanel);
  m_lanConnectButton->setObjectName(QStringLiteral("watchlistLanConnect"));
  m_lanConnectButton->setCheckable(true);
  m_lanConnectButton->setFixedHeight(
      m_lanPanel->minimumHeight() - lanLayout->contentsMargins().top()
          - lanLayout->contentsMargins().bottom());
  CommonUi::setTextStyle(
      m_lanConnectButton, {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xxs, true});
  m_lanConnectButton->setToolTip(
      QStringLiteral("Ask discovered peers to serve their available media read-only"));
  CommonUi::setStyleVariant(m_lanConnectButton, CommonUi::StyleVariant::PanelButton);
  m_lanConnectButton->hide();
  lanLayout->addWidget(m_lanConnectButton, 0, Qt::AlignVCenter);

  m_lanPopover = new CommonUi::TextPopover(this);
  m_lanPopover->setObjectName(QStringLiteral("watchlistLanPopover"));
  m_lanPanel->installEventFilter(this);
  m_lanDotLabel->installEventFilter(this);
  m_lanCountLabel->installEventFilter(this);
  m_lanConnectDivider->installEventFilter(this);
  m_lanConnectButton->installEventFilter(this);

  connect(m_lanConnectButton, &QPushButton::toggled, this, [this](bool checked) {
    CommonUi::setStyleVariant(m_lanConnectButton,
                              checked ? CommonUi::StyleVariant::Accent
                                      : CommonUi::StyleVariant::PanelButton);
    if (!m_client) {
      return;
    }
    m_lanConnecting = true;
    m_lanConnectFailed = false;
    m_lanConnectButton->setEnabled(false);
    m_model->setLanPeerState(m_cachedLanPeers, false);
    QPointer<WatchlistWidget> self(this);
    m_client->setLANServing(checked, [self, checked](bool succeeded) {
      if (!self) {
        return;
      }
      self->m_lanConnecting = false;
      self->m_lanConnectFailed = checked && !succeeded;
      self->m_model->setLanPeerState(self->m_cachedLanPeers, self->m_lanConnectFailed);
      if (!succeeded && self->m_lanConnectButton) {
        const QSignalBlocker blocker(self->m_lanConnectButton);
        self->m_lanConnectButton->setChecked(!checked);
        CommonUi::setStyleVariant(self->m_lanConnectButton,
                                  !checked ? CommonUi::StyleVariant::Accent
                                           : CommonUi::StyleVariant::PanelButton);
      }
      if (self->m_lanConnectButton) {
        self->m_lanConnectButton->setEnabled(true);
      }
      self->refreshLANPeers();
    });
  });

  m_filterBar->addWidget(m_lanPanel);

  m_filterBar->addStretch(1);
}

void WatchlistWidget::updateLanPeerUi(const QList<WatchlistLANPeer> &peers) {
  m_cachedLanPeers = peers;

  if (m_lanConnectButton && !m_lanConnecting) {
    const bool anyServing = std::any_of(peers.cbegin(), peers.cend(),
                                        [](const WatchlistLANPeer &peer) {
                                          return peer.serving;
                                        });
    const QSignalBlocker blocker(m_lanConnectButton);
    m_lanConnectButton->setChecked(anyServing);
    CommonUi::setStyleVariant(m_lanConnectButton,
                              anyServing ? CommonUi::StyleVariant::Accent
                                         : CommonUi::StyleVariant::PanelButton);
  }
  if (m_lanConnectDivider && m_lanConnectButton) {
    m_lanConnectDivider->setVisible(!peers.isEmpty());
    m_lanConnectButton->setVisible(!peers.isEmpty());
  }
  if (m_lanDotLabel && m_lanCountLabel) {
    const bool hasPeers = !peers.isEmpty();
    m_lanDotLabel->setPixmap(lanPeerDot(hasPeers ? CommonUi::ColorRole::SuccessText
                                                 : CommonUi::ColorRole::ErrorText));
    m_lanCountLabel->setText(hasPeers ? (peers.size() == 1 ? QStringLiteral("1 peer")
                                                            : QStringLiteral("%1 peers").arg(peers.size()))
                                      : QStringLiteral("No peers"));
    CommonUi::setTextStyle(m_lanCountLabel,
                           {hasPeers ? CommonUi::ColorRole::SecondaryText
                                     : CommonUi::ColorRole::DimText,
                            CommonUi::FontScale::Xxs, true});
  }
  m_model->setLanPeerState(peers, m_lanConnectFailed);
}
