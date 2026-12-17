#include "mainwindow.h"

#include "search_model.h"
#include "search_delegate.h"

#include <common-qt/ui.h>
#include <common-qt/file_preview_pane.h>
#include <common-qt/footer_panel.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>

#include <QHBoxLayout>
#include <QFrame>
#include <QSignalBlocker>
#include <QToolButton>
#include <QTabBar>

namespace {

QString searchHelpHtml() {
  return QString::fromUtf8(R"HTML(
<style>
  body { font-size: @font-sm; }
  h3 { margin: 0 0 6px 0; font-size: @font-base; }
  table { border-spacing: 0 4px; }
  td:first-child { padding-right: 14px; white-space: nowrap; }
  code { font-family: monospace; }
  .hint { color: @muted; }
</style>
<h3>Search syntax</h3>
<table>
  <tr><td><code>report final</code></td><td>paths containing both words</td></tr>
  <tr><td><code>src main.rs</code></td><td>words may appear anywhere in the path</td></tr>
  <tr><td><code>/home doc</code></td><td>word right after a path separator</td></tr>
  <tr><td><code>src/</code></td><td>word right before a path separator</td></tr>
  <tr><td><code>/src/</code></td><td>exact directory component</td></tr>
  <tr><td><code>"holiday photo"</code></td><td>words must be in the file name</td></tr>
  <tr><td><code>type:dir src</code></td><td>folders only (<code>type:f</code> for files)</td></tr>
  <tr><td><code>ext:png</code></td><td>by extension, comma separated: <code>ext:jpg,webp</code></td></tr>
  <tr><td><code>content:TODO</code></td><td>files whose content contains this text</td></tr>
  <tr><td><code>content:invoice ext:png</code></td><td>images that include this text (OCR)</td></tr>
  <tr><td><code>newest screenshots</code></td><td>recently changed files first</td></tr>
</table>
<p class="hint">Ctrl+1 fuzzy · Ctrl+2 case sensitive · Ctrl+3 folders only ·
Ctrl+Space toggle query history · F5 re-run search · Enter open result</p>
)HTML");
}

} // namespace

MainWindow::~MainWindow() {
  if (m_currentSession) {
    es_search_cancel(m_currentSession);
    es_search_free(m_currentSession);
    m_currentSession = nullptr;
  }
}


void MainWindow::setupUi() {
  auto *central = new QWidget(this);
  auto *rootLayout = new QVBoxLayout(central);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  auto *content = new QWidget(central);
  auto *contentLayout = new QVBoxLayout(content);
  contentLayout->setContentsMargins(8, 8, 8, 8);
  contentLayout->setSpacing(6);
  rootLayout->addWidget(content, 1);

  setupSearchRow(contentLayout);
  setupOptionsRow(contentLayout);
  setupResultsSplitter(contentLayout);
  setupWarningNotice(contentLayout);
  setupStatusBar(rootLayout);

  setCentralWidget(central);

  setupBindings();
}

/// The query field, its history timer and the Refresh button.
void MainWindow::setupSearchRow(QVBoxLayout *rootLayout) {
  // Row 1: Search bar + Refresh
  auto *searchRow = new QHBoxLayout();
  searchRow->setSpacing(6);

  m_historyTimer = new QTimer(this);
  m_historyTimer->setSingleShot(true);
  m_historyTimer->setInterval(5000);
  connect(m_historyTimer, &QTimer::timeout, this,
          [this]() { rememberQuery(m_searchEdit->text()); });

  m_searchEdit = new CommonUi::SearchBar(this);
  m_searchEdit->setPlaceholderText(
      QStringLiteral("Search… (space=AND, /prefix, content:pattern, type:file|dir)"));
  m_searchEdit->setDebounceInterval(120);
  m_searchEdit->setGrammarPrefixes({QStringLiteral("content:"), QStringLiteral("contents:"),
                                    QStringLiteral("type:"), QStringLiteral("ext:")});
  m_searchEdit->setHelpHtml(searchHelpHtml());

  // The queries stored in the settings are the suggestions. The popup stays
  // out of the results' way until Ctrl+Space asks for it while the field has
  // focus; once open, typing filters it.
  m_searchEdit->setHistoryCompletionEnabled(true);
  m_searchEdit->setHistoryEntries(queryHistory());

  searchRow->addWidget(m_searchEdit, 1);

  // A plain button, not a SmallButton: the theme gives QPushButton the same
  // 29px height as the search input, so the row reads as one control strip.
  m_refreshBtn = new QPushButton(QStringLiteral("Refresh"), this);
  m_refreshBtn->setFixedHeight(29);
  CommonUi::setStyleVariant(m_refreshBtn, CommonUi::StyleVariant::Accent);
  m_refreshBtn->setToolTip(QStringLiteral("Re-run current search"));
  connect(m_refreshBtn, &QPushButton::clicked, this, &MainWindow::triggerSearch);
  searchRow->addWidget(m_refreshBtn);
  rootLayout->addLayout(searchRow);

}

