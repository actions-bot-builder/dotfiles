#include "mainwindow.h"
#include <common-qt/core.h>
#include <common-qt/ui.h>
#include "mainwindow_internal.h"
#include "token_count.h"

#include <common-qt/widgets.h>
#include <dotfiles-qt/update_notice.h>
#include <QSize>


static QString tokenCounterScriptPath() {
  QString path = QStandardPaths::findExecutable(QStringLiteral("token_counter.py"));
  if (!path.isEmpty()) {
    return path;
  }
  const QString home = QDir::homePath() + QStringLiteral("/.local/bin/token_counter.py");
  if (QFile::exists(home)) {
    return home;
  }
  const QString system = QStringLiteral("/usr/local/bin/token_counter.py");
  return QFile::exists(system) ? system : QString();
}
/// Clicking this far from a group row's left edge hits its accordion chevron.
static constexpr int GROUP_CHEVRON_WIDTH = 26;

/// The path list plus its groups, the state one undo step restores.
struct PathListSnapshot {
  QStringList paths;
  QList<PathGroup> groups;
};


PathItemDelegate::PathItemDelegate(QObject *parent) : CommonUi::StandardListItemDelegate(parent) {}

CommonUi::StandardListItemOptions
PathItemDelegate::extractOptions(const QStyleOptionViewItem &option,
                                 const QModelIndex &index) const {
  auto options = baseOptions(option, index);

  if (index.data(PathListModel::RowKindRole).toInt() == PathListModel::GroupRow) {
    const int selectedCount = index.data(PathListModel::GroupSelectedCountRole).toInt();
    const bool expanded = index.data(PathListModel::GroupExpandedRole).toBool();
    const bool allSelected = index.data(PathListModel::IsSelectedRole).toBool();
    const bool partiallySelected = !allSelected && selectedCount > 0;

    // Two spaces keep the accordion triangle off the group name.
    options.title = (expanded ? QString::fromUtf8("\u25be  ") : QString::fromUtf8("\u25b8  ")) +
                    index.data(Qt::DisplayRole).toString();
    options.subtitle = index.data(PathListModel::GroupLocationRole).toString();

    // The collapsed row hides its members, so it carries their totals: the
    // combined line count and size, summed over the group.
    const QVariant totalLines = index.data(PathListModel::GroupLineCountRole);
    const QString linesText = totalLines.isValid()
                                  ? QStringLiteral("%1L").arg(totalLines.toULongLong())
                                  : QStringLiteral("-");
    const QString sizeText =
        CommonUi::PathUtils::formatBytes(
            index.data(PathListModel::GroupSizeBytesRole).toULongLong());
    options.trailingText = QString("%1  \u2022  %2").arg(linesText, sizeText);
    options.height = 28;
    options.titlePointSize = 10;
    options.subtitlePointSize = 9;
    options.titleBold = true;
    options.isSelected = allSelected;
    options.isHovered = option.state & QStyle::State_MouseOver;
    options.subtitleElideMiddle = true;
    options.background = allSelected ? CommonUi::themeColor(CommonUi::ColorRole::Selection)
                                     : CommonUi::themeColor(CommonUi::ColorRole::Surface);
    options.accent = CommonUi::themeColor(CommonUi::ColorRole::Orange);
    options.titleColor = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
    options.subtitleColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
    options.trailingColor = partiallySelected
                                ? CommonUi::themeColor(CommonUi::ColorRole::Orange)
                                : CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
    if (partiallySelected) {
      // Some, but not all, members are selected: a dotted outline says the
      // group row itself is not fully on, unlike the solid one below.
      options.border = CommonUi::themeColor(CommonUi::ColorRole::Accent);
      options.borderDashed = true;
    } else if (allSelected) {
      options.border = CommonUi::themeColor(CommonUi::ColorRole::Accent);
    }
    return options;
  }

  const bool exists = index.data(PathListModel::ExistsRole).toBool();
  const bool selected = index.data(PathListModel::IsSelectedRole).toBool();
  const bool activeTree = index.data(PathListModel::IsActiveTreeRole).toBool();
  const bool isDir = index.data(PathListModel::IsDirRole).toBool();
  if (index.data(PathListModel::RowKindRole).toInt() == PathListModel::GroupChildRow) {
    options.indent = 16;
  }
  options.title = index.data(PathListModel::BasenameRole).toString();
  options.subtitle =
      CommonUi::PathUtils::toDisplay(index.data(PathListModel::FullPathRole).toString());
  const QVariant lineCount = index.data(PathListModel::LineCountRole);
  const QString linesText =
      lineCount.isValid() ? QStringLiteral("%1L").arg(lineCount.toULongLong()) : "-";
  const QString sizeText = exists
                               ? CommonUi::PathUtils::formatBytes(
                                     index.data(PathListModel::SizeBytesRole).toULongLong())
                               : QStringLiteral("[missing]");
  options.trailingText = QString("%1  •  %2").arg(linesText, sizeText);
  options.height = 28;
  options.titlePointSize = 10;
  options.subtitlePointSize = 9;
  options.titleBold = selected;
  options.isSelected = selected;
  options.isHovered = option.state & QStyle::State_MouseOver;
  options.isError = !exists;
  options.subtitleElideMiddle = true;
  // A path added during this session is drawn in light green text (the row
  // background stays as it is) so new additions stand out in a long list,
  // whichever way they got here: tree menu, manual entry, picker or preset.
  const bool newlyAdded = index.data(PathListModel::NewlyAddedRole).toBool();
  if (!exists) {
    options.titleColor = CommonUi::themeColor(CommonUi::ColorRole::ErrorText);
    options.subtitleColor = CommonUi::themeColor(CommonUi::ColorRole::Error);
    options.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::Error);
  } else if (newlyAdded) {
    options.titleColor = CommonUi::themeColor(CommonUi::ColorRole::SuccessText);
    options.subtitleColor = CommonUi::themeColor(CommonUi::ColorRole::Success);
    options.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::Success);
  } else {
    options.titleColor = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
    options.subtitleColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
    options.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
  }
  if (isDir) {
    options.leadingIcon = QApplication::style()->standardIcon(QStyle::SP_DirIcon);
  }
  if (activeTree) {
    options.border = CommonUi::themeColor(CommonUi::ColorRole::Orange);
  } else if (selected) {
    options.border = exists ? CommonUi::themeColor(CommonUi::ColorRole::Accent)
                            : CommonUi::themeColor(CommonUi::ColorRole::ErrorText);
  } else if (!exists) {
    options.border = CommonUi::themeColor(CommonUi::ColorRole::Error);
  }
  return options;
}

MainWindow::MainWindow(QWidget *parent) : QWidget(parent) {
  m_undoStack = new QUndoStack(this);
  m_config = loadConfig();
  m_model = new PathListModel(this);

  m_tokenDebounceTimer = new QTimer(this);
  m_tokenDebounceTimer->setSingleShot(true);
  connect(m_tokenDebounceTimer, &QTimer::timeout, this, &MainWindow::runTokenYek);

  setupUi();

  if (QScreen *screen = QGuiApplication::screenAt(QCursor::pos())) {
    const QRect available = screen->availableGeometry();
    move(available.center() - rect().center());
  }

  setAcceptDrops(true);

  for (const QString &p : m_config.knownPaths) {
    m_model->addPath(expandPath(p));
  }

  // Preset paths belong to the working set as well, so presets added by hand to
  // config.json are already listed here instead of only after loading the preset.
  for (const Preset &preset : m_config.presets) {
    for (const QString &p : preset.paths) {
      m_model->addPath(expandPath(p));
    }
  }

  // Groups outlive a restart even when their members are not in known_paths.
  m_model->setGroups(m_config.groups);
  connect(m_model, &PathListModel::groupsChanged, this, &MainWindow::syncGroupsToConfig);

  m_undoStack->clear();

  if (!m_model->items().isEmpty()) {
    setActiveTreeRoot(m_model->items().first().fullPath);
  }
  updateTreePreview();
  updateGeneratedCommand();
  updateStatusBar();
  DotfilesQt::UpdateNotice::attachTo(this, QStringLiteral("yek-prompt"));
}

void MainWindow::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
}

MainWindow::~MainWindow() {
  cancelTokenCounting();
}

void MainWindow::setupUi() {
  setWindowTitle("yek-prompt");
  resize(1440, 936);
  setMinimumSize(960, 520);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(6, 6, 6, 6);
  rootLayout->setSpacing(6);

  setupTopBar(rootLayout);

  auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal, this);
  m_mainSplitter = splitter;

  setupLeftPane(splitter);
  setupCenterPane(splitter);
  setupRightPane(splitter);

  splitter->setSizes({320, 780, 340});
  rootLayout->addWidget(splitter, 1);

  setupStatusBar(rootLayout);
  setupShortcuts();
}

