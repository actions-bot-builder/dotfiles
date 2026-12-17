#include "fileeditorpane.h"
#include "gitquery.h"
#include "gitrevert.h"
#include "gitsnapshot.h"
// Covers Git snapshot lifecycle, restore behavior, and dialog interactions.
#include "mainwindow.h"
#include "snapshotdialog.h"

#include <common-qt/code_text_edit.h>
#include <common-qt/confirm_button.h>
#include <common-qt/process_runner.h>

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QListView>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>

namespace {

bool runGit(const QString &repoPath, const QStringList &args, QString *stdoutOut = nullptr) {
  QStringList fullArgs{QStringLiteral("-C"), repoPath};
  fullArgs.append(args);
  const CommonUi::ProcessResult res =
      CommonUi::ProcessRunner::runSync(QStringLiteral("git"), fullArgs, 15000);
  if (stdoutOut) {
    *stdoutOut = QString::fromUtf8(res.standardOutput);
  }
  return res.succeeded();
}

bool writeFile(const QString &path, const QByteArray &data) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return false;
  }
  return file.write(data) == data.size();
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return file.readAll();
}

QString initRepo(QTemporaryDir &dir) {
  const QString repo = QFileInfo(dir.path()).canonicalFilePath();
  if (!runGit(repo, {QStringLiteral("init")})) {
    return {};
  }
  runGit(repo, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")});
  runGit(repo,
         {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@local")});
  return repo;
}

} // namespace

class SnapshotTest : public QObject {
  Q_OBJECT

private slots:
  void snapshotCreationAndDeduplication_data();
  void snapshotCreationAndDeduplication();
  void diffAndRestoreScenarios_data();
  void diffAndRestoreScenarios();
  void snapshotPreservesIndexIgnoresAndExcludesFromSearch();
  void preRevertBackupRecoversDiscardedAndDeletedFiles();
  void fileEditorSaveOverDiskSnapshotsExternalChanges();
  void snapshotDialogDefaultsAndControls();
  void mainWindowHidesSnapshotRefsFromSearch();

};

void SnapshotTest::snapshotCreationAndDeduplication_data() {
  QTest::addColumn<QString>("secondLabel");
  QTest::addColumn<bool>("mutateBeforeSecond");
  QTest::addColumn<bool>("skipIfUnchanged");
  QTest::addColumn<QString>("expectedSecondLabel");
  QTest::addColumn<int>("expectedCount");
  QTest::addColumn<bool>("expectSameRef");

  QTest::newRow("dedup_unchanged")
      << QStringLiteral("Ignored label") << false << true << QStringLiteral("First") << 1 << true;
  QTest::newRow("new_when_forced")
      << QStringLiteral("Explicit") << false << false << QStringLiteral("Explicit") << 2 << false;
  QTest::newRow("empty_label_defaults")
      << QString() << false << false << QStringLiteral("Manual snapshot") << 2 << false;
  QTest::newRow("new_when_tree_changed")
      << QStringLiteral("After edit") << true << true << QStringLiteral("After edit") << 2 << false;
}

void SnapshotTest::snapshotCreationAndDeduplication() {
  QFETCH(QString, secondLabel);
  QFETCH(bool, mutateBeforeSecond);
  QFETCH(bool, skipIfUnchanged);
  QFETCH(QString, expectedSecondLabel);
  QFETCH(int, expectedCount);
  QFETCH(bool, expectSameRef);

  QTemporaryDir dir;
  const QString repo = initRepo(dir);
  QVERIFY(!repo.isEmpty());

  QVERIFY(writeFile(repo + QStringLiteral("/a.txt"), "hello\n"));
  QVERIFY(runGit(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGit(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));

  const GitSnapshotInfo first = GitSnapshot::create(repo, QStringLiteral("First"), true);
  QVERIFY(first.isValid());

  if (mutateBeforeSecond) {
    QVERIFY(writeFile(repo + QStringLiteral("/a.txt"), "changed\n"));
  }

  const GitSnapshotInfo second = GitSnapshot::create(repo, secondLabel, skipIfUnchanged);
  QVERIFY(second.isValid());
  QCOMPARE(second.label, expectedSecondLabel);
  QCOMPARE(second.refName == first.refName, expectSameRef);
  QCOMPARE(GitSnapshot::list(repo).size(), expectedCount);
}

void SnapshotTest::diffAndRestoreScenarios_data() {
  QTest::addColumn<bool>("unbornRepo");
  QTest::addColumn<bool>("commitTargetBeforeSnapshot");
  QTest::addColumn<QString>("relPath");
  QTest::addColumn<QByteArray>("snapshotContent");
  QTest::addColumn<bool>("executable");
  QTest::addColumn<bool>("symlink");
  QTest::addColumn<bool>("deleteOnDiskBeforeDiff");
  QTest::addColumn<QByteArray>("postSnapshotContent");
  QTest::addColumn<int>("expectedAction");
  QTest::addColumn<bool>("applyDelete");

  QTest::newRow("modified_tracked")
      << false << true << QStringLiteral("tracked.txt") << QByteArray("user_edit\n") << false << false
      << false << QByteArray("broken_edit\n") << static_cast<int>(SnapshotRestoreAction::RestoreFile)
      << false;
  QTest::newRow("deleted_untracked")
      << false << false << QStringLiteral("notes.txt") << QByteArray("user_untracked\n") << false
      << false << true << QByteArray() << static_cast<int>(SnapshotRestoreAction::RestoreFile)
      << false;
  QTest::newRow("added_after_snapshot_kept_unless_applied")
      << false << false << QStringLiteral("llm_new.cpp") << QByteArray() << false << false << false
      << QByteArray("int llm() { return 1; }\n")
      << static_cast<int>(SnapshotRestoreAction::DeleteAdded) << false;
  QTest::newRow("added_after_snapshot_deleted_when_applied")
      << false << false << QStringLiteral("llm_new.cpp") << QByteArray() << false << false << false
      << QByteArray("int llm() { return 1; }\n")
      << static_cast<int>(SnapshotRestoreAction::DeleteAdded) << true;
  QTest::newRow("nested_utf8_path")
      << false << false << QStringLiteral("sub/dir/café file.txt") << QByteArray("utf8-content\n")
      << false << false << true << QByteArray()
      << static_cast<int>(SnapshotRestoreAction::RestoreFile) << false;
  QTest::newRow("executable_mode")
      << false << false << QStringLiteral("run.sh") << QByteArray("#!/bin/sh\necho hi\n") << true
      << false << true << QByteArray() << static_cast<int>(SnapshotRestoreAction::RestoreFile)
      << false;
  QTest::newRow("symlink_entry")
      << false << false << QStringLiteral("alias.txt") << QByteArray("base.txt") << false << true
      << true << QByteArray() << static_cast<int>(SnapshotRestoreAction::RestoreFile) << false;
  QTest::newRow("unborn_repo_untracked")
      << true << false << QStringLiteral("init.txt") << QByteArray("unborn\n") << false << false
      << true << QByteArray() << static_cast<int>(SnapshotRestoreAction::RestoreFile) << false;
}

void SnapshotTest::diffAndRestoreScenarios() {
  QFETCH(bool, unbornRepo);
  QFETCH(bool, commitTargetBeforeSnapshot);
  QFETCH(QString, relPath);
  QFETCH(QByteArray, snapshotContent);
  QFETCH(bool, executable);
  QFETCH(bool, symlink);
  QFETCH(bool, deleteOnDiskBeforeDiff);
  QFETCH(QByteArray, postSnapshotContent);
  QFETCH(int, expectedAction);
  QFETCH(bool, applyDelete);

  QTemporaryDir dir;
  const QString repo = initRepo(dir);
  QVERIFY(!repo.isEmpty());

  const QString baseFile = repo + QStringLiteral("/base.txt");
  if (!unbornRepo) {
    QVERIFY(writeFile(baseFile, "base\n"));
    QVERIFY(runGit(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
    QVERIFY(runGit(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));
  }

  const QString targetPath = repo + QLatin1Char('/') + relPath;
  if (expectedAction == static_cast<int>(SnapshotRestoreAction::RestoreFile)) {
    if (symlink) {
      QVERIFY(writeFile(baseFile, "base\n"));
      QVERIFY(QFile::link(QString::fromUtf8(snapshotContent), targetPath));
    } else {
      QVERIFY(writeFile(targetPath, snapshotContent));
      if (executable) {
        QVERIFY(QFile::setPermissions(
            targetPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                            QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther |
                            QFileDevice::ExeOther));
      }
    }
    if (commitTargetBeforeSnapshot) {
      QVERIFY(runGit(repo, {QStringLiteral("add"), relPath}));
      QVERIFY(runGit(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("add")}));
    }
  }

  const GitSnapshotInfo snap = GitSnapshot::create(repo, QStringLiteral("Checkpoint"));
  QVERIFY(snap.isValid());
  if (unbornRepo) {
    QVERIFY(snap.baseCommit.isEmpty());
  }

  if (deleteOnDiskBeforeDiff) {
    QVERIFY(QFile::remove(targetPath));
  } else {
    QVERIFY(writeFile(targetPath, postSnapshotContent));
  }

  const QList<SnapshotDiffItem> diffs = GitSnapshot::diffAgainstWorkingTree(repo, snap);
  const auto found = std::find_if(diffs.cbegin(), diffs.cend(), [&](const SnapshotDiffItem &item) {
    return item.filePath == relPath;
  });
  QVERIFY(found != diffs.cend());
  QCOMPARE(static_cast<int>(found->action), expectedAction);

  if (expectedAction == static_cast<int>(SnapshotRestoreAction::RestoreFile) || applyDelete) {
    const QList<SnapshotOutcome> outcomes = GitSnapshot::restore(repo, snap, {*found});
    QCOMPARE(outcomes.size(), 1);
    QVERIFY2(outcomes.first().ok, qPrintable(outcomes.first().error));
  }

  if (expectedAction == static_cast<int>(SnapshotRestoreAction::DeleteAdded)) {
    QCOMPARE(QFileInfo::exists(targetPath), !applyDelete);
    if (!applyDelete) {
      QCOMPARE(readFile(targetPath), postSnapshotContent);
    }
    return;
  }

  if (symlink) {
    QVERIFY(QFileInfo(targetPath).isSymLink());
    QCOMPARE(QFileInfo(targetPath).symLinkTarget(), QFileInfo(baseFile).absoluteFilePath());
  } else {
    QCOMPARE(readFile(targetPath), snapshotContent);
    if (executable) {
      QVERIFY(QFileInfo(targetPath).permission(QFile::ExeOwner));
    }
  }
}

void SnapshotTest::snapshotPreservesIndexIgnoresAndExcludesFromSearch() {
  QTemporaryDir dir;
  const QString repo = initRepo(dir);
  QVERIFY(!repo.isEmpty());

  QVERIFY(writeFile(repo + QStringLiteral("/.gitignore"), "*.log\n"));
  QVERIFY(writeFile(repo + QStringLiteral("/staged.txt"), "base\n"));
  QVERIFY(runGit(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGit(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("initial")}));

  QString headBefore;
  QVERIFY(runGit(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, &headBefore));

  QVERIFY(writeFile(repo + QStringLiteral("/staged.txt"), "staged_v2\n"));
  QVERIFY(runGit(repo, {QStringLiteral("add"), QStringLiteral("staged.txt")}));
  QVERIFY(writeFile(repo + QStringLiteral("/untracked.txt"), "untracked_v1\n"));
  QVERIFY(writeFile(repo + QStringLiteral("/scratch.log"), "ignored\n"));

  QString stagedBefore;
  QVERIFY(runGit(repo,
                 {QStringLiteral("diff"), QStringLiteral("--cached"), QStringLiteral("--name-status")},
                 &stagedBefore));

  QString error;
  const GitSnapshotInfo snap =
      GitSnapshot::create(repo, QStringLiteral("Before experiment"), false, &error);
  QVERIFY2(snap.isValid(), qPrintable(error));

  QString headAfter;
  QVERIFY(runGit(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, &headAfter));
  QCOMPARE(headAfter, headBefore);

  QString stagedAfter;
  QVERIFY(runGit(repo,
                 {QStringLiteral("diff"), QStringLiteral("--cached"), QStringLiteral("--name-status")},
                 &stagedAfter));
  QCOMPARE(stagedAfter, stagedBefore);
  QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/.git/index.lock")));

  QString treeList;
  QVERIFY(runGit(repo, {QStringLiteral("ls-tree"), QStringLiteral("-r"), QStringLiteral("--name-only"),
                        snap.commitHash},
                 &treeList));
  QVERIFY(treeList.contains(QStringLiteral("staged.txt")));
  QVERIFY(treeList.contains(QStringLiteral("untracked.txt")));
  QVERIFY(!treeList.contains(QStringLiteral("scratch.log")));

  const QList<GitItem> history = GitQuery::searchFiles(repo, QStringLiteral("**/*"));
  for (const GitItem &item : history) {
    QVERIFY(item.commitHash != snap.commitHash);
  }

  QVERIFY(GitSnapshot::remove(repo, snap));
  QVERIFY(GitSnapshot::list(repo).isEmpty());
}

void SnapshotTest::preRevertBackupRecoversDiscardedAndDeletedFiles() {
  QTemporaryDir dir;
  const QString repo = initRepo(dir);
  QVERIFY(!repo.isEmpty());

  QVERIFY(writeFile(repo + QStringLiteral("/main.cpp"), "int main() { return 0; }\n"));
  QVERIFY(runGit(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGit(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));

  QVERIFY(writeFile(repo + QStringLiteral("/main.cpp"), "int main() { return 42; }\n"));
  QVERIFY(writeFile(repo + QStringLiteral("/draft.txt"), "precious untracked work\n"));

  const GitSnapshotInfo preRevert =
      GitSnapshot::create(repo, QStringLiteral("Before revert"), true);
  QVERIFY(preRevert.isValid());

  const QList<GitItem> changes = GitQuery::workingTreeChanges(repo);
  const QList<RevertPlanItem> plan = GitRevert::plan(repo, changes);
  QCOMPARE(plan.size(), 2);
  for (const RevertOutcome &o : GitRevert::apply(repo, plan)) {
    QVERIFY2(o.ok, qPrintable(o.error));
  }

  QCOMPARE(readFile(repo + QStringLiteral("/main.cpp")), QByteArray("int main() { return 0; }\n"));
  QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/draft.txt")));

  const QList<SnapshotDiffItem> diffs = GitSnapshot::diffAgainstWorkingTree(repo, preRevert);
  QCOMPARE(diffs.size(), 2);
  for (const SnapshotOutcome &o : GitSnapshot::restore(repo, preRevert, diffs)) {
    QVERIFY2(o.ok, qPrintable(o.error));
  }

  QCOMPARE(readFile(repo + QStringLiteral("/main.cpp")), QByteArray("int main() { return 42; }\n"));
  QCOMPARE(readFile(repo + QStringLiteral("/draft.txt")), QByteArray("precious untracked work\n"));
}

void SnapshotTest::fileEditorSaveOverDiskSnapshotsExternalChanges() {
  QTemporaryDir dir;
  const QString repo = initRepo(dir);
  QVERIFY(!repo.isEmpty());

  const QString filePath = repo + QStringLiteral("/notes.md");
  QVERIFY(writeFile(filePath, "initial\n"));
  QVERIFY(runGit(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGit(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));

  FileEditorPane pane;
  QString openError;
  QVERIFY2(pane.openFile(filePath, &openError), qPrintable(openError));
  pane.editor()->setPlainText(QStringLiteral("my buffer edit\n"));

  QVERIFY(writeFile(filePath, "llm background edit\n"));
  QVERIFY(!pane.save());
  QVERIFY(pane.isExternalDiffVisible());

  QVERIFY(pane.saveOverDisk());
  QCOMPARE(readFile(filePath), QByteArray("my buffer edit\n"));

  const QList<GitSnapshotInfo> snapshots = GitSnapshot::list(repo);
  QCOMPARE(snapshots.size(), 1);
  QVERIFY(snapshots.first().label.contains(QStringLiteral("Before overwriting")));

  const QList<SnapshotDiffItem> diffs =
      GitSnapshot::diffAgainstWorkingTree(repo, snapshots.first());
  QCOMPARE(diffs.size(), 1);
  const QList<SnapshotOutcome> outcomes = GitSnapshot::restore(repo, snapshots.first(), diffs);
  QCOMPARE(outcomes.size(), 1);
  QVERIFY(outcomes.first().ok);
  QCOMPARE(readFile(filePath), QByteArray("llm background edit\n"));
}

void SnapshotTest::snapshotDialogDefaultsAndControls() {
  QTemporaryDir dir;
  const QString repo = initRepo(dir);
  QVERIFY(!repo.isEmpty());

  QVERIFY(writeFile(repo + QStringLiteral("/app.cpp"), "int v = 1;\n"));
  QVERIFY(runGit(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGit(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));

  QVERIFY(writeFile(repo + QStringLiteral("/app.cpp"), "int v = 2;\n"));
  const GitSnapshotInfo s1 = GitSnapshot::create(repo, QStringLiteral("Checkpoint A"));
  QVERIFY(s1.isValid());

  QVERIFY(writeFile(repo + QStringLiteral("/app.cpp"), "int v = 3;\n"));
  QVERIFY(writeFile(repo + QStringLiteral("/llm_file.txt"), "added later\n"));

  SnapshotDialog dialog(repo);
  dialog.show();

  auto *snapshotList = dialog.findChild<QTreeWidget *>(QStringLiteral("snapshotList"));
  auto *fileList = dialog.findChild<QTreeWidget *>(QStringLiteral("snapshotFileList"));
  auto *preview = dialog.findChild<QPlainTextEdit *>(QStringLiteral("snapshotPreview"));
  auto *labelEdit = dialog.findChild<QLineEdit *>(QStringLiteral("snapshotLabelEdit"));
  auto *createBtn = dialog.findChild<QPushButton *>(QStringLiteral("snapshotCreateBtn"));
  auto *deleteBtn = dialog.findChild<CommonUi::ConfirmButton *>(QStringLiteral("snapshotDeleteBtn"));
  auto *restoreBtn = dialog.findChild<QPushButton *>(QStringLiteral("snapshotRestoreBtn"));

  QVERIFY(snapshotList && fileList && preview && labelEdit && createBtn && deleteBtn && restoreBtn);
  QTRY_COMPARE(snapshotList->topLevelItemCount(), 1);
  QCOMPARE(fileList->topLevelItemCount(), 2);

  QTreeWidgetItem *appRow = nullptr;
  QTreeWidgetItem *llmRow = nullptr;
  for (int i = 0; i < fileList->topLevelItemCount(); ++i) {
    QTreeWidgetItem *row = fileList->topLevelItem(i);
    if (row->text(0) == QLatin1String("app.cpp")) appRow = row;
    if (row->text(0) == QLatin1String("llm_file.txt")) llmRow = row;
  }
  QVERIFY(appRow && llmRow);
  QCOMPARE(appRow->checkState(0), Qt::Checked);
  QCOMPARE(llmRow->checkState(0), Qt::Unchecked);

  fileList->setCurrentItem(appRow);
  QTRY_VERIFY(preview->toPlainText().contains(QStringLiteral("+int v = 2;")));

  labelEdit->setText(QStringLiteral("Checkpoint B"));
  QTest::mouseClick(createBtn, Qt::LeftButton);
  QTRY_COMPARE(snapshotList->topLevelItemCount(), 2);
  QTRY_COMPARE(dialog.selectedSnapshot().label, QStringLiteral("Checkpoint B"));

  QTest::mouseClick(deleteBtn, Qt::LeftButton);
  QVERIFY(deleteBtn->isConfirming());
  QTest::mouseClick(deleteBtn, Qt::LeftButton);
  QTRY_COMPARE(snapshotList->topLevelItemCount(), 1);
  QTRY_COMPARE(dialog.selectedSnapshot().refName, s1.refName);

  QSignalSpy acceptedSpy(&dialog, &QDialog::accepted);
  QTest::mouseClick(restoreBtn, Qt::LeftButton);
  QCOMPARE(acceptedSpy.count(), 1);
  const QList<SnapshotDiffItem> chosen = dialog.selectedChanges();
  QCOMPARE(chosen.size(), 1);
  QCOMPARE(chosen.first().filePath, QStringLiteral("app.cpp"));
}

void SnapshotTest::mainWindowHidesSnapshotRefsFromSearch() {
  QTemporaryDir dir;
  const QString repo = initRepo(dir);
  QVERIFY(!repo.isEmpty());

  QVERIFY(writeFile(repo + QStringLiteral("/README.md"), "hello\n"));
  QVERIFY(runGit(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGit(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("real commit")}));

  const GitSnapshotInfo snap = GitSnapshot::create(repo, QStringLiteral("Hidden snapshot ref"));
  QVERIFY(snap.isValid());

  MainWindow win(repo);
  QSignalSpy searchSpy(&win, &MainWindow::searchFinished);
  QVERIFY(searchSpy.wait(10000));

  QVERIFY(win.findChild<QPushButton *>(QStringLiteral("snapshotsBtn")) != nullptr);

  auto *listView = win.findChild<QListView *>(QStringLiteral("resultsListView"));
  QVERIFY(listView && listView->model());
  QCOMPARE(listView->model()->rowCount(), 1);
  const QString commitHash =
      listView->model()->index(0, 0).data(GitItemDelegate::CommitHashRole).toString();
  QVERIFY(commitHash != snap.commitHash);
}

QTEST_MAIN(SnapshotTest)
#include "snapshot_test.moc"
