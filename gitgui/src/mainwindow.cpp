#include "mainwindow.h"
#include <common-qt/ui.h>
#include <common-qt/code.h>

#include "diffview.h"
#include "imagediffview.h"

#include "fileeditorpane.h"
#include "gitstatuswatcher.h"
#include "repohistory.h"
#include "revertdialog.h"
#include "snapshotdialog.h"


#include <common-qt/widgets.h>
#include <QStackedWidget>
#include <QTabBar>


namespace {

/// Characters of a commit message shown before the file name. A fixed cut
/// keeps the file column at one x position for every file of a commit.
constexpr int kCommitMessageChars = 16;

/// How much of the error red is mixed into an uncommitted row's surface: enough
/// to read as its own section, not so much that the text loses contrast.
constexpr double kUncommittedTint = 0.16;

QString shortCommitSubject(const QString &subject) {
  const QString collapsed = subject.simplified();
  if (collapsed.size() <= kCommitMessageChars) {
    return collapsed;
  }
  return collapsed.left(kCommitMessageChars) + QChar(0x2026);
}

/// The help popover body for the search bar's question button. Field filters
/// and the path glob are the whole grammar, so this is the whole table.
} // namespace

bool MainWindow::paneKeepsBuffer(const FileEditorPane *pane) {
  if (!pane || pane->filePath().isEmpty()) {
    return false;
  }
  return pane->isDirty() || pane->isDeletedOnDisk() ||
         (!pane->isHistoricalContent() && !QFileInfo::exists(pane->filePath()));
}

CommonUi::StandardListItemOptions
GitItemDelegate::extractOptions(const QStyleOptionViewItem &option,
                                const QModelIndex &index) const {
  auto opts = baseOptions(option, index);
  const QChar status = index.data(StatusRole).toChar();

  // Unsaved editor changes put a dot over the row's left edge, so the text
  // gives way for it.
  if (index.data(DirtyRole).toBool()) {
    opts.indent += 10;
  }

  // Every row is a single line. The file rows lead with the (cut) commit
  // message in a smaller font, then the file name; a coalesced row is one
  // commit, so its subject takes the title slot at full size.
  opts.subtitleOnSecondLine = false;
  opts.height = 30;
  opts.titlePointSize = 9;
  opts.subtitlePointSize = 10;
  opts.titleBold = false;
  opts.titleColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
  opts.title = shortCommitSubject(index.data(CommitSubjectRole).toString());

  if (index.data(CoalescedRole).toBool()) {
    opts.title = index.data(Qt::DisplayRole).toString();
    // The file count is the trailing badge; leaving the subtitle set as well
    // would print it twice on the single line.
    opts.subtitle.clear();
    opts.titlePointSize = 10;
    opts.subtitlePointSize = 9;
    opts.titleBold = true;
    opts.titleColor = index.data(WorkingTreeRole).toBool()
                          ? CommonUi::themeColor(CommonUi::ColorRole::WarningText)
                          : CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
    opts.trailingText = QStringLiteral("%1 files").arg(index.data(FileCountRole).toInt());
    opts.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
    const bool workingTreeGroup = index.data(WorkingTreeRole).toBool();
    opts.accent = workingTreeGroup ? CommonUi::themeColor(CommonUi::ColorRole::Warning)
                                   : CommonUi::themeColor(CommonUi::ColorRole::Border);
    if (workingTreeGroup && !opts.isSelected) {
      // The uncommitted group is the one part of the list that is not history:
      // a red wash keeps it apart from the commits below it at a glance.
      opts.background = CommonUi::tintedSurface(CommonUi::themeColor(CommonUi::ColorRole::Error),
                                                kUncommittedTint);
    }

    // The commit date follows the subject in the accent ink, so a per-commit
    // row still carries "when" without a second line. The subject gives way:
    // it is elided to leave room for the date and the file-count badge.
    const QString date = index.data(CommitDateRole).toString();
    if (!date.isEmpty()) {
      QFont subjectFont = option.font;
      subjectFont.setPointSize(opts.titlePointSize);
      subjectFont.setBold(true);
      QFont metaFont = option.font;
      metaFont.setPointSize(opts.subtitlePointSize);
      const QFontMetrics subjectMetrics(subjectFont);
      const QFontMetrics metaMetrics(metaFont);

      // Text margins and card insets from StandardListItemDelegate::paint(),
      // plus the two gaps around the date.
      const int kRowChrome = 20 + opts.indent;
      constexpr int kGap = 8;
      const int reserved = kRowChrome + metaMetrics.horizontalAdvance(opts.trailingText) + kGap +
                           metaMetrics.horizontalAdvance(date) + kGap;
      const int available = option.rect.width() - reserved;
      if (available > 0) {
        opts.title = subjectMetrics.elidedText(opts.title, Qt::ElideRight, available);
        opts.subtitle = date;
        opts.subtitleColor = CommonUi::themeColor(CommonUi::ColorRole::AccentText);
      }
    }
    return opts;
  }

  if (index.data(WorkingTreeRole).toBool() && !opts.isSelected) {
    // Uncommitted rows carry a red wash so they stand out from the history
    // below them; the status stripe and label still say which kind of change.
    opts.background =
        CommonUi::tintedSurface(CommonUi::themeColor(CommonUi::ColorRole::Error), kUncommittedTint);
  }

  // The commit message occupies the leading column; the file name follows it,
  // coloured from the commit hash so one commit's files share a shade.
  opts.subtitle = index.data(FilePathRole).toString();
  const QString commitHash = index.data(CommitHashRole).toString();
  const QString colourSeed =
      commitHash.isEmpty() ? index.data(CommitSubjectRole).toString() : commitHash;
  opts.subtitleColor = CommonUi::getTagStyle(colourSeed).text;

  // Stage colours are role lookups, so they follow the shared palette. Only the
  // label at the end of the line and the accent stripe change with the status;
  // the file name keeps its commit colour.
  if (status == 'D') {
    opts.trailingText = QStringLiteral("DELETED");
    opts.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::ErrorText);
    opts.accent = CommonUi::themeColor(CommonUi::ColorRole::Error);
  } else if (status == 'A') {
    opts.trailingText = QStringLiteral("ADDED");
    opts.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::SuccessText);
    opts.accent = CommonUi::themeColor(CommonUi::ColorRole::Success);
  } else if (status == 'M') {
    opts.trailingText = QStringLiteral("MODIFIED");
    opts.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::Accent);
    opts.accent = CommonUi::themeColor(CommonUi::ColorRole::Accent);
  } else if (status == 'R') {
    opts.trailingText = QStringLiteral("RENAMED");
    opts.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::Violet);
    opts.accent = CommonUi::themeColor(CommonUi::ColorRole::Violet);
  } else {
    opts.trailingText = QString(status);
    opts.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
    opts.accent = CommonUi::themeColor(CommonUi::ColorRole::Border);
  }

  if (opts.isSelected && index.data(InvalidSelectionRole).toBool()) {
    opts.background =
        CommonUi::tintedSurface(CommonUi::themeColor(CommonUi::ColorRole::Error), 0.25);
    opts.border = CommonUi::themeColor(CommonUi::ColorRole::ErrorText);
    opts.borderDashed = true;
    opts.accent = CommonUi::themeColor(CommonUi::ColorRole::Error);
    opts.titleColor = CommonUi::themeColor(CommonUi::ColorRole::ErrorText);
    opts.subtitleColor = CommonUi::themeColor(CommonUi::ColorRole::ErrorText);
  }

  return opts;
}

void GitItemDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                            const QModelIndex &index) const {
  CommonUi::StandardListItemDelegate::paint(painter, option, index);
  if (!index.data(DirtyRole).toBool()) {
    return;
  }
  const QRect cell = option.rect.adjusted(2, 1, -2, -1);
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setPen(Qt::NoPen);
  painter->setBrush(CommonUi::themeColor(CommonUi::ColorRole::Warning));
  painter->drawEllipse(QPointF(cell.left() + 9, cell.center().y()), 4.0, 4.0);
  painter->restore();
}

void GitItemDelegate::paintSubtitle(QPainter *painter, const QRect &rect, const QFont &font,
                                    const CommonUi::StandardListItemOptions &options,
                                    const QModelIndex &index) const {
  const QString path = index.data(FilePathRole).toString();
  if (path.isEmpty()) {
    CommonUi::StandardListItemDelegate::paintSubtitle(painter, rect, font, options, index);
    return;
  }

  // The file name is the row's primary fact: it keeps the message one size
  // smaller and a bold weight, in the commit's colour.
  QFont fileFont = font;
  fileFont.setBold(true);
  painter->setFont(fileFont);
  const QColor color = options.subtitleColor.isValid()
                           ? options.subtitleColor
                           : CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  const QFontMetrics metrics(fileFont);
  CommonUi::Text::drawHighlightedText(painter, rect, Qt::AlignLeft | Qt::AlignVCenter,
                                      metrics.elidedText(path, Qt::ElideRight, rect.width()),
                                      options.subtitleHighlightTerms, color);
}

MainWindow::MainWindow(const QString &initialRepo, const QString &initialPattern, QWidget *parent)
    : QWidget(parent) {
  m_imageDiffCache.setSizeFunction(
      [](const QString &, const ImageDiffLoadResult &result) {
        return static_cast<qint64>(result.data.oldImage.sizeInBytes()) +
               static_cast<qint64>(result.data.newImage.sizeInBytes()) +
               static_cast<qint64>(result.data.diffImage.sizeInBytes()) +
               static_cast<qint64>(result.textDiff.size()) * 2 +
               static_cast<qint64>(result.error.size() + result.filePath.size() +
                                   result.oldLabel.size() + result.newLabel.size());
      });
  m_imageDiffCache.setByteBudget(160LL * 1024 * 1024);
  // Created before the first setRepositoryPath(): that call points it at the
  // repository too, and the signals are only emitted once the UI exists.
  m_statusWatcher = new GitStatusWatcher(this);
  connect(m_statusWatcher, &GitStatusWatcher::workingTreeChanged, this,
          [this]() {
            emit repositoryWorkingTreeChanged(m_repoPath);
            refreshWorkingTree();
          });
  connect(m_statusWatcher, &GitStatusWatcher::historyChanged, this, [this]() {
    emit repositoryHistoryChanged(m_repoPath);
    startSearch();
  });

  setRepositoryPath(GitQuery::findRepositoryRoot(initialRepo));
  setupUi();

  // Window geometry belongs to the tabbed container (GitGuiWindow): one saver
  // for the window, not one per tab.

  CommonUi::EscapeHandler::install(
      this, {.onSingleEscape =
                 [this]() {
                   if (m_findBar && m_findBar->isVisible()) {
                     m_findBar->closeBar();
                     return true;
                   }
                   // The editor's external-change overlay is
                   // dismissed here, so the editor does not
                   // register a second Esc shortcut that
                   // would shadow this handler.
                   if (m_editorPane && m_editorPane->isExternalDiffVisible()) {
                     m_editorPane->dismissExternalDiff();
                     return true;
                   }
                   if (m_searchEdit && !m_searchEdit->text().isEmpty()) {
                     m_searchEdit->clear();
                     return true;
                   }
                   return false;
                 },
             // Closing every window (instead of
             // QApplication::quit()) runs the close
             // handlers, so unsaved edits are asked
             // about rather than discarded.
             .onDoubleEscape = []() { QApplication::closeAllWindows(); },
             .doubleEscapeTimeoutMs = 600});

  auto *shortcuts = new CommonUi::ShortcutMap(this);
  shortcuts->add(QKeySequence("Ctrl+Q"), []() { QApplication::closeAllWindows(); }, "Quit");
  shortcuts->add(QKeySequence("Ctrl+F"), [this]() { openFindOrFocusSearch(); }, "Find");
  shortcuts->add(QKeySequence("Ctrl+D"), [this]() { toggleViewMode(); }, "Toggle view mode");
  shortcuts->add(QKeySequence("Ctrl+E"), [this]() { toggleEditMode(); }, "Edit file");
  shortcuts->add(QKeySequence("Ctrl+Shift+S"), [this]() { openSnapshotsDialog(); }, "Snapshots");
  shortcuts->add(QKeySequence("Ctrl+Alt+C"), [this]() { copyCurrentPath(); }, "Copy path");
  shortcuts->add(
      QKeySequence("Ctrl+Shift+C"), [this]() { copyCurrentCommitHash(); }, "Copy commit hash");
  shortcuts->add(
      QKeySequence("F1"),
      [this, shortcuts]() { shortcuts->showHelpDialog(this, "Git GUI Shortcuts"); },
      "Keyboard shortcuts");
  shortcuts->add(
      QKeySequence("Ctrl+,"),
      [this]() {
        CommonUi::UiSettingsDialog dialog(QStringLiteral("gitgui"),
                                          QStringLiteral("Git GUI Settings"), this);
        dialog.exec();
      },
      "UI settings");

  if (!initialPattern.trimmed().isEmpty()) {
    m_searchEdit->setText(initialPattern.trimmed());
  } else {
    m_searchEdit->setText(QStringLiteral("**/*"));
  }

  startSearch();
}

MainWindow::~MainWindow() {
  // Cancel before the queues join: no result may land on a half-destroyed
  // window, and a running `git log` must not delay the close.
  if (m_imageDiffQueue) {
    m_imageDiffQueue->cancelAll();
    delete m_imageDiffQueue;
    m_imageDiffQueue = nullptr;
  }
  if (m_searchQueue) {
    m_searchQueue->cancelAll();
    delete m_searchQueue;
    m_searchQueue = nullptr;
  }
  if (m_workingTreeQueue) {
    m_workingTreeQueue->cancelAll();
    delete m_workingTreeQueue;
    m_workingTreeQueue = nullptr;
  }
}

bool MainWindow::hasUnsavedChanges() const {
  // A file deleted underneath a clean buffer counts too: the buffer is then the
  // only copy left, and closing would drop it without a word. The pane notices
  // a deletion only after its debounce, so the file's absence is checked here
  // as well, and a close during that window still asks.
  if (keepsEditorBuffer()) {
    return true;
  }
  // Content tabs keep one editor pane each; any of them can own the only copy
  // of a file even while another tab or view mode is on screen.
  for (auto it = m_fileTabStates.constBegin(); it != m_fileTabStates.constEnd(); ++it) {
    if (tabEditorKeepsBuffer(it->editorPane)) {
      return true;
    }
  }
  return false;
}

