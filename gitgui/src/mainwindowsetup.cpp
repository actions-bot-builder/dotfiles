#include "mainwindow.h"

#include "commitfilesdialog.h"
#include "diffview.h"
#include "fileeditorpane.h"

#include <common-qt/find_bar.h>
#include <common-qt/small_button.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QStackedWidget>
#include <QTabBar>

namespace {

QString gitSearchHelpHtml() {
  return QStringLiteral(R"HTML(
<style>
  body { font-size: @font-sm; }
  h3 { margin: 0 0 6px 0; font-size: @font-base; }
  table { border-spacing: 0 4px; }
  td:first-child { padding-right: 14px; white-space: nowrap; }
  code { font-family: monospace; }
  .hint { color: @muted; }
</style>
<h3>Search filters</h3>
<table>
  <tr><td><code>**/*</code></td><td>every file (the default: file paths, glob support)</td></tr>
  <tr><td><code>src/**/*.rs</code></td><td>a path glob; <code>*</code> spans directories</td></tr>
  <tr><td><code>README*</code></td><td>a bare word matches any part of the path</td></tr>
  <tr><td><code>message:fix</code></td><td>text inside the commit message</td></tr>
  <tr><td><code>diff:needle</code></td><td>text inside the changed lines of the diff</td></tr>
  <tr><td><code>repo:dotfiles</code></td><td>repository name or path (in aggregate views)</td></tr>
  <tr><td><code>message:fix diff:nullptr</code></td><td>every filter must match</td></tr>
  <tr><td><code>message:fix src/**/*.cpp</code></td><td>filters combine with a path glob</td></tr>
</table>
<p class="hint">Filters are case-insensitive · a message/diff filter hides uncommitted rows</p>
)HTML");
}

} // namespace

/// True while an editor pane holds work that is not on disk: unsaved edits, or
/// a buffer whose file was deleted (then the pane has the last copy).

void MainWindow::setupUi() {
  setWindowTitle(QStringLiteral("Git History File Finder & Diff Viewer"));
  resize(1200, 750);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(8, 8, 8, 8);
  rootLayout->setSpacing(8);

  setupFilterBar(rootLayout);
  setupMasterDetail();
  setupDetailPane();

  rootLayout->addWidget(m_masterDetail, 1);
  setupStatusBar(rootLayout);

  setRepositoryPath(m_repoPath);
}

