#include "media/mpvbrowserwidget.h"
#include "watchlist/watchlistclient.h"
#include "media/historydelegate.h"
#include "core/styles.h"
#include "media/historyloader.h"
#include "media/historymodel.h"
#include <common-qt/ui.h>
#include "media_prelude.h"
#include "media/streamassignments.h"
#include "core/watchlistcache.h"
#include "watchlist/watchordermodels.h"
#include <common-qt/async_task.h>
#include <common-qt/thumbnail_manager.h>

#include <common-qt/widgets.h>

#include <algorithm>

void MpvBrowserWidget::setupUi() {
  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 8, 0, 8);
  rootLayout->setSpacing(6);

  m_header = new CommonUi::SearchFilterHeader(this);
  m_header->setSearchPlaceholder("Search history and media folders (Tab / Left / Right to switch column)…");
  m_header->setFilterDebounceInterval(80);
  m_header->setStatusText("Loading history…");
  CommonUi::setStyleVariant(m_header->statusLabel(), CommonUi::StyleVariant::Muted);
  m_header->searchEdit()->installEventFilter(this);

  m_seeAllFilesCheck = m_header->addOptionCheckbox(
      "See all files in folder", true,
      "Show all files in a folder if the folder name matches the search (Ctrl+1)");
  connect(m_seeAllFilesCheck, &QCheckBox::toggled, this, &MpvBrowserWidget::applyFilter);

  m_excludeMissingCheck = m_header->addOptionCheckbox(
      "Exclude missing", false,
      "Hide missing files from history (Ctrl+2)");
  m_excludeMissingCheck->setObjectName("excludeMissingCheck");
  connect(m_excludeMissingCheck, &QCheckBox::toggled, this, &MpvBrowserWidget::applyFilter);

  rootLayout->addWidget(m_header);

  m_helpLabel = new QLabel(
      QStringLiteral("<span style='color:@accent;'>Click</span>: Toggle folder "
                     "&nbsp;•&nbsp; "
                     "<span style='color:@accent;'>Enter / Double-Click</span>: Play "
                     "&nbsp;•&nbsp; "
                     "<span style='color:@accent;'>Space / Mid-Click</span>: Reveal in "
                     "Dolphin &nbsp;•&nbsp; "
                     "<span style='color:@accent;'>Del</span>: Delete file &nbsp;•&nbsp; "
                     "<span style='color:@accent;'>Tab / ← / →</span>: Switch panel "
                     "&nbsp;•&nbsp; "
                     "<span style='color:@accent;'>Ctrl+1</span>: Toggle all files in folder "
                     "&nbsp;•&nbsp; "
                     "<span style='color:@accent;'>Ctrl+2</span>: Exclude missing "
                     "&nbsp;•&nbsp; "
                     "<span style='color:@accent;'>Ctrl+Alt+C</span>: Copy path &nbsp;•&nbsp; "
                     "<span style='color:@accent;'>Esc</span>: Clear search / Quit"),
      this);
  QString help = m_helpLabel->text();
  help.replace(QStringLiteral("@accent"),
               CommonUi::themeColor(CommonUi::ColorRole::Accent).name());
  m_helpLabel->setText(help);
  CommonUi::setStyleVariant(m_helpLabel, CommonUi::StyleVariant::Hint);
  m_helpLabel->setTextFormat(Qt::RichText);
  rootLayout->addWidget(m_helpLabel);

  connect(m_header->searchEdit(), &CommonUi::SearchLineEdit::filterQueued, this, &MpvBrowserWidget::applyFilter);

  auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal, this);

  auto *historyContainer = new QWidget(this);
  auto *historyLayout = new QVBoxLayout(historyContainer);
  historyLayout->setContentsMargins(0, 0, 4, 0);
  historyLayout->setSpacing(4);

  auto *historyHeaderRow = new QWidget(historyContainer);
  auto *historyHeaderLayout = new QHBoxLayout(historyHeaderRow);
  historyHeaderLayout->setContentsMargins(0, 0, 0, 0);
  historyHeaderLayout->setSpacing(6);

  auto *historyHeader = new QLabel("Recent MPV History", historyHeaderRow);
  CommonUi::setStyleVariant(historyHeader, CommonUi::StyleVariant::Section);
  historyHeaderLayout->addWidget(historyHeader);
  historyHeaderLayout->addStretch(1);

  auto *historySettingsBtn = new QPushButton("Settings", historyHeaderRow);
  historySettingsBtn->setObjectName("historySettingsButton");
  historySettingsBtn->setIcon(CommonUi::Icons::settings());
  historySettingsBtn->setToolTip("Open settings for media history");
  historySettingsBtn->setCursor(Qt::PointingHandCursor);
  connect(historySettingsBtn, &QPushButton::clicked, this,
          &MpvBrowserWidget::openHistorySettingsRequested);
  historyHeaderLayout->addWidget(historySettingsBtn);
  historyLayout->addWidget(historyHeaderRow);

  m_historyView = new QListView(historyContainer);
  m_historyView->setUniformItemSizes(true);
  m_historyView->setLayoutMode(QListView::Batched);
  m_historyView->setBatchSize(150);
  auto *historyDelegate = new HistoryItemDelegate(m_thumbMgr, this);
  m_historyView->setItemDelegate(historyDelegate);
  auto *highlighter = new CommonUi::SearchHighlighter(this);
  highlighter->attach(m_header->searchEdit());
  highlighter->attachView(m_historyView);
  historyDelegate->setSearchHighlighter(highlighter);
  m_historyView->installEventFilter(this);
  m_historyView->viewport()->installEventFilter(this);
  m_historyView->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_historyView, &QListView::customContextMenuRequested, this,
          &MpvBrowserWidget::showHistoryContextMenu);

  m_historyModel = new HistoryModel(this);
  m_historyModel->setIgnoredFolders(m_settingsMgr->ignoredFolders());
  m_historyView->setModel(m_historyModel);

  connect(m_historyView, &QListView::doubleClicked, this, &MpvBrowserWidget::onHistoryActivated);
  connect(m_historyView->selectionModel(), &QItemSelectionModel::currentChanged, this,
          [this](const QModelIndex &current, const QModelIndex &) {
            if (current.isValid()) {
              m_historyView->selectionModel()->select(current, QItemSelectionModel::ClearAndSelect |
                                                                   QItemSelectionModel::Rows);
              m_historyView->viewport()->update();
            }
          });
  historyLayout->addWidget(m_historyView, 1);

  splitter->addWidget(historyContainer);

  auto *mediaContainer = new QWidget(this);
  auto *mediaLayout = new QVBoxLayout(mediaContainer);
  mediaLayout->setContentsMargins(4, 0, 0, 0);
  mediaLayout->setSpacing(4);

  auto *mediaHeader = new QLabel("Marked Media Folders", mediaContainer);
  CommonUi::setStyleVariant(mediaHeader, CommonUi::StyleVariant::Section);
  mediaLayout->addWidget(mediaHeader);

  m_mediaTree = new MediaTreeWidget(m_thumbMgr, mediaContainer);
  m_mediaTree->setObjectName("mediaHistoryTree");
  m_mediaTree->setSearchHighlighter(highlighter);
  highlighter->attachView(m_mediaTree->treeView());
  m_mediaTree->treeView()->installEventFilter(this);
  m_mediaTree->treeView()->viewport()->installEventFilter(this);
  connect(m_mediaTree, &MediaTreeWidget::mediaActivated, this, &MpvBrowserWidget::launchMpv);
  connect(m_historyView->selectionModel(), &QItemSelectionModel::currentChanged, this,
          [this](const QModelIndex &current, const QModelIndex &) { focusMediaTreeAt(current); });
  mediaLayout->addWidget(m_mediaTree, 1);

  splitter->addWidget(mediaContainer);
  splitter->setSizes({480, 940});

  rootLayout->addWidget(splitter, 1);

  m_panelFocus = new CommonUi::PanelFocusController(this);
  m_panelFocus->addSearchSource(m_header->searchEdit());
  m_panelFocus->addPanel(m_historyView);
  m_panelFocus->addPanel(m_mediaTree->treeView(), /*activateOnEnter=*/false);
  m_panelFocus->setTypeTarget(m_header->searchEdit());
  connect(m_panelFocus, &CommonUi::PanelFocusController::searchSubmitted, this, [this]() {
    if (m_header->searchEdit()->flushFilter()) {
      applyFilter();
    }
    onHistoryActivated(m_historyView->currentIndex());
  });
  connect(m_panelFocus, &CommonUi::PanelFocusController::panelActivated, this,
          [this](QAbstractItemView *view) {
            if (view == m_historyView) {
              onHistoryActivated(m_historyView->currentIndex());
            }
          });

  auto *seeAllShortcut = new QShortcut(QKeySequence("Ctrl+1"), this);
  connect(seeAllShortcut, &QShortcut::activated, m_seeAllFilesCheck, &QCheckBox::toggle);

  auto *excludeMissingShortcut = new QShortcut(QKeySequence("Ctrl+2"), this);
  connect(excludeMissingShortcut, &QShortcut::activated, m_excludeMissingCheck, &QCheckBox::toggle);

  auto *copyPathShortcut = new QShortcut(QKeySequence("Ctrl+Alt+C"), this);
  connect(copyPathShortcut, &QShortcut::activated, this, &MpvBrowserWidget::copyFocusedFullPath);
}
