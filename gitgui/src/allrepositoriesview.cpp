#include "allrepositoriesview.h"

#include "aggregategitdelegate.h"
#include "fileeditorpane.h"
#include "gitpatchbackup.h"
#include "gitquery.h"
#include "gitstatuswatcher.h"
#include "repositorypaths.h"
#include "revertbackupsdialog.h"
#include "sidebyside_diff_view.h"

#include <common-qt/compact_line_edit.h>
#include <common-qt/search_bar.h>
#include <common-qt/search_highlighter.h>
#include <common-qt/code_text_edit.h>
#include <common-qt/theme.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QCheckBox>
#include <QMenu>
#include <QItemSelectionModel>
#include <QPersistentModelIndex>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QSplitter>
#include <QTimer>
#include <QThread>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <utility>

namespace {

QSet<QString> expandedIdentities(QTreeView *view, QAbstractItemModel *model) {
  QSet<QString> expanded;
  std::function<void(const QModelIndex &)> visit = [&](const QModelIndex &parent) {
    for (int row = 0; row < model->rowCount(parent); ++row) {
      const QModelIndex index = model->index(row, 0, parent);
      if (view->isExpanded(index)) {
        expanded.insert(index.data(AggregateGitModel::IdentityRole).toString());
      }
      visit(index);
    }
  };
  visit({});
  return expanded;
}

} // namespace

AllRepositoriesView::AllRepositoriesView(const QString &initialPattern, QWidget *parent)
    : QWidget(parent) {
  m_diffCache.setSizeFunction(
      [](const QString &, const QString &diff) { return static_cast<qint64>(diff.size()) * 2; });
  m_diffCache.setByteBudget(32 * 1024 * 1024);
  m_imageDiffCache.setSizeFunction(
      [](const QString &, const ImageDiffLoadResult &result) {
        return static_cast<qint64>(result.data.oldImage.sizeInBytes()) +
               static_cast<qint64>(result.data.newImage.sizeInBytes()) +
               static_cast<qint64>(result.data.diffImage.sizeInBytes()) +
               static_cast<qint64>(result.error.size() + result.filePath.size() +
                                   result.oldLabel.size() + result.newLabel.size());
      });
  m_imageDiffCache.setByteBudget(160LL * 1024 * 1024);
  setupUi(initialPattern);
  ensureQueue();
}

AllRepositoriesView::~AllRepositoriesView() {
  if (m_allChangesContent) {
    m_allChangesContent->disableDiffDemand();
  }
  // The queues own thread pools, so they must be stopped explicitly: they are
  // not parented to the widget.
  if (m_imagePreviewQueue) {
    m_imagePreviewQueue->cancelAll();
    m_imagePreviewQueue.reset();
  }
  if (m_statusQueue) {
    m_statusQueue->cancelAll();
    delete m_statusQueue;
    m_statusQueue = nullptr;
  }
}