void MainWindow::setupFilterBar(QVBoxLayout *rootLayout) {
  auto *filterBar = new QHBoxLayout();
  filterBar->setSpacing(8);

  auto *allChangesBtn = new CommonUi::SmallButton(QStringLiteral("See all repo changes"), this);
  allChangesBtn->setObjectName(QStringLiteral("seeAllRepoChangesBtn"));
  allChangesBtn->setToolTip(
      QStringLiteral("Show current changes across every open repository"));
  CommonUi::setStyleVariant(allChangesBtn, CommonUi::StyleVariant::Muted);
  connect(allChangesBtn, &QPushButton::clicked, this,
          &MainWindow::showAllRepositoryChangesRequested);
  filterBar->addWidget(allChangesBtn);

  m_coalesceBtn = new QPushButton(QStringLiteral("Show per commit"), this);
  m_coalesceBtn->setObjectName(QStringLiteral("coalesceBtn"));
  m_coalesceBtn->setToolTip(
      QStringLiteral("Toggle the result list between one row per changed file and one row per "
                     "commit, which shows that commit's changes"));
  m_coalesceBtn->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(m_coalesceBtn, CommonUi::StyleVariant::Muted);
  connect(m_coalesceBtn, &QPushButton::clicked, this,
          [this]() { setCoalesceByCommit(!m_coalesceByCommit); });
  filterBar->addWidget(m_coalesceBtn);

  m_chooseRepoBtn = new QPushButton(QStringLiteral("Change repo…"), this);
  m_chooseRepoBtn->setObjectName(QStringLiteral("chooseRepoBtn"));
  m_chooseRepoBtn->setIcon(CommonUi::Icons::openFolder());
  m_chooseRepoBtn->setToolTip(m_repoPath.isEmpty() ? QStringLiteral("Select a git directory")
                                                   : QDir::toNativeSeparators(m_repoPath));
  CommonUi::setStyleVariant(m_chooseRepoBtn, CommonUi::StyleVariant::Muted);
  connect(m_chooseRepoBtn, &QPushButton::clicked, this, &MainWindow::chooseRepository);
  filterBar->addWidget(m_chooseRepoBtn);

  m_snapshotsBtn = new QPushButton(QStringLiteral("Snapshots…"), this);
  m_snapshotsBtn->setObjectName(QStringLiteral("snapshotsBtn"));
  m_snapshotsBtn->setToolTip(
      QStringLiteral("Create or restore working-tree snapshots without touching git index "
                     "(Ctrl+Shift+S)"));
  m_snapshotsBtn->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(m_snapshotsBtn, CommonUi::StyleVariant::Muted);
  connect(m_snapshotsBtn, &QPushButton::clicked, this, &MainWindow::openSnapshotsDialog);
  filterBar->addWidget(m_snapshotsBtn);

  auto *filterLabel = new QLabel(QStringLiteral("Filter:"), this);
  CommonUi::setStyleVariant(filterLabel, CommonUi::StyleVariant::Muted);
  filterBar->addWidget(filterLabel);

  m_diffFilterCombo = new QComboBox(this);
  m_diffFilterCombo->addItem(QStringLiteral("All Statuses"), QStringLiteral("ALL"));
  m_diffFilterCombo->addItem(QStringLiteral("Deleted only (D)"), QStringLiteral("D"));
  m_diffFilterCombo->addItem(QStringLiteral("Added only (A)"), QStringLiteral("A"));
  m_diffFilterCombo->addItem(QStringLiteral("Modified only (M)"), QStringLiteral("M"));
  m_diffFilterCombo->addItem(QStringLiteral("Renamed only (R)"), QStringLiteral("R"));
  connect(m_diffFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          &MainWindow::onSearchFilterChanged);
  filterBar->addWidget(m_diffFilterCombo);

  auto *dateLabel = new QLabel(QStringLiteral("Date:"), this);
  CommonUi::setStyleVariant(dateLabel, CommonUi::StyleVariant::Muted);
  filterBar->addWidget(dateLabel);

  m_dateRangeCombo = new QComboBox(this);
  m_dateRangeCombo->addItem(QStringLiteral("All Time"), QString());
  m_dateRangeCombo->addItem(QStringLiteral("Last 7 Days"), QStringLiteral("7.days"));
  m_dateRangeCombo->addItem(QStringLiteral("Last 30 Days"), QStringLiteral("30.days"));
  m_dateRangeCombo->addItem(QStringLiteral("Last 90 Days"), QStringLiteral("90.days"));
  m_dateRangeCombo->addItem(QStringLiteral("Last 6 Months"), QStringLiteral("6.months"));
  m_dateRangeCombo->addItem(QStringLiteral("Last 1 Year"), QStringLiteral("1.year"));
  connect(m_dateRangeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          &MainWindow::onSearchFilterChanged);
  filterBar->addWidget(m_dateRangeCombo);

  auto *maxLabel = new QLabel(QStringLiteral("Limit:"), this);
  CommonUi::setStyleVariant(maxLabel, CommonUi::StyleVariant::Muted);
  filterBar->addWidget(maxLabel);

  m_maxCountCombo = new QComboBox(this);
  m_maxCountCombo->addItem(QStringLiteral("200 changes"), 200);
  m_maxCountCombo->addItem(QStringLiteral("500 changes"), 500);
  m_maxCountCombo->addItem(QStringLiteral("1000 changes"), 1000);
  m_maxCountCombo->addItem(QStringLiteral("Unlimited"), 0);
  connect(m_maxCountCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          &MainWindow::onSearchFilterChanged);
  filterBar->addWidget(m_maxCountCombo);
  filterBar->addStretch(1);

  rootLayout->addLayout(filterBar);
}