/// A persistent notice under the results, shown only while the backend reports
/// that the index is not ready or a live scan is still covering some disks.
///
/// It sits below the table rather than between the search field and the rows:
/// the results keep their position when a warning appears or clears, so a click
/// aimed at a row always lands on that row.
void MainWindow::setupWarningNotice(QVBoxLayout *rootLayout) {
  m_warningNotice = new QFrame(this);
  m_warningNotice->setObjectName(QStringLiteral("systemWarningNotice"));
  m_warningNotice->setFrameShape(QFrame::StyledPanel);
  auto *noticeLayout = new QHBoxLayout(m_warningNotice);
  noticeLayout->setContentsMargins(CommonUi::scalePx(8), CommonUi::scalePx(4),
                                   CommonUi::scalePx(8), CommonUi::scalePx(4));

  m_warningBar = new QLabel(m_warningNotice);
  m_warningBar->setObjectName(QStringLiteral("systemWarningBar"));
  m_warningBar->setWordWrap(true);
  CommonUi::setTextStyle(m_warningBar,
                         {CommonUi::ColorRole::TextOnAccent, CommonUi::FontScale::Base, true});
  noticeLayout->addWidget(m_warningBar);
  const auto updateNoticeSurface = [notice = m_warningNotice]() {
    CommonUi::setInstanceColors(notice, CommonUi::themeColor(CommonUi::ColorRole::Warning),
                                CommonUi::themeColor(CommonUi::ColorRole::WarningBorder));
    CommonUi::setInstanceRadius(notice,
                                qMax(0, CommonUi::currentThemeConfig().cornerRadiusPx - 1));
  };
  updateNoticeSurface();
  connect(&CommonUi::themeWatcher(), &CommonUi::ThemeWatcher::themeChanged,
          m_warningNotice, updateNoticeSurface);
  // The notice owns the visibility; its label follows it.
  m_warningNotice->hide();
  rootLayout->addWidget(m_warningNotice);
}

/// Match mode, backend, result limit and the two window-level buttons.
void MainWindow::setupOptionsRow(QVBoxLayout *rootLayout) {
  // Row 2: Search options
  auto *optsRow = new QHBoxLayout();
  optsRow->setSpacing(8);

  m_fuzzyCheck = new QCheckBox(QStringLiteral("Fuzzy"), this);
  m_fuzzyCheck->setToolTip(QStringLiteral("Subsequence fuzzy matching (Ctrl+1)"));
  optsRow->addWidget(m_fuzzyCheck);

  m_caseCheck = new QCheckBox(QStringLiteral("Case sensitive"), this);
  m_caseCheck->setToolTip(QStringLiteral("Case sensitive matching (Ctrl+2)"));
  optsRow->addWidget(m_caseCheck);

  m_foldersOnlyCheck = new QCheckBox(QStringLiteral("Search folders only"), this);
  m_foldersOnlyCheck->setToolTip(QStringLiteral("Filter results to directories only (Ctrl+3)"));
  optsRow->addWidget(m_foldersOnlyCheck);

  m_backendCombo = new QComboBox(this);
  CommonUi::setCompact(m_backendCombo);
  m_backendCombo->addItems({QStringLiteral("Warm index (instant)"),
                            QStringLiteral("Live fd (all files, no exclusions)")});
  m_backendCombo->setItemData(
      0,
      QStringLiteral(
          "Search the RAM index. While it loads, show recent entries from the saved index or scan live."),
      Qt::ToolTipRole);
  m_backendCombo->setItemData(
      1,
      QStringLiteral("Bypass the index and every exclusion rule, scanning the whole filesystem "
                     "with fd. Disks are scanned in parallel, and each disk's results appear "
                     "when its scan finishes. Slow; use only to find unindexed files."),
      Qt::ToolTipRole);
  optsRow->addWidget(m_backendCombo);

  optsRow->addWidget(new QLabel(QStringLiteral("Limit:"), this));
  m_limitEdit = new CommonUi::CompactLineEdit(QStringLiteral("1000"), this);
  m_limitEdit->setFixedWidth(64);
  optsRow->addWidget(m_limitEdit);

  optsRow->addStretch(1);

  m_reindexHddBtn = new CommonUi::SmallButton(QStringLiteral("Rebuild Index"), this);
  m_reindexHddBtn->setToolTip(
      QStringLiteral("Re-crawl home, extra roots and HDD roots into the warm in-RAM index"));
  connect(m_reindexHddBtn, &QPushButton::clicked, this, &MainWindow::reindexHdd);
  optsRow->addWidget(m_reindexHddBtn);

  m_settingsBtn = new CommonUi::SmallButton(QStringLiteral("Settings"), this);
  m_settingsBtn->setIcon(CommonUi::Icons::settings());
  connect(m_settingsBtn, &QPushButton::clicked, this, &MainWindow::openSettings);
  optsRow->addWidget(m_settingsBtn);

  rootLayout->addLayout(optsRow);

}