void AllRepositoriesView::setupUi(const QString &initialPattern) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(8);

  auto *header = new QHBoxLayout();
  auto *title = new QLabel(QStringLiteral("All repository changes"), this);
  CommonUi::setTextStyle(title,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Md, true});
  header->addWidget(title);
  m_searchBar = new CommonUi::SearchBar(this);
  m_searchBar->setObjectName(QStringLiteral("allRepositoriesSearch"));
  m_searchBar->setPlaceholderText(
      QStringLiteral("repo:dotfiles or a file path…"));
  m_searchBar->setGrammarPrefixes({QStringLiteral("repo:")});
  if (!initialPattern.isEmpty()) {
    m_searchBar->setText(initialPattern);
  }
  header->addWidget(m_searchBar, 1);
  m_revertBackupsButton = new CommonUi::SmallButton(QStringLiteral("Revert…"), this);
  m_revertBackupsButton->setObjectName(QStringLiteral("revertBackupsBtn"));
  m_revertBackupsButton->setToolTip(
      QStringLiteral("Restore changes from the stored git patch backups"));
  CommonUi::setStyleVariant(m_revertBackupsButton, CommonUi::StyleVariant::Muted);
  connect(m_revertBackupsButton, &QPushButton::clicked, this,
          &AllRepositoriesView::openRevertBackups);
  header->addWidget(m_revertBackupsButton);
  auto *refreshButton = new QPushButton(QStringLiteral("Refresh"), this);
  CommonUi::setStyleVariant(refreshButton, CommonUi::StyleVariant::Muted);
  connect(refreshButton, &QPushButton::clicked, this,
          [this]() { startRefresh(m_repositoryRoots); });
  header->addWidget(refreshButton);
  layout->addLayout(header);

  auto *splitter = new QSplitter(Qt::Horizontal, this);
  auto *treePane = new QWidget(splitter);
  auto *treeLayout = new QVBoxLayout(treePane);
  treeLayout->setContentsMargins(0, 0, 0, 0);
  treeLayout->setSpacing(4);

  auto *commitRow = new QHBoxLayout();
  commitRow->setSpacing(4);
  m_commitEdit = new CommonUi::CompactLineEdit(treePane);
  m_commitEdit->setObjectName(QStringLiteral("commitMessageEdit"));
  m_commitEdit->setPlaceholderText(QStringLiteral("Commit message…"));
  m_commitEdit->setClearButtonEnabled(true);
  connect(m_commitEdit, &QLineEdit::returnPressed, this,
          &AllRepositoriesView::commitStaged);
  connect(m_commitEdit, &QLineEdit::textChanged, this,
          [this]() { updateActionStates(); });
  commitRow->addWidget(m_commitEdit, 1);
  m_amendCheck = new QCheckBox(QStringLiteral("Amend"), treePane);
  m_amendCheck->setObjectName(QStringLiteral("amendCheckBox"));
  m_amendCheck->setToolTip(QStringLiteral("Amend the last commit"));
  connect(m_amendCheck, &QCheckBox::toggled, this, [this](bool) { updateActionStates(); });
  commitRow->addWidget(m_amendCheck);
  m_commitButton = new QPushButton(QStringLiteral("Commit"), treePane);
  m_commitButton->setObjectName(QStringLiteral("commitBtn"));
  m_commitButton->setCursor(Qt::PointingHandCursor);
  m_commitButton->setFixedHeight(CommonUi::smallControlHeight());
  CommonUi::setStyleVariant(m_commitButton, CommonUi::StyleVariant::Primary);
  connect(m_commitButton, &QPushButton::clicked, this, &AllRepositoriesView::commitStaged);
  commitRow->addWidget(m_commitButton);
  treeLayout->addLayout(commitRow);

  auto *fileActions = new QHBoxLayout();
  fileActions->setSpacing(4);
  m_stageButton = new CommonUi::SmallButton(QStringLiteral("Stage"), treePane);
  m_stageButton->setObjectName(QStringLiteral("stageFileBtn"));
  m_stageButton->setToolTip(QStringLiteral("Stage the selected file(s)"));
  CommonUi::setStyleVariant(m_stageButton, CommonUi::StyleVariant::Muted);
  connect(m_stageButton, &QPushButton::clicked, this,
          &AllRepositoriesView::stageSelectedFiles);
  fileActions->addWidget(m_stageButton);
  m_unstageButton = new CommonUi::SmallButton(QStringLiteral("Unstage"), treePane);
  m_unstageButton->setObjectName(QStringLiteral("unstageFileBtn"));
  m_unstageButton->setToolTip(QStringLiteral("Unstage the selected file(s)"));
  CommonUi::setStyleVariant(m_unstageButton, CommonUi::StyleVariant::Muted);
  connect(m_unstageButton, &QPushButton::clicked, this,
          &AllRepositoriesView::unstageSelectedFiles);
  fileActions->addWidget(m_unstageButton);
  m_discardButton = new CommonUi::SmallButton(QStringLiteral("Discard"), treePane);
  m_discardButton->setObjectName(QStringLiteral("discardFileBtn"));
  m_discardButton->setToolTip(
      QStringLiteral("Discard the selected changes (deletes untracked files)"));
  CommonUi::setStyleVariant(m_discardButton, CommonUi::StyleVariant::Danger);
  connect(m_discardButton, &QPushButton::clicked, this,
          &AllRepositoriesView::discardSelectedFiles);
  fileActions->addWidget(m_discardButton);
  fileActions->addStretch(1);
  treeLayout->addLayout(fileActions);

  m_treeView = new QTreeView(treePane);
  m_treeView->setObjectName(QStringLiteral("allRepositoryChangesTree"));
  m_treeView->setHeaderHidden(true);
  m_treeView->setRootIsDecorated(true);
  m_treeView->setUniformRowHeights(true);
  m_treeView->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_treeView->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_treeView->setAnimated(false);
  m_treeView->setContextMenuPolicy(Qt::CustomContextMenu);
  treeLayout->addWidget(m_treeView, 1);

  m_model = new AggregateGitModel(this);
  m_model->setResults({}, {}, AggregateGitModel::Presentation::Changes, false);
  m_treeView->setModel(m_model);
  m_delegate = new AggregateGitItemDelegate(this);
  m_treeView->setItemDelegate(m_delegate);

  m_highlighter = new CommonUi::SearchHighlighter(this);
  m_highlighter->setParser([](const QString &query) {
    const GitSearchQuery parsed = GitQuery::parseSearchQuery(query);
    CommonUi::SearchHighlightSet set;
    CommonUi::HighlightTerms paths;
    for (const QString &term : GitQuery::pathHighlightTerms(parsed.pathGlob)) {
      paths.append({term, false, {}});
    }
    CommonUi::HighlightTerms repositories;
    for (const QString &term : parsed.repositoryTerms) {
      repositories.append({term, false, {}});
    }
    set.fields.insert(QString::fromLatin1(CommonUi::SearchField::Title), paths);
    set.fields.insert(QString::fromLatin1(CommonUi::SearchField::Subtitle), paths + repositories);
    return set;
  });
  m_highlighter->attach(m_searchBar);
  m_highlighter->attachView(m_treeView);
  m_delegate->setSearchHighlighter(m_highlighter);

  auto *details = new QWidget(splitter);
  auto *detailLayout = new QVBoxLayout(details);
  detailLayout->setContentsMargins(8, 0, 0, 0);
  detailLayout->setSpacing(6);
  m_openRepositoryButton = new QPushButton(QStringLiteral("Open in repository tab"), details);
  m_openRepositoryButton->setObjectName(QStringLiteral("openChangeRepositoryBtn"));
  m_openRepositoryButton->setEnabled(false);
  CommonUi::setStyleVariant(m_openRepositoryButton, CommonUi::StyleVariant::Muted);
  connect(m_openRepositoryButton, &QPushButton::clicked, this,
          &AllRepositoriesView::openSelectedInRepositoryTab);
  m_editFileButton = new QPushButton(QStringLiteral("Edit file"), details);
  m_editFileButton->setObjectName(QStringLiteral("editAggregateFileBtn"));
  m_editFileButton->setEnabled(false);
  CommonUi::setStyleVariant(m_editFileButton, CommonUi::StyleVariant::Blue);
  connect(m_editFileButton, &QPushButton::clicked, this,
          &AllRepositoriesView::toggleSelectedEditor);
  m_seeAllChangesButton = new QPushButton(QStringLiteral("See all changes"), details);
  m_seeAllChangesButton->setObjectName(QStringLiteral("seeAllChangesBtn"));
  m_seeAllChangesButton->setEnabled(false);
  CommonUi::setStyleVariant(m_seeAllChangesButton, CommonUi::StyleVariant::Muted);
  connect(m_seeAllChangesButton, &QPushButton::clicked, this,
          [this]() { setShowingAllChanges(!m_showingAllChanges); });
  auto *actions = new QHBoxLayout();
  actions->addStretch(1);
  actions->addWidget(m_openRepositoryButton);
  actions->addWidget(m_seeAllChangesButton);
  actions->addWidget(m_editFileButton);
  detailLayout->addLayout(actions);

  m_detailStack = new QStackedWidget(details);
  m_detailStack->setObjectName(QStringLiteral("allRepositoryDetailStack"));
  m_diffPage = new QWidget(m_detailStack);
  m_diffPage->setObjectName(QStringLiteral("allRepositoryDiffPage"));
  auto *diffLayout = new QVBoxLayout(m_diffPage);
  diffLayout->setContentsMargins(0, 0, 0, 0);
  diffLayout->setSpacing(0);
  m_diffView = new SideBySideDiffView(m_diffPage);
  diffLayout->addWidget(m_diffView, 1);
  m_detailStack->addWidget(m_diffPage);

  m_imageDiffView = new ImageDiffView(m_detailStack);
  m_imageDiffView->setObjectName(QStringLiteral("allRepositoryImageDiff"));
  m_detailStack->addWidget(m_imageDiffView);

  m_allChangesScroll = new QScrollArea(m_detailStack);
  m_allChangesScroll->setObjectName(QStringLiteral("allChangesScroll"));
  m_allChangesScroll->setWidgetResizable(true);
  m_allChangesContent = new AllChangesCanvas(
      m_allChangesScroll,
      [this](const QString &identity, QString *diff, QString *error) {
        if (auto cached = m_diffCache.get(identity)) {
          *diff = *cached;
          return true;
        }
        if (auto failure = m_diffErrors.get(identity)) {
          *error = *failure;
          return true;
        }
        return false;
      },
      [this](const QVector<AllChangesDiffRequest> &requests) {
        updateVisibleDiffRequests(requests);
      },
      [this](const QString &identity, ImageDiffLoadResult *result) {
        if (auto cached = m_imageDiffCache.get(identity)) {
          *result = *cached;
          return true;
        }
        return false;
      });
  m_allChangesContent->setEditHandler([this](const AllChangesRow &row) {
    if (!row.repositoryRoot.isEmpty() && !row.item.filePath.isEmpty()) {
      openEditorFor(RepositoryGitItem{row.repositoryRoot, row.item});
    }
  });
  m_allChangesScroll->setWidget(m_allChangesContent);
  m_detailStack->addWidget(m_allChangesScroll);
  detailLayout->addWidget(m_detailStack, 1);
  splitter->addWidget(treePane);
  splitter->addWidget(details);
  splitter->setStretchFactor(0, 1);
  splitter->setStretchFactor(1, 2);
  layout->addWidget(splitter, 1);

  m_statusLabel = new QLabel(this);
  m_statusLabel->setObjectName(QStringLiteral("allRepositoryStatusLabel"));
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Muted);
  layout->addWidget(m_statusLabel);

  // Let the view finish applying the click's own selection first, then replace
  // a selected repository/section header with its descendant file rows. Both
  // signals matter: a mouse click emits currentChanged and selectionChanged,
  // while QAbstractItemView::setCurrentIndex emits only selectionChanged.
  const auto scheduleHeaderDescendants = [this](const QModelIndex &index) {
    const auto kind =
        m_model ? m_model->kindAt(index) : AggregateGitModel::ItemKind::Empty;
    if (kind != AggregateGitModel::ItemKind::Repository &&
        kind != AggregateGitModel::ItemKind::Section) {
      return;
    }
    const QPersistentModelIndex persistent(index);
    const QString identity = index.data(AggregateGitModel::IdentityRole).toString();
    QTimer::singleShot(0, this, [this, persistent, identity]() {
      if (!m_treeView || !m_model) {
        return;
      }
      const QModelIndex current = m_treeView->currentIndex();
      const auto currentKind = m_model->kindAt(current);
      if (currentKind != AggregateGitModel::ItemKind::Repository &&
          currentKind != AggregateGitModel::ItemKind::Section) {
        return;
      }
      // A status refresh may reset the model before this runs, invalidating the
      // persistent index; match the row identity so the header selection still
      // expands to the rebuilt descendant rows.
      const bool sameRow =
          (persistent.isValid() && current == QModelIndex(persistent)) ||
          (!identity.isEmpty() &&
           current.data(AggregateGitModel::IdentityRole).toString() == identity);
      if (sameRow) {
        selectHeaderDescendants(current);
      }
    });
  };
  connect(m_treeView->selectionModel(), &QItemSelectionModel::currentChanged, this,
          [this, scheduleHeaderDescendants](const QModelIndex &current,
                                            const QModelIndex &) {
            const auto kind = m_model ? m_model->kindAt(current)
                                      : AggregateGitModel::ItemKind::Empty;
            if (kind == AggregateGitModel::ItemKind::Repository ||
                kind == AggregateGitModel::ItemKind::Section) {
              scheduleHeaderDescendants(current);
              return;
            }
            updatePreview();
            updateActionStates();
          });
  connect(m_treeView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
          [this, scheduleHeaderDescendants](const QItemSelection &,
                                            const QItemSelection &) {
            const QModelIndex current = m_treeView->currentIndex();
            const auto kind = m_model ? m_model->kindAt(current)
                                      : AggregateGitModel::ItemKind::Empty;
            if (kind == AggregateGitModel::ItemKind::Repository ||
                kind == AggregateGitModel::ItemKind::Section) {
              scheduleHeaderDescendants(current);
              updateActionStates();
              return;
            }
            updateActionStates();
            updatePreview();
          });
  connect(m_treeView, &QTreeView::clicked, this, [this](const QModelIndex &index) {
    // A row-body click emits clicked even when it is already current (a second
    // click on a header after its descendants were selected). Branch-indicator
    // clicks toggle expansion without emitting clicked or changing current.
    const auto kind = m_model ? m_model->kindAt(index) : AggregateGitModel::ItemKind::Empty;
    if (kind == AggregateGitModel::ItemKind::Repository ||
        kind == AggregateGitModel::ItemKind::Section) {
      selectHeaderDescendants(index);
    }
  });
  connect(m_treeView, &QTreeView::customContextMenuRequested, this,
          &AllRepositoriesView::showTreeContextMenu);
  connect(m_treeView, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) {
    if (m_model->kindAt(index) == AggregateGitModel::ItemKind::File) {
      m_treeView->setCurrentIndex(index);
      toggleSelectedEditor();
    }
  });
  connect(m_searchBar, &QLineEdit::textChanged, this, &AllRepositoriesView::setSearchText);
  m_queryText = initialPattern;

  m_refreshDebounce = new QTimer(this);
  m_refreshDebounce->setSingleShot(true);
  m_refreshDebounce->setInterval(120);
  connect(m_refreshDebounce, &QTimer::timeout, this,
          &AllRepositoriesView::drainPendingRefreshes);

  // Ctrl+S belongs to FileEditorPane: a second Save shortcut in this parent
  // would have the same key and WidgetWithChildrenShortcut context, which Qt
  // treats as ambiguous and then fires neither one.
  auto *editShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+E")), this);
  editShortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(editShortcut, &QShortcut::activated, this, &AllRepositoriesView::toggleSelectedEditor);

  updateActionStates();
}