/// Logo and the primary action, across the top of the window.
void MainWindow::setupTopBar(QVBoxLayout *rootLayout) {
  // Top bar
  auto *topBar = new QWidget(this);
  CommonUi::setStyleVariant(topBar, CommonUi::StyleVariant::Panel);
  auto *topLayout = new QHBoxLayout(topBar);
  topLayout->setContentsMargins(8, 4, 8, 4);

  auto *logoLabel = new QLabel("yek-prompt", topBar);
  CommonUi::setTextStyle(logoLabel,
                         {CommonUi::ColorRole::Accent, CommonUi::FontScale::Md, true});
  topLayout->addWidget(logoLabel);

  topLayout->addStretch(1);

  m_runYekBtn = new QPushButton("Run and copy to clipboard", topBar);
  m_runYekBtn->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(m_runYekBtn, CommonUi::StyleVariant::Primary);
  connect(m_runYekBtn, &QPushButton::clicked, this, &MainWindow::runYekAndCopy);
  topLayout->addWidget(m_runYekBtn);

  rootLayout->addWidget(topBar);
}

/// File picker tree and the read-only view of the exclusion patterns yek will
/// be given.
void MainWindow::setupLeftPane(QSplitter *splitter) {
  // LEFT: File Tree & Exclusions
  auto *leftPane = new QWidget(splitter);
  leftPane->setMinimumWidth(260);
  leftPane->setMaximumWidth(420);
  auto *leftLayout = new QVBoxLayout(leftPane);
  leftLayout->setContentsMargins(6, 6, 6, 6);
  leftLayout->setSpacing(6);

  auto *leftHeader = new QHBoxLayout();
  auto *leftTitle = new QLabel("File Tree && Exclusions", leftPane);
  CommonUi::setTextStyle(leftTitle,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Sm, true});
  leftHeader->addWidget(leftTitle);
  leftHeader->addStretch(1);
  auto *resetExclusionsBtn = new QPushButton("Reset", leftPane);
  CommonUi::setTextStyle(resetExclusionsBtn,
                         {CommonUi::ColorRole::ErrorText, CommonUi::FontScale::Xs});
  CommonUi::setCompact(resetExclusionsBtn);
  connect(resetExclusionsBtn, &QPushButton::clicked, this, [this]() {
    m_excludedPaths.clear();
    rebuildExplorerTree();
    updateGeneratedCommand();
    updateStatusBar();
    scheduleTokenCount();
  });
  leftHeader->addWidget(resetExclusionsBtn);
  leftLayout->addLayout(leftHeader);

  m_treeRootLabel = new QLabel("No root selected", leftPane);
  CommonUi::setTextStyle(m_treeRootLabel,
                         {CommonUi::ColorRole::WarningText, CommonUi::FontScale::Xs, true});
  m_treeRootLabel->setWordWrap(true);
  leftLayout->addWidget(m_treeRootLabel);

  m_explorerTree = new CommonUi::LazyFileTreeWidget(leftPane);
  CommonUi::setStyleVariant(m_explorerTree, CommonUi::StyleVariant::Panel);
  m_explorerTree->setCheckboxesEnabled(true);
  m_explorerTree->setSingleClickExpands(true);
  m_explorerTree->setPathLabeler([](const QString &path, bool isDir) {
    const QString name = QFileInfo(path).fileName();
    return isDir ? name + QLatin1Char('/') : name;
  });
  m_explorerTree->setPathColorer([this](const QString &path, bool isDir, bool checked) {
    if (path == m_activeTreeRoot) {
      return CommonUi::themeColor(CommonUi::ColorRole::Warning);
    }
    const bool selected = m_selectedPaths.contains(path);
    if (isDir) {
      return checked ? (selected ? CommonUi::themeColor(CommonUi::ColorRole::Accent)
                                 : CommonUi::themeColor(CommonUi::ColorRole::Warning))
                     : CommonUi::themeColor(CommonUi::ColorRole::DimText);
    }
    return checked ? (selected ? CommonUi::themeColor(CommonUi::ColorRole::Accent)
                               : CommonUi::themeColor(CommonUi::ColorRole::PrimaryText))
                   : CommonUi::themeColor(CommonUi::ColorRole::DimText);
  });
  connect(m_explorerTree, &CommonUi::LazyFileTreeWidget::pathChecked, this,
          &MainWindow::onExplorerPathChecked);
  connect(m_explorerTree, &CommonUi::LazyFileTreeWidget::contextMenuRequested, this,
          &MainWindow::showTreeContextMenu);
  leftLayout->addWidget(m_explorerTree, 1);

  auto *ignoreHeading = new QLabel("Exclusion Patterns (Yek):", leftPane);
  CommonUi::setTextStyle(ignoreHeading,
                         {CommonUi::ColorRole::Orange, CommonUi::FontScale::Xs, true});
  leftLayout->addWidget(ignoreHeading);

  m_ignorePatternsEdit = new QPlainTextEdit(leftPane);
  m_ignorePatternsEdit->setReadOnly(true);
  m_ignorePatternsEdit->setMaximumHeight(90);
  CommonUi::setTextStyle(m_ignorePatternsEdit,
                         {CommonUi::ColorRole::Orange, CommonUi::FontScale::Xxs, false, true});
  leftLayout->addWidget(m_ignorePatternsEdit);

  splitter->addWidget(leftPane);
}