/// The results table on the left and the file preview on the right.
void MainWindow::setupResultsSplitter(QVBoxLayout *rootLayout) {
  // Row 3: Splitter with Table and Preview
  m_splitter = new CommonUi::PersistedSplitter(Qt::Horizontal, this);

  m_tableView = new QTableView(this);
  m_tableView->setShowGrid(false);
  CommonUi::setTextStyle(m_tableView,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Sm});
  m_tableView->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_tableView->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_tableView->verticalHeader()->setVisible(false);
  // Row height follows the smaller font, so the same window shows more rows.
  m_tableView->verticalHeader()->setDefaultSectionSize(22);
  m_tableView->horizontalHeader()->setHighlightSections(false);
  m_tableView->setContextMenuPolicy(Qt::CustomContextMenu);

  // Drag-out only: results come from the index, so accepting drops back would
  // imply an edit that cannot exist. Copy is the default action because
  // browsers and upload widgets refuse a move.
  m_tableView->setDragEnabled(true);
  m_tableView->setDragDropMode(QAbstractItemView::DragOnly);
  m_tableView->setDefaultDropAction(Qt::CopyAction);

  m_model = new SearchModel(this);
  m_tableView->setModel(m_model);

  m_delegate = new SearchDelegate(this);
  m_tableView->setItemDelegate(m_delegate);

  m_highlighter = new CommonUi::SearchHighlighter(this);
  m_highlighter->setParser([](const QString &query) {
    // content:/type:/ext: constrain the search but match nothing painted in
    // the list; a leading / is the backend's prefix anchor, not text.
    CommonUi::SearchHighlightSet set = CommonUi::SearchHighlighter::parsePlainQuery(query);
    for (int i = set.terms.size() - 1; i >= 0; --i) {
      QString &term = set.terms[i].text;
      if (term.startsWith(QLatin1Char('/'))) {
        term.remove(0, 1);
      }
      const int colon = term.indexOf(QLatin1Char(':'));
      const QString prefix = colon > 0 ? term.left(colon).toCaseFolded() : QString();
      if (prefix == QLatin1String("content") || prefix == QLatin1String("contents") ||
          prefix == QLatin1String("type") || prefix == QLatin1String("ext")) {
        set.terms.removeAt(i);
      } else if (term.isEmpty()) {
        set.terms.removeAt(i);
      }
    }
    return set;
  });
  m_highlighter->attach(m_searchEdit);
  m_highlighter->attachView(m_tableView);
  m_delegate->setSearchHighlighter(m_highlighter);

  m_tableView->horizontalHeader()->setSectionResizeMode(SearchModel::ColIcon, QHeaderView::Fixed);
  // Icon-only column: drop the header's default minimum so it fits the glyph.
  m_tableView->horizontalHeader()->setMinimumSectionSize(SearchDelegate::IconSize);
  m_tableView->setColumnWidth(SearchModel::ColIcon, SearchDelegate::IconSize);
  m_tableView->horizontalHeader()->setSectionResizeMode(SearchModel::ColName,
                                                        QHeaderView::Interactive);
  m_tableView->setColumnWidth(SearchModel::ColName, 320);
  m_tableView->horizontalHeader()->setSectionResizeMode(SearchModel::ColDirectory,
                                                        QHeaderView::Stretch);
  m_tableView->horizontalHeader()->setSectionResizeMode(SearchModel::ColModified,
                                                        QHeaderView::Interactive);
  m_tableView->setColumnWidth(SearchModel::ColModified, 150);
  m_tableView->horizontalHeader()->setSectionResizeMode(SearchModel::ColSize,
                                                        QHeaderView::Interactive);
  m_tableView->setColumnWidth(SearchModel::ColSize, 85);

  m_tableView->setSortingEnabled(false);

  m_splitter->addWidget(m_tableView);

  m_previewPane = new CommonUi::FilePreviewPane(this);
  // Line numbers are a code-editor affordance; in a file search preview the
  // gutter only narrows the text.
  m_previewPane->setLineNumbersVisible(false);
  m_splitter->addWidget(m_previewPane);
  m_splitter->setDefaultSizes({860, 360});
  m_splitter->enablePersistence(QStringLiteral("everything-search-gui"), QStringLiteral("main"));

  rootLayout->addWidget(m_splitter, 1);

}