QString MainWindow::unsavedFilePath() const {
  if (m_editorPane && keepsEditorBuffer()) {
    return m_editorPane->filePath();
  }
  for (auto it = m_fileTabStates.constBegin(); it != m_fileTabStates.constEnd(); ++it) {
    if (tabEditorKeepsBuffer(it->editorPane)) {
      return it->editorPane->filePath();
    }
  }
  return m_editorPane ? m_editorPane->filePath() : QString();
}

bool MainWindow::saveUnsavedChanges() {
  if (m_editorPane) {
    // A clean buffer still has to be written when its file was deleted on disk:
    // the pane then holds the only copy, and "Save changes" in the close prompt
    // must actually recreate it instead of closing over it. The file's absence is
    // checked here too, because the pane only notices a deletion when its external
    // change debounce fires, and the prompt can come first.
    if (m_editorPane->isDirty() || m_editorPane->isDeletedOnDisk() ||
        (keepsEditorBuffer() && !QFileInfo::exists(m_editorPane->filePath()))) {
      // A buffer with no path (no file, or a refused open) has nowhere to go.
      if (m_editorPane->filePath().isEmpty()) {
        return false;
      }
      if (!m_editorPane->save()) {
        return false;
      }
    }
  }

  for (auto it = m_fileTabStates.begin(); it != m_fileTabStates.end(); ++it) {
    FileEditorPane *pane = it->editorPane;
    if (!tabEditorKeepsBuffer(pane)) {
      continue;
    }
    // A buffer with no path has nowhere to go; every other pending buffer is
    // written before reporting success, so a failure stops the close.
    if (pane->filePath().isEmpty() || !pane->save()) {
      return false;
    }
  }
  updateDirtyRowIndicators();
  return true;
}

bool MainWindow::keepsEditorBuffer() const {
  if (!m_editorPane || m_editorPane->filePath().isEmpty()) {
    return false;
  }
  // A missing file counts: the pane notices it only after its debounce, and a
  // selection refresh in between must not clear the buffer that is then the
  // only copy of the content.
  return m_editorPane->isDirty() || m_editorPane->isDeletedOnDisk() ||
         !QFileInfo::exists(m_editorPane->filePath());
}

void MainWindow::discardUnsavedChanges() {
  if (m_editorPane) {
    m_editorPane->discardUnsavedChanges();
  }
  // Discarding drops the unsaved buffers from every open file tab.
  for (auto it = m_fileTabStates.begin(); it != m_fileTabStates.end(); ++it) {
    if (!it->editorPane) {
      continue;
    }
    it->editorPane->discardUnsavedChanges();
    updateFileTabTitle(it.key());
  }
  updateEditorChrome();
  updateDirtyRowIndicators();
  emit unsavedChangesChanged(hasUnsavedChanges());
}

void MainWindow::writeRecoveryDrafts() {
  if (m_editorPane) {
    m_editorPane->saveRecoveryDraft();
  }
  for (auto it = m_fileTabStates.constBegin(); it != m_fileTabStates.constEnd(); ++it) {
    if (it->editorPane) {
      it->editorPane->saveRecoveryDraft();
    }
  }
}

bool MainWindow::resolveUnsavedChanges(const QString &action) {
  if (!hasUnsavedChanges()) {
    return true;
  }

  const QString fileName = QFileInfo(unsavedFilePath()).fileName();
  const CommonUi::UnsavedChangesChoice choice = CommonUi::promptUnsavedChanges(
      this, QStringLiteral("\u201c%1\u201d has unsaved changes. Save them before you %2?")
                .arg(fileName, action));
  switch (choice) {
  case CommonUi::UnsavedChangesChoice::Save:
    return saveUnsavedChanges();
  case CommonUi::UnsavedChangesChoice::Discard:
    // The user chose to let the edits go; drop the buffer (and its recovery
    // draft) so neither can outlive the repository it belongs to.
    discardUnsavedChanges();
    return true;
  case CommonUi::UnsavedChangesChoice::Cancel:
    break;
  }
  return false;
}

void MainWindow::setRepositoryPath(const QString &repoPath) {
  m_repoPath = repoPath;
  if (m_statusWatcher) {
    m_statusWatcher->setRepository(m_repoPath);
  }
  if (!m_repoPath.isEmpty()) {
    RepoHistory().add(m_repoPath);
  }
  if (m_chooseRepoBtn) {
    m_chooseRepoBtn->setToolTip(m_repoPath.isEmpty() ? QStringLiteral("Select a git directory")
                                                     : QDir::toNativeSeparators(m_repoPath));
  }
  emit repositoryChanged(m_repoPath);
}

bool MainWindow::switchRepository(const QString &repositoryRoot) {
  // The editor writes to the working tree it was opened from: switching
  // repositories under a dirty buffer would leave its edits pointing at a
  // file that is no longer part of this view.
  if (!resolveUnsavedChanges(QStringLiteral("switch to another repository"))) {
    return false;
  }
  setRepositoryPath(repositoryRoot);
  m_diffCache.clear();
  m_imageDiffCache.clear();
  startSearch();
  return true;
}

void MainWindow::chooseRepository() {
  const QString current = m_repoPath.isEmpty() ? QDir::currentPath() : m_repoPath;
  const QString dir = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Select Git Repository Directory"), current);
  if (!dir.isEmpty()) {
    const QString root = GitQuery::findRepositoryRoot(dir);
    if (!root.isEmpty()) {
      switchRepository(root);
    } else {
      m_statusMessage->setText(
          QStringLiteral("Directory '%1' is not inside a git repository.").arg(dir));
    }
  }
}

void MainWindow::activateWithPayload(const QString &payload) {
  CommonUi::SingleInstance::activateWindow(this);
  const QString trimmed = payload.trimmed();
  if (!trimmed.isEmpty()) {
    if (QFileInfo::exists(trimmed)) {
      const QString root = GitQuery::findRepositoryRoot(trimmed);
      if (!root.isEmpty() && root != m_repoPath) {
        if (!switchRepository(root)) {
          return;
        }
      }
    } else {
      m_searchEdit->setText(trimmed);
      startSearch();
    }
  }
  m_searchEdit->setFocus();
  m_searchEdit->selectAll();
}

void MainWindow::setSearchQuery(const QString &query) {
  m_searchEdit->setText(query);
  startSearch();
  m_searchEdit->setFocus();
  m_searchEdit->selectAll();
}

void MainWindow::onSearchFilterChanged() {
  m_searchDebouncer->cancel();
  startSearch();
}

void MainWindow::ensureSearchQueues() {
  if (!m_searchQueue) {
    m_searchQueue = new CommonUi::JobQueue<GitSearchRequest, GitSearchResult>(this, 1);
    m_searchQueue->setHandlers(
        nullptr,
        [this](quint64, const GitSearchResult &result) {
          m_searchInFlight = false;
          applySearchResult(result);
          // A filesystem burst during the search was coalesced into this flag:
          // now that its rows are in, one status pass catches up.
          if (m_workingTreeRefreshPending) {
            m_workingTreeRefreshPending = false;
            refreshWorkingTree();
          }
        },
        nullptr);
  }
  if (!m_workingTreeQueue) {
    m_workingTreeQueue = new CommonUi::JobQueue<GitSearchRequest, GitSearchResult>(this, 1);
    m_workingTreeQueue->setHandlers(
        nullptr, [this](quint64, const GitSearchResult &result) { applyWorkingTreeResult(result); },
        nullptr);
  }
}