void MainWindow::setupMasterDetail() {
  m_masterDetail = new CommonUi::MasterDetailView(this);
  m_masterDetail->setSearchPlaceholder(
      QStringLiteral("Path glob (e.g. **/*osd*.py)… message:fix · diff:needle"));
  m_masterDetail->setFilterDebounceInterval(180);

  m_searchEdit = m_masterDetail->searchEdit();
  m_searchEdit->setObjectName(QStringLiteral("searchEdit"));

  // The grammar the search bar paints and documents from its question button;
  // the same prefixes GitQuery::parseSearchQuery() understands.
  m_searchBar = m_masterDetail->searchBar();
  m_searchBar->setGrammarPrefixes(
      {QStringLiteral("repo:"), QStringLiteral("message:"), QStringLiteral("diff:")});
  m_searchBar->setHelpHtml(gitSearchHelpHtml());

  m_searchDebouncer = new CommonUi::Debouncer(200, this);
  connect(m_searchEdit, &QLineEdit::textChanged, this,
          [this]() { m_searchDebouncer->call([this]() { startSearch(); }); });
  connect(m_searchEdit, &QLineEdit::returnPressed, this, &MainWindow::startSearch);

  m_listView = m_masterDetail->listView();
  m_listView->setObjectName(QStringLiteral("resultsListView"));
  m_listView->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_itemDelegate = new GitItemDelegate(this);
  m_listView->setItemDelegate(m_itemDelegate);
  m_listView->setModel(&m_listModel);

  m_highlighter = new CommonUi::SearchHighlighter(this);
  m_highlighter->setParser([](const QString &query) {
    const GitSearchQuery parsed = GitQuery::parseSearchQuery(query);
    CommonUi::SearchHighlightSet set;
    CommonUi::HighlightTerms messages;
    for (const QString &term : parsed.messageTerms) {
      messages.append({term, false, {}});
    }
    // A path glob is a pattern, not text: paint the literal runs between its
    // wildcards so `**/*osd*.py` highlights `osd` and `.py` in the file path.
    CommonUi::HighlightTerms paths;
    for (const QString &term : GitQuery::pathHighlightTerms(parsed.pathGlob)) {
      paths.append({term, false, {}});
    }
    set.fields.insert(QString::fromLatin1(CommonUi::SearchField::Title), messages);
    set.fields.insert(QString::fromLatin1(CommonUi::SearchField::Subtitle), paths);
    return set;
  });
  m_highlighter->attach(m_searchEdit);
  m_highlighter->attachView(m_listView);
  m_itemDelegate->setSearchHighlighter(m_highlighter);

  auto *searchController = new CommonUi::SearchListController(m_searchEdit, m_listView, this);
  searchController->setOptions({
      .searchNavigationMovesSelection = true,
      .focusListOnSearchNavigation = false,
      .listUpToSearch = false,
      .activateOnEnterInSearch = false,
      .activateOnEnterInList = false,
      .flushSearchBeforeActivate = false,
      .typeToSearch = false,
  });

  connect(m_listView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
          &MainWindow::onSelectionChanged);
}