/// App-wide status and issue controls below the inset content.
void MainWindow::setupStatusBar(QVBoxLayout *rootLayout) {
  auto *statusRow = new CommonUi::FooterPanel(this);
  statusRow->setObjectName(QStringLiteral("statusRow"));
  CommonUi::setInstanceRadius(statusRow, 0);

  m_statusLabel = new QLabel(QStringLiteral("Ready"), statusRow);
  m_statusLabel->setObjectName(QStringLiteral("statusText"));
  CommonUi::setTextStyle(m_statusLabel, CommonUi::TextStyles::Caption);
  statusRow->leftLayout()->addWidget(m_statusLabel, 1);

  m_issueButton = new QToolButton(statusRow);
  m_issueButton->setObjectName(QStringLiteral("indexIssueButton"));
  m_issueButton->setAutoRaise(true);
  m_issueButton->setCursor(Qt::PointingHandCursor);
  m_issueButton->setIconSize(QSize(16, 16));
  m_issueButton->setToolTip(QStringLiteral("Index issues"));
  m_issueButton->setAccessibleName(QStringLiteral("Index issues"));
  m_issueButton->hide();
  connect(m_issueButton, &QToolButton::clicked, this, &MainWindow::showIssuesDialog);
  statusRow->rightLayout()->addWidget(m_issueButton);

  rootLayout->addWidget(statusRow);
}

/// Every signal the widgets above emit, wired to a slot or a lambda once.
void MainWindow::setupBindings() {
  // Signal bindings
  connect(m_searchEdit, &CommonUi::SearchLineEdit::filterQueued, this, &MainWindow::triggerSearch);
  connect(m_fuzzyCheck, &QCheckBox::toggled, this, &MainWindow::triggerSearch);
  connect(m_caseCheck, &QCheckBox::toggled, this, &MainWindow::triggerSearch);
  connect(m_foldersOnlyCheck, &QCheckBox::toggled, this, &MainWindow::triggerSearch);
  connect(m_backendCombo, &QComboBox::currentIndexChanged, this, &MainWindow::triggerSearch);
  connect(m_limitEdit, &QLineEdit::returnPressed, this, &MainWindow::triggerSearch);

  connect(m_tableView->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
          &MainWindow::onSelectionChanged);
  connect(m_tableView->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
          [this](const QModelIndex &, const QModelIndex &) {
            if (m_receivedResults && !m_applyingResults) {
              m_userMovedSelection = true;
            }
          });

  connect(m_tableView, &QTableView::doubleClicked, this, [this](const QModelIndex &idx) {
    if (!idx.isValid())
      return;
    const auto *item = m_model->itemAt(idx.row());
    if (item) {
      openItem(*item);
    }
  });

  // Keep the engine's ranking until the user chooses a sortable column.
  auto *header = m_tableView->horizontalHeader();
  header->setSectionsClickable(true);
  header->setSortIndicatorShown(false);
  connect(header, &QHeaderView::sectionClicked, this, [this, header](int logicalIndex) {
    if (logicalIndex == SearchModel::ColIcon) {
      if (m_sortColumn >= 0) {
        const QSignalBlocker blocker(header);
        header->setSortIndicator(m_sortColumn, m_sortOrder);
      } else {
        header->setSortIndicatorShown(false);
      }
      return;
    }
    // QHeaderView handles indicator changes after the first sort is initialized.
    if (header->isSortIndicatorShown()) {
      return;
    }
    header->setSortIndicatorShown(true);
    header->setSortIndicator(logicalIndex, Qt::AscendingOrder);
  });
  connect(header, &QHeaderView::sortIndicatorChanged, this,
          [this](int logicalIndex, Qt::SortOrder order) {
            if (logicalIndex == SearchModel::ColIcon) {
              return;
            }
            m_sortColumn = logicalIndex;
            m_sortOrder = order;
            m_model->sort(logicalIndex, order);
          });

  connect(m_tableView, &QTableView::customContextMenuRequested, this, [this](const QPoint &pos) {
    const QModelIndex idx = m_tableView->indexAt(pos);
    if (!idx.isValid())
      return;

    QMenu menu(this);
    menu.addAction(QStringLiteral("Open"), this, &MainWindow::openSelected);
    menu.addAction(QStringLiteral("Open with…"), this, &MainWindow::openSelectedWith);
    if (const auto *item = m_model->itemAt(idx.row())) {
      CommonUi::ContextMenu::addRevealInFileManager(&menu, item->fullPath);
    }
    menu.addAction(QStringLiteral("Open terminal here"), this, &MainWindow::openSelectedTerminal);
    menu.addSeparator();
    menu.addAction(QStringLiteral("Copy full path"), this, &MainWindow::copySelectedPaths);
    menu.addAction(QStringLiteral("Copy shell quoted path"), this,
                   &MainWindow::copySelectedShellPaths);
    menu.addSeparator();
    menu.addAction(QStringLiteral("Move to trash"), this, &MainWindow::trashSelected);

    menu.exec(m_tableView->viewport()->mapToGlobal(pos));
  });

  auto *searchController = new CommonUi::SearchListController(m_searchEdit, m_tableView, this);
  searchController->setOptions({
      .searchNavigationMovesSelection = true,
      .focusListOnSearchNavigation = true,
      .listUpToSearch = false,
      .flushSearchBeforeActivate = true,
      .typeToSearch = true,
  });
  connect(searchController, &CommonUi::SearchListController::searchFlushed, this,
          &MainWindow::triggerSearch);
  connect(searchController, &CommonUi::SearchListController::activated, this,
          &MainWindow::openSelected);

  m_tableView->installEventFilter(this);
  // The row band is painted from the pointer, so the viewport has to repaint
  // when the pointer leaves it: that is the moment the band has to disappear.
  m_tableView->viewport()->installEventFilter(this);
}