void MainWindow::ensureImageDiffQueue() {
  if (m_imageDiffQueue) {
    return;
  }
  m_imageDiffQueue = new CommonUi::JobQueue<ImageDiffRequest, ImageDiffLoadResult>(this, 1);
  m_activeImageDiffGeneration = m_imageDiffQueue->generation();
  m_imageDiffQueue->setHandlers(
      nullptr,
      [this](quint64 generation, const ImageDiffLoadResult &result) {
        if (generation != m_activeImageDiffGeneration || !m_imageDiffView) {
          return;
        }
        if (!result.identity.isEmpty()) {
          m_imageDiffCache.insert(result.identity, result);
        }
        applyImageDiffResult(result);
      },
      nullptr);
}

void MainWindow::cancelPendingImageDiff() {
  if (!m_imageDiffQueue) {
    return;
  }
  m_activeImageDiffGeneration = m_imageDiffQueue->startGeneration();
}

void MainWindow::applyImageDiffResult(const ImageDiffLoadResult &result) {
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
  if (m_diffView) {
    m_diffView->setDiff(result.textDiff, result.filePath);
    m_diffView->hide();
  }
  if (m_previewPane) {
    m_previewPane->hide();
  }
  m_imageDiffView->show();
}

void MainWindow::startSearch() {
  m_searchDebouncer->cancel();
  if (m_repoPath.isEmpty()) {
    m_statusMessage->setText(QStringLiteral("Cannot search: no git repository chosen."));
    return;
  }

  // `git log --all --full-history` takes seconds on a large repository. It runs
  // on a worker: the old synchronous call froze the window (and blocked the
  // event loop that would have repainted it) on every keystroke and commit.
  ensureSearchQueues();
  const GitSearchRequest request{m_repoPath,
                                 GitQuery::parseSearchQuery(m_searchEdit->text()),
                                 m_diffFilterCombo->currentData().toString(),
                                 m_dateRangeCombo->currentData().toString(),
                                 m_maxCountCombo->currentData().toInt(),
                                 m_coalesceByCommit};

  m_statusMessage->setText(QStringLiteral("Searching Git history…"));
  m_searchInFlight = true;
  const quint64 generation = m_searchQueue->startGeneration();
  m_searchQueue->submit(
      generation, request,
      [](const GitSearchRequest &jobRequest, const auto &cancelled, const auto &) {
        return GitQuery::executeSearchRequest(jobRequest, cancelled);
      });
}

void MainWindow::applySearchResult(const GitSearchResult &result) {
  m_historyItems = result.history;
  m_commitHistoryItems = result.commitHistory;
  m_workingTreeItems = result.workingTree;
  m_workingTreeFingerprint = result.workingTreeFingerprint;

  if (!result.error.isEmpty()) {
    m_lastSearchStatus = QStringLiteral("Git error: %1").arg(result.error);
  } else if (m_workingTreeItems.isEmpty()) {
    m_lastSearchStatus =
        QStringLiteral("Found %1 historical file change(s)").arg(m_historyItems.size());
  } else {
    m_lastSearchStatus = QStringLiteral("Found %1 historical file change(s), %2 uncommitted")
                             .arg(m_historyItems.size())
                             .arg(m_workingTreeItems.size());
  }
  m_statusMessage->setText(m_lastSearchStatus);

  populateResultsList();
  emit searchFinished();
}

void MainWindow::refreshWorkingTree() {
  if (m_repoPath.isEmpty() || !m_listView) {
    return;
  }
  if (m_searchInFlight) {
    // A full search is already running and will report the working tree
    // itself; asking git a second time would only queue up another status.
    m_workingTreeRefreshPending = true;
    return;
  }

  // Real-time refreshes must not steal the user's place in the list.
  const std::optional<GitItem> selected = currentItem();
  m_refreshKeepPath = selected ? selected->filePath : QString();
  m_refreshKeepHash = selected ? selected->commitHash : QString();

  ensureSearchQueues();
  const GitSearchRequest request{
      m_repoPath,
      GitQuery::parseSearchQuery(m_searchEdit ? m_searchEdit->text() : QString()),
      m_diffFilterCombo ? m_diffFilterCombo->currentData().toString() : QString(), QString(), 0};
  const quint64 generation = m_workingTreeQueue->startGeneration();
  m_workingTreeQueue->submit(
      generation, request,
      [](const GitSearchRequest &jobRequest, const auto &cancelled, const auto &) {
        return GitQuery::executeWorkingTreeRequest(jobRequest, cancelled);
      });
}

void MainWindow::applyWorkingTreeResult(const GitSearchResult &result) {
  if (!result.error.isEmpty()) {
    m_lastSearchStatus = QStringLiteral("Git error: %1").arg(result.error);
    m_statusMessage->setText(m_lastSearchStatus);
    return;
  }
  if (result.workingTreeFingerprint == m_workingTreeFingerprint) {
    return;
  }

  m_workingTreeItems = result.workingTree;
  m_workingTreeFingerprint = result.workingTreeFingerprint;
  m_diffCache.clear();
  m_imageDiffCache.clear();
  populateResultsList();
  if (!m_refreshKeepPath.isEmpty()) {
    selectItemByPath(m_refreshKeepPath, m_refreshKeepHash);
  }
  emit searchFinished();
}

bool MainWindow::selectItemByPath(const QString &filePath, const QString &commitHash) {
  for (int row = 0; row < m_listModel.rowCount(); ++row) {
    bool matches = false;
    if (m_coalesceByCommit) {
      if (row < m_commitGroups.size()) {
        const GitCommitGroup &group = m_commitGroups[row];
        matches = !commitHash.isEmpty() && group.commitHash == commitHash;
        if (!matches) {
          for (const GitItem &item : group.files) {
            if (item.filePath == filePath) {
              matches = true;
              break;
            }
          }
        }
      }
    } else if (row < m_currentItems.size()) {
      matches =
          m_currentItems[row].filePath == filePath && m_currentItems[row].commitHash == commitHash;
    }
    if (!matches) {
      continue;
    }
    const QModelIndex index = m_listModel.index(row, 0);
    m_listView->setCurrentIndex(index);
    m_listView->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect |
                                                    QItemSelectionModel::Rows);
    return true;
  }
  return false;
}