/// The path list and everything that edits it: filter, add/remove, manual entry,
/// sorting and the generated command preview.
void MainWindow::setupCenterPane(QSplitter *splitter) {
  // CENTER: Path List
  auto *centerPane = new QWidget(splitter);
  auto *centerLayout = new QVBoxLayout(centerPane);
  centerLayout->setContentsMargins(6, 6, 6, 6);
  centerLayout->setSpacing(6);

  auto *filterBar = new QHBoxLayout();
  filterBar->setSpacing(6);

  filterBar->addWidget(new QLabel("Filter:", centerPane));
  m_filterEdit = new QLineEdit(centerPane);
  m_filterEdit->setPlaceholderText("Search paths...");
  connect(m_filterEdit, &QLineEdit::textChanged, this,
          [this](const QString &t) { m_model->setFilter(t); });
  filterBar->addWidget(m_filterEdit);

  auto *addFilesBtn = new QPushButton("+ Add Files", centerPane);
  connect(addFilesBtn, &QPushButton::clicked, this, &MainWindow::openFilePicker);
  filterBar->addWidget(addFilesBtn);

  auto *addFolderBtn = new QPushButton("+ Add Folder", centerPane);
  connect(addFolderBtn, &QPushButton::clicked, this, &MainWindow::openFolderPicker);
  filterBar->addWidget(addFolderBtn);

  auto *pasteBtn = new QPushButton("Paste", centerPane);
  connect(pasteBtn, &QPushButton::clicked, this, &MainWindow::pasteFromClipboard);
  filterBar->addWidget(pasteBtn);

  auto *copyPathsBtn = new QPushButton("Copy", centerPane);
  copyPathsBtn->setToolTip("Ctrl+C to copy selected paths");
  connect(copyPathsBtn, &QPushButton::clicked, this, &MainWindow::copySelectedPaths);
  filterBar->addWidget(copyPathsBtn);

  filterBar->addStretch(1);

  m_undoBtn = new QPushButton("Undo", centerPane);
  m_undoBtn->setToolTip("Undo path list change (Ctrl+Z)");
  m_undoBtn->setEnabled(false);
  connect(m_undoBtn, &QPushButton::clicked, this, &MainWindow::undo);
  filterBar->addWidget(m_undoBtn);

  m_redoBtn = new QPushButton("Redo", centerPane);
  m_redoBtn->setToolTip("Redo path list change (Ctrl+Y / Ctrl+Shift+Z)");
  m_redoBtn->setEnabled(false);
  connect(m_redoBtn, &QPushButton::clicked, this, &MainWindow::redo);
  filterBar->addWidget(m_redoBtn);

  connect(m_undoStack, &QUndoStack::canUndoChanged, m_undoBtn, &QPushButton::setEnabled);
  connect(m_undoStack, &QUndoStack::canRedoChanged, m_redoBtn, &QPushButton::setEnabled);

  auto *removeBtn = new QPushButton("Remove", centerPane);
  CommonUi::setTextStyle(removeBtn,
                         {CommonUi::ColorRole::ErrorText, CommonUi::FontScale::Base});
  connect(removeBtn, &QPushButton::clicked, this, &MainWindow::removeSelected);
  filterBar->addWidget(removeBtn);

  centerLayout->addLayout(filterBar);

  auto *manualAddBar = new QHBoxLayout();
  m_manualPathEdit = new QLineEdit(centerPane);
  m_manualPathEdit->setPlaceholderText("Add path manually (e.g. ~/Repos/myproject/src/lib.rs)...");
  m_manualPathEdit->installEventFilter(this);

  // Reads each directory synchronously, so every entry next to the one being
  // typed is offered, dot-directories included.
  m_pathCompleter = new PathCompleter(this);
  m_pathCompleter->attachTo(m_manualPathEdit);
  if (m_pathCompleter->popup()) {
    m_pathCompleter->popup()->installEventFilter(this);
  }

  connect(m_manualPathEdit, &QLineEdit::returnPressed, this, [this]() {
    QString p = m_manualPathEdit->text().trimmed();
    if (!p.isEmpty()) {
      addPaths({p});
      m_manualPathEdit->clear();
    }
  });
  manualAddBar->addWidget(m_manualPathEdit, 1);

  auto *manualAddBtn = new QPushButton("Add Path", centerPane);
  connect(manualAddBtn, &QPushButton::clicked, this, [this]() {
    QString p = m_manualPathEdit->text().trimmed();
    if (!p.isEmpty()) {
      addPaths({p});
      m_manualPathEdit->clear();
    }
  });
  manualAddBar->addWidget(manualAddBtn);
  centerLayout->addLayout(manualAddBar);

  auto *sortBar = new QHBoxLayout();
  sortBar->setSpacing(6);
  sortBar->addWidget(new QLabel("Sort:", centerPane));

  auto *sortPathBtn = new QPushButton("Full Path", centerPane);
  connect(sortPathBtn, &QPushButton::clicked, this, [this, sortPathBtn]() {
    bool asc = (m_model->sortMode() == SortMode::FullPath) ? !m_model->isSortAscending() : true;
    m_model->setSort(SortMode::FullPath, asc);
    sortPathBtn->setText(asc ? "Full Path ^" : "Full Path v");
  });
  sortBar->addWidget(sortPathBtn);

  auto *sortSizeBtn = new QPushButton("Size", centerPane);
  connect(sortSizeBtn, &QPushButton::clicked, this, [this, sortSizeBtn]() {
    bool asc = (m_model->sortMode() == SortMode::Size) ? !m_model->isSortAscending() : false;
    m_model->setSort(SortMode::Size, asc);
    sortSizeBtn->setText(asc ? "Size ^" : "Size (Largest)");
  });
  sortBar->addWidget(sortSizeBtn);

  auto *sortLinesBtn = new QPushButton("Lines", centerPane);
  connect(sortLinesBtn, &QPushButton::clicked, this, [this, sortLinesBtn]() {
    bool asc = (m_model->sortMode() == SortMode::LineCount) ? !m_model->isSortAscending() : false;
    m_model->setSort(SortMode::LineCount, asc);
    sortLinesBtn->setText(asc ? "Lines ^" : "Lines v");
  });
  sortBar->addWidget(sortLinesBtn);

  auto *sortNameBtn = new QPushButton("Name", centerPane);
  connect(sortNameBtn, &QPushButton::clicked, this, [this, sortNameBtn]() {
    bool asc = (m_model->sortMode() == SortMode::Basename) ? !m_model->isSortAscending() : true;
    m_model->setSort(SortMode::Basename, asc);
    sortNameBtn->setText(asc ? "Name ^" : "Name v");
  });
  sortBar->addWidget(sortNameBtn);

  sortBar->addStretch(1);
  auto *hintLabel = new QLabel(
      "Tab: autocomplete • Ctrl+Z/Y: undo/redo • Ctrl+C: copy • Ctrl+G: group", centerPane);
  CommonUi::setStyleVariant(hintLabel, CommonUi::StyleVariant::Hint);
  sortBar->addWidget(hintLabel);

  centerLayout->addLayout(sortBar);

  m_listView = new QListView(centerPane);
  m_listView->setModel(m_model);
  m_listView->setItemDelegate(new PathItemDelegate(this));
  m_listView->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_listView->installEventFilter(this);
  // Clicks land on the viewport, not on the view itself.
  m_listView->viewport()->installEventFilter(this);
  // Selection lives in the view's own selection model (so Ctrl/Shift clicking keeps
  // working); the controller only mirrors it to path keys for the rest of the app.
  m_extendedSelection = new CommonUi::ExtendedSelection(
      m_listView,
      [](const QModelIndex &index) {
        if (index.data(PathListModel::RowKindRole).toInt() == PathListModel::GroupRow) {
          return GROUP_KEY_PREFIX + index.data(PathListModel::GroupIdRole).toString();
        }
        return index.data(PathListModel::FullPathRole).toString();
      },
      this);
  connect(m_extendedSelection, &CommonUi::ExtendedSelection::selectedKeysChanged, this,
          &MainWindow::onSelectionChanged);
  connect(m_listView, &QListView::doubleClicked, this, &MainWindow::onPathDoubleClicked);
  m_listView->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_listView, &QWidget::customContextMenuRequested, this,
          &MainWindow::showPathListContextMenu);
  centerLayout->addWidget(m_listView, 1);

  // Generated command preview row below path list
  auto *commandBar = new QHBoxLayout();
  commandBar->setSpacing(6);
  auto *cmdLabel = new QLabel("Command:", centerPane);
  CommonUi::setTextStyle(cmdLabel, CommonUi::TextStyles::Section);
  commandBar->addWidget(cmdLabel);

  m_commandPreviewEdit = new QLineEdit(centerPane);
  m_commandPreviewEdit->setReadOnly(true);
  CommonUi::setTextStyle(
      m_commandPreviewEdit,
      {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs, false, true});
  commandBar->addWidget(m_commandPreviewEdit, 1);

  m_copyCommandBtn = new QPushButton("Copy", centerPane);
  m_copyCommandBtn->setCursor(Qt::PointingHandCursor);
  m_copyCommandBtn->setToolTip("Copy generated yek command to clipboard");
  connect(m_copyCommandBtn, &QPushButton::clicked, this, &MainWindow::copyGeneratedCommand);
  commandBar->addWidget(m_copyCommandBtn);

  centerLayout->addLayout(commandBar);

  splitter->addWidget(centerPane);
}