void AllRepositoriesView::ensureQueue() {
  if (!m_statusQueue) {
    m_statusQueue = new CommonUi::JobQueue<RepositoryStatusRequest, RepositoryStatusResult>(
        this, qMax(1, qMin(4, QThread::idealThreadCount())));
    m_statusQueue->setHandlers(
        nullptr,
        [this](quint64 generation, const RepositoryStatusResult &result) {
          if (generation == m_activeGeneration &&
              m_repositoryRoots.contains(canonicalRepositoryPath(result.repositoryRoot))) {
            applyStatusResult(result);
          }
        },
        [this](quint64 generation) {
          if (generation != m_activeGeneration) {
            return;
          }
          m_activeGeneration = 0;
          if (!m_pendingRefreshRoots.isEmpty()) {
            m_refreshDebounce->start();
          }
        });
  }
  if (!m_diffQueue) {
    m_diffQueue = std::make_unique<CommonUi::JobQueue<AllChangesDiffRequest, RepositoryDiffResult>>(
        this, 1);
    m_diffQueue->setHandlers(
        nullptr,
        [this](quint64 generation, const RepositoryDiffResult &result) {
          if (generation != m_activeDiffGeneration) {
            return;
          }
          const bool stillVisible = std::any_of(
              m_visibleDiffRequests.cbegin(), m_visibleDiffRequests.cend(),
              [&result](const AllChangesDiffRequest &request) {
                return request.identity == result.identity;
              });
          m_activeDiffIdentity.clear();
          if (stillVisible) {
            if (result.isImage) {
              m_imageDiffCache.insert(result.identity, result.image);
            } else if (result.error.isEmpty()) {
              m_diffErrors.remove(result.identity);
              m_diffCache.insert(result.identity, result.diff);
            } else {
              m_diffErrors.insert(result.identity, result.error);
            }
            m_allChangesContent->diffReady(result.identity);
          }
          startNextVisibleDiff();
        },
        nullptr);
    m_activeDiffGeneration = m_diffQueue->startGeneration();
  }
  if (!m_imagePreviewQueue) {
    m_imagePreviewQueue =
        std::make_unique<CommonUi::JobQueue<ImageDiffRequest, ImageDiffLoadResult>>(this, 1);
    m_activeImagePreviewGeneration = m_imagePreviewQueue->generation();
    m_imagePreviewQueue->setHandlers(
        nullptr,
        [this](quint64 generation, const ImageDiffLoadResult &result) {
          if (generation != m_activeImagePreviewGeneration || !m_imageDiffView) {
            return;
          }
          if (!result.identity.isEmpty()) {
            m_imageDiffCache.insert(result.identity, result);
          }
          applyImagePreviewResult(result);
        },
        nullptr);
  }
}

void AllRepositoriesView::setRepositories(const QStringList &repositoryRoots) {
  QStringList roots;
  for (const QString &root : repositoryRoots) {
    const QString canonical = canonicalRepositoryPath(root);
    if (!canonical.isEmpty() && !roots.contains(canonical)) {
      roots.append(canonical);
    }
  }
  if (roots == m_repositoryRoots) {
    return;
  }
  restartDiffQueue();
  bool sameMembership = roots.size() == m_repositoryRoots.size();
  for (const QString &root : roots) {
    sameMembership = sameMembership && m_repositoryRoots.contains(root);
  }
  m_repositoryRoots = roots;
  syncStatusWatchers();
  for (auto it = m_editors.begin(); it != m_editors.end();) {
    const bool removed = !m_repositoryRoots.contains(it->repositoryRoot);
    const bool pending = it->pane && !it->pane->filePath().isEmpty() &&
                         (it->pane->isDirty() || it->pane->isDeletedOnDisk() ||
                          (!it->pane->isHistoricalContent() &&
                           !QFileInfo::exists(it->pane->filePath())));
    if (removed && !pending) {
      if (it->pane) {
        it->pane->discardUnsavedChanges();
        it->pane->deleteLater();
      }
      it = m_editors.erase(it);
    } else {
      ++it;
    }
  }
  if (sameMembership) {
    rebuildModel();
    return;
  }

  for (auto it = m_results.begin(); it != m_results.end();) {
    if (!m_repositoryRoots.contains(it.key())) {
      it = m_results.erase(it);
    } else {
      ++it;
    }
  }

  if (m_repositoryRoots.isEmpty()) {
    m_pendingRefreshRoots.clear();
    m_activeGeneration = 0;
    if (m_statusQueue) {
      m_statusQueue->cancelAll();
    }
    m_results.clear();
    rebuildModel();
    return;
  }

  QStringList missingRoots;
  for (const QString &root : m_repositoryRoots) {
    if (!m_results.contains(root)) {
      missingRoots.append(root);
    }
  }
  QSet<QString> pending;
  for (const QString &root : std::as_const(m_pendingRefreshRoots)) {
    if (m_repositoryRoots.contains(root) && !missingRoots.contains(root)) {
      pending.insert(root);
    }
  }
  if (!missingRoots.isEmpty()) {
    rebuildModel();
    startRefresh(missingRoots);
    m_pendingRefreshRoots = pending;
  } else {
    m_pendingRefreshRoots = pending;
    m_activeGeneration = 0;
    if (m_statusQueue) {
      m_statusQueue->cancelAll();
    }
    if (!m_pendingRefreshRoots.isEmpty()) {
      m_refreshDebounce->start();
    }
    rebuildModel();
  }
}

void AllRepositoriesView::refreshRepository(const QString &repositoryRoot) {
  const QString root = canonicalRepositoryPath(repositoryRoot);
  if (!m_repositoryRoots.contains(root)) {
    return;
  }
  m_pendingRefreshRoots.insert(root);
  m_refreshDebounce->start();
}

