#include "commitfilesdialog.h"
#include "allhistoryview.h"
#include "allrepositoriesview.h"
#include "aggregategitmodel.h"
#include "aggregategitdelegate.h"
#include "diffview.h"
#include "fileeditorpane.h"
#include "imagediffview.h"
#include "recovery_drafts.h"
#include "sidebyside_diff_view.h"

#include <common-qt/code_text_edit.h>
#include <common-qt/file_preview_pane.h>
#include <common-qt/find_bar.h>
#include "gitoperations.h"
#include "gitpatchbackup.h"
#include "gitquery.h"
#include "gitrevert.h"
#include "gitguiwindow.h"
#include "revertbackupsdialog.h"
#include "mainwindow.h"
#include "openrepositories.h"
#include "repohistory.h"
#include "repopickerdialog.h"
#include "revertdialog.h"

#include <common-qt/button_group.h>
#include <common-qt/search_bar.h>
#include <common-qt/small_button.h>
#include <common-qt/splitter.h>
#include <common-qt/style_contract.h>
#include <common-qt/tab_widget.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QItemSelectionModel>
#include <QByteArray>
#include <QFontMetrics>
#include <QImage>
#include <QList>
#include <QListWidget>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTextCursor>
#include <QTimeZone>
#include <QTimer>
#include <QTreeView>
#include <QtTest>

#include <functional>
#include <memory>

namespace {

/// Exposes the delegate's protected layout options so the row format can be
/// asserted without rendering pixels.
class ExposedGitItemDelegate : public GitItemDelegate {
public:
  using GitItemDelegate::extractOptions;
};

bool writeBytesAt(const QString &fullPath, const QByteArray &content) {
  QDir().mkpath(QFileInfo(fullPath).absolutePath());
  QFile file(fullPath);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
         file.write(content) == content.size();
}

QByteArray readBytesAt(const QString &fullPath) {
  QFile file(fullPath);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QStringList diffLabels(const DiffView *view) {
  QStringList labels;
  for (int i = 0; i < view->sectionCount(); ++i) {
    labels.append(view->sectionLabelAt(i));
  }
  return labels;
}


struct ModalActionState {
  bool active = true;
  bool handled = false;
  QString failure;
};

using ModalHandler = std::function<bool(QWidget *)>;

QWidget *currentModalWidget() {
  if (QWidget *modal = QApplication::activeModalWidget()) {
    return modal;
  }
  for (QWidget *widget : QApplication::topLevelWidgets()) {
    if (widget->isVisible() && widget->isModal()) {
      return widget;
    }
  }
  return nullptr;
}

void scheduleModalHandler(const ModalHandler &handler,
                          const std::shared_ptr<ModalActionState> &state,
                          int attempt = 0) {
  QTimer::singleShot(attempt == 0 ? 0 : 20, qApp,
                     [handler, state, attempt]() {
    if (!state->active) {
      return;
    }

    QWidget *modal = currentModalWidget();
    if (!modal) {
      if (attempt < 100) {
        scheduleModalHandler(handler, state, attempt + 1);
        return;
      }
      state->active = false;
      state->failure = QStringLiteral("Timed out waiting for the expected modal dialog");
      return;
    }

    if (!handler(modal) || currentModalWidget() == modal) {
      modal->close();
      state->active = false;
      state->failure = QStringLiteral("The modal dialog could not be handled");
      return;
    }

    state->active = false;
    state->handled = true;
  });
}

/// Runs a synchronous action while handling the modal it opens. The bounded
/// timer keeps a missing dialog or button from leaving QDialog::exec() hung.
void withNextModal(const ModalHandler &handler, const std::function<void()> &action) {
  const auto state = std::make_shared<ModalActionState>();
  scheduleModalHandler(handler, state);
  action();

  if (state->handled) {
    return;
  }

  state->active = false;
  if (QWidget *modal = currentModalWidget()) {
    modal->close();
  }
  const QByteArray failure =
      state->failure.isEmpty()
          ? QByteArray("The action returned before its expected modal dialog was handled")
          : state->failure.toUtf8();
  QTest::qFail(failure.constData(), __FILE__, __LINE__);
}

/// Clicks a named button in the modal opened by `action`.
void clickModalButton(const QString &objectName, const std::function<void()> &action) {
  withNextModal([objectName](QWidget *modal) {
    auto *button = modal->findChild<QPushButton *>(objectName);
    if (!button) {
      return false;
    }
    button->click();
    return currentModalWidget() != modal;
  }, action);
}

/// QTest::keyClick() with modifiers leaves those modifiers in Qt's synthetic
/// keyboard state on release, so a later QAbstractItemView selection command
/// can still think Ctrl is held. Release them explicitly after the click.
void keyClickWithModifiers(QWidget *widget, Qt::Key key, Qt::KeyboardModifiers modifiers) {
  QTest::keyClick(widget, key, modifiers);
  if (modifiers & Qt::MetaModifier) {
    QTest::keyRelease(widget, Qt::Key_Meta);
  }
  if (modifiers & Qt::AltModifier) {
    QTest::keyRelease(widget, Qt::Key_Alt);
  }
  if (modifiers & Qt::ControlModifier) {
    QTest::keyRelease(widget, Qt::Key_Control);
  }
  if (modifiers & Qt::ShiftModifier) {
    QTest::keyRelease(widget, Qt::Key_Shift);
  }
}

} // namespace

/// Exercises history searches, repository tabs and working-tree edits in temporary Git repositories.
class GitGuiTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();
  void mainWindowSearchBarDocumentsFilterGrammar();
  void repositoryHistoryIsNewestFirstAndDeduplicated();
  void damagedRepositoryHistorySurvivesAnAdd();
  void repositoryHistoryIsBounded();
  void repositoryPickerSelectsHistoryEntry();
  void mainWindowRecordsOpenedRepositoryInHistory();
  void copyDiffCopiesApplicableGitPatch();
  void windowShowsAllFilesForAPathMatchedCommit();
  void openRepositoriesPersistInTabOrder();
  void tabsOpenAndCloseRepositories();
  void repositoryTabsUseTheSharedTabBar();
  void allRepositoryChangesShowRepositoryAwareSideBySideDiffs();
  void sideBySideDiffClearsHighlightsOnEmptyDiff();
  void allRepositoryChangesCanBeEditedAndStacked();
  void allChangesCanvasRequestsOnlyVisibleDiffs();
  void allRepositoryChangesVirtualizeLargeWorkingTrees();
  void benchmarkLargeWorkingTreeRefresh();
  void allHistoryTimelineSortsAcrossTimeZonesWithoutMergingCommits();
  void diffViewDropsGitHeadersAndLabelsEachFile();
  void diffViewMaterializesHugeDiffsInBatches();
  void uiTogglesContentAndDiffModes();
  void uiMultiSelectionAdjacentAndNonAdjacent();
  void uiCoalescesRowsByCommitAndShowsFilePanels();
  void commitFilesDialogSelectsAndCopiesPaths();
  void commitFilesButtonListsTheCommitsPaths();
  void commitContentTabsRememberTheirOwnLeftSelection();
  void fileRowsLeadWithTheCommitMessageAndColourByName();
  void uncommittedChangesLeadTheListAndDiffAgainstHead();
  void workingTreeChangesAppearInRealTime();
  void searchRunsOffTheGuiThread();
  void editModeEditsTheSelectedWorkingTreeFile();
  void editModeDropsHeaderChromeAndCopyPathButton();
  void editModeTogglesWrapAndMarksDirtyRows();
  void findBarSearchesCaseInsensitivelyAndNavigates();
  void editorSavesThroughSymlinksAndKeepsLineEndings();
  void editorReloadsExternalChangesOnlyWhileClean();
  void editorShowsLiveExternalDiffWhileDirty();
  void editorHistoryTracksSavesUndoRedoAndReloads();

  void workingTreeFilesMatchTheSameWildcardsAsHistory();
  void editorKeepsNonUtf8BytesAndEncoding();
  void editorClearsDirtyAfterUndoOnCrlfFile();
  void editorPreservesMixedLineEndings();
  void editorHighlightsTheFileItOpened();
  void contentModeEditJsonPreservesNoBreakSpaces();
  void contentModeShowsEverySelectedFile();
  void contentModeEditFileOpensEditorInTheActiveTab();
  void contentModeFilesAreEditableAndOnlySaveOnCtrlS();
  void contentModeDirtyTabAsksBeforeClosing();
  void diffModeEditFileOpensEditableContentTab();
  void headerNamesTheFileTheEditorActuallyShows();
  void closingADirtyTabAsksFirst();
  void editorAsksBeforeReloadingOverUnsavedEdits();
  void editorOffersToRecreateADeletedFile();
  void windowSavesACleanBufferWhoseFileWasDeleted();
  void editorRecreatesADeletedSymlinkAtItsOwnPath();
  void editorKeepsAReadOnlyFilesDraftUnoffered();
  void editorRefusesLossyParagraphSeparators();
  void editorAsksBeforeChangingTheEncoding();
  void editorSaveKeepsFilePermissions();
  void switchingRepositoryWhileDirtyAsksFirst();
  void editorKeepsADraftOfUnsavedEditsForTerminationSignals();
  void editorOffersToRestoreADraftOnOpen();
  void windowKeepsADraftOfEveryDirtyTab();

  // Reverting: planning, applying, and the dialog that picks the files.
  void revertPlanDescribesWorkingTreeChanges();
  void revertPlanDescribesCommittedChanges();
  void revertPlanDeletesFilesACommitAdded();
  void revertPlanCollapsesRepeatedPaths();
  void revertPlanRestoresARenamedFile();
  void revertAppliesWorkingTreeAndUntrackedChanges();
  void revertAppliesACommittedChangeWithoutCommitting();
  void revertReportsBlockedFilesInsteadOfApplyingThem();
  void revertDialogListsEveryFileWithItsOwnPatch();
  void revertDialogCannotConfirmWithNothingChosen();
  void revertDialogWithNoFilesCannotBeConfirmed();
  void revertButtonIsDisabledWithoutAFileSelection();
  void coalescedPreviewClearsWhenSelectionHasNoCurrentRow();
  void windowRevertsTheChosenFilesThroughTheDialog();
  void windowRevertsEveryFileOfACoalescedCommitRow();

  // Working-tree actions with patch backups and lazy/compact aggregate views.
  void stageRecordsIndexRestorePatchAndUnstageWithBackup();
  void unstageRecordsStagedStateAndUnstageWorksOnUnbornBranch();
  void discardRestoresModifiedAndDeletesUntrackedWithBackups();
  void discardRestoresDeletedTrackedAndStagedChangesExactly();
  void commitCreatesCommitAndRejectsInvalidRequests();
  void amendRewritesHeadAndMessageOnlyAmendKeepsSubject();
  void patchBackupStoreListsAndRemovesEntries();
  void patchBackupAppliesCombinedEntriesAcrossRepositories();
  void patchBackupCombinedUnwindsRepeatedStages();
  void patchBackupCombinedReportsApplyFailure();
  void revertBackupsDialogSelectsMultipleAndCombinesPatches();
  void revertBackupsDialogEmptyState();
  void allRepositoriesViewStagesUnstagesCommitsAndAmends();
  void allRepositoriesViewSearchHonorsHistoryOnlyFilters();
  void allRepositoriesViewDiscardsAndRevertsStoredBackups();
  void startupLoadsOnlyAllRepositoriesAndCompactHistoryControls();
  void windowTitleFollowsTabAndRemoteOrigin();
  void windowTitleTracksTabsAndOrigins_data();
  void windowTitleTracksTabsAndOrigins();
  void allRepositoriesViewEditingAndSaving_data();
  void allRepositoriesViewEditingAndSaving();
  void imageDiffViewPreviewsAndOverlaysDifferences();
  void imageDiffViewModesAndScenarios_data();
  void imageDiffViewModesAndScenarios();
  void imageDiffViewRejectsOversizedImages();
  void mainWindowImageDiffIntegration();
  void allRepositoriesViewImageDiffIntegration();

  // Table-driven edge cases for staged/changes sections, multi-selection
  // previews, editing markers, and stored-patch safety.
  void aggregateModelSplitsStagedAndChangesBranches_data();
  void aggregateModelSplitsStagedAndChangesBranches();
  void allRepositoriesViewStageUnstageMovesBetweenSections_data();
  void allRepositoriesViewStageUnstageMovesBetweenSections();
  void allRepositoriesViewMultiSelectionShowsAllSelectedDiffs_data();
  void allRepositoriesViewMultiSelectionShowsAllSelectedDiffs();
  void allRepositoriesViewEditorUnsavedMarker_data();
  void allRepositoriesViewEditorUnsavedMarker();
  void aggregateDelegatePaintsUnsavedIndicator();
  void patchBackupCombinedEdgeCases_data();
  void patchBackupCombinedEdgeCases();
  void revertBackupsDialogSelectionMatrix_data();
  void revertBackupsDialogSelectionMatrix();
  void allRepositoriesViewRevertDialogFlow_data();
  void allRepositoriesViewRevertDialogFlow();
  void gitOpsRejectsInvalidRequests_data();
  void gitOpsRejectsInvalidRequests();
  void aggregateModelEmptySectionsAndMixedOrdering();
  void allRepositoriesViewMixedSelectionMovesAllFiles();
  void allRepositoriesViewHeaderClicksHighlightTheClickedRow();
  void allRepositoriesViewMultiSelectionUpdatesAndManyFiles();
  void allRepositoriesViewUnsavedMarkerBehaviors_data();
  void allRepositoriesViewUnsavedMarkerBehaviors();
  void revertBackupsDialogPreservesReadErrorWarning();

private:
  bool runGit(const QStringList &args);
  bool runGitAt(const QString &repoPath, const QStringList &args);
  /// Trimmed stdout of one git command, empty when it failed.
  QString gitOutputAt(const QString &repoPath, const QStringList &args);
  bool writeFile(const QString &relPath, const QByteArray &content);
  /// A repository of its own, so a test never depends on the shared fixture's
  /// history or working tree.
  bool initRepo(const QString &repoPath);
  bool makeLargeWorkingTreeRepo(const QString &repoPath, int fileCount, int bytesPerFile);
  /// A two-commit repository of its own: the first commit adds notes/alpha.txt
  /// and notes/beta.txt, the second rewrites alpha. Returns both hashes.
  bool makeTwoCommitRepo(const QString &repoPath, QString *firstCommit = nullptr,
                         QString *secondCommit = nullptr);

  std::unique_ptr<QTemporaryDir> m_tempDir;
  QString m_repoDir;
};

bool GitGuiTest::runGit(const QStringList &args) {
  return runGitAt(m_repoDir, args);
}

bool GitGuiTest::runGitAt(const QString &repoPath, const QStringList &args) {
  QProcess proc;
  QStringList allArgs = {QStringLiteral("-C"), repoPath};
  allArgs.append(args);
  proc.start(QStringLiteral("git"), allArgs);
  if (!proc.waitForStarted(5000) || !proc.waitForFinished(15000)) {
    return false;
  }
  return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}

QString GitGuiTest::gitOutputAt(const QString &repoPath, const QStringList &args) {
  QProcess proc;
  QStringList allArgs = {QStringLiteral("-C"), repoPath};
  allArgs.append(args);
  proc.start(QStringLiteral("git"), allArgs);
  if (!proc.waitForStarted(5000) || !proc.waitForFinished(15000)) {
    return QString();
  }
  return QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
}

bool GitGuiTest::makeTwoCommitRepo(const QString &repoPath, QString *firstCommit,
                                   QString *secondCommit) {
  const auto write = [repoPath](const QString &relPath, const QByteArray &content) {
    const QString fullPath = repoPath + QLatin1Char('/') + relPath;
    return QDir().mkpath(QFileInfo(fullPath).absolutePath()) &&
           writeBytesAt(fullPath, content);
  };

  if (!QDir().mkpath(repoPath) || !initRepo(repoPath)) {
    return false;
  }
  if (!write(QStringLiteral("notes/alpha.txt"), "one\n") ||
      !write(QStringLiteral("notes/beta.txt"), "beta\n") ||
      !runGitAt(repoPath, {QStringLiteral("add"), QStringLiteral(".")}) ||
      !runGitAt(repoPath, {QStringLiteral("commit"), QStringLiteral("-m"),
                           QStringLiteral("first")})) {
    return false;
  }
  if (firstCommit) {
    *firstCommit = gitOutputAt(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
  }
  if (!write(QStringLiteral("notes/alpha.txt"), "one\ntwo\n") ||
      !runGitAt(repoPath, {QStringLiteral("commit"), QStringLiteral("-am"),
                           QStringLiteral("second")})) {
    return false;
  }
  if (secondCommit) {
    *secondCommit = gitOutputAt(repoPath, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
  }
  return true;
}

bool GitGuiTest::initRepo(const QString &repoPath) {
  return runGitAt(repoPath, {QStringLiteral("init"), QStringLiteral("--initial-branch=main")}) &&
         runGitAt(repoPath, {QStringLiteral("config"), QStringLiteral("user.name"),
                             QStringLiteral("Test User")}) &&
         runGitAt(repoPath, {QStringLiteral("config"), QStringLiteral("user.email"),
                             QStringLiteral("test@example.com")});
}

bool GitGuiTest::makeLargeWorkingTreeRepo(const QString &repoPath, int fileCount,
                                          int bytesPerFile) {
  if (!QDir().mkpath(repoPath) || !initRepo(repoPath)) {
    return false;
  }

  const int lineCount = 64;
  const int lineLength = qMax(1, bytesPerFile / lineCount - 1);
  const auto content = [lineLength](char value) {
    QByteArray bytes;
    bytes.reserve((lineLength + 1) * lineCount);
    const QByteArray line(lineLength, value);
    for (int lineNumber = 0; lineNumber < lineCount; ++lineNumber) {
      bytes.append(line);
      bytes.append('\n');
    }
    return bytes;
  };

  const QByteArray original = content('a');
  const QByteArray staged = content('b');
  const QByteArray unstaged = content('c');
  for (int index = 0; index < fileCount; ++index) {
    const QString fileName = QStringLiteral("changes/file%1.txt")
                                 .arg(index, 4, 10, QLatin1Char('0'));
    if (!writeBytesAt(QDir(repoPath).filePath(fileName), original)) {
      return false;
    }
  }
  if (!runGitAt(repoPath, {QStringLiteral("add"), QStringLiteral(".")}) ||
      !runGitAt(repoPath, {QStringLiteral("commit"), QStringLiteral("-m"),
                           QStringLiteral("large working-tree fixture")})) {
    return false;
  }

  for (int index = 0; index < fileCount; ++index) {
    const QString fileName = QStringLiteral("changes/file%1.txt")
                                 .arg(index, 4, 10, QLatin1Char('0'));
    if (!writeBytesAt(QDir(repoPath).filePath(fileName), staged)) {
      return false;
    }
  }
  if (!runGitAt(repoPath, {QStringLiteral("add"), QStringLiteral("changes")})) {
    return false;
  }

  for (int index = fileCount / 2; index < fileCount; ++index) {
    const QString fileName = QStringLiteral("changes/file%1.txt")
                                 .arg(index, 4, 10, QLatin1Char('0'));
    if (!writeBytesAt(QDir(repoPath).filePath(fileName), unstaged)) {
      return false;
    }
  }
  return true;
}

bool GitGuiTest::writeFile(const QString &relPath, const QByteArray &content) {
  const QString fullPath = m_repoDir + "/" + relPath;
  if (!QDir().mkpath(QFileInfo(fullPath).absolutePath())) {
    return false;
  }
  QFile file(fullPath);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
         file.write(content) == content.size();
}

void GitGuiTest::initTestCase() {
  m_tempDir = std::make_unique<QTemporaryDir>();
  QVERIFY(m_tempDir->isValid());
  m_repoDir = m_tempDir->path();

  // CTest's process sandbox gives this suite private XDG roots, keeping window
  // state, repository history, tabs and recovery drafts out of the user's home.

  QVERIFY(runGit({QStringLiteral("init"), QStringLiteral("--initial-branch=main")}));
  QVERIFY(
      runGit({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test User")}));
  QVERIFY(runGit({QStringLiteral("config"), QStringLiteral("user.email"),
                  QStringLiteral("test@example.com")}));

  QVERIFY(writeFile(QStringLiteral("bin/ql_osd_renderer.py"),
                    "def render_ql():\n    return 'ql_osd'\n"));
  QVERIFY(writeFile(QStringLiteral("bin/mic_osd_renderer.py"),
                    "def render_mic():\n    return 'mic_osd'\n"));
  QVERIFY(writeFile(QStringLiteral("src/main.rs"), "fn main() { println!(\"hello\"); }\n"));
  QVERIFY(runGit({QStringLiteral("add"), QStringLiteral(".")}));
  QVERIFY(runGit({QStringLiteral("commit"), QStringLiteral("-m"),
                  QStringLiteral("Initial commit adding osd renderers")}));

  QVERIFY(writeFile(QStringLiteral("bin/ql_osd_renderer.py"),
                    "def render_ql():\n    print('updated')\n    return 'ql_osd'\n"));
  QVERIFY(runGit({QStringLiteral("add"), QStringLiteral("bin/ql_osd_renderer.py")}));
  QVERIFY(runGit(
      {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("Update ql osd renderer")}));

  QVERIFY(QFile::remove(m_repoDir + QStringLiteral("/bin/ql_osd_renderer.py")));
  QVERIFY(writeFile(QStringLiteral("bin/app-watcher.sh"), "#!/bin/sh\necho ok\n"));
  QVERIFY(runGit({QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGit({QStringLiteral("commit"), QStringLiteral("-m"),
                  QStringLiteral("Remove ql_osd_renderer and add app-watcher")}));
}

void GitGuiTest::cleanupTestCase() {
  m_tempDir.reset();
}

void GitGuiTest::mainWindowSearchBarDocumentsFilterGrammar() {
  MainWindow window;
  auto *searchBar = window.findChild<CommonUi::SearchBar *>(QStringLiteral("searchEdit"));
  QVERIFY(searchBar);

  // Opening the app searches every file: the default pattern is the globstar.
  QCOMPARE(searchBar->text(), QStringLiteral("**/*"));

  // The filter prefixes are painted as pills and documented by the question
  // button inside the search field.
  QCOMPARE(searchBar->grammarPrefixes(),
           QStringList({QStringLiteral("repo:"), QStringLiteral("message:"),
                        QStringLiteral("diff:")}));
  QVERIFY(searchBar->helpVisible());

  searchBar->setText(QStringLiteral("hidden:x message:fix diff:needle path/**/*.rs"));
  QCOMPARE(searchBar->highlightStringSpans().size(), 2);
}

void GitGuiTest::repositoryHistoryIsNewestFirstAndDeduplicated() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoA = dir.path() + QStringLiteral("/repo-a");
  const QString repoB = dir.path() + QStringLiteral("/repo-b");
  QVERIFY(QDir().mkpath(repoA));
  QVERIFY(QDir().mkpath(repoB));

  const QString canonicalA = QFileInfo(repoA).canonicalFilePath();
  const QString canonicalB = QFileInfo(repoB).canonicalFilePath();
  RepoHistory history(dir.path() + QStringLiteral("/history.json"));

  QVERIFY(history.add(repoA));
  QCOMPARE(history.load(), QStringList{canonicalA});

  QVERIFY(history.add(repoB));
  QCOMPARE(history.load(), (QStringList{canonicalB, canonicalA}));

  QVERIFY(history.add(repoA));
  QCOMPARE(history.load(), (QStringList{canonicalA, canonicalB}));
}

void GitGuiTest::damagedRepositoryHistorySurvivesAnAdd() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QFile file(dir.filePath("repositories.json"));
  RepoHistory history(file.fileName());
  for (const QByteArray &bytes : {QByteArray("[\"repo\""), QByteArray("{}")}) {
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(bytes), bytes.size());
    file.close();
    QVERIFY(!history.add(dir.path()));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), bytes);
    file.close();
  }
}

void GitGuiTest::repositoryHistoryIsBounded() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  RepoHistory history(dir.path() + QStringLiteral("/history.json"));

  QList<QString> repositories;
  for (int i = 0; i < RepoHistory::kMaxEntries + 5; ++i) {
    const QString repository = dir.path() + QStringLiteral("/repo-%1").arg(i);
    QVERIFY(QDir().mkpath(repository));
    QVERIFY(history.add(repository));
    repositories.append(QFileInfo(repository).canonicalFilePath());
  }

  const QStringList stored = history.load();
  QCOMPARE(stored.size(), RepoHistory::kMaxEntries);
  QCOMPARE(stored.first(), repositories.last());
  QCOMPARE(stored.last(), repositories.at(repositories.size() - RepoHistory::kMaxEntries));
}

void GitGuiTest::repositoryPickerSelectsHistoryEntry() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoA = dir.path() + QStringLiteral("/repo-a");
  const QString repoB = dir.path() + QStringLiteral("/repo-b");
  QVERIFY(QDir().mkpath(repoA));
  QVERIFY(QDir().mkpath(repoB));

  RepoPickerDialog dialog({repoA, repoB});
  auto *list = dialog.findChild<QListWidget *>(QStringLiteral("repositoryList"));
  auto *openButton = dialog.findChild<QPushButton *>(QStringLiteral("openRepoButton"));
  QVERIFY(list);
  QVERIFY(openButton);
  QCOMPARE(list->count(), 2);
  QCOMPARE(list->currentRow(), 0);

  list->setCurrentRow(1);
  QVERIFY(openButton->isEnabled());
  openButton->click();

  QCOMPARE(dialog.result(), static_cast<int>(QDialog::Accepted));
  QCOMPARE(dialog.selectedRepository(), repoB);
}

void GitGuiTest::mainWindowRecordsOpenedRepositoryInHistory() {
  {
    MainWindow window(m_repoDir, QStringLiteral("*.rs"));
    QCOMPARE(QFileInfo(window.repositoryPath()).canonicalFilePath(),
             QFileInfo(m_repoDir).canonicalFilePath());
  }

  const QFileInfo canonicalRepo(m_repoDir);
  QVERIFY(canonicalRepo.exists());
  const QStringList history = RepoHistory().load();
  QVERIFY2(history.contains(canonicalRepo.canonicalFilePath()),
           qPrintable(history.join(QStringLiteral(", "))));
}

void GitGuiTest::copyDiffCopiesApplicableGitPatch() {
  const QList<GitItem> deletedItems = GitQuery::searchFiles(
      m_repoDir, QStringLiteral("bin/ql_osd_renderer.py"), QStringLiteral("D"));
  QCOMPARE(deletedItems.size(), 1);

  QString error;
  const QString expectedDiff = GitQuery::getFileDiff(m_repoDir, deletedItems.first(), &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(expectedDiff.contains(QStringLiteral("diff --git a/bin/ql_osd_renderer.py")));

  MainWindow window(m_repoDir, QStringLiteral("bin/ql_osd_renderer.py"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *copyButton = window.findChild<QPushButton *>(QStringLiteral("copyContentBtn"));
  QVERIFY(listView);
  QVERIFY(copyButton);
  QTRY_VERIFY(listView->model()->rowCount() > 0);

  int deletedRow = -1;
  for (int row = 0; row < listView->model()->rowCount(); ++row) {
    const QModelIndex index = listView->model()->index(row, 0);
    if (index.data(GitItemDelegate::StatusRole).toChar() == QLatin1Char('D')) {
      deletedRow = row;
      break;
    }
  }
  QVERIFY(deletedRow >= 0);
  listView->setCurrentIndex(listView->model()->index(deletedRow, 0));

  auto *diffView = window.findChild<DiffView *>(QStringLiteral("diffView"));
  QVERIFY(diffView);
  QTRY_COMPARE(diffView->rawDiff(), expectedDiff);

  copyButton->click();
  QTRY_COMPARE(QApplication::clipboard()->text(), expectedDiff);

  QTemporaryDir patchDir;
  QVERIFY(patchDir.isValid());
  const QString patchPath = patchDir.path() + QStringLiteral("/copied.patch");
  QVERIFY(writeBytesAt(patchPath, QApplication::clipboard()->text().toUtf8()));
  QVERIFY2(runGitAt(m_repoDir,
                    {QStringLiteral("apply"), QStringLiteral("--reverse"),
                     QStringLiteral("--check"), patchPath}),
           "Copied diff should be accepted by git apply --reverse --check");
}

void GitGuiTest::windowShowsAllFilesForAPathMatchedCommit() {
  QTemporaryDir repo;
  QVERIFY(repo.isValid());
  QVERIFY(initRepo(repo.path()));
  QVERIFY(writeBytesAt(repo.path() + QStringLiteral("/src/match.cpp"), "match\n"));
  QVERIFY(writeBytesAt(repo.path() + QStringLiteral("/docs/other.md"), "other\n"));
  QVERIFY(runGitAt(repo.path(), {QStringLiteral("add"), QStringLiteral(".")}));
  QVERIFY(runGitAt(repo.path(), {QStringLiteral("commit"), QStringLiteral("-m"),
                                 QStringLiteral("add files")}));

  MainWindow window(repo.path(), QStringLiteral("match.cpp"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  QVERIFY(listView);
  QTRY_COMPARE(listView->model()->rowCount(), 1);

  auto *coalesceButton = window.findChild<QPushButton *>(QStringLiteral("coalesceBtn"));
  QVERIFY(coalesceButton);
  coalesceButton->click();
  QVERIFY(window.coalescedByCommit());
  QTRY_COMPARE(listView->model()->index(0, 0).data(GitItemDelegate::FileCountRole).toInt(), 2);

  window.setViewMode(MainWindow::ViewMode::Content);
  auto *fileList = window.findChild<QListWidget *>(QStringLiteral("commitFileList"));
  QVERIFY(fileList);
  QTRY_COMPARE(fileList->count(), 2);
}

void GitGuiTest::openRepositoriesPersistInTabOrder() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoA = dir.path() + QStringLiteral("/repo-a");
  const QString repoB = dir.path() + QStringLiteral("/repo-b");
  QVERIFY(QDir().mkpath(repoA));
  QVERIFY(QDir().mkpath(repoB));

  OpenRepositories store(dir.path() + QStringLiteral("/open.json"));
  QVERIFY(store.save({repoA, repoB, repoA}));

  QStringList stored = store.load();
  QCOMPARE(stored.size(), 2);
  QCOMPARE(QFileInfo(stored.at(0)).canonicalFilePath(), QFileInfo(repoA).canonicalFilePath());
  QCOMPARE(QFileInfo(stored.at(1)).canonicalFilePath(), QFileInfo(repoB).canonicalFilePath());

  // Tab order is meaningful and must not be re-sorted on save/load.
  QVERIFY(store.save({repoB, repoA}));
  stored = store.load();
  QCOMPARE(QFileInfo(stored.at(0)).canonicalFilePath(), QFileInfo(repoB).canonicalFilePath());
  QCOMPARE(QFileInfo(stored.at(1)).canonicalFilePath(), QFileInfo(repoA).canonicalFilePath());
}

void GitGuiTest::tabsOpenAndCloseRepositories() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoB = dir.path() + QStringLiteral("/repo-b");
  QVERIFY(QDir().mkpath(repoB));
  QVERIFY(runGitAt(repoB, {QStringLiteral("init"), QStringLiteral("--initial-branch=main")}));
  QFile seed(repoB + QStringLiteral("/README.md"));
  QVERIFY(seed.open(QIODevice::WriteOnly));
  seed.write("seed\n");
  seed.close();
  QVERIFY(runGitAt(repoB, {QStringLiteral("add"), QStringLiteral(".")}));
  QVERIFY(
      runGitAt(repoB, {QStringLiteral("-c"), QStringLiteral("user.name=Test User"),
                       QStringLiteral("-c"), QStringLiteral("user.email=test@example.com"),
                       QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("seed")}));

  // Start from a clean tab store so the constructor's restore step is known.
  QVERIFY(OpenRepositories().save({}));

  GitGuiWindow window(m_repoDir, QStringLiteral("*.rs"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QCOMPARE(window.tabCount(), 3);
  QVERIFY(!window.tabAt(0));
  QVERIFY(!window.tabAt(1));
  QVERIFY(window.tabAt(2));
  QCOMPARE(window.currentIndex(), 0);
  QCOMPARE(QFileInfo(window.tabAt(2)->repositoryPath()).canonicalFilePath(),
           QFileInfo(m_repoDir).canonicalFilePath());

  // Each tab carries its own close button with a margin inside the tab, and
  // the bar offers a "+" right after the last tab rather than a corner widget.
  auto *bar = qobject_cast<CommonUi::TabBar *>(
      window.findChild<QTabBar *>(QStringLiteral("repositoryTabBar")));
  QVERIFY(bar);
  // Document mode is what makes QTabWidget stretch the bar to its own width;
  // without it the bar is only as wide as the tabs and the "+" falls outside.
  QVERIFY(bar->documentMode());
  QVERIFY(bar->width() > window.width() / 2);
  QVERIFY(!bar->tabButton(0, QTabBar::RightSide));
  QVERIFY(!bar->tabButton(1, QTabBar::RightSide));
  QWidget *closeButton = bar->tabButton(2, QTabBar::RightSide);
  QVERIFY(closeButton);
  QVERIFY(closeButton->findChild<QToolButton *>(QStringLiteral("tabCloseButton")));
  QVERIFY(bar->addButton() && bar->addButton()->isVisible());

  window.addRepositoryTab(repoB);
  QCOMPARE(window.tabCount(), 4);
  QCOMPARE(window.currentIndex(), 3);
  bar->moveTab(0, 3);
  QApplication::processEvents();
  QCOMPARE(bar->tabText(0), QStringLiteral("All repositories"));
  QCOMPARE(bar->tabText(1), QStringLiteral("All history"));
  window.closeTab(0);
  window.closeTab(1);
  QCOMPARE(window.tabCount(), 4);
  QStringList opened = window.openRepositories();
  QCOMPARE(opened.size(), 2);
  QCOMPARE(QFileInfo(opened.at(1)).canonicalFilePath(), QFileInfo(repoB).canonicalFilePath());

  // Only the current tab owns the (window-scoped) shortcuts, or Qt would see
  // the same key in both tabs as ambiguous and fire neither.
  for (QShortcut *shortcut : window.tabAt(2)->findChildren<QShortcut *>()) {
    QVERIFY(!shortcut->isEnabled());
  }
  for (QShortcut *shortcut : window.tabAt(3)->findChildren<QShortcut *>()) {
    QVERIFY(shortcut->isEnabled());
  }

  // The open tabs are persisted for the next launch.
  opened = OpenRepositories().load();
  QCOMPARE(opened.size(), 2);
  QCOMPARE(QFileInfo(opened.at(0)).canonicalFilePath(), QFileInfo(m_repoDir).canonicalFilePath());

  window.closeTab(3);
  QCOMPARE(window.tabCount(), 3);
  QVERIFY(!window.isHidden());
  QCOMPARE(OpenRepositories().load().size(), 1);

  // A repository already open is activated instead of added twice.
  window.addRepositoryTab(m_repoDir);
  QCOMPARE(window.tabCount(), 3);
  window.closeTab(2);
  QCOMPARE(window.tabCount(), 2);
  QVERIFY(window.openRepositories().isEmpty());
  QVERIFY(window.isVisible());
  QVERIFY(OpenRepositories().load().isEmpty());
}

void GitGuiTest::diffViewDropsGitHeadersAndLabelsEachFile() {
  // The commit header, index line and hunk range are the pane label's job; the
  // code view keeps only the lines a reader compares.
  const QString oneFile =
      QStringLiteral("diff --git a/history.json b/history.json\n"
                     "index 6396195..55bc8f9 100644\n"
                     "--- a/history.json\n"
                     "+++ b/history.json\n"
                     "@@ -1,6 +1,6 @@\n"
                     " {\n"
                     "-  \"exported_at\": \"2026-11-18T09:21:20Z\",\n"
                     "+  \"exported_at\": \"2026-11-18T10:21:21Z\",\n"
                     "   \"shows\": [\n");
  const QList<DiffSection> sections = GitDiff::sections(oneFile);
  QCOMPARE(sections.size(), 1);
  QCOMPARE(sections.first().label, QStringLiteral("history.json"));
  QCOMPARE(sections.first().text,
           QStringLiteral(" {\n-  \"exported_at\": \"2026-11-18T09:21:20Z\",\n"
                          "+  \"exported_at\": \"2026-11-18T10:21:21Z\",\n"
                          "   \"shows\": ["));
  QVERIFY(!sections.first().text.contains(QStringLiteral("diff --git")));
  QVERIFY(!sections.first().text.contains(QStringLiteral("index ")));
  QVERIFY(!sections.first().text.contains(QStringLiteral("@@")));
  QVERIFY(!sections.first().text.contains(QStringLiteral("--- a/")));
  QVERIFY(!sections.first().text.contains(QStringLiteral("+++ b/")));

  // One section per file, so the pane can label each of them separately.
  const QString twoFiles = oneFile +
                           QStringLiteral("diff --git a/other.txt b/other.txt\n"
                                          "--- a/other.txt\n"
                                          "+++ b/other.txt\n"
                                          "@@ -1 +1 @@\n"
                                          "-old\n"
                                          "+new\n");
  const QList<DiffSection> split = GitDiff::sections(twoFiles);
  QCOMPARE(split.size(), 2);
  QCOMPARE(split.at(0).label, QStringLiteral("history.json"));
  QCOMPARE(split.at(1).label, QStringLiteral("other.txt"));
  QCOMPARE(split.at(1).text, QStringLiteral("-old\n+new"));

  // A pure rename has no hunks but two names worth showing.
  const QString rename = QStringLiteral("diff --git a/old name.txt b/new name.txt\n"
                                        "similarity index 100%\n"
                                        "rename from old name.txt\n"
                                        "rename to new name.txt\n");
  const QList<DiffSection> renamed = GitDiff::sections(rename);
  QCOMPARE(renamed.size(), 1);
  QCOMPARE(renamed.first().label, QStringLiteral("old name.txt → new name.txt"));
  QVERIFY(renamed.first().text.isEmpty());

  // A removed line that itself starts with "--" must survive in a hunk.
  const QString tricky = QStringLiteral("diff --git a/notes.txt b/notes.txt\n"
                                        "--- a/notes.txt\n"
                                        "+++ b/notes.txt\n"
                                        "@@ -1 +1 @@\n"
                                        "--- old comment\n"
                                        "+new line\n");
  QCOMPARE(GitDiff::sections(tricky).first().text,
           QStringLiteral("--- old comment\n+new line"));
}

void GitGuiTest::diffViewMaterializesHugeDiffsInBatches() {
  // A commit touching thousands of files used to build one text widget and
  // document per file before the first paint, freezing the window. Only the
  // first batch may be materialised up front.
  constexpr int kFiles = 200;
  QString diff;
  for (int i = 0; i < kFiles; ++i) {
    diff += QStringLiteral("diff --git a/file%1.txt b/file%1.txt\n"
                           "--- a/file%1.txt\n"
                           "+++ b/file%1.txt\n"
                           "@@ -1 +1 @@\n"
                           "-old\n"
                           "+new%1\n")
                .arg(i);
  }

  DiffView view;
  view.resize(640, 400);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));
  view.setDiff(diff);

  QCOMPARE(view.sectionCount(), kFiles);
  QVERIFY(view.materializedSectionCount() < kFiles);
  QVERIFY(view.materializedSectionCount() > 0);
  // The parsed sections are available without a widget, so copy and labels do
  // not depend on how far the user scrolled.
  QCOMPARE(view.sectionLabelAt(kFiles - 1), QStringLiteral("file199.txt"));
  QVERIFY(view.plainText().contains(QStringLiteral("+new199")));

  const int firstBatch = view.materializedSectionCount();
  auto *loadMore = view.findChild<QPushButton *>(QStringLiteral("diffLoadMore"));
  QVERIFY(loadMore);
  QVERIFY(loadMore->isVisible());
  QVERIFY(loadMore->text().contains(QStringLiteral("180")));
  loadMore->click();
  QVERIFY(view.materializedSectionCount() > firstBatch);
  QVERIFY(view.materializedSectionCount() < kFiles);

  // Reuse the same pane for a short wrapped diff: whitespace stays visible and
  // narrowing the pane must re-wrap and grow the editor instead of clipping
  // the tail.
  const QString longLine =
      QStringLiteral("    \"") + QString(220, QLatin1Char('x')) + QStringLiteral("\"");
  const QString shortDiff =
      QStringLiteral("diff --git a/example-paths.sh b/example-paths.sh\n"
                     "index 1111111..2222222 100644\n"
                     "--- a/setup-symlinks.sh\n"
                     "+++ b/setup-symlinks.sh\n"
                     "@@ -1,5 +1,6 @@\n"
                     " SYNCED_PATHS=(\n"
                     "-  \"old\"\n"
                     "+  \"new\"\n"
                     "+%1\n"
                     " )\n")
          .arg(longLine);
  view.resize(320, 500);
  view.setDiff(shortDiff, QStringLiteral("setup-symlinks.sh"));
  QVERIFY(view.sectionEditor(0));
  CommonUi::CodeTextEdit *shortEditor = view.sectionEditor(0);
  QVERIFY(shortEditor->whitespaceVisible());
  QTRY_VERIFY_WITH_TIMEOUT(shortEditor->toPlainText().contains(QString(120, QLatin1Char('x'))),
                           1000);
  QTRY_VERIFY_WITH_TIMEOUT(shortEditor->height() > 0, 1000);
  const auto lastLineVisible = [shortEditor]() {
    QTextCursor cursor(shortEditor->document());
    cursor.movePosition(QTextCursor::End);
    const QRect cursorRect = shortEditor->cursorRect(cursor);
    return cursorRect.bottom() <= shortEditor->viewport()->height();
  };
  QTRY_VERIFY_WITH_TIMEOUT(lastLineVisible(), 2000);
  view.resize(240, 500);
  QTRY_VERIFY_WITH_TIMEOUT(lastLineVisible(), 2000);
}

void GitGuiTest::uiTogglesContentAndDiffModes() {
  MainWindow window(m_repoDir, QStringLiteral("**/*osd*.py"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *editor = window.findChild<QPlainTextEdit *>(QStringLiteral("previewText"));
  auto *diffView = window.findChild<DiffView *>(QStringLiteral("diffView"));
  auto *toggleBtn = window.findChild<QPushButton *>(QStringLiteral("toggleModeBtn"));
  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *titleLabel = window.findChild<QLabel *>(QStringLiteral("fileTitleLabel"));

  QVERIFY(editor);
  QVERIFY(diffView);
  QVERIFY(toggleBtn);
  QVERIFY(listView);
  QVERIFY(titleLabel);

  QTRY_VERIFY(listView->model()->rowCount() > 0);
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Diff);
  QCOMPARE(toggleBtn->text(), QStringLiteral("Show content"));
  QVERIFY(CommonUi::styleVariant(toggleBtn) == CommonUi::StyleVariant::Success);
  QVERIFY(!window.findChild<QLabel *>(QStringLiteral("statusBadgeLabel")));
  for (QPushButton *btn : window.findChildren<QPushButton *>()) {
    QVERIFY(btn->text() != QStringLiteral("Copy Hash"));
  }

  const QString diffText = diffView->plainText();
  QVERIFY(!diffText.isEmpty());
  QCOMPARE(diffView->sectionCount(), 1);
  QCOMPARE(diffView->sectionLabelAt(0), QStringLiteral("bin/ql_osd_renderer.py"));
  // The file header, index and hunk range stay out of the code view.
  QVERIFY(!diffText.contains(QStringLiteral("diff --git")));
  QVERIFY(!diffText.contains(QStringLiteral("@@")));
  QVERIFY(diffText.contains(QStringLiteral("-def render_ql():")));

  // Short hash must be omitted from the left panel list item subtitle.
  const QModelIndex firstIdx = listView->model()->index(0, 0);
  const QString shortHash = firstIdx.data(GitItemDelegate::CommitAbbrevRole).toString();
  const QString subtitle = firstIdx.data(CommonUi::SubtitleRole).toString();
  QVERIFY(!shortHash.isEmpty());
  QVERIFY(!subtitle.contains(shortHash));

  toggleBtn->click();
  QApplication::processEvents();

  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);
  QCOMPARE(toggleBtn->text(), QStringLiteral("Show diff"));

  // Content mode lists the files of the selection; opening one fills a tab.
  auto *fileList = window.findChild<QListWidget *>(QStringLiteral("commitFileList"));
  QVERIFY(fileList);
  QVERIFY(fileList->count() > 0);
  const QRect firstFileRect = fileList->visualItemRect(fileList->item(0));
  QTest::mouseClick(fileList->viewport(), Qt::LeftButton, Qt::NoModifier,
                    firstFileRect.center());
  QApplication::processEvents();
  auto *tabEditor = window.findChild<QPlainTextEdit *>(QStringLiteral("fileTabEditor"));
  QVERIFY(tabEditor);
  const QString contentText = tabEditor->toPlainText();
  QVERIFY(!contentText.isEmpty());
  QVERIFY(contentText.contains(QStringLiteral("def render_")));
  QVERIFY(!diffView->isVisible());

  // The tab's editor fills the height the header and file list leave behind,
  // rather than keeping a fixed slice and leaving the pane half empty.
  auto *fileTabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("fileTabs"));
  auto *commitContent = window.findChild<QWidget *>(QStringLiteral("commitContentTabs"));
  QVERIFY(fileTabs);
  QVERIFY(commitContent);
  QVERIFY2(tabEditor->height() >= fileTabs->height() - 60,
           qPrintable(QStringLiteral("tab editor %1 high in %2-high tabs (%3-high pane)")
                          .arg(tabEditor->height())
                          .arg(fileTabs->height())
                          .arg(commitContent->height())));

  toggleBtn->click();
  QApplication::processEvents();

  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Diff);
  QCOMPARE(toggleBtn->text(), QStringLiteral("Show content"));
  QCOMPARE(diffView->plainText(), diffText);
}

void GitGuiTest::uiMultiSelectionAdjacentAndNonAdjacent() {
  MainWindow window(m_repoDir, QStringLiteral("**/*osd*.py"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *diffView = window.findChild<DiffView *>(QStringLiteral("diffView"));
  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *titleLabel = window.findChild<QLabel *>(QStringLiteral("fileTitleLabel"));
  QVERIFY(diffView);
  QVERIFY(listView);
  QVERIFY(titleLabel);
  QVERIFY(titleLabel->wordWrap());
  QCOMPARE(listView->selectionMode(), QAbstractItemView::ExtendedSelection);
  QTRY_VERIFY(listView->model()->rowCount() >= 4);
  QApplication::processEvents();
  const int initialWindowWidth = window.width();
  const int initialListWidth = listView->width();

  // Rows for **/*osd*.py (newest-first): 0=ql(D), 1=ql(M), 2=mic(A), 3=ql(A).
  const QModelIndex idx0 = listView->model()->index(0, 0);
  const QModelIndex idx1 = listView->model()->index(1, 0);
  const QModelIndex idx2 = listView->model()->index(2, 0);
  const QModelIndex idx3 = listView->model()->index(3, 0);

  listView->selectionModel()->select(
      QItemSelection(idx0, idx1), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  QApplication::processEvents();

  QVERIFY(!idx0.data(GitItemDelegate::InvalidSelectionRole).toBool());
  QVERIFY(!idx1.data(GitItemDelegate::InvalidSelectionRole).toBool());
  const QString combined01 = diffView->plainText();
  QVERIFY(combined01.contains(QStringLiteral("-def render_ql():")));
  QVERIFY(!combined01.contains(QStringLiteral("updated")));
  QVERIFY(!combined01.contains(QStringLiteral("diff --git")));

  listView->selectionModel()->select(idx3, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  QApplication::processEvents();

  QVERIFY(!idx0.data(GitItemDelegate::InvalidSelectionRole).toBool());
  QVERIFY(!idx1.data(GitItemDelegate::InvalidSelectionRole).toBool());
  QVERIFY(idx3.data(GitItemDelegate::InvalidSelectionRole).toBool());
  QCOMPARE(diffView->plainText(), combined01);

  listView->selectionModel()->select(idx2, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  QApplication::processEvents();

  QVERIFY(!idx0.data(GitItemDelegate::InvalidSelectionRole).toBool());
  QVERIFY(!idx1.data(GitItemDelegate::InvalidSelectionRole).toBool());
  QVERIFY(!idx2.data(GitItemDelegate::InvalidSelectionRole).toBool());
  QVERIFY(!idx3.data(GitItemDelegate::InvalidSelectionRole).toBool());
  QVERIFY(diffLabels(diffView).contains(QStringLiteral("bin/mic_osd_renderer.py")));
  QCOMPARE(window.width(), initialWindowWidth);
  QVERIFY(qAbs(listView->width() - initialListWidth) <= 2);
}

void GitGuiTest::uiCoalescesRowsByCommitAndShowsFilePanels() {
  MainWindow window(m_repoDir, QStringLiteral("**/*"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *diffView = window.findChild<DiffView *>(QStringLiteral("diffView"));
  auto *toggleBtn = window.findChild<QPushButton *>(QStringLiteral("toggleModeBtn"));
  auto *coalesceBtn = window.findChild<QPushButton *>(QStringLiteral("coalesceBtn"));
  auto *copyContentBtn = window.findChild<QPushButton *>(QStringLiteral("copyContentBtn"));
  auto *chooseRepoBtn = window.findChild<QPushButton *>(QStringLiteral("chooseRepoBtn"));
  QVERIFY(listView);
  QVERIFY(diffView);
  QVERIFY(toggleBtn);
  QVERIFY(coalesceBtn);
  QVERIFY(copyContentBtn);
  QVERIFY(chooseRepoBtn);
  // Paths are selectable text, so the header spends no button on copying or
  // revealing them.
  QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("copyPathBtn")));
  QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("openInDolphinBtn")));
  // The repo label is gone; its slot holds the coalesce toggle, with the path
  // available on hover.
  QVERIFY(!window.findChild<QLabel *>(QStringLiteral("repoLabel")));
  QVERIFY(coalesceBtn->mapTo(&window, QPoint(0, 0)).x() <
          chooseRepoBtn->mapTo(&window, QPoint(0, 0)).x());
  QVERIFY(chooseRepoBtn->toolTip().contains(QFileInfo(m_repoDir).canonicalFilePath()));

  QTRY_COMPARE(listView->model()->rowCount(), 6);

  QCOMPARE(coalesceBtn->text(), QStringLiteral("Show per commit"));

  coalesceBtn->click();
  QApplication::processEvents();
  QVERIFY(window.coalescedByCommit());
  QCOMPARE(listView->model()->rowCount(), 3);
  // One button, whose text names the view it switches to.
  QCOMPARE(coalesceBtn->text(), QStringLiteral("Show per file"));

  const QModelIndex first = listView->model()->index(0, 0);
  QVERIFY(first.data(GitItemDelegate::CoalescedRole).toBool());
  QCOMPARE(first.data(GitItemDelegate::FileCountRole).toInt(), 2);

  // The commit date follows the (elided) subject in its own meta ink, and the
  // file count stays the trailing badge.
  ExposedGitItemDelegate delegate;
  QStyleOptionViewItem rowOption;
  rowOption.font = QApplication::font();
  rowOption.state = QStyle::State_Enabled;
  rowOption.widget = listView;
  rowOption.rect = listView->visualRect(first);
  QVERIFY(rowOption.rect.width() > 0);
  const CommonUi::StandardListItemOptions groupOptions = delegate.extractOptions(rowOption, first);
  QVERIFY(!groupOptions.subtitle.isEmpty());
  QCOMPARE(groupOptions.subtitle, first.data(GitItemDelegate::CommitDateRole).toString());
  QVERIFY(groupOptions.subtitleColor.isValid());
  QCOMPARE(groupOptions.trailingText, QStringLiteral("2 files"));

  // The delegate only paints the date when the subject, its gap and the date
  // fit before the trailing badge, so pin that the elided title leaves room.
  QFont subjectFont = rowOption.font;
  subjectFont.setPointSize(groupOptions.titlePointSize);
  subjectFont.setBold(true);
  QFont metaFont = rowOption.font;
  metaFont.setPointSize(groupOptions.subtitlePointSize);
  const QFontMetrics metaMetrics(metaFont);
  const int titleAndDate = QFontMetrics(subjectFont).horizontalAdvance(groupOptions.title) + 8 +
                           metaMetrics.horizontalAdvance(groupOptions.subtitle);
  const int spaceBeforeBadge =
      rowOption.rect.width() - 20 - metaMetrics.horizontalAdvance(groupOptions.trailingText) - 8;
  QVERIFY(titleAndDate <= spaceBeforeBadge);

  // One labelled code view per file of the commit, with no git header in it.
  const QString diff = diffView->plainText();
  QCOMPARE(diffView->sectionCount(), 2);
  QVERIFY(diffLabels(diffView).contains(QStringLiteral("bin/app-watcher.sh")));
  QVERIFY(diffLabels(diffView).contains(QStringLiteral("bin/ql_osd_renderer.py")));
  QVERIFY(!diff.contains(QStringLiteral("diff --git")));
  QVERIFY(!diff.contains(QStringLiteral("Author:")));
  QVERIFY(!diff.contains(QStringLiteral("Date:")));

  toggleBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);
  QVERIFY(toggleBtn->isVisible());
  // Copy still works in this view: it copies the active file tab.
  QVERIFY(copyContentBtn->isVisible());

  // The commit's files and the editor tabs, not one stacked panel per file.
  auto *commitContent = window.findChild<QWidget *>(QStringLiteral("commitContentTabs"));
  auto *fileList = window.findChild<QListWidget *>(QStringLiteral("commitFileList"));
  auto *fileTabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("fileTabs"));
  QVERIFY(commitContent);
  QVERIFY(fileList);
  QVERIFY(fileTabs);
  QVERIFY(commitContent->isVisible());
  QVERIFY(fileList->isVisible());
  QVERIFY(fileTabs->isVisible());
  // The tab strip has the same add/close affordances as the repository tabs.
  QVERIFY(fileTabs->closeButtonsVisible());
  QVERIFY(fileTabs->addTabButtonVisible());
  QVERIFY(fileTabs->tabBar()->addButton()->isVisible());
  QCOMPARE(fileList->count(), 2);

  QStringList fileLabels;
  for (int row = 0; row < fileList->count(); ++row) {
    fileLabels.append(fileList->item(row)->text());
  }
  QVERIFY(fileLabels.contains(QStringLiteral("bin/ql_osd_renderer.py")));
  QVERIFY(fileLabels.contains(QStringLiteral("bin/app-watcher.sh")));

  // The selected file is opened directly in an editable tab.
  QCOMPARE(fileTabs->count(), 1);
  QCOMPARE(fileTabs->tabText(0), QStringLiteral("app-watcher.sh"));
  const auto tabEditor = [fileTabs](int index) {
    return fileTabs->widget(index)->findChild<QPlainTextEdit *>(QStringLiteral("fileTabEditor"));
  };
  QVERIFY(tabEditor(0));
  QVERIFY(tabEditor(0)->toPlainText().contains(QStringLiteral("echo ok")));

  const auto fileRow = [fileList](const QString &path) {
    for (int row = 0; row < fileList->count(); ++row) {
      if (fileList->item(row)->text() == path) {
        return row;
      }
    }
    return -1;
  };
  const auto clickFile = [fileList](int row) {
    QVERIFY(row >= 0);
    const QRect rect = fileList->visualItemRect(fileList->item(row));
    QTest::mouseClick(fileList->viewport(), Qt::LeftButton, Qt::NoModifier, rect.center());
    QApplication::processEvents();
  };

  clickFile(fileRow(QStringLiteral("bin/app-watcher.sh")));
  QCOMPARE(fileTabs->count(), 1);
  QCOMPARE(fileTabs->tabText(0), QStringLiteral("app-watcher.sh"));
  QVERIFY(tabEditor(0)->toPlainText().contains(QStringLiteral("echo ok")));
  QVERIFY(!tabEditor(0)->toPlainText().contains(QStringLiteral("Author:")));

  // Picking another file replaces the active tab's content instead of piling
  // up tabs; "+" is what makes another tab.
  clickFile(fileRow(QStringLiteral("bin/ql_osd_renderer.py")));
  QCOMPARE(fileTabs->count(), 1);
  QCOMPARE(fileTabs->tabText(0), QStringLiteral("ql_osd_renderer.py"));
  QVERIFY(tabEditor(0)->toPlainText().contains(QStringLiteral("print('updated')")));

  fileTabs->tabBar()->addButton()->click();
  QApplication::processEvents();
  QCOMPARE(fileTabs->count(), 2);
  QCOMPARE(fileTabs->tabText(1), QStringLiteral("New tab"));
  QVERIFY(tabEditor(1)->toPlainText().isEmpty());

  clickFile(fileRow(QStringLiteral("bin/app-watcher.sh")));
  QCOMPARE(fileTabs->count(), 2);
  QCOMPARE(fileTabs->tabText(1), QStringLiteral("app-watcher.sh"));
  QVERIFY(tabEditor(1)->toPlainText().contains(QStringLiteral("echo ok")));
  // The other tab kept its own file.
  QVERIFY(tabEditor(0)->toPlainText().contains(QStringLiteral("print('updated')")));

  // Changing the left selection must not close either tab.
  listView->setCurrentIndex(listView->model()->index(1, 0));
  QApplication::processEvents();
  QCOMPARE(fileTabs->count(), 2);
  QVERIFY(tabEditor(0)->toPlainText().contains(QStringLiteral("print('updated')")));
  QVERIFY(tabEditor(1)->toPlainText().contains(QStringLiteral("echo ok")));

  toggleBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Diff);
  QVERIFY(commitContent->isHidden());
  QCOMPARE(fileTabs->count(), 2);
  QVERIFY(copyContentBtn->isVisible());
  QVERIFY(!diffView->plainText().contains(QStringLiteral("Author:")));

  // Coming back brings the open tabs back, contents included.
  toggleBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);
  QVERIFY(commitContent->isVisible());
  QCOMPARE(fileTabs->count(), 2);
  QVERIFY(tabEditor(1)->toPlainText().contains(QStringLiteral("echo ok")));

  // Closing through the shared close button removes just that tab.
  QWidget *closeContainer = fileTabs->tabBar()->tabButton(0, QTabBar::RightSide);
  QVERIFY(closeContainer);
  auto *closeTabButton = closeContainer->findChild<QToolButton *>(QStringLiteral("tabCloseButton"));
  QVERIFY(closeTabButton);
  QTest::mouseClick(closeTabButton, Qt::LeftButton);
  QApplication::processEvents();
  QCOMPARE(fileTabs->count(), 1);
  QCOMPARE(fileTabs->tabText(0), QStringLiteral("app-watcher.sh"));

  // Clicking the same button again returns to one row per changed file.
  coalesceBtn->click();
  QApplication::processEvents();
  QVERIFY(!window.coalescedByCommit());
  QCOMPARE(coalesceBtn->text(), QStringLiteral("Show per commit"));
  QCOMPARE(listView->model()->rowCount(), 6);
}

void GitGuiTest::repositoryTabsUseTheSharedTabBar() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  // Keep the repo name short enough for the shared bar to display it in full.
  const QString repoName = QStringLiteral("tab-repo");
  const QString repoPath = dir.filePath(repoName);
  QVERIFY(makeTwoCommitRepo(repoPath));
  QVERIFY(OpenRepositories().save({}));
  GitGuiWindow window(repoPath, QStringLiteral("*.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QVERIFY(window.tabCount() > 0);

  auto *tabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(tabs);
  auto *bar = qobject_cast<CommonUi::TabBar *>(tabs->tabBar());
  QVERIFY(bar);

  // gitgui opts into both affordances of the shared bar, and keeps its shared
  // card-with-outline look instead of a bespoke tab style.
  QVERIFY(tabs->closeButtonsVisible());
  QVERIFY(tabs->addTabButtonVisible());
  QVERIFY(tabs->paneBorderVisible());
  QVERIFY(bar->documentMode());
  QVERIFY(bar->addButton());
  QVERIFY(bar->addButton()->isVisible());
  QVERIFY(bar->addTabButtonRect().isValid());
  QCOMPARE(tabs->tabText(0), QStringLiteral("All repositories"));
  QCOMPARE(tabs->tabText(1), QStringLiteral("All history"));
  QVERIFY(!bar->tabButton(0, QTabBar::RightSide));
  QVERIFY(!bar->tabButton(1, QTabBar::RightSide));
  QCOMPARE(tabs->tabText(2), repoName);
  // Hovering the repository tab names the full path, now that the repo label
  // above the list is gone.
  QVERIFY(tabs->tabToolTip(2).contains(QFileInfo(repoPath).canonicalFilePath()));

  // The close button lives inside the tab with a margin, and the tab keeps the
  // shared padding so its label is not elided.
  QWidget *closeContainer = bar->tabButton(2, QTabBar::RightSide);
  QVERIFY(closeContainer);
  auto *close = closeContainer->findChild<QToolButton *>(QStringLiteral("tabCloseButton"));
  QVERIFY(close);
  const QRect tab = bar->tabRect(2);
  const QRect glyph(closeContainer->mapTo(bar, close->pos()), close->size());
  QVERIFY(closeContainer->geometry().right() < tab.right());
  QVERIFY(tab.right() - glyph.right() >= 4);
  QVERIFY(tab.width() >= bar->fontMetrics().horizontalAdvance(tabs->tabText(2)) + 40);

  // The "+" follows the last tab rather than the window's far right.
  const QRect lastTab = bar->tabRect(bar->count() - 1);
  QVERIFY(bar->addTabButtonRect().left() > lastTab.right());
  QVERIFY(bar->addTabButtonRect().left() - lastTab.right() <= 8);

  // The selected tab's right border runs into the pane frame's top edge as one
  // opaque pane-border line. That chrome belongs to the shared style now (the
  // `pane` tab variant), so it is only there with the style installed - which
  // the app does in main() and this test process has not.
  CommonUi::applyTheme(qApp);
  QApplication::processEvents();
  const QPoint offset = bar->mapTo(&window, QPoint(0, 0));
  const QRect activeTab = bar->tabRect(bar->currentIndex());
  const int paneRow = offset.y() + bar->height() - 1;
  const auto findJoinColumn = [&]() {
    const QImage frame = window.grab().toImage();
    const int midRow = offset.y() + activeTab.center().y();
    if (midRow >= frame.height() || paneRow >= frame.height()) {
      return -1;
    }
    const auto pixelAt = [&](int x, int y) { return QColor(frame.pixel(x, y)); };
    const QColor tabFill = pixelAt(offset.x() + activeTab.left() + 3, midRow);
    const QColor paneFill = pixelAt(offset.x() + activeTab.right() + 10,
                                    qMin(paneRow + 4, frame.height() - 1));
    for (int x = activeTab.right() - 8; x <= activeTab.right(); ++x) {
      const int column = offset.x() + x;
      if (column >= frame.width()) {
        continue;
      }
      const QColor upper = pixelAt(column, midRow);
      const QColor lower = pixelAt(column, paneRow);
      if (upper == lower && upper != tabFill && upper != paneFill) {
        return x;
      }
    }
    return -1;
  };
  // The theme repolish triggered above lands on the next frame; under a loaded
  // machine the first grab can catch the tabs before they paint their border.
  int borderColumn = -1;
  QTRY_VERIFY_WITH_TIMEOUT((borderColumn = findJoinColumn()) >= 0, 2000);
  const auto pixelAt = [&](int x, int y) { return QColor(window.grab().toImage().pixel(x, y)); };
  const QColor joinColor = pixelAt(offset.x() + borderColumn, paneRow);
  QCOMPARE(pixelAt(offset.x() + borderColumn,
                   offset.y() + activeTab.center().y()),
           joinColor);
  QTRY_COMPARE_WITH_TIMEOUT(pixelAt(offset.x() + borderColumn + 2, paneRow),
                            joinColor, 2000);

  // Closing through the shared close button still goes through the window's
  // tab bookkeeping.
  const int before = window.tabCount();
  QTest::mouseClick(close, Qt::LeftButton);
  QApplication::processEvents();
  QCOMPARE(window.tabCount(), before - 1);
}

void GitGuiTest::allRepositoryChangesShowRepositoryAwareSideBySideDiffs() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoA = dir.filePath(QStringLiteral("one/backend"));
  const QString repoB = dir.filePath(QStringLiteral("two/backend"));
  QVERIFY(QDir().mkpath(repoA));
  QVERIFY(QDir().mkpath(repoB));
  QVERIFY(makeTwoCommitRepo(repoA));
  QVERIFY(makeTwoCommitRepo(repoB));

  const QString stagedPath = QDir(repoA).filePath(QStringLiteral("notes/alpha.txt"));
  const QByteArray oldStagedContent = readBytesAt(stagedPath);
  QVERIFY(!oldStagedContent.isEmpty());
  QVERIFY(writeBytesAt(stagedPath, "staged replacement\n"));
  QVERIFY(runGitAt(repoA, {QStringLiteral("add"), QStringLiteral("notes/alpha.txt")}));

  const QString untrackedPath = QDir(repoB).filePath(QStringLiteral("new/nested.txt"));
  QVERIFY(writeBytesAt(untrackedPath, "brand new content\n"));
  QVERIFY(writeBytesAt(QDir(repoB).filePath(QStringLiteral("root-only.txt")), "root level\n"));

  QVERIFY(OpenRepositories().save({}));
  GitGuiWindow window(repoA);
  window.addRepositoryTab(repoB);
  auto *tabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(tabs);
  tabs->setCurrentIndex(0);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QCOMPARE(window.tabCount(), 4);
  QCOMPARE(window.currentIndex(), 0);

  auto *changesView = window.findChild<AllRepositoriesView *>(
      QStringLiteral("allRepositoriesView"));
  QVERIFY(changesView);
  auto *tree = changesView->findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);

  const auto findFile = [model](const QString &fileName) {
    std::function<QModelIndex(const QModelIndex &)> find =
        [model, &find, &fileName](const QModelIndex &parent) -> QModelIndex {
      for (int row = 0; row < model->rowCount(parent); ++row) {
        const QModelIndex candidate = model->index(row, 0, parent);
        if (candidate.data(AggregateGitModel::FileNameRole).toString() == fileName) {
          return candidate;
        }
        const QModelIndex child = find(candidate);
        if (child.isValid()) {
          return child;
        }
      }
      return {};
    };
    return find({});
  };

  QTRY_VERIFY_WITH_TIMEOUT(findFile(QStringLiteral("alpha.txt")).isValid(), 10000);
  QTRY_VERIFY_WITH_TIMEOUT(findFile(QStringLiteral("nested.txt")).isValid(), 10000);
  const QModelIndex staged = findFile(QStringLiteral("alpha.txt"));
  QCOMPARE(staged.data(AggregateGitModel::RelativeDirectoryRole).toString(),
           QStringLiteral("notes"));
  QCOMPARE(staged.data(AggregateGitModel::StatusRole).toString(), QStringLiteral("M"));
  QCOMPARE(tree->sizeHintForIndex(staged).height(), 24);
  QCOMPARE(model->rowCount(), 2);
  QVERIFY(!staged.data(AggregateGitModel::RepositoryNameRole).toString().isEmpty());

  QTRY_VERIFY_WITH_TIMEOUT(findFile(QStringLiteral("root-only.txt")).isValid(), 10000);
  const QModelIndex rootLevel = findFile(QStringLiteral("root-only.txt"));
  QCOMPARE(rootLevel.data(AggregateGitModel::RelativeDirectoryRole).toString(), QString());
  QCOMPARE(rootLevel.data(CommonUi::SubtitleRole).toString(),
           rootLevel.data(AggregateGitModel::RepositoryNameRole).toString());

  RepositoryGitItem stagedRecord;
  QVERIFY(model->repositoryItemAt(staged, &stagedRecord));
  QCOMPARE(QFileInfo(stagedRecord.repositoryRoot).canonicalFilePath(),
           QFileInfo(repoA).canonicalFilePath());
  QCOMPARE(stagedRecord.item.filePath, QStringLiteral("notes/alpha.txt"));

  const QModelIndex untracked = findFile(QStringLiteral("nested.txt"));
  RepositoryGitItem untrackedRecord;
  QVERIFY(model->repositoryItemAt(untracked, &untrackedRecord));
  QCOMPARE(QFileInfo(untrackedRecord.repositoryRoot).canonicalFilePath(),
           QFileInfo(repoB).canonicalFilePath());
  QVERIFY(untrackedRecord.item.untracked);
  QCOMPARE(untracked.data(AggregateGitModel::StatusRole).toString(), QStringLiteral("A"));

  const QModelIndex repoRowA = model->index(0, 0);
  const QModelIndex repoRowB = model->index(1, 0);
  QVERIFY(repoRowA.data(Qt::DisplayRole).toString().contains(QStringLiteral("one")));
  QVERIFY(repoRowB.data(Qt::DisplayRole).toString().contains(QStringLiteral("two")));
  QVERIFY(repoRowA.data(Qt::DisplayRole).toString() !=
          repoRowB.data(Qt::DisplayRole).toString());

  tree->setCurrentIndex(staged);
  auto *sideBySide = changesView->findChild<SideBySideDiffView *>();
  QVERIFY(sideBySide);
  QTRY_VERIFY(sideBySide->leftText().contains(QString::fromUtf8(oldStagedContent).trimmed()));
  QVERIFY(sideBySide->rightText().contains(QStringLiteral("staged replacement")));

  tree->setCurrentIndex(untracked);
  QTRY_VERIFY(sideBySide->rightText().contains(QStringLiteral("brand new content")));
  QVERIFY(sideBySide->leftText().trimmed().isEmpty());

  auto *search = changesView->findChild<CommonUi::SearchBar *>(
      QStringLiteral("allRepositoriesSearch"));
  QVERIFY(search);
  search->setText(QStringLiteral("repo:two"));
  QTRY_COMPARE(model->rowCount(), 1);
  QCOMPARE(QFileInfo(model->index(0, 0).data(AggregateGitModel::RepositoryRootRole).toString())
               .canonicalFilePath(),
           QFileInfo(repoB).canonicalFilePath());

  // The All history view exists only after its tab has been opened.
  tabs->setCurrentIndex(1);
  QApplication::processEvents();
  auto *historyView =
      window.findChild<AllHistoryView *>(QStringLiteral("allHistoryView"));
  QVERIFY(historyView);
  auto *historyTree = historyView->findChild<QTreeView *>(QStringLiteral("allHistoryTree"));
  QVERIFY(historyTree);
  auto *historyModel = qobject_cast<AggregateGitModel *>(historyTree->model());
  QVERIFY(historyModel);
  auto *historySearch = historyView->findChild<CommonUi::SearchBar *>(
      QStringLiteral("allHistorySearch"));
  QVERIFY(historySearch);
  historySearch->setText(QStringLiteral("repo:two"));
  QTRY_COMPARE_WITH_TIMEOUT(historyModel->rowCount(), 1, 10000);
  QVERIFY(historyModel->index(0, 0).data(Qt::DisplayRole).toString().contains(
      QStringLiteral("two")));

  // Opening a change selects its owning repository tab, and the repository
  // tab's action returns to the fixed aggregate changes view.
  auto *openRepo = changesView->findChild<QPushButton *>(
      QStringLiteral("openChangeRepositoryBtn"));
  QVERIFY(openRepo);
  openRepo->click();
  QCOMPARE(window.currentIndex(), 3);
  QCOMPARE(QFileInfo(window.tabAt(3)->repositoryPath()).canonicalFilePath(),
           QFileInfo(repoB).canonicalFilePath());
  auto *seeChanges = window.tabAt(3)->findChild<QPushButton *>(
      QStringLiteral("seeAllRepoChangesBtn"));
  QVERIFY(seeChanges);
  seeChanges->click();
  QCOMPARE(window.currentIndex(), 0);
}

void GitGuiTest::sideBySideDiffClearsHighlightsOnEmptyDiff() {
  const QString diff = QStringLiteral(
      "diff --git a/a.txt b/a.txt\n--- a/a.txt\n+++ b/a.txt\n@@ -1 +1 @@\n-old\n+new\n");
  SideBySideDiffView view;
  view.setDiff(diff, QStringLiteral("a.txt"));
  QVERIFY(!view.leftEditor()->extraSelections().isEmpty());
  QVERIFY(!view.rightEditor()->extraSelections().isEmpty());

  view.setDiff(QStringLiteral("Binary files a/a.bin and b/a.bin differ\n"),
               QStringLiteral("a.bin"));
  QVERIFY(view.leftEditor()->extraSelections().isEmpty());
  QVERIFY(view.rightEditor()->extraSelections().isEmpty());

  view.setDiff(diff, QStringLiteral("a.txt"));
  QVERIFY(!view.leftEditor()->extraSelections().isEmpty());
  view.clear();
  QVERIFY(view.leftEditor()->extraSelections().isEmpty());
  QVERIFY(view.rightEditor()->extraSelections().isEmpty());
}

void GitGuiTest::allRepositoryChangesCanBeEditedAndStacked() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoA = dir.filePath(QStringLiteral("one/backend"));
  const QString repoB = dir.filePath(QStringLiteral("two/backend"));
  QVERIFY(QDir().mkpath(repoA));
  QVERIFY(QDir().mkpath(repoB));
  QVERIFY(makeTwoCommitRepo(repoA));
  QVERIFY(makeTwoCommitRepo(repoB));

  const QString trackedPath = QDir(repoA).filePath(QStringLiteral("notes/alpha.txt"));
  const QByteArray original = readBytesAt(trackedPath);
  QVERIFY(!original.isEmpty());
  QVERIFY(writeBytesAt(trackedPath, "editable working tree\n"));
  QVERIFY(writeBytesAt(QDir(repoA).filePath(QStringLiteral("extra.txt")), "another change\n"));
  QVERIFY(writeBytesAt(QDir(repoB).filePath(QStringLiteral("new/nested.txt")), "second repo\n"));

  QVERIFY(OpenRepositories().save({}));
  GitGuiWindow window(repoA);
  window.addRepositoryTab(repoB);
  auto *tabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(tabs);
  tabs->setCurrentIndex(0);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *changesView = window.findChild<AllRepositoriesView *>(
      QStringLiteral("allRepositoriesView"));
  QVERIFY(changesView);
  auto *tree = changesView->findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  const auto findFile = [model](const QString &path) {
    std::function<QModelIndex(const QModelIndex &)> find =
        [model, &find, &path](const QModelIndex &parent) -> QModelIndex {
      for (int row = 0; row < model->rowCount(parent); ++row) {
        const QModelIndex candidate = model->index(row, 0, parent);
        RepositoryGitItem record;
        if (model->repositoryItemAt(candidate, &record) && record.item.filePath == path) {
          return candidate;
        }
        const QModelIndex child = find(candidate);
        if (child.isValid()) {
          return child;
        }
      }
      return {};
    };
    return find({});
  };

  QTRY_VERIFY_WITH_TIMEOUT(findFile(QStringLiteral("notes/alpha.txt")).isValid(), 10000);
  const QModelIndex tracked = findFile(QStringLiteral("notes/alpha.txt"));
  tree->setCurrentIndex(tracked);
  auto *edit = changesView->findChild<QPushButton *>(QStringLiteral("editAggregateFileBtn"));
  QVERIFY(edit);
  edit->click();
  auto *pane = changesView->findChild<FileEditorPane *>(
      QStringLiteral("allRepositoryFileEditor"));
  QVERIFY(pane);
  QTRY_VERIFY(pane->isVisible());
  QCOMPARE(QFileInfo(pane->filePath()).absoluteFilePath(), QFileInfo(trackedPath).absoluteFilePath());
  QVERIFY(!pane->editor()->isReadOnly());
  QVERIFY(pane->editor()->whitespaceVisible());
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("edited in aggregate\n"));
  QVERIFY(pane->isDirty());
  QTest::qWait(500); // Longer than the editor's dirty-check debounce.
  QCOMPARE(readBytesAt(trackedPath), QByteArray("editable working tree\n"));

  pane->editor()->setFocus();
  keyClickWithModifiers(pane->editor(), Qt::Key_S, Qt::ControlModifier);
  QTRY_COMPARE_WITH_TIMEOUT(readBytesAt(trackedPath),
                            QByteArray("editable working tree\nedited in aggregate\n"), 5000);
  QVERIFY(!pane->isDirty());

  auto *seeAll = changesView->findChild<QPushButton *>(QStringLiteral("seeAllChangesBtn"));
  QVERIFY(seeAll);
  seeAll->click();
  auto *scroll = changesView->findChild<QScrollArea *>(QStringLiteral("allChangesScroll"));
  QVERIFY(scroll);
  QTRY_COMPARE(scroll->findChildren<SideBySideDiffView *>().size(), 3);
  for (const SideBySideDiffView *diff : scroll->findChildren<SideBySideDiffView *>()) {
    const int lineCount = qMax(1, diff->alignedLineCount());
    const int lineHeight = QFontMetrics(diff->rightEditor()->font()).lineSpacing();
    QCOMPARE(diff->maximumHeight(), lineCount * lineHeight + 14);
  }
  const QList<QLabel *> labels = scroll->findChildren<QLabel *>();
  int headCount = 0;
  int workingTreeCount = 0;
  bool foundTrackedPath = false;
  bool foundOtherRepository = false;
  for (QLabel *label : labels) {
    if (!label->isVisible()) {
      continue;
    }
    if (label->text() == QStringLiteral("HEAD")) {
      ++headCount;
    } else if (label->text() == QStringLiteral("Working tree")) {
      ++workingTreeCount;
    }
    foundTrackedPath = foundTrackedPath || label->text().contains(QStringLiteral("notes/alpha.txt"));
    foundOtherRepository = foundOtherRepository ||
                           label->text().contains(QStringLiteral("new/nested.txt"));
  }
  QCOMPARE(headCount, 2);
  QCOMPARE(workingTreeCount, 2);
  QVERIFY(foundTrackedPath);
  QVERIFY(foundOtherRepository);

  seeAll->click();
  edit->click();
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("pending edit\n"));
  const QByteArray savedContent = readBytesAt(trackedPath);
  clickModalButton(QStringLiteral("unsavedCancelButton"), [&]() { window.close(); });
  QVERIFY(window.isVisible());
  QVERIFY(pane->isDirty());
  QCOMPARE(readBytesAt(trackedPath), savedContent);
  clickModalButton(QStringLiteral("unsavedDiscardButton"), [&]() { window.close(); });
  QVERIFY(!window.isVisible());
  QCOMPARE(readBytesAt(trackedPath), savedContent);
}

void GitGuiTest::allChangesCanvasRequestsOnlyVisibleDiffs() {
  constexpr int kFiles = 200;
  QStringList requestedIdentities;
  QScrollArea scroll;
  scroll.resize(640, 480);
  scroll.setWidgetResizable(true);

  auto *canvas = new AllChangesCanvas(
      &scroll,
      [](const QString &, QString *, QString *) { return false; },
      [&requestedIdentities](const QVector<AllChangesDiffRequest> &requests) {
        requestedIdentities.clear();
        for (const AllChangesDiffRequest &request : requests) {
          requestedIdentities.append(request.identity);
        }
      });
  scroll.setWidget(canvas);

  QVector<AllChangesRow> rows;
  rows.reserve(kFiles);
  for (int index = 0; index < kFiles; ++index) {
    AllChangesRow row;
    row.kind = AllChangesRow::Kind::File;
    row.repositoryRoot = QStringLiteral("/repo");
    row.repositoryName = QStringLiteral("repo");
    row.item.filePath = QStringLiteral("file%1.txt").arg(index, 4, 10, QLatin1Char('0'));
    row.identity = QString::number(index);
    rows.append(std::move(row));
  }
  canvas->setRows(std::move(rows));
  scroll.show();

  QTRY_VERIFY(!requestedIdentities.isEmpty());
  QVERIFY(requestedIdentities.size() < kFiles);
  QVERIFY(!requestedIdentities.contains(QStringLiteral("199")));
  QVERIFY(!requestedIdentities.contains(QStringLiteral("100")));

  scroll.verticalScrollBar()->setValue(scroll.verticalScrollBar()->maximum());
  QTRY_VERIFY(requestedIdentities.contains(QStringLiteral("199")));
  QVERIFY(requestedIdentities.size() < kFiles);
  QVERIFY(!requestedIdentities.contains(QStringLiteral("0")));
}

void GitGuiTest::allRepositoryChangesVirtualizeLargeWorkingTrees() {
  constexpr int kFiles = 200;
  constexpr int kBytesPerFile = 8192;
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.filePath(QStringLiteral("large-repository"));
  QVERIFY(makeLargeWorkingTreeRepo(repo, kFiles, kBytesPerFile));
  QVERIFY(OpenRepositories().save({}));

  GitGuiWindow window(repo);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *changesView = window.findChild<AllRepositoriesView *>(
      QStringLiteral("allRepositoriesView"));
  QVERIFY(changesView);
  auto *tree = changesView->findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  auto *seeAll = changesView->findChild<QPushButton *>(QStringLiteral("seeAllChangesBtn"));
  QVERIFY(seeAll);
  QTRY_VERIFY_WITH_TIMEOUT(seeAll->isEnabled(), 10000);

  const auto changedFileCount = [model]() {
    std::function<int(const QModelIndex &)> count = [&count, model](const QModelIndex &parent) {
      int files = 0;
      for (int row = 0; row < model->rowCount(parent); ++row) {
        const QModelIndex index = model->index(row, 0, parent);
        if (model->kindAt(index) == AggregateGitModel::ItemKind::File) {
          ++files;
        }
        files += count(index);
      }
      return files;
    };
    return count({});
  };
  QTRY_COMPARE_WITH_TIMEOUT(changedFileCount(), kFiles, 10000);

  seeAll->click();
  auto *scroll = changesView->findChild<QScrollArea *>(QStringLiteral("allChangesScroll"));
  QVERIFY(scroll);
  QTRY_VERIFY_WITH_TIMEOUT(
      !scroll->findChildren<SideBySideDiffView *>().isEmpty(), 10000);
  auto *firstDiff = static_cast<SideBySideDiffView *>(nullptr);
  const auto diffForPath = [scroll, &repo](const QString &path) {
    for (SideBySideDiffView *diff : scroll->findChildren<SideBySideDiffView *>()) {
      const auto *label = diff->parentWidget()->findChild<QLabel *>(
          QStringLiteral("allChangeFilePath"));
      if (label && label->text() ==
                       QFileInfo(repo).fileName() + QLatin1Char('/') + path) {
        return diff;
      }
    }
    return static_cast<SideBySideDiffView *>(nullptr);
  };
  const auto rowLabelsForPath = [scroll, &repo](const QString &path) {
    QStringList texts;
    for (QLabel *label : scroll->findChildren<QLabel *>(QStringLiteral("allChangeFilePath"))) {
      if (label->text() == QFileInfo(repo).fileName() + QLatin1Char('/') + path) {
        const QWidget *row = label->parentWidget();
        for (QLabel *rowLabel : row->findChildren<QLabel *>()) {
          texts.append(rowLabel->text());
        }
        break;
      }
    }
    return texts.join(QStringLiteral(" | "));
  };
  const QString firstPath = QStringLiteral("changes/file0000.txt");
  QTRY_VERIFY_WITH_TIMEOUT(diffForPath(firstPath) != nullptr, 10000);
  firstDiff = diffForPath(firstPath);
  QVERIFY(firstDiff);
  QTRY_VERIFY_WITH_TIMEOUT(firstDiff->rightText().contains(QStringLiteral("b")), 10000);
  QVERIFY(scroll->findChildren<SideBySideDiffView *>().size() < kFiles);

  const QByteArray updated = QByteArray(127, 'd') + '\n';
  QByteArray updatedContent;
  updatedContent.reserve(updated.size() * 64);
  for (int line = 0; line < 64; ++line) {
    updatedContent.append(updated);
  }
  QVERIFY(writeBytesAt(QDir(repo).filePath(firstPath), updatedContent));

  QTRY_VERIFY_WITH_TIMEOUT(
      diffForPath(firstPath) && diffForPath(firstPath)->rightText().contains(QStringLiteral("d")),
      10000);
  QVERIFY(scroll->findChildren<SideBySideDiffView *>().size() < kFiles);

  scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
  const QString lastPath = QStringLiteral("changes/file0199.txt");
  QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
  const auto lastPathIsMaterialized = [&]() {
    for (QLabel *label : scroll->findChildren<QLabel *>(QStringLiteral("allChangeFilePath"))) {
      if (label->text() == QFileInfo(repo).fileName() + QLatin1Char('/') + lastPath) {
        return true;
      }
    }
    return false;
  };
  QTRY_VERIFY_WITH_TIMEOUT(lastPathIsMaterialized(), 10000);
  QTRY_VERIFY_WITH_TIMEOUT(diffForPath(lastPath) ||
                               rowLabelsForPath(lastPath).contains(QStringLiteral("Error")),
                           10000);
  QVERIFY2(diffForPath(lastPath), qPrintable(rowLabelsForPath(lastPath)));
  QTRY_VERIFY_WITH_TIMEOUT(diffForPath(lastPath)->rightText().contains(QStringLiteral("c")),
                           10000);
  QVERIFY(scroll->findChildren<SideBySideDiffView *>().size() < kFiles);
}

void GitGuiTest::benchmarkLargeWorkingTreeRefresh() {
  constexpr int kFiles = 200;
  constexpr int kBytesPerFile = 8192;
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.filePath(QStringLiteral("large-repository"));
  QVERIFY(makeLargeWorkingTreeRepo(repo, kFiles, kBytesPerFile));

  GitSearchRequest request;
  request.repoPath = repo;
  request.query = GitQuery::parseSearchQuery(QString());
  GitSearchResult result;
  QBENCHMARK { result = GitQuery::executeWorkingTreeRequest(request); }

  QCOMPARE(result.workingTree.size(), kFiles);
  QVERIFY(!result.workingTreeFingerprint.isEmpty());
  int stagedOnly = 0;
  int stagedAndUnstaged = 0;
  for (const GitItem &item : result.workingTree) {
    stagedOnly += item.indexStatus == 'M' && item.worktreeStatus == ' ';
    stagedAndUnstaged += item.indexStatus == 'M' && item.worktreeStatus == 'M';
  }
  QCOMPARE(stagedOnly, kFiles / 2);
  QCOMPARE(stagedAndUnstaged, kFiles / 2);
}

void GitGuiTest::allHistoryTimelineSortsAcrossTimeZonesWithoutMergingCommits() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoA = dir.filePath(QStringLiteral("one/backend"));
  const QString repoB = dir.filePath(QStringLiteral("two/backend"));
  QVERIFY(QDir().mkpath(repoA));
  QVERIFY(QDir().mkpath(repoB));

  GitItem older;
  older.commitHash = QStringLiteral("same-hash");
  older.commitAbbrev = QStringLiteral("same");
  older.commitDate = QStringLiteral("2026-01-01");
  older.commitTimestamp =
      QDateTime::fromString(QStringLiteral("2026-01-01T10:00:00+14:00"), Qt::ISODate);
  older.author = QStringLiteral("Test");
  older.commitSubject = QStringLiteral("Older instant");
  older.filePath = QStringLiteral("same.txt");

  GitItem newer = older;
  newer.commitDate = QStringLiteral("2026-01-01");
  newer.commitTimestamp =
      QDateTime::fromString(QStringLiteral("2026-01-01T09:00:00-10:00"), Qt::ISODate);
  newer.commitSubject = QStringLiteral("Newer instant");
  QVERIFY(newer.commitTimestamp > older.commitTimestamp);

  const QString canonicalA = QFileInfo(repoA).canonicalFilePath();
  const QString canonicalB = QFileInfo(repoB).canonicalFilePath();
  GitSearchResult resultsA;
  resultsA.history = {older};
  resultsA.commitHistory = {older};
  GitSearchResult resultsB;
  resultsB.history = {newer};
  resultsB.commitHistory = {newer};

  AggregateGitModel model;
  model.setResults({repoA, repoB},
                   {{canonicalA, resultsA}, {canonicalB, resultsB}},
                   AggregateGitModel::Presentation::Timeline, true);
  const QModelIndex history = model.index(0, 0);
  QCOMPARE(history.data(Qt::DisplayRole).toString(), QStringLiteral("History"));
  QCOMPARE(model.rowCount(history), 2);

  RepositoryCommitGroup first;
  RepositoryCommitGroup second;
  QVERIFY(model.commitGroupAt(model.index(0, 0, history), &first));
  QVERIFY(model.commitGroupAt(model.index(1, 0, history), &second));
  QCOMPARE(first.repositoryRoot, canonicalB);
  QCOMPARE(second.repositoryRoot, canonicalA);
  QCOMPARE(first.group.commitHash, second.group.commitHash);
  QVERIFY(first.identity() != second.identity());
  QVERIFY(model.index(0, 0, history).data(CommonUi::SubtitleRole).toString() !=
          model.index(1, 0, history).data(CommonUi::SubtitleRole).toString());
}

void GitGuiTest::commitFilesDialogSelectsAndCopiesPaths() {
  const QStringList paths{QStringLiteral("notes/alpha.txt"), QStringLiteral("notes/beta.txt"),
                          QStringLiteral("src/main.rs")};
  CommitFilesDialog dialog(paths);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *list = dialog.findChild<QListWidget *>(QStringLiteral("commitFilesDialogList"));
  QVERIFY(list);
  QCOMPARE(list->count(), paths.size());
  QCOMPARE(list->selectionMode(), QAbstractItemView::ExtendedSelection);

  // Ctrl+A picks every row, and Ctrl+C copies exactly those paths one per line.
  list->setFocus();
  keyClickWithModifiers(list, Qt::Key_A, Qt::ControlModifier);
  QCOMPARE(dialog.selectedPathsText(), paths.join(QLatin1Char('\n')));
  keyClickWithModifiers(list, Qt::Key_C, Qt::ControlModifier);
  QTRY_COMPARE(QApplication::clipboard()->text(), paths.join(QLatin1Char('\n')));

  // A partial selection copies only its rows, in list order however they were
  // picked.
  list->clearSelection();
  list->item(2)->setSelected(true);
  list->item(0)->setSelected(true);
  QCOMPARE(dialog.selectedPathsText(), QStringLiteral("notes/alpha.txt\nsrc/main.rs"));
}

void GitGuiTest::commitFilesButtonListsTheCommitsPaths() {
  MainWindow window(m_repoDir, QStringLiteral("**/*"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *coalesceBtn = window.findChild<QPushButton *>(QStringLiteral("coalesceBtn"));
  auto *filesButton = window.findChild<QPushButton *>(QStringLiteral("commitFilesButton"));
  QVERIFY(listView && coalesceBtn && filesButton);
  QTRY_VERIFY(listView->model()->rowCount() > 0);

  coalesceBtn->click();
  QTRY_COMPARE(listView->model()->rowCount(), 3);
  listView->setCurrentIndex(listView->model()->index(0, 0));

  // The newest commit removed ql_osd_renderer.py and added app-watcher.sh.
  QTRY_COMPARE(filesButton->text(), QStringLiteral("2 files"));
  QTRY_VERIFY(filesButton->isVisible());

  QStringList shownPaths;
  bool sawDialog = false;
  withNextModal([&](QWidget *modal) {
    sawDialog = true;
    if (auto *list = modal->findChild<QListWidget *>(QStringLiteral("commitFilesDialogList"))) {
      for (int row = 0; row < list->count(); ++row) {
        shownPaths.append(list->item(row)->text());
      }
    }
    modal->close();
    return true;
  }, [&]() { filesButton->click(); });

  QVERIFY(sawDialog);
  QCOMPARE(shownPaths.size(), 2);
  QVERIFY(shownPaths.contains(QStringLiteral("bin/ql_osd_renderer.py")));
  QVERIFY(shownPaths.contains(QStringLiteral("bin/app-watcher.sh")));
}

/// Each editor tab belongs to the selection it was showing: changing the left
/// list in one tab leaves the others' remembered selection alone, and switching
/// tabs puts each one's selection back.
void GitGuiTest::commitContentTabsRememberTheirOwnLeftSelection() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/alpha.txt"), "alpha content\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(
      runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("alpha")}));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/beta.txt"), "beta content\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("beta")}));

  MainWindow window(repo, QStringLiteral("**/*.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *toggle = window.findChild<QPushButton *>(QStringLiteral("toggleModeBtn"));
  auto *coalesceBtn = window.findChild<QPushButton *>(QStringLiteral("coalesceBtn"));
  QVERIFY(list);
  QVERIFY(toggle);
  QVERIFY(coalesceBtn);
  QTRY_COMPARE(list->model()->rowCount(), 2);

  coalesceBtn->click();
  toggle->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);

  auto *fileList = window.findChild<QListWidget *>(QStringLiteral("commitFileList"));
  auto *fileTabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("fileTabs"));
  QVERIFY(fileList);
  QVERIFY(fileTabs);
  const auto tabEditor = [fileTabs](int index) {
    return fileTabs->widget(index)->findChild<QPlainTextEdit *>(QStringLiteral("fileTabEditor"));
  };
  const auto clickFile = [fileList](int row) {
    QVERIFY(row >= 0);
    const QRect rect = fileList->visualItemRect(fileList->item(row));
    QTest::mouseClick(fileList->viewport(), Qt::LeftButton, Qt::NoModifier, rect.center());
    QApplication::processEvents();
  };

  // Newest commit first: tab 0 inherits that selection and opens beta.txt.
  QCOMPARE(list->currentIndex().row(), 0);
  QCOMPARE(fileList->count(), 1);
  QCOMPARE(fileList->item(0)->text(), QStringLiteral("beta.txt"));
  QCOMPARE(fileTabs->count(), 1);
  clickFile(0);
  QVERIFY(tabEditor(0)->toPlainText().contains(QStringLiteral("beta content")));

  // A new tab starts empty with the same selection, then moves to alpha.txt's
  // commit; switching the left list must not rewrite tab 0's selection.
  fileTabs->tabBar()->addButton()->click();
  QApplication::processEvents();
  QCOMPARE(fileTabs->count(), 2);
  QVERIFY(tabEditor(1)->toPlainText().isEmpty());
  // The new tab inherited the visible selection, so both tabs restore it.
  fileTabs->setCurrentIndex(0);
  QApplication::processEvents();
  QCOMPARE(list->currentIndex().row(), 0);
  fileTabs->setCurrentIndex(1);
  QApplication::processEvents();
  QCOMPARE(list->currentIndex().row(), 0);

  list->setCurrentIndex(list->model()->index(1, 0));
  QApplication::processEvents();
  QCOMPARE(fileList->count(), 1);
  QCOMPARE(fileList->item(0)->text(), QStringLiteral("alpha.txt"));
  clickFile(0);
  QVERIFY(tabEditor(1)->toPlainText().contains(QStringLiteral("alpha content")));
  QCOMPARE(fileTabs->count(), 2);

  // Tab 0 comes back to its own commit (beta), tab 1 to alpha.
  fileTabs->setCurrentIndex(0);
  QApplication::processEvents();
  QCOMPARE(list->currentIndex().row(), 0);
  QCOMPARE(fileList->item(0)->text(), QStringLiteral("beta.txt"));
  QVERIFY(tabEditor(0)->toPlainText().contains(QStringLiteral("beta content")));

  fileTabs->setCurrentIndex(1);
  QApplication::processEvents();
  QCOMPARE(list->currentIndex().row(), 1);
  QCOMPARE(fileList->item(0)->text(), QStringLiteral("alpha.txt"));
  QVERIFY(tabEditor(1)->toPlainText().contains(QStringLiteral("alpha content")));
  QCOMPARE(fileTabs->count(), 2);
}

void GitGuiTest::fileRowsLeadWithTheCommitMessageAndColourByName() {
  MainWindow window(m_repoDir, QStringLiteral("**/*osd*.py"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  QVERIFY(listView);
  QTRY_VERIFY(listView->model()->rowCount() >= 4);

  const QAbstractItemModel *model = listView->model();
  ExposedGitItemDelegate delegate;
  QStyleOptionViewItem option;
  option.font = QApplication::font();
  option.state = QStyle::State_Enabled;
  option.widget = listView;

  const auto optionsForRow = [&](int row) {
    return delegate.extractOptions(option, model->index(row, 0));
  };

  // Rows for **/*osd*.py: 2 and 3 are the two files of the root commit.
  const CommonUi::StandardListItemOptions first = optionsForRow(2);
  const CommonUi::StandardListItemOptions sameCommit = optionsForRow(3);
  const CommonUi::StandardListItemOptions otherCommit = optionsForRow(1);
  const QModelIndex firstIndex = model->index(2, 0);

  // One line per row, with the commit message first in a smaller font and the
  // file name after it.
  QVERIFY(!first.subtitleOnSecondLine);
  QCOMPARE(first.height, 30);
  QVERIFY(first.titlePointSize < first.subtitlePointSize);

  const QString subject = firstIndex.data(GitItemDelegate::CommitSubjectRole).toString();
  QVERIFY(subject.size() > 16);
  QCOMPARE(first.title, subject.left(16) + QChar(0x2026));
  QCOMPARE(first.subtitle, firstIndex.data(GitItemDelegate::FilePathRole).toString());

  // The status label stays at the end of the line.
  QCOMPARE(first.trailingText, QStringLiteral("ADDED"));

  // The file name colour is valid and shared by files of one commit, and the
  // message column lines them up.
  QVERIFY(first.subtitleColor.isValid());
  QCOMPARE(first.subtitleColor, sameCommit.subtitleColor);
  QCOMPARE(first.title, sameCommit.title);
  // A different commit hashes into its own shade of the shared tag palette.
  // (The palette has a finite number of hues, so inequality is not asserted.)
  QVERIFY(otherCommit.subtitleColor.isValid());

  QFont titleFont = option.font;
  titleFont.setPointSize(first.titlePointSize);
  QFont sameCommitTitleFont = option.font;
  sameCommitTitleFont.setPointSize(sameCommit.titlePointSize);
  QCOMPARE(QFontMetrics(titleFont).horizontalAdvance(first.title),
           QFontMetrics(sameCommitTitleFont).horizontalAdvance(sameCommit.title));
}

void GitGuiTest::uncommittedChangesLeadTheListAndDiffAgainstHead() {
  // Stage one edit, then change the same file again without staging, and add
  // an untracked file: the row must show HEAD -> working tree, both edits
  // merged, as a single change.
  QVERIFY(writeFile(QStringLiteral("bin/app-watcher.sh"), "#!/bin/sh\necho staged\n"));
  QVERIFY(runGit({QStringLiteral("add"), QStringLiteral("bin/app-watcher.sh")}));
  QVERIFY(
      writeFile(QStringLiteral("bin/app-watcher.sh"), "#!/bin/sh\necho staged\necho unstaged\n"));
  QVERIFY(writeFile(QStringLiteral("notes/untracked.md"), "hello untracked\n"));

  const auto cleanup = qScopeGuard([this]() {
    runGit({QStringLiteral("reset"), QStringLiteral("--quiet"), QStringLiteral("HEAD"),
            QStringLiteral("--"), QStringLiteral("bin/app-watcher.sh")});
    runGit(
        {QStringLiteral("checkout"), QStringLiteral("--"), QStringLiteral("bin/app-watcher.sh")});
    QFile::remove(m_repoDir + QStringLiteral("/notes/untracked.md"));
  });

  MainWindow window(m_repoDir, QStringLiteral("**/*"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *diffView = window.findChild<DiffView *>(QStringLiteral("diffView"));
  QVERIFY(listView);
  QVERIFY(diffView);
  QTRY_COMPARE(listView->model()->rowCount(), 8); // 6 history rows + 2 uncommitted

  const QAbstractItemModel *model = listView->model();
  // The uncommitted rows are the first entries, and only those.
  QVERIFY(model->index(0, 0).data(GitItemDelegate::WorkingTreeRole).toBool());
  QVERIFY(model->index(1, 0).data(GitItemDelegate::WorkingTreeRole).toBool());
  QVERIFY(!model->index(2, 0).data(GitItemDelegate::WorkingTreeRole).toBool());

  const auto rowForPath = [&](const QString &path) {
    for (int row = 0; row < model->rowCount(); ++row) {
      const QModelIndex index = model->index(row, 0);
      if (index.data(GitItemDelegate::WorkingTreeRole).toBool() &&
          index.data(GitItemDelegate::FilePathRole).toString() == path) {
        return row;
      }
    }
    return -1;
  };

  const int watcherRow = rowForPath(QStringLiteral("bin/app-watcher.sh"));
  const int untrackedRow = rowForPath(QStringLiteral("notes/untracked.md"));
  QVERIFY(watcherRow >= 0);
  QVERIFY(untrackedRow >= 0);
  QCOMPARE(model->index(watcherRow, 0).data(GitItemDelegate::StatusRole).toChar(), QChar('M'));
  QCOMPARE(model->index(untrackedRow, 0).data(GitItemDelegate::StatusRole).toChar(), QChar('A'));

  listView->setCurrentIndex(model->index(watcherRow, 0));
  QApplication::processEvents();
  const QString stagedAndUnstaged = diffView->plainText();
  QVERIFY(stagedAndUnstaged.contains(QStringLiteral("+echo staged")));
  QVERIFY(stagedAndUnstaged.contains(QStringLiteral("+echo unstaged")));

  listView->setCurrentIndex(model->index(untrackedRow, 0));
  QApplication::processEvents();
  const QString untrackedDiff = diffView->plainText();
  QCOMPARE(diffView->sectionLabelAt(0), QStringLiteral("notes/untracked.md"));
  QVERIFY(!untrackedDiff.contains(QStringLiteral("new file mode")));
  QVERIFY(untrackedDiff.contains(QStringLiteral("+hello untracked")));

  // The same split holds in the per-commit view, as one leading group.
  auto *coalesceBtn = window.findChild<QPushButton *>(QStringLiteral("coalesceBtn"));
  QVERIFY(coalesceBtn);
  coalesceBtn->click();
  QApplication::processEvents();
  QCOMPARE(listView->model()->rowCount(), 4); // 3 history commits + uncommitted
  const QModelIndex firstGroup = listView->model()->index(0, 0);
  QVERIFY(firstGroup.data(GitItemDelegate::WorkingTreeRole).toBool());
  QCOMPARE(firstGroup.data(GitItemDelegate::FileCountRole).toInt(), 2);
  QVERIFY(diffView->plainText().contains(QStringLiteral("+echo staged")));
  QVERIFY(diffView->plainText().contains(QStringLiteral("+hello untracked")));
}

/// `git log --all --full-history` plus `git status` take seconds on a large
/// repository. startSearch must return before either finishes, or the window
/// stops painting for the whole search (the freeze this test guards against).
void GitGuiTest::searchRunsOffTheGuiThread() {
  MainWindow window(m_repoDir, QStringLiteral("**/*"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  QVERIFY(listView);
  QTRY_COMPARE(listView->model()->rowCount(), 6);

  QSignalSpy finished(&window, &MainWindow::searchFinished);
  QVERIFY(finished.isValid());
  window.startSearch();
  // Nothing may have run inline: the rows arrive on the event loop.
  QCOMPARE(finished.count(), 0);
  QTRY_COMPARE(finished.count(), 1);
}

void GitGuiTest::workingTreeChangesAppearInRealTime() {
  MainWindow window(m_repoDir, QStringLiteral("**/*"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  QVERIFY(listView);
  QTRY_COMPARE(listView->model()->rowCount(), 6);

  const auto cleanup = qScopeGuard([this]() {
    runGit({QStringLiteral("checkout"), QStringLiteral("--"), QStringLiteral("src/main.rs")});
  });

  QVERIFY(
      writeFile(QStringLiteral("src/main.rs"), "fn main() { println!(\"edited externally\"); }\n"));

  // No refresh call, no search: the watcher notices the edit and the row
  // appears on its own.
  QTRY_VERIFY_WITH_TIMEOUT(listView->model()->rowCount() == 7, 5000);
  const QModelIndex first = listView->model()->index(0, 0);
  QVERIFY(first.data(GitItemDelegate::WorkingTreeRole).toBool());
  QCOMPARE(first.data(GitItemDelegate::FilePathRole).toString(), QStringLiteral("src/main.rs"));
  QCOMPARE(first.data(GitItemDelegate::StatusRole).toChar(), QChar('M'));

  QVERIFY(
      runGit({QStringLiteral("checkout"), QStringLiteral("--"), QStringLiteral("src/main.rs")}));
  QTRY_VERIFY_WITH_TIMEOUT(listView->model()->rowCount() == 6, 5000);

  // A new untracked file at the repository root is a change too, and the
  // uncommitted rows carry a red wash that keeps them apart from history.
  QVERIFY(writeFile(QStringLiteral("root-untracked.txt"), "new\n"));
  QTRY_VERIFY_WITH_TIMEOUT(listView->model()->rowCount() == 7, 5000);
  const QModelIndex untracked = listView->model()->index(0, 0);
  QVERIFY(untracked.data(GitItemDelegate::WorkingTreeRole).toBool());
  QCOMPARE(untracked.data(GitItemDelegate::FilePathRole).toString(),
           QStringLiteral("root-untracked.txt"));
  QCOMPARE(untracked.data(GitItemDelegate::StatusRole).toChar(), QChar('A'));

  ExposedGitItemDelegate delegate;
  QStyleOptionViewItem option;
  option.font = QApplication::font();
  option.widget = listView;
  option.state = QStyle::State_Enabled;
  option.rect = listView->visualRect(untracked);
  const CommonUi::StandardListItemOptions untrackedOptions =
      delegate.extractOptions(option, untracked);
  QVERIFY(untrackedOptions.background.isValid());
  QVERIFY(untrackedOptions.background.red() > untrackedOptions.background.blue());

  QVERIFY(QFile::remove(m_repoDir + QStringLiteral("/root-untracked.txt")));
  QTRY_VERIFY_WITH_TIMEOUT(listView->model()->rowCount() == 6, 5000);
}

void GitGuiTest::editModeEditsTheSelectedWorkingTreeFile() {
  const QString relPath = QStringLiteral("docs/edit_me.txt");
  QVERIFY(writeFile(relPath, "alpha\nbeta\n"));
  MainWindow window(m_repoDir, QStringLiteral("**/edit_me.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  QVERIFY(list);
  QTRY_VERIFY(list->model()->rowCount() > 0);
  list->setCurrentIndex(list->model()->index(0, 0));
  QApplication::processEvents();

  auto *editBtn = window.findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(editBtn);
  QVERIFY(editBtn->isEnabled());
  // Edit file in the diff view switches to the content view; enter the
  // full-window editor directly to exercise that mode.
  window.setViewMode(MainWindow::ViewMode::Edit);
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Edit);

  auto *pane = window.findChild<FileEditorPane *>();
  QVERIFY(pane);
  QVERIFY(pane->isVisible());
  QCOMPARE(pane->filePath(),
           QFileInfo(m_repoDir + QStringLiteral("/") + relPath).absoluteFilePath());
  CommonUi::CodeTextEdit *editor = pane->editor();
  QVERIFY(!editor->isReadOnly());
  QCOMPARE(editor->toPlainText(), QStringLiteral("alpha\nbeta\n"));

  editor->moveCursor(QTextCursor::End);
  editor->insertPlainText(QStringLiteral("gamma\n"));
  QVERIFY(pane->isDirty());
  QVERIFY(pane->save());
  QVERIFY(!pane->isDirty());

  QFile saved(m_repoDir + QStringLiteral("/") + relPath);
  QVERIFY(saved.open(QIODevice::ReadOnly));
  QCOMPARE(saved.readAll(), QByteArray("alpha\nbeta\ngamma\n"));

  // Undo goes through the editor's own shortcut and stack, and puts the buffer
  // back in the dirty state it had before the save.
  keyClickWithModifiers(editor, Qt::Key_Z, Qt::ControlModifier);
  QVERIFY(pane->isDirty());
  QCOMPARE(editor->toPlainText(), QStringLiteral("alpha\nbeta\n"));

  // Ctrl+F inside the editor is the editor component's own find popup; Escape
  // hands the keyboard back to the buffer.
  editor->setFocus();
  QApplication::processEvents();
  keyClickWithModifiers(editor, Qt::Key_F, Qt::ControlModifier);
  QApplication::processEvents();
  auto *editorFindBar = editor->findChild<CommonUi::FindBar *>();
  QVERIFY(editorFindBar);
  QVERIFY(editorFindBar->isVisible());
  QCOMPARE(editorFindBar->target(), static_cast<QPlainTextEdit *>(editor));
  auto *findEdit = editorFindBar->findChild<QLineEdit *>(QStringLiteral("findEdit"));
  QVERIFY(findEdit);
  findEdit->setText(QStringLiteral("beta"));
  QTRY_COMPARE_WITH_TIMEOUT(editorFindBar->matchCount(), 1, 2000);
  QTest::keyClick(findEdit, Qt::Key_Escape);
  QApplication::processEvents();
  QVERIFY(!editorFindBar->isVisible());
  QVERIFY(editor->hasFocus());

  editBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Diff);
  QVERIFY(!pane->isVisible());

  // The same popup works over the read-only diff view when one of its sections
  // has focus; the window's bar stays the one that handles non-editor text.
  auto *diffView = window.findChild<DiffView *>(QStringLiteral("diffView"));
  QVERIFY(diffView);
  QVERIFY(diffView->firstEditor());
  QTest::mouseClick(diffView->firstEditor()->viewport(), Qt::LeftButton);
  QApplication::processEvents();
  keyClickWithModifiers(diffView->firstEditor(), Qt::Key_F, Qt::ControlModifier);
  QApplication::processEvents();
  CommonUi::FindBar *paneFindBar = nullptr;
  for (auto *bar : window.findChildren<CommonUi::FindBar *>()) {
    if (bar->target() == static_cast<QPlainTextEdit *>(diffView->firstEditor())) {
      paneFindBar = bar;
      break;
    }
  }
  QVERIFY(paneFindBar);
  QVERIFY(paneFindBar->isVisible());
  QCOMPARE(paneFindBar->target(), static_cast<QPlainTextEdit *>(diffView->firstEditor()));
  paneFindBar->closeBar();
  QVERIFY(!editorFindBar->isVisible());

  QVERIFY(QFile::remove(m_repoDir + QStringLiteral("/") + relPath));
  QVERIFY(QDir(m_repoDir).rmdir(QStringLiteral("docs")));
  window.startSearch();
}

void GitGuiTest::editModeDropsHeaderChromeAndCopyPathButton() {
  const QString relPath = QStringLiteral("docs/chrome.txt");
  QVERIFY(writeFile(relPath, "chrome\n"));
  MainWindow window(m_repoDir, QStringLiteral("**/chrome.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  QVERIFY(list);
  QTRY_VERIFY(list->model()->rowCount() > 0);
  const QModelIndex first = list->model()->index(0, 0);
  list->selectionModel()->select(first,
                                 QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  QApplication::processEvents();

  auto *editBtn = window.findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(editBtn);
  QVERIFY(editBtn->isEnabled());
  // Edit file in the diff view switches to the content view; enter the
  // full-window editor directly to exercise that mode.
  window.setViewMode(MainWindow::ViewMode::Edit);
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Edit);

  auto *pane = window.findChild<FileEditorPane *>();
  QVERIFY(pane);
  QVERIFY(pane->isVisible());
  // The editor itself is the whole pane: no path line, save/revert buttons or
  // hint label above it.
  for (const QString &name : {QStringLiteral("fileEditorPath"), QStringLiteral("fileEditorState"),
                              QStringLiteral("fileEditorHint"), QStringLiteral("fileEditorSave"),
                              QStringLiteral("fileEditorRevert")}) {
    QVERIFY2(!pane->findChild<QWidget *>(name), qPrintable(name));
  }
  // Paths are selectable text, so there is no Copy Path button to maintain,
  // and the white title is the reveal action instead of a Dolphin button.
  QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("copyPathBtn")));
  QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("openInDolphinBtn")));
  auto *title = window.findChild<QLabel *>(QStringLiteral("fileTitleLabel"));
  QVERIFY(title);
  QVERIFY(title->text().contains(QStringLiteral("<a href=\"reveal\"")));
  QCOMPARE(title->cursor().shape(), Qt::PointingHandCursor);

  editBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Diff);

  QVERIFY(QFile::remove(m_repoDir + QStringLiteral("/") + relPath));
  QVERIFY(QDir(m_repoDir).rmdir(QStringLiteral("docs")));
  window.startSearch();
}

void GitGuiTest::editModeTogglesWrapAndMarksDirtyRows() {
  const QString relPath = QStringLiteral("wrap_me.txt");
  QVERIFY(writeFile(relPath, "line\n"));
  MainWindow window(m_repoDir, QStringLiteral("**/wrap_me.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  QVERIFY(list);
  QTRY_VERIFY(list->model()->rowCount() > 0);
  const auto rowFor = [list, &relPath]() {
    for (int row = 0; row < list->model()->rowCount(); ++row) {
      const QModelIndex index = list->model()->index(row, 0);
      if (index.data(GitItemDelegate::FilePathRole).toString() == relPath) {
        return index;
      }
    }
    return QModelIndex();
  };
  const QModelIndex first = rowFor();
  QVERIFY(first.isValid());
  list->selectionModel()->select(first,
                                 QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  QApplication::processEvents();

  auto *editBtn = window.findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(editBtn);
  QVERIFY(editBtn->isEnabled());
  // Edit file in the diff view switches to the content view; enter the
  // full-window editor directly to exercise that mode.
  window.setViewMode(MainWindow::ViewMode::Edit);
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Edit);

  auto *pane = window.findChild<FileEditorPane *>();
  QVERIFY(pane);
  auto *historyBtn = window.findChild<QPushButton *>(QStringLiteral("historyBtn"));
  QVERIFY(historyBtn);
  QVERIFY(historyBtn->isVisible());
  historyBtn->click();
  QVERIFY(pane->historyVisible());
  QVERIFY(historyBtn->isChecked());
  historyBtn->click();
  QVERIFY(!pane->historyVisible());

  auto *editor = pane->editor();
  editor->setFocus();
  QApplication::processEvents();
  QCOMPARE(editor->lineWrapMode(), QPlainTextEdit::NoWrap);
  keyClickWithModifiers(editor, Qt::Key_Z, Qt::AltModifier);
  QCOMPARE(editor->lineWrapMode(), QPlainTextEdit::WidgetWidth);
  keyClickWithModifiers(editor, Qt::Key_Z, Qt::AltModifier);
  QCOMPARE(editor->lineWrapMode(), QPlainTextEdit::NoWrap);

  auto *dot = pane->findChild<QWidget *>(QStringLiteral("fileEditorDirtyDot"));
  QVERIFY(dot);
  QVERIFY(dot->isHidden());
  editor->moveCursor(QTextCursor::End);
  editor->insertPlainText(QStringLiteral("changed\n"));
  QVERIFY(pane->isDirty());
  QVERIFY(dot->isVisible());
  QVERIFY(rowFor().data(GitItemDelegate::DirtyRole).toBool());

  QVERIFY(pane->save());
  QVERIFY(!pane->isDirty());
  QVERIFY(dot->isHidden());
  QTRY_VERIFY(!rowFor().data(GitItemDelegate::DirtyRole).toBool());

  QVERIFY(QFile::remove(m_repoDir + QStringLiteral("/") + relPath));
  editBtn->click();
  window.startSearch();
}

void GitGuiTest::editorSavesThroughSymlinksAndKeepsLineEndings() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString target = dir.path() + QStringLiteral("/target.txt");
  const QString link = dir.path() + QStringLiteral("/link.txt");

  QFile targetFile(target);
  QVERIFY(targetFile.open(QIODevice::WriteOnly));
  targetFile.write("\xEF\xBB\xBFone\r\ntwo\r\n");
  targetFile.close();
  QVERIFY(QFile::link(target, link));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(link, &error), qPrintable(error));
  QCOMPARE(pane.filePath(), QFileInfo(link).absoluteFilePath());
  QCOMPARE(pane.targetPath(), QFileInfo(target).canonicalFilePath());
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("one\ntwo\n"));

  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("three\n"));
  QVERIFY(pane.save());

  // Saving writes through the link and leaves it a link: the byte order mark
  // and the file's CRLF endings both survive.
  QVERIFY(QFileInfo(link).isSymLink());
  QFile saved(target);
  QVERIFY(saved.open(QIODevice::ReadOnly));
  QCOMPARE(saved.readAll(), QByteArray("\xEF\xBB\xBFone\r\ntwo\r\nthree\r\n"));

  // A binary file is refused rather than rewritten.
  const QString binary = dir.path() + QStringLiteral("/binary.bin");
  QFile bin(binary);
  QVERIFY(bin.open(QIODevice::WriteOnly));
  bin.write("a\0b", 3);
  bin.close();
  QVERIFY(!pane.openFile(binary, &error));
  QVERIFY(!error.isEmpty());
}

void GitGuiTest::editorReloadsExternalChangesOnlyWhileClean() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/watched.txt");
  const auto writeDisk = [&path](const QByteArray &bytes) {
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      return false;
    }
    return out.write(bytes) == bytes.size();
  };
  QVERIFY(writeDisk("first\n"));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));

  QVERIFY(writeDisk("second\n"));
  QTRY_COMPARE_WITH_TIMEOUT(pane.editor()->toPlainText(), QStringLiteral("second\n"), 3000);
  QVERIFY(!pane.isExternalDiffVisible());

  // Unsaved edits win: the disk version is compared in the overlay instead of
  // being forced over the buffer.
  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("local\n"));
  QVERIFY(writeDisk("third\n"));
  QTRY_VERIFY_WITH_TIMEOUT(pane.isExternalDiffVisible(), 3000);
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("second\nlocal\n"));
  QVERIFY(pane.isDirty());
}

void GitGuiTest::editorShowsLiveExternalDiffWhileDirty() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/live.txt");
  const auto writeDisk = [&path](const QByteArray &bytes) {
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      return false;
    }
    return out.write(bytes) == bytes.size();
  };
  const auto readDisk = [&path]() {
    QFile in(path);
    return in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray();
  };
  QVERIFY(writeDisk("first\nsecond\n"));

  FileEditorPane pane;
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));

  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("local\n"));
  QVERIFY(pane.isDirty());

  QVERIFY(writeDisk("external\nsecond\n"));
  QTRY_VERIFY_WITH_TIMEOUT(pane.isExternalDiffVisible(), 3000);
  QString diff = pane.externalDiffText();
  QVERIFY(diff.contains(QStringLiteral("--- editor (unsaved)")));
  QVERIFY(diff.contains(QStringLiteral("+++ file on disk")));
  QVERIFY(diff.contains(QStringLiteral("+external")));
  QVERIFY(diff.contains(QStringLiteral("-local")));
  QVERIFY(diff.contains(QStringLiteral(" second")));

  // Live: the diff follows the buffer, and follows the file changing again.
  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("typed\n"));
  QVERIFY(pane.externalDiffText().contains(QStringLiteral("-typed")));
  QVERIFY(writeDisk("again\n"));
  QTRY_VERIFY_WITH_TIMEOUT(pane.externalDiffText().contains(QStringLiteral("+again")), 3000);

  // Dismissing is not consent: Ctrl+S still refuses the stale overwrite and
  // brings the diff back.
  QSignalSpy statusSpy(&pane, &FileEditorPane::statusMessage);
  pane.dismissExternalDiff();
  QVERIFY(!pane.isExternalDiffVisible());
  QVERIFY(!pane.save());
  QVERIFY(pane.isExternalDiffVisible());
  QVERIFY(statusSpy.count() > 0);
  QVERIFY(statusSpy.last().at(0).toString().contains(QStringLiteral("changed on disk")));
  QCOMPARE(readDisk(), QByteArray("again\n"));
  QVERIFY(pane.isDirty());

  // Overwriting is explicit and saves exactly the buffer.
  QVERIFY(pane.saveOverDisk());
  QVERIFY(!pane.isDirty());
  QVERIFY(!pane.isExternalDiffVisible());
  QCOMPARE(readDisk(), QByteArray("first\nsecond\nlocal\ntyped\n"));
}

void GitGuiTest::editorHistoryTracksSavesUndoRedoAndReloads() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/history.txt");
  const auto writeDisk = [&path](const QByteArray &bytes) {
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      return false;
    }
    return out.write(bytes) == bytes.size();
  };
  QVERIFY(writeDisk("one\n"));

  FileEditorPane pane;
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  QCOMPARE(pane.historyCount(), 1);
  QCOMPARE(pane.historyLabelAt(0), QStringLiteral("Opened"));
  // The baseline is a reference only, never a whole-file addition block.
  QVERIFY(pane.historyDiffAt(0).contains(QStringLiteral("Opened history.txt")));
  QVERIFY(!pane.historyDiffAt(0).contains(QStringLiteral("+one")));

  auto *editor = pane.editor();
  editor->moveCursor(QTextCursor::End);
  editor->insertPlainText(QStringLiteral("two\n"));
  QVERIFY(pane.save());
  QCOMPARE(pane.historyCount(), 2);
  QCOMPARE(pane.historyLabelAt(1), QStringLiteral("Saved"));
  QVERIFY(pane.historyDiffAt(1).contains(QStringLiteral("+two")));

  // Undo and redo show up as their own saved versions, so the history panel
  // proves the text widget's stacks actually work.
  keyClickWithModifiers(editor, Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(editor->toPlainText(), QStringLiteral("one\n"));
  QVERIFY(pane.save());
  QCOMPARE(pane.historyCount(), 3);
  QVERIFY(pane.historyDiffAt(2).contains(QStringLiteral("-two")));

  keyClickWithModifiers(editor, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
  QCOMPARE(editor->toPlainText(), QStringLiteral("one\ntwo\n"));
  QVERIFY(pane.save());
  QCOMPARE(pane.historyCount(), 4);
  QVERIFY(pane.historyDiffAt(3).contains(QStringLiteral("+two")));

  QVERIFY(writeDisk("external\n"));
  QTRY_COMPARE_WITH_TIMEOUT(pane.historyCount(), 5, 3000);
  QCOMPARE(pane.historyLabelAt(4), QStringLiteral("Reloaded (external)"));
  QVERIFY(pane.historyDiffAt(4).contains(QStringLiteral("+external")));

  // The panel is a splitter pane to the right of the editor, using the shared
  // GripSplitter from libs/common-qt.
  QVERIFY(!pane.historyVisible());
  pane.toggleHistory();
  QVERIFY(pane.historyVisible());
  auto *splitter = pane.findChild<QSplitter *>(QStringLiteral("fileEditorSplitter"));
  QVERIFY(splitter);
  QVERIFY(dynamic_cast<CommonUi::GripSplitter *>(splitter));
  QCOMPARE(splitter->orientation(), Qt::Horizontal);
  QCOMPARE(splitter->count(), 2);
  QVERIFY(!splitter->widget(1)->isHidden());
  QCOMPARE(splitter->widget(1)->objectName(), QStringLiteral("fileEditorHistoryPanel"));

  auto *list = pane.findChild<QListWidget *>(QStringLiteral("fileEditorHistoryList"));
  QVERIFY(list);
  QCOMPARE(list->count(), 5);
  QCOMPARE(list->currentRow(), 4);
  auto *diff = pane.findChild<QPlainTextEdit *>(QStringLiteral("fileEditorHistoryDiff"));
  QVERIFY(diff);
  QVERIFY(diff->toPlainText().contains(QStringLiteral("+external")));

  // Added lines and removed lines are visually distinguished by different ink.
  QApplication::processEvents();
  QColor addedColor;
  QColor removedColor;
  for (QTextBlock block = diff->document()->begin(); block.isValid(); block = block.next()) {
    const QString text = block.text();
    if (!text.startsWith(QLatin1Char('+')) && !text.startsWith(QLatin1Char('-'))) {
      continue;
    }
    const QTextLayout *layout = block.layout();
    if (!layout) {
      continue;
    }
    for (const QTextLayout::FormatRange &range : layout->formats()) {
      const QColor color = range.format.foreground().color();
      if (!color.isValid()) {
        continue;
      }
      if (text.startsWith(QLatin1Char('+'))) {
        addedColor = color;
      } else {
        removedColor = color;
      }
    }
  }
  QVERIFY(addedColor.isValid());
  QVERIFY(removedColor.isValid());
  QVERIFY(addedColor != removedColor);
}

void GitGuiTest::workingTreeFilesMatchTheSameWildcardsAsHistory() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/a.md"), "one\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(
      runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("notes")}));
  // Uncommitted, and nested below the directory the search names.
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/sub/b.md"), "two\n"));

  MainWindow window(repo, QStringLiteral("notes"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  QVERIFY(list);
  QTRY_COMPARE(list->model()->rowCount(), 2);

  bool foundUncommitted = false;
  for (int row = 0; row < list->model()->rowCount(); ++row) {
    const QModelIndex index = list->model()->index(row, 0);
    if (index.data(GitItemDelegate::WorkingTreeRole).toBool() &&
        index.data(GitItemDelegate::FilePathRole).toString() == QStringLiteral("notes/sub/b.md")) {
      foundUncommitted = true;
    }
  }
  QVERIFY(foundUncommitted);
}

void GitGuiTest::editorKeepsNonUtf8BytesAndEncoding() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/latin1.txt");
  const QByteArray original = QByteArray("caf") + QByteArray(1, static_cast<char>(0xE9)) +
                              "\r\nna" + QByteArray(1, static_cast<char>(0xEF)) + "ve\r\n";
  QVERIFY(writeBytesAt(path, original));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("caf\u00E9\nna\u00EFve\n"));

  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("added\n"));
  QVERIFY(pane.isDirty());
  QVERIFY(pane.save());

  // Saving writes Latin-1 again: the untouched bytes and the CRLF endings are
  // exactly what they were, and no U+FFFD replaced a byte.
  const QByteArray saved = readBytesAt(path);
  QVERIFY2(saved == original + "added\r\n", qPrintable(QString::fromLatin1(saved.toHex(' '))));
  QVERIFY(!saved.contains("\xEF\xBF\xBD"));
  QVERIFY(!pane.isDirty());
}

void GitGuiTest::editorClearsDirtyAfterUndoOnCrlfFile() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/crlf.txt");
  QVERIFY(writeBytesAt(path, "one\r\ntwo\r\n"));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("one\ntwo\n"));

  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("three\n"));
  QVERIFY(pane.isDirty());

  // Undoing back to the loaded text makes the buffer clean again: the baseline
  // is the LF-normalised text the editor holds, not the file's CRLF bytes.
  pane.editor()->undo();
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("one\ntwo\n"));
  QTRY_VERIFY_WITH_TIMEOUT(!pane.isDirty(), 3000);
  QVERIFY(!pane.isExternalDiffVisible());
}

void GitGuiTest::editorPreservesMixedLineEndings() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/mixed.txt");
  QVERIFY(writeBytesAt(path, "one\r\ntwo\nthree\r\n"));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("one\ntwo\nthree\n"));

  pane.editor()->setPlainText(QStringLiteral("one\nTWO\nthree\n"));
  QVERIFY(pane.isDirty());
  QVERIFY(pane.save());

  // Only the edited line is new; every other line keeps its own ending instead
  // of the whole file being rewritten to one kind.
  QCOMPARE(readBytesAt(path), QByteArray("one\r\nTWO\nthree\r\n"));
}

void GitGuiTest::editorHighlightsTheFileItOpened() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/script.py");
  QVERIFY(writeBytesAt(path, "def render():\n    return 'ql'\n"));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  QCOMPARE(pane.syntaxDefinitionName(), QStringLiteral("Python"));
}

void GitGuiTest::contentModeEditJsonPreservesNoBreakSpaces() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  const QString relPath = QStringLiteral("tvmaze_metadata.json");
  const QString path = repo + QLatin1Char('/') + relPath;

  // Match the reported large file and keep its no-break spaces in JSON values.
  QByteArray original = "{\n  \"shows\": [\n";
  constexpr int kShowCount = 1200;
  for (int i = 0; i < kShowCount; ++i) {
    if (i > 0) {
      original += ",\n";
    }
    original += QStringLiteral(
                    "    {\"name\":\"Series\u00A0with a long metadata title\",\"tvmaze_id\":")
                    .toUtf8();
    original += QByteArray::number(i);
    original += ",\"genres\":[\"Drama\",\"Mystery\"]}";
  }
  original += "\n  ]\n}\n";
  QVERIFY(original.size() > 100000);
  QVERIFY(writeBytesAt(path, original));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("seed")}));

  MainWindow window(repo, QStringLiteral("*.json"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *toggle = window.findChild<QPushButton *>(QStringLiteral("toggleModeBtn"));
  auto *editBtn = window.findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(list);
  QVERIFY(toggle);
  QVERIFY(editBtn);
  QTRY_COMPARE(list->model()->rowCount(), 1);

  toggle->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);
  auto *fileList = window.findChild<QListWidget *>(QStringLiteral("commitFileList"));
  auto *fileTabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("fileTabs"));
  QVERIFY(fileList);
  QVERIFY(fileTabs);
  QTRY_COMPARE(fileList->count(), 1);
  fileList->itemClicked(fileList->item(0));
  QApplication::processEvents();

  editBtn->click();
  QApplication::processEvents();
  QWidget *page = fileTabs->widget(0);
  QVERIFY(page);
  auto *pane = page->findChild<FileEditorPane *>();
  QVERIFY(pane);
  QVERIFY(pane->isVisible());
  QCOMPARE(pane->filePath(), QFileInfo(path).absoluteFilePath());

  QTRY_VERIFY_WITH_TIMEOUT(pane->editor()->toPlainText().contains(QStringLiteral("title")), 5000);
  QVERIFY(!pane->isDirty());
  QVERIFY(!window.hasUnsavedChanges());
  QVERIFY(editBtn->isHidden());
  QCOMPARE(readBytesAt(path), original);
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--short"),
                              QStringLiteral("--"), relPath}),
           QString());

  QVERIFY(pane->editor()->find(QStringLiteral("title")));
  pane->editor()->insertPlainText(QStringLiteral("label"));
  QVERIFY(pane->isDirty());
  QVERIFY(pane->save());
  QByteArray edited = original;
  const qsizetype title = edited.indexOf("title");
  QVERIFY(title >= 0);
  edited.replace(title, 5, "label");
  QCOMPARE(readBytesAt(path), edited);
  QVERIFY(!pane->isDirty());
}

void GitGuiTest::contentModeShowsEverySelectedFile() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/alpha.txt"), "alpha content\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/beta.txt"), "beta content\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("both")}));

  MainWindow window(repo, QStringLiteral("**/*.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *toggle = window.findChild<QPushButton *>(QStringLiteral("toggleModeBtn"));
  QVERIFY(list);
  QVERIFY(toggle);
  QTRY_COMPARE(list->model()->rowCount(), 2);

  toggle->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);

  list->selectionModel()->select(
      QItemSelection(list->model()->index(0, 0), list->model()->index(1, 0)),
      QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  QApplication::processEvents();

  // Content mode is the tabbed viewer: the selected files are listed, and each
  // one opens in the active tab.
  auto *content = window.findChild<QWidget *>(QStringLiteral("commitContentTabs"));
  auto *files = window.findChild<QListWidget *>(QStringLiteral("commitFileList"));
  auto *fileTabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("fileTabs"));
  QVERIFY(content);
  QVERIFY(content->isVisible());
  QVERIFY(files);
  QVERIFY(fileTabs);
  QTRY_COMPARE(files->count(), 2);
  QCOMPARE(fileTabs->count(), 1);

  // The mouse path is covered by the per-commit content test; here the click is
  // delivered through the list's own signal so a relayout mid-click cannot move
  // the target out from under the test.
  const auto clickFile = [files](int row) {
    files->itemClicked(files->item(row));
    QApplication::processEvents();
  };
  const auto tabText = [fileTabs](int index) {
    auto *editor = fileTabs->widget(index)->findChild<CommonUi::CodeTextEdit *>(
        QStringLiteral("fileTabEditor"));
    return editor ? editor->toPlainText() : QString();
  };

  clickFile(0);
  const QString first = tabText(0);
  QVERIFY2(first.contains(QStringLiteral("content")), qPrintable(first));

  // The + button makes room for the second file instead of replacing the first.
  auto *addButton = fileTabs->findChild<QToolButton *>(QStringLiteral("tabAddButton"));
  QVERIFY(addButton);
  QVERIFY(addButton->isVisible());
  addButton->click();
  QApplication::processEvents();
  QCOMPARE(fileTabs->count(), 2);
  clickFile(1);
  QCOMPARE(tabText(0), first);
  const QString both = tabText(0) + tabText(1);
  QVERIFY2(both.contains(QStringLiteral("alpha content")), qPrintable(both));
  QVERIFY2(both.contains(QStringLiteral("beta content")), qPrintable(both));
}

void GitGuiTest::contentModeEditFileOpensEditorInTheActiveTab() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/alpha.txt"), "alpha\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/beta.txt"), "beta\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("both")}));

  MainWindow window(repo, QStringLiteral("**/*.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *toggle = window.findChild<QPushButton *>(QStringLiteral("toggleModeBtn"));
  auto *editBtn = window.findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(list);
  QVERIFY(toggle);
  QVERIFY(editBtn);
  QTRY_COMPARE(list->model()->rowCount(), 2);

  toggle->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);

  auto *content = window.findChild<QWidget *>(QStringLiteral("commitContentTabs"));
  auto *fileList = window.findChild<QListWidget *>(QStringLiteral("commitFileList"));
  auto *fileTabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("fileTabs"));
  QVERIFY(content);
  QVERIFY(fileList);
  QVERIFY(fileTabs);

  list->selectionModel()->select(
      QItemSelection(list->model()->index(0, 0), list->model()->index(1, 0)),
      QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  QApplication::processEvents();
  QCOMPARE(fileList->count(), 2);

  const auto fileRow = [fileList](const QString &path) {
    for (int row = 0; row < fileList->count(); ++row) {
      if (fileList->item(row)->text() == path) {
        return row;
      }
    }
    return -1;
  };
  const auto listRow = [list](const QString &path) {
    for (int row = 0; row < list->model()->rowCount(); ++row) {
      const QModelIndex index = list->model()->index(row, 0);
      if (index.data(GitItemDelegate::FilePathRole).toString() == path) {
        return index;
      }
    }
    return QModelIndex();
  };
  const auto clickFile = [fileList](int row) {
    QVERIFY(row >= 0);
    const QRect rect = fileList->visualItemRect(fileList->item(row));
    QTest::mouseClick(fileList->viewport(), Qt::LeftButton, Qt::NoModifier, rect.center());
    QApplication::processEvents();
  };

  // The active tab shows beta.txt while the left list still has both files.
  clickFile(fileRow(QStringLiteral("beta.txt")));
  QCOMPARE(fileTabs->tabText(0), QStringLiteral("beta.txt"));

  // Narrowing the left list back to alpha.txt leaves the tab on beta.txt. Edit
  // file must edit the file the tab is showing, not the first selected row.
  const QModelIndex alpha = listRow(QStringLiteral("alpha.txt"));
  QVERIFY(alpha.isValid());
  list->setCurrentIndex(alpha);
  list->selectionModel()->select(alpha,
                                 QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  QApplication::processEvents();
  QCOMPARE(list->currentIndex().data(GitItemDelegate::FilePathRole).toString(),
           QStringLiteral("alpha.txt"));
  QCOMPARE(fileList->count(), 1);
  QCOMPARE(fileList->item(0)->text(), QStringLiteral("alpha.txt"));
  QCOMPARE(fileTabs->tabText(0), QStringLiteral("beta.txt"));

  editBtn->click();
  QApplication::processEvents();

  // Editing happens in the tab, not by replacing the content view with one
  // editor for the left selection.
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);
  QVERIFY(content->isVisible());
  QCOMPARE(fileTabs->count(), 1);
  QWidget *page = fileTabs->widget(0);
  QVERIFY(page);
  auto *pane = page->findChild<FileEditorPane *>();
  QVERIFY(pane);
  QVERIFY(pane->isVisible());
  QCOMPARE(pane->filePath(), QFileInfo(repo + QStringLiteral("/beta.txt")).absoluteFilePath());
  QVERIFY(!pane->editor()->isReadOnly());
  QCOMPARE(pane->editor()->toPlainText(), QStringLiteral("beta\n"));

  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("edited\n"));
  QVERIFY(pane->isDirty());
  QVERIFY(window.hasUnsavedChanges());
  QVERIFY(editBtn->isHidden());
  QVERIFY(pane->save());
  QCOMPARE(readBytesAt(repo + QStringLiteral("/beta.txt")), QByteArray("beta\nedited\n"));
  QCOMPARE(readBytesAt(repo + QStringLiteral("/alpha.txt")), QByteArray("alpha\n"));

  // Content tabs stay editable; the content/diff toggle never closes them.
  editBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);
  QVERIFY(content->isVisible());
  QVERIFY(pane->isVisible());
}

void GitGuiTest::contentModeFilesAreEditableAndOnlySaveOnCtrlS() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  const QString path = repo + QStringLiteral("/editable.txt");
  QVERIFY(writeBytesAt(path, "before\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("seed")}));

  MainWindow window(repo, QStringLiteral("editable.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *toggle = window.findChild<QPushButton *>(QStringLiteral("toggleModeBtn"));
  QVERIFY(list);
  QVERIFY(toggle);
  QTRY_COMPARE(list->model()->rowCount(), 1);
  toggle->click();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);

  auto *fileTabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("fileTabs"));
  QVERIFY(fileTabs);
  auto *pane = fileTabs->findChild<FileEditorPane *>(QStringLiteral("fileTabEditorPane"));
  QVERIFY(pane);
  QTRY_VERIFY(pane->editor()->toPlainText().contains(QStringLiteral("before")));
  QVERIFY(!pane->editor()->isReadOnly());
  QVERIFY(pane->editor()->whitespaceVisible());
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("after\n"));
  QVERIFY(pane->isDirty());
  QCOMPARE(readBytesAt(path), QByteArray("before\n"));
  QTest::qWait(500);
  QCOMPARE(readBytesAt(path), QByteArray("before\n"));

  pane->editor()->setFocus();
  keyClickWithModifiers(pane->editor(), Qt::Key_S, Qt::ControlModifier);
  QTRY_COMPARE_WITH_TIMEOUT(readBytesAt(path), QByteArray("before\nafter\n"), 5000);
  QVERIFY(!pane->isDirty());
  QVERIFY(!window.hasUnsavedChanges());
}

void GitGuiTest::contentModeDirtyTabAsksBeforeClosing() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  const QString relPath = QStringLiteral("src/main.rs");
  QVERIFY(writeBytesAt(repo + QStringLiteral("/") + relPath, "fn main() {}\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("seed")}));

  MainWindow window(repo, QStringLiteral("*.rs"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *toggle = window.findChild<QPushButton *>(QStringLiteral("toggleModeBtn"));
  auto *editBtn = window.findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  auto *fileList = window.findChild<QListWidget *>(QStringLiteral("commitFileList"));
  auto *fileTabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("fileTabs"));
  QVERIFY(list);
  QVERIFY(toggle);
  QVERIFY(editBtn);
  QVERIFY(fileList);
  QVERIFY(fileTabs);
  QTRY_VERIFY(list->model()->rowCount() > 0);

  toggle->click();
  QApplication::processEvents();
  fileList->itemClicked(fileList->item(0));
  QApplication::processEvents();
  editBtn->click();
  QApplication::processEvents();

  QWidget *page = fileTabs->widget(0);
  QVERIFY(page);
  auto *pane = page->findChild<FileEditorPane *>();
  QVERIFY(pane);
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("// dirty\n"));
  QVERIFY(pane->isDirty());
  QVERIFY(window.hasUnsavedChanges());

  QWidget *closeContainer = fileTabs->tabBar()->tabButton(0, QTabBar::RightSide);
  QVERIFY(closeContainer);
  auto *closeButton = closeContainer->findChild<QToolButton *>(QStringLiteral("tabCloseButton"));
  QVERIFY(closeButton);

  // Cancel keeps the tab and the buffer; the file was not touched.
  clickModalButton(QStringLiteral("unsavedCancelButton"), [&]() {
    QTest::mouseClick(closeButton, Qt::LeftButton);
  });
  QApplication::processEvents();
  QCOMPARE(fileTabs->count(), 1);
  QVERIFY(pane->isDirty());
  QCOMPARE(readBytesAt(repo + QStringLiteral("/") + relPath), QByteArray("fn main() {}\n"));

  // Discarding is explicit and lets the tab close without writing.
  clickModalButton(QStringLiteral("unsavedDiscardButton"), [&]() {
    QTest::mouseClick(closeButton, Qt::LeftButton);
  });
  QApplication::processEvents();
  QCOMPARE(fileTabs->count(), 0);
  QVERIFY(!window.hasUnsavedChanges());
  QCOMPARE(readBytesAt(repo + QStringLiteral("/") + relPath), QByteArray("fn main() {}\n"));
}

void GitGuiTest::diffModeEditFileOpensEditableContentTab() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/alpha.txt"), "alpha\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/beta.txt"), "beta\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("both")}));

  MainWindow window(repo, QStringLiteral("**/*.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *editBtn = window.findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(list);
  QVERIFY(editBtn);
  QTRY_COMPARE(list->model()->rowCount(), 2);
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Diff);

  list->selectionModel()->select(
      QItemSelection(list->model()->index(0, 0), list->model()->index(1, 0)),
      QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  QApplication::processEvents();

  // Edit file from the diff view opens the content view with its selected file
  // already loaded in an editable pane.
  editBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.currentViewMode(), MainWindow::ViewMode::Content);
  auto *content = window.findChild<QWidget *>(QStringLiteral("commitContentTabs"));
  auto *fileList = window.findChild<QListWidget *>(QStringLiteral("commitFileList"));
  auto *fileTabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("fileTabs"));
  QVERIFY(content);
  QVERIFY(content->isVisible());
  QVERIFY(fileList);
  QCOMPARE(fileList->count(), 2);
  QVERIFY(fileTabs);
  QVERIFY(fileTabs->count() > 0);
  QVERIFY(editBtn->isHidden());
  QVERIFY(!window.hasUnsavedChanges());

  QVERIFY(content->isVisible());
  QWidget *page = fileTabs->widget(fileTabs->currentIndex());
  QVERIFY(page);
  auto *pane = page->findChild<FileEditorPane *>();
  QVERIFY(pane);
  QVERIFY(pane->isVisible());
  QVERIFY(!pane->editor()->isReadOnly());
  QCOMPARE(QFileInfo(pane->filePath()).fileName(), fileTabs->tabText(fileTabs->currentIndex()));
}

void GitGuiTest::headerNamesTheFileTheEditorActuallyShows() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/a.txt"), "alpha\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/b.txt"), "beta\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("both")}));

  MainWindow window(repo, QStringLiteral("**/*.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *title = window.findChild<QLabel *>(QStringLiteral("fileTitleLabel"));
  auto *editBtn = window.findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(list);
  QVERIFY(title);
  QVERIFY(editBtn);
  QTRY_COMPARE(list->model()->rowCount(), 2);

  const auto rowFor = [list](const QString &path) {
    for (int row = 0; row < list->model()->rowCount(); ++row) {
      const QModelIndex index = list->model()->index(row, 0);
      if (index.data(GitItemDelegate::FilePathRole).toString() == path) {
        return index;
      }
    }
    return QModelIndex();
  };

  const QModelIndex alpha = rowFor(QStringLiteral("a.txt"));
  QVERIFY(alpha.isValid());
  list->setCurrentIndex(alpha);
  QApplication::processEvents();
  // The full-window editor is the mode whose header this test is about.
  window.setViewMode(MainWindow::ViewMode::Edit);
  QApplication::processEvents();

  auto *pane = window.findChild<FileEditorPane *>();
  QVERIFY(pane);
  QCOMPARE(pane->filePath(), QFileInfo(repo + QStringLiteral("/a.txt")).absoluteFilePath());
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("typed\n"));
  QVERIFY(pane->isDirty());

  // The click on b.txt cannot move the dirty buffer, so the header must keep
  // naming a.txt instead of the row that was clicked.
  const QModelIndex beta = rowFor(QStringLiteral("b.txt"));
  QVERIFY(beta.isValid());
  list->setCurrentIndex(beta);
  QApplication::processEvents();

  QCOMPARE(pane->filePath(), QFileInfo(repo + QStringLiteral("/a.txt")).absoluteFilePath());
  QVERIFY(pane->isDirty());
  QVERIFY(pane->editor()->toPlainText().contains(QStringLiteral("typed")));
  QVERIFY(title->text().contains(QStringLiteral("a.txt")));
  QVERIFY(!title->text().contains(QStringLiteral("b.txt")));
}

void GitGuiTest::closingADirtyTabAsksFirst() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/src/main.rs"), "fn main() {}\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("seed")}));

  QVERIFY(OpenRepositories().save({}));
  GitGuiWindow window(repo, QStringLiteral("*.rs"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QCOMPARE(window.tabCount(), 3);
  auto *tabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(tabs);
  tabs->setCurrentIndex(2);

  MainWindow *view = window.tabAt(2);
  QVERIFY(view);
  auto *list = view->findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *editBtn = view->findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(list);
  QVERIFY(editBtn);
  QTRY_VERIFY(list->model()->rowCount() > 0);
  list->setCurrentIndex(list->model()->index(0, 0));
  QApplication::processEvents();
  // Enter the full-window editor directly; Edit file in the diff view only
  // switches to the content view now.
  view->setViewMode(MainWindow::ViewMode::Edit);
  QApplication::processEvents();

  auto *pane = view->findChild<FileEditorPane *>();
  QVERIFY(pane);
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("dirty\n"));
  QVERIFY(pane->isDirty());

  QVERIFY2(tabs->tabText(2).startsWith(QStringLiteral("*")), qPrintable(tabs->tabText(2)));

  // The marker survives leaving edit mode, where the buffer is still held but
  // the editor (and its dot) is hidden.
  editBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.tabAt(2)->currentViewMode(), MainWindow::ViewMode::Diff);
  QVERIFY(tabs->tabText(2).startsWith(QStringLiteral("*")));

  // Cancel keeps the window, the tab and the buffer.
  bool closed = true;
  clickModalButton(QStringLiteral("unsavedCancelButton"), [&]() {
    closed = window.close();
  });
  QVERIFY(!closed);
  QCOMPARE(window.tabCount(), 3);
  QVERIFY(pane->isDirty());
  QVERIFY(window.isVisible());

  // The tab's own close button asks too.
  clickModalButton(QStringLiteral("unsavedCancelButton"), [&]() {
    window.closeTab(2);
  });
  QCOMPARE(window.tabCount(), 3);
  QVERIFY(pane->isDirty());

  // Nothing was written to disk without consent.
  QCOMPARE(readBytesAt(repo + QStringLiteral("/src/main.rs")), QByteArray("fn main() {}\n"));

  // A draft kept for a termination signal must not survive an explicit discard.
  pane->saveRecoveryDraft();
  RecoveryDrafts::Draft draft;
  QVERIFY(RecoveryDrafts::read(pane->filePath(), &draft));

  // Discarding is explicit and then the window closes.
  closed = false;
  clickModalButton(QStringLiteral("unsavedDiscardButton"), [&]() {
    closed = window.close();
  });
  QVERIFY(closed);
  QVERIFY(!window.isVisible());
  QVERIFY(!RecoveryDrafts::read(pane->filePath(), &draft));
}

void GitGuiTest::editorAsksBeforeReloadingOverUnsavedEdits() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/reload.txt");
  QVERIFY(writeBytesAt(path, "disk content\n"));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("typed\n"));
  QVERIFY(pane.isDirty());

  // Cancel leaves the buffer and its undo stack alone.
  clickModalButton(QStringLiteral("confirmActionCancelButton"), [&]() { pane.revert(); });
  QVERIFY(pane.isDirty());
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("disk content\ntyped\n"));
  pane.editor()->undo();
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("disk content\n"));

  // Confirming replaces the buffer with the file.
  pane.editor()->redo();
  QVERIFY(pane.isDirty());
  clickModalButton(QStringLiteral("confirmActionButton"), [&]() { pane.revert(); });
  QVERIFY(!pane.isDirty());
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("disk content\n"));
}

void GitGuiTest::editorOffersToRecreateADeletedFile() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/deleted.txt");
  QVERIFY(writeBytesAt(path, "kept\n"));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("new line\n"));
  QVERIFY(pane.isDirty());
  QVERIFY(QFile::remove(path));

  // The buffer is the only copy left: saving has to work, but not silently.
  QSignalSpy statusSpy(&pane, &FileEditorPane::statusMessage);
  bool saved = true;
  clickModalButton(QStringLiteral("confirmActionCancelButton"), [&]() { saved = pane.save(); });
  QVERIFY(!saved);
  QVERIFY(!QFileInfo::exists(path));
  QVERIFY(pane.isDirty());
  QVERIFY(statusSpy.count() > 0);

  saved = false;
  clickModalButton(QStringLiteral("confirmActionButton"), [&]() { saved = pane.save(); });
  QVERIFY(saved);
  QCOMPARE(readBytesAt(path), QByteArray("kept\nnew line\n"));
  QVERIFY(!pane.isDirty());
  QVERIFY(!pane.isDeletedOnDisk());

  // A *clean* buffer whose file was deleted is still the only copy: it counts
  // as unsaved work and a draft of it is written for a termination signal
  // instead of being discarded with the clean buffer.
  const QString cleanPath = dir.path() + QStringLiteral("/clean-deleted.txt");
  QVERIFY(writeBytesAt(cleanPath, "last copy\n"));
  FileEditorPane clean;
  QVERIFY2(clean.openFile(cleanPath, &error), qPrintable(error));
  QVERIFY(!clean.isDirty());
  QVERIFY(QFile::remove(cleanPath));
  QVERIFY(!clean.isDirty());

  // A termination signal can arrive before the pane's external-change debounce
  // has noticed the removal, so the draft is written from the file's absence
  // alone.
  QVERIFY(!clean.isDeletedOnDisk());
  clean.saveRecoveryDraft();
  RecoveryDrafts::Draft draft;
  QVERIFY(RecoveryDrafts::read(cleanPath, &draft));
  QCOMPARE(draft.text, QStringLiteral("last copy\n"));

  // And still once the pane has caught up.
  QTRY_VERIFY_WITH_TIMEOUT(clean.isDeletedOnDisk(), 3000);
  clean.saveRecoveryDraft();
  QVERIFY(RecoveryDrafts::read(cleanPath, &draft));
  QCOMPARE(draft.text, QStringLiteral("last copy\n"));
}

void GitGuiTest::windowSavesACleanBufferWhoseFileWasDeleted() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/src/main.rs"), "fn main() {}\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("seed")}));

  QVERIFY(OpenRepositories().save({}));
  MainWindow window(repo, QStringLiteral("*.rs"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *editBtn = window.findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(list);
  QVERIFY(editBtn);
  QTRY_VERIFY(list->model()->rowCount() > 0);
  list->setCurrentIndex(list->model()->index(0, 0));
  QApplication::processEvents();
  // Enter the full-window editor directly; Edit file in the diff view only
  // switches to the content view now.
  window.setViewMode(MainWindow::ViewMode::Edit);
  QApplication::processEvents();

  auto *pane = window.findChild<FileEditorPane *>();
  QVERIFY(pane);
  const QString path = repo + QStringLiteral("/src/main.rs");
  QCOMPARE(pane->filePath(), QFileInfo(path).absoluteFilePath());
  QVERIFY(!pane->isDirty());

  // The file disappears under a clean buffer: that buffer is the only copy.
  // A close can land in the pane's 200 ms debounce, before it has noticed the
  // removal, so the prompt and the save both have to work from the file's
  // absence alone.
  QVERIFY(QFile::remove(path));
  QVERIFY(!pane->isDeletedOnDisk());
  QVERIFY(window.hasUnsavedChanges());
  bool saved = false;
  clickModalButton(QStringLiteral("confirmActionButton"), [&]() {
    saved = window.saveUnsavedChanges();
  });
  QVERIFY(saved);
  QCOMPARE(readBytesAt(path), QByteArray("fn main() {}\n"));

  // The same close, after the debounce has caught up.
  QTRY_VERIFY_WITH_TIMEOUT(!pane->isDeletedOnDisk(), 3000);
  QVERIFY(QFile::remove(path));
  QTRY_VERIFY_WITH_TIMEOUT(pane->isDeletedOnDisk(), 3000);
  QVERIFY(window.hasUnsavedChanges());
  // A refresh of the list must not clear the buffer either.
  QApplication::processEvents();
  QCOMPARE(pane->filePath(), QFileInfo(path).absoluteFilePath());

  // "Save changes" in a close prompt has to recreate the file, not close over it.
  saved = false;
  clickModalButton(QStringLiteral("confirmActionButton"), [&]() {
    saved = window.saveUnsavedChanges();
  });
  QVERIFY(saved);
  QVERIFY(!pane->isDeletedOnDisk());
  QCOMPARE(readBytesAt(path), QByteArray("fn main() {}\n"));
}

void GitGuiTest::editorRecreatesADeletedSymlinkAtItsOwnPath() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString targetDir = dir.path() + QStringLiteral("/target");
  const QString linkDir = dir.path() + QStringLiteral("/link");
  QVERIFY(QDir().mkpath(targetDir));
  QVERIFY(QDir().mkpath(linkDir));
  const QString target = targetDir + QStringLiteral("/content.txt");
  const QString link = linkDir + QStringLiteral("/content.txt");
  QVERIFY(writeBytesAt(target, "through the link\n"));
  QVERIFY(QFile::link(target, link));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(link, &error), qPrintable(error));
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("through the link\n"));

  // The link itself goes away while its target stays: recreating the file has
  // to bring back the path that was opened, not write the target again.
  QVERIFY(QFile::remove(link));
  QTRY_VERIFY_WITH_TIMEOUT(pane.isDeletedOnDisk(), 3000);
  bool saved = false;
  clickModalButton(QStringLiteral("confirmActionButton"), [&]() { saved = pane.save(); });
  QVERIFY(saved);

  QVERIFY(QFileInfo(link).exists());
  QVERIFY(!QFileInfo(link).isSymLink());
  QCOMPARE(readBytesAt(link), QByteArray("through the link\n"));
  QCOMPARE(readBytesAt(target), QByteArray("through the link\n"));
}

void GitGuiTest::editorKeepsAReadOnlyFilesDraftUnoffered() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/locked.txt");
  QVERIFY(writeBytesAt(path, "on disk\n"));
  QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner));
  QVERIFY(RecoveryDrafts::write(path, QStringLiteral("on disk\ndraft\n"), readBytesAt(path)));

  FileEditorPane pane;
  QSignalSpy statusSpy(&pane, &FileEditorPane::statusMessage);
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  QVERIFY(pane.editor()->isReadOnly());
  // Restoring a draft would produce a buffer whose save is refused, so the
  // draft stays on disk for later instead of being loaded or dropped.
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("on disk\n"));
  QVERIFY(!pane.isDirty());
  QVERIFY(statusSpy.count() > 0);
  QVERIFY(statusSpy.last().at(0).toString().contains(QStringLiteral("read-only")));
  RecoveryDrafts::Draft draft;
  QVERIFY(RecoveryDrafts::read(path, &draft));
  QCOMPARE(draft.text, QStringLiteral("on disk\ndraft\n"));

  // Make it writable again: reopening offers the draft.
  QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
  FileEditorPane again;
  bool opened = false;
  clickModalButton(QStringLiteral("confirmActionButton"), [&]() {
    opened = again.openFile(path, &error);
  });
  QVERIFY2(opened, qPrintable(error));
  QCOMPARE(again.editor()->toPlainText(), QStringLiteral("on disk\ndraft\n"));
  QVERIFY(again.isDirty());
}

void GitGuiTest::editorRefusesLossyParagraphSeparators() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/separators.txt");
  const QString text = QStringLiteral("one") + QChar(0x2028) + QStringLiteral("two") +
                       QChar(0x2029) + QStringLiteral("three\n");
  QVERIFY(writeBytesAt(path, text.toUtf8()));

  // QPlainTextEdit turns U+2028/U+2029 into line breaks, so editing this file
  // would silently rewrite those characters on the first save.
  FileEditorPane pane;
  QString error;
  QVERIFY(!pane.openFile(path, &error));
  QVERIFY2(error.contains(QStringLiteral("separator")), qPrintable(error));
  QCOMPARE(readBytesAt(path), text.toUtf8());

  // A refused file must leave the buffer that was open before it untouched:
  // its path, its history and its watches.
  const QString first = dir.path() + QStringLiteral("/editable.txt");
  QVERIFY(writeBytesAt(first, "editable\n"));
  FileEditorPane open;
  QVERIFY2(open.openFile(first, &error), qPrintable(error));
  QCOMPARE(open.historyCount(), 1);
  QVERIFY(!open.openFile(path, &error));
  QCOMPARE(open.filePath(), QFileInfo(first).absoluteFilePath());
  QCOMPARE(open.editor()->toPlainText(), QStringLiteral("editable\n"));
  QCOMPARE(open.historyCount(), 1);
}

void GitGuiTest::editorAsksBeforeChangingTheEncoding() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/latin1b.txt");
  const QByteArray original = QByteArray("caf") + QByteArray(1, static_cast<char>(0xE9)) + "\n";
  QVERIFY(writeBytesAt(path, original));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("\u4E2D\u6587\n"));
  QVERIFY(pane.isDirty());

  // Cancelling leaves the file exactly as it was; the buffer keeps the edit.
  bool saved = true;
  clickModalButton(QStringLiteral("confirmActionCancelButton"), [&]() { saved = pane.save(); });
  QVERIFY(!saved);
  QCOMPARE(readBytesAt(path), original);
  QVERIFY(pane.isDirty());

  saved = false;
  clickModalButton(QStringLiteral("confirmActionButton"), [&]() { saved = pane.save(); });
  QVERIFY(saved);
  QCOMPARE(readBytesAt(path), QStringLiteral("caf\u00E9\n\u4E2D\u6587\n").toUtf8());
  QVERIFY(!pane.isDirty());
}

void GitGuiTest::editorSaveKeepsFilePermissions() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/mode.txt");
  QVERIFY(writeBytesAt(path, "one\n"));
  QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
  // The platform's own reading of the mode, so the comparison below checks the
  // save carried it over rather than how Qt encodes the bits on this system.
  const QFile::Permissions expected = QFileInfo(path).permissions();

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("two\n"));
  QVERIFY(pane.save());

  // The atomic save replaces the file, so its mode has to be carried over.
  QCOMPARE(QFileInfo(path).permissions(), expected);
  QCOMPARE(readBytesAt(path), QByteArray("one\ntwo\n"));
}

void GitGuiTest::switchingRepositoryWhileDirtyAsksFirst() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoA = dir.path() + QStringLiteral("/repo-a");
  const QString repoB = dir.path() + QStringLiteral("/repo-b");
  QVERIFY(QDir().mkpath(repoA));
  QVERIFY(QDir().mkpath(repoB));
  QVERIFY(initRepo(repoA));
  QVERIFY(initRepo(repoB));
  QVERIFY(writeBytesAt(repoA + QStringLiteral("/a.txt"), "alpha\n"));
  QVERIFY(runGitAt(repoA, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repoA, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("a")}));
  QVERIFY(writeBytesAt(repoB + QStringLiteral("/b.txt"), "beta\n"));
  QVERIFY(runGitAt(repoB, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repoB, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("b")}));

  MainWindow window(repoA, QStringLiteral("**/*.txt"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *list = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *editBtn = window.findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(list);
  QVERIFY(editBtn);
  QTRY_VERIFY(list->model()->rowCount() > 0);
  list->setCurrentIndex(list->model()->index(0, 0));
  QApplication::processEvents();
  // Enter the full-window editor directly; Edit file in the diff view only
  // switches to the content view now.
  window.setViewMode(MainWindow::ViewMode::Edit);
  QApplication::processEvents();

  auto *pane = window.findChild<FileEditorPane *>();
  QVERIFY(pane);
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("typed\n"));
  QVERIFY(window.hasUnsavedChanges());

  // Cancelling the switch keeps the repository and the buffer.
  clickModalButton(QStringLiteral("unsavedCancelButton"), [&]() {
    window.activateWithPayload(repoB);
  });
  QCOMPARE(QFileInfo(window.repositoryPath()).canonicalFilePath(),
           QFileInfo(repoA).canonicalFilePath());
  QVERIFY(pane->isDirty());

  // Discarding goes through with the switch and drops the orphaned buffer.
  clickModalButton(QStringLiteral("unsavedDiscardButton"), [&]() {
    window.activateWithPayload(repoB);
  });
  QCOMPARE(QFileInfo(window.repositoryPath()).canonicalFilePath(),
           QFileInfo(repoB).canonicalFilePath());
  QVERIFY(!pane->isDirty());
  QCOMPARE(readBytesAt(repoA + QStringLiteral("/a.txt")), QByteArray("alpha\n"));
}

void GitGuiTest::editorKeepsADraftOfUnsavedEditsForTerminationSignals() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/draft.txt");
  QVERIFY(writeBytesAt(path, "on disk\n"));

  FileEditorPane pane;
  QString error;
  QVERIFY2(pane.openFile(path, &error), qPrintable(error));
  pane.editor()->moveCursor(QTextCursor::End);
  pane.editor()->insertPlainText(QStringLiteral("only in memory\n"));
  QVERIFY(pane.isDirty());

  pane.saveRecoveryDraft();
  RecoveryDrafts::Draft draft;
  QVERIFY(RecoveryDrafts::read(path, &draft));
  QCOMPARE(draft.text, QStringLiteral("on disk\nonly in memory\n"));
  QVERIFY(!draft.savedAt.isEmpty());
  // Nothing was written to the file itself.
  QCOMPARE(readBytesAt(path), QByteArray("on disk\n"));

  // Saving the buffer makes the draft pointless, so it goes away.
  QVERIFY(pane.save());
  QVERIFY(!RecoveryDrafts::read(path, &draft));
  QCOMPARE(readBytesAt(path), QByteArray("on disk\nonly in memory\n"));
}

void GitGuiTest::windowKeepsADraftOfEveryDirtyTab() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/src/main.rs"), "fn main() {}\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("seed")}));

  QVERIFY(OpenRepositories().save({}));
  GitGuiWindow window(repo, QStringLiteral("*.rs"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *tabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(tabs);
  tabs->setCurrentIndex(2);

  MainWindow *view = window.tabAt(2);
  QVERIFY(view);
  auto *list = view->findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *editBtn = view->findChild<QPushButton *>(QStringLiteral("editFileBtn"));
  QVERIFY(list);
  QVERIFY(editBtn);
  QTRY_VERIFY(list->model()->rowCount() > 0);
  list->setCurrentIndex(list->model()->index(0, 0));
  QApplication::processEvents();
  // Enter the full-window editor directly; Edit file in the diff view only
  // switches to the content view now.
  view->setViewMode(MainWindow::ViewMode::Edit);
  QApplication::processEvents();

  auto *pane = view->findChild<FileEditorPane *>();
  QVERIFY(pane);
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("// typed\n"));
  QVERIFY(pane->isDirty());

  // What the termination-signal hook runs: every tab, not just the visible one.
  window.writeRecoveryDrafts();
  RecoveryDrafts::Draft draft;
  QVERIFY(RecoveryDrafts::read(pane->filePath(), &draft));
  QCOMPARE(draft.text, pane->editor()->toPlainText());
  QCOMPARE(readBytesAt(repo + QStringLiteral("/src/main.rs")), QByteArray("fn main() {}\n"));
}

void GitGuiTest::editorOffersToRestoreADraftOnOpen() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/recovered.txt");
  QVERIFY(writeBytesAt(path, "on disk\n"));
  QVERIFY(RecoveryDrafts::write(path, QStringLiteral("on disk\nrescued\n"), readBytesAt(path)));

  FileEditorPane pane;
  QString error;
  // Declining keeps the file as it is and drops the draft.
  bool opened = false;
  clickModalButton(QStringLiteral("confirmActionCancelButton"), [&]() {
    opened = pane.openFile(path, &error);
  });
  QVERIFY2(opened, qPrintable(error));
  QCOMPARE(pane.editor()->toPlainText(), QStringLiteral("on disk\n"));
  QVERIFY(!pane.isDirty());
  RecoveryDrafts::Draft draft;
  QVERIFY(!RecoveryDrafts::read(path, &draft));

  // Accepting brings the draft back as unsaved work, not as a saved file.
  QVERIFY(RecoveryDrafts::write(path, QStringLiteral("on disk\nrescued\n"), readBytesAt(path)));
  FileEditorPane again;
  opened = false;
  clickModalButton(QStringLiteral("confirmActionButton"), [&]() {
    opened = again.openFile(path, &error);
  });
  QVERIFY2(opened, qPrintable(error));
  QCOMPARE(again.editor()->toPlainText(), QStringLiteral("on disk\nrescued\n"));
  QVERIFY(again.isDirty());
  QCOMPARE(again.historyLabelAt(again.historyCount() - 1), QStringLiteral("Recovered draft"));
  QCOMPARE(readBytesAt(path), QByteArray("on disk\n"));
}

void GitGuiTest::findBarSearchesCaseInsensitivelyAndNavigates() {
  QWidget host;
  auto *editor = new CommonUi::CodeTextEdit(&host);
  editor->setPlainText(QStringLiteral("Alpha beta\nALPHA gamma\nnothing\nalpha\n"));
  host.resize(520, 320);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  CommonUi::FindBar bar(&host);
  bar.setTarget(editor);
  bar.startSearch();
  QVERIFY(bar.isVisible());
  // Floating in the host's top-right corner instead of taking a layout slot.
  QCOMPARE(bar.y(), 8);
  QVERIFY(bar.x() + bar.width() <= host.width());
  QVERIFY(host.width() - (bar.x() + bar.width()) <= 12);

  auto *findEdit = bar.findChild<QLineEdit *>(QStringLiteral("findEdit"));
  QVERIFY(findEdit);
  findEdit->setText(QStringLiteral("alpha"));

  // Debounced, case-insensitive, and the first match is selected.
  QTRY_COMPARE_WITH_TIMEOUT(bar.matchCount(), 3, 2000);
  QCOMPARE(bar.currentMatch(), 0);
  QCOMPARE(editor->textCursor().selectedText(), QStringLiteral("Alpha"));

  bar.findNext();
  QCOMPARE(editor->textCursor().selectedText(), QStringLiteral("ALPHA"));
  bar.findNext();
  QCOMPARE(editor->textCursor().selectedText(), QStringLiteral("alpha"));
  // Next wraps around to the first match.
  bar.findNext();
  QCOMPARE(bar.currentMatch(), 0);
  bar.findPrevious();
  QCOMPARE(bar.currentMatch(), 2);

  auto *counter = bar.findChild<QLabel *>(QStringLiteral("findCounter"));
  QVERIFY(counter);
  QCOMPARE(counter->text(), QStringLiteral("3/3"));

  findEdit->setText(QStringLiteral("zzz"));
  QTRY_COMPARE_WITH_TIMEOUT(bar.matchCount(), 0, 2000);
  QCOMPARE(counter->text(), QStringLiteral("No results"));

  bar.closeBar();
  QVERIFY(!bar.isVisible());
  QCOMPARE(host.focusWidget(), static_cast<QWidget *>(editor));
}

// --------------------------------------------------------------------------
// Reverting
//
// Each test builds its own two-commit repository: a revert mutates the working
// tree, so sharing the fixture's repository with the history tests would make
// both depend on each other's leftovers.
// --------------------------------------------------------------------------

namespace {

const RevertPlanItem *planItemFor(const QList<RevertPlanItem> &plan, const QString &path) {
  for (const RevertPlanItem &item : plan) {
    if (item.filePath == path) {
      return &item;
    }
  }
  return nullptr;
}

QByteArray contentAt(const QString &repoPath, const QString &relPath) {
  return readBytesAt(repoPath + QLatin1Char('/') + relPath);
}

} // namespace

void GitGuiTest::revertPlanDescribesWorkingTreeChanges() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/gamma.txt"), "gamma\n"));

  const QList<GitItem> changes = GitQuery::workingTreeChanges(repo);
  QCOMPARE(changes.size(), 2);

  const QList<RevertPlanItem> plan = GitRevert::plan(repo, changes);
  QCOMPARE(plan.size(), 2);

  const RevertPlanItem *alpha = planItemFor(plan, QStringLiteral("notes/alpha.txt"));
  QVERIFY(alpha);
  QVERIFY(alpha->action == RevertAction::DiscardWorkingTree);
  QVERIFY(alpha->applicable());
  QCOMPARE(alpha->summary, QStringLiteral("Discard uncommitted changes"));
  // The preview is the patch reverting applies, so a line the pending change
  // adds is a removal in it.
  QVERIFY2(alpha->preview.contains(QStringLiteral("-three")),
           qPrintable(alpha->preview));
  QVERIFY(!alpha->preview.contains(QStringLiteral("+three")));

  const RevertPlanItem *gamma = planItemFor(plan, QStringLiteral("notes/gamma.txt"));
  QVERIFY(gamma);
  QVERIFY(gamma->action == RevertAction::DeleteUntracked);
  QVERIFY(gamma->applicable());
  QCOMPARE(gamma->summary, QStringLiteral("Delete untracked file"));
  QVERIFY2(gamma->preview.contains(QStringLiteral("-gamma")), qPrintable(gamma->preview));
}

void GitGuiTest::revertPlanDescribesCommittedChanges() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QString first;
  QString second;
  QVERIFY(makeTwoCommitRepo(repo, &first, &second));
  QVERIFY(!first.isEmpty());
  QVERIFY(!second.isEmpty());

  const QList<GitItem> items = GitQuery::searchFiles(repo, QStringLiteral("**/*"));
  QCOMPARE(items.size(), 3);

  GitItem modified;
  for (const GitItem &item : items) {
    if (item.filePath == QStringLiteral("notes/alpha.txt") && item.isModified()) {
      modified = item;
    }
  }
  QVERIFY(modified.isModified());
  QCOMPARE(modified.commitHash, second);

  const QList<RevertPlanItem> plan = GitRevert::plan(repo, {modified});
  QCOMPARE(plan.size(), 1);
  QVERIFY(plan.first().action == RevertAction::RestoreFromParent);
  QCOMPARE(plan.first().parentHash, first);
  QCOMPARE(plan.first().commitAbbrev, modified.commitAbbrev);
  QCOMPARE(plan.first().summary,
           QStringLiteral("Restore to before %1").arg(modified.commitAbbrev));
  // The commit added "two"; undoing it removes that line.
  QVERIFY2(plan.first().preview.contains(QStringLiteral("-two")),
           qPrintable(plan.first().preview));
  QVERIFY(!plan.first().preview.contains(QStringLiteral("+two")));
}

void GitGuiTest::revertPlanDeletesFilesACommitAdded() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  const QList<GitItem> items = GitQuery::searchFiles(repo, QStringLiteral("**/*"));
  QList<GitItem> added;
  for (const GitItem &item : items) {
    if (item.isAdded()) {
      added.append(item);
    }
  }
  QCOMPARE(added.size(), 2); // notes/alpha.txt and notes/beta.txt, both in commit 1

  const QList<RevertPlanItem> plan = GitRevert::plan(repo, added);
  QCOMPARE(plan.size(), 2);
  for (const RevertPlanItem &item : plan) {
    // Nothing exists before the first commit, so both can only be deleted.
    QVERIFY(item.action == RevertAction::DeleteAdded);
    QVERIFY(item.applicable());
    QVERIFY(item.parentHash.isEmpty());
  }

  const QList<RevertOutcome> outcomes = GitRevert::apply(repo, plan);
  QCOMPARE(outcomes.size(), 2);
  for (const RevertOutcome &outcome : outcomes) {
    QVERIFY2(outcome.ok, qPrintable(outcome.error));
  }
  QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/notes/alpha.txt")));
  QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/notes/beta.txt")));
  // Both deletions are staged, so the repository agrees with the working tree.
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}),
           QStringLiteral("D  notes/alpha.txt\nD  notes/beta.txt"));
}

void GitGuiTest::revertPlanCollapsesRepeatedPaths() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  const QList<GitItem> items = GitQuery::searchFiles(repo, QStringLiteral("**/*"));
  QList<GitItem> alphaChanges;
  for (const GitItem &item : items) {
    if (item.filePath == QStringLiteral("notes/alpha.txt")) {
      alphaChanges.append(item);
    }
  }
  QCOMPARE(alphaChanges.size(), 2);

  // One entry, not two: reverting a file twice would just repeat the first
  // revert.
  const QList<RevertPlanItem> plan = GitRevert::plan(repo, alphaChanges);
  QCOMPARE(plan.size(), 1);
  QCOMPARE(plan.first().filePath, QStringLiteral("notes/alpha.txt"));
  // The newest change is the one the user sees first, so it is the one kept.
  QCOMPARE(plan.first().commitHash, alphaChanges.first().commitHash);
}

void GitGuiTest::revertPlanRestoresARenamedFile() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(QDir().mkpath(repo));
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/old.txt"), "old\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral(".")}));
  QVERIFY(runGitAt(repo,
                   {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("first")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("mv"), QStringLiteral("notes/old.txt"),
                          QStringLiteral("notes/new.txt")}));
  QVERIFY(runGitAt(repo,
                   {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("rename")}));

  const QList<GitItem> items = GitQuery::searchFiles(repo, QStringLiteral("**/*"));
  GitItem renamed;
  for (const GitItem &item : items) {
    if (item.isRenamed()) {
      renamed = item;
    }
  }
  QVERIFY(renamed.isRenamed());
  QCOMPARE(renamed.filePath, QStringLiteral("notes/new.txt"));
  QCOMPARE(renamed.oldFilePath, QStringLiteral("notes/old.txt"));

  const QList<RevertPlanItem> plan = GitRevert::plan(repo, {renamed});
  QCOMPARE(plan.size(), 1);
  QVERIFY(plan.first().action == RevertAction::RestoreRenamed);
  QCOMPARE(plan.first().oldFilePath, QStringLiteral("notes/old.txt"));

  const QList<RevertOutcome> outcomes = GitRevert::apply(repo, plan);
  QCOMPARE(outcomes.size(), 1);
  QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/old.txt")), QByteArray("old\n"));
  QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/notes/new.txt")));
}

void GitGuiTest::revertAppliesWorkingTreeAndUntrackedChanges() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QString second;
  QVERIFY(makeTwoCommitRepo(repo, nullptr, &second));

  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/gamma.txt"), "gamma\n"));

  const QList<RevertPlanItem> plan =
      GitRevert::plan(repo, GitQuery::workingTreeChanges(repo));
  QCOMPARE(plan.size(), 2);

  const QList<RevertOutcome> outcomes = GitRevert::apply(repo, plan);
  QCOMPARE(outcomes.size(), 2);
  for (const RevertOutcome &outcome : outcomes) {
    QVERIFY2(outcome.ok, qPrintable(outcome.error));
  }

  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
  QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/notes/gamma.txt")));
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}),
           QString());
  // Reverting never commits: HEAD is exactly where it was.
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), second);
}

void GitGuiTest::revertAppliesACommittedChangeWithoutCommitting() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QString first;
  QString second;
  QVERIFY(makeTwoCommitRepo(repo, &first, &second));

  const QList<GitItem> items = GitQuery::searchFiles(repo, QStringLiteral("**/*"));
  GitItem modified;
  for (const GitItem &item : items) {
    if (item.isModified()) {
      modified = item;
    }
  }
  QVERIFY(modified.isModified());

  const QList<RevertOutcome> outcomes =
      GitRevert::apply(repo, GitRevert::plan(repo, {modified}));
  QCOMPARE(outcomes.size(), 1);
  QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));

  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\n"));
  // No commit was made, and the undone change is staged: the user can still
  // review it, amend it, or throw it away.
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), second);
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}),
           QStringLiteral("M  notes/alpha.txt"));
  QVERIFY(!first.isEmpty());
}

void GitGuiTest::revertReportsBlockedFilesInsteadOfApplyingThem() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  RevertPlanItem blocked;
  blocked.filePath = QStringLiteral("notes/alpha.txt");
  blocked.blockedReason = QStringLiteral("There is no patch to apply.");
  QVERIFY(!blocked.applicable());

  // A blocked entry is reported, never silently dropped, and never applied.
  const QList<RevertOutcome> outcomes = GitRevert::apply(repo, {blocked});
  QCOMPARE(outcomes.size(), 1);
  QVERIFY(!outcomes.first().ok);
  QCOMPARE(outcomes.first().error, blocked.blockedReason);
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));

  QVERIFY(GitRevert::previewAll({blocked}).isEmpty());
}

void GitGuiTest::revertDialogListsEveryFileWithItsOwnPatch() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/gamma.txt"), "gamma\n"));

  RevertDialog dialog(repo, GitQuery::workingTreeChanges(repo));
  QCOMPARE(dialog.rowCount(), 2);
  QCOMPARE(dialog.selectedItems().size(), 2);

  const int alphaRow = dialog.rowForPath(QStringLiteral("notes/alpha.txt"));
  const int gammaRow = dialog.rowForPath(QStringLiteral("notes/gamma.txt"));
  QVERIFY(alphaRow >= 0);
  QVERIFY(gammaRow >= 0);
  QVERIFY(dialog.rowChecked(alphaRow));
  QVERIFY(dialog.rowChecked(gammaRow));
  QVERIFY(dialog.previewForRow(alphaRow).contains(QStringLiteral("-three")));
  QVERIFY(dialog.previewForRow(gammaRow).contains(QStringLiteral("-gamma")));

  // The preview pane follows the current row, so what is on screen is what the
  // clicked file would lose.
  auto *preview = dialog.findChild<DiffView *>(QStringLiteral("revertPreview"));
  QVERIFY(preview);
  QCOMPARE(preview->sectionLabelAt(0), QStringLiteral("notes/alpha.txt"));
  QVERIFY(preview->plainText().contains(QStringLiteral("-three")));
  // The preview is the same minimal diff, not the raw patch: no git header and
  // no hunk range inside the code view.
  QVERIFY(!preview->plainText().contains(QStringLiteral("diff --git")));
  QVERIFY(!preview->plainText().contains(QStringLiteral("@@")));
  QVERIFY(dialog.previewForRow(-1).isEmpty());
}

void GitGuiTest::revertDialogCannotConfirmWithNothingChosen() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/gamma.txt"), "gamma\n"));

  RevertDialog dialog(repo, GitQuery::workingTreeChanges(repo));
  auto *confirm = dialog.findChild<QPushButton *>(QStringLiteral("revertConfirmBtn"));
  auto *summary = dialog.findChild<QLabel *>(QStringLiteral("revertSummary"));
  QVERIFY(confirm);
  QVERIFY(summary);
  QCOMPARE(dialog.rowCount(), 2);
  QCOMPARE(confirm->text(), QStringLiteral("Revert 2 files"));
  QVERIFY(confirm->isEnabled());

  dialog.setRowChecked(0, false);
  QCOMPARE(dialog.selectedItems().size(), 1);
  QCOMPARE(confirm->text(), QStringLiteral("Revert 1 file"));
  QVERIFY(confirm->isEnabled());

  dialog.setRowChecked(1, false);
  QVERIFY(dialog.selectedItems().isEmpty());
  QVERIFY(!confirm->isEnabled());
  QVERIFY(summary->text().contains(QStringLiteral("0 files")));

  dialog.setRowChecked(0, true);
  QVERIFY(confirm->isEnabled());
  QCOMPARE(dialog.selectedItems().size(), 1);
}

void GitGuiTest::revertDialogWithNoFilesCannotBeConfirmed() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  RevertDialog dialog(repo, {});
  QCOMPARE(dialog.rowCount(), 0);
  QVERIFY(dialog.selectedItems().isEmpty());
  auto *confirm = dialog.findChild<QPushButton *>(QStringLiteral("revertConfirmBtn"));
  QVERIFY(confirm);
  QVERIFY(!confirm->isEnabled());

  auto *summary = dialog.findChild<QLabel *>(QStringLiteral("revertSummary"));
  QVERIFY(summary);
  QVERIFY(summary->text().contains(QStringLiteral("0 files")));
}

void GitGuiTest::revertButtonIsDisabledWithoutAFileSelection() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  MainWindow window(repo, QStringLiteral("**/*"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *revertBtn = window.findChild<QPushButton *>(QStringLiteral("revertBtn"));
  QVERIFY(listView);
  QVERIFY(revertBtn);

  QTRY_VERIFY(listView->model()->rowCount() > 0);
  listView->clearSelection();
  listView->setCurrentIndex(QModelIndex());
  QApplication::processEvents();
  QVERIFY(!revertBtn->isEnabled());

  listView->setCurrentIndex(listView->model()->index(0, 0));
  QApplication::processEvents();
  QVERIFY(revertBtn->isEnabled());
}

void GitGuiTest::coalescedPreviewClearsWhenSelectionHasNoCurrentRow() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  MainWindow window(repo, QStringLiteral("**/*"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *coalesceBtn = window.findChild<QPushButton *>(QStringLiteral("coalesceBtn"));
  auto *title = window.findChild<QLabel *>(QStringLiteral("fileTitleLabel"));
  QVERIFY(listView);
  QVERIFY(coalesceBtn);
  QVERIFY(title);

  QTRY_VERIFY(listView->model()->rowCount() > 0);
  QSignalSpy searchSpy(&window, &MainWindow::searchFinished);
  coalesceBtn->click();
  QApplication::processEvents();
  QVERIFY(window.coalescedByCommit());
  // Grouping starts a search for each commit's full file list; its result
  // re-selects the first row, so wait for it before clearing the selection.
  QTRY_VERIFY_WITH_TIMEOUT(searchSpy.count() > 0, 5000);

  listView->clearSelection();
  listView->setCurrentIndex(QModelIndex());
  QApplication::processEvents();
  QCOMPARE(title->text(), QStringLiteral("No file selected"));
}

void GitGuiTest::windowRevertsTheChosenFilesThroughTheDialog() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/gamma.txt"), "gamma\n"));

  MainWindow window(repo, QStringLiteral("**/*"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *revertBtn = window.findChild<QPushButton *>(QStringLiteral("revertBtn"));
  auto *status = window.findChild<QLabel *>(QStringLiteral("statusMessage"));
  QVERIFY(listView);
  QVERIFY(revertBtn);
  QVERIFY(status);

  // Three history rows plus the two uncommitted ones, which come first.
  QTRY_COMPARE_WITH_TIMEOUT(listView->model()->rowCount(), 5, 5000);
  const QAbstractItemModel *model = listView->model();
  for (int row = 0; row < 2; ++row) {
    QVERIFY(model->index(row, 0).data(GitItemDelegate::WorkingTreeRole).toBool());
  }

  // Two rows selected in file mode: the dialog must offer both of their files.
  // The current index goes first: setting it after the selection would collapse
  // it back to one row, which is not what a click on a second row does.
  QItemSelectionModel *selection = listView->selectionModel();
  listView->setCurrentIndex(model->index(0, 0));
  selection->select(model->index(0, 0),
                    QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  selection->select(model->index(1, 0),
                    QItemSelectionModel::Select | QItemSelectionModel::Rows);
  QCOMPARE(selection->selectedRows().size(), 2);
  QVERIFY(revertBtn->isEnabled());

  int dialogRowCount = -1;
  withNextModal([&dialogRowCount](QWidget *modal) {
    auto *dialog = qobject_cast<RevertDialog *>(modal);
    if (!dialog) {
      return false;
    }
    dialogRowCount = dialog->rowCount();
    dialog->accept();
    return true;
  }, [&]() { revertBtn->click(); });
  QCOMPARE(dialogRowCount, 2);

  // Nothing commits, so the working tree is simply back to HEAD plus nothing.
  QTRY_COMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
  QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/notes/gamma.txt")));
  QTRY_VERIFY(status->text().contains(QStringLiteral("Reverted 2 files")));
  QTRY_COMPARE_WITH_TIMEOUT(listView->model()->rowCount(), 3, 5000);
}

void GitGuiTest::windowRevertsEveryFileOfACoalescedCommitRow() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QString first;
  QString second;
  QVERIFY(makeTwoCommitRepo(repo, &first, &second));

  MainWindow window(repo, QStringLiteral("**/*"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *revertBtn = window.findChild<QPushButton *>(QStringLiteral("revertBtn"));
  auto *coalesceBtn = window.findChild<QPushButton *>(QStringLiteral("coalesceBtn"));
  auto *status = window.findChild<QLabel *>(QStringLiteral("statusMessage"));
  QVERIFY(listView);
  QVERIFY(revertBtn);
  QVERIFY(coalesceBtn);
  QVERIFY(status);

  QTRY_COMPARE_WITH_TIMEOUT(listView->model()->rowCount(), 3, 5000);
  coalesceBtn->click();
  QApplication::processEvents();
  QCOMPARE(listView->model()->rowCount(), 2); // one row per commit, newest first

  listView->setCurrentIndex(listView->model()->index(0, 0));
  QTRY_VERIFY(revertBtn->isEnabled());

  int dialogRowCount = -1;
  QString dialogFilePath;
  withNextModal([&](QWidget *modal) {
    auto *dialog = qobject_cast<RevertDialog *>(modal);
    if (!dialog) {
      return false;
    }
    // The commit-only row still resolves to the files it changed.
    dialogRowCount = dialog->rowCount();
    if (!dialog->plan().isEmpty()) {
      dialogFilePath = dialog->plan().first().filePath;
    }
    dialog->accept();
    return true;
  }, [&]() { revertBtn->click(); });
  QCOMPARE(dialogRowCount, 1);
  QCOMPARE(dialogFilePath, QStringLiteral("notes/alpha.txt"));

  QTRY_COMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\n"));
  QTRY_VERIFY(status->text().contains(QStringLiteral("Reverted 1 file")));
  // The undone change now shows as an uncommitted row above the two commits.
  QTRY_COMPARE_WITH_TIMEOUT(listView->model()->rowCount(), 3, 5000);
  QVERIFY(listView->model()
              ->index(0, 0)
              .data(GitItemDelegate::WorkingTreeRole)
              .toBool());
  QVERIFY(!first.isEmpty());
  QVERIFY(!second.isEmpty());
}

namespace {

QModelIndex findAggregateFileIndex(AggregateGitModel *model, const QString &repositoryRoot,
                                   const QString &path) {
  const QString canonical = QFileInfo(repositoryRoot).canonicalFilePath();
  const QString wanted = canonical.isEmpty()
                             ? QDir::cleanPath(QFileInfo(repositoryRoot).absoluteFilePath())
                             : canonical;
  std::function<QModelIndex(const QModelIndex &)> find =
      [&](const QModelIndex &parent) -> QModelIndex {
    for (int row = 0; row < model->rowCount(parent); ++row) {
      const QModelIndex candidate = model->index(row, 0, parent);
      RepositoryGitItem record;
      if (model->repositoryItemAt(candidate, &record) && record.item.filePath == path &&
          record.canonicalRepositoryRoot() == wanted) {
        return candidate;
      }
      const QModelIndex child = find(candidate);
      if (child.isValid()) {
        return child;
      }
    }
    return {};
  };
  return find({});
}

QModelIndex findRepositoryRow(AggregateGitModel *model, const QString &repositoryRoot) {
  const QString canonical = QFileInfo(repositoryRoot).canonicalFilePath();
  const QString wanted = canonical.isEmpty()
                             ? QDir::cleanPath(QFileInfo(repositoryRoot).absoluteFilePath())
                             : canonical;
  for (int row = 0; row < model->rowCount(); ++row) {
    const QModelIndex candidate = model->index(row, 0);
    if (model->kindAt(candidate) != AggregateGitModel::ItemKind::Repository) {
      continue;
    }
    const QString root = candidate.data(AggregateGitModel::RepositoryRootRole).toString();
    const QString candidateCanonical = QFileInfo(root).canonicalFilePath();
    const QString existing = candidateCanonical.isEmpty()
                                 ? QDir::cleanPath(QFileInfo(root).absoluteFilePath())
                                 : candidateCanonical;
    if (existing == wanted) {
      return candidate;
    }
  }
  return {};
}

QModelIndex findSectionIndex(AggregateGitModel *model, const QString &repositoryRoot,
                             const QString &title) {
  const QModelIndex repositoryRow = findRepositoryRow(model, repositoryRoot);
  if (!repositoryRow.isValid()) {
    return {};
  }
  for (int row = 0; row < model->rowCount(repositoryRow); ++row) {
    const QModelIndex candidate = model->index(row, 0, repositoryRow);
    if (model->kindAt(candidate) == AggregateGitModel::ItemKind::Section &&
        candidate.data(Qt::DisplayRole).toString() == title) {
      return candidate;
    }
  }
  return {};
}

QStringList filePathsInSection(AggregateGitModel *model, const QString &repositoryRoot,
                               const QString &title) {
  QStringList paths;
  const QModelIndex section = findSectionIndex(model, repositoryRoot, title);
  if (!section.isValid()) {
    return paths;
  }
  for (int row = 0; row < model->rowCount(section); ++row) {
    RepositoryGitItem record;
    if (model->repositoryItemAt(model->index(row, 0, section), &record)) {
      paths.append(record.item.filePath);
    }
  }
  return paths;
}

bool sectionContainsFile(AggregateGitModel *model, const QString &repositoryRoot,
                         const QString &title, const QString &path) {
  return filePathsInSection(model, repositoryRoot, title).contains(path);
}

QModelIndex findAggregateFileIndexInSection(AggregateGitModel *model,
                                            const QString &repositoryRoot,
                                            const QString &title, const QString &path) {
  const QModelIndex section = findSectionIndex(model, repositoryRoot, title);
  if (!section.isValid()) {
    return {};
  }
  const QString canonical = QFileInfo(repositoryRoot).canonicalFilePath();
  const QString wanted = canonical.isEmpty()
                             ? QDir::cleanPath(QFileInfo(repositoryRoot).absoluteFilePath())
                             : canonical;
  for (int row = 0; row < model->rowCount(section); ++row) {
    const QModelIndex index = model->index(row, 0, section);
    RepositoryGitItem record;
    if (model->repositoryItemAt(index, &record) && record.item.filePath == path &&
        record.canonicalRepositoryRoot() == wanted) {
      return index;
    }
  }
  return {};
}

QString sectionEmptyText(AggregateGitModel *model, const QString &repositoryRoot,
                         const QString &title) {
  const QModelIndex section = findSectionIndex(model, repositoryRoot, title);
  if (!section.isValid()) {
    return QString();
  }
  for (int row = 0; row < model->rowCount(section); ++row) {
    const QModelIndex child = model->index(row, 0, section);
    if (model->kindAt(child) == AggregateGitModel::ItemKind::Empty) {
      return child.data(Qt::DisplayRole).toString();
    }
  }
  return QString();
}

QList<int> parseRowList(const QString &text) {
  QList<int> rows;
  for (const QString &part : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
    bool ok = false;
    const int row = part.trimmed().toInt(&ok);
    if (ok) {
      rows.append(row);
    }
  }
  return rows;
}

void selectTreeFileRows(QTreeView *tree, const QList<QModelIndex> &indices) {
  tree->selectionModel()->clearSelection();
  if (indices.isEmpty()) {
    return;
  }
  tree->selectionModel()->setCurrentIndex(
      indices.first(), QItemSelectionModel::SelectCurrent | QItemSelectionModel::Rows);
  for (int index = 1; index < indices.size(); ++index) {
    tree->selectionModel()->select(indices.at(index),
                                   QItemSelectionModel::Select | QItemSelectionModel::Rows);
  }
  QApplication::processEvents();
}

QStringList visibleChangeLabels(QScrollArea *scroll) {
  QStringList labels;
  for (QLabel *label : scroll->findChildren<QLabel *>(QStringLiteral("allChangeFilePath"))) {
    if (label->isVisible()) {
      labels.append(label->text());
    }
  }
  return labels;
}

} // namespace

void GitGuiTest::stageRecordsIndexRestorePatchAndUnstageWithBackup() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/gamma.txt"), "gamma\n"));
  const QList<GitItem> changes = GitQuery::workingTreeChanges(repo);
  QCOMPARE(changes.size(), 2);

  const GitOperationResult staged = GitOps::stage(repo, changes);
  QVERIFY2(staged.ok, qPrintable(staged.error));
  QCOMPARE(staged.operation, QStringLiteral("Stage"));
  QCOMPARE(staged.files.size(), 2);
  QVERIFY(staged.worktreeBackupPatch.isEmpty());
  QVERIFY(!staged.indexBackupPatch.trimmed().isEmpty());
  const QString stagedStatus =
      gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")});
  QVERIFY2(stagedStatus.contains(QStringLiteral("M  notes/alpha.txt")),
           qPrintable(stagedStatus));
  QVERIFY2(stagedStatus.contains(QStringLiteral("A  notes/gamma.txt")),
           qPrintable(stagedStatus));

  QString error;
  const PatchBackupEntry entry = GitPatchBackup::record(
      repo, staged.operation, staged.summary, staged.files, staged.worktreeBackupPatch,
      staged.indexBackupPatch, &error);
  QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
  QCOMPARE(GitPatchBackup::list(repo).size(), 1);

  // Applying the stored index patch undoes the staging but leaves the files alone.
  const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
  QCOMPARE(outcomes.size(), 1);
  QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
  QCOMPARE(outcomes.first().appliedCount, 1);
  const QString after = gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")});
  QVERIFY2(after.contains(QStringLiteral("M notes/alpha.txt")), qPrintable(after));
  QVERIFY2(after.contains(QStringLiteral("?? notes/gamma.txt")), qPrintable(after));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")),
           QByteArray("one\ntwo\nthree\n"));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/gamma.txt")), QByteArray("gamma\n"));
}

void GitGuiTest::unstageRecordsStagedStateAndUnstageWorksOnUnbornBranch() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/gamma.txt"), "gamma\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));

  const GitOperationResult unstaged =
      GitOps::unstage(repo, GitQuery::workingTreeChanges(repo));
  QVERIFY2(unstaged.ok, qPrintable(unstaged.error));
  QCOMPARE(unstaged.operation, QStringLiteral("Unstage"));
  QVERIFY(!unstaged.indexBackupPatch.trimmed().isEmpty());
  const QString afterUnstage =
      gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")});
  QVERIFY2(afterUnstage.contains(QStringLiteral("M notes/alpha.txt")),
           qPrintable(afterUnstage));
  QVERIFY2(afterUnstage.contains(QStringLiteral("?? notes/gamma.txt")),
           qPrintable(afterUnstage));

  QString error;
  const PatchBackupEntry entry = GitPatchBackup::record(
      repo, unstaged.operation, unstaged.summary, unstaged.files,
      unstaged.worktreeBackupPatch, unstaged.indexBackupPatch, &error);
  QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
  const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
  QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
  const QString reStaged =
      gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")});
  QVERIFY2(reStaged.contains(QStringLiteral("M  notes/alpha.txt")), qPrintable(reStaged));
  QVERIFY2(reStaged.contains(QStringLiteral("A  notes/gamma.txt")), qPrintable(reStaged));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")),
           QByteArray("one\ntwo\nthree\n"));

  // An unborn branch has no HEAD for restore --staged, but unstage still works
  // and its backup re-stages the file.
  QTemporaryDir unbornDir;
  QVERIFY(unbornDir.isValid());
  const QString unborn = unbornDir.path() + QStringLiteral("/repo");
  QVERIFY(QDir().mkpath(unborn));
  QVERIFY(initRepo(unborn));
  QVERIFY(writeBytesAt(unborn + QStringLiteral("/first.txt"), "first\n"));
  QVERIFY(runGitAt(unborn, {QStringLiteral("add"), QStringLiteral("-A")}));
  const GitOperationResult unbornUnstage =
      GitOps::unstage(unborn, GitQuery::workingTreeChanges(unborn));
  QVERIFY2(unbornUnstage.ok, qPrintable(unbornUnstage.error));
  QCOMPARE(gitOutputAt(unborn, {QStringLiteral("status"), QStringLiteral("--porcelain")}),
           QStringLiteral("?? first.txt"));
  const PatchBackupEntry unbornEntry = GitPatchBackup::record(
      unborn, unbornUnstage.operation, unbornUnstage.summary, unbornUnstage.files,
      unbornUnstage.worktreeBackupPatch, unbornUnstage.indexBackupPatch, &error);
  QVERIFY2(!unbornEntry.id.isEmpty(), qPrintable(error));
  const QList<PatchBackupApplyOutcome> unbornOutcomes =
      GitPatchBackup::applyCombined({unbornEntry});
  QVERIFY2(unbornOutcomes.first().ok, qPrintable(unbornOutcomes.first().error));
  QCOMPARE(gitOutputAt(unborn, {QStringLiteral("status"), QStringLiteral("--porcelain")}),
           QStringLiteral("A  first.txt"));
}

void GitGuiTest::discardRestoresModifiedAndDeletesUntrackedWithBackups() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/gamma.txt"), "gamma\n"));
  const GitOperationResult discarded =
      GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
  QVERIFY2(discarded.ok, qPrintable(discarded.error));
  QCOMPARE(discarded.operation, QStringLiteral("Discard"));
  QCOMPARE(discarded.files.size(), 2);
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")),
           QByteArray("one\ntwo\n"));
  QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/notes/gamma.txt")));
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}),
           QString());
  QVERIFY(!discarded.worktreeBackupPatch.trimmed().isEmpty());

  QString error;
  const PatchBackupEntry entry = GitPatchBackup::record(
      repo, discarded.operation, discarded.summary, discarded.files,
      discarded.worktreeBackupPatch, discarded.indexBackupPatch, &error);
  QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
  const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
  QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")),
           QByteArray("one\ntwo\nthree\n"));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/gamma.txt")), QByteArray("gamma\n"));
}

void GitGuiTest::discardRestoresDeletedTrackedAndStagedChangesExactly() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QString error;

  // A deleted tracked file comes back; the backup re-deletes it.
  const QString deletedRepo = dir.path() + QStringLiteral("/deleted");
  QVERIFY(makeTwoCommitRepo(deletedRepo));
  QVERIFY(QFile::remove(deletedRepo + QStringLiteral("/notes/alpha.txt")));
  const GitOperationResult deletedResult =
      GitOps::discard(deletedRepo, GitQuery::workingTreeChanges(deletedRepo));
  QVERIFY2(deletedResult.ok, qPrintable(deletedResult.error));
  QCOMPARE(contentAt(deletedRepo, QStringLiteral("notes/alpha.txt")),
           QByteArray("one\ntwo\n"));
  const PatchBackupEntry deletedEntry = GitPatchBackup::record(
      deletedRepo, deletedResult.operation, deletedResult.summary, deletedResult.files,
      deletedResult.worktreeBackupPatch, deletedResult.indexBackupPatch, &error);
  QVERIFY2(!deletedEntry.id.isEmpty(), qPrintable(error));
  const QList<PatchBackupApplyOutcome> deletedOutcomes =
      GitPatchBackup::applyCombined({deletedEntry});
  QVERIFY2(deletedOutcomes.first().ok, qPrintable(deletedOutcomes.first().error));
  QVERIFY(!QFileInfo::exists(deletedRepo + QStringLiteral("/notes/alpha.txt")));

  // A file with staged and unstaged content restores both layers exactly.
  const QString stagedRepo = dir.path() + QStringLiteral("/staged");
  QVERIFY(makeTwoCommitRepo(stagedRepo));
  QVERIFY(writeBytesAt(stagedRepo + QStringLiteral("/notes/alpha.txt"), "staged\n"));
  QVERIFY(runGitAt(stagedRepo,
                   {QStringLiteral("add"), QStringLiteral("notes/alpha.txt")}));
  QVERIFY(writeBytesAt(stagedRepo + QStringLiteral("/notes/alpha.txt"), "working\n"));
  const GitOperationResult stagedResult =
      GitOps::discard(stagedRepo, GitQuery::workingTreeChanges(stagedRepo));
  QVERIFY2(stagedResult.ok, qPrintable(stagedResult.error));
  QCOMPARE(contentAt(stagedRepo, QStringLiteral("notes/alpha.txt")),
           QByteArray("one\ntwo\n"));
  QCOMPARE(gitOutputAt(stagedRepo, {QStringLiteral("status"), QStringLiteral("--porcelain")}),
           QString());
  QVERIFY(!stagedResult.worktreeBackupPatch.trimmed().isEmpty());
  QVERIFY(!stagedResult.indexBackupPatch.trimmed().isEmpty());
  const PatchBackupEntry stagedEntry = GitPatchBackup::record(
      stagedRepo, stagedResult.operation, stagedResult.summary, stagedResult.files,
      stagedResult.worktreeBackupPatch, stagedResult.indexBackupPatch, &error);
  QVERIFY2(!stagedEntry.id.isEmpty(), qPrintable(error));
  const QList<PatchBackupApplyOutcome> stagedOutcomes =
      GitPatchBackup::applyCombined({stagedEntry});
  QVERIFY2(stagedOutcomes.first().ok, qPrintable(stagedOutcomes.first().error));
  QCOMPARE(contentAt(stagedRepo, QStringLiteral("notes/alpha.txt")), QByteArray("working\n"));
  QCOMPARE(gitOutputAt(stagedRepo, {QStringLiteral("show"), QStringLiteral(":notes/alpha.txt")}),
           QStringLiteral("staged"));
  QVERIFY(gitOutputAt(stagedRepo, {QStringLiteral("status"), QStringLiteral("--porcelain")})
              .contains(QStringLiteral("MM notes/alpha.txt")));

  // A staged new file is removed from index and disk, and the backup restores
  // both the file and its staged entry.
  const QString addedRepo = dir.path() + QStringLiteral("/added");
  QVERIFY(makeTwoCommitRepo(addedRepo));
  QVERIFY(writeBytesAt(addedRepo + QStringLiteral("/new.txt"), "created\n"));
  QVERIFY(runGitAt(addedRepo, {QStringLiteral("add"), QStringLiteral("new.txt")}));
  const GitOperationResult addedResult =
      GitOps::discard(addedRepo, GitQuery::workingTreeChanges(addedRepo));
  QVERIFY2(addedResult.ok, qPrintable(addedResult.error));
  QVERIFY(!QFileInfo::exists(addedRepo + QStringLiteral("/new.txt")));
  QCOMPARE(gitOutputAt(addedRepo, {QStringLiteral("status"), QStringLiteral("--porcelain")}),
           QString());
  const PatchBackupEntry addedEntry = GitPatchBackup::record(
      addedRepo, addedResult.operation, addedResult.summary, addedResult.files,
      addedResult.worktreeBackupPatch, addedResult.indexBackupPatch, &error);
  QVERIFY2(!addedEntry.id.isEmpty(), qPrintable(error));
  const QList<PatchBackupApplyOutcome> addedOutcomes =
      GitPatchBackup::applyCombined({addedEntry});
  QVERIFY2(addedOutcomes.first().ok, qPrintable(addedOutcomes.first().error));
  QCOMPARE(contentAt(addedRepo, QStringLiteral("new.txt")), QByteArray("created\n"));
  QCOMPARE(gitOutputAt(addedRepo, {QStringLiteral("status"), QStringLiteral("--porcelain")}),
           QStringLiteral("A  new.txt"));
}

void GitGuiTest::commitCreatesCommitAndRejectsInvalidRequests() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QString second;
  QVERIFY(makeTwoCommitRepo(repo, nullptr, &second));

  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("notes/alpha.txt")}));
  QString error;
  const GitOperationResult committed =
      GitOps::commit(repo, QStringLiteral("add three"), false);
  QVERIFY2(committed.ok, qPrintable(committed.error));
  QCOMPARE(committed.operation, QStringLiteral("Commit"));
  QVERIFY(committed.summary.contains(QStringLiteral("add three")));
  QVERIFY(committed.files.contains(QStringLiteral("notes/alpha.txt")));
  QVERIFY(!committed.worktreeBackupPatch.trimmed().isEmpty());
  const QString newHead = gitOutputAt(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
  QVERIFY(newHead != second);
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("log"), QStringLiteral("-1"),
                              QStringLiteral("--pretty=%s")}),
           QStringLiteral("add three"));
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("show"), QStringLiteral("HEAD:notes/alpha.txt")}),
           QStringLiteral("one\ntwo\nthree"));

  const PatchBackupEntry entry = GitPatchBackup::record(
      repo, committed.operation, committed.summary, committed.files,
      committed.worktreeBackupPatch, committed.indexBackupPatch, &error);
  QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
  const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
  QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
  // The backup changes the working tree only; history is untouched.
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), newHead);

  const GitOperationResult emptyMessage = GitOps::commit(repo, QString(), false);
  QVERIFY(!emptyMessage.ok);
  QVERIFY(emptyMessage.error.contains(QStringLiteral("message")));
  const GitOperationResult noStages = GitOps::commit(repo, QStringLiteral("nothing"), false);
  QVERIFY(!noStages.ok);
  QVERIFY(noStages.error.contains(QStringLiteral("staged")));
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), newHead);
}

void GitGuiTest::amendRewritesHeadAndMessageOnlyAmendKeepsSubject() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QString second;
  QVERIFY(makeTwoCommitRepo(repo, nullptr, &second));

  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("notes/alpha.txt")}));
  QString error;
  const GitOperationResult amended =
      GitOps::commit(repo, QStringLiteral("amended subject"), true);
  QVERIFY2(amended.ok, qPrintable(amended.error));
  QCOMPARE(amended.operation, QStringLiteral("Amend"));
  const QString newHead = gitOutputAt(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
  QVERIFY(newHead != second);
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("rev-list"), QStringLiteral("--count"),
                              QStringLiteral("HEAD")}),
           QStringLiteral("2"));
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("log"), QStringLiteral("-1"),
                              QStringLiteral("--pretty=%s")}),
           QStringLiteral("amended subject"));
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("show"), QStringLiteral("HEAD:notes/alpha.txt")}),
           QStringLiteral("one\ntwo\nthree"));
  QVERIFY(!amended.worktreeBackupPatch.trimmed().isEmpty());

  const PatchBackupEntry entry = GitPatchBackup::record(
      repo, amended.operation, amended.summary, amended.files, amended.worktreeBackupPatch,
      amended.indexBackupPatch, &error);
  QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
  const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
  QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), newHead);

  // A message-only amend keeps the old subject with --no-edit and has no diff
  // to back up.
  const QString messageRepo = dir.path() + QStringLiteral("/message-only");
  QVERIFY(makeTwoCommitRepo(messageRepo));
  const QString before =
      gitOutputAt(messageRepo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
  const GitOperationResult messageOnly = GitOps::commit(messageRepo, QString(), true);
  QVERIFY2(messageOnly.ok, qPrintable(messageOnly.error));
  QCOMPARE(gitOutputAt(messageRepo, {QStringLiteral("log"), QStringLiteral("-1"),
                                     QStringLiteral("--pretty=%s")}),
           QStringLiteral("second"));
  QVERIFY(!messageOnly.hasBackup());
  QCOMPARE(gitOutputAt(messageRepo, {QStringLiteral("rev-list"), QStringLiteral("--count"),
                                     QStringLiteral("HEAD")}),
           QStringLiteral("2"));
  QVERIFY(!before.isEmpty());
}

void GitGuiTest::patchBackupStoreListsAndRemovesEntries() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  QString error;
  const PatchBackupEntry first = GitPatchBackup::record(
      repo, QStringLiteral("Stage"), QStringLiteral("Stage notes/alpha.txt"),
      {QStringLiteral("notes/alpha.txt")}, QStringLiteral("diff --git a/a b/a\n"),
      QString(), &error);
  QVERIFY2(!first.id.isEmpty(), qPrintable(error));
  QTest::qWait(5);
  const PatchBackupEntry second = GitPatchBackup::record(
      repo, QStringLiteral("Discard"), QStringLiteral("Discard notes/beta.txt"),
      {QStringLiteral("notes/beta.txt")}, QString(),
      QStringLiteral("diff --git a/b b/b\n"), &error);
  QVERIFY2(!second.id.isEmpty(), qPrintable(error));

  const QString storage = GitPatchBackup::storageDirectory(repo);
  QVERIFY(storage.endsWith(QStringLiteral("/.git/gitgui-revert")));
  QVERIFY(QFileInfo::exists(QDir(storage).filePath(first.id + QStringLiteral("/meta.json"))));
  QVERIFY(QFileInfo::exists(
      QDir(storage).filePath(first.id + QStringLiteral("/worktree.patch"))));
  QVERIFY(QFileInfo::exists(
      QDir(storage).filePath(second.id + QStringLiteral("/index.patch"))));
  // Backups live inside .git and never dirty the working tree.
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}),
           QString());

  const QList<PatchBackupEntry> entries = GitPatchBackup::list(repo);
  QCOMPARE(entries.size(), 2);
  QCOMPARE(entries.first().operation, QStringLiteral("Discard"));
  QCOMPARE(entries.last().operation, QStringLiteral("Stage"));
  QVERIFY(entries.first().createdAt.isValid());
  QCOMPARE(entries.first().repositoryRoot, QFileInfo(repo).canonicalFilePath());
  QCOMPARE(entries.last().worktreePatch, QStringLiteral("diff --git a/a b/a\n"));
  QCOMPARE(entries.first().indexPatch, QStringLiteral("diff --git a/b b/b\n"));

  QVERIFY(GitPatchBackup::remove(repo, entries.first(), &error));
  QCOMPARE(GitPatchBackup::list(repo).size(), 1);
  QVERIFY(!QFileInfo::exists(QDir(storage).filePath(entries.first().id)));

  // The same listing merges several repositories newest-first.
  const QString otherRepo = dir.path() + QStringLiteral("/other");
  QVERIFY(makeTwoCommitRepo(otherRepo));
  QTest::qWait(5);
  const PatchBackupEntry other = GitPatchBackup::record(
      otherRepo, QStringLiteral("Discard"), QStringLiteral("Other discard"),
      {QStringLiteral("x")}, QStringLiteral("diff --git a/x b/x\n"), QString(), &error);
  QVERIFY2(!other.id.isEmpty(), qPrintable(error));
  const QList<PatchBackupEntry> combined =
      GitPatchBackup::listForRepositories({repo, otherRepo});
  QCOMPARE(combined.size(), 2);
  QCOMPARE(combined.first().repositoryRoot, QFileInfo(otherRepo).canonicalFilePath());
  QVERIFY(combined.first().createdAt >= combined.last().createdAt);
}

void GitGuiTest::patchBackupAppliesCombinedEntriesAcrossRepositories() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoA = dir.path() + QStringLiteral("/a");
  const QString repoB = dir.path() + QStringLiteral("/b");
  QVERIFY(makeTwoCommitRepo(repoA));
  QVERIFY(makeTwoCommitRepo(repoB));
  QString error;

  QVERIFY(writeBytesAt(repoA + QStringLiteral("/notes/alpha.txt"), "a change\n"));
  const GitOperationResult discardA =
      GitOps::discard(repoA, GitQuery::workingTreeChanges(repoA));
  QVERIFY2(discardA.ok, qPrintable(discardA.error));
  const PatchBackupEntry entryA = GitPatchBackup::record(
      repoA, discardA.operation, discardA.summary, discardA.files, discardA.worktreeBackupPatch,
      discardA.indexBackupPatch, &error);
  QVERIFY2(!entryA.id.isEmpty(), qPrintable(error));

  QTest::qWait(5);
  QVERIFY(writeBytesAt(repoB + QStringLiteral("/notes/alpha.txt"), "b change\n"));
  const GitOperationResult discardB =
      GitOps::discard(repoB, GitQuery::workingTreeChanges(repoB));
  QVERIFY2(discardB.ok, qPrintable(discardB.error));
  const PatchBackupEntry entryB = GitPatchBackup::record(
      repoB, discardB.operation, discardB.summary, discardB.files, discardB.worktreeBackupPatch,
      discardB.indexBackupPatch, &error);
  QVERIFY2(!entryB.id.isEmpty(), qPrintable(error));

  const QString combined = GitPatchBackup::combinedPatchFor({entryA, entryB});
  QVERIFY(combined.contains(QStringLiteral("notes/alpha.txt")));
  QVERIFY(combined.contains(QStringLiteral("+a change")));
  QVERIFY(combined.contains(QStringLiteral("+b change")));

  const QList<PatchBackupApplyOutcome> outcomes =
      GitPatchBackup::applyCombined({entryA, entryB});
  QCOMPARE(outcomes.size(), 2);
  for (const PatchBackupApplyOutcome &outcome : outcomes) {
    QVERIFY2(outcome.ok, qPrintable(outcome.error));
    QCOMPARE(outcome.appliedCount, 1);
  }
  QCOMPARE(contentAt(repoA, QStringLiteral("notes/alpha.txt")), QByteArray("a change\n"));
  QCOMPARE(contentAt(repoB, QStringLiteral("notes/alpha.txt")), QByteArray("b change\n"));
}

void GitGuiTest::patchBackupCombinedUnwindsRepeatedStages() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QString error;

  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nstage1\n"));
  const GitOperationResult stage1 = GitOps::stage(repo, GitQuery::workingTreeChanges(repo));
  QVERIFY2(stage1.ok, qPrintable(stage1.error));
  const PatchBackupEntry entry1 = GitPatchBackup::record(
      repo, stage1.operation, stage1.summary, stage1.files, stage1.worktreeBackupPatch,
      stage1.indexBackupPatch, &error);
  QVERIFY2(!entry1.id.isEmpty(), qPrintable(error));

  QTest::qWait(5);
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nstage2\n"));
  const GitOperationResult stage2 = GitOps::stage(repo, GitQuery::workingTreeChanges(repo));
  QVERIFY2(stage2.ok, qPrintable(stage2.error));
  const PatchBackupEntry entry2 = GitPatchBackup::record(
      repo, stage2.operation, stage2.summary, stage2.files, stage2.worktreeBackupPatch,
      stage2.indexBackupPatch, &error);
  QVERIFY2(!entry2.id.isEmpty(), qPrintable(error));
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("show"), QStringLiteral(":notes/alpha.txt")}),
           QStringLiteral("one\ntwo\nstage2"));

  // Newest-first unwinding must pass through the intermediate staged content so
  // both index patches apply cleanly.
  const QList<PatchBackupApplyOutcome> outcomes =
      GitPatchBackup::applyCombined({entry1, entry2});
  QCOMPARE(outcomes.size(), 1);
  QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
  QCOMPARE(outcomes.first().appliedCount, 2);
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("show"), QStringLiteral(":notes/alpha.txt")}),
           QStringLiteral("one\ntwo"));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")),
           QByteArray("one\ntwo\nstage2\n"));
}

void GitGuiTest::patchBackupCombinedReportsApplyFailure() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QString error;
  const PatchBackupEntry broken = GitPatchBackup::record(
      repo, QStringLiteral("Discard"), QStringLiteral("Broken patch"),
      {QStringLiteral("notes/alpha.txt")},
      QStringLiteral("diff --git a/notes/alpha.txt b/notes/alpha.txt\n"
                     "--- a/notes/alpha.txt\n+++ b/notes/alpha.txt\n@@ -1 +1 @@\n"
                     "-not there\n+replacement\n"),
      QString(), &error);
  QVERIFY2(!broken.id.isEmpty(), qPrintable(error));

  const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({broken});
  QCOMPARE(outcomes.size(), 1);
  QVERIFY(!outcomes.first().ok);
  QVERIFY(!outcomes.first().error.isEmpty());
  QCOMPARE(outcomes.first().appliedCount, 0);
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
}

void GitGuiTest::revertBackupsDialogSelectsMultipleAndCombinesPatches() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QString error;

  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  const GitOperationResult discardAlpha =
      GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
  QVERIFY2(discardAlpha.ok, qPrintable(discardAlpha.error));
  QVERIFY(!GitPatchBackup::record(repo, discardAlpha.operation, discardAlpha.summary,
                                  discardAlpha.files, discardAlpha.worktreeBackupPatch,
                                  discardAlpha.indexBackupPatch, &error)
               .id.isEmpty());
  QTest::qWait(5);
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/gamma.txt"), "gamma\n"));
  const GitOperationResult discardGamma =
      GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
  QVERIFY2(discardGamma.ok, qPrintable(discardGamma.error));
  QVERIFY(!GitPatchBackup::record(repo, discardGamma.operation, discardGamma.summary,
                                  discardGamma.files, discardGamma.worktreeBackupPatch,
                                  discardGamma.indexBackupPatch, &error)
               .id.isEmpty());

  RevertBackupsDialog dialog({repo});
  QCOMPARE(dialog.rowCount(), 2);
  QVERIFY(!dialog.rowChecked(0));
  QVERIFY(!dialog.rowChecked(1));
  auto *applyBtn = dialog.findChild<QPushButton *>(QStringLiteral("backupApplyBtn"));
  auto *summary = dialog.findChild<QLabel *>(QStringLiteral("backupSummary"));
  auto *preview = dialog.findChild<DiffView *>(QStringLiteral("backupPreview"));
  QVERIFY(applyBtn && summary && preview);
  QVERIFY(!applyBtn->isEnabled());
  QVERIFY(summary->text().contains(QStringLiteral("2 stored")));

  dialog.setRowChecked(0, true);
  QVERIFY(applyBtn->isEnabled());
  QVERIFY(applyBtn->text().contains(QStringLiteral("1")));
  dialog.setRowChecked(1, true);
  QCOMPARE(dialog.selectedEntries().size(), 2);
  QVERIFY(applyBtn->text().contains(QStringLiteral("2")));
  const QString combined = dialog.combinedPatchText();
  QVERIFY(combined.contains(QStringLiteral("notes/alpha.txt")));
  QVERIFY(combined.contains(QStringLiteral("notes/gamma.txt")));
  QVERIFY(preview->sectionCount() >= 2);
  QCOMPARE(dialog.entryAt(0).operation, QStringLiteral("Discard"));
  QVERIFY(dialog.entryAt(-1).id.isEmpty());

  const QList<PatchBackupApplyOutcome> outcomes =
      GitPatchBackup::applyCombined(dialog.selectedEntries());
  QCOMPARE(outcomes.size(), 1);
  QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
  QCOMPARE(outcomes.first().appliedCount, 2);
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")),
           QByteArray("one\ntwo\nthree\n"));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/gamma.txt")), QByteArray("gamma\n"));
}

void GitGuiTest::revertBackupsDialogEmptyState() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  RevertBackupsDialog dialog({repo});
  QCOMPARE(dialog.rowCount(), 0);
  QVERIFY(dialog.selectedEntries().isEmpty());
  QVERIFY(dialog.combinedPatchText().isEmpty());
  auto *applyBtn = dialog.findChild<QPushButton *>(QStringLiteral("backupApplyBtn"));
  auto *summary = dialog.findChild<QLabel *>(QStringLiteral("backupSummary"));
  QVERIFY(applyBtn && summary);
  QVERIFY(!applyBtn->isEnabled());
  QVERIFY(summary->text().contains(QStringLiteral("No stored patches")));
  auto *preview = dialog.findChild<DiffView *>(QStringLiteral("backupPreview"));
  QVERIFY(preview);
  QCOMPARE(preview->sectionCount(), 0);
}

void GitGuiTest::allRepositoriesViewSearchHonorsHistoryOnlyFilters() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\nfour\n"));

  AllRepositoriesView view;
  view.setRepositories({repo});
  view.resize(900, 600);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  auto *search =
      view.findChild<CommonUi::SearchBar *>(QStringLiteral("allRepositoriesSearch"));
  QVERIFY(search);

  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")).isValid(), 10000);
  search->setText(QStringLiteral("message:fix"));
  QTRY_VERIFY_WITH_TIMEOUT(
      !findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")).isValid(), 10000);
  search->setText(QStringLiteral("**/*"));
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")).isValid(), 10000);
}

void GitGuiTest::allRepositoriesViewStagesUnstagesCommitsAndAmends() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));

  AllRepositoriesView view;
  view.setRepositories({repo});
  view.resize(1000, 680);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  auto *stageBtn = view.findChild<QPushButton *>(QStringLiteral("stageFileBtn"));
  auto *unstageBtn = view.findChild<QPushButton *>(QStringLiteral("unstageFileBtn"));
  auto *discardBtn = view.findChild<QPushButton *>(QStringLiteral("discardFileBtn"));
  auto *commitEdit = view.findChild<QLineEdit *>(QStringLiteral("commitMessageEdit"));
  auto *amendCheck = view.findChild<QCheckBox *>(QStringLiteral("amendCheckBox"));
  auto *commitBtn = view.findChild<QPushButton *>(QStringLiteral("commitBtn"));
  auto *revertBtn = view.findChild<QPushButton *>(QStringLiteral("revertBackupsBtn"));
  QVERIFY(stageBtn && unstageBtn && discardBtn && commitEdit && amendCheck && commitBtn && revertBtn);

  // Nothing is selected and no message typed yet.
  QVERIFY(!stageBtn->isEnabled());
  QVERIFY(!unstageBtn->isEnabled());
  QVERIFY(!discardBtn->isEnabled());
  QVERIFY(!commitBtn->isEnabled());

  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")).isValid(), 10000);
  tree->setCurrentIndex(findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")));
  QApplication::processEvents();
  QVERIFY(stageBtn->isEnabled());
  QVERIFY(!unstageBtn->isEnabled());
  QVERIFY(discardBtn->isEnabled());

  stageBtn->click();
  QVERIFY2(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")})
               .contains(QStringLiteral("M  notes/alpha.txt")),
           qPrintable(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")})));
  QCOMPARE(GitPatchBackup::list(repo).size(), 1);
  QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Stage"));
  QTRY_VERIFY_WITH_TIMEOUT(unstageBtn->isEnabled(), 10000);

  unstageBtn->click();
  QVERIFY(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")})
              .contains(QStringLiteral("M notes/alpha.txt")));
  QCOMPARE(GitPatchBackup::list(repo).size(), 2);
  QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Unstage"));
  QTRY_VERIFY_WITH_TIMEOUT(stageBtn->isEnabled(), 10000);

  stageBtn->click();
  QCOMPARE(GitPatchBackup::list(repo).size(), 3);
  commitEdit->setText(QStringLiteral("ui commit"));
  QApplication::processEvents();
  QVERIFY(commitBtn->isEnabled());
  commitBtn->click();
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("log"), QStringLiteral("-1"),
                              QStringLiteral("--pretty=%s")}),
           QStringLiteral("ui commit"));
  QCOMPARE(GitPatchBackup::list(repo).size(), 4);
  QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Commit"));
  QVERIFY(commitEdit->text().isEmpty());
  QVERIFY(!commitBtn->isEnabled());
  QTRY_VERIFY_WITH_TIMEOUT(!view.repositoryHasStagedChanges(repo), 5000);

  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\nfour\n"));
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")).isValid(), 10000);
  tree->setCurrentIndex(findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")));
  QApplication::processEvents();
  stageBtn->click();
  QVERIFY(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")})
              .contains(QStringLiteral("M  notes/alpha.txt")));
  QCOMPARE(GitPatchBackup::list(repo).size(), 5);

  amendCheck->setChecked(true);
  QApplication::processEvents();
  QCOMPARE(commitBtn->text(), QStringLiteral("Amend"));
  QVERIFY(commitBtn->isEnabled());
  commitEdit->setText(QStringLiteral("amended ui"));
  commitBtn->click();
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("log"), QStringLiteral("-1"),
                              QStringLiteral("--pretty=%s")}),
           QStringLiteral("amended ui"));
  QCOMPARE(gitOutputAt(repo, {QStringLiteral("rev-list"), QStringLiteral("--count"),
                              QStringLiteral("HEAD")}),
           QStringLiteral("3"));
  QCOMPARE(GitPatchBackup::list(repo).size(), 6);
  QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Amend"));
  QVERIFY(!amendCheck->isChecked());
}

void GitGuiTest::allRepositoriesViewDiscardsAndRevertsStoredBackups() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "one\ntwo\nthree\n"));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/gamma.txt"), "gamma\n"));

  AllRepositoriesView view;
  view.setRepositories({repo});
  view.resize(1000, 680);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  auto *discardBtn = view.findChild<QPushButton *>(QStringLiteral("discardFileBtn"));
  auto *revertBtn = view.findChild<QPushButton *>(QStringLiteral("revertBackupsBtn"));
  QVERIFY(discardBtn && revertBtn);

  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")).isValid(), 10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, QStringLiteral("notes/gamma.txt")).isValid(), 10000);
  tree->setCurrentIndex(findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")));
  QApplication::processEvents();
  discardBtn->click();
  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
  QVERIFY(QFileInfo::exists(repo + QStringLiteral("/notes/gamma.txt")));
  QCOMPARE(GitPatchBackup::list(repo).size(), 1);
  QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Discard"));
  QTRY_VERIFY_WITH_TIMEOUT(
      !findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")).isValid(), 10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, QStringLiteral("notes/gamma.txt")).isValid(), 10000);

  tree->setCurrentIndex(findAggregateFileIndex(model, repo, QStringLiteral("notes/gamma.txt")));
  QApplication::processEvents();
  discardBtn->click();
  QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/notes/gamma.txt")));
  QCOMPARE(GitPatchBackup::list(repo).size(), 2);
  QTRY_COMPARE_WITH_TIMEOUT(GitQuery::workingTreeChanges(repo).size(), 0, 5000);

  int dialogRows = -1;
  bool applyEnabledAfterChecks = false;
  QString dialogCombinedPatch;
  withNextModal(
      [&](QWidget *modal) {
        auto *dialog = qobject_cast<RevertBackupsDialog *>(modal);
        if (!dialog) {
          return false;
        }
        dialogRows = dialog->rowCount();
        if (dialogRows != 2) {
          return false;
        }
        dialog->setRowChecked(0, true);
        dialog->setRowChecked(1, true);
        dialogCombinedPatch = dialog->combinedPatchText();
        auto *applyBtn = dialog->findChild<QPushButton *>(QStringLiteral("backupApplyBtn"));
        applyEnabledAfterChecks = applyBtn && applyBtn->isEnabled();
        dialog->accept();
        return true;
      },
      [&]() { revertBtn->click(); });
  QCOMPARE(dialogRows, 2);
  QVERIFY(applyEnabledAfterChecks);
  QVERIFY(dialogCombinedPatch.contains(QStringLiteral("notes/alpha.txt")));
  QVERIFY(dialogCombinedPatch.contains(QStringLiteral("notes/gamma.txt")));

  QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")),
           QByteArray("one\ntwo\nthree\n"));
  QCOMPARE(contentAt(repo, QStringLiteral("notes/gamma.txt")), QByteArray("gamma\n"));
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")).isValid(), 10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, QStringLiteral("notes/gamma.txt")).isValid(), 10000);
}

void GitGuiTest::startupLoadsOnlyAllRepositoriesAndCompactHistoryControls() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(OpenRepositories().save({}));

  GitGuiWindow window(repo);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *tabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(tabs);
  QCOMPARE(window.tabCount(), 3);
  QVERIFY(window.findChild<AllRepositoriesView *>(QStringLiteral("allRepositoriesView")));
  // Neither the history view nor any repository tab is materialized at launch.
  QVERIFY(!window.findChild<AllHistoryView *>(QStringLiteral("allHistoryView")));
  QVERIFY(!window.findChild<MainWindow *>());
  QCOMPARE(tabs->widget(2)->objectName(), QStringLiteral("repositoryPlaceholder"));
  QCOMPARE(window.openRepositories().size(), 1);

  // Opening All history creates only that view; the repository tab stays lazy.
  tabs->setCurrentIndex(1);
  QApplication::processEvents();
  auto *historyView = window.findChild<AllHistoryView *>(QStringLiteral("allHistoryView"));
  QVERIFY(historyView);
  QVERIFY(!window.findChild<MainWindow *>());
  auto *historySearch =
      historyView->findChild<CommonUi::SearchBar *>(QStringLiteral("allHistorySearch"));
  QVERIFY(historySearch);
  QVERIFY(historySearch->property(CommonUi::StyleProperties::Compact).toBool());
  auto *historySee =
      historyView->findChild<QPushButton *>(QStringLiteral("seeAllRepoChangesBtn"));
  QVERIFY(historySee);
  QVERIFY(qobject_cast<CommonUi::SmallButton *>(historySee));
  auto *presentation = historyView->findChild<CommonUi::ButtonGroup *>(
      QStringLiteral("historyPresentationButtons"));
  QVERIFY(presentation);
  QCOMPARE(presentation->buttonSize(), CommonUi::ButtonSize::S);

  // Selecting the repository tab materializes its MainWindow then.
  tabs->setCurrentIndex(2);
  QApplication::processEvents();
  MainWindow *repoView = window.tabAt(2);
  QVERIFY(repoView);
  QVERIFY(window.findChild<MainWindow *>());
  auto *repoSee = repoView->findChild<QPushButton *>(QStringLiteral("seeAllRepoChangesBtn"));
  QVERIFY(repoSee);
  QVERIFY(qobject_cast<CommonUi::SmallButton *>(repoSee));
}

void GitGuiTest::windowTitleFollowsTabAndRemoteOrigin() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoPath = dir.filePath(QStringLiteral("origin-repo"));
  QVERIFY(makeTwoCommitRepo(repoPath));
  const QString remoteUrl = QStringLiteral("https://github.com/testowner/testrepo.git");
  QVERIFY(runGitAt(repoPath, {QStringLiteral("remote"), QStringLiteral("add"),
                               QStringLiteral("origin"), remoteUrl}));
  QVERIFY(OpenRepositories().save({}));

  GitGuiWindow window(repoPath);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *tabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(tabs);

  // Tab 0 is All repositories
  QCOMPARE(window.currentIndex(), 0);
  QCOMPARE(window.windowTitle(), QStringLiteral("All repositories"));

  // Tab 1 is All history
  tabs->setCurrentIndex(1);
  QApplication::processEvents();
  QCOMPARE(window.windowTitle(), QStringLiteral("All history"));

  // Tab 2 is the individual repo with origin
  tabs->setCurrentIndex(2);
  QApplication::processEvents();
  QCOMPARE(window.windowTitle(), remoteUrl);

  // Make an unsaved edit in the repo tab
  MainWindow *repoView = window.tabAt(2);
  QVERIFY(repoView);
  repoView->setViewMode(MainWindow::ViewMode::Edit);
  QApplication::processEvents();
  auto *pane = repoView->findChild<FileEditorPane *>();
  QVERIFY(pane);
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("unsaved text\n"));
  QApplication::processEvents();
  QCOMPARE(window.windowTitle(), QStringLiteral("* %1").arg(remoteUrl));

  // Discard changes
  repoView->discardUnsavedChanges();
  QApplication::processEvents();
  QCOMPARE(window.windowTitle(), remoteUrl);
}

void GitGuiTest::windowTitleTracksTabsAndOrigins_data() {
  QTest::addColumn<QString>("scenario");
  QTest::addColumn<int>("tabIndex");
  QTest::addColumn<QString>("expectedTitlePrefix");

  QTest::newRow("tab0-all-repos")
      << QStringLiteral("tab0-all-repos") << 0 << QStringLiteral("All repositories");
  QTest::newRow("tab1-all-history")
      << QStringLiteral("tab1-all-history") << 1 << QStringLiteral("All history");
  QTest::newRow("tab2-alice-repo")
      << QStringLiteral("tab2-alice-repo") << 2 << QStringLiteral("https://github.com/alice/common-name.git");
  QTest::newRow("tab3-bob-repo")
      << QStringLiteral("tab3-bob-repo") << 3 << QStringLiteral("git@github.com:bob/common-name.git");
  QTest::newRow("tab4-no-origin-native-path")
      << QStringLiteral("tab4-no-origin-native-path") << 4 << QStringLiteral("@native-path");
}

void GitGuiTest::windowTitleTracksTabsAndOrigins() {
  QFETCH(QString, scenario);
  QFETCH(int, tabIndex);
  QFETCH(QString, expectedTitlePrefix);

  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  const QString repoA = dir.filePath(QStringLiteral("alice_dir/common-name"));
  const QString repoB = dir.filePath(QStringLiteral("bob_dir/common-name"));
  const QString repoC = dir.filePath(QStringLiteral("local_dir/common-name"));

  QVERIFY(makeTwoCommitRepo(repoA));
  QVERIFY(makeTwoCommitRepo(repoB));
  QVERIFY(makeTwoCommitRepo(repoC));

  const QString urlA = QStringLiteral("https://github.com/alice/common-name.git");
  const QString urlB = QStringLiteral("git@github.com:bob/common-name.git");
  QVERIFY(runGitAt(repoA, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), urlA}));
  QVERIFY(runGitAt(repoB, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), urlB}));

  QVERIFY(OpenRepositories().save({}));
  GitGuiWindow window(repoA);
  window.addRepositoryTab(repoB);
  window.addRepositoryTab(repoC);

  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QCOMPARE(window.tabCount(), 5);

  auto *tabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(tabs);

  tabs->setCurrentIndex(tabIndex);
  QApplication::processEvents();

  QString expectedTitle = expectedTitlePrefix;
  if (expectedTitle == QStringLiteral("@native-path")) {
    expectedTitle = QDir::toNativeSeparators(GitQuery::findRepositoryRoot(repoC));
  }
  QCOMPARE(window.windowTitle(), expectedTitle);

  if (tabIndex == 2) {
    MainWindow *repoView = window.tabAt(2);
    QVERIFY(repoView);
    repoView->setViewMode(MainWindow::ViewMode::Edit);
    QApplication::processEvents();
    auto *pane = repoView->findChild<FileEditorPane *>();
    QVERIFY(pane);
    pane->editor()->moveCursor(QTextCursor::End);
    pane->editor()->insertPlainText(QStringLiteral("dirty edit\n"));
    QApplication::processEvents();
    QCOMPARE(window.windowTitle(), QStringLiteral("* %1").arg(expectedTitle));

    repoView->discardUnsavedChanges();
    QApplication::processEvents();
    QCOMPARE(window.windowTitle(), expectedTitle);
  }
}

void GitGuiTest::allRepositoriesViewEditingAndSaving_data() {
  QTest::addColumn<QString>("action");
  QTest::addColumn<QString>("targetFile");
  QTest::addColumn<bool>("stageFirst");
  QTest::addColumn<bool>("untracked");

  QTest::newRow("ctrl-s-saves-editor")
      << QStringLiteral("ctrl-s") << QStringLiteral("notes/alpha.txt") << false << false;
  QTest::newRow("save-active-editor-slot")
      << QStringLiteral("save-slot") << QStringLiteral("notes/alpha.txt") << false << false;
  QTest::newRow("ctrl-e-toggles-editor")
      << QStringLiteral("ctrl-e-toggle") << QStringLiteral("notes/alpha.txt") << false << false;
  QTest::newRow("double-click-opens-editor")
      << QStringLiteral("double-click") << QStringLiteral("notes/alpha.txt") << false << false;
  QTest::newRow("edit-staged-file")
      << QStringLiteral("ctrl-s") << QStringLiteral("notes/alpha.txt") << true << false;
  QTest::newRow("edit-untracked-file")
      << QStringLiteral("ctrl-s") << QStringLiteral("notes/new_untracked.txt") << false << true;
}

void GitGuiTest::allRepositoriesViewEditingAndSaving() {
  QFETCH(QString, action);
  QFETCH(QString, targetFile);
  QFETCH(bool, stageFirst);
  QFETCH(bool, untracked);

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));

  const QString fullTarget = QDir(repo).filePath(targetFile);
  if (untracked) {
    QVERIFY(writeBytesAt(fullTarget, "untracked-base\n"));
  } else if (stageFirst) {
    QVERIFY(writeBytesAt(fullTarget, "staged-base\n"));
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), targetFile}));
  } else {
    QVERIFY(writeBytesAt(fullTarget, "modified-base\n"));
  }

  AllRepositoriesView view;
  view.setRepositories({repo});
  view.resize(1000, 680);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  auto *stack = view.findChild<QStackedWidget *>(QStringLiteral("allRepositoryDetailStack"));
  QVERIFY(tree && model && stack);

  QTRY_VERIFY_WITH_TIMEOUT(findAggregateFileIndex(model, repo, targetFile).isValid(), 10000);
  const QModelIndex fileIdx = findAggregateFileIndex(model, repo, targetFile);
  tree->setCurrentIndex(fileIdx);
  QApplication::processEvents();

  if (action == QStringLiteral("ctrl-e-toggle")) {
    view.toggleSelectedEditor();
    QTRY_VERIFY(stack->currentWidget() && stack->currentWidget()->inherits("FileEditorPane"));
    view.toggleSelectedEditor();
    QTRY_VERIFY(stack->currentWidget() != nullptr && !stack->currentWidget()->inherits("FileEditorPane"));
    return;
  }

  if (action == QStringLiteral("double-click")) {
    emit tree->doubleClicked(fileIdx);
    QTRY_VERIFY(stack->currentWidget() && stack->currentWidget()->inherits("FileEditorPane"));
    return;
  }

  view.toggleSelectedEditor();
  auto *pane = qobject_cast<FileEditorPane *>(stack->currentWidget());
  QVERIFY(pane);
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("extra-saved-line\n"));
  QVERIFY(pane->isDirty());

  if (action == QStringLiteral("ctrl-s")) {
    pane->editor()->setFocus();
    keyClickWithModifiers(pane->editor(), Qt::Key_S, Qt::ControlModifier);
  } else {
    view.saveActiveEditor();
  }

  QTRY_VERIFY(!pane->isDirty());
  const QByteArray diskContent = readBytesAt(fullTarget);
  QVERIFY(diskContent.contains("extra-saved-line"));
  QTRY_VERIFY(!fileIdx.data(AggregateGitModel::UnsavedRole).toBool());
}

void GitGuiTest::imageDiffViewPreviewsAndOverlaysDifferences() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoPath = dir.filePath(QStringLiteral("image-repo"));
  QVERIFY(QDir().mkpath(repoPath) && initRepo(repoPath));

  const auto makePng = [](const QColor &color) -> QByteArray {
    QImage img(16, 16, QImage::Format_ARGB32);
    img.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "PNG");
    return bytes;
  };

  const QString imageRelPath = QStringLiteral("assets/logo.png");
  const QString fullImagePath = QDir(repoPath).filePath(imageRelPath);
  QVERIFY(writeBytesAt(fullImagePath, makePng(Qt::red)));
  QVERIFY(runGitAt(repoPath, {QStringLiteral("add"), QStringLiteral(".")}));
  QVERIFY(runGitAt(repoPath, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("add logo")}));

  // Modify the image: green with a blue dot
  QImage modified(16, 16, QImage::Format_ARGB32);
  modified.fill(Qt::green);
  modified.setPixelColor(8, 8, Qt::blue);
  QByteArray modifiedBytes;
  QBuffer buf(&modifiedBytes);
  buf.open(QIODevice::WriteOnly);
  modified.save(&buf, "PNG");
  QVERIFY(writeBytesAt(fullImagePath, modifiedBytes));

  MainWindow window(repoPath, QStringLiteral("*.png"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  QVERIFY(listView);
  QTRY_COMPARE(listView->model()->rowCount(), 2); // 1 working tree + 1 commit

  listView->setCurrentIndex(listView->model()->index(0, 0));
  QApplication::processEvents();

  auto *imageDiff = window.findChild<ImageDiffView *>(QStringLiteral("imageDiffView"));
  QVERIFY(imageDiff);
  QTRY_VERIFY(imageDiff->isVisible());
  QCOMPARE(imageDiff->currentMode(), ImageDiffView::Mode::SideBySide);
  QVERIFY(!imageDiff->oldImage().isNull());
  QVERIFY(!imageDiff->newImage().isNull());
  QVERIFY(imageDiff->diffPixelCount() > 0);

  auto *overlayBtn = imageDiff->findChild<QPushButton *>(QStringLiteral("imageDiffOverlayBtn"));
  auto *diffBtn = imageDiff->findChild<QPushButton *>(QStringLiteral("imageDiffDifferenceBtn"));
  auto *sideBtn = imageDiff->findChild<QPushButton *>(QStringLiteral("imageDiffSideBySideBtn"));
  auto *toggleBtn = imageDiff->findChild<CommonUi::SmallButton *>(QStringLiteral("imageDiffToggleBtn"));
  auto *slider = imageDiff->findChild<QSlider *>(QStringLiteral("imageDiffOpacitySlider"));
  QVERIFY(overlayBtn && diffBtn && sideBtn && toggleBtn && slider);

  overlayBtn->click();
  QApplication::processEvents();
  QCOMPARE(imageDiff->currentMode(), ImageDiffView::Mode::Overlay);
  QVERIFY(slider->isVisible());
  QVERIFY(toggleBtn->isVisible());

  slider->setValue(75);
  QCOMPARE(imageDiff->opacityPercent(), 75);

  toggleBtn->click();
  QApplication::processEvents();

  diffBtn->click();
  QApplication::processEvents();
  QCOMPARE(imageDiff->currentMode(), ImageDiffView::Mode::Difference);
  QVERIFY(!imageDiff->diffImage().isNull());

  sideBtn->click();
  QApplication::processEvents();
  QCOMPARE(imageDiff->currentMode(), ImageDiffView::Mode::SideBySide);
}

void GitGuiTest::imageDiffViewModesAndScenarios_data() {
  QTest::addColumn<QString>("scenario");
  QTest::addColumn<int>("widthA");
  QTest::addColumn<int>("heightA");
  QTest::addColumn<int>("widthB");
  QTest::addColumn<int>("heightB");
  QTest::addColumn<int>("expectedDiffPixels");
  QTest::addColumn<bool>("expectModeButtons");

  QTest::newRow("modified-png")
      << QStringLiteral("modified-png") << 16 << 16 << 16 << 16 << 4 << true;
  QTest::newRow("identical-png")
      << QStringLiteral("identical-png") << 16 << 16 << 16 << 16 << 0 << true;
  QTest::newRow("different-dimensions-png")
      << QStringLiteral("diff-dims-png") << 16 << 16 << 32 << 24 << 768 << true;
  QTest::newRow("added-image-only")
      << QStringLiteral("added-only") << 0 << 0 << 20 << 20 << 0 << false;
  QTest::newRow("deleted-image-only")
      << QStringLiteral("deleted-only") << 20 << 20 << 0 << 0 << 0 << false;
  QTest::newRow("bmp-format")
      << QStringLiteral("bmp-format") << 12 << 12 << 12 << 12 << 4 << true;
  QTest::newRow("corrupt-bytes")
      << QStringLiteral("corrupt-bytes") << 0 << 0 << 0 << 0 << 0 << false;
}

void GitGuiTest::imageDiffViewModesAndScenarios() {
  QFETCH(QString, scenario);
  QFETCH(int, widthA);
  QFETCH(int, heightA);
  QFETCH(int, widthB);
  QFETCH(int, heightB);
  QFETCH(int, expectedDiffPixels);
  QFETCH(bool, expectModeButtons);

  const auto makeTestPng = [](int w, int h, const QColor &fill, int diffPixels = 0) -> QByteArray {
    if (w <= 0 || h <= 0) return {};
    QImage img(w, h, QImage::Format_ARGB32);
    img.fill(fill);
    if (diffPixels > 0) {
      int count = 0;
      for (int y = 0; y < h && count < diffPixels; ++y) {
        for (int x = 0; x < w && count < diffPixels; ++x) {
          img.setPixelColor(x, y, Qt::blue);
          ++count;
        }
      }
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "PNG");
    return bytes;
  };

  const auto makeTestBmp = [](int w, int h, const QColor &fill, int diffPixels = 0) -> QByteArray {
    if (w <= 0 || h <= 0) return {};
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(fill);
    if (diffPixels > 0) {
      int count = 0;
      for (int y = 0; y < h && count < diffPixels; ++y) {
        for (int x = 0; x < w && count < diffPixels; ++x) {
          img.setPixelColor(x, y, Qt::blue);
          ++count;
        }
      }
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "BMP");
    return bytes;
  };

  QByteArray oldData;
  QByteArray newData;
  QString filePath = QStringLiteral("image.png");

  if (scenario == QStringLiteral("modified-png")) {
    oldData = makeTestPng(widthA, heightA, Qt::red);
    newData = makeTestPng(widthB, heightB, Qt::red, 4);
  } else if (scenario == QStringLiteral("identical-png")) {
    oldData = makeTestPng(widthA, heightA, Qt::red);
    newData = makeTestPng(widthB, heightB, Qt::red);
  } else if (scenario == QStringLiteral("diff-dims-png")) {
    oldData = makeTestPng(widthA, heightA, Qt::red);
    newData = makeTestPng(widthB, heightB, Qt::green);
  } else if (scenario == QStringLiteral("added-only")) {
    newData = makeTestPng(widthB, heightB, Qt::green);
  } else if (scenario == QStringLiteral("deleted-only")) {
    oldData = makeTestPng(widthA, heightA, Qt::red);
  } else if (scenario == QStringLiteral("bmp-format")) {
    filePath = QStringLiteral("image.bmp");
    oldData = makeTestBmp(widthA, heightA, Qt::red);
    newData = makeTestBmp(widthB, heightB, Qt::red, 4);
  } else if (scenario == QStringLiteral("corrupt-bytes")) {
    oldData = "not-an-image";
    newData = "also-not-an-image";
  }

  ImageDiffView view;
  view.resize(600, 400);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  view.setImageDiff(oldData, newData, QStringLiteral("OLD"), QStringLiteral("NEW"), filePath);

  auto *modeButtons = view.findChild<CommonUi::ButtonGroup *>(QStringLiteral("imageDiffModeButtons"));
  auto *overlayControls = view.findChild<QWidget *>(QStringLiteral("imageDiffOverlayControls"));
  auto *toggleBtn = view.findChild<CommonUi::SmallButton *>(QStringLiteral("imageDiffToggleBtn"));
  auto *slider = view.findChild<QSlider *>(QStringLiteral("imageDiffOpacitySlider"));
  auto *sideBtn = view.findChild<QPushButton *>(QStringLiteral("imageDiffSideBySideBtn"));
  auto *overlayBtn = view.findChild<QPushButton *>(QStringLiteral("imageDiffOverlayBtn"));
  auto *diffBtn = view.findChild<QPushButton *>(QStringLiteral("imageDiffDifferenceBtn"));
  QVERIFY(modeButtons && overlayControls && toggleBtn && slider && sideBtn && overlayBtn && diffBtn);

  QCOMPARE(modeButtons->isVisible(), expectModeButtons);

  if (!expectModeButtons) {
    if (scenario == QStringLiteral("added-only")) {
      QVERIFY(view.oldImage().isNull());
      QVERIFY(!view.newImage().isNull());
    } else if (scenario == QStringLiteral("deleted-only")) {
      QVERIFY(!view.oldImage().isNull());
      QVERIFY(view.newImage().isNull());
    } else if (scenario == QStringLiteral("corrupt-bytes")) {
      QVERIFY(view.oldImage().isNull());
      QVERIFY(view.newImage().isNull());
      const auto *infoLabel = view.findChild<QLabel *>(QStringLiteral("imageDiffInfo"));
      QVERIFY(infoLabel);
      QVERIFY(infoLabel->text().contains(QStringLiteral("Could not decode image"),
                                         Qt::CaseInsensitive));
    }
    return;
  }

  QCOMPARE(view.diffPixelCount(), expectedDiffPixels);
  QCOMPARE(view.currentMode(), ImageDiffView::Mode::SideBySide);
  QVERIFY(!overlayControls->isVisible());

  overlayBtn->click();
  QApplication::processEvents();
  QCOMPARE(view.currentMode(), ImageDiffView::Mode::Overlay);
  QVERIFY(overlayControls->isVisible());

  slider->setValue(20);
  QCOMPARE(view.opacityPercent(), 20);
  slider->setValue(80);
  QCOMPARE(view.opacityPercent(), 80);

  toggleBtn->click();
  QApplication::processEvents();

  diffBtn->click();
  QApplication::processEvents();
  QCOMPARE(view.currentMode(), ImageDiffView::Mode::Difference);
  QVERIFY(!overlayControls->isVisible());
  QVERIFY(!view.diffImage().isNull());

  sideBtn->click();
  QApplication::processEvents();
  QCOMPARE(view.currentMode(), ImageDiffView::Mode::SideBySide);

  view.setStackedPresentation(true);
  QCOMPARE(view.height(), 260);
  view.setStackedPresentation(false);
  QCOMPARE(view.maximumHeight(), QWIDGETSIZE_MAX);

  view.clear();
  QVERIFY(view.oldImage().isNull());
  QVERIFY(view.newImage().isNull());
  QCOMPARE(view.diffPixelCount(), 0);
}

void GitGuiTest::imageDiffViewRejectsOversizedImages() {
  const auto makeTestPng = [](int w, int h) -> QByteArray {
    QImage img(w, h, QImage::Format_ARGB32);
    img.fill(Qt::red);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "PNG");
    return bytes;
  };

  const QByteArray oldData = makeTestPng(16, 16);
  const QByteArray oversizedData = makeTestPng(ImageDiffView::kMaxImageDimension + 1, 1);

  ImageDiffView view;
  view.setImageDiff(oldData, oversizedData, QStringLiteral("OLD"), QStringLiteral("NEW"),
                    QStringLiteral("wide.png"));
  QVERIFY(view.oldImage().isNull());
  QVERIFY(view.newImage().isNull());
  QVERIFY(view.diffImage().isNull());
  const auto *infoLabel = view.findChild<QLabel *>(QStringLiteral("imageDiffInfo"));
  QVERIFY(infoLabel);
  QVERIFY(infoLabel->text().contains(QStringLiteral("too large"), Qt::CaseInsensitive));

  // A combined difference canvas larger than the pixel limit is rejected even
  // when both sides individually fit.
  const QByteArray narrowTall = makeTestPng(1, ImageDiffView::kMaxImageDimension);
  const QByteArray wideShort = makeTestPng(ImageDiffView::kMaxImageDimension, 1);
  view.setImageDiff(narrowTall, wideShort, QStringLiteral("OLD"), QStringLiteral("NEW"),
                    QStringLiteral("extreme.png"));
  QVERIFY(view.oldImage().isNull());
  QVERIFY(view.newImage().isNull());
  QVERIFY(infoLabel->text().contains(QStringLiteral("too large"), Qt::CaseInsensitive));
}

void GitGuiTest::mainWindowImageDiffIntegration() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoPath = dir.filePath(QStringLiteral("mw-image-repo"));
  QVERIFY(QDir().mkpath(repoPath) && initRepo(repoPath));

  const auto makePng = [](const QColor &color) -> QByteArray {
    QImage img(16, 16, QImage::Format_ARGB32);
    img.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "PNG");
    return bytes;
  };

  const QString imagePath = QDir(repoPath).filePath(QStringLiteral("badge.png"));
  const QString textPath = QDir(repoPath).filePath(QStringLiteral("notes.txt"));
  QVERIFY(writeBytesAt(imagePath, makePng(Qt::red)));
  QVERIFY(writeBytesAt(textPath, "initial text\n"));
  QVERIFY(runGitAt(repoPath, {QStringLiteral("add"), QStringLiteral(".")}));
  QVERIFY(runGitAt(repoPath, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init files")}));

  QVERIFY(writeBytesAt(imagePath, makePng(Qt::blue)));
  QVERIFY(writeBytesAt(textPath, "modified text\n"));

  MainWindow window(repoPath, QStringLiteral("**/*"));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *listView = window.findChild<QListView *>(QStringLiteral("resultsListView"));
  auto *diffView = window.findChild<DiffView *>(QStringLiteral("diffView"));
  auto *imageDiffView = window.findChild<ImageDiffView *>(QStringLiteral("imageDiffView"));
  auto *copyBtn = window.findChild<QPushButton *>(QStringLiteral("copyContentBtn"));
  QVERIFY(listView && diffView && imageDiffView && copyBtn);

  QTRY_COMPARE_WITH_TIMEOUT(listView->model()->rowCount(), 4, 10000);

  int imageRow = -1;
  int textRow = -1;
  for (int row = 0; row < listView->model()->rowCount(); ++row) {
    const QString path = listView->model()->index(row, 0).data(GitItemDelegate::FilePathRole).toString();
    const bool isWt = listView->model()->index(row, 0).data(GitItemDelegate::WorkingTreeRole).toBool();
    if (path == QStringLiteral("badge.png") && isWt) imageRow = row;
    if (path == QStringLiteral("notes.txt") && isWt) textRow = row;
  }
  QVERIFY(imageRow >= 0);
  QVERIFY(textRow >= 0);
  listView->setCurrentIndex(listView->model()->index(imageRow, 0));
  QApplication::processEvents();
  QTRY_VERIFY(imageDiffView->isVisible());
  QVERIFY(!diffView->isVisible());
  QCOMPARE(imageDiffView->currentMode(), ImageDiffView::Mode::SideBySide);
  QVERIFY(!imageDiffView->oldImage().isNull());
  QVERIFY(!imageDiffView->newImage().isNull());

  copyBtn->click();

  listView->setCurrentIndex(listView->model()->index(textRow, 0));
  QApplication::processEvents();
  QTRY_VERIFY(diffView->isVisible());
  QVERIFY(!imageDiffView->isVisible());
  QVERIFY(diffView->plainText().contains(QStringLiteral("+modified text")));

  listView->setCurrentIndex(listView->model()->index(imageRow, 0));
  QApplication::processEvents();
  QTRY_VERIFY(imageDiffView->isVisible());
  QVERIFY(!diffView->isVisible());

  // A stale worker result must not override a newer selection.
  listView->setCurrentIndex(listView->model()->index(imageRow, 0));
  listView->setCurrentIndex(listView->model()->index(textRow, 0));
  QApplication::processEvents();
  QTRY_VERIFY(diffView->isVisible());
  QTest::qWait(50);
  QVERIFY(!imageDiffView->isVisible());
  QVERIFY(diffView->isVisible());
}

void GitGuiTest::allRepositoriesViewImageDiffIntegration() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoPath = dir.filePath(QStringLiteral("allrepo-img"));
  QVERIFY(QDir().mkpath(repoPath) && initRepo(repoPath));

  const auto makePng = [](const QColor &color) -> QByteArray {
    QImage img(16, 16, QImage::Format_ARGB32);
    img.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "PNG");
    return bytes;
  };

  const QString imagePath = QDir(repoPath).filePath(QStringLiteral("art.png"));
  QVERIFY(writeBytesAt(imagePath, makePng(Qt::yellow)));
  QVERIFY(runGitAt(repoPath, {QStringLiteral("add"), QStringLiteral(".")}));
  QVERIFY(runGitAt(repoPath, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init art")}));

  QVERIFY(writeBytesAt(imagePath, makePng(Qt::cyan)));

  AllRepositoriesView view;
  view.setRepositories({repoPath});
  view.resize(1000, 680);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  auto *stack = view.findChild<QStackedWidget *>(QStringLiteral("allRepositoryDetailStack"));
  auto *imageDiff = view.findChild<ImageDiffView *>(QStringLiteral("allRepositoryImageDiff"));
  auto *seeAllBtn = view.findChild<QPushButton *>(QStringLiteral("seeAllChangesBtn"));
  auto *editBtn = view.findChild<QPushButton *>(QStringLiteral("editAggregateFileBtn"));
  QVERIFY(tree && model && stack && imageDiff && seeAllBtn && editBtn);

  QTRY_VERIFY_WITH_TIMEOUT(findAggregateFileIndex(model, repoPath, QStringLiteral("art.png")).isValid(), 10000);
  const QModelIndex imgIdx = findAggregateFileIndex(model, repoPath, QStringLiteral("art.png"));
  tree->setCurrentIndex(imgIdx);
  QApplication::processEvents();

  QTRY_COMPARE(stack->currentWidget(), imageDiff);
  QVERIFY(!imageDiff->oldImage().isNull());
  QVERIFY(!imageDiff->newImage().isNull());
  QVERIFY(!editBtn->isEnabled());

  seeAllBtn->click();
  QApplication::processEvents();
  auto *scroll = view.findChild<QScrollArea *>(QStringLiteral("allChangesScroll"));
  QVERIFY(scroll);
  QTRY_COMPARE(stack->currentWidget(), scroll);
  QTRY_VERIFY(scroll->findChild<ImageDiffView *>() != nullptr);
  auto *stackedImageDiff = scroll->findChild<ImageDiffView *>();
  QVERIFY(stackedImageDiff);
  QVERIFY(!stackedImageDiff->oldImage().isNull());
  QVERIFY(!stackedImageDiff->newImage().isNull());

  seeAllBtn->click();
  QApplication::processEvents();
  QTRY_COMPARE(stack->currentWidget(), imageDiff);
}

void GitGuiTest::aggregateModelSplitsStagedAndChangesBranches_data() {
  QTest::addColumn<QString>("indexStatus");
  QTest::addColumn<QString>("worktreeStatus");
  QTest::addColumn<bool>("untracked");
  QTest::addColumn<QString>("status");
  QTest::addColumn<bool>("expectStaged");
  QTest::addColumn<bool>("expectChanges");

  QTest::newRow("unstaged-modified") << QStringLiteral(" ") << QStringLiteral("M")
                                      << false << QStringLiteral("M") << false << true;
  QTest::newRow("staged-modified") << QStringLiteral("M") << QStringLiteral(" ")
                                    << false << QStringLiteral("M") << true << false;
  QTest::newRow("staged-and-modified") << QStringLiteral("M") << QStringLiteral("M")
                                       << false << QStringLiteral("M") << true << false;
  QTest::newRow("untracked") << QStringLiteral("?") << QStringLiteral("?") << true
                              << QStringLiteral("A") << false << true;
  QTest::newRow("staged-new") << QStringLiteral("A") << QStringLiteral(" ")
                              << false << QStringLiteral("A") << true << false;
  QTest::newRow("staged-new-plus-edit") << QStringLiteral("A") << QStringLiteral("M")
                                        << false << QStringLiteral("A") << true << false;
  QTest::newRow("staged-deleted") << QStringLiteral("D") << QStringLiteral(" ")
                                  << false << QStringLiteral("D") << true << false;
  QTest::newRow("unstaged-deleted") << QStringLiteral(" ") << QStringLiteral("D")
                                    << false << QStringLiteral("D") << false << true;
  QTest::newRow("staged-rename") << QStringLiteral("R") << QStringLiteral(" ")
                                 << false << QStringLiteral("R") << true << false;
  QTest::newRow("ignored-status") << QStringLiteral("!") << QStringLiteral("!")
                                 << false << QStringLiteral("!") << false << true;
  QTest::newRow("unstaged-typechange") << QStringLiteral(" ") << QStringLiteral("T")
                                       << false << QStringLiteral("T") << false << true;
  QTest::newRow("staged-new-plus-delete") << QStringLiteral("A") << QStringLiteral("D")
                                          << false << QStringLiteral("A") << true << false;
  QTest::newRow("synthetic-no-columns") << QStringLiteral(" ") << QStringLiteral(" ")
                                        << false << QStringLiteral("M") << false << true;
}

void GitGuiTest::aggregateModelSplitsStagedAndChangesBranches() {
  QFETCH(QString, indexStatus);
  QFETCH(QString, worktreeStatus);
  QFETCH(bool, untracked);
  QFETCH(QString, status);
  QFETCH(bool, expectStaged);
  QFETCH(bool, expectChanges);

  const QString root = QStringLiteral("/tmp/gitgui-model-sections-fixture");
  const QString normalized = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
  GitItem item;
  item.workingTree = true;
  item.filePath = QStringLiteral("edge/file.txt");
  item.untracked = untracked;
  item.indexStatus = indexStatus.at(0).toLatin1();
  item.worktreeStatus = worktreeStatus.at(0).toLatin1();
  item.status = status.at(0).toLatin1();
  GitSearchResult result;
  result.workingTree.append(item);

  AggregateGitModel model;
  model.setResults({root}, QHash<QString, GitSearchResult>{{normalized, result}},
                   AggregateGitModel::Presentation::Changes, false, {root});

  QCOMPARE(model.rowCount(), 1);
  const QModelIndex repositoryRow = model.index(0, 0);
  QCOMPARE(model.kindAt(repositoryRow), AggregateGitModel::ItemKind::Repository);
  QCOMPARE(model.rowCount(repositoryRow), 2);
  const QModelIndex stagedSection = model.index(0, 0, repositoryRow);
  const QModelIndex changesSection = model.index(1, 0, repositoryRow);
  QCOMPARE(model.kindAt(stagedSection), AggregateGitModel::ItemKind::Section);
  QCOMPARE(model.kindAt(changesSection), AggregateGitModel::ItemKind::Section);
  QCOMPARE(stagedSection.data(Qt::DisplayRole).toString(), QStringLiteral("Staged"));
  QCOMPARE(changesSection.data(Qt::DisplayRole).toString(), QStringLiteral("Changes"));
  QCOMPARE(stagedSection.data(CommonUi::TrailingTextRole).toString(),
           QString::number(expectStaged ? 1 : 0));
  QCOMPARE(changesSection.data(CommonUi::TrailingTextRole).toString(),
           QString::number(expectChanges ? 1 : 0));

  const QModelIndex stagedFile =
      findAggregateFileIndexInSection(&model, root, QStringLiteral("Staged"),
                                      QStringLiteral("edge/file.txt"));
  const QModelIndex changesFile =
      findAggregateFileIndexInSection(&model, root, QStringLiteral("Changes"),
                                      QStringLiteral("edge/file.txt"));
  QCOMPARE(stagedFile.isValid(), expectStaged);
  QCOMPARE(changesFile.isValid(), expectChanges);
  const QModelIndex fileIndex = stagedFile.isValid() ? stagedFile : changesFile;
  QVERIFY(fileIndex.isValid());
  QCOMPARE(fileIndex.data(AggregateGitModel::StagedRole).toBool(), expectStaged);
  QCOMPARE(fileIndex.data(AggregateGitModel::UnsavedRole).toBool(), false);
  QCOMPARE(fileIndex.data(AggregateGitModel::StatusRole).toString(), status);
  if (expectStaged) {
    QVERIFY(sectionEmptyText(&model, root, QStringLiteral("Staged")).isEmpty());
  } else {
    QCOMPARE(sectionEmptyText(&model, root, QStringLiteral("Staged")),
             QStringLiteral("Nothing staged"));
  }
  if (expectChanges) {
    QVERIFY(sectionEmptyText(&model, root, QStringLiteral("Changes")).isEmpty());
  } else {
    QCOMPARE(sectionEmptyText(&model, root, QStringLiteral("Changes")),
             QStringLiteral("Working tree clean"));
  }
}

void GitGuiTest::allRepositoriesViewStageUnstageMovesBetweenSections_data() {
  QTest::addColumn<QString>("setup");
  QTest::addColumn<QString>("path");
  QTest::addColumn<bool>("startStaged");

  QTest::newRow("modified") << QStringLiteral("modified") << QStringLiteral("notes/alpha.txt")
                            << false;
  QTest::newRow("untracked") << QStringLiteral("untracked") << QStringLiteral("notes/gamma.txt")
                              << false;
  QTest::newRow("deleted-unstaged") << QStringLiteral("deleted")
                                     << QStringLiteral("notes/alpha.txt") << false;
  QTest::newRow("staged-new") << QStringLiteral("staged-new") << QStringLiteral("notes/gamma.txt")
                               << true;
  QTest::newRow("staged-modified-plus-unstaged")
      << QStringLiteral("staged-modified") << QStringLiteral("notes/alpha.txt") << true;
  QTest::newRow("staged-deleted") << QStringLiteral("staged-deleted")
                                  << QStringLiteral("notes/alpha.txt") << true;
  QTest::newRow("staged-new-plus-edit") << QStringLiteral("staged-new-edited")
                                       << QStringLiteral("notes/gamma.txt") << true;
  QTest::newRow("unicode-path")
      << QStringLiteral("unicode-path")
      << QStringLiteral("dir with space/üñïçødé.txt") << false;
}

void GitGuiTest::allRepositoriesViewStageUnstageMovesBetweenSections() {
  QFETCH(QString, setup);
  QFETCH(QString, path);
  QFETCH(bool, startStaged);

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  const QString fullPath = QDir(repo).filePath(path);
  if (setup == QStringLiteral("modified")) {
    QVERIFY(writeBytesAt(fullPath, "changed\n"));
  } else if (setup == QStringLiteral("untracked")) {
    QVERIFY(writeBytesAt(fullPath, "new file\n"));
  } else if (setup == QStringLiteral("deleted")) {
    QVERIFY(QFile::remove(fullPath));
  } else if (setup == QStringLiteral("staged-new")) {
    QVERIFY(writeBytesAt(fullPath, "new file\n"));
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), path}));
  } else if (setup == QStringLiteral("staged-modified")) {
    QVERIFY(writeBytesAt(fullPath, "staged content\n"));
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), path}));
    QVERIFY(writeBytesAt(fullPath, "working content\n"));
  } else if (setup == QStringLiteral("staged-deleted")) {
    QVERIFY(QFile::remove(fullPath));
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A"), path}));
  } else if (setup == QStringLiteral("staged-new-edited")) {
    QVERIFY(writeBytesAt(fullPath, "staged new\n"));
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), path}));
    QVERIFY(writeBytesAt(fullPath, "edited after staging\n"));
  } else if (setup == QStringLiteral("unicode-path")) {
    QVERIFY(writeBytesAt(fullPath, "unicode path content\n"));
  }

  AllRepositoriesView view;
  view.setRepositories({repo});
  view.resize(1000, 680);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));
  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  auto *stageBtn = view.findChild<QPushButton *>(QStringLiteral("stageFileBtn"));
  auto *unstageBtn = view.findChild<QPushButton *>(QStringLiteral("unstageFileBtn"));
  auto *discardBtn = view.findChild<QPushButton *>(QStringLiteral("discardFileBtn"));
  QVERIFY(stageBtn && unstageBtn && discardBtn);

  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, path).isValid(), 10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      sectionContainsFile(model, repo,
                          startStaged ? QStringLiteral("Staged") : QStringLiteral("Changes"),
                          path),
      10000);
  const QModelIndex repositoryRow = findRepositoryRow(model, repo);
  QVERIFY(repositoryRow.isValid());
  QCOMPARE(model->index(0, 0, repositoryRow).data(Qt::DisplayRole).toString(),
           QStringLiteral("Staged"));
  QCOMPARE(model->index(1, 0, repositoryRow).data(Qt::DisplayRole).toString(),
           QStringLiteral("Changes"));
  const QString initialSection = startStaged ? QStringLiteral("Staged") : QStringLiteral("Changes");
  const QString otherSection = startStaged ? QStringLiteral("Changes") : QStringLiteral("Staged");
  QVERIFY(!sectionContainsFile(model, repo, otherSection, path));

  QModelIndex index = findAggregateFileIndexInSection(model, repo, initialSection, path);
  QVERIFY(index.isValid());
  tree->setCurrentIndex(index);
  QApplication::processEvents();
  QVERIFY(discardBtn->isEnabled());

  if (startStaged) {
    QVERIFY(unstageBtn->isEnabled());
    unstageBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(sectionContainsFile(model, repo, QStringLiteral("Changes"), path), 10000);
    QVERIFY(!sectionContainsFile(model, repo, QStringLiteral("Staged"), path));
    QTRY_VERIFY_WITH_TIMEOUT(stageBtn->isEnabled(), 10000);
    QTRY_VERIFY(!view.repositoryHasStagedChanges(repo));
    QCOMPARE(GitPatchBackup::list(repo).size(), 1);
    QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Unstage"));

    stageBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(sectionContainsFile(model, repo, QStringLiteral("Staged"), path), 10000);
    QVERIFY(!sectionContainsFile(model, repo, QStringLiteral("Changes"), path));
    QTRY_VERIFY(view.repositoryHasStagedChanges(repo));
    QCOMPARE(GitPatchBackup::list(repo).size(), 2);
    QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Stage"));
  } else {
    QVERIFY(stageBtn->isEnabled());
    QVERIFY(!unstageBtn->isEnabled());
    stageBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(sectionContainsFile(model, repo, QStringLiteral("Staged"), path), 10000);
    QVERIFY(!sectionContainsFile(model, repo, QStringLiteral("Changes"), path));
    QTRY_VERIFY_WITH_TIMEOUT(unstageBtn->isEnabled(), 10000);
    QTRY_VERIFY(view.repositoryHasStagedChanges(repo));
    QCOMPARE(GitPatchBackup::list(repo).size(), 1);
    QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Stage"));

    unstageBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(sectionContainsFile(model, repo, QStringLiteral("Changes"), path), 10000);
    QVERIFY(!sectionContainsFile(model, repo, QStringLiteral("Staged"), path));
    QTRY_VERIFY_WITH_TIMEOUT(stageBtn->isEnabled(), 10000);
    QTRY_VERIFY(!view.repositoryHasStagedChanges(repo));
    QCOMPARE(GitPatchBackup::list(repo).size(), 2);
    QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Unstage"));
  }
}

void GitGuiTest::allRepositoriesViewMultiSelectionShowsAllSelectedDiffs_data() {
  QTest::addColumn<QStringList>("paths");
  QTest::addColumn<int>("repoCount");
  QTest::addColumn<bool>("expectCanvas");

  QTest::newRow("single") << QStringList{QStringLiteral("notes/alpha.txt")} << 1 << false;
  QTest::newRow("two-files")
      << QStringList{QStringLiteral("notes/alpha.txt"), QStringLiteral("notes/beta.txt")} << 1
      << true;
  QTest::newRow("four-of-six")
      << QStringList{QStringLiteral("notes/alpha.txt"), QStringLiteral("extra0.txt"),
                     QStringLiteral("extra2.txt"), QStringLiteral("notes/beta.txt")}
      << 1 << true;
  QTest::newRow("two-repos")
      << QStringList{QStringLiteral("notes/alpha.txt"), QStringLiteral("notes/beta.txt")} << 2
      << true;
  QTest::newRow("root-row")
      << QStringList{} << 1 << true;
  QTest::newRow("section-row")
      << QStringList{QStringLiteral("@section:Staged")} << 1 << false;
}

void GitGuiTest::allRepositoriesViewMultiSelectionShowsAllSelectedDiffs() {
  QFETCH(QStringList, paths);
  QFETCH(int, repoCount);
  QFETCH(bool, expectCanvas);

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QStringList repos;
  for (int r = 0; r < repoCount; ++r) {
    const QString repo = dir.path() + QStringLiteral("/repo%1").arg(r == 0 ? QStringLiteral("A")
                                                                           : QStringLiteral("B"));
    QVERIFY(makeTwoCommitRepo(repo));
    const QString repoName = QFileInfo(repo).fileName();
    const auto marker = [&repoName](const QString &relativePath) {
      return QStringLiteral("marker-%1-%2")
          .arg(QFileInfo(relativePath).completeBaseName(), repoName);
    };
    QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/alpha.txt")),
                         marker(QStringLiteral("notes/alpha.txt")).toUtf8() + '\n'));
    QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/beta.txt")),
                         marker(QStringLiteral("notes/beta.txt")).toUtf8() + '\n'));
    for (int extra = 0; extra < 4; ++extra) {
      const QString relative = QStringLiteral("extra%1.txt").arg(extra);
      QVERIFY(writeBytesAt(QDir(repo).filePath(relative),
                           marker(relative).toUtf8() + '\n'));
    }
    repos.append(repo);
  }

  AllRepositoriesView view;
  view.setRepositories(repos);
  view.resize(1100, 760);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));
  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  auto *stack = view.findChild<QStackedWidget *>(QStringLiteral("allRepositoryDetailStack"));
  QVERIFY(stack);
  auto *scroll = view.findChild<QScrollArea *>(QStringLiteral("allChangesScroll"));
  QVERIFY(scroll);

  QTRY_VERIFY_WITH_TIMEOUT(findRepositoryRow(model, repos.first()).isValid(), 10000);
  QList<QModelIndex> indices;
  QStringList expectedEntries;
  for (int index = 0; index < paths.size(); ++index) {
    const QString &path = paths.at(index);
    if (path.startsWith(QStringLiteral("@section:"))) {
      indices.append(findSectionIndex(model, repos.first(),
                                      path.mid(QStringLiteral("@section:").size())));
      continue;
    }
    const QString repo = repoCount == 1 ? repos.first() : repos.value(index == 0 ? 0 : 1);
    QTRY_VERIFY_WITH_TIMEOUT(findAggregateFileIndex(model, repo, path).isValid(), 10000);
    indices.append(findAggregateFileIndex(model, repo, path));
    expectedEntries.append(QFileInfo(repo).fileName() + QLatin1Char('|') + path);
  }

  if (paths.isEmpty()) {
    const QString repoName = QFileInfo(repos.first()).fileName();
    for (const QString &path : {QStringLiteral("notes/alpha.txt"),
                                QStringLiteral("notes/beta.txt"),
                                QStringLiteral("extra0.txt"), QStringLiteral("extra1.txt"),
                                QStringLiteral("extra2.txt"), QStringLiteral("extra3.txt")}) {
      expectedEntries.append(repoName + QLatin1Char('|') + path);
      QTRY_VERIFY_WITH_TIMEOUT(
          findAggregateFileIndex(model, repos.first(), path).isValid(), 10000);
    }
    tree->selectionModel()->clearSelection();
    tree->setCurrentIndex(findRepositoryRow(model, repos.first()));
    QApplication::processEvents();
  } else if (paths.first().startsWith(QStringLiteral("@section:"))) {
    tree->selectionModel()->clearSelection();
    tree->setCurrentIndex(indices.first());
    QApplication::processEvents();
  } else if (indices.size() == 1) {
    tree->setCurrentIndex(indices.first());
    QApplication::processEvents();
  } else {
    selectTreeFileRows(tree, indices);
  }

  if (expectCanvas) {
    QTRY_COMPARE_WITH_TIMEOUT(stack->currentWidget(), scroll, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(scroll->findChildren<SideBySideDiffView *>().size(),
                              expectedEntries.size(), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(visibleChangeLabels(scroll).size(), expectedEntries.size(), 10000);
    const QStringList labels = visibleChangeLabels(scroll);
    for (const QString &expected : expectedEntries) {
      const QStringList parts = expected.split(QLatin1Char('|'));
      const QString &repoName = parts.at(0);
      const QString &path = parts.at(1);
      const QString labelText = repoName + QLatin1Char('/') + path;
      QLabel *label = nullptr;
      for (QLabel *candidate : scroll->findChildren<QLabel *>(QStringLiteral("allChangeFilePath"))) {
        if (candidate->isVisible() && candidate->text() == labelText) {
          label = candidate;
          break;
        }
      }
      QVERIFY2(label, qPrintable(labelText));
      QWidget *row = label->parentWidget();
      QVERIFY(row);
      auto *diff = row->findChild<SideBySideDiffView *>();
      QVERIFY(diff);
      const QString marker =
          QStringLiteral("marker-%1-%2").arg(QFileInfo(path).completeBaseName(), repoName);
      QTRY_VERIFY_WITH_TIMEOUT(diff->rightText().contains(marker), 10000);
    }
    if (paths.size() == 4) {
      for (const QString &label : labels) {
        QVERIFY(!label.contains(QStringLiteral("extra1.txt")));
        QVERIFY(!label.contains(QStringLiteral("extra3.txt")));
      }
    }
    return;
  }

  QTRY_VERIFY_WITH_TIMEOUT(stack->currentWidget() != scroll, 5000);
  QCOMPARE(stack->currentWidget()->objectName(), QStringLiteral("allRepositoryDiffPage"));
  auto *diff = stack->currentWidget()->findChild<SideBySideDiffView *>();
  QVERIFY(diff);
  if (expectedEntries.isEmpty()) {
    QVERIFY(diff->rightText().isEmpty());
    QVERIFY(diff->leftText().isEmpty());
    return;
  }
  const QStringList parts = expectedEntries.first().split(QLatin1Char('|'));
  const QString &repoName = parts.at(0);
  const QString &path = parts.at(1);
  const QString marker =
      QStringLiteral("marker-%1-%2").arg(QFileInfo(path).completeBaseName(), repoName);
  QTRY_VERIFY_WITH_TIMEOUT(diff->rightText().contains(marker), 10000);
  bool titleFound = false;
  for (QLabel *label : diff->findChildren<QLabel *>()) {
    titleFound = titleFound || label->text() == path;
  }
  QVERIFY(titleFound);
}

void GitGuiTest::allRepositoriesViewEditorUnsavedMarker_data() {
  QTest::addColumn<QString>("scenario");
  QTest::newRow("single-button") << QStringLiteral("single-button");
  QTest::newRow("multi-row-edit") << QStringLiteral("multi-row-edit");
  QTest::newRow("two-dirty-files") << QStringLiteral("two-dirty-files");
  QTest::newRow("staged-row") << QStringLiteral("staged-row");
}

void GitGuiTest::allRepositoriesViewEditorUnsavedMarker() {
  QFETCH(QString, scenario);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  const QString alphaPath = QDir(repo).filePath(QStringLiteral("notes/alpha.txt"));
  const QString gammaPath = QDir(repo).filePath(QStringLiteral("notes/gamma.txt"));
  QVERIFY(writeBytesAt(alphaPath, "alpha-base\n"));
  QVERIFY(writeBytesAt(gammaPath, "gamma-base\n"));
  if (scenario == QStringLiteral("staged-row")) {
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("notes/gamma.txt")}));
  }

  AllRepositoriesView view;
  view.setRepositories({repo});
  view.resize(1100, 760);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));
  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  auto *editButton = view.findChild<QPushButton *>(QStringLiteral("editAggregateFileBtn"));
  QVERIFY(editButton);
  auto *stack = view.findChild<QStackedWidget *>(QStringLiteral("allRepositoryDetailStack"));
  QVERIFY(stack);

  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/alpha.txt"))
          .isValid(),
      10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndex(model, repo, QStringLiteral("notes/gamma.txt")).isValid(), 10000);

  const auto unsavedInSection = [&](const QString &section, const QString &path) {
    const QModelIndex index = findAggregateFileIndexInSection(model, repo, section, path);
    return index.isValid() && index.data(AggregateGitModel::UnsavedRole).toBool();
  };
  const auto activePane = [&]() -> FileEditorPane * {
    return qobject_cast<FileEditorPane *>(stack->currentWidget());
  };

  if (scenario == QStringLiteral("single-button")) {
    tree->setCurrentIndex(findAggregateFileIndexInSection(
        model, repo, QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
    QApplication::processEvents();
    QVERIFY(editButton->isEnabled());
    editButton->click();
    FileEditorPane *pane = activePane();
    QVERIFY(pane);
    QCOMPARE(QFileInfo(pane->filePath()).absoluteFilePath(), QFileInfo(alphaPath).absoluteFilePath());
    pane->editor()->moveCursor(QTextCursor::End);
    pane->editor()->insertPlainText(QStringLiteral("unsaved-line\n"));
    QTRY_VERIFY(unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
    QTest::qWait(500);
    QCOMPARE(readBytesAt(alphaPath), QByteArray("alpha-base\n"));
    pane->editor()->setFocus();
    keyClickWithModifiers(pane->editor(), Qt::Key_S, Qt::ControlModifier);
    QTRY_COMPARE_WITH_TIMEOUT(readBytesAt(alphaPath), QByteArray("alpha-base\nunsaved-line\n"), 5000);
    QTRY_VERIFY(!unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
    QVERIFY(!pane->isDirty());
    return;
  }

  if (scenario == QStringLiteral("multi-row-edit")) {
    selectTreeFileRows(
        tree,
        {findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                         QStringLiteral("notes/alpha.txt")),
         findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                         QStringLiteral("notes/gamma.txt"))});
    auto *scroll = view.findChild<QScrollArea *>(QStringLiteral("allChangesScroll"));
    QVERIFY(scroll);
    QTRY_COMPARE_WITH_TIMEOUT(stack->currentWidget(), scroll, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(visibleChangeLabels(scroll).size(), 2, 10000);
    QLabel *alphaLabel = nullptr;
    for (QLabel *label : scroll->findChildren<QLabel *>(QStringLiteral("allChangeFilePath"))) {
      if (label->isVisible() && label->text().endsWith(QStringLiteral("notes/alpha.txt"))) {
        alphaLabel = label;
        break;
      }
    }
    QVERIFY(alphaLabel);
    QWidget *row = alphaLabel->parentWidget();
    QVERIFY(row);
    auto *rowEdit = row->findChild<QPushButton *>(QStringLiteral("editChangeFileBtn"));
    QVERIFY(rowEdit);
    rowEdit->click();
    FileEditorPane *pane = activePane();
    QVERIFY(pane);
    QCOMPARE(QFileInfo(pane->filePath()).absoluteFilePath(), QFileInfo(alphaPath).absoluteFilePath());
    pane->editor()->moveCursor(QTextCursor::End);
    pane->editor()->insertPlainText(QStringLiteral("multi-edit\n"));
    QTRY_VERIFY(unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
    QVERIFY(!unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/gamma.txt")));
    QSignalSpy resetSpy(model, &QAbstractItemModel::modelReset);
    QSignalSpy removedSpy(model, &QAbstractItemModel::rowsRemoved);
    view.refreshRepository(repo);
    QTRY_VERIFY_WITH_TIMEOUT(resetSpy.count() + removedSpy.count() > 0, 5000);
    QTRY_VERIFY(activePane() == pane);
    QTRY_VERIFY(unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
    QTest::qWait(500);
    QCOMPARE(readBytesAt(alphaPath), QByteArray("alpha-base\n"));
    pane->editor()->setFocus();
    keyClickWithModifiers(pane->editor(), Qt::Key_S, Qt::ControlModifier);
    QTRY_COMPARE_WITH_TIMEOUT(readBytesAt(alphaPath), QByteArray("alpha-base\nmulti-edit\n"), 5000);
    QTRY_VERIFY(!unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
    return;
  }

  if (scenario == QStringLiteral("two-dirty-files")) {
    tree->setCurrentIndex(findAggregateFileIndexInSection(
        model, repo, QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
    QApplication::processEvents();
    editButton->click();
    FileEditorPane *alphaPane = activePane();
    QVERIFY(alphaPane);
    alphaPane->editor()->moveCursor(QTextCursor::End);
    alphaPane->editor()->insertPlainText(QStringLiteral("alpha-unsaved\n"));
    QTRY_VERIFY(unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));

    tree->setCurrentIndex(findAggregateFileIndexInSection(
        model, repo, QStringLiteral("Changes"), QStringLiteral("notes/gamma.txt")));
    QApplication::processEvents();
    editButton->click();
    FileEditorPane *gammaPane = activePane();
    QVERIFY(gammaPane);
    QCOMPARE(QFileInfo(gammaPane->filePath()).absoluteFilePath(), QFileInfo(gammaPath).absoluteFilePath());
    gammaPane->editor()->moveCursor(QTextCursor::End);
    gammaPane->editor()->insertPlainText(QStringLiteral("gamma-unsaved\n"));
    QTRY_VERIFY(unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/gamma.txt")));
    QVERIFY(unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));

    gammaPane->editor()->setFocus();
    keyClickWithModifiers(gammaPane->editor(), Qt::Key_S, Qt::ControlModifier);
    QTRY_COMPARE_WITH_TIMEOUT(readBytesAt(gammaPath), QByteArray("gamma-base\ngamma-unsaved\n"), 5000);
    QTRY_VERIFY(!unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/gamma.txt")));
    QVERIFY(unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
    QCOMPARE(readBytesAt(alphaPath), QByteArray("alpha-base\n"));

    tree->setCurrentIndex(findAggregateFileIndexInSection(
        model, repo, QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
    QApplication::processEvents();
    editButton->click();
    QTRY_VERIFY(activePane() == alphaPane);
    alphaPane->editor()->setFocus();
    keyClickWithModifiers(alphaPane->editor(), Qt::Key_S, Qt::ControlModifier);
    QTRY_COMPARE_WITH_TIMEOUT(readBytesAt(alphaPath),
                              QByteArray("alpha-base\nalpha-unsaved\n"), 5000);
    QTRY_VERIFY(!unsavedInSection(QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
    return;
  }

  tree->setCurrentIndex(findAggregateFileIndexInSection(
      model, repo, QStringLiteral("Staged"), QStringLiteral("notes/gamma.txt")));
  QApplication::processEvents();
  editButton->click();
  FileEditorPane *pane = activePane();
  QVERIFY(pane);
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("staged-edit\n"));
  QTRY_VERIFY(unsavedInSection(QStringLiteral("Staged"), QStringLiteral("notes/gamma.txt")));
  QVERIFY(!sectionContainsFile(model, repo, QStringLiteral("Changes"),
                               QStringLiteral("notes/gamma.txt")));
  QTest::qWait(500);
  QCOMPARE(readBytesAt(gammaPath), QByteArray("gamma-base\n"));
  pane->editor()->setFocus();
  keyClickWithModifiers(pane->editor(), Qt::Key_S, Qt::ControlModifier);
  QTRY_COMPARE_WITH_TIMEOUT(readBytesAt(gammaPath), QByteArray("gamma-base\nstaged-edit\n"), 5000);
  QTRY_VERIFY(!unsavedInSection(QStringLiteral("Staged"), QStringLiteral("notes/gamma.txt")));
}

void GitGuiTest::aggregateDelegatePaintsUnsavedIndicator() {
  const QString root = QStringLiteral("/tmp/gitgui-delegate-fixture");
  const QString normalized = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
  GitItem item;
  item.workingTree = true;
  item.filePath = QStringLiteral("notes/alpha.txt");
  item.status = 'M';
  item.indexStatus = ' ';
  item.worktreeStatus = 'M';
  GitSearchResult result;
  result.workingTree.append(item);
  AggregateGitModel model;
  model.setResults({root}, QHash<QString, GitSearchResult>{{normalized, result}},
                   AggregateGitModel::Presentation::Changes, false, {root});
  const QModelIndex index = findAggregateFileIndex(&model, root, item.filePath);
  QVERIFY(index.isValid());

  AggregateGitItemDelegate delegate;
  const auto render = [&delegate](const QModelIndex &rowIndex) {
    QWidget widget;
    QImage image(240, 40, QImage::Format_ARGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    QStyleOptionViewItem option;
    option.rect = QRect(0, 0, 240, 40);
    option.state = QStyle::State_Enabled;
    option.widget = &widget;
    option.palette = widget.palette();
    option.font = QApplication::font();
    delegate.paint(&painter, option, rowIndex);
    painter.end();
    return image;
  };
  model.setData(index, false, AggregateGitModel::UnsavedRole);
  const QImage withoutIndicator = render(index);
  model.setData(index, true, AggregateGitModel::UnsavedRole);
  const QImage withIndicator = render(index);
  QVERIFY(!withIndicator.isNull());
  QVERIFY(withIndicator != withoutIndicator);
}

void GitGuiTest::patchBackupCombinedEdgeCases_data() {
  QTest::addColumn<QString>("scenario");
  QTest::newRow("binary-roundtrip") << QStringLiteral("binary-roundtrip");
  QTest::newRow("unicode-path-roundtrip") << QStringLiteral("unicode-path-roundtrip");
  QTest::newRow("partial-failure-newer-applied") << QStringLiteral("partial-failure-newer-applied");
  QTest::newRow("invalid-newest-blocks") << QStringLiteral("invalid-newest-blocks");
  QTest::newRow("empty-entries-skipped") << QStringLiteral("empty-entries-skipped");
  QTest::newRow("missing-repository") << QStringLiteral("missing-repository");
  QTest::newRow("corrupt-store") << QStringLiteral("corrupt-store");
  QTest::newRow("ordering-ties") << QStringLiteral("ordering-ties");
  QTest::newRow("root-commit-backup") << QStringLiteral("root-commit-backup");
  QTest::newRow("stage-index-roundtrip") << QStringLiteral("stage-index-roundtrip");
  QTest::newRow("unstage-restores-index") << QStringLiteral("unstage-restores-index");
  QTest::newRow("discard-staged-new-roundtrip")
      << QStringLiteral("discard-staged-new-roundtrip");
  QTest::newRow("discard-staged-and-edited-roundtrip")
      << QStringLiteral("discard-staged-and-edited-roundtrip");
  QTest::newRow("untracked-empty-file-roundtrip")
      << QStringLiteral("untracked-empty-file-roundtrip");
  QTest::newRow("dash-path-roundtrip") << QStringLiteral("dash-path-roundtrip");
  QTest::newRow("index-failure-rolls-back-worktree")
      << QStringLiteral("index-failure-rolls-back-worktree");
  QTest::newRow("empty-root-entry-ignored") << QStringLiteral("empty-root-entry-ignored");
  QTest::newRow("prune-limit") << QStringLiteral("prune-limit");
}

void GitGuiTest::patchBackupCombinedEdgeCases() {
  QFETCH(QString, scenario);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QString error;
  const QString repo = dir.path() + QStringLiteral("/repo");
  const QString invalidPatch = QStringLiteral("diff --git a/notes/alpha.txt b/notes/alpha.txt\n"
                                              "--- a/notes/alpha.txt\n+++ b/notes/alpha.txt\n"
                                              "@@ -1 +1 @@\n-not there\n+replacement\n");

  if (scenario == QStringLiteral("binary-roundtrip")) {
    QVERIFY(QDir().mkpath(repo));
    QVERIFY(initRepo(repo));
    QByteArray initial;
    initial.append("bin");
    initial.append('\0');
    initial.append("old");
    initial.append(static_cast<char>(0xff));
    initial.append('\n');
    QVERIFY(writeBytesAt(repo + QStringLiteral("/data.bin"), initial));
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("data.bin")}));
    QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("binary")}));
    QByteArray modified = initial;
    modified[4] = 'n';
    modified[5] = 'e';
    modified[6] = 'w';
    modified[8] = static_cast<char>(0xfe);
    QVERIFY(writeBytesAt(repo + QStringLiteral("/data.bin"), modified));
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    QVERIFY2(discard.ok, qPrintable(discard.error));
    QCOMPARE(readBytesAt(repo + QStringLiteral("/data.bin")), initial);
    const PatchBackupEntry entry = GitPatchBackup::record(
        repo, discard.operation, discard.summary, discard.files, discard.worktreeBackupPatch,
        discard.indexBackupPatch, &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QCOMPARE(outcomes.size(), 1);
    QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
    QCOMPARE(readBytesAt(repo + QStringLiteral("/data.bin")), modified);
    return;
  }

  if (scenario == QStringLiteral("unicode-path-roundtrip")) {
    QVERIFY(makeTwoCommitRepo(repo));
    const QString path = QStringLiteral("dir with space/üñïçødé.txt");
    const QString fullPath = QDir(repo).filePath(path);
    QVERIFY(writeBytesAt(fullPath, "unicode content\n"));
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    QVERIFY2(discard.ok, qPrintable(discard.error));
    QVERIFY(!QFileInfo::exists(fullPath));
    const PatchBackupEntry entry = GitPatchBackup::record(
        repo, discard.operation, discard.summary, discard.files, discard.worktreeBackupPatch,
        discard.indexBackupPatch, &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
    QCOMPARE(contentAt(repo, path), QByteArray("unicode content\n"));
    return;
  }

  if (scenario == QStringLiteral("partial-failure-newer-applied")) {
    QVERIFY(makeTwoCommitRepo(repo));
    const PatchBackupEntry broken = GitPatchBackup::record(
        repo, QStringLiteral("Discard"), QStringLiteral("Broken older"),
        {QStringLiteral("notes/alpha.txt")}, invalidPatch, QString(), &error);
    QVERIFY2(!broken.id.isEmpty(), qPrintable(error));
    QTest::qWait(5);
    QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "newer\n"));
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    QVERIFY2(discard.ok, qPrintable(discard.error));
    const PatchBackupEntry valid = GitPatchBackup::record(
        repo, discard.operation, QStringLiteral("Valid newer"), discard.files,
        discard.worktreeBackupPatch, discard.indexBackupPatch, &error);
    QVERIFY2(!valid.id.isEmpty(), qPrintable(error));
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({broken, valid});
    QCOMPARE(outcomes.size(), 1);
    QVERIFY(!outcomes.first().ok);
    QCOMPARE(outcomes.first().appliedCount, 1);
    QVERIFY(outcomes.first().error.contains(QStringLiteral("Broken older")));
    QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("newer\n"));
    return;
  }

  if (scenario == QStringLiteral("invalid-newest-blocks")) {
    QVERIFY(makeTwoCommitRepo(repo));
    QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "older\n"));
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    QVERIFY2(discard.ok, qPrintable(discard.error));
    const PatchBackupEntry valid = GitPatchBackup::record(
        repo, discard.operation, QStringLiteral("Valid older"), discard.files,
        discard.worktreeBackupPatch, discard.indexBackupPatch, &error);
    QVERIFY2(!valid.id.isEmpty(), qPrintable(error));
    QTest::qWait(5);
    const PatchBackupEntry broken = GitPatchBackup::record(
        repo, QStringLiteral("Discard"), QStringLiteral("Broken newer"),
        {QStringLiteral("notes/alpha.txt")}, invalidPatch, QString(), &error);
    QVERIFY2(!broken.id.isEmpty(), qPrintable(error));
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({valid, broken});
    QCOMPARE(outcomes.size(), 1);
    QVERIFY(!outcomes.first().ok);
    QCOMPARE(outcomes.first().appliedCount, 0);
    QVERIFY(outcomes.first().error.contains(QStringLiteral("Broken newer")));
    QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
    return;
  }

  if (scenario == QStringLiteral("empty-entries-skipped")) {
    QVERIFY(makeTwoCommitRepo(repo));
    const PatchBackupEntry empty = GitPatchBackup::record(
        repo, QStringLiteral("Stage"), QStringLiteral("Empty"), {}, QString(), QString(), &error);
    QVERIFY2(!empty.id.isEmpty(), qPrintable(error));
    QVERIFY(empty.combinedPatch().isEmpty());
    QVERIFY(GitPatchBackup::combinedPatchFor({empty}).isEmpty());
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({empty});
    QCOMPARE(outcomes.size(), 1);
    QVERIFY(outcomes.first().ok);
    QCOMPARE(outcomes.first().appliedCount, 0);
    return;
  }

  if (scenario == QStringLiteral("missing-repository")) {
    PatchBackupEntry entry;
    entry.id = QStringLiteral("missing");
    entry.repositoryRoot = dir.path() + QStringLiteral("/does-not-exist");
    entry.summary = QStringLiteral("Missing repo");
    entry.worktreePatch = QStringLiteral("diff --git a/x b/x\n");
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QCOMPARE(outcomes.size(), 1);
    QVERIFY(!outcomes.first().ok);
    QVERIFY(!outcomes.first().error.isEmpty());
    QCOMPARE(outcomes.first().appliedCount, 0);
    return;
  }

  if (scenario == QStringLiteral("stage-index-roundtrip")) {
    QVERIFY(makeTwoCommitRepo(repo));
    QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "staged\n"));
    const GitOperationResult stage = GitOps::stage(repo, GitQuery::workingTreeChanges(repo));
    QVERIFY2(stage.ok, qPrintable(stage.error));
    QVERIFY(!stage.indexBackupPatch.trimmed().isEmpty());
    const PatchBackupEntry entry = GitPatchBackup::record(
        repo, stage.operation, stage.summary, stage.files, stage.worktreeBackupPatch,
        stage.indexBackupPatch, &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
    QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain"),
                                QStringLiteral("--"), QStringLiteral("notes/alpha.txt")}),
             QStringLiteral("M  notes/alpha.txt"));
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
    QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain"),
                                QStringLiteral("--"), QStringLiteral("notes/alpha.txt")}),
             QStringLiteral("M notes/alpha.txt"));
    QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("staged\n"));
    return;
  }

  if (scenario == QStringLiteral("unstage-restores-index")) {
    QVERIFY(makeTwoCommitRepo(repo));
    QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "staged\n"));
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("notes/alpha.txt")}));
    const QList<GitItem> stagedItems = GitQuery::workingTreeChanges(repo);
    QVERIFY(!stagedItems.isEmpty());
    const GitOperationResult unstage = GitOps::unstage(repo, stagedItems);
    QVERIFY2(unstage.ok, qPrintable(unstage.error));
    const PatchBackupEntry entry = GitPatchBackup::record(
        repo, unstage.operation, unstage.summary, unstage.files, unstage.worktreeBackupPatch,
        unstage.indexBackupPatch, &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
    QVERIFY(!entry.indexPatch.trimmed().isEmpty());
    QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain"),
                                QStringLiteral("--"), QStringLiteral("notes/alpha.txt")}),
             QStringLiteral("M notes/alpha.txt"));
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
    QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain"),
                                QStringLiteral("--"), QStringLiteral("notes/alpha.txt")}),
             QStringLiteral("M  notes/alpha.txt"));
    return;
  }

  if (scenario == QStringLiteral("discard-staged-new-roundtrip")) {
    QVERIFY(makeTwoCommitRepo(repo));
    const QString path = QStringLiteral("notes/gamma.txt");
    QVERIFY(writeBytesAt(QDir(repo).filePath(path), "new file\n"));
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), path}));
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    QVERIFY2(discard.ok, qPrintable(discard.error));
    QVERIFY(!QFileInfo::exists(QDir(repo).filePath(path)));
    QVERIFY(!gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")})
                 .contains(path));
    const PatchBackupEntry entry = GitPatchBackup::record(
        repo, discard.operation, discard.summary, discard.files, discard.worktreeBackupPatch,
        discard.indexBackupPatch, &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
    QCOMPARE(contentAt(repo, path), QByteArray("new file\n"));
    QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain"),
                                QStringLiteral("--"), path}),
             QStringLiteral("A  notes/gamma.txt"));
    return;
  }

  if (scenario == QStringLiteral("discard-staged-and-edited-roundtrip")) {
    QVERIFY(makeTwoCommitRepo(repo));
    QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "staged\n"));
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("notes/alpha.txt")}));
    QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "working\n"));
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    QVERIFY2(discard.ok, qPrintable(discard.error));
    QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
    QVERIFY(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}).isEmpty());
    const PatchBackupEntry entry = GitPatchBackup::record(
        repo, discard.operation, discard.summary, discard.files, discard.worktreeBackupPatch,
        discard.indexBackupPatch, &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
    QVERIFY(!entry.worktreePatch.trimmed().isEmpty());
    QVERIFY(!entry.indexPatch.trimmed().isEmpty());
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
    QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("working\n"));
    QCOMPARE(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain"),
                                QStringLiteral("--"), QStringLiteral("notes/alpha.txt")}),
             QStringLiteral("MM notes/alpha.txt"));
    return;
  }

  if (scenario == QStringLiteral("untracked-empty-file-roundtrip")) {
    QVERIFY(makeTwoCommitRepo(repo));
    const QString fullPath = repo + QStringLiteral("/empty.txt");
    QVERIFY(writeBytesAt(fullPath, QByteArray()));
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    QVERIFY2(discard.ok, qPrintable(discard.error));
    QVERIFY(!QFileInfo::exists(fullPath));
    const PatchBackupEntry entry = GitPatchBackup::record(
        repo, discard.operation, discard.summary, discard.files, discard.worktreeBackupPatch,
        discard.indexBackupPatch, &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
    QVERIFY(QFileInfo::exists(fullPath));
    QCOMPARE(readBytesAt(fullPath), QByteArray());
    return;
  }

  if (scenario == QStringLiteral("dash-path-roundtrip")) {
    QVERIFY(makeTwoCommitRepo(repo));
    const QString path = QStringLiteral("-dash file.txt");
    const QString fullPath = QDir(repo).filePath(path);
    QVERIFY(writeBytesAt(fullPath, "dash content\n"));
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    QVERIFY2(discard.ok, qPrintable(discard.error));
    QVERIFY(!QFileInfo::exists(fullPath));
    const PatchBackupEntry entry = GitPatchBackup::record(
        repo, discard.operation, discard.summary, discard.files, discard.worktreeBackupPatch,
        discard.indexBackupPatch, &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
    QCOMPARE(contentAt(repo, path), QByteArray("dash content\n"));
    return;
  }

  if (scenario == QStringLiteral("index-failure-rolls-back-worktree")) {
    QVERIFY(makeTwoCommitRepo(repo));
    QVERIFY(writeBytesAt(repo + QStringLiteral("/notes/alpha.txt"), "modified\n"));
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    QVERIFY2(discard.ok, qPrintable(discard.error));
    PatchBackupEntry entry = GitPatchBackup::record(
        repo, discard.operation, discard.summary, discard.files, discard.worktreeBackupPatch,
        discard.indexBackupPatch, &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
    entry.indexPatch = invalidPatch;
    entry.summary = QStringLiteral("Broken index layer");
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QCOMPARE(outcomes.size(), 1);
    QVERIFY(!outcomes.first().ok);
    QCOMPARE(outcomes.first().appliedCount, 0);
    QVERIFY(outcomes.first().error.contains(QStringLiteral("Broken index layer")));
    QCOMPARE(contentAt(repo, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
    QVERIFY(gitOutputAt(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}).isEmpty());
    return;
  }

  if (scenario == QStringLiteral("empty-root-entry-ignored")) {
    PatchBackupEntry entry;
    entry.id = QStringLiteral("no-root");
    entry.worktreePatch = QStringLiteral("diff --git a/x b/x\n");
    QVERIFY(GitPatchBackup::applyCombined({entry}).isEmpty());
    QVERIFY(GitPatchBackup::applyCombined({}).isEmpty());
    return;
  }

  if (scenario == QStringLiteral("corrupt-store")) {
    QVERIFY(makeTwoCommitRepo(repo));
    const PatchBackupEntry valid = GitPatchBackup::record(
        repo, QStringLiteral("Stage"), QStringLiteral("Valid entry"),
        {QStringLiteral("notes/alpha.txt")}, QStringLiteral("diff --git a/a b/a\n"), QString(),
        &error);
    QVERIFY2(!valid.id.isEmpty(), qPrintable(error));
    const QString storage = GitPatchBackup::storageDirectory(repo);
    QVERIFY(!storage.isEmpty());
    const QString corruptDir = QDir(storage).filePath(QStringLiteral("99999999-000000-000-corrupt"));
    QVERIFY(QDir().mkpath(corruptDir));
    QVERIFY(writeBytesAt(QDir(corruptDir).filePath(QStringLiteral("meta.json")),
                         "{not valid json"));
    QVERIFY(QDir().mkpath(QDir(storage).filePath(QStringLiteral("00000000-000000-000-empty"))));
    QString listError;
    QCOMPARE(GitPatchBackup::list(repo, &listError).size(), 1);
    QVERIFY(!listError.isEmpty());
    QVERIFY(GitPatchBackup::storageDirectory(QString()).isEmpty());
    QVERIFY(GitPatchBackup::storageDirectory(dir.path() + QStringLiteral("/not-a-repo")).isEmpty());
    PatchBackupEntry missing;
    missing.id = QStringLiteral("missing-entry");
    QString removeError;
    QVERIFY(GitPatchBackup::remove(repo, missing, &removeError));
    QVERIFY(removeError.isEmpty());
    PatchBackupEntry empty;
    QVERIFY(!GitPatchBackup::remove(repo, empty, &removeError));
    QVERIFY(!removeError.isEmpty());
    return;
  }

  if (scenario == QStringLiteral("ordering-ties")) {
    PatchBackupEntry a;
    a.id = QStringLiteral("aaa");
    a.createdAt = QDateTime::fromSecsSinceEpoch(100, QTimeZone::UTC);
    a.worktreePatch = QStringLiteral("diff --git a/a b/a\n+from-a\n");
    PatchBackupEntry b = a;
    b.id = QStringLiteral("bbb");
    b.worktreePatch = QStringLiteral("diff --git a/a b/a\n+from-b\n");
    const QString combined = GitPatchBackup::combinedPatchFor({a, b});
    QVERIFY(combined.contains(QStringLiteral("+from-a")));
    QVERIFY(combined.contains(QStringLiteral("+from-b")));
    QVERIFY(combined.indexOf(QStringLiteral("+from-b")) <
            combined.indexOf(QStringLiteral("+from-a")));
    return;
  }

  if (scenario == QStringLiteral("root-commit-backup")) {
    QVERIFY(QDir().mkpath(repo));
    QVERIFY(initRepo(repo));
    QVERIFY(writeBytesAt(repo + QStringLiteral("/first.txt"), "root\n"));
    QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("first.txt")}));
    const GitOperationResult commit = GitOps::commit(repo, QStringLiteral("root commit"), false);
    QVERIFY2(commit.ok, qPrintable(commit.error));
    QVERIFY(!commit.worktreeBackupPatch.trimmed().isEmpty());
    const PatchBackupEntry entry = GitPatchBackup::record(
        repo, commit.operation, commit.summary, commit.files, commit.worktreeBackupPatch,
        commit.indexBackupPatch, &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
    const QList<PatchBackupApplyOutcome> outcomes = GitPatchBackup::applyCombined({entry});
    QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
    QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/first.txt")));
    QCOMPARE(gitOutputAt(repo, {QStringLiteral("show"), QStringLiteral("HEAD:first.txt")}),
             QStringLiteral("root"));
    return;
  }

  // prune-limit
  QVERIFY(makeTwoCommitRepo(repo));
  for (int i = 0; i < 203; ++i) {
    const PatchBackupEntry entry = GitPatchBackup::record(
        repo, QStringLiteral("Stage"), QStringLiteral("Entry %1").arg(i),
        {QStringLiteral("x")}, QStringLiteral("diff --git a/x b/x\n"), QString(), &error);
    QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
  }
  const QList<PatchBackupEntry> entries = GitPatchBackup::list(repo);
  QCOMPARE(entries.size(), 200);
  const QString storage = GitPatchBackup::storageDirectory(repo);
  QCOMPARE(QDir(storage).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 200);
}

void GitGuiTest::revertBackupsDialogSelectionMatrix_data() {
  QTest::addColumn<QString>("checkedRows");
  QTest::addColumn<int>("expectedCount");
  QTest::addColumn<QString>("expectedPaths");

  QTest::newRow("none") << QString() << 0 << QString();
  QTest::newRow("newest") << QStringLiteral("0") << 1 << QStringLiteral("notes/gamma.txt");
  QTest::newRow("two-older") << QStringLiteral("1,2") << 2
                              << QStringLiteral("notes/beta.txt,notes/alpha.txt");
  QTest::newRow("all") << QStringLiteral("0,1,2") << 3
                        << QStringLiteral("notes/gamma.txt,notes/beta.txt,notes/alpha.txt");
  QTest::newRow("middle-only") << QStringLiteral("1") << 1 << QStringLiteral("notes/beta.txt");
  QTest::newRow("last-only") << QStringLiteral("2") << 1 << QStringLiteral("notes/alpha.txt");
  QTest::newRow("first-and-last") << QStringLiteral("0,2") << 2
                                   << QStringLiteral("notes/gamma.txt,notes/alpha.txt");
}

void GitGuiTest::revertBackupsDialogSelectionMatrix() {
  QFETCH(QString, checkedRows);
  QFETCH(int, expectedCount);
  QFETCH(QString, expectedPaths);

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QString error;
  const auto recordDiscard = [&](const QString &path, const QByteArray &content) {
    if (!writeBytesAt(QDir(repo).filePath(path), content)) {
      return false;
    }
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    if (!discard.ok) {
      return false;
    }
    return !GitPatchBackup::record(repo, discard.operation, discard.summary, discard.files,
                                   discard.worktreeBackupPatch, discard.indexBackupPatch, &error)
                .id.isEmpty();
  };
  QVERIFY(recordDiscard(QStringLiteral("notes/alpha.txt"), "alpha change\n"));
  QTest::qWait(5);
  QVERIFY(recordDiscard(QStringLiteral("notes/beta.txt"), "beta change\n"));
  QTest::qWait(5);
  QVERIFY(recordDiscard(QStringLiteral("notes/gamma.txt"), "gamma change\n"));

  RevertBackupsDialog dialog({repo});
  QCOMPARE(dialog.rowCount(), 3);
  QCOMPARE(dialog.selectedEntries().size(), 0);
  auto *applyBtn = dialog.findChild<QPushButton *>(QStringLiteral("backupApplyBtn"));
  auto *summary = dialog.findChild<QLabel *>(QStringLiteral("backupSummary"));
  auto *preview = dialog.findChild<DiffView *>(QStringLiteral("backupPreview"));
  QVERIFY(applyBtn && summary && preview);
  QVERIFY(!applyBtn->isEnabled());
  QCOMPARE(applyBtn->text(), QStringLiteral("Apply combined patch"));
  QVERIFY(summary->text().contains(QStringLiteral("3 stored")));

  const QList<int> rows = parseRowList(checkedRows);
  for (int row = 0; row < 3; ++row) {
    dialog.setRowChecked(row, rows.contains(row));
    QCOMPARE(dialog.rowChecked(row), rows.contains(row));
  }
  const QList<PatchBackupEntry> selected = dialog.selectedEntries();
  QCOMPARE(selected.size(), expectedCount);
  QCOMPARE(applyBtn->isEnabled(), expectedCount > 0);
  if (expectedCount == 0) {
    QCOMPARE(applyBtn->text(), QStringLiteral("Apply combined patch"));
    QVERIFY(summary->text().contains(QStringLiteral("3 stored")));
    QVERIFY(dialog.combinedPatchText().contains(QStringLiteral("notes/gamma.txt")));
    QVERIFY(preview->sectionCount() >= 1);
  } else {
    QVERIFY(applyBtn->text().contains(QStringLiteral("(%1)").arg(expectedCount)));
    QVERIFY(summary->text().contains(QStringLiteral("%1 of 3").arg(expectedCount)));
    const QStringList expected = expectedPaths.split(QLatin1Char(','), Qt::SkipEmptyParts);
    QCOMPARE(expected.size(), expectedCount);
    const QString combined = dialog.combinedPatchText();
    QVERIFY(preview->sectionCount() >= expectedCount);
    for (int i = 0; i < expected.size(); ++i) {
      QCOMPARE(selected.at(i).files.first(), expected.at(i));
      QVERIFY(combined.contains(expected.at(i)));
    }
  }

  // Out-of-range rows and deselecting everything keep the dialog safe.
  dialog.setRowChecked(-5, true);
  dialog.setRowChecked(999, true);
  dialog.setRowChecked(-1, false);
  QCOMPARE(dialog.selectedEntries().size(), expectedCount);
  QVERIFY(dialog.entryAt(-1).id.isEmpty());
  QVERIFY(dialog.entryAt(999).id.isEmpty());
  if (expectedCount > 0) {
    dialog.setRowChecked(rows.first(), false);
    QCOMPARE(dialog.selectedEntries().size(), expectedCount - 1);
    if (expectedCount == 1) {
      QVERIFY(!applyBtn->isEnabled());
      QCOMPARE(applyBtn->text(), QStringLiteral("Apply combined patch"));
    }
  }
}

void GitGuiTest::allRepositoriesViewRevertDialogFlow_data() {
  QTest::addColumn<QString>("scenario");
  QTest::newRow("cancel") << QStringLiteral("cancel");
  QTest::newRow("apply-single") << QStringLiteral("apply-single");
  QTest::newRow("apply-multiple") << QStringLiteral("apply-multiple");
  QTest::newRow("two-repos") << QStringLiteral("two-repos");
  QTest::newRow("no-backups") << QStringLiteral("no-backups");
  QTest::newRow("invalid-patch-failure") << QStringLiteral("invalid-patch-failure");
  QTest::newRow("apply-older-only") << QStringLiteral("apply-older-only");
  QTest::newRow("partial-failure-newer-applies")
      << QStringLiteral("partial-failure-newer-applies");
  QTest::newRow("newer-broken-blocks") << QStringLiteral("newer-broken-blocks");
  QTest::newRow("two-repos-one-broken") << QStringLiteral("two-repos-one-broken");
  QTest::newRow("corrupt-store-dialog") << QStringLiteral("corrupt-store-dialog");
}

void GitGuiTest::allRepositoriesViewRevertDialogFlow() {
  QFETCH(QString, scenario);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repoA = dir.path() + QStringLiteral("/repoA");
  const QString repoB = dir.path() + QStringLiteral("/repoB");
  QVERIFY(makeTwoCommitRepo(repoA));
  QString error;
  const auto recordDiscard = [&](const QString &repo, const QString &path,
                                 const QByteArray &content) {
    if (!writeBytesAt(QDir(repo).filePath(path), content)) {
      return false;
    }
    const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
    if (!discard.ok) {
      return false;
    }
    return !GitPatchBackup::record(repo, discard.operation, discard.summary, discard.files,
                                   discard.worktreeBackupPatch, discard.indexBackupPatch, &error)
                .id.isEmpty();
  };

  QStringList repos{repoA};
  int expectedRows = 0;
  if (scenario == QStringLiteral("cancel") || scenario == QStringLiteral("apply-single")) {
    QVERIFY(recordDiscard(repoA, QStringLiteral("notes/alpha.txt"), "alpha change\n"));
    QTest::qWait(5);
    QVERIFY(recordDiscard(repoA, QStringLiteral("notes/gamma.txt"), "gamma change\n"));
    expectedRows = 2;
  } else if (scenario == QStringLiteral("apply-multiple") ||
             scenario == QStringLiteral("apply-older-only")) {
    QVERIFY(recordDiscard(repoA, QStringLiteral("notes/alpha.txt"), "alpha change\n"));
    QTest::qWait(5);
    QVERIFY(recordDiscard(repoA, QStringLiteral("notes/gamma.txt"), "gamma change\n"));
    expectedRows = 2;
  } else if (scenario == QStringLiteral("partial-failure-newer-applies")) {
    const PatchBackupEntry broken = GitPatchBackup::record(
        repoA, QStringLiteral("Discard"), QStringLiteral("Broken older"),
        {QStringLiteral("notes/alpha.txt")},
        QStringLiteral("diff --git a/notes/alpha.txt b/notes/alpha.txt\n"
                       "--- a/notes/alpha.txt\n+++ b/notes/alpha.txt\n@@ -1 +1 @@\n"
                       "-not there\n+replacement\n"),
        QString(), &error);
    QVERIFY2(!broken.id.isEmpty(), qPrintable(error));
    QTest::qWait(5);
    QVERIFY(recordDiscard(repoA, QStringLiteral("notes/gamma.txt"), "gamma change\n"));
    expectedRows = 2;
  } else if (scenario == QStringLiteral("newer-broken-blocks")) {
    QVERIFY(recordDiscard(repoA, QStringLiteral("notes/alpha.txt"), "alpha change\n"));
    QTest::qWait(5);
    const PatchBackupEntry broken = GitPatchBackup::record(
        repoA, QStringLiteral("Discard"), QStringLiteral("Broken newer"),
        {QStringLiteral("notes/alpha.txt")},
        QStringLiteral("diff --git a/notes/alpha.txt b/notes/alpha.txt\n"
                       "--- a/notes/alpha.txt\n+++ b/notes/alpha.txt\n@@ -1 +1 @@\n"
                       "-not there\n+replacement\n"),
        QString(), &error);
    QVERIFY2(!broken.id.isEmpty(), qPrintable(error));
    expectedRows = 2;
  } else if (scenario == QStringLiteral("two-repos-one-broken")) {
    QVERIFY(makeTwoCommitRepo(repoB));
    repos = {repoA, repoB};
    QVERIFY(recordDiscard(repoA, QStringLiteral("notes/alpha.txt"), "A change\n"));
    QTest::qWait(5);
    const PatchBackupEntry broken = GitPatchBackup::record(
        repoB, QStringLiteral("Discard"), QStringLiteral("Broken B"),
        {QStringLiteral("notes/alpha.txt")},
        QStringLiteral("diff --git a/notes/alpha.txt b/notes/alpha.txt\n"
                       "--- a/notes/alpha.txt\n+++ b/notes/alpha.txt\n@@ -1 +1 @@\n"
                       "-not there\n+replacement\n"),
        QString(), &error);
    QVERIFY2(!broken.id.isEmpty(), qPrintable(error));
    expectedRows = 2;
  } else if (scenario == QStringLiteral("corrupt-store-dialog")) {
    QVERIFY(recordDiscard(repoA, QStringLiteral("notes/alpha.txt"), "alpha change\n"));
    const QString storage = GitPatchBackup::storageDirectory(repoA);
    QVERIFY(!storage.isEmpty());
    const QString corruptDir = QDir(storage).filePath(QStringLiteral("99999999-000000-000-corrupt"));
    QVERIFY(QDir().mkpath(corruptDir));
    QVERIFY(writeBytesAt(QDir(corruptDir).filePath(QStringLiteral("meta.json")),
                         "{not valid json"));
    expectedRows = 1;
  } else if (scenario == QStringLiteral("two-repos")) {
    QVERIFY(makeTwoCommitRepo(repoB));
    repos = {repoA, repoB};
    QVERIFY(recordDiscard(repoA, QStringLiteral("notes/alpha.txt"), "A change\n"));
    QTest::qWait(5);
    QVERIFY(recordDiscard(repoB, QStringLiteral("notes/alpha.txt"), "B change\n"));
    expectedRows = 2;
  } else if (scenario == QStringLiteral("no-backups")) {
    expectedRows = 0;
  } else if (scenario == QStringLiteral("invalid-patch-failure")) {
    const PatchBackupEntry broken = GitPatchBackup::record(
        repoA, QStringLiteral("Discard"), QStringLiteral("Broken patch"),
        {QStringLiteral("notes/alpha.txt")},
        QStringLiteral("diff --git a/notes/alpha.txt b/notes/alpha.txt\n"
                       "--- a/notes/alpha.txt\n+++ b/notes/alpha.txt\n@@ -1 +1 @@\n"
                       "-not there\n+replacement\n"),
        QString(), &error);
    QVERIFY2(!broken.id.isEmpty(), qPrintable(error));
    expectedRows = 1;
  }

  AllRepositoriesView view;
  view.setRepositories(repos);
  view.resize(1000, 680);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));
  auto *revertBtn = view.findChild<QPushButton *>(QStringLiteral("revertBackupsBtn"));
  QVERIFY(revertBtn);

  int dialogRows = -1;
  bool handled = false;
  QString dialogSummary;
  withNextModal(
      [&](QWidget *modal) {
        auto *dialog = qobject_cast<RevertBackupsDialog *>(modal);
        if (!dialog) {
          return false;
        }
        dialogRows = dialog->rowCount();
        if (auto *summary = dialog->findChild<QLabel *>(QStringLiteral("backupSummary"))) {
          dialogSummary = summary->text();
        }
        if (dialogRows != expectedRows) {
          dialog->reject();
          return true;
        }
        if (scenario == QStringLiteral("cancel")) {
          dialog->setRowChecked(0, true);
          dialog->reject();
        } else if (scenario == QStringLiteral("apply-single") ||
                   scenario == QStringLiteral("corrupt-store-dialog")) {
          dialog->setRowChecked(0, true);
          dialog->accept();
        } else if (scenario == QStringLiteral("apply-older-only")) {
          dialog->setRowChecked(1, true);
          dialog->accept();
        } else if (scenario == QStringLiteral("apply-multiple") ||
                   scenario == QStringLiteral("two-repos") ||
                   scenario == QStringLiteral("partial-failure-newer-applies") ||
                   scenario == QStringLiteral("newer-broken-blocks") ||
                   scenario == QStringLiteral("two-repos-one-broken")) {
          dialog->setRowChecked(0, true);
          dialog->setRowChecked(1, true);
          dialog->accept();
        } else if (scenario == QStringLiteral("invalid-patch-failure")) {
          dialog->setRowChecked(0, true);
          dialog->accept();
        } else {
          dialog->reject();
        }
        handled = true;
        return true;
      },
      [&]() { revertBtn->click(); });
  QVERIFY(handled);
  QCOMPARE(dialogRows, expectedRows);
  auto *statusLabel =
      view.findChild<QLabel *>(QStringLiteral("allRepositoryStatusLabel"));
  QVERIFY(statusLabel);

  const QString alphaPath = QDir(repoA).filePath(QStringLiteral("notes/alpha.txt"));
  if (scenario == QStringLiteral("cancel")) {
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
    QVERIFY(!QFileInfo::exists(QDir(repoA).filePath(QStringLiteral("notes/gamma.txt"))));
    QCOMPARE(GitPatchBackup::list(repoA).size(), 2);
  } else if (scenario == QStringLiteral("apply-single")) {
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/gamma.txt")), QByteArray("gamma change\n"));
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
    QCOMPARE(GitPatchBackup::list(repoA).size(), 2);
  } else if (scenario == QStringLiteral("apply-older-only")) {
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/alpha.txt")), QByteArray("alpha change\n"));
    QVERIFY(!QFileInfo::exists(QDir(repoA).filePath(QStringLiteral("notes/gamma.txt"))));
    QCOMPARE(GitPatchBackup::list(repoA).size(), 2);
  } else if (scenario == QStringLiteral("apply-multiple")) {
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/gamma.txt")), QByteArray("gamma change\n"));
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/alpha.txt")), QByteArray("alpha change\n"));
    QCOMPARE(GitPatchBackup::list(repoA).size(), 2);
  } else if (scenario == QStringLiteral("partial-failure-newer-applies")) {
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/gamma.txt")), QByteArray("gamma change\n"));
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
    QCOMPARE(GitPatchBackup::list(repoA).size(), 2);
    QVERIFY2(statusLabel->text().contains(QStringLiteral("Applied 1")),
             qPrintable(statusLabel->text()));
    QVERIFY2(statusLabel->text().contains(QStringLiteral("Broken older")),
             qPrintable(statusLabel->text()));
  } else if (scenario == QStringLiteral("newer-broken-blocks")) {
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
    QVERIFY(!QFileInfo::exists(QDir(repoA).filePath(QStringLiteral("notes/gamma.txt"))));
    QCOMPARE(GitPatchBackup::list(repoA).size(), 2);
    QVERIFY2(statusLabel->text().contains(QStringLiteral("Applied 0")),
             qPrintable(statusLabel->text()));
    QVERIFY2(statusLabel->text().contains(QStringLiteral("Broken newer")),
             qPrintable(statusLabel->text()));
  } else if (scenario == QStringLiteral("two-repos")) {
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/alpha.txt")), QByteArray("A change\n"));
    QCOMPARE(contentAt(repoB, QStringLiteral("notes/alpha.txt")), QByteArray("B change\n"));
    QCOMPARE(GitPatchBackup::list(repoA).size(), 1);
    QCOMPARE(GitPatchBackup::list(repoB).size(), 1);
  } else if (scenario == QStringLiteral("two-repos-one-broken")) {
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/alpha.txt")), QByteArray("A change\n"));
    QCOMPARE(contentAt(repoB, QStringLiteral("notes/alpha.txt")), QByteArray("one\ntwo\n"));
    QCOMPARE(GitPatchBackup::list(repoA).size(), 1);
    QCOMPARE(GitPatchBackup::list(repoB).size(), 1);
    QVERIFY2(statusLabel->text().contains(QStringLiteral("Applied 1")),
             qPrintable(statusLabel->text()));
    QVERIFY2(statusLabel->text().contains(QStringLiteral("Broken B")),
             qPrintable(statusLabel->text()));
  } else if (scenario == QStringLiteral("corrupt-store-dialog")) {
    QVERIFY2(dialogSummary.contains(QStringLiteral("Could not read all stored patches")),
             qPrintable(dialogSummary));
    QVERIFY2(dialogSummary.contains(QStringLiteral("1 stored")), qPrintable(dialogSummary));
    QCOMPARE(contentAt(repoA, QStringLiteral("notes/alpha.txt")), QByteArray("alpha change\n"));
    QCOMPARE(GitPatchBackup::list(repoA).size(), 1);
  } else if (scenario == QStringLiteral("invalid-patch-failure")) {
    QCOMPARE(readBytesAt(alphaPath), QByteArray("one\ntwo\n"));
    QCOMPARE(GitPatchBackup::list(repoA).size(), 1);
  } else {
    QCOMPARE(GitPatchBackup::list(repoA).size(), 0);
  }
}

void GitGuiTest::gitOpsRejectsInvalidRequests_data() {
  QTest::addColumn<QString>("scenario");
  QTest::newRow("stage-empty-repo") << QStringLiteral("stage-empty-repo");
  QTest::newRow("stage-empty-items") << QStringLiteral("stage-empty-items");
  QTest::newRow("stage-blank-path") << QStringLiteral("stage-blank-path");
  QTest::newRow("unstage-empty-repo") << QStringLiteral("unstage-empty-repo");
  QTest::newRow("unstage-empty-items") << QStringLiteral("unstage-empty-items");
  QTest::newRow("unstage-blank-path") << QStringLiteral("unstage-blank-path");
  QTest::newRow("discard-empty-repo") << QStringLiteral("discard-empty-repo");
  QTest::newRow("discard-empty-items") << QStringLiteral("discard-empty-items");
  QTest::newRow("discard-blank-path") << QStringLiteral("discard-blank-path");
  QTest::newRow("commit-empty-repo") << QStringLiteral("commit-empty-repo");
  QTest::newRow("commit-empty-message") << QStringLiteral("commit-empty-message");
  QTest::newRow("commit-unstaged") << QStringLiteral("commit-unstaged");
  QTest::newRow("amend-no-head") << QStringLiteral("amend-no-head");
  QTest::newRow("stage-missing-repo") << QStringLiteral("stage-missing-repo");
  QTest::newRow("unstage-missing-repo") << QStringLiteral("unstage-missing-repo");
  QTest::newRow("discard-missing-repo") << QStringLiteral("discard-missing-repo");
  QTest::newRow("commit-missing-repo") << QStringLiteral("commit-missing-repo");
  QTest::newRow("stage-non-repo") << QStringLiteral("stage-non-repo");
  QTest::newRow("discard-non-repo") << QStringLiteral("discard-non-repo");
  QTest::newRow("commit-non-repo") << QStringLiteral("commit-non-repo");
}

void GitGuiTest::gitOpsRejectsInvalidRequests() {
  QFETCH(QString, scenario);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  const bool missingRepo = scenario.endsWith(QStringLiteral("-missing-repo"));
  const bool nonRepo = scenario.endsWith(QStringLiteral("-non-repo"));
  if (scenario == QStringLiteral("amend-no-head")) {
    QVERIFY(QDir().mkpath(repo));
    QVERIFY(initRepo(repo));
  } else if (missingRepo) {
    // The repository directory intentionally does not exist.
  } else if (nonRepo) {
    QVERIFY(QDir().mkpath(repo));
  } else {
    QVERIFY(makeTwoCommitRepo(repo));
  }

  GitItem item;
  item.workingTree = true;
  item.filePath = QStringLiteral("notes/alpha.txt");
  GitItem blank;
  blank.workingTree = true;
  GitOperationResult result;
  if (scenario == QStringLiteral("discard-non-repo")) {
    const QString preciousPath = QDir(repo).filePath(QStringLiteral("precious.txt"));
    QVERIFY(writeBytesAt(preciousPath, "precious\n"));
    GitItem precious = item;
    precious.filePath = QStringLiteral("precious.txt");
    precious.untracked = true;
    result = GitOps::discard(repo, {precious});
    QVERIFY2(!result.ok, qPrintable(scenario));
    QVERIFY2(result.error.contains(QStringLiteral("not a git working tree")),
             qPrintable(result.error));
    QCOMPARE(contentAt(repo, QStringLiteral("precious.txt")), QByteArray("precious\n"));
    QVERIFY(GitPatchBackup::list(repo).isEmpty());
    return;
  }
  if (scenario == QStringLiteral("stage-empty-repo")) {
    result = GitOps::stage(QString(), {item});
  } else if (scenario == QStringLiteral("stage-empty-items")) {
    result = GitOps::stage(repo, {});
  } else if (scenario == QStringLiteral("stage-blank-path")) {
    result = GitOps::stage(repo, {blank});
  } else if (scenario == QStringLiteral("unstage-empty-repo")) {
    result = GitOps::unstage(QString(), {item});
  } else if (scenario == QStringLiteral("unstage-empty-items")) {
    result = GitOps::unstage(repo, {});
  } else if (scenario == QStringLiteral("unstage-blank-path")) {
    result = GitOps::unstage(repo, {blank});
  } else if (scenario == QStringLiteral("discard-empty-repo")) {
    result = GitOps::discard(QString(), {item});
  } else if (scenario == QStringLiteral("discard-empty-items")) {
    result = GitOps::discard(repo, {});
  } else if (scenario == QStringLiteral("discard-blank-path")) {
    result = GitOps::discard(repo, {blank});
  } else if (scenario == QStringLiteral("commit-empty-repo")) {
    result = GitOps::commit(QString(), QStringLiteral("message"), false);
  } else if (scenario == QStringLiteral("commit-empty-message")) {
    result = GitOps::commit(repo, QStringLiteral("   "), false);
  } else if (scenario == QStringLiteral("commit-unstaged")) {
    result = GitOps::commit(repo, QStringLiteral("message"), false);
  } else if (scenario == QStringLiteral("stage-missing-repo") ||
             scenario == QStringLiteral("stage-non-repo")) {
    result = GitOps::stage(repo, {item});
  } else if (scenario == QStringLiteral("unstage-missing-repo")) {
    result = GitOps::unstage(repo, {item});
  } else if (scenario == QStringLiteral("discard-missing-repo")) {
    result = GitOps::discard(repo, {item});
  } else if (scenario == QStringLiteral("commit-missing-repo") ||
             scenario == QStringLiteral("commit-non-repo")) {
    result = GitOps::commit(repo, QStringLiteral("message"), false);
  } else {
    result = GitOps::commit(repo, QString(), true);
  }
  QVERIFY2(!result.ok, qPrintable(scenario));
  QVERIFY2(!result.error.isEmpty(), qPrintable(scenario));
  QVERIFY(!result.hasBackup());
  if (missingRepo) {
    QVERIFY(!QDir(repo).exists());
  } else if (!repo.isEmpty() && QDir(repo).exists()) {
    QVERIFY(GitPatchBackup::list(repo).isEmpty());
  }
}

void GitGuiTest::aggregateModelEmptySectionsAndMixedOrdering() {
  const QString root = QStringLiteral("/tmp/gitgui-model-mixed-fixture");
  const QString normalized = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
  const auto makeItem = [](const QString &path, char indexStatus, char worktreeStatus,
                           bool untracked, char status) {
    GitItem item;
    item.workingTree = true;
    item.filePath = path;
    item.indexStatus = indexStatus;
    item.worktreeStatus = worktreeStatus;
    item.untracked = untracked;
    item.status = status;
    return item;
  };
  GitSearchResult mixed;
  mixed.workingTree.append(
      makeItem(QStringLiteral("a-staged-modified.txt"), 'M', ' ', false, 'M'));
  mixed.workingTree.append(
      makeItem(QStringLiteral("b-untracked.txt"), '?', '?', true, 'A'));
  mixed.workingTree.append(makeItem(QStringLiteral("c-staged-new.txt"), 'A', ' ', false, 'A'));
  mixed.workingTree.append(
      makeItem(QStringLiteral("d-deleted.txt"), ' ', 'D', false, 'D'));
  mixed.workingTree.append(makeItem(QStringLiteral("e-both.txt"), 'M', 'M', false, 'M'));

  AggregateGitModel model;
  model.setResults({root}, QHash<QString, GitSearchResult>{{normalized, mixed}},
                   AggregateGitModel::Presentation::Changes, false, {root});
  QCOMPARE(filePathsInSection(&model, root, QStringLiteral("Staged")),
           QStringList({QStringLiteral("a-staged-modified.txt"),
                        QStringLiteral("c-staged-new.txt"), QStringLiteral("e-both.txt")}));
  QCOMPARE(filePathsInSection(&model, root, QStringLiteral("Changes")),
           QStringList({QStringLiteral("b-untracked.txt"), QStringLiteral("d-deleted.txt")}));
  const QModelIndex stagedSection = findSectionIndex(&model, root, QStringLiteral("Staged"));
  const QModelIndex changesSection = findSectionIndex(&model, root, QStringLiteral("Changes"));
  QVERIFY(stagedSection.isValid() && changesSection.isValid());
  QCOMPARE(stagedSection.data(CommonUi::TrailingTextRole).toString(), QStringLiteral("3"));
  QCOMPARE(changesSection.data(CommonUi::TrailingTextRole).toString(), QStringLiteral("2"));
  for (const QString &path : {QStringLiteral("a-staged-modified.txt"),
                              QStringLiteral("c-staged-new.txt"),
                              QStringLiteral("e-both.txt")}) {
    QVERIFY(findAggregateFileIndexInSection(&model, root, QStringLiteral("Staged"), path)
                .isValid());
    QVERIFY(!findAggregateFileIndexInSection(&model, root, QStringLiteral("Changes"), path)
                 .isValid());
  }
  for (const QString &path : {QStringLiteral("b-untracked.txt"),
                              QStringLiteral("d-deleted.txt")}) {
    const QModelIndex changesIndex =
        findAggregateFileIndexInSection(&model, root, QStringLiteral("Changes"), path);
    QVERIFY(changesIndex.isValid());
    QCOMPARE(changesIndex.data(AggregateGitModel::StagedRole).toBool(), false);
    QVERIFY(!findAggregateFileIndexInSection(&model, root, QStringLiteral("Staged"), path)
                 .isValid());
  }

  AggregateGitModel emptyModel;
  const GitSearchResult emptyResult;
  emptyModel.setResults({root}, QHash<QString, GitSearchResult>{{normalized, emptyResult}},
                        AggregateGitModel::Presentation::Changes, false, {root});
  const QModelIndex emptyStaged = findSectionIndex(&emptyModel, root, QStringLiteral("Staged"));
  const QModelIndex emptyChanges = findSectionIndex(&emptyModel, root, QStringLiteral("Changes"));
  QVERIFY(emptyStaged.isValid() && emptyChanges.isValid());
  QCOMPARE(emptyModel.rowCount(emptyStaged), 1);
  QCOMPARE(emptyModel.rowCount(emptyChanges), 1);
  QCOMPARE(emptyModel.kindAt(emptyModel.index(0, 0, emptyStaged)),
           AggregateGitModel::ItemKind::Empty);
  QCOMPARE(emptyModel.kindAt(emptyModel.index(0, 0, emptyChanges)),
           AggregateGitModel::ItemKind::Empty);
  QCOMPARE(sectionEmptyText(&emptyModel, root, QStringLiteral("Staged")),
           QStringLiteral("Nothing staged"));
  QCOMPARE(sectionEmptyText(&emptyModel, root, QStringLiteral("Changes")),
           QStringLiteral("Working tree clean"));
}

void GitGuiTest::allRepositoriesViewMixedSelectionMovesAllFiles() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/alpha.txt")),
                       "alpha-working-marker\n"));
  QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/beta.txt")),
                       "beta-staged-marker\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("notes/beta.txt")}));
  QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/gamma.txt")),
                       "gamma-untracked-marker\n"));

  AllRepositoriesView view;
  view.setRepositories({repo});
  view.resize(1100, 760);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));
  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  auto *stageBtn = view.findChild<QPushButton *>(QStringLiteral("stageFileBtn"));
  auto *unstageBtn = view.findChild<QPushButton *>(QStringLiteral("unstageFileBtn"));
  auto *discardBtn = view.findChild<QPushButton *>(QStringLiteral("discardFileBtn"));
  QVERIFY(stageBtn && unstageBtn && discardBtn);

  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/alpha.txt"))
          .isValid(),
      10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Staged"),
                                      QStringLiteral("notes/beta.txt"))
          .isValid(),
      10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/gamma.txt"))
          .isValid(),
      10000);

  const QModelIndex alpha =
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/alpha.txt"));
  const QModelIndex beta =
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Staged"),
                                      QStringLiteral("notes/beta.txt"));
  const QModelIndex gamma =
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/gamma.txt"));
  selectTreeFileRows(tree, {alpha});
  QVERIFY(stageBtn->isEnabled());
  QVERIFY(!unstageBtn->isEnabled());
  selectTreeFileRows(tree, {beta});
  QVERIFY(!stageBtn->isEnabled());
  QVERIFY(unstageBtn->isEnabled());

  selectTreeFileRows(tree, {alpha, beta, gamma});
  QVERIFY(stageBtn->isEnabled());
  QVERIFY(unstageBtn->isEnabled());
  QVERIFY(discardBtn->isEnabled());
  QCOMPARE(view.selectedRepositoryItems().size(), 3);

  unstageBtn->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      filePathsInSection(model, repo, QStringLiteral("Changes")).size() == 3, 10000);
  for (const QString &path : {QStringLiteral("notes/alpha.txt"),
                              QStringLiteral("notes/beta.txt"),
                              QStringLiteral("notes/gamma.txt")}) {
    QVERIFY(sectionContainsFile(model, repo, QStringLiteral("Changes"), path));
    QVERIFY(!sectionContainsFile(model, repo, QStringLiteral("Staged"), path));
  }
  QCOMPARE(sectionEmptyText(model, repo, QStringLiteral("Staged")),
           QStringLiteral("Nothing staged"));
  QCOMPARE(findSectionIndex(model, repo, QStringLiteral("Staged"))
               .data(CommonUi::TrailingTextRole)
               .toString(),
           QStringLiteral("0"));
  QCOMPARE(findSectionIndex(model, repo, QStringLiteral("Changes"))
               .data(CommonUi::TrailingTextRole)
               .toString(),
           QStringLiteral("3"));
  QCOMPARE(GitPatchBackup::list(repo).size(), 1);
  QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Unstage"));

  selectTreeFileRows(tree,
                     {findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                                      QStringLiteral("notes/alpha.txt")),
                      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                                      QStringLiteral("notes/beta.txt")),
                      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                                      QStringLiteral("notes/gamma.txt"))});
  stageBtn->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      filePathsInSection(model, repo, QStringLiteral("Staged")).size() == 3, 10000);
  for (const QString &path : {QStringLiteral("notes/alpha.txt"),
                              QStringLiteral("notes/beta.txt"),
                              QStringLiteral("notes/gamma.txt")}) {
    QVERIFY(sectionContainsFile(model, repo, QStringLiteral("Staged"), path));
    QVERIFY(!sectionContainsFile(model, repo, QStringLiteral("Changes"), path));
  }
  QCOMPARE(sectionEmptyText(model, repo, QStringLiteral("Changes")),
           QStringLiteral("Working tree clean"));
  QTRY_VERIFY(view.repositoryHasStagedChanges(repo));
  QCOMPARE(GitPatchBackup::list(repo).size(), 2);
  QCOMPARE(GitPatchBackup::list(repo).first().operation, QStringLiteral("Stage"));

  // The flow above ends with all three files staged. Put beta in Staged with a
  // working-tree edit and alpha/gamma back in Changes, then verify scoped
  // diffs for repository and section/file rows in this same view.
  auto *stack = view.findChild<QStackedWidget *>(QStringLiteral("allRepositoryDetailStack"));
  QVERIFY(stack);
  auto *scroll = view.findChild<QScrollArea *>(QStringLiteral("allChangesScroll"));
  QVERIFY(scroll);
  QSignalSpy refreshSpy(model, &QAbstractItemModel::modelReset);
  QSignalSpy removedSpy(model, &QAbstractItemModel::rowsRemoved);
  QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/beta.txt")),
                       "beta-staged-marker\nbeta-working-marker\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("restore"), QStringLiteral("--staged"),
                          QStringLiteral("--"), QStringLiteral("notes/alpha.txt"),
                          QStringLiteral("notes/gamma.txt")}));
  view.refreshRepository(repo);
  QTRY_VERIFY_WITH_TIMEOUT(refreshSpy.count() + removedSpy.count() > 0, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/alpha.txt"))
          .isValid(),
      10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/gamma.txt"))
          .isValid(),
      10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Staged"),
                                      QStringLiteral("notes/beta.txt"))
          .isValid(),
      10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      !findAggregateFileIndexInSection(model, repo, QStringLiteral("Staged"),
                                       QStringLiteral("notes/alpha.txt"))
           .isValid() &&
          !findAggregateFileIndexInSection(model, repo, QStringLiteral("Staged"),
                                           QStringLiteral("notes/gamma.txt"))
               .isValid(),
      10000);
  tree->expandAll();
  QApplication::processEvents();

  const QString repoName = QFileInfo(repo).fileName();
  const auto clickRow = [&](const QModelIndex &index) {
    tree->scrollTo(index);
    QApplication::processEvents();
    const QRect rect = tree->visualRect(index);
    if (!rect.isValid()) {
      return false;
    }
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, rect.center());
    QApplication::processEvents();
    return true;
  };
  const auto canvasDiffFor = [&](const QString &path) -> SideBySideDiffView * {
    const QString wanted = repoName + QLatin1Char('/') + path;
    for (QLabel *label : scroll->findChildren<QLabel *>(QStringLiteral("allChangeFilePath"))) {
      if (label->isVisible() && label->text() == wanted) {
        return label->parentWidget()->findChild<SideBySideDiffView *>();
      }
    }
    return nullptr;
  };
  const auto singleDiffNow = [&]() -> SideBySideDiffView * {
    if (stack->currentWidget() == scroll || !stack->currentWidget()) {
      return nullptr;
    }
    return stack->currentWidget()->findChild<SideBySideDiffView *>();
  };

  QVERIFY(clickRow(findRepositoryRow(model, repo)));
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 3, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(stack->currentWidget(), scroll, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(visibleChangeLabels(scroll).size(), 3, 10000);
  const auto combinedBetaReady = [&]() {
    SideBySideDiffView *diff = canvasDiffFor(QStringLiteral("notes/beta.txt"));
    return diff && diff->rightText().contains(QStringLiteral("beta-staged-marker")) &&
           diff->rightText().contains(QStringLiteral("beta-working-marker")) &&
           !diff->leftText().contains(QStringLiteral("beta-staged-marker"));
  };
  QTRY_VERIFY_WITH_TIMEOUT(combinedBetaReady(), 10000);
  QVERIFY(visibleChangeLabels(scroll).join(QLatin1Char('\n'))
              .contains(QStringLiteral("notes/alpha.txt")));
  QVERIFY(visibleChangeLabels(scroll).join(QLatin1Char('\n'))
              .contains(QStringLiteral("notes/gamma.txt")));

  const QModelIndex changesRow = findSectionIndex(model, repo, QStringLiteral("Changes"));
  QVERIFY(changesRow.isValid());
  QVERIFY(clickRow(changesRow));
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 2, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(stack->currentWidget(), scroll, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(visibleChangeLabels(scroll).size(), 2, 10000);
  QVERIFY(!visibleChangeLabels(scroll).join(QLatin1Char('\n'))
               .contains(QStringLiteral("notes/beta.txt")));
  const auto unstagedAlphaReady = [&]() {
    SideBySideDiffView *diff = canvasDiffFor(QStringLiteral("notes/alpha.txt"));
    return diff && diff->rightText().contains(QStringLiteral("alpha-working-marker")) &&
           !diff->leftText().contains(QStringLiteral("alpha-working-marker"));
  };
  QTRY_VERIFY_WITH_TIMEOUT(unstagedAlphaReady(), 10000);
  const auto untrackedGammaReady = [&]() {
    SideBySideDiffView *diff = canvasDiffFor(QStringLiteral("notes/gamma.txt"));
    return diff && diff->rightText().contains(QStringLiteral("gamma-untracked-marker"));
  };
  QTRY_VERIFY_WITH_TIMEOUT(untrackedGammaReady(), 10000);

  const QModelIndex changesAlpha = findAggregateFileIndexInSection(
      model, repo, QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt"));
  QVERIFY(changesAlpha.isValid());
  QVERIFY(clickRow(changesAlpha));
  QTRY_VERIFY_WITH_TIMEOUT(
      singleDiffNow() &&
          singleDiffNow()->rightText().contains(QStringLiteral("alpha-working-marker")),
      10000);

  const QModelIndex stagedRow = findSectionIndex(model, repo, QStringLiteral("Staged"));
  QVERIFY(stagedRow.isValid());
  QVERIFY(clickRow(stagedRow));
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 1, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(
      singleDiffNow() &&
          singleDiffNow()->rightText().contains(QStringLiteral("beta-staged-marker")),
      10000);
  QVERIFY(!singleDiffNow()->rightText().contains(QStringLiteral("beta-working-marker")));
  QVERIFY(!singleDiffNow()->leftText().contains(QStringLiteral("beta-staged-marker")));

  const QModelIndex changesGamma = findAggregateFileIndexInSection(
      model, repo, QStringLiteral("Changes"), QStringLiteral("notes/gamma.txt"));
  QVERIFY(changesGamma.isValid());
  QVERIFY(clickRow(changesGamma));
  QTRY_VERIFY_WITH_TIMEOUT(
      singleDiffNow() &&
          singleDiffNow()->rightText().contains(QStringLiteral("gamma-untracked-marker")),
      10000);

  const QModelIndex stagedBeta = findAggregateFileIndexInSection(
      model, repo, QStringLiteral("Staged"), QStringLiteral("notes/beta.txt"));
  QVERIFY(stagedBeta.isValid());
  QVERIFY(clickRow(stagedBeta));
  QTRY_VERIFY_WITH_TIMEOUT(
      singleDiffNow() &&
          singleDiffNow()->rightText().contains(QStringLiteral("beta-staged-marker")),
      10000);
  QVERIFY(!singleDiffNow()->rightText().contains(QStringLiteral("beta-working-marker")));

  // Clicking the branch indicator only collapses the repository; the selected
  // descendants and their combined diff stay and a second click expands again.
  QVERIFY(clickRow(findRepositoryRow(model, repo)));
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 3, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(stack->currentWidget(), scroll, 5000);
  const QModelIndex repoRow = findRepositoryRow(model, repo);
  tree->scrollTo(repoRow);
  QApplication::processEvents();
  const QRect repoRect = tree->visualRect(repoRow);
  QVERIFY(repoRect.isValid());
  const QPoint indicatorPoint(5, repoRect.center().y());
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, indicatorPoint);
  QApplication::processEvents();
  QVERIFY(!tree->isExpanded(repoRow));
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 3, 5000);
  QCOMPARE(stack->currentWidget(), scroll);
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, indicatorPoint);
  QApplication::processEvents();
  QVERIFY(tree->isExpanded(repoRow));
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 3, 5000);
  QCOMPARE(stack->currentWidget(), scroll);
}

void GitGuiTest::allRepositoriesViewHeaderClicksHighlightTheClickedRow() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/alpha.txt")),
                       "alpha-header-highlight\n"));
  QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/beta.txt")),
                       "beta-header-highlight\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("notes/beta.txt")}));
  QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/gamma.txt")),
                       "gamma-header-highlight\n"));

  AllRepositoriesView view;
  view.setRepositories({repo});
  view.resize(1100, 760);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));
  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);

  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/alpha.txt"))
          .isValid(),
      10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Staged"),
                                      QStringLiteral("notes/beta.txt"))
          .isValid(),
      10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/gamma.txt"))
          .isValid(),
      10000);
  tree->expandAll();
  QApplication::processEvents();

  const auto clickRow = [&](const QModelIndex &index) {
    tree->scrollTo(index);
    QApplication::processEvents();
    const QRect rect = tree->visualRect(index);
    if (!rect.isValid()) {
      return false;
    }
    QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, rect.center());
    QApplication::processEvents();
    return true;
  };
  const auto rowSelected = [&](const QModelIndex &index) {
    return index.isValid() && tree->selectionModel()->isSelected(index) &&
           tree->currentIndex() == index;
  };

  // Clicking a repository header keeps the header itself selected/current while
  // selecting all of its descendant files.
  QVERIFY(clickRow(findRepositoryRow(model, repo)));
  QTRY_VERIFY_WITH_TIMEOUT(rowSelected(findRepositoryRow(model, repo)), 5000);
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 3, 5000);

  // Clicking Staged leaves that section header highlighted and selects only
  // its staged file, clearing the repository header and Changes descendants.
  QVERIFY(clickRow(findSectionIndex(model, repo, QStringLiteral("Staged"))));
  QTRY_VERIFY_WITH_TIMEOUT(
      rowSelected(findSectionIndex(model, repo, QStringLiteral("Staged"))), 5000);
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 1, 5000);
  const auto betaInStaged = [&]() {
    return findAggregateFileIndexInSection(model, repo, QStringLiteral("Staged"),
                                           QStringLiteral("notes/beta.txt"));
  };
  QTRY_VERIFY_WITH_TIMEOUT(betaInStaged().isValid() &&
                               tree->selectionModel()->isSelected(betaInStaged()),
                           5000);
  QVERIFY(!tree->selectionModel()->isSelected(findRepositoryRow(model, repo)));

  // Same for Changes: its header stays highlighted along with both files.
  QVERIFY(clickRow(findSectionIndex(model, repo, QStringLiteral("Changes"))));
  QTRY_VERIFY_WITH_TIMEOUT(
      rowSelected(findSectionIndex(model, repo, QStringLiteral("Changes"))), 5000);
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 2, 5000);
  QVERIFY(!tree->selectionModel()->isSelected(
      findSectionIndex(model, repo, QStringLiteral("Staged"))));

  // A model rebuild triggered by a refresh must preserve the highlighted
  // header and its file selection rather than dropping back to files only.
  QSignalSpy resetSpy(model, &QAbstractItemModel::modelReset);
  view.refreshRepository(repo);
  QTRY_VERIFY_WITH_TIMEOUT(resetSpy.count() > 0, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/alpha.txt"))
          .isValid(),
      10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      rowSelected(findSectionIndex(model, repo, QStringLiteral("Changes"))), 5000);
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 2, 5000);

  // Clicking a file selects just that file, so the section highlight does not
  // get stuck on the previous header.
  QVERIFY(clickRow(findAggregateFileIndexInSection(
      model, repo, QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt"))));
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 1, 5000);
  QVERIFY(!tree->selectionModel()->isSelected(
      findSectionIndex(model, repo, QStringLiteral("Changes"))));
}

void GitGuiTest::allRepositoriesViewMultiSelectionUpdatesAndManyFiles() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/alpha.txt")), "marker-alpha\n"));
  QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/beta.txt")), "marker-beta\n"));
  for (int i = 0; i < 25; ++i) {
    const QString path = QStringLiteral("extra%1.txt").arg(i);
    QVERIFY(writeBytesAt(QDir(repo).filePath(path),
                         QStringLiteral("marker-%1\n").arg(QFileInfo(path).completeBaseName())
                             .toUtf8()));
  }

  AllRepositoriesView view;
  view.setRepositories({repo});
  view.resize(1100, 760);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));
  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  auto *stack = view.findChild<QStackedWidget *>(QStringLiteral("allRepositoryDetailStack"));
  QVERIFY(stack);
  auto *scroll = view.findChild<QScrollArea *>(QStringLiteral("allChangesScroll"));
  QVERIFY(scroll);
  QTRY_COMPARE_WITH_TIMEOUT(
      filePathsInSection(model, repo, QStringLiteral("Changes")).size(), 27, 10000);

  const QString repoName = QFileInfo(repo).fileName();
  const auto labelFor = [&repoName](const QString &path) {
    return repoName + QLatin1Char('/') + path;
  };
  const auto visibleLabelsNow = [&]() {
    QStringList labels = visibleChangeLabels(scroll);
    labels.sort();
    return labels;
  };
  const auto diffTextFor = [&](const QString &path) {
    const QString wanted = labelFor(path);
    for (QLabel *label : scroll->findChildren<QLabel *>(QStringLiteral("allChangeFilePath"))) {
      if (label->isVisible() && label->text() == wanted) {
        if (auto *diff = label->parentWidget()->findChild<SideBySideDiffView *>()) {
          return diff->rightText();
        }
      }
    }
    return QString();
  };

  selectTreeFileRows(tree,
                     {findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")),
                      findAggregateFileIndex(model, repo, QStringLiteral("notes/beta.txt")),
                      findAggregateFileIndex(model, repo, QStringLiteral("extra0.txt")),
                      findAggregateFileIndex(model, repo, QStringLiteral("extra3.txt"))});
  QTRY_COMPARE_WITH_TIMEOUT(stack->currentWidget(), scroll, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(visibleChangeLabels(scroll).size(), 4, 10000);
  QStringList expectedNames{labelFor(QStringLiteral("extra0.txt")),
                            labelFor(QStringLiteral("extra3.txt")),
                            labelFor(QStringLiteral("notes/alpha.txt")),
                            labelFor(QStringLiteral("notes/beta.txt"))};
  expectedNames.sort();
  QTRY_COMPARE_WITH_TIMEOUT(visibleLabelsNow(), expectedNames, 10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      diffTextFor(QStringLiteral("notes/alpha.txt")).contains(QStringLiteral("marker-alpha")), 10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      diffTextFor(QStringLiteral("extra3.txt")).contains(QStringLiteral("marker-extra3")), 10000);

  selectTreeFileRows(tree,
                     {findAggregateFileIndex(model, repo, QStringLiteral("notes/alpha.txt")),
                      findAggregateFileIndex(model, repo, QStringLiteral("extra7.txt"))});
  QTRY_COMPARE_WITH_TIMEOUT(visibleChangeLabels(scroll).size(), 2, 10000);
  QStringList reduced{labelFor(QStringLiteral("extra7.txt")),
                      labelFor(QStringLiteral("notes/alpha.txt"))};
  reduced.sort();
  QTRY_COMPARE_WITH_TIMEOUT(visibleLabelsNow(), reduced, 10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      diffTextFor(QStringLiteral("notes/alpha.txt")).contains(QStringLiteral("marker-alpha")), 10000);
  QTRY_VERIFY_WITH_TIMEOUT(
      diffTextFor(QStringLiteral("extra7.txt")).contains(QStringLiteral("marker-extra7")), 10000);
  QTRY_VERIFY_WITH_TIMEOUT(view.selectedRepositoryItems().size() == 2, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(visibleChangeLabels(scroll).size(), 2, 5000);
  {
    QSignalSpy resetSpy(model, &QAbstractItemModel::modelReset);
    QSignalSpy removedSpy(model, &QAbstractItemModel::rowsRemoved);
    view.refreshRepository(repo);
    QTRY_VERIFY_WITH_TIMEOUT(resetSpy.count() + removedSpy.count() > 0, 5000);
  }
  QTRY_VERIFY_WITH_TIMEOUT(view.selectedRepositoryItems().size() == 2, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(stack->currentWidget(), scroll, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(visibleChangeLabels(scroll).size(), 2, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(
      diffTextFor(QStringLiteral("extra7.txt")).contains(QStringLiteral("marker-extra7")), 10000);
  QVERIFY(!visibleChangeLabels(scroll).join(QLatin1Char('\n'))
               .contains(QStringLiteral("notes/beta.txt")));

  selectTreeFileRows(tree, {findAggregateFileIndex(model, repo, QStringLiteral("notes/beta.txt"))});
  QTRY_VERIFY_WITH_TIMEOUT(stack->currentWidget() != scroll, 5000);
  QCOMPARE(stack->currentWidget()->objectName(), QStringLiteral("allRepositoryDiffPage"));
  auto *singleDiff = stack->currentWidget()->findChild<SideBySideDiffView *>();
  QVERIFY(singleDiff);
  QTRY_VERIFY_WITH_TIMEOUT(singleDiff->rightText().contains(QStringLiteral("marker-beta")), 10000);
  bool titleFound = false;
  for (QLabel *label : singleDiff->findChildren<QLabel *>()) {
    titleFound = titleFound || label->text() == QStringLiteral("notes/beta.txt");
  }
  QVERIFY(titleFound);

  selectTreeFileRows(tree, {findRepositoryRow(model, repo)});
  QTRY_COMPARE_WITH_TIMEOUT(view.selectedRepositoryItems().size(), 27, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(stack->currentWidget(), scroll, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(!visibleChangeLabels(scroll).isEmpty(), 10000);
}

void GitGuiTest::allRepositoriesViewUnsavedMarkerBehaviors_data() {
  QTest::addColumn<QString>("scenario");
  QTest::newRow("undo-clears") << QStringLiteral("undo-clears");
  QTest::newRow("refresh-preserves") << QStringLiteral("refresh-preserves");
  QTest::newRow("toggle-preserves") << QStringLiteral("toggle-preserves");
}

void GitGuiTest::allRepositoriesViewUnsavedMarkerBehaviors() {
  QFETCH(QString, scenario);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  const QString alphaPath = QDir(repo).filePath(QStringLiteral("notes/alpha.txt"));
  QVERIFY(writeBytesAt(alphaPath, "alpha-base\n"));

  AllRepositoriesView view;
  view.setRepositories({repo});
  view.resize(1100, 760);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));
  auto *tree = view.findChild<QTreeView *>(QStringLiteral("allRepositoryChangesTree"));
  QVERIFY(tree);
  auto *model = qobject_cast<AggregateGitModel *>(tree->model());
  QVERIFY(model);
  auto *editButton = view.findChild<QPushButton *>(QStringLiteral("editAggregateFileBtn"));
  auto *stack = view.findChild<QStackedWidget *>(QStringLiteral("allRepositoryDetailStack"));
  QVERIFY(editButton && stack);
  QTRY_VERIFY_WITH_TIMEOUT(
      findAggregateFileIndexInSection(model, repo, QStringLiteral("Changes"),
                                      QStringLiteral("notes/alpha.txt"))
          .isValid(),
      10000);
  const auto unsavedAlpha = [&]() {
    const QModelIndex index = findAggregateFileIndexInSection(
        model, repo, QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt"));
    return index.isValid() && index.data(AggregateGitModel::UnsavedRole).toBool();
  };

  tree->setCurrentIndex(findAggregateFileIndexInSection(
      model, repo, QStringLiteral("Changes"), QStringLiteral("notes/alpha.txt")));
  QApplication::processEvents();
  editButton->click();
  auto *pane = qobject_cast<FileEditorPane *>(stack->currentWidget());
  QVERIFY(pane);
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("buffer-line\n"));
  QTRY_VERIFY(unsavedAlpha());

  if (scenario == QStringLiteral("undo-clears")) {
    pane->editor()->undo();
    QTRY_VERIFY(!unsavedAlpha());
    QVERIFY(!pane->isDirty());
    QTest::qWait(300);
    QCOMPARE(readBytesAt(alphaPath), QByteArray("alpha-base\n"));
    return;
  }

  if (scenario == QStringLiteral("refresh-preserves")) {
    QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/gamma.txt")), "gamma-new\n"));
    view.refreshRepository(repo);
    QTRY_VERIFY_WITH_TIMEOUT(
        findAggregateFileIndex(model, repo, QStringLiteral("notes/gamma.txt")).isValid(), 10000);
    QTRY_VERIFY(unsavedAlpha());
    QCOMPARE(readBytesAt(alphaPath), QByteArray("alpha-base\n"));
    pane->editor()->setFocus();
    keyClickWithModifiers(pane->editor(), Qt::Key_S, Qt::ControlModifier);
    QTRY_COMPARE_WITH_TIMEOUT(readBytesAt(alphaPath),
                              QByteArray("alpha-base\nbuffer-line\n"), 5000);
    QTRY_VERIFY(!unsavedAlpha());
    return;
  }

  editButton->click();
  QTRY_VERIFY(stack->currentWidget() != pane);
  QTRY_VERIFY(unsavedAlpha());
  editButton->click();
  QTRY_VERIFY(stack->currentWidget() == pane);
  QTRY_VERIFY(unsavedAlpha());
  pane->editor()->setFocus();
  pane->editor()->moveCursor(QTextCursor::End);
  pane->editor()->insertPlainText(QStringLiteral("more\n"));
  keyClickWithModifiers(pane->editor(), Qt::Key_S, Qt::ControlModifier);
  QTRY_COMPARE_WITH_TIMEOUT(readBytesAt(alphaPath),
                            QByteArray("alpha-base\nbuffer-line\nmore\n"), 5000);
  QTRY_VERIFY(!unsavedAlpha());
}

void GitGuiTest::revertBackupsDialogPreservesReadErrorWarning() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path() + QStringLiteral("/repo");
  QVERIFY(makeTwoCommitRepo(repo));
  QVERIFY(writeBytesAt(QDir(repo).filePath(QStringLiteral("notes/alpha.txt")), "alpha change\n"));
  const GitOperationResult discard = GitOps::discard(repo, GitQuery::workingTreeChanges(repo));
  QVERIFY2(discard.ok, qPrintable(discard.error));
  QString error;
  const PatchBackupEntry entry = GitPatchBackup::record(
      repo, discard.operation, discard.summary, discard.files, discard.worktreeBackupPatch,
      discard.indexBackupPatch, &error);
  QVERIFY2(!entry.id.isEmpty(), qPrintable(error));
  const QString storage = GitPatchBackup::storageDirectory(repo);
  QVERIFY(!storage.isEmpty());
  const QString corruptDir = QDir(storage).filePath(QStringLiteral("99999999-000000-000-corrupt"));
  QVERIFY(QDir().mkpath(corruptDir));
  QVERIFY(writeBytesAt(QDir(corruptDir).filePath(QStringLiteral("meta.json")),
                       "{not valid json"));
  QString listError;
  QCOMPARE(GitPatchBackup::list(repo, &listError).size(), 1);
  QVERIFY(!listError.isEmpty());

  RevertBackupsDialog dialog({repo});
  QCOMPARE(dialog.rowCount(), 1);
  auto *summary = dialog.findChild<QLabel *>(QStringLiteral("backupSummary"));
  auto *applyBtn = dialog.findChild<QPushButton *>(QStringLiteral("backupApplyBtn"));
  QVERIFY(summary && applyBtn);
  QVERIFY2(summary->text().contains(QStringLiteral("Could not read all stored patches")),
           qPrintable(summary->text()));
  QVERIFY2(summary->text().contains(QStringLiteral("1 stored")),
           qPrintable(summary->text()));
  dialog.setRowChecked(0, true);
  QVERIFY(applyBtn->isEnabled());
  QVERIFY(summary->text().contains(QStringLiteral("1 of 1")));
  QVERIFY(summary->text().contains(QStringLiteral("Could not read all stored patches")));
  dialog.setRowChecked(0, false);
  QVERIFY(!applyBtn->isEnabled());
  QVERIFY(summary->text().contains(QStringLiteral("Could not read all stored patches")));
}

QTEST_MAIN(GitGuiTest)
#include "gitgui_test.moc"