/// Presets, extra arguments and the collapsible output preview.
void MainWindow::setupRightPane(QSplitter *splitter) {
  // RIGHT: Presets & Previews
  auto *rightPane = new QWidget(splitter);
  rightPane->setMinimumWidth(280);
  rightPane->setMaximumWidth(450);
  auto *rightLayout = new QVBoxLayout(rightPane);
  rightLayout->setContentsMargins(6, 6, 6, 6);
  rightLayout->setSpacing(6);

  auto *presetsTitle = new QLabel("Presets", rightPane);
  CommonUi::setTextStyle(presetsTitle, CommonUi::TextStyles::Title);
  rightLayout->addWidget(presetsTitle);

  auto *presetBtnRow = new QHBoxLayout();
  m_savePresetBtn = new QPushButton("Save", rightPane);
  m_savePresetBtn->setToolTip("Save / override current preset (Ctrl+S)");
  CommonUi::setTextStyle(m_savePresetBtn,
                         {CommonUi::ColorRole::AccentText, CommonUi::FontScale::Base, true});
  connect(m_savePresetBtn, &QPushButton::clicked, this, &MainWindow::savePreset);
  presetBtnRow->addWidget(m_savePresetBtn);

  m_saveAsPresetBtn = new QPushButton("Save as...", rightPane);
  m_saveAsPresetBtn->setToolTip("Save as different preset (Ctrl+Shift+S)");
  CommonUi::setTextStyle(m_saveAsPresetBtn,
                         {CommonUi::ColorRole::AccentText, CommonUi::FontScale::Base});
  connect(m_saveAsPresetBtn, &QPushButton::clicked, this, &MainWindow::saveAsPreset);
  presetBtnRow->addWidget(m_saveAsPresetBtn);

  auto *delPresetBtn = new QPushButton("Delete", rightPane);
  delPresetBtn->setToolTip("Delete selected preset");
  CommonUi::setTextStyle(delPresetBtn,
                         {CommonUi::ColorRole::ErrorText, CommonUi::FontScale::Base});
  connect(delPresetBtn, &QPushButton::clicked, this, &MainWindow::deletePreset);
  presetBtnRow->addWidget(delPresetBtn);
  rightLayout->addLayout(presetBtnRow);

  m_presetsList = new QListWidget(rightPane);
  connect(m_presetsList, &QListWidget::itemDoubleClicked, this, &MainWindow::onPresetDoubleClicked);
  connect(m_presetsList, &QListWidget::itemActivated, this, &MainWindow::onPresetDoubleClicked);

  m_treePreviewEdit = new QPlainTextEdit(rightPane);
  m_treePreviewEdit->setReadOnly(true);
  CommonUi::setTextStyle(m_treePreviewEdit, CommonUi::TextStyles::Mono);

  // The presets list keeps its natural height; the tree preview gets whatever is left over
  m_rightSplitter = new CommonUi::GripSplitter(Qt::Vertical, rightPane);
  m_rightSplitter->addWidget(m_presetsList);
  m_rightSplitter->addWidget(m_treePreviewEdit);
  m_rightSplitter->setChildrenCollapsible(false);
  m_rightSplitter->setStretchFactor(0, 0);
  m_rightSplitter->setStretchFactor(1, 1);
  rightLayout->addWidget(m_rightSplitter, 1);

  populatePresetsList();

  m_customYekArgsEdit = new QLineEdit(m_config.customYekArgs, rightPane);
  m_customYekArgsEdit->setPlaceholderText("e.g. --tokens 32000");
  connect(m_customYekArgsEdit, &QLineEdit::textChanged, this, [this](const QString &t) {
    m_config.customYekArgs = t;
    saveConfig(m_config);
    updateGeneratedCommand();
  });
  rightLayout->addWidget(new CommonUi::FormField(
      QStringLiteral("Extra arguments (passed to yek):"), m_customYekArgsEdit, rightPane));

  m_outputToggleButton = new QPushButton(rightPane);
  m_outputToggleButton->setCheckable(true);
  m_outputToggleButton->setCursor(Qt::PointingHandCursor);
  m_outputToggleButton->setToolTip("Show/hide the last yek output");
  CommonUi::setStyleVariant(m_outputToggleButton, CommonUi::StyleVariant::Flat);
  m_outputToggleButton->setProperty("commonUiTextAlign", static_cast<int>(Qt::AlignLeft));
  CommonUi::setTextStyle(m_outputToggleButton,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Sm, true});
  connect(m_outputToggleButton, &QPushButton::toggled, this, &MainWindow::setOutputPaneExpanded);
  rightLayout->addWidget(m_outputToggleButton);

  m_outputPreviewEdit = new QPlainTextEdit(rightPane);
  m_outputPreviewEdit->setReadOnly(true);
  CommonUi::setTextStyle(m_outputPreviewEdit, CommonUi::TextStyles::Mono);
  rightLayout->addWidget(m_outputPreviewEdit, 1);

  // Collapsed by default so the presets list gets the vertical space
  setOutputPaneExpanded(false);

  splitter->addWidget(rightPane);
}

/// Status message, token count and selection statistics along the bottom.
void MainWindow::setupStatusBar(QVBoxLayout *rootLayout) {
  // Bottom status bar
  auto *bottomBar = new QWidget(this);
  CommonUi::setStyleVariant(bottomBar, CommonUi::StyleVariant::Panel);
  auto *bottomLayout = new QHBoxLayout(bottomBar);
  bottomLayout->setContentsMargins(8, 4, 8, 4);

  m_statusMessageLabel = new QLabel(bottomBar);
  bottomLayout->addWidget(m_statusMessageLabel);
  m_statusController = new CommonUi::StatusController(
      m_statusMessageLabel,
      CommonUi::TextStyle{CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs, true}, this);

  bottomLayout->addStretch(1);

  m_tokenLabel = new QLabel("Tokens: 0", bottomBar);
  CommonUi::setTextStyle(m_tokenLabel, CommonUi::TextStyles::Section);
  bottomLayout->addWidget(m_tokenLabel);

  m_selectionStatsLabel = new QLabel(bottomBar);
  CommonUi::setTextStyle(m_selectionStatsLabel, CommonUi::TextStyles::Caption);
  bottomLayout->addWidget(m_selectionStatsLabel);

  rootLayout->addWidget(bottomBar);
}

void MainWindow::setupShortcuts() {
  auto *shortcuts = new CommonUi::ShortcutMap(this);
  shortcuts->add(QKeySequence::Undo, [this]() { undo(); }, "Undo");
  shortcuts->add(QKeySequence("Ctrl+Shift+Z"), [this]() { redo(); }, "Redo");
  shortcuts->add(QKeySequence("Ctrl+Y"), [this]() { redo(); }, "Redo");
  shortcuts->add(QKeySequence("Ctrl+C"), [this]() { copySelectedPaths(); }, "Copy selected paths");
  shortcuts->add(QKeySequence("Ctrl+Return"), [this]() { runYekAndCopy(); }, "Run yek and copy");
  shortcuts->add(QKeySequence(Qt::Key_Delete), [this]() { removeSelected(); }, "Remove selected");
  shortcuts->add(QKeySequence("Ctrl+G"), [this]() { groupSelected(); }, "Group selected");
  shortcuts->add(QKeySequence("Ctrl+S"), [this]() { savePreset(); }, "Save preset");
  shortcuts->add(QKeySequence("Ctrl+Shift+S"), [this]() { saveAsPreset(); }, "Save preset as");
  shortcuts->add(
      QKeySequence("Ctrl+A"),
      [this]() {
        QSet<QString> all;
        for (const auto &it : m_model->items()) {
          all.insert(it.fullPath);
        }
        m_extendedSelection->setSelectedKeys(all);
      },
      "Select all");
  shortcuts->add(
      QKeySequence("F1"),
      [this, shortcuts]() { shortcuts->showHelpDialog(this, "Yek Prompt Shortcuts"); },
      "Keyboard shortcuts");
  shortcuts->add(QKeySequence("Ctrl+,"),
                 [this]() {
                   CommonUi::UiSettingsDialog dialog(QStringLiteral("yek-prompt"),
                                                     QStringLiteral("Yek Prompt Settings"), this);
                   dialog.exec();
                 },
                 "UI settings");
  // Dismissing a selection must not end the session, so closing takes a
  // second Escape.
  CommonUi::EscapeHandler::install(this,
                                   {.onSingleEscape =
                                        [this]() {
                                          if (!m_extendedSelection->selectedKeys().isEmpty()) {
                                            m_extendedSelection->clear();
                                            return true;
                                          }
                                          return false;
                                        },
                                    .onDoubleEscape = [this]() { close(); },
                                    .doubleEscapeTimeoutMs = 600});
}

void MainWindow::activateExisting() {
  CommonUi::SingleInstance::activateWindow(this);
}

void MainWindow::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  updateRightPaneSizes();
}

void MainWindow::setOutputPaneExpanded(bool expanded) {
  if (m_outputToggleButton) {
    const QSignalBlocker blocker(m_outputToggleButton);
    m_outputToggleButton->setChecked(expanded);
    m_outputToggleButton->setText(expanded ? "▾ Last Output / Preview" : "▸ Last Output / Preview");
  }
  if (m_outputPreviewEdit) {
    m_outputPreviewEdit->setVisible(expanded);
  }
}

void MainWindow::setStatus(const QString &text, bool isError) {
  if (isError) {
    m_statusController->showError(text, 0);
  } else {
    m_statusController->showSuccess(text, 0);
  }
}

void MainWindow::updateStatusBar() {
  int selCount = 0;
  quint64 selLines = 0;
  quint64 selSize = 0;

  for (const auto &it : m_model->items()) {
    if (m_selectedPaths.contains(it.fullPath)) {
      selCount++;
      selLines += it.lineCount.value_or(0);
      selSize += it.sizeBytes;
    }
  }

  m_selectionStatsLabel->setText(
      QString("Selected: %1 / %2 files  •  %3 lines  •  %4  •  %5 excluded")
          .arg(selCount)
          .arg(m_model->items().size())
          .arg(selLines)
          .arg(CommonUi::PathUtils::formatBytes(selSize))
          .arg(m_excludedPaths.size()));
}

void MainWindow::setActiveTreeRoot(const QString &path) {
  QFileInfo fi(path);
  QString root = fi.isDir() ? path : fi.absolutePath();
  if (root.isEmpty()) {
    root = path;
  }

  m_activeTreeRoot = root;
  m_model->setActiveTreeRoot(m_activeTreeRoot);

  QFileInfo rfi(root);
  QString disp = rfi.fileName().isEmpty() ? root : rfi.fileName();
  m_treeRootLabel->setText(QString("Root: %1\n%2").arg(disp, CommonUi::PathUtils::toDisplay(root)));

  rebuildExplorerTree();
}