void AllRepositoriesView::syncStatusWatchers() {
  for (auto it = m_statusWatchers.begin(); it != m_statusWatchers.end();) {
    if (!m_repositoryRoots.contains(it.key())) {
      if (it.value()) {
        it.value()->deleteLater();
      }
      it = m_statusWatchers.erase(it);
    } else {
      ++it;
    }
  }
  for (const QString &root : std::as_const(m_repositoryRoots)) {
    if (m_statusWatchers.contains(root)) {
      continue;
    }
    auto *watcher = new GitStatusWatcher(this);
    watcher->setRepository(root);
    connect(watcher, &GitStatusWatcher::workingTreeChanged, this,
            [this, root]() { refreshRepository(root); });
    connect(watcher, &GitStatusWatcher::historyChanged, this,
            [this, root]() { refreshRepository(root); });
    m_statusWatchers.insert(root, watcher);
  }
}

void AllRepositoriesView::setSearchText(const QString &text) {
  if (m_searchBar->text() != text) {
    m_searchBar->setText(text);
    return;
  }
  if (m_queryText == text) {
    return;
  }
  m_queryText = text;
  rebuildModel();
}

void AllRepositoriesView::startRefresh(const QStringList &repositoryRoots) {
  ensureQueue();
  QStringList roots;
  for (const QString &root : repositoryRoots) {
    const QString canonical = canonicalRepositoryPath(root);
    if (m_repositoryRoots.contains(canonical) && !roots.contains(canonical)) {
      roots.append(canonical);
    }
  }
  if (roots.isEmpty()) {
    rebuildModel();
    return;
  }

  m_refreshDebounce->stop();
  m_pendingRefreshRoots.clear();
  const quint64 generation = m_statusQueue->startGeneration();
  m_activeGeneration = generation;
  for (const QString &root : roots) {
    m_statusQueue->submit(
        generation, RepositoryStatusRequest{root},
        [](const RepositoryStatusRequest &request, const auto &cancelled, const auto &) {
          RepositoryStatusResult result;
          result.repositoryRoot = request.repositoryRoot;
          if (!cancelled->load()) {
            result.workingTree = GitQuery::workingTreeChanges(
                request.repositoryRoot, &result.error, cancelled);
          }
          return result;
        });
  }
  m_statusLabel->setText(QStringLiteral("Reading working trees…"));
}

void AllRepositoriesView::drainPendingRefreshes() {
  if (m_activeGeneration != 0 || m_pendingRefreshRoots.isEmpty()) {
    return;
  }
  QStringList roots;
  for (const QString &root : std::as_const(m_pendingRefreshRoots)) {
    if (m_repositoryRoots.contains(root)) {
      roots.append(root);
    }
  }
  m_pendingRefreshRoots.clear();
  startRefresh(roots);
}

void AllRepositoriesView::applyStatusResult(const RepositoryStatusResult &result) {
  const QString root = canonicalRepositoryPath(result.repositoryRoot);
  GitSearchResult searchResult = m_results.value(root);
  searchResult.workingTree = result.workingTree;
  searchResult.error = result.error;
  m_results.insert(root, searchResult);
  restartDiffQueue();
  clearDiffCachesForRoot(root);
  rebuildModel();
}

void AllRepositoriesView::clearDiffCachesForRoot(const QString &root) {
  const QString identityPrefix = root + QChar(0);
  m_diffCache.removeIf([&identityPrefix](const QString &identity) {
    return identity.startsWith(identityPrefix);
  });
  m_diffErrors.removeIf([&identityPrefix](const QString &identity) {
    return identity.startsWith(identityPrefix);
  });
  m_imageDiffCache.removeIf([&identityPrefix](const QString &identity) {
    return identity.startsWith(identityPrefix);
  });
}

void AllRepositoriesView::rebuildModel() {
  const GitSearchQuery query = GitQuery::parseSearchQuery(m_queryText);
  QStringList visibleRoots;
  QHash<QString, GitSearchResult> visibleResults;
  int changeCount = 0;
  for (const QString &root : m_repositoryRoots) {
    if (!query.matchesRepository(root)) {
      continue;
    }
    visibleRoots.append(root);
    GitSearchResult result = m_results.value(root);
    QList<GitItem> filtered;
    for (const GitItem &item : result.workingTree) {
      if (query.matchesWorkingTree() &&
          GitQuery::pathMatchesPattern(item.filePath, query.pathGlob)) {
        filtered.append(item);
      }
    }
    result.workingTree = filtered;
    changeCount += filtered.size();
    visibleResults.insert(root, result);
  }

  const QString selectedIdentity =
      m_treeView->currentIndex().data(AggregateGitModel::IdentityRole).toString();
  QStringList selectedIdentities;
  for (const QModelIndex &index : m_treeView->selectionModel()->selectedRows()) {
    const QString identity = index.data(AggregateGitModel::IdentityRole).toString();
    if (!identity.isEmpty() && !selectedIdentities.contains(identity)) {
      selectedIdentities.append(identity);
    }
  }
  if (selectedIdentities.isEmpty() && !selectedIdentity.isEmpty()) {
    selectedIdentities.append(selectedIdentity);
  }
  const QSet<QString> expanded = expandedIdentities(m_treeView, m_model);
  QSet<QString> existingIdentities;
  std::function<void(const QModelIndex &)> captureIdentities = [&](const QModelIndex &parent) {
    for (int row = 0; row < m_model->rowCount(parent); ++row) {
      const QModelIndex index = m_model->index(row, 0, parent);
      existingIdentities.insert(index.data(AggregateGitModel::IdentityRole).toString());
      captureIdentities(index);
    }
  };
  captureIdentities({});
  m_model->setResults(visibleRoots, visibleResults, AggregateGitModel::Presentation::Changes,
                      false, m_repositoryRoots);
  if (visibleRoots.isEmpty() && !m_repositoryRoots.isEmpty()) {
    m_model->setEmptyMessage(QStringLiteral("No repositories match repo: filter"));
  }

  std::function<void(const QModelIndex &)> restoreExpansion = [&](const QModelIndex &parent) {
    for (int row = 0; row < m_model->rowCount(parent); ++row) {
      const QModelIndex index = m_model->index(row, 0, parent);
      const auto kind = m_model->kindAt(index);
      const QString identity = index.data(AggregateGitModel::IdentityRole).toString();
      const bool defaultExpanded = kind == AggregateGitModel::ItemKind::Repository ||
                                   kind == AggregateGitModel::ItemKind::Section;
      if (expanded.contains(identity) ||
          (!existingIdentities.contains(identity) && defaultExpanded) ||
          (!m_hasTreeState && defaultExpanded)) {
        m_treeView->setExpanded(index, true);
      }
      restoreExpansion(index);
    }
  };
  restoreExpansion({});
  m_hasTreeState = true;

  updateUnsavedMarkers();
  QList<QModelIndex> restoredSelection;
  for (const QString &identity : std::as_const(selectedIdentities)) {
    const QModelIndex restored = m_model->indexForIdentity(identity);
    if (restored.isValid()) {
      restoredSelection.append(restored);
    }
  }
  QModelIndex restoredCurrent = m_model->indexForIdentity(selectedIdentity);
  if (!restoredCurrent.isValid()) {
    for (const QModelIndex &restored : std::as_const(restoredSelection)) {
      if (restored.data(AggregateGitModel::IdentityRole).toString() == selectedIdentity) {
        restoredCurrent = restored;
        break;
      }
    }
  }
  if (!restoredCurrent.isValid() && !restoredSelection.isEmpty()) {
    restoredCurrent = restoredSelection.first();
  }
  {
    QSignalBlocker blocker(m_treeView->selectionModel());
    m_treeView->selectionModel()->clearSelection();
    for (const QModelIndex &restored : std::as_const(restoredSelection)) {
      m_treeView->selectionModel()->select(restored,
                                           QItemSelectionModel::Select | QItemSelectionModel::Rows);
    }
    if (restoredCurrent.isValid()) {
      m_treeView->selectionModel()->setCurrentIndex(restoredCurrent,
                                                    QItemSelectionModel::NoUpdate);
    }
  }
  updatePreview();
  m_statusLabel->setText(QStringLiteral("%1 repository(s) · %2 change(s)")
                             .arg(visibleRoots.size())
                             .arg(changeCount));
  m_seeAllChangesButton->setEnabled(changeCount > 0);
  updateActionStates();
  if (m_showingAllChanges) {
    updateAllChanges();
  }
}