void MainWindow::populateResultsList() {
  m_currentItems = m_workingTreeItems;
  m_currentItems.append(m_historyItems);

  m_commitGroups.clear();
  if (!m_workingTreeItems.isEmpty()) {
    // Uncommitted changes have no commit of their own: one synthetic leading
    // group keeps them together in the per-commit view too.
    GitCommitGroup group;
    group.commitSubject = QStringLiteral("Uncommitted changes");
    group.workingTree = true;
    group.files = m_workingTreeItems;
    m_commitGroups.append(group);
  }
  m_commitGroups.append(GitQuery::groupByCommit(m_commitHistoryItems));

  m_validStartRow = -1;
  m_validEndRow = -1;
  m_invalidSelectedRows.clear();
  m_listModel.clear();

  if (m_coalesceByCommit) {
    for (int i = 0; i < m_commitGroups.size(); ++i) {
      const GitCommitGroup &group = m_commitGroups[i];
      auto *rowItem = new QStandardItem(group.commitSubject);
      rowItem->setData(group.commitSubject, Qt::DisplayRole);
      rowItem->setData(QStringLiteral("%1 file(s)").arg(group.fileCount()), CommonUi::SubtitleRole);
      rowItem->setData(group.commitHash, GitItemDelegate::CommitHashRole);
      rowItem->setData(group.commitAbbrev, GitItemDelegate::CommitAbbrevRole);
      rowItem->setData(group.commitDate, GitItemDelegate::CommitDateRole);
      rowItem->setData(group.author, GitItemDelegate::AuthorRole);
      // Empty on purpose: the subtitle carries the file count, and
      // paintSubtitle would otherwise repeat the commit subject.
      rowItem->setData(QString(), GitItemDelegate::CommitSubjectRole);
      rowItem->setData(true, GitItemDelegate::CoalescedRole);
      rowItem->setData(group.workingTree, GitItemDelegate::WorkingTreeRole);
      rowItem->setData(group.fileCount(), GitItemDelegate::FileCountRole);
      rowItem->setData(i, GitItemDelegate::IndexRole);
      rowItem->setData(false, GitItemDelegate::InvalidSelectionRole);
      m_listModel.appendRow(rowItem);
    }
  } else {
    for (int i = 0; i < m_currentItems.size(); ++i) {
      const auto &item = m_currentItems[i];
      auto *rowItem = new QStandardItem(item.filePath);
      rowItem->setData(item.filePath, Qt::DisplayRole);
      rowItem->setToolTip(QStringLiteral("%1\n%2").arg(item.commitSubject, item.filePath));
      rowItem->setData(item.commitHash, GitItemDelegate::CommitHashRole);
      rowItem->setData(item.commitAbbrev, GitItemDelegate::CommitAbbrevRole);
      rowItem->setData(item.commitDate, GitItemDelegate::CommitDateRole);
      rowItem->setData(item.author, GitItemDelegate::AuthorRole);
      rowItem->setData(item.commitSubject, GitItemDelegate::CommitSubjectRole);
      rowItem->setData(item.status, GitItemDelegate::StatusRole);
      rowItem->setData(item.filePath, GitItemDelegate::FilePathRole);
      rowItem->setData(item.oldFilePath, GitItemDelegate::OldFilePathRole);
      rowItem->setData(item.workingTree, GitItemDelegate::WorkingTreeRole);
      rowItem->setData(i, GitItemDelegate::IndexRole);
      rowItem->setData(false, GitItemDelegate::InvalidSelectionRole);
      rowItem->setData(false, GitItemDelegate::CoalescedRole);
      m_listModel.appendRow(rowItem);
    }
  }

  // A search rebuild replaces every row, so the first row is a fallback rather
  // than a selection the user made. Keep it from overwriting the active tab's
  // remembered rows, and put those back on top when they still exist.
  const bool tabbed = m_viewMode == ViewMode::Content && m_fileTabs && m_fileTabs->count() > 0;
  m_restoringTabSelection = tabbed;
  selectFirstResult();
  if (tabbed) {
    restoreActiveTabSelection();
  }
  m_restoringTabSelection = false;
  updateDirtyRowIndicators();
}

void MainWindow::selectFirstResult() {
  m_validStartRow = -1;
  m_validEndRow = -1;
  m_invalidSelectedRows.clear();
  if (m_listModel.rowCount() > 0) {
    const QModelIndex first = m_listModel.index(0, 0);
    m_listView->setCurrentIndex(first);
    m_listView->selectionModel()->select(first, QItemSelectionModel::ClearAndSelect |
                                                    QItemSelectionModel::Rows);
  } else {
    m_listView->setCurrentIndex(QModelIndex());
    updatePreview();
  }
}

int MainWindow::listEntryCount() const {
  return m_coalesceByCommit ? static_cast<int>(m_commitGroups.size())
                            : static_cast<int>(m_currentItems.size());
}

std::optional<GitCommitGroup> MainWindow::currentCommitGroup() const {
  if (!m_coalesceByCommit) {
    return std::nullopt;
  }
  if (m_validStartRow >= 0 && m_validStartRow < m_commitGroups.size()) {
    return m_commitGroups[m_validStartRow];
  }
  const QModelIndex cur = m_listView ? m_listView->currentIndex() : QModelIndex();
  if (!cur.isValid() || cur.row() < 0 || cur.row() >= m_commitGroups.size()) {
    return std::nullopt;
  }
  return m_commitGroups[cur.row()];
}

std::optional<GitItem> MainWindow::currentItem() const {
  if (m_coalesceByCommit) {
    const std::optional<GitCommitGroup> group = currentCommitGroup();
    if (!group || group->files.isEmpty()) {
      return std::nullopt;
    }
    return group->files.first();
  }
  if (m_validStartRow >= 0 && m_validStartRow < m_currentItems.size()) {
    return m_currentItems[m_validStartRow];
  }
  const QModelIndex cur = m_listView ? m_listView->currentIndex() : QModelIndex();
  if (!cur.isValid() || cur.row() < 0 || cur.row() >= m_currentItems.size()) {
    return std::nullopt;
  }
  return m_currentItems[cur.row()];
}

QList<GitItem> MainWindow::validSelectedItems() const {
  QList<GitItem> items;
  if (m_validStartRow < 0 || m_validEndRow < m_validStartRow || m_validEndRow >= listEntryCount()) {
    return items;
  }
  items.reserve(m_validEndRow - m_validStartRow + 1);
  for (int row = m_validStartRow; row <= m_validEndRow; ++row) {
    if (m_coalesceByCommit) {
      items.append(m_commitGroups[row].files);
    } else {
      items.append(m_currentItems[row]);
    }
  }
  return items;
}

void MainWindow::onSelectionChanged(const QItemSelection &, const QItemSelection &) {
  QList<int> selectedRows;
  if (m_listView && m_listView->selectionModel()) {
    const QModelIndexList indexes = m_listView->selectionModel()->selectedRows();
    selectedRows.reserve(indexes.size());
    for (const QModelIndex &idx : indexes) {
      if (idx.isValid() && idx.row() >= 0 && idx.row() < listEntryCount()) {
        selectedRows.append(idx.row());
      }
    }
  }
  std::sort(selectedRows.begin(), selectedRows.end());
  selectedRows.erase(std::unique(selectedRows.begin(), selectedRows.end()), selectedRows.end());

  const int prevStart = m_validStartRow;
  const int prevEnd = m_validEndRow;
  m_validStartRow = -1;
  m_validEndRow = -1;
  m_invalidSelectedRows.clear();

  if (!selectedRows.isEmpty()) {
    struct Run {
      int start;
      int end;
    };
    QList<Run> runs;
    int runStart = selectedRows.first();
    int runEnd = runStart;
    for (int i = 1; i < selectedRows.size(); ++i) {
      if (selectedRows[i] == runEnd + 1) {
        runEnd = selectedRows[i];
      } else {
        runs.append({runStart, runEnd});
        runStart = selectedRows[i];
        runEnd = runStart;
      }
    }
    runs.append({runStart, runEnd});

    int chosenRunIdx = 0;
    if (runs.size() > 1 && prevStart >= 0 && prevEnd >= prevStart) {
      int bestOverlap = 0;
      bool bestContainsPrevStart = false;
      for (int i = 0; i < runs.size(); ++i) {
        const int overlapStart = qMax(runs[i].start, prevStart);
        const int overlapEnd = qMin(runs[i].end, prevEnd);
        const int overlap = overlapEnd >= overlapStart ? (overlapEnd - overlapStart + 1) : 0;
        const bool containsPrevStart = (runs[i].start <= prevStart && prevStart <= runs[i].end);
        if (overlap > bestOverlap || (overlap == bestOverlap && overlap > 0 && containsPrevStart &&
                                      !bestContainsPrevStart)) {
          bestOverlap = overlap;
          bestContainsPrevStart = containsPrevStart;
          chosenRunIdx = i;
        }
      }
      if (bestOverlap == 0) {
        const int curRow = m_listView->currentIndex().row();
        for (int i = 0; i < runs.size(); ++i) {
          if (runs[i].start <= curRow && curRow <= runs[i].end) {
            chosenRunIdx = i;
            break;
          }
        }
      }
    }

    m_validStartRow = runs[chosenRunIdx].start;
    m_validEndRow = runs[chosenRunIdx].end;

    for (int row : selectedRows) {
      if (row < m_validStartRow || row > m_validEndRow) {
        m_invalidSelectedRows.insert(row);
      }
    }
  }

  for (int i = 0; i < m_listModel.rowCount(); ++i) {
    if (QStandardItem *rowItem = m_listModel.item(i)) {
      const bool isInvalid = m_invalidSelectedRows.contains(i);
      if (rowItem->data(GitItemDelegate::InvalidSelectionRole).toBool() != isInvalid) {
        rowItem->setData(isInvalid, GitItemDelegate::InvalidSelectionRole);
      }
    }
  }

  storeActiveTabSelection();
  updateRevertAction();
  updatePreview();
}