void MainWindow::rebuildExplorerTree() {
  if (!m_explorerTree) {
    return;
  }

  if (m_activeTreeRoot.isEmpty() || !QDir(m_activeTreeRoot).exists()) {
    m_explorerTree->setRootPaths({});
    m_ignorePatternsEdit->clear();
    return;
  }

  m_explorerTree->setUncheckedPaths(m_excludedPaths);
  m_explorerTree->setRootPath(m_activeTreeRoot);
  applyExplorerStyles();
  updateIgnorePatterns();
}

void MainWindow::applyExplorerStyles() {
  if (m_explorerTree) {
    m_explorerTree->refreshStyles();
  }
}

void MainWindow::updateIgnorePatterns() {
  QStringList targetPaths;
  if (!m_selectedPaths.isEmpty()) {
    targetPaths = m_selectedPaths.values();
  } else {
    for (const auto &it : m_model->items()) {
      targetPaths.append(it.fullPath);
    }
  }

  const QStringList ignorePatterns =
      CommonUi::TreeUtils::buildIgnorePatterns(targetPaths, m_excludedPaths);
  m_ignorePatternsEdit->setPlainText(ignorePatterns.join("\n"));
}

void MainWindow::onExplorerPathChecked(const QString &path, bool checked) {
  if (path.isEmpty()) {
    return;
  }
  if (checked) {
    m_excludedPaths.remove(path);
  } else {
    m_excludedPaths.insert(path);
  }

  applyExplorerStyles();
  updateIgnorePatterns();
  updateGeneratedCommand();
  updateStatusBar();
  scheduleTokenCount();
}

void MainWindow::showTreeContextMenu(const QString &path, const QPoint &globalPos) {
  if (path.isEmpty()) {
    return;
  }

  QMenu menu(this);
  QAction *addAction = menu.addAction("Add to path list");
  // Already listed paths have nothing to add.
  addAction->setEnabled(!m_model->containsPath(path));

  if (menu.exec(globalPos) != addAction) {
    return;
  }

  addPaths({path});
  setStatus(QString("Added %1").arg(CommonUi::PathUtils::toDisplay(path)), false);
}

void MainWindow::updateTreePreview() {
  QList<QPair<QString, bool>> targets;
  if (!m_selectedPaths.isEmpty()) {
    for (const auto &it : m_model->items()) {
      if (m_selectedPaths.contains(it.fullPath)) {
        targets.append({it.fullPath, it.isDir});
      }
    }
  } else {
    for (const auto &it : m_model->items()) {
      targets.append({it.fullPath, it.isDir});
    }
  }
  m_treePreviewEdit->setPlainText(CommonUi::TreeUtils::buildAsciiTree(targets));
  updateRightPaneSizes();
}

QString MainWindow::buildGeneratedCommand() const {
  QStringList targetPaths;
  if (!m_selectedPaths.isEmpty()) {
    targetPaths = m_selectedPaths.values();
  } else {
    for (const auto &it : m_model->items()) {
      targetPaths.append(it.fullPath);
    }
  }

  if (targetPaths.isEmpty()) {
    return QString();
  }

  std::sort(targetPaths.begin(), targetPaths.end());

  QStringList ignorePatterns = CommonUi::TreeUtils::buildIgnorePatterns(targetPaths, m_excludedPaths);

  QStringList cmdParts;
  cmdParts.append("yek");

  QString extra = m_config.customYekArgs.trimmed();
  if (!extra.isEmpty()) {
    cmdParts.append(extra);
  }

  if (!ignorePatterns.isEmpty()) {
    cmdParts.append("--ignore-patterns");
    for (const QString &pat : ignorePatterns) {
      cmdParts.append(QString("\"%1\"").arg(pat));
    }
  }

  for (const QString &p : targetPaths) {
    if (p.contains(' ')) {
      cmdParts.append(QString("\"%1\"").arg(p));
    } else {
      cmdParts.append(p);
    }
  }

  return cmdParts.join(" ");
}

void MainWindow::updateGeneratedCommand() {
  QString cmd = buildGeneratedCommand();
  m_commandPreviewEdit->setText(cmd);
  m_commandPreviewEdit->setToolTip(cmd);
  m_copyCommandBtn->setEnabled(!cmd.isEmpty());
}

void MainWindow::copyGeneratedCommand() {
  QString cmd = buildGeneratedCommand();
  if (!cmd.isEmpty()) {
    copyToClipboard(cmd);
    setStatus("Copied command to clipboard", false);
  }
}

QStringList MainWindow::currentPaths() const {
  QStringList paths;
  paths.reserve(m_model->items().size());
  for (const auto &it : m_model->items()) {
    paths.append(it.fullPath);
  }
  return paths;
}

void MainWindow::pushUndoCommand(const QStringList &oldPaths, const QList<PathGroup> &oldGroups,
                                 const QStringList &newPaths, const QList<PathGroup> &newGroups,
                                 const QString &text) {
  if (oldPaths == newPaths && oldGroups.size() == newGroups.size()) {
    bool groupsEqual = true;
    for (int i = 0; i < oldGroups.size(); ++i) {
      if (oldGroups[i].id != newGroups[i].id || oldGroups[i].paths != newGroups[i].paths ||
          oldGroups[i].name != newGroups[i].name) {
        groupsEqual = false;
        break;
      }
    }
    if (groupsEqual) {
      return;
    }
  }

  const PathListSnapshot before{oldPaths, oldGroups};
  const PathListSnapshot after{newPaths, newGroups};
  m_undoStack->push(new CommonUi::SnapshotUndoCommand<PathListSnapshot>(
      before, after,
      [this](const PathListSnapshot &state) {
        restorePathState(state.paths, state.groups);
        setStatus(QString("Path list: %1").arg(state.paths.size()), false);
      },
      text));
}

void MainWindow::restorePathState(const QStringList &paths, const QList<PathGroup> &groups) {
  QHash<QString, PathItem> existing;
  for (const auto &it : m_model->items()) {
    existing.insert(it.fullPath, it);
  }

  QList<PathItem> newItems;
  newItems.reserve(paths.size());
  for (const QString &p : paths) {
    auto it = existing.find(p);
    if (it != existing.end()) {
      newItems.append(it.value());
    } else {
      auto inspected = inspectPath(p);
      if (inspected.has_value()) {
        newItems.append(inspected.value());
      }
    }
  }

  m_model->setItems(newItems);
  m_model->setGroups(groups);

  QSet<QString> validSelection;
  for (const QString &sel : m_selectedPaths) {
    if (m_model->containsPath(sel)) {
      validSelection.insert(sel);
    }
  }
  m_extendedSelection->setSelectedKeys(validSelection);

  syncKnownPaths();
  syncGroupsToConfig();
  updateTreePreview();
  updateGeneratedCommand();
  updateStatusBar();
  scheduleTokenCount();

  if (m_activeTreeRoot.isEmpty() || !m_model->containsPath(m_activeTreeRoot)) {
    if (!m_model->items().isEmpty()) {
      setActiveTreeRoot(m_model->items().first().fullPath);
    } else {
      m_activeTreeRoot.clear();
      rebuildExplorerTree();
    }
  }
}

void MainWindow::undo() {
  if (m_undoStack && m_undoStack->canUndo()) {
    m_undoStack->undo();
  } else {
    setStatus("Nothing to undo", false);
  }
}

void MainWindow::redo() {
  if (m_undoStack && m_undoStack->canRedo()) {
    m_undoStack->redo();
  } else {
    setStatus("Nothing to redo", false);
  }
}

void MainWindow::addPaths(const QStringList &rawPaths) {
  const QStringList oldPaths = currentPaths();
  const QList<PathGroup> oldGroups = m_model->groups();

  bool addedAny = false;
  for (const QString &p : rawPaths) {
    QString canon = expandPath(p);
    if (canon.isEmpty())
      continue;
    if (!m_model->containsPath(canon)) {
      m_model->addPath(canon, /*markAsNew=*/true);
      addedAny = true;
    }
  }

  if (addedAny) {
    syncKnownPaths();
    updateTreePreview();
    updateGeneratedCommand();
    if (m_activeTreeRoot.isEmpty() && !m_model->items().isEmpty()) {
      setActiveTreeRoot(m_model->items().first().fullPath);
    }
    updateStatusBar();

    const QStringList newPaths = currentPaths();
    pushUndoCommand(oldPaths, oldGroups, newPaths, m_model->groups(),
                    QString("Add %1 path(s)").arg(newPaths.size() - oldPaths.size()));
  }
}