void AllRepositoriesView::updatePreview() {
  cancelPendingImagePreview();
  const QList<RepositoryGitItem> selected = selectedRepositoryItems();
  const QList<SelectedDiffItem> entries = previewItems(selected);
  RepositoryGitItem record;
  const QModelIndex index = m_treeView->currentIndex();
  const bool hasCurrentFile = m_model->repositoryItemAt(index, &record);
  if (!hasCurrentFile && selected.isEmpty()) {
    m_openRepositoryButton->setEnabled(false);
    m_editFileButton->setEnabled(false);
    if (!m_showingAllChanges) {
      m_detailStack->setCurrentWidget(m_diffPage);
      m_diffView->clear();
    }
    return;
  }
  if (!hasCurrentFile) {
    record = selected.first();
  }

  m_openRepositoryButton->setEnabled(true);
  const QString absolutePath = QDir(record.repositoryRoot).filePath(record.item.filePath);
  const bool isImage = GitQuery::isImageFile(record.item.filePath);
  const bool editable = (QFileInfo(absolutePath).isFile() || record.item.isDeleted()) && !isImage;
  m_editFileButton->setEnabled(editable);
  const QString key = editorIdentity(record.repositoryRoot, record.item.filePath);
  FileEditorPane *pane = m_editors.value(key).pane;
  const bool editorVisible = pane && m_detailStack->currentWidget() == pane;
  if (m_showingAllChanges) {
    m_editFileButton->setText(editorVisible ? QStringLiteral("Show diff")
                                            : QStringLiteral("Edit file"));
    return;
  }

  // Selecting several files shows every selected diff stacked in the right
  // pane, each under its own file label. Keep an editor that was opened from
  // this selection visible across status refreshes.
  if (selected.size() > 1) {
    auto *currentEditor = qobject_cast<FileEditorPane *>(m_detailStack->currentWidget());
    if (currentEditor) {
      for (const RepositoryGitItem &item : selected) {
        const auto found =
            m_editors.constFind(editorIdentity(item.repositoryRoot, item.item.filePath));
        if (found != m_editors.constEnd() && found->pane == currentEditor) {
          m_editFileButton->setText(QStringLiteral("Show diff"));
          return;
        }
      }
    }
    m_editFileButton->setText(QStringLiteral("Edit file"));
    updateSelectedChanges(entries);
    return;
  }

  if (isImage) {
    ensureQueue();
    const WorkingTreeDiffScope scope =
        entries.isEmpty() ? WorkingTreeDiffScope::Combined : entries.first().scope;
    const QString identity = diffCacheKey(record, scope);
    if (auto cached = m_imageDiffCache.get(identity)) {
      applyImagePreviewResult(*cached);
      return;
    }
    m_diffView->setDiff(QStringLiteral("/* Loading image diff… */"), record.item.filePath);
    m_detailStack->setCurrentWidget(m_diffPage);
    m_editFileButton->setText(QStringLiteral("Edit file"));
    if (m_imagePreviewQueue) {
      ImageDiffRequest request;
      request.identity = identity;
      request.repositoryRoot = record.repositoryRoot;
      request.item = record.item;
      request.scope = scope;
      const quint64 generation = m_imagePreviewQueue->startGeneration();
      m_activeImagePreviewGeneration = generation;
      m_imagePreviewQueue->submit(
          generation, request,
          [](const ImageDiffRequest &imageRequest, const auto &cancelled, const auto &) {
            if (cancelled->load()) {
              return ImageDiffLoadResult{};
            }
            return loadImageDiff(imageRequest, cancelled);
          });
    }
    return;
  }

  m_editFileButton->setText(editorVisible ? QStringLiteral("Show diff")
                                          : QStringLiteral("Edit file"));
  if (!editorVisible) {
    m_detailStack->setCurrentWidget(m_diffPage);
  }

  const WorkingTreeDiffScope scope =
      entries.isEmpty() ? WorkingTreeDiffScope::Combined : entries.first().scope;
  const QString diffIdentity = diffCacheKey(record, scope);
  if (auto cached = m_diffCache.get(diffIdentity)) {
    m_diffView->setDiff(*cached, record.item.filePath);
    return;
  }

  QString error;
  const QString diff =
      GitQuery::getWorkingTreeDiff(record.repositoryRoot, record.item, &error, scope);
  const QString rendered =
      error.isEmpty() ? diff : QStringLiteral("/* Error retrieving working-tree diff: %1 */")
                                  .arg(error);
  if (error.isEmpty()) {
    m_diffCache.insert(diffIdentity, diff);
  }
  m_diffView->setDiff(rendered, record.item.filePath);
}

QList<AllRepositoriesView::SelectedDiffItem> AllRepositoriesView::previewItems(
    const QList<RepositoryGitItem> &selected) const {
  QList<SelectedDiffItem> result;
  bool useHeaderScope = false;
  WorkingTreeDiffScope headerScope = WorkingTreeDiffScope::Combined;
  if (m_model && m_treeView) {
    const QModelIndex current = m_treeView->currentIndex();
    const auto kind = m_model->kindAt(current);
    if (kind == AggregateGitModel::ItemKind::Repository) {
      useHeaderScope = true;
      headerScope = WorkingTreeDiffScope::Combined;
    } else if (kind == AggregateGitModel::ItemKind::Section) {
      useHeaderScope = true;
      const QString title = current.data(Qt::DisplayRole).toString();
      if (title == QStringLiteral("Staged")) {
        headerScope = WorkingTreeDiffScope::Staged;
      } else if (title == QStringLiteral("Changes")) {
        headerScope = WorkingTreeDiffScope::Unstaged;
      }
    }
  }
  result.reserve(selected.size());
  for (const RepositoryGitItem &record : selected) {
    const WorkingTreeDiffScope scope =
        useHeaderScope ? headerScope
                       : (AggregateGitModel::hasStagedChanges(record.item)
                              ? WorkingTreeDiffScope::Staged
                              : WorkingTreeDiffScope::Unstaged);
    result.append({record, scope});
  }
  return result;
}

QString AllRepositoriesView::diffCacheKey(const RepositoryGitItem &record,
                                           WorkingTreeDiffScope scope) const {
  return record.identity() + QChar(0) +
         QChar(static_cast<ushort>(static_cast<int>(scope)));
}

void AllRepositoriesView::selectHeaderDescendants(const QModelIndex &index) {
  if (!m_model || !m_treeView || !m_treeView->selectionModel() || !index.isValid()) {
    return;
  }
  const auto kind = m_model->kindAt(index);
  if (kind != AggregateGitModel::ItemKind::Repository &&
      kind != AggregateGitModel::ItemKind::Section) {
    return;
  }
  QList<QModelIndex> files;
  std::function<void(const QModelIndex &)> collect = [&](const QModelIndex &parent) {
    for (int row = 0; row < m_model->rowCount(parent); ++row) {
      const QModelIndex child = m_model->index(row, 0, parent);
      const auto childKind = m_model->kindAt(child);
      if (childKind == AggregateGitModel::ItemKind::File) {
        files.append(child);
      } else if (childKind == AggregateGitModel::ItemKind::Repository ||
                 childKind == AggregateGitModel::ItemKind::Section ||
                 childKind == AggregateGitModel::ItemKind::Commit) {
        collect(child);
      }
    }
  };
  collect(index);

  QItemSelectionModel *selection = m_treeView->selectionModel();
  const QModelIndexList selectedRows = selection->selectedRows();
  // Keep the clicked header row selected along with its file descendants so
  // the tree paints a persistent background on the row the user came from.
  QModelIndexList expectedRows;
  expectedRows.reserve(files.size() + 1);
  expectedRows.append(index);
  expectedRows.append(files);
  bool alreadySelected = selectedRows.size() == expectedRows.size() &&
                         m_treeView->currentIndex() == index;
  if (alreadySelected) {
    for (const QModelIndex &row : std::as_const(expectedRows)) {
      if (!selectedRows.contains(row)) {
        alreadySelected = false;
        break;
      }
    }
  }
  if (alreadySelected) {
    return;
  }

  {
    QSignalBlocker blocker(selection);
    selection->clearSelection();
    selection->select(index, QItemSelectionModel::Select | QItemSelectionModel::Rows);
    for (const QModelIndex &file : files) {
      selection->select(file, QItemSelectionModel::Select | QItemSelectionModel::Rows);
    }
    selection->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
  }
  updatePreview();
  updateActionStates();
}