void MainWindow::setupDetailPane() {
  m_detailPane = new QWidget(this);
  auto *detailLayout = new QVBoxLayout(m_detailPane);
  detailLayout->setContentsMargins(8, 0, 0, 0);
  detailLayout->setSpacing(6);

  auto *headerBox = new QWidget(m_detailPane);
  auto *headerLayout = new QVBoxLayout(headerBox);
  headerLayout->setContentsMargins(0, 0, 0, 0);
  headerLayout->setSpacing(4);

  auto *titleRow = new QHBoxLayout();
  titleRow->setSpacing(6);

  m_fileTitleLabel = new QLabel(QStringLiteral("No file selected"), headerBox);
  m_fileTitleLabel->setObjectName(QStringLiteral("fileTitleLabel"));
  m_fileTitleLabel->setWordWrap(true);
  m_fileTitleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  CommonUi::setTextStyle(m_fileTitleLabel,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Md, true});
  m_fileTitleLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  connect(m_fileTitleLabel, &QLabel::linkActivated, this,
          [this](const QString &) { revealCurrentInDolphin(); });
  titleRow->addWidget(m_fileTitleLabel, 1);

  headerLayout->addLayout(titleRow);

  m_commitInfoLabel = new QLabel(headerBox);
  m_commitInfoLabel->setObjectName(QStringLiteral("commitInfoLabel"));
  m_commitInfoLabel->setTextFormat(Qt::RichText);
  m_commitInfoLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  CommonUi::setTextStyle(m_commitInfoLabel, CommonUi::TextStyles::Caption);
  m_commitInfoLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_commitInfoLabel->setWordWrap(true);
  headerLayout->addWidget(m_commitInfoLabel);

  m_commitFilesButton = new CommonUi::SmallButton(headerBox);
  m_commitFilesButton->setObjectName(QStringLiteral("commitFilesButton"));
  CommonUi::setStyleVariant(m_commitFilesButton, CommonUi::StyleVariant::Muted);
  m_commitFilesButton->setToolTip(QStringLiteral("Show every path in this commit"));
  m_commitFilesButton->hide();
  connect(m_commitFilesButton, &QPushButton::clicked, this, [this]() {
    QStringList paths;
    for (const GitItem &entry : validSelectedItems()) {
      if (!entry.filePath.isEmpty() && !paths.contains(entry.filePath)) {
        paths.append(entry.filePath);
      }
    }
    CommitFilesDialog dialog(paths, this);
    dialog.exec();
  });
  headerLayout->addWidget(m_commitFilesButton, 0, Qt::AlignLeft);

  auto *btnRow = new QHBoxLayout();
  btnRow->setSpacing(6);

  m_toggleModeBtn = new QPushButton(QStringLiteral("Show content"), headerBox);
  m_toggleModeBtn->setObjectName(QStringLiteral("toggleModeBtn"));
  m_toggleModeBtn->setToolTip(
      QStringLiteral("Toggle between full file content and commit diff (Ctrl+D)"));
  m_toggleModeBtn->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(m_toggleModeBtn, CommonUi::StyleVariant::Success);
  connect(m_toggleModeBtn, &QPushButton::clicked, this, &MainWindow::toggleViewMode);
  btnRow->addWidget(m_toggleModeBtn);

  m_editFileBtn = new QPushButton(QStringLiteral("Edit file"), headerBox);
  m_editFileBtn->setObjectName(QStringLiteral("editFileBtn"));
  m_editFileBtn->setToolTip(
      QStringLiteral("Edit the selected file on disk with undo/redo (Ctrl+E)"));
  m_editFileBtn->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(m_editFileBtn, CommonUi::StyleVariant::Blue);
  connect(m_editFileBtn, &QPushButton::clicked, this, &MainWindow::toggleEditMode);
  btnRow->addWidget(m_editFileBtn);

  m_copyContentBtn = new QPushButton(QStringLiteral("Copy Diff"), headerBox);
  m_copyContentBtn->setObjectName(QStringLiteral("copyContentBtn"));
  m_copyContentBtn->setIcon(CommonUi::Icons::themeIcon({QStringLiteral("edit-copy")}));
  CommonUi::setStyleVariant(m_copyContentBtn, CommonUi::StyleVariant::Muted);
  connect(m_copyContentBtn, &QPushButton::clicked, this, &MainWindow::copyCurrentPreview);
  btnRow->addWidget(m_copyContentBtn);

  m_revertBtn = new QPushButton(QStringLiteral("Revert…"), headerBox);
  m_revertBtn->setObjectName(QStringLiteral("revertBtn"));
  m_revertBtn->setToolTip(
      QStringLiteral("Undo the selected changes in the working tree, choosing which files to "
                     "keep"));
  m_revertBtn->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(m_revertBtn, CommonUi::StyleVariant::Danger);
  m_revertBtn->setEnabled(false);
  connect(m_revertBtn, &QPushButton::clicked, this, &MainWindow::revertSelected);
  btnRow->addWidget(m_revertBtn);

  m_historyBtn = new QPushButton(QStringLiteral("History"), headerBox);
  m_historyBtn->setObjectName(QStringLiteral("historyBtn"));
  m_historyBtn->setToolTip(QStringLiteral("Show the editor's history panel"));
  m_historyBtn->setCheckable(true);
  m_historyBtn->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(m_historyBtn, CommonUi::StyleVariant::Muted);
  connect(m_historyBtn, &QPushButton::clicked, this, [this](bool checked) {
    if (FileEditorPane *pane = activeEditorPane()) {
      pane->setHistoryVisible(checked);
    }
  });
  m_historyBtn->hide();
  btnRow->addWidget(m_historyBtn);

  btnRow->addStretch(1);
  headerLayout->addLayout(btnRow);

  detailLayout->addWidget(headerBox);
  setupPreviewAndEditor(detailLayout);
  setupCommitContentTabs(detailLayout);

  m_masterDetail->setDetailWidget(m_detailPane);
  m_masterDetail->setInitialSplitterSizes({480, 720});
  m_masterDetail->enableStatePersistence(QStringLiteral("gitgui"), QStringLiteral("main"));
}