void MainWindow::removeSelected() {
  if (m_selectedPaths.isEmpty()) {
    return;
  }
  const QStringList oldPaths = currentPaths();
  const QList<PathGroup> oldGroups = m_model->groups();
  const int removedCount = m_selectedPaths.size();

  m_model->removePaths(m_selectedPaths);
  m_extendedSelection->clear();
  m_selectedPaths.clear();
  m_lastClickedRow = -1;
  syncKnownPaths();
  updateTreePreview();
  updateGeneratedCommand();

  if (!m_activeTreeRoot.isEmpty() && !m_model->containsPath(m_activeTreeRoot)) {
    if (!m_model->items().isEmpty()) {
      setActiveTreeRoot(m_model->items().first().fullPath);
    } else {
      m_activeTreeRoot.clear();
      rebuildExplorerTree();
    }
  }
  setStatus(QString("Removed %1 item(s)").arg(removedCount), false);
  updateStatusBar();
  scheduleTokenCount();

  pushUndoCommand(oldPaths, oldGroups, currentPaths(), m_model->groups(),
                  QString("Remove %1 path(s)").arg(removedCount));
}

void MainWindow::copyToClipboard(const QString &text) {
  CommonUi::Clipboard::copyText(text);
}

void MainWindow::copySelectedPaths() {
  QStringList paths;
  if (!m_selectedPaths.isEmpty()) {
    paths = m_selectedPaths.values();
  } else if (m_lastClickedRow >= 0) {
    const PathItem *it = m_model->itemAt(m_lastClickedRow);
    if (it) {
      paths.append(it->fullPath);
    } else {
      paths = m_model->pathsOfGroup(m_model->groupIdAtRow(m_lastClickedRow));
    }
  }

  if (paths.isEmpty()) {
    return;
  }

  copyToClipboard(paths.join("\n"));
  setStatus(QString("Copied %1 path(s) to clipboard").arg(paths.size()), false);
}

void MainWindow::runYekAndCopy() {
  if (m_isRunning) {
    return;
  }

  QStringList targetPaths;
  if (!m_selectedPaths.isEmpty()) {
    targetPaths = m_selectedPaths.values();
  } else {
    for (const auto &it : m_model->items()) {
      targetPaths.append(it.fullPath);
    }
  }

  if (targetPaths.isEmpty()) {
    setStatus("No paths selected or added to run yek on", true);
    return;
  }

  std::sort(targetPaths.begin(), targetPaths.end());

  QStringList ignorePatterns = CommonUi::TreeUtils::buildIgnorePatterns(targetPaths, m_excludedPaths);

  m_isRunning = true;
  m_runYekBtn->setEnabled(false);
  setStatus("Running yek...", false);
  m_outputPreviewEdit->setPlainText("Running yek...");

  QStringList args;

  QString extra = m_config.customYekArgs.trimmed();
  if (!extra.isEmpty()) {
    args.append(extra.split(' ', Qt::SkipEmptyParts));
  }

  if (!ignorePatterns.isEmpty()) {
    args.append("--ignore-patterns");
    args.append(ignorePatterns);
  }

  args.append(targetPaths);

  m_lastRunTargetPaths = targetPaths;
  m_lastRunIgnorePatterns = ignorePatterns;

  // The process is owned by this window, so closing the window while yek is
  // still running kills it; no timeout since large trees can take a while.
  CommonUi::ProcessRunner::runAsync(
      this, QStringLiteral("yek"), args, 0,
      [this](const CommonUi::ProcessResult &result) { onYekFinished(result); });
}

void MainWindow::onYekFinished(const CommonUi::ProcessResult &result) {
  m_isRunning = false;
  m_runYekBtn->setEnabled(true);

  if (!result.started) {
    m_outputPreviewEdit->setPlainText(result.errorString);
    setOutputPaneExpanded(true);
    setStatus(QString("Failed to start 'yek': %1").arg(result.errorString), true);
    return;
  }
  if (result.timedOut) {
    m_outputPreviewEdit->setPlainText(result.standardError);
    setOutputPaneExpanded(true);
    setStatus("yek timed out", true);
    return;
  }

  const QString stdoutStr = QString::fromUtf8(result.standardOutput);
  const QString stderrStr = result.standardError;

  if (result.exitCode == 0) {
    if (stdoutStr.length() > 8000) {
      m_outputPreviewEdit->setPlainText(QString("%1\n\n... (truncated preview, total %2 chars)")
                                            .arg(stdoutStr.left(8000))
                                            .arg(stdoutStr.length()));
    } else {
      m_outputPreviewEdit->setPlainText(stdoutStr);
    }

    copyToClipboard(stdoutStr);

    int lineCount = stdoutStr.split('\n').size();
    int charCount = stdoutStr.length();
    QString ignoreNote = !m_lastRunIgnorePatterns.isEmpty()
                             ? QString(" (%1 ignored patterns)").arg(m_lastRunIgnorePatterns.size())
                             : QString();

    setStatus(QString("Ran yek on %1 paths%2. %3 lines (%4 chars). Copied to clipboard!")
                  .arg(m_lastRunTargetPaths.size())
                  .arg(ignoreNote)
                  .arg(lineCount)
                  .arg(charCount),
              false);

    if (m_tokenDebounceTimer) {
      m_tokenDebounceTimer->stop();
    }
    if (m_tokenLabel) {
      m_tokenLabel->setText("Tokens: Calculating...");
    }
    runTokenCounter(stdoutStr, m_tokenRunGeneration);
  } else {
    m_outputPreviewEdit->setPlainText(stderrStr);
    setOutputPaneExpanded(true);
    setStatus(QString("yek failed: %1").arg(stderrStr.trimmed()), true);
  }
}

void MainWindow::syncKnownPaths() {
  QStringList list;
  for (const auto &it : m_model->items()) {
    list.append(it.fullPath);
  }
  m_config.knownPaths = list;
  saveConfig(m_config);
}

void MainWindow::openFilePicker() {
  QStringList files =
      QFileDialog::getOpenFileNames(this, "Select Files to Add", QDir::currentPath());
  if (!files.isEmpty()) {
    addPaths(files);
  }
}

void MainWindow::openFolderPicker() {
  QString dir =
      QFileDialog::getExistingDirectory(this, "Select Folder to Add", QDir::currentPath());
  if (!dir.isEmpty()) {
    addPaths({dir});
  }
}

void MainWindow::pasteFromClipboard() {
  QString text = QApplication::clipboard()->text();
  QStringList lines = text.split('\n', Qt::SkipEmptyParts);
  QStringList clean;
  for (QString l : lines) {
    l = l.trimmed();
    if (!l.isEmpty()) {
      clean.append(l);
    }
  }
  addPaths(clean);
}

void MainWindow::onSelectionChanged() {
  const QSet<QString> keys = m_extendedSelection->selectedKeys();

  QSet<QString> selectedPaths;
  bool hadGroupKey = false;
  for (const QString &key : keys) {
    if (key.startsWith(GROUP_KEY_PREFIX)) {
      hadGroupKey = true;
      const QStringList members = m_model->pathsOfGroup(key.mid(GROUP_KEY_PREFIX.size()));
      for (const QString &member : members) {
        selectedPaths.insert(member);
      }
    } else if (!key.isEmpty()) {
      selectedPaths.insert(key);
    }
  }

  if (hadGroupKey) {
    // A group row stands for its members: swap the group key for their paths,
    // so a later Ctrl+click on one member can partially deselect the group.
    m_extendedSelection->setSelectedKeys(selectedPaths);
    return;
  }

  m_selectedPaths = selectedPaths;
  m_model->setSelectedPaths(m_selectedPaths);

  QModelIndex cur = m_listView->currentIndex();
  if (cur.isValid()) {
    m_lastClickedRow = cur.row();
    const PathItem *it = m_model->itemAt(cur.row());
    if (it) {
      setActiveTreeRoot(it->fullPath);
    }
  }
  updateTreePreview();
  updateGeneratedCommand();
  updateStatusBar();
  scheduleTokenCount();
}

void MainWindow::scheduleTokenCount() {
  cancelTokenCounting();

  if (m_selectedPaths.isEmpty()) {
    if (m_tokenLabel) {
      m_tokenLabel->setText("Tokens: 0");
      m_tokenLabel->setToolTip(QString());
    }
    return;
  }

  if (m_tokenLabel) {
    m_tokenLabel->setText("Tokens: Calculating...");
    m_tokenLabel->setToolTip(QString());
  }
  if (m_tokenDebounceTimer) {
    m_tokenDebounceTimer->start(2000);
  }
}

void MainWindow::cancelTokenCounting() {
  if (m_tokenDebounceTimer) {
    m_tokenDebounceTimer->stop();
  }
  ++m_tokenRunGeneration;
}