void AllRepositoriesView::updateSelectedChanges(const QList<SelectedDiffItem> &selected) {
  const QHash<QString, QString> names = repositoryDisplayNames(m_repositoryRoots);
  QVector<AllChangesRow> rows;
  rows.reserve(selected.size());
  for (const SelectedDiffItem &entry : selected) {
    const RepositoryGitItem &record = entry.record;
    const QString root = canonicalRepositoryPath(record.repositoryRoot);
    AllChangesRow row;
    row.kind = AllChangesRow::Kind::File;
    row.repositoryRoot = root;
    row.repositoryName = names.value(root, QFileInfo(root).fileName());
    row.item = record.item;
    row.identity = diffCacheKey(record, entry.scope);
    row.scope = entry.scope;
    rows.append(std::move(row));
  }
  m_detailStack->setCurrentWidget(m_allChangesScroll);
  restartDiffQueue();
  m_allChangesContent->setRows(std::move(rows));
}

void AllRepositoriesView::setShowingAllChanges(bool showing) {
  if (m_showingAllChanges == showing) {
    return;
  }
  m_showingAllChanges = showing;
  m_seeAllChangesButton->setText(showing ? QStringLiteral("Show selected change")
                                         : QStringLiteral("See all changes"));
  if (showing) {
    updateAllChanges();
    m_detailStack->setCurrentWidget(m_allChangesScroll);
  } else {
    restartDiffQueue();
    m_detailStack->setCurrentWidget(m_diffPage);
    updatePreview();
  }
}

void AllRepositoriesView::updateAllChanges() {
  restartDiffQueue();

  const GitSearchQuery query = GitQuery::parseSearchQuery(m_queryText);
  QStringList visibleRoots;
  for (const QString &root : m_repositoryRoots) {
    if (query.matchesRepository(root)) {
      visibleRoots.append(root);
    }
  }
  const QHash<QString, QString> names = repositoryDisplayNames(visibleRoots);

  int total = 0;
  QVector<AllChangesRow> rows;
  for (const QString &root : visibleRoots) {
    const GitSearchResult result = m_results.value(root);
    QList<GitItem> items;
    for (const GitItem &item : result.workingTree) {
      if (query.matchesWorkingTree() && GitQuery::pathMatchesPattern(item.filePath, query.pathGlob)) {
        items.append(item);
      }
    }
    if (items.isEmpty() && result.error.isEmpty()) {
      continue;
    }

    const QString repositoryName = names.value(root, QFileInfo(root).fileName());

    AllChangesRow repositoryRow;
    repositoryRow.kind = AllChangesRow::Kind::Repository;
    repositoryRow.repositoryRoot = root;
    repositoryRow.repositoryName = repositoryName;
    rows.append(std::move(repositoryRow));

    if (!result.error.isEmpty()) {
      AllChangesRow errorRow;
      errorRow.kind = AllChangesRow::Kind::Error;
      errorRow.message = result.error;
      rows.append(std::move(errorRow));
    }

    for (const GitItem &item : items) {
      const RepositoryGitItem record{root, item};
      AllChangesRow fileRow;
      fileRow.kind = AllChangesRow::Kind::File;
      fileRow.repositoryRoot = root;
      fileRow.repositoryName = repositoryName;
      fileRow.item = item;
      fileRow.identity = record.identity();
      rows.append(std::move(fileRow));
      ++total;
    }
  }

  if (total == 0) {
    AllChangesRow emptyRow;
    emptyRow.kind = AllChangesRow::Kind::Empty;
    emptyRow.message = m_repositoryRoots.isEmpty()
                           ? QStringLiteral("No repositories open")
                           : QStringLiteral("No matching uncommitted changes");
    rows.append(std::move(emptyRow));
  }
  m_allChangesContent->setRows(std::move(rows));
}

void AllRepositoriesView::restartDiffQueue() {
  ensureQueue();
  cancelPendingImagePreview();
  m_activeDiffGeneration = m_diffQueue->startGeneration();
  m_activeDiffIdentity.clear();
  m_visibleDiffRequests.clear();
}

void AllRepositoriesView::cancelPendingImagePreview() {
  if (!m_imagePreviewQueue) {
    return;
  }
  m_activeImagePreviewGeneration = m_imagePreviewQueue->startGeneration();
}

void AllRepositoriesView::applyImagePreviewResult(const ImageDiffLoadResult &result) {
  if (!m_imageDiffView) {
    return;
  }
  if (!result.isImage) {
    m_imageDiffView->setImageDiffError(
        result.filePath,
        result.error.isEmpty() ? QStringLiteral("No image data available") : result.error);
  } else if (!result.error.isEmpty()) {
    m_imageDiffView->setImageDiffError(result.filePath, result.error);
  } else {
    m_imageDiffView->setImageDiffData(result.data, result.oldLabel, result.newLabel,
                                      result.filePath);
  }
  m_detailStack->setCurrentWidget(m_imageDiffView);
  m_editFileButton->setText(QStringLiteral("Edit file"));
}

void AllRepositoriesView::updateVisibleDiffRequests(
    const QVector<AllChangesDiffRequest> &requests) {
  m_visibleDiffRequests = requests;
  startNextVisibleDiff();
}

void AllRepositoriesView::startNextVisibleDiff() {
  if (!m_activeDiffIdentity.isEmpty()) {
    return;
  }
  for (const AllChangesDiffRequest &request : std::as_const(m_visibleDiffRequests)) {
    if (GitQuery::isImageFile(request.item.filePath)) {
      if (m_imageDiffCache.contains(request.identity)) {
        continue;
      }
    } else if (m_diffCache.contains(request.identity) ||
               m_diffErrors.contains(request.identity)) {
      continue;
    }
    m_activeDiffIdentity = request.identity;
    m_diffQueue->submit(
        m_activeDiffGeneration, request,
        [](const AllChangesDiffRequest &diffRequest, const auto &cancelled, const auto &) {
          RepositoryDiffResult result;
          result.identity = diffRequest.identity;
          if (cancelled->load()) {
            return result;
          }
          if (GitQuery::isImageFile(diffRequest.item.filePath)) {
            ImageDiffRequest imageRequest;
            imageRequest.identity = diffRequest.identity;
            imageRequest.repositoryRoot = diffRequest.repositoryRoot;
            imageRequest.item = diffRequest.item;
            imageRequest.scope = diffRequest.scope;
            result.isImage = true;
            result.image = loadImageDiff(imageRequest, cancelled);
            result.image.identity = diffRequest.identity;
          } else {
            result.diff = GitQuery::getWorkingTreeDiff(diffRequest.repositoryRoot,
                                                       diffRequest.item, &result.error,
                                                       diffRequest.scope);
          }
          return result;
        });
    return;
  }
}

FileEditorPane *AllRepositoriesView::editorFor(const RepositoryGitItem &record, bool create) {
  const QString key = editorIdentity(record.repositoryRoot, record.item.filePath);
  auto found = m_editors.constFind(key);
  if (found != m_editors.constEnd()) {
    if (!create || (found->pane && !found->pane->filePath().isEmpty())) {
      return found->pane;
    }
  }
  if (!create) {
    return nullptr;
  }

  const QString path = QDir(record.repositoryRoot).filePath(record.item.filePath);
  const bool exists = QFileInfo(path).isFile();
  if (!exists && !record.item.isDeleted()) {
    m_statusLabel->setText(QStringLiteral("%1 is not an editable working-tree file.")
                               .arg(record.item.filePath));
    return nullptr;
  }

  FileEditorPane *pane = found == m_editors.constEnd() ? nullptr : found->pane;
  if (!pane) {
    pane = new FileEditorPane(m_detailStack);
    pane->setObjectName(QStringLiteral("allRepositoryFileEditor"));
    m_detailStack->addWidget(pane);
    connect(pane, &FileEditorPane::statusMessage, this,
            [this](const QString &message) { m_statusLabel->setText(message); });
    connect(pane, &FileEditorPane::unsavedStateChanged, this, [this](bool) {
      updateUnsavedMarkers();
      emit unsavedChangesChanged(!unsavedEditors().isEmpty());
    });
  }
  QString error;
  bool opened = false;
  if (exists) {
    opened = pane->openFile(path, &error);
  } else {
    const QString text = GitQuery::getFileContent(record.repositoryRoot, record.item, &error);
    if (error.isEmpty()) {
      opened = pane->openHistoricalContent(path, text, &error);
    }
  }
  if (!opened) {
    if (found == m_editors.constEnd()) {
      pane->deleteLater();
    }
    m_statusLabel->setText(error);
    return nullptr;
  }

  if (found == m_editors.constEnd()) {
    m_editors.insert(key, EditorRecord{record.repositoryRoot, record.item.filePath, pane});
  }
  updateUnsavedMarkers();
  return pane;
}