void MainWindow::setViewMode(ViewMode mode) {
  if (mode == ViewMode::Edit && m_viewMode != ViewMode::Edit) {
    m_modeBeforeEdit = m_viewMode;
  }
  const bool leavingEditor = m_viewMode == ViewMode::Edit && mode != ViewMode::Edit;
  m_viewMode = mode;
  if (m_viewMode == ViewMode::Content) {
    m_toggleModeBtn->setText(QStringLiteral("Show diff"));
    m_copyContentBtn->setText(QStringLiteral("Copy Content"));
  } else {
    m_toggleModeBtn->setText(QStringLiteral("Show content"));
    m_copyContentBtn->setText(QStringLiteral("Copy Diff"));
  }
  updateEditorChrome();
  if (m_findBar) {
    m_findBar->stopSearch();
  }
  if (m_editorPane) {
    m_editorPane->editor()->hideFindBar();
  }
  updatePreview();

  // Hiding the editor keeps the buffer; say so, or leaving edit mode with a
  // dot on the row looks like the edits were dropped.
  if (leavingEditor && m_editorPane && m_editorPane->isDirty()) {
    m_statusMessage->setText(
        QStringLiteral("Unsaved changes kept in %1. Press Ctrl+E to return to the editor.")
            .arg(QFileInfo(m_editorPane->filePath()).fileName()));
  }
}

void MainWindow::toggleViewMode() {
  if (m_viewMode == ViewMode::Edit) {
    setViewMode(m_modeBeforeEdit);
    return;
  }
  setViewMode(m_viewMode == ViewMode::Content ? ViewMode::Diff : ViewMode::Content);
}

void MainWindow::toggleEditMode() {
  if (m_viewMode == ViewMode::Edit) {
    setViewMode(m_modeBeforeEdit);
    return;
  }
  // In the content view the editor belongs to the active file tab: replacing
  // the whole view with one editor would lose the file list and the other open
  // tabs, and would edit whatever the left list selected instead of the file
  // the tab is actually showing.
  if (m_viewMode == ViewMode::Content) {
    toggleTabEditor();
    return;
  }
  // The diff view has no file tabs. Editing starts by showing the content view
  // instead of opening an editor for a guessed file: from there the active tab
  // says which file is being edited, and the file list stays visible.
  setViewMode(ViewMode::Content);
}

QString MainWindow::currentEditablePath() const {
  // The content view can show a file other than the one selected on the left:
  // the tab is the visible document, so it wins. Falling through to the left
  // selection here would open an editor for a different file.
  if (m_commitContent && m_commitContent->isVisible()) {
    if (QWidget *page = currentFileTab()) {
      const auto state = m_fileTabStates.constFind(page);
      if (state != m_fileTabStates.constEnd() && state->hasItem &&
          !state->item.filePath.isEmpty()) {
        const QString absolute =
            QFileInfo(m_repoPath + QLatin1Char('/') + state->item.filePath).absoluteFilePath();
        return QFileInfo(absolute).isFile() ? absolute : QString();
      }
      return {};
    }
  }

  QString relativePath;
  for (const GitItem &item : validSelectedItems()) {
    if (item.filePath.isEmpty()) {
      continue;
    }
    if (!relativePath.isEmpty() && relativePath != item.filePath) {
      return {};
    }
    relativePath = item.filePath;
  }
  if (relativePath.isEmpty() || m_repoPath.isEmpty()) {
    return {};
  }
  // Normalised the same way FileEditorPane::openFile() stores its path, so the
  // header's comparison of the two never trips over a "." or a doubled slash.
  const QString absolute =
      QFileInfo(m_repoPath + QLatin1Char('/') + relativePath).absoluteFilePath();
  return QFileInfo(absolute).isFile() ? absolute : QString();
}

void MainWindow::openFindOrFocusSearch() {
  QWidget *focus = QApplication::focusWidget();

  // The code editor component owns Ctrl+F while it (or its own find popup) has
  // focus: that keeps the search inside the buffer instead of opening the
  // pane-wide bar. Anywhere else, the window shortcut below applies.
  for (QWidget *widget = focus; widget; widget = widget->parentWidget()) {
    if (auto *editor = qobject_cast<CommonUi::CodeTextEdit *>(widget)) {
      editor->showFindBar();
      return;
    }
  }

  const bool rightPaneFocused = focus && m_detailPane && m_detailPane->isAncestorOf(focus);
  if (rightPaneFocused) {
    QPlainTextEdit *target = nullptr;
    if (m_commitContent && m_commitContent->isVisible()) {
      target = activeTabEditor();
    } else if (m_viewMode == ViewMode::Edit && m_editorPane && m_editorPane->isVisible()) {
      target = m_editorPane->editor();
    } else if (m_diffView && m_diffView->isVisible()) {
      target = m_diffView->firstEditor();
    } else if (m_previewPane && m_previewPane->isVisible()) {
      target = m_previewPane->textView();
    }
    if (target) {
      m_findBar->setTarget(target);
      m_findBar->startSearch();
      return;
    }
  }

  m_findBar->stopSearch();
  m_searchEdit->setFocus();
  m_searchEdit->selectAll();
}

void MainWindow::showEditorForSelection() {
  if (!m_editorPane) {
    return;
  }
  if (m_previewPane) {
    m_previewPane->hide();
  }
  if (m_diffView) {
    m_diffView->hide();
  }
  if (m_imageDiffView) {
    m_imageDiffView->hide();
  }
  hideCommitContentTabs();
  setDetailActionsVisible(true);
  m_editorPane->show();

  const QString path = currentEditablePath();
  if (path.isEmpty()) {
    // Never throw away typed text just because the selection or the repository
    // changed underneath the editor, and keep a buffer whose file was deleted
    // on disk: that buffer is the only remaining copy.
    if (keepsEditorBuffer()) {
      m_statusMessage->setText(
          QStringLiteral("Keeping %1 open: it has unsaved changes, or it no longer exists on "
                         "disk. Save or revert it before selecting another file.")
              .arg(QFileInfo(m_editorPane->filePath()).fileName()));
      return;
    }
    m_editorPane->clear(QStringLiteral("Select one file that exists on disk to edit it."));
    updateDirtyRowIndicators();
    return;
  }
  if (m_editorPane->filePath() == path) {
    // Same file: a refresh (a git status tick, a save) must not reload the
    // buffer and drop the caret or the undo stack.
    return;
  }
  if (keepsEditorBuffer()) {
    m_statusMessage->setText(
        QStringLiteral("Unsaved changes in %1. Save or revert before opening another file.")
            .arg(QFileInfo(m_editorPane->filePath()).fileName()));
    return;
  }

  m_findBar->stopSearch();
  m_editorPane->editor()->hideFindBar();
  QString error;
  if (!m_editorPane->openFile(path, &error)) {
    // A failed open must not clear a buffer that still holds edits: the pane
    // refuses to open another file while dirty, and those edits stay put.
    if (!keepsEditorBuffer()) {
      m_editorPane->clear(error);
    }
    m_statusMessage->setText(error);
  }
  updateDirtyRowIndicators();
}