void MainWindow::runTokenYek() {
  cancelTokenCounting();

  if (m_selectedPaths.isEmpty()) {
    if (m_tokenLabel) {
      m_tokenLabel->setText("Tokens: 0");
      m_tokenLabel->setToolTip(QString());
    }
    return;
  }

  QStringList targetPaths = m_selectedPaths.values();
  std::sort(targetPaths.begin(), targetPaths.end());

  QStringList ignorePatterns = CommonUi::TreeUtils::buildIgnorePatterns(targetPaths, m_excludedPaths);

  QStringList args;
  QString extra = m_config.customYekArgs.trimmed();
  if (!extra.isEmpty()) {
    args.append(extra.split(' ', Qt::SkipEmptyParts));
  }
  if (!ignorePatterns.isEmpty()) {
    args.append("--ignore-patterns");
    args.append(ignorePatterns);
  }
  args.append(targetPaths);

  const quint64 generation = m_tokenRunGeneration;
  CommonUi::ProcessRunner::runAsync(
      this, QStringLiteral("yek"), args, 0,
      [this, generation](const CommonUi::ProcessResult &result) {
        if (generation != m_tokenRunGeneration) {
          return;
        }
        if (!result.started || result.exitCode != 0) {
          if (m_tokenLabel) {
            m_tokenLabel->setText("Tokens: Error");
            m_tokenLabel->setToolTip(result.started ? "yek failed during token counting"
                                                    : "Failed to start yek for token counting");
          }
          return;
        }

        const QString stdoutStr = QString::fromUtf8(result.standardOutput);
        if (stdoutStr.isEmpty()) {
          if (m_tokenLabel) {
            m_tokenLabel->setText("Tokens: 0");
            m_tokenLabel->setToolTip(QString());
          }
          return;
        }

        runTokenCounter(stdoutStr, generation);
      });
}

void MainWindow::runTokenCounter(const QString &text, quint64 generation) {
  const QString script = tokenCounterScriptPath();
  if (script.isEmpty()) {
    onTokenCountError(QStringLiteral("token_counter.py not found in PATH or ~/.local/bin"));
    return;
  }

  const bool viaUv = !QStandardPaths::findExecutable(QStringLiteral("uv")).isEmpty();
  runTokenCounterProcess(text, generation, script, viaUv);
}

void MainWindow::runTokenCounterProcess(const QString &text, quint64 generation,
                                        const QString &script, bool viaUv) {
  QString program = script;
  QStringList args;
  if (viaUv) {
    program = QStandardPaths::findExecutable(QStringLiteral("uv"));
    args << QStringLiteral("run") << script;
  }

  CommonUi::ProcessRunner::runAsync(
      this, program, args, 60000,
      [this, generation, text, script, viaUv](const CommonUi::ProcessResult &result) {
        if (generation != m_tokenRunGeneration) {
          return;
        }
        if (!result.started) {
          if (viaUv) {
            runTokenCounterProcess(text, generation, script, false);
            return;
          }
          onTokenCountError(QStringLiteral("Failed to start token counter: ") + result.errorString);
          return;
        }
        if (result.timedOut) {
          onTokenCountError(QStringLiteral("Token counter timed out after 60000 ms"));
          return;
        }
        if (result.exitCode != 0) {
          const QString err = result.standardError.trimmed();
          onTokenCountError(err.isEmpty() ? QStringLiteral("Token script failed") : err);
          return;
        }

        const QString out = QString::fromUtf8(result.standardOutput);
        const int tokens = TokenCount::parseGeminiTokens(out);
        if (tokens < 0) {
          onTokenCountError(QStringLiteral("Could not parse token count output: ") + out.trimmed());
          return;
        }
        onTokenCountUpdated(tokens);
      },
      QProcessEnvironment(), text.toUtf8());
}

void MainWindow::onTokenCountUpdated(int tokens) {
  if (m_tokenLabel) {
    m_tokenLabel->setText(QString("Tokens: %1").arg(tokens));
    m_tokenLabel->setToolTip(QString("%1 tokens (Gemini)").arg(tokens));
  }
}

void MainWindow::onTokenCountError(const QString &error) {
  if (m_tokenLabel) {
    m_tokenLabel->setText("Tokens: Error");
    m_tokenLabel->setToolTip(error);
  }
}

void MainWindow::onPathDoubleClicked(const QModelIndex &index) {
  if (index.data(PathListModel::RowKindRole).toInt() == PathListModel::GroupRow) {
    toggleGroupExpanded(index.data(PathListModel::GroupIdRole).toString());
    return;
  }

  const PathItem *it = m_model->itemAt(index.row());
  if (it) {
    setActiveTreeRoot(it->fullPath);
  }
}

void MainWindow::groupSelected() {
  if (m_selectedPaths.isEmpty()) {
    setStatus("Select the paths to group first", true);
    return;
  }

  const QStringList oldPaths = currentPaths();
  const QList<PathGroup> oldGroups = m_model->groups();
  const int groupedCount = static_cast<int>(m_selectedPaths.size());
  const QString groupId = m_model->createGroup(m_selectedPaths);
  if (groupId.isEmpty()) {
    setStatus("Nothing to group", true);
    return;
  }

  // createGroup() starts the group collapsed, which is the point: the rows it
  // replaced are now one line. The members stay selected, so generation and
  // presets still see them.
  setStatus(QString("Grouped %1 path(s)").arg(groupedCount), false);
  updateStatusBar();

  pushUndoCommand(oldPaths, oldGroups, currentPaths(), m_model->groups(),
                  QString("Group %1 path(s)").arg(groupedCount));
}

void MainWindow::ungroupGroup(const QString &groupId) {
  if (groupId.isEmpty()) {
    return;
  }

  const QStringList oldPaths = currentPaths();
  const QList<PathGroup> oldGroups = m_model->groups();
  const QStringList members = m_model->pathsOfGroup(groupId);
  // The model reset re-applies the selected paths, which are ungrouped rows now.
  m_model->removeGroup(groupId);
  setStatus(QString("Ungrouped %1 path(s)").arg(members.size()), false);
  updateStatusBar();

  pushUndoCommand(oldPaths, oldGroups, currentPaths(), m_model->groups(),
                  QString("Ungroup %1 path(s)").arg(members.size()));
}

void MainWindow::setGroupExpanded(const QString &groupId, bool expanded) {
  m_model->setGroupExpanded(groupId, expanded);
}

void MainWindow::toggleGroupExpanded(const QString &groupId) {
  if (groupId.isEmpty()) {
    return;
  }
  setGroupExpanded(groupId, !m_model->isGroupExpanded(groupId));
}

void MainWindow::syncGroupsToConfig() {
  m_config.groups = m_model->groups();
  saveConfig(m_config);
}

void MainWindow::handlePathEditEnter() {
  if (!m_pathCompleter || !m_manualPathEdit) {
    return;
  }

  const QModelIndex cur = m_pathCompleter->popup()->currentIndex();
  QString completion;
  if (cur.isValid()) {
    m_pathCompleter->setCurrentRow(cur.row());
    completion = m_pathCompleter->currentCompletion();
  } else if (m_pathCompleter->completionCount() > 0) {
    m_pathCompleter->setCurrentRow(0);
    completion = m_pathCompleter->currentCompletion();
  } else {
    completion = m_manualPathEdit->text();
  }

  const QString currentText = m_manualPathEdit->text();

  if (completion == currentText && !completion.endsWith('/')) {
    m_pathCompleter->popup()->hide();
    QString p = currentText.trimmed();
    if (!p.isEmpty()) {
      addPaths({p});
      m_manualPathEdit->clear();
    }
    return;
  }

  if (!completion.isEmpty()) {
    m_manualPathEdit->setText(completion);
    m_pathCompleter->refreshForText(completion);
    if (completion.endsWith('/')) {
      m_pathCompleter->complete();
    } else {
      m_pathCompleter->popup()->hide();
    }
  }
}