bool AllRepositoriesView::editorIsUnsaved(const RepositoryGitItem &record) const {
  const QString key = editorIdentity(record.repositoryRoot, record.item.filePath);
  const auto found = m_editors.constFind(key);
  if (found == m_editors.constEnd() || !found->pane) {
    return false;
  }
  const FileEditorPane *pane = found->pane;
  return pane->isDirty() || pane->isDeletedOnDisk() ||
         (!pane->isHistoricalContent() && !QFileInfo::exists(pane->filePath()));
}

void AllRepositoriesView::updateUnsavedMarkers() {
  if (!m_model) {
    return;
  }
  std::function<void(const QModelIndex &)> visit = [&](const QModelIndex &parent) {
    for (int row = 0; row < m_model->rowCount(parent); ++row) {
      const QModelIndex index = m_model->index(row, 0, parent);
      RepositoryGitItem record;
      if (m_model->repositoryItemAt(index, &record)) {
        const bool unsaved = editorIsUnsaved(record);
        if (index.data(AggregateGitModel::UnsavedRole).toBool() != unsaved) {
          m_model->setData(index, unsaved, AggregateGitModel::UnsavedRole);
        }
      }
      visit(index);
    }
  };
  visit({});
}

void AllRepositoriesView::openEditorFor(const RepositoryGitItem &record) {
  if (record.repositoryRoot.isEmpty() || record.item.filePath.isEmpty()) {
    return;
  }
  if (m_showingAllChanges) {
    setShowingAllChanges(false);
  }
  FileEditorPane *pane = editorFor(record, true);
  if (!pane) {
    return;
  }
  m_detailStack->setCurrentWidget(pane);
  m_editFileButton->setText(QStringLiteral("Show diff"));
  pane->editor()->setFocus();
}

void AllRepositoriesView::toggleSelectedEditor() {
  RepositoryGitItem record;
  if (!m_model->repositoryItemAt(m_treeView->currentIndex(), &record)) {
    const QList<RepositoryGitItem> selected = selectedRepositoryItems();
    if (selected.isEmpty()) {
      return;
    }
    record = selected.first();
  }
  const QString key = editorIdentity(record.repositoryRoot, record.item.filePath);
  FileEditorPane *pane = m_editors.value(key).pane;
  if (pane && m_detailStack->currentWidget() == pane) {
    if (m_showingAllChanges) {
      setShowingAllChanges(false);
    }
    m_detailStack->setCurrentWidget(m_diffPage);
    m_editFileButton->setText(QStringLiteral("Edit file"));
    updatePreview();
    return;
  }

  openEditorFor(record);
}

void AllRepositoriesView::saveActiveEditor() {
  FileEditorPane *pane = qobject_cast<FileEditorPane *>(m_detailStack->currentWidget());
  if (!pane) {
    RepositoryGitItem record;
    if (m_model && m_model->repositoryItemAt(m_treeView->currentIndex(), &record)) {
      openEditorFor(record);
      pane = qobject_cast<FileEditorPane *>(m_detailStack->currentWidget());
    } else {
      const QList<RepositoryGitItem> selected = selectedRepositoryItems();
      if (!selected.isEmpty()) {
        openEditorFor(selected.first());
        pane = qobject_cast<FileEditorPane *>(m_detailStack->currentWidget());
      }
    }
  }
  if (pane) {
    pane->save();
  }
}

QList<FileEditorPane *> AllRepositoriesView::unsavedEditors(const QString &repositoryRoot) const {
  const QString root = repositoryRoot.isEmpty() ? QString() : canonicalRepositoryPath(repositoryRoot);
  QList<FileEditorPane *> panes;
  for (auto it = m_editors.constBegin(); it != m_editors.constEnd(); ++it) {
    FileEditorPane *pane = it->pane;
    if (!pane || pane->filePath().isEmpty() ||
        (!root.isEmpty() && it->repositoryRoot != root)) {
      continue;
    }
    if (pane->isDirty() || pane->isDeletedOnDisk() ||
        (!pane->isHistoricalContent() && !QFileInfo::exists(pane->filePath()))) {
      panes.append(pane);
    }
  }
  return panes;
}

void AllRepositoriesView::writeRecoveryDrafts() {
  for (const EditorRecord &record : std::as_const(m_editors)) {
    if (record.pane) {
      record.pane->saveRecoveryDraft();
    }
  }
}

QString AllRepositoriesView::editorIdentity(const QString &root, const QString &path) const {
  return canonicalRepositoryPath(root) + QLatin1Char('\n') + QDir::cleanPath(path);
}

void AllRepositoriesView::openSelectedInRepositoryTab() {
  RepositoryGitItem record;
  if (!m_model->repositoryItemAt(m_treeView->currentIndex(), &record)) {
    const QList<RepositoryGitItem> selected = selectedRepositoryItems();
    if (selected.isEmpty()) {
      return;
    }
    record = selected.first();
  }
  emit repositoryTabRequested(record.repositoryRoot, record.item.filePath);
}

QList<RepositoryGitItem> AllRepositoriesView::selectedRepositoryItems() const {
  QList<RepositoryGitItem> records;
  if (!m_treeView || !m_treeView->selectionModel()) {
    return records;
  }
  QSet<QString> seen;
  const auto appendIndex = [&](const QModelIndex &index) {
    RepositoryGitItem record;
    if (!m_model->repositoryItemAt(index, &record) || seen.contains(record.identity())) {
      return;
    }
    seen.insert(record.identity());
    records.append(record);
  };
  const QModelIndexList selectedRows = m_treeView->selectionModel()->selectedRows();
  for (const QModelIndex &index : selectedRows) {
    appendIndex(index);
  }
  if (records.isEmpty()) {
    appendIndex(m_treeView->currentIndex());
  }
  return records;
}

bool AllRepositoriesView::repositoryHasStagedChanges(const QString &repositoryRoot) const {
  const GitSearchResult result = m_results.value(canonicalRepositoryPath(repositoryRoot));
  for (const GitItem &item : result.workingTree) {
    if (item.untracked) {
      continue;
    }
    if (item.indexStatus != ' ' && item.indexStatus != '?' && item.indexStatus != '!') {
      return true;
    }
  }
  return false;
}

QString AllRepositoriesView::commitTargetRepository() const {
  const QList<RepositoryGitItem> selected = selectedRepositoryItems();
  if (!selected.isEmpty()) {
    return canonicalRepositoryPath(selected.first().repositoryRoot);
  }
  if (m_treeView) {
    const QModelIndex current = m_treeView->currentIndex();
    if (current.isValid() &&
        m_model->kindAt(current) == AggregateGitModel::ItemKind::Repository) {
      const QString root =
          current.data(AggregateGitModel::RepositoryRootRole).toString();
      if (!root.isEmpty()) {
        return canonicalRepositoryPath(root);
      }
    }
  }
  if (m_repositoryRoots.size() == 1) {
    return m_repositoryRoots.first();
  }
  QStringList stagedRoots;
  for (const QString &root : m_repositoryRoots) {
    if (repositoryHasStagedChanges(root)) {
      stagedRoots.append(root);
    }
  }
  return stagedRoots.size() == 1 ? stagedRoots.first() : QString();
}

QString AllRepositoriesView::recordBackup(const QString &repositoryRoot,
                                          const GitOperationResult &result) {
  if (!result.hasBackup()) {
    return QString();
  }
  QString error;
  const PatchBackupEntry entry = GitPatchBackup::record(
      repositoryRoot, result.operation, result.summary, result.files,
      result.worktreeBackupPatch, result.indexBackupPatch, &error);
  if (!entry.id.isEmpty()) {
    return QString();
  }
  return error.isEmpty() ? QStringLiteral("Could not record patch backup.") : error;
}