void MainWindow::setupShortcuts() {
  auto *ctrlL = new QShortcut(QKeySequence("Ctrl+L"), this);
  connect(ctrlL, &QShortcut::activated, this, [this]() {
    m_searchEdit->setFocus();
    m_searchEdit->selectAll();
  });

  auto *ctrlF = new QShortcut(QKeySequence("Ctrl+F"), this);
  connect(ctrlF, &QShortcut::activated, this, [this]() {
    m_searchEdit->setFocus();
    m_searchEdit->selectAll();
  });

  // Only while the search field has focus: the popup overlays the first
  // results, so it must not be one keystroke away from the table.
  auto *ctrlSpace = new QShortcut(QKeySequence("Ctrl+Space"), m_searchEdit);
  ctrlSpace->setContext(Qt::WidgetWithChildrenShortcut);
  connect(ctrlSpace, &QShortcut::activated, this, &MainWindow::showQueryHistory);

  auto *ctrl1 = new QShortcut(QKeySequence("Ctrl+1"), this);
  connect(ctrl1, &QShortcut::activated, m_fuzzyCheck, &QCheckBox::toggle);

  auto *ctrl2 = new QShortcut(QKeySequence("Ctrl+2"), this);
  connect(ctrl2, &QShortcut::activated, m_caseCheck, &QCheckBox::toggle);

  auto *ctrl3 = new QShortcut(QKeySequence("Ctrl+3"), this);
  connect(ctrl3, &QShortcut::activated, m_foldersOnlyCheck, &QCheckBox::toggle);

  CommonUi::EscapeHandler::install(this, {.onSingleEscape =
                                              [this]() {
                                                if (!m_searchEdit->text().isEmpty()) {
                                                  m_searchEdit->clear();
                                                  return true;
                                                }
                                                return false;
                                              },
                                          .onDoubleEscape = [this]() { close(); },
                                          .doubleEscapeTimeoutMs = 600});

  auto *ctrlC = new QShortcut(QKeySequence("Ctrl+C"), this);
  connect(ctrlC, &QShortcut::activated, this, &MainWindow::copySelectedPaths);

  auto *ctrlAltC = new QShortcut(QKeySequence("Ctrl+Alt+C"), this);
  connect(ctrlAltC, &QShortcut::activated, this, &MainWindow::copySelectedShellPaths);

  auto *f5 = new QShortcut(QKeySequence("F5"), this);
  connect(f5, &QShortcut::activated, this, &MainWindow::triggerSearch);
}