void MainWindow::showHeaderForEditorBuffer(const QString &editorPath, const QList<GitItem> &items) {
  const QString relativePath = QDir(m_repoPath).relativeFilePath(editorPath);
  m_fileTitleLabel->setTextFormat(Qt::PlainText);
  m_fileTitleLabel->setText(relativePath);
  m_fileTitleLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_fileTitleLabel->unsetCursor();
  m_fileTitleLabel->setToolTip(QString());

  const GitItem *kept = nullptr;
  for (const GitItem &item : items) {
    if (QDir::cleanPath(m_repoPath + QLatin1Char('/') + item.filePath) == editorPath) {
      kept = &item;
      break;
    }
  }

  const QString mutedColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText).name();
  const QString whitishColor = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText).name();
  QString origin;
  if (kept && kept->workingTree) {
    origin = QStringLiteral("<span style=\"color:%1;\">Not committed yet</span>").arg(mutedColor);
  } else if (kept && !kept->commitHash.isEmpty()) {
    origin = QStringLiteral("<span style=\"color:%1;\">Commit %2 by %3 on %4</span>")
                 .arg(mutedColor, kept->commitHash.toHtmlEscaped(), kept->author.toHtmlEscaped(),
                      kept->commitDate.toHtmlEscaped());
  } else {
    origin = QStringLiteral("<span style=\"color:%1;\">Not part of the current search</span>")
                 .arg(mutedColor);
  }

  // The header must not describe the row that was clicked while the editor
  // shows another file: say which one is open and why.
  m_commitInfoLabel->setText(
      QStringLiteral("%1<br/><span style=\"color:%2;\">Unsaved changes: the selected file is "
                     "not opened until this buffer is saved or reverted.</span>")
          .arg(origin, whitishColor));
}

void MainWindow::setCoalesceByCommit(bool coalesced) {
  // The label names the view the click switches to, like Show content / Show
  // diff next to it, instead of the mode that is currently on.
  if (m_coalesceBtn) {
    m_coalesceBtn->setText(coalesced ? QStringLiteral("Show per file")
                                     : QStringLiteral("Show per commit"));
  }
  if (m_coalesceByCommit == coalesced) {
    return;
  }
  m_coalesceByCommit = coalesced;
  populateResultsList();
  if (coalesced) {
    // The filtered search hits identify matching commits; a second lookup adds
    // each matching commit's complete file list for the grouped view.
    startSearch();
  }
}

void MainWindow::setDetailActionsVisible(bool visible) {
  if (m_copyContentBtn) {
    m_copyContentBtn->setVisible(visible);
  }
  if (m_revertBtn) {
    m_revertBtn->setVisible(visible);
  }
}

void MainWindow::updateRevertAction() {
  if (!m_revertBtn) {
    return;
  }
  bool anyFile = false;
  for (const GitItem &item : validSelectedItems()) {
    if (!item.filePath.isEmpty()) {
      anyFile = true;
      break;
    }
  }
  m_revertBtn->setEnabled(anyFile);
}

void MainWindow::revertSelected() {
  const QList<GitItem> items = validSelectedItems();
  if (items.isEmpty() || m_repoPath.isEmpty()) {
    return;
  }

  RevertDialog dialog(m_repoPath, items, this);
  const QList<RevertPlanItem> plan = dialog.plan();
  if (plan.isEmpty()) {
    m_statusMessage->setText(QStringLiteral("Nothing in the selection can be reverted."));
    return;
  }
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }
  // Reverting overwrites the files on disk, so a buffer holding edits for one of
  // them has to be settled first; the dialog has already asked which files.
  if (!resolveUnsavedChanges(QStringLiteral("revert these changes"))) {
    return;
  }
  applyReverts(dialog.selectedItems());
}

void MainWindow::applyReverts(const QList<RevertPlanItem> &items) {
  if (items.isEmpty()) {
    return;
  }

  // Capture the exact on-disk state (including untracked files and background
  // edits) in a shadow-index snapshot before any revert modifies or deletes it.
  QString snapshotError;
  const QString snapshotLabel =
      items.size() == 1 ? QStringLiteral("Before revert: %1").arg(items.first().filePath)
                        : QStringLiteral("Before revert (%1 files)").arg(items.size());
  GitSnapshot::create(m_repoPath, snapshotLabel, true, &snapshotError);

  const QList<RevertOutcome> outcomes = GitRevert::apply(m_repoPath, items);

  QStringList failures;
  int reverted = 0;
  for (const RevertOutcome &outcome : outcomes) {
    if (outcome.ok) {
      ++reverted;
    } else {
      failures.append(QStringLiteral("%1: %2").arg(outcome.filePath, outcome.error));
    }
  }
  if (reverted > 0) {
    // A cached diff would describe a file state that no longer exists.
    m_diffCache.clear();
    m_imageDiffCache.clear();
  }

  if (failures.isEmpty()) {
    m_statusMessage->setText(reverted == 1
                                 ? QStringLiteral("Reverted 1 file.")
                                 : QStringLiteral("Reverted %1 files.").arg(reverted));
  } else {
    m_statusMessage->setText(QStringLiteral("Reverted %1 file(s); %2 failed — %3")
                                 .arg(reverted)
                                 .arg(failures.size())
                                 .arg(failures.join(QStringLiteral("; "))));
  }

  // A revert only touches the working tree: the commits themselves are still
  // there, so the history rows stay valid and only the uncommitted ones have to
  // be re-read. A full search would also replace the message just set above.
  refreshWorkingTree();
}