void AllRepositoriesView::refreshAfterMutation(const QStringList &roots) {
  for (const QString &root : roots) {
    clearDiffCachesForRoot(root);
    refreshRepository(root);
  }
  restartDiffQueue();
}

void AllRepositoriesView::runSelectionOperation(FileSelectionOperation operation) {
  const QList<RepositoryGitItem> selected = selectedRepositoryItems();
  if (selected.isEmpty()) {
    m_statusLabel->setText(QStringLiteral("Select one or more changed files first."));
    updateActionStates();
    return;
  }

  QStringList roots;
  QHash<QString, QList<GitItem>> grouped;
  for (const RepositoryGitItem &record : selected) {
    const QString root = canonicalRepositoryPath(record.repositoryRoot);
    if (!grouped.contains(root)) {
      roots.append(root);
    }
    grouped[root].append(record.item);
  }

  int changed = 0;
  QStringList failures;
  for (const QString &root : roots) {
    GitOperationResult result;
    switch (operation) {
    case FileSelectionOperation::Stage:
      result = GitOps::stage(root, grouped.value(root));
      break;
    case FileSelectionOperation::Unstage:
      result = GitOps::unstage(root, grouped.value(root));
      break;
    case FileSelectionOperation::Discard:
      result = GitOps::discard(root, grouped.value(root));
      break;
    }
    if (result.hasBackup()) {
      const QString backupError = recordBackup(root, result);
      if (!backupError.isEmpty()) {
        failures.append(QStringLiteral("backup: %1").arg(backupError));
      }
    }
    if (!result.error.isEmpty()) {
      failures.append(result.error);
    }
    changed += result.files.size();
  }

  const QString verb = operation == FileSelectionOperation::Stage
                           ? QStringLiteral("Staged")
                           : (operation == FileSelectionOperation::Unstage
                                  ? QStringLiteral("Unstaged")
                                  : QStringLiteral("Discarded"));
  QString text = changed > 0 ? QStringLiteral("%1 %2 file(s).").arg(verb).arg(changed)
                             : QStringLiteral("Nothing changed.");
  if (!failures.isEmpty()) {
    text += QStringLiteral(" ") + failures.join(QStringLiteral("; "));
  }
  m_statusLabel->setText(text);
  refreshAfterMutation(roots);
  updateActionStates();
}

void AllRepositoriesView::stageSelectedFiles() {
  runSelectionOperation(FileSelectionOperation::Stage);
}

void AllRepositoriesView::unstageSelectedFiles() {
  runSelectionOperation(FileSelectionOperation::Unstage);
}

void AllRepositoriesView::discardSelectedFiles() {
  runSelectionOperation(FileSelectionOperation::Discard);
}

void AllRepositoriesView::commitStaged() {
  const QString message = m_commitEdit ? m_commitEdit->text() : QString();
  const bool amend = m_amendCheck && m_amendCheck->isChecked();
  const QString root = commitTargetRepository();
  if (root.isEmpty()) {
    m_statusLabel->setText(
        QStringLiteral("Select a file or repository row to commit."));
    return;
  }

  const GitOperationResult result = GitOps::commit(root, message, amend);
  if (!result.ok) {
    m_statusLabel->setText(result.error);
    return;
  }
  QStringList failures;
  if (result.hasBackup()) {
    const QString backupError = recordBackup(root, result);
    if (!backupError.isEmpty()) {
      failures.append(QStringLiteral("backup: %1").arg(backupError));
    }
  }
  QString text = result.summary + QStringLiteral(".");
  if (!failures.isEmpty()) {
    text += QStringLiteral(" ") + failures.join(QStringLiteral("; "));
  }
  if (m_commitEdit) {
    m_commitEdit->clear();
  }
  if (m_amendCheck) {
    m_amendCheck->setChecked(false);
  }
  m_statusLabel->setText(text);
  refreshAfterMutation({root});
  updateActionStates();
}

void AllRepositoriesView::openRevertBackups() {
  if (m_repositoryRoots.isEmpty()) {
    m_statusLabel->setText(QStringLiteral("No repositories open."));
    return;
  }
  RevertBackupsDialog dialog(m_repositoryRoots, this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }
  const QList<PatchBackupEntry> chosen = dialog.selectedEntries();
  if (chosen.isEmpty()) {
    return;
  }

  const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined(chosen);
  int applied = 0;
  QStringList failures;
  QStringList touchedRoots;
  for (const PatchBackupApplyOutcome &outcome : outcomes) {
    if (!touchedRoots.contains(outcome.repositoryRoot)) {
      touchedRoots.append(outcome.repositoryRoot);
    }
    applied += outcome.appliedCount;
    if (!outcome.ok) {
      failures.append(QStringLiteral("%1: %2")
                          .arg(QFileInfo(outcome.repositoryRoot).fileName(), outcome.error));
    }
  }
  if (!touchedRoots.isEmpty()) {
    refreshAfterMutation(touchedRoots);
  }
  QString text = QStringLiteral("Applied %1 stored patch(es).").arg(applied);
  if (!failures.isEmpty()) {
    text += QStringLiteral(" ") + failures.join(QStringLiteral("; "));
  }
  m_statusLabel->setText(text);
  updateActionStates();
}

void AllRepositoriesView::updateActionStates() {
  if (!m_stageButton || !m_unstageButton || !m_discardButton || !m_commitButton) {
    return;
  }
  const QList<RepositoryGitItem> selected = selectedRepositoryItems();
  bool canStage = false;
  bool canUnstage = false;
  for (const RepositoryGitItem &record : selected) {
    canStage = canStage || AggregateGitModel::hasUnstagedChanges(record.item);
    canUnstage = canUnstage || AggregateGitModel::hasStagedChanges(record.item);
  }
  m_stageButton->setEnabled(canStage);
  m_unstageButton->setEnabled(canUnstage);
  m_discardButton->setEnabled(!selected.isEmpty());

  const bool amend = m_amendCheck && m_amendCheck->isChecked();
  m_commitButton->setText(amend ? QStringLiteral("Amend") : QStringLiteral("Commit"));
  const bool hasMessage = m_commitEdit && !m_commitEdit->text().trimmed().isEmpty();
  m_commitButton->setEnabled(!commitTargetRepository().isEmpty() && (amend || hasMessage));
}

void AllRepositoriesView::showTreeContextMenu(const QPoint &pos) {
  const QModelIndex index = m_treeView->indexAt(pos);
  if (!index.isValid()) {
    return;
  }
  RepositoryGitItem record;
  const bool onFile = m_model->repositoryItemAt(index, &record);
  if (!m_treeView->selectionModel()->isSelected(index)) {
    m_treeView->setCurrentIndex(index);
  }
  QMenu menu(this);
  QAction *stageAction = menu.addAction(QStringLiteral("Stage"));
  QAction *unstageAction = menu.addAction(QStringLiteral("Unstage"));
  QAction *discardAction = menu.addAction(QStringLiteral("Discard changes"));
  QAction *editAction = menu.addAction(QStringLiteral("Edit file"));
  editAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));
  editAction->setEnabled(onFile && !GitQuery::isImageFile(record.item.filePath));
  const QList<RepositoryGitItem> selected = selectedRepositoryItems();
  bool canStage = false;
  bool canUnstage = false;
  for (const RepositoryGitItem &record : selected) {
    canStage = canStage || AggregateGitModel::hasUnstagedChanges(record.item);
    canUnstage = canUnstage || AggregateGitModel::hasStagedChanges(record.item);
  }
  stageAction->setEnabled(canStage);
  unstageAction->setEnabled(canUnstage);
  discardAction->setEnabled(onFile || !selected.isEmpty());
  QAction *chosen = menu.exec(m_treeView->viewport()->mapToGlobal(pos));
  if (chosen == stageAction) {
    stageSelectedFiles();
  } else if (chosen == unstageAction) {
    unstageSelectedFiles();
  } else if (chosen == discardAction) {
    discardSelectedFiles();
  } else if (chosen == editAction) {
    toggleSelectedEditor();
  }
}