void MainWindow::showPathListContextMenu(const QPoint &pos) {
  const QModelIndex clicked = m_listView->indexAt(pos);
  const QString groupId = clicked.isValid() ? m_model->groupIdAtRow(clicked.row()) : QString();
  const bool isGroupRow = clicked.isValid() && clicked.data(PathListModel::RowKindRole).toInt() ==
                                                   PathListModel::GroupRow;

  QMenu menu(this);

  QAction *groupAction = menu.addAction("Group selected");
  groupAction->setShortcut(QKeySequence("Ctrl+G"));
  groupAction->setEnabled(!m_selectedPaths.isEmpty());

  QAction *ungroupAction = menu.addAction("Ungroup");
  ungroupAction->setEnabled(!groupId.isEmpty());

  QAction *expandAction = nullptr;
  QAction *collapseAction = nullptr;
  if (isGroupRow) {
    menu.addSeparator();
    const bool expanded = clicked.data(PathListModel::GroupExpandedRole).toBool();
    expandAction = menu.addAction("Expand");
    expandAction->setEnabled(!expanded);
    collapseAction = menu.addAction("Collapse");
    collapseAction->setEnabled(expanded);
  }

  QAction *chosen = menu.exec(m_listView->viewport()->mapToGlobal(pos));
  if (!chosen) {
    return;
  }
  if (chosen == groupAction) {
    groupSelected();
  } else if (chosen == ungroupAction) {
    ungroupGroup(groupId);
  } else if (chosen == expandAction) {
    setGroupExpanded(groupId, true);
  } else if (chosen == collapseAction) {
    setGroupExpanded(groupId, false);
  }
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_manualPathEdit || (m_pathCompleter && watched == m_pathCompleter->popup())) {
    if (event->type() == QEvent::KeyPress) {
      auto *ke = static_cast<QKeyEvent *>(event);
      if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
        if (m_pathCompleter && m_pathCompleter->popup()->isVisible()) {
          handlePathEditEnter();
          return true;
        }
      }
      if (m_manualPathEdit->text().isEmpty()) {
        if (ke->matches(QKeySequence::Undo)) {
          undo();
          return true;
        }
        if (ke->matches(QKeySequence::Redo) ||
            (ke->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier) &&
             ke->key() == Qt::Key_Z) ||
            (ke->modifiers() == Qt::ControlModifier && ke->key() == Qt::Key_Y)) {
          redo();
          return true;
        }
      }
    }
  }

  const bool onListKeyPress = watched == m_listView && event->type() == QEvent::KeyPress;
  const bool onListPress =
      watched == m_listView->viewport() && event->type() == QEvent::MouseButtonPress;
  const bool onListRelease =
      watched == m_listView->viewport() && event->type() == QEvent::MouseButtonRelease;

  if (!onListKeyPress && !onListPress && !onListRelease) {
    return QWidget::eventFilter(watched, event);
  }

  if (onListKeyPress) {
    auto *ke = static_cast<QKeyEvent *>(event);
    if (ke->matches(QKeySequence::Undo)) {
      undo();
      return true;
    }
    if (ke->matches(QKeySequence::Redo) ||
        (ke->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier) && ke->key() == Qt::Key_Z) ||
        (ke->modifiers() == Qt::ControlModifier && ke->key() == Qt::Key_Y)) {
      redo();
      return true;
    }
    if (ke->key() == Qt::Key_Delete) {
      removeSelected();
      return true;
    }
    // Left/Right fold and unfold a group row, like a tree view.
    if (ke->key() == Qt::Key_Left || ke->key() == Qt::Key_Right) {
      const QModelIndex current = m_listView->currentIndex();
      if (current.isValid() &&
          current.data(PathListModel::RowKindRole).toInt() == PathListModel::GroupRow) {
        setGroupExpanded(current.data(PathListModel::GroupIdRole).toString(),
                         ke->key() == Qt::Key_Right);
        return true;
      }
    }
    return QWidget::eventFilter(watched, event);
  }

  // Intercept LeftButton release so Qt's QListView default handler never clears/resets selection on release
  if (onListRelease) {
    auto *me = static_cast<QMouseEvent *>(event);
    if (me->button() == Qt::LeftButton) {
      return true;
    }
    return QWidget::eventFilter(watched, event);
  }

  if (onListPress) {
    auto *me = static_cast<QMouseEvent *>(event);
    if (me->button() == Qt::RightButton) {
      // Keep the context menu's row in sync with the current row it acts on.
      const QModelIndex index = m_listView->indexAt(me->position().toPoint());
      if (index.isValid()) {
        m_listView->setCurrentIndex(index);
      }
      return QWidget::eventFilter(watched, event);
    }

    if (me->button() == Qt::LeftButton) {
      const QModelIndex index = m_listView->indexAt(me->position().toPoint());
      if (!index.isValid()) {
        return QWidget::eventFilter(watched, event);
      }

      // Check for group row chevron first
      if (index.data(PathListModel::RowKindRole).toInt() == PathListModel::GroupRow) {
        const QString groupId = index.data(PathListModel::GroupIdRole).toString();
        const QRect rect = m_listView->visualRect(index);

        // The chevron is the accordion handle: fold without reselecting.
        if (me->position().x() <= rect.left() + GROUP_CHEVRON_WIDTH) {
          toggleGroupExpanded(groupId);
          m_listView->setCurrentIndex(index);
          return true;
        }
      }

      // Shift+click: range (de)selection
      if (me->modifiers() & Qt::ShiftModifier) {
        const int anchorRow = (m_lastClickedRow >= 0 && m_lastClickedRow < m_model->rowCount())
                                  ? m_lastClickedRow
                                  : (m_listView->currentIndex().isValid()
                                         ? m_listView->currentIndex().row()
                                         : index.row());
        const int fromRow = qMin(anchorRow, index.row());
        const int toRow = qMax(anchorRow, index.row());

        bool selecting = true;
        if (index.data(PathListModel::RowKindRole).toInt() == PathListModel::GroupRow) {
          selecting = !index.data(PathListModel::IsSelectedRole).toBool();
        } else {
          const PathItem *item = m_model->itemAt(index.row());
          if (item) {
            selecting = !m_selectedPaths.contains(item->fullPath);
          }
        }

        QSet<QString> keys = m_extendedSelection->selectedKeys();
        for (int r = fromRow; r <= toRow; ++r) {
          const QModelIndex rIdx = m_model->index(r, 0);
          if (rIdx.data(PathListModel::RowKindRole).toInt() == PathListModel::GroupRow) {
            const QString gId = rIdx.data(PathListModel::GroupIdRole).toString();
            for (const QString &p : m_model->pathsOfGroup(gId)) {
              if (selecting) {
                keys.insert(p);
              } else {
                keys.remove(p);
              }
            }
          } else {
            const QString p = m_model->pathAt(r);
            if (!p.isEmpty()) {
              if (selecting) {
                keys.insert(p);
              } else {
                keys.remove(p);
              }
            }
          }
        }

        m_listView->setCurrentIndex(index);
        m_lastClickedRow = index.row();
        m_extendedSelection->setSelectedKeys(keys);

        const PathItem *targetItem = m_model->itemAt(index.row());
        if (targetItem) {
          setActiveTreeRoot(targetItem->fullPath);
        }
        return true;
      }

      // Single click without Shift (whether Ctrl is held or not):
      // Accumulate / toggle clicked item without requiring Ctrl.
      if (index.data(PathListModel::RowKindRole).toInt() == PathListModel::GroupRow) {
        const QString groupId = index.data(PathListModel::GroupIdRole).toString();
        const bool fullySelected = index.data(PathListModel::IsSelectedRole).toBool();
        QSet<QString> keys = m_extendedSelection->selectedKeys();
        const QStringList members = m_model->pathsOfGroup(groupId);

        if (fullySelected) {
          for (const QString &path : members) {
            keys.remove(path);
          }
        } else {
          for (const QString &path : members) {
            keys.insert(path);
          }
        }
        m_listView->setCurrentIndex(index);
        m_lastClickedRow = index.row();
        m_extendedSelection->setSelectedKeys(keys);
        return true;
      }

      const QString path = m_model->pathAt(index.row());
      if (!path.isEmpty()) {
        QSet<QString> keys = m_extendedSelection->selectedKeys();
        if (keys.contains(path)) {
          keys.remove(path);
        } else {
          keys.insert(path);
        }
        m_listView->setCurrentIndex(index);
        m_lastClickedRow = index.row();
        m_extendedSelection->setSelectedKeys(keys);
        setActiveTreeRoot(path);
        return true;
      }
    }
  }

  return QWidget::eventFilter(watched, event);
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event) {
  if (event->mimeData()->hasUrls() || event->mimeData()->hasText()) {
    event->acceptProposedAction();
  }
}

void MainWindow::dropEvent(QDropEvent *event) {
  QStringList paths;
  if (event->mimeData()->hasUrls()) {
    for (const QUrl &url : event->mimeData()->urls()) {
      if (url.isLocalFile()) {
        paths.append(url.toLocalFile());
      }
    }
  } else if (event->mimeData()->hasText()) {
    for (const QString &line : event->mimeData()->text().split('\n', Qt::SkipEmptyParts)) {
      paths.append(line.trimmed());
    }
  }
  if (!paths.isEmpty()) {
    addPaths(paths);
    event->acceptProposedAction();
  }
}