void MainWindow::openSnapshotsDialog() {
  if (m_repoPath.isEmpty()) {
    m_statusMessage->setText(
        QStringLiteral("Cannot open snapshots: no git repository chosen."));
    return;
  }

  SnapshotDialog dialog(m_repoPath, this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }

  const GitSnapshotInfo snapshot = dialog.selectedSnapshot();
  const QList<SnapshotDiffItem> changes = dialog.selectedChanges();
  if (!snapshot.isValid() || changes.isEmpty()) {
    return;
  }

  if (!resolveUnsavedChanges(QStringLiteral("restore this snapshot"))) {
    return;
  }

  QString safetyError;
  const QString safetyLabel =
      QStringLiteral("Before restore: %1")
          .arg(snapshot.label.isEmpty() ? snapshot.commitAbbrev : snapshot.label);
  GitSnapshot::create(m_repoPath, safetyLabel, true, &safetyError);

  const QList<SnapshotOutcome> outcomes = GitSnapshot::restore(m_repoPath, snapshot, changes);
  QStringList failures;
  int restored = 0;
  for (const SnapshotOutcome &outcome : outcomes) {
    if (outcome.ok) {
      ++restored;
    } else {
      failures.append(QStringLiteral("%1: %2").arg(outcome.filePath, outcome.error));
    }
  }
  if (restored > 0) {
    m_diffCache.clear();
    m_imageDiffCache.clear();
  }

  if (failures.isEmpty()) {
    m_statusMessage->setText(restored == 1
                                 ? QStringLiteral("Restored 1 file from snapshot.")
                                 : QStringLiteral("Restored %1 files from snapshot.")
                                       .arg(restored));
  } else {
    m_statusMessage->setText(QStringLiteral("Restored %1 file(s); %2 failed — %3")
                                 .arg(restored)
                                 .arg(failures.size())
                                 .arg(failures.join(QStringLiteral("; "))));
  }

  refreshWorkingTree();
}

void MainWindow::updateDirtyRowIndicators() {
  QSet<QString> dirtyPaths;
  if (m_editorPane && m_editorPane->isDirty() && !m_editorPane->filePath().isEmpty()) {
    dirtyPaths.insert(QDir::cleanPath(m_editorPane->filePath()));
  }
  for (auto it = m_fileTabStates.constBegin(); it != m_fileTabStates.constEnd(); ++it) {
    const FileEditorPane *pane = it->editorPane;
    if (pane && pane->isDirty() && !pane->filePath().isEmpty()) {
      dirtyPaths.insert(QDir::cleanPath(pane->filePath()));
    }
  }

  for (int row = 0; row < m_listModel.rowCount(); ++row) {
    bool dirty = false;
    if (!dirtyPaths.isEmpty()) {
      if (m_coalesceByCommit) {
        if (row < m_commitGroups.size()) {
          for (const GitItem &item : m_commitGroups[row].files) {
            if (dirtyPaths.contains(
                    QDir::cleanPath(m_repoPath + QLatin1Char('/') + item.filePath))) {
              dirty = true;
              break;
            }
          }
        }
      } else if (row < m_currentItems.size()) {
        dirty = dirtyPaths.contains(
            QDir::cleanPath(m_repoPath + QLatin1Char('/') + m_currentItems[row].filePath));
      }
    }

    const QModelIndex index = m_listModel.index(row, 0);
    if (index.data(GitItemDelegate::DirtyRole).toBool() != dirty) {
      m_listModel.setData(index, dirty, GitItemDelegate::DirtyRole);
    }
  }
}

QList<GitItem> MainWindow::selectedFileItems(const QList<GitItem> &items) const {
  QList<GitItem> files;
  QSet<QString> seen;
  for (const GitItem &item : items) {
    if (item.filePath.isEmpty() || seen.contains(item.filePath)) {
      continue;
    }
    seen.insert(item.filePath);
    files.append(item);
  }
  return files;
}

void MainWindow::rebuildCommitFileList(const QList<GitItem> &items) {
  if (!m_commitFileList) {
    return;
  }
  const QList<GitItem> files = selectedFileItems(items);
  // Clicking a row selects it, which refreshes this view. Rebuilding an
  // identical list would delete the very item whose click is still being
  // delivered, so the file would never open; only a changed set rebuilds.
  bool unchanged =
      files.size() == m_commitFileItems.size() && m_commitFileList->count() == files.size();
  for (int row = 0; unchanged && row < files.size(); ++row) {
    const GitItem &lhs = files.at(row);
    const GitItem &rhs = m_commitFileItems.at(row);
    unchanged = lhs.filePath == rhs.filePath && lhs.commitHash == rhs.commitHash &&
                lhs.workingTree == rhs.workingTree;
  }
  if (unchanged) {
    return;
  }

  const QString keep =
      m_commitFileList->currentItem() ? m_commitFileList->currentItem()->text() : QString();
  m_commitFileList->clear();
  m_commitFileItems = files;

  for (int row = 0; row < m_commitFileItems.size(); ++row) {
    const GitItem &item = m_commitFileItems.at(row);
    auto *entry = new QListWidgetItem(item.filePath, m_commitFileList);
    entry->setData(Qt::UserRole, row);
    entry->setToolTip(item.workingTree ? QStringLiteral("Not committed yet")
                                       : QStringLiteral("Commit %1").arg(item.commitAbbrev));
  }

  for (int row = 0; row < m_commitFileList->count(); ++row) {
    if (m_commitFileList->item(row)->text() == keep) {
      m_commitFileList->setCurrentRow(row);
      break;
    }
  }
}


void MainWindow::copyCurrentPreview() {
  if (m_commitContent && m_commitContent->isVisible()) {
    QWidget *page = currentFileTab();
    if (page && m_fileTabStates.value(page).hasItem) {
      if (CommonUi::CodeTextEdit *editor = activeTabEditor()) {
        CommonUi::Clipboard::copyText(editor->toPlainText());
        m_statusMessage->setText(QStringLiteral("Copied file content to clipboard."));
        return;
      }
    }
  }
  if (m_diffView && (m_diffView->isVisible() || (m_imageDiffView && m_imageDiffView->isVisible()))) {
    if (!m_diffView->rawDiff().isEmpty()) {
      CommonUi::Clipboard::copyText(m_diffView->rawDiff());
      m_statusMessage->setText(QStringLiteral("Copied diff to clipboard."));
      return;
    }
  }
  if (m_previewPane) {
    CommonUi::Clipboard::copyText(m_previewPane->textView()->toPlainText());
    m_statusMessage->setText(QStringLiteral("Copied preview to clipboard."));
  }
}

void MainWindow::copyCurrentPath() {
  const QList<GitItem> items = validSelectedItems();
  if (!items.isEmpty()) {
    QStringList paths;
    for (const GitItem &entry : items) {
      if (!paths.contains(entry.filePath)) {
        paths.append(entry.filePath);
      }
    }
    CommonUi::Clipboard::copyText(paths.join(QLatin1Char('\n')));
    m_statusMessage->setText(QStringLiteral("Copied path to clipboard."));
  }
}

void MainWindow::copyCurrentCommitHash() {
  const QList<GitItem> items = validSelectedItems();
  if (!items.isEmpty()) {
    QStringList hashes;
    for (const GitItem &entry : items) {
      // Uncommitted rows have no hash to copy.
      if (!entry.commitHash.isEmpty() && !hashes.contains(entry.commitHash)) {
        hashes.append(entry.commitHash);
      }
    }
    if (hashes.isEmpty()) {
      m_statusMessage->setText(
          QStringLiteral("This change is not committed yet; there is no hash to copy."));
      return;
    }
    CommonUi::Clipboard::copyText(hashes.join(QLatin1Char('\n')));
    m_statusMessage->setText(QStringLiteral("Copied commit hash to clipboard."));
  }
}

void MainWindow::revealCurrentInDolphin() {
  const QList<GitItem> items = validSelectedItems();
  if (!items.isEmpty()) {
    for (const GitItem &entry : items) {
      const QString fullDiskPath = m_repoPath + QStringLiteral("/") + entry.filePath;
      if (QFileInfo::exists(fullDiskPath)) {
        CommonUi::ShellActions::revealInFileManager(fullDiskPath);
        return;
      }
    }
    CommonUi::ShellActions::revealInFileManager(m_repoPath);
  }
}