void MainWindow::setupPreviewAndEditor(QVBoxLayout *detailLayout) {
  // Preview Editor: the pane brings the syntax-highlighted read-only view; the
  // header above already carries the title and the copy/reveal actions.
  m_previewPane = new CommonUi::FilePreviewPane(m_detailPane);
  m_previewPane->setHeaderVisible(false);
  m_previewPane->setPlaceholderText(QString());
  detailLayout->addWidget(m_previewPane, 1);

  // Diff mode: the minimal pane, a file-name label above each file's changed
  // lines instead of git's own header inside the code view.
  m_diffView = new DiffView(m_detailPane);
  m_diffView->hide();
  detailLayout->addWidget(m_diffView, 1);

  // Edit mode: a pane of its own, because it edits the file on disk while the
  // preview shows commit snapshots.
  m_editorPane = new FileEditorPane(m_detailPane);
  m_editorPane->setObjectName(QStringLiteral("fileEditorPaneHost"));
  m_editorPane->hide();
  connect(m_editorPane, &FileEditorPane::statusMessage, this,
          [this](const QString &message) { m_statusMessage->setText(message); });
  connect(m_editorPane, &FileEditorPane::dirtyChanged, this, [this](bool) {
    updateDirtyRowIndicators();
    updateEditorChrome();
    emit unsavedChangesChanged(hasUnsavedChanges());
  });
  connect(m_editorPane, &FileEditorPane::unsavedStateChanged, this, [this](bool unsaved) {
    updateDirtyRowIndicators();
    updateEditorChrome();
    emit unsavedChangesChanged(unsaved);
  });
  connect(m_editorPane, &FileEditorPane::historyVisibleChanged, this, [this](bool visible) {
    if (activeEditorPane() == m_editorPane) {
      m_historyBtn->setChecked(visible);
    }
  });
  detailLayout->addWidget(m_editorPane, 1);

  m_findBar = new CommonUi::FindBar(m_detailPane);
  m_findBar->hide();
}

void MainWindow::setupCommitContentTabs(QVBoxLayout *detailLayout) {
  // Content mode: the selected files on top, and one tab per opened file below
  // them. The tabs belong to this repository view, not to the selection, so
  // changing commit or search results never closes one.
  m_commitContent = new QWidget(m_detailPane);
  m_commitContent->setObjectName(QStringLiteral("commitContentTabs"));
  auto *commitContentLayout = new QVBoxLayout(m_commitContent);
  commitContentLayout->setContentsMargins(0, 0, 0, 0);
  commitContentLayout->setSpacing(6);

  m_commitFilesLabel = new QLabel(QStringLiteral("Files in this commit"), m_commitContent);
  m_commitFilesLabel->setObjectName(QStringLiteral("commitFilesLabel"));
  CommonUi::setStyleVariant(m_commitFilesLabel, CommonUi::StyleVariant::Muted);
  commitContentLayout->addWidget(m_commitFilesLabel);

  m_commitFileList = new QListWidget(m_commitContent);
  m_commitFileList->setObjectName(QStringLiteral("commitFileList"));
  m_commitFileList->setSelectionMode(QAbstractItemView::SingleSelection);
  m_commitFileList->setMaximumHeight(110);
  m_commitFileList->setToolTip(QStringLiteral("Click a file to open it in the active tab"));
  commitContentLayout->addWidget(m_commitFileList);

  m_fileTabs = new CommonUi::TabWidget(m_commitContent);
  m_fileTabs->setObjectName(QStringLiteral("fileTabs"));
  m_fileTabs->tabBar()->setObjectName(QStringLiteral("fileTabBar"));
  m_fileTabs->setDocumentMode(true);
  m_fileTabs->setMovable(true);
  m_fileTabs->setCloseButtonsVisible(true);
  m_fileTabs->setAddTabButtonVisible(true);
  m_fileTabs->setToolTip(QStringLiteral("Open files from the list above; + starts an empty tab"));
  commitContentLayout->addWidget(m_fileTabs, 1);

  connect(m_fileTabs, &CommonUi::TabWidget::addTabRequested, this,
          [this]() { addFileTab(nullptr); });
  connect(m_fileTabs, &QTabWidget::tabCloseRequested, this, &MainWindow::closeFileTab);
  connect(m_fileTabs, &QTabWidget::currentChanged, this, [this](int) {
    if (!m_restoringTabSelection) {
      restoreActiveTabSelection();
    }
    updateEditorChrome();
  });
  connect(m_commitFileList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
    if (!item) {
      return;
    }
    const int row = item->data(Qt::UserRole).toInt();
    if (row >= 0 && row < m_commitFileItems.size()) {
      openFileInActiveTab(m_commitFileItems.at(row));
    }
  });
  connect(m_commitFileList, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
    if (!item) {
      return;
    }
    const int row = item->data(Qt::UserRole).toInt();
    if (row >= 0 && row < m_commitFileItems.size()) {
      openFileInActiveTab(m_commitFileItems.at(row));
    }
  });

  m_commitContent->hide();
  detailLayout->addWidget(m_commitContent, 1);
}

void MainWindow::setupStatusBar(QVBoxLayout *rootLayout) {
  m_statusMessage = new QLabel(QStringLiteral("Ready"), this);
  m_statusMessage->setObjectName(QStringLiteral("statusMessage"));
  CommonUi::setTextStyle(m_statusMessage, CommonUi::TextStyles::Caption);
  rootLayout->addWidget(m_statusMessage);
}
