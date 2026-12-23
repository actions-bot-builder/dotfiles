#include "mainwindow.h"
#include "note_git_changes.h"
#include <common-qt/tag_chip_editor.h>
#include <common-qt/theme.h>

#include <QDir>
#include <QtTest>
#include <common-qt/widgets.h>

namespace {

const QString NOTE_ONE = QStringLiteral("20240101010101");
const QString NOTE_TWO = QStringLiteral("20240202020202");

} // namespace

class GitWorkflowTest : public QObject {
  Q_OBJECT

private slots:
  void init();
  void cleanup();
  void editorUsesTheSharedCodeFontSize();
  void missingRepositoryPathDoesNotReadTheCurrentDirectory();
  void changedNoteIdsIgnoreUnrelatedFiles();
  void pullAddsAndUpdatesFolders();
  void pullFailureLeavesExistingNotesUnchanged();
  void pullReloadsCleanFocusedNote();
  void pullKeepsDirtyFocusedNoteWhenRequested();
  void pullDiscardsDirtyFocusedNoteWhenRequested();
  void tagsOnlySearchMatchesTagsAndExcludesBody();
  void emptyDraftIsNotCreatedUntilSavedWithContent();
  void saveSurvivesRemoteFailures();
  void commitFailureLeavesStagedNoteOnDisk();
  void rebaseConflictKeepsLocalAndRemoteCommits();
  void saveAllPersistsEveryModifiedNote();
  void cancelClosePreservesUnsavedNote();
  void switchingNotesKeepsPerNoteUndoHistory();
  void undoingNewNoteRemovesTheDraft();

private:
  bool runGit(const QString &repository, const QStringList &arguments,
              QString *output = nullptr) const;
  bool writeFile(const QString &path, const QByteArray &content) const;
  bool makeFailingHook(const QString &path) const;
  bool initializeRepositories();
  bool commitWriterFile(const QString &relativePath, const QByteArray &content,
                        const QString &message);
  QListWidgetItem *noteItem(const QString &id) const;
  void chooseMessageBoxButton(const QString &label);
  QByteArray localNote(const QString &id) const;
  QString heading() const;
  QString commitSubject() const;
  QString originFile(const QString &relativePath) const;
  void selectNote(const QString &id);
  void waitForPull();

  std::unique_ptr<QTemporaryDir> m_temporaryDirectory;
  QString m_origin;
  QString m_notes;
  QString m_writer;
  QString m_seed;
  MainWindow *m_window = nullptr;
  QListWidget *m_list = nullptr;
  QPlainTextEdit *m_editor = nullptr;
  QLineEdit *m_search = nullptr;
  CommonUi::TagChipEditor *m_tagsEditor = nullptr;
  QCheckBox *m_tagsOnly = nullptr;
  QLabel *m_heading = nullptr;
  QLabel *m_status = nullptr;
  QPushButton *m_pull = nullptr;
  QPushButton *m_save = nullptr;
  QByteArray m_previousRepository;
};

void GitWorkflowTest::init() {
  m_temporaryDirectory = std::make_unique<QTemporaryDir>();
  QVERIFY(m_temporaryDirectory->isValid());
  const QString root = m_temporaryDirectory->path();
  m_origin = root + "/origin.git";
  m_seed = root + "/seed";
  m_notes = root + "/notes";
  m_writer = root + "/writer";
  QVERIFY2(initializeRepositories(),
           "failed to create isolated Git repositories");

  m_previousRepository = qgetenv("ZETTELKASTEN_DIR");
  qputenv("ZETTELKASTEN_DIR", m_notes.toUtf8());
  qputenv("ZETTELKASTEN_DISABLE_STARTUP_PULL", "1");
  m_window = new MainWindow();
  m_window->show();

  m_list = m_window->findChild<QListWidget *>("noteList");
  m_editor = m_window->findChild<QPlainTextEdit *>("noteEditor");
  m_search = m_window->findChild<QLineEdit *>("searchInput");
  m_tagsEditor = m_window->findChild<CommonUi::TagChipEditor *>("tagsInput");
  m_tagsOnly = m_window->findChild<QCheckBox *>("tagsOnlyCheckBox");
  m_heading = m_window->findChild<QLabel *>("heading");
  m_status = m_window->findChild<QLabel *>("status");
  m_pull = m_window->findChild<QPushButton *>("pullButton");
  m_save = m_window->findChild<QPushButton *>("saveButton");
  QVERIFY(m_list && m_editor && m_search && m_tagsEditor && m_tagsOnly &&
          m_heading && m_status && m_pull && m_save);
}

void GitWorkflowTest::cleanup() {
  delete m_window;
  m_window = nullptr;
  if (m_previousRepository.isNull()) {
    qunsetenv("ZETTELKASTEN_DIR");
  } else {
    qputenv("ZETTELKASTEN_DIR", m_previousRepository);
  }
  qunsetenv("ZETTELKASTEN_DISABLE_STARTUP_PULL");
  m_temporaryDirectory.reset();
}

void GitWorkflowTest::editorUsesTheSharedCodeFontSize() {
  // The editor text and its placeholder both take their size from the document
  // default font, which must match the code font used by the other apps.
  QCOMPARE(m_editor->document()->defaultFont().pixelSize(),
           CommonUi::kCodeFontPixelSize);

  auto *gutter =
      m_editor->findChild<QWidget *>(QStringLiteral("lineNumberArea"));
  QVERIFY(gutter);
  QVERIFY(gutter->isVisible());
  QVERIFY(gutter->width() > 0);
  QCOMPARE(gutter->x() + gutter->width(), m_editor->viewport()->x());
}

void GitWorkflowTest::missingRepositoryPathDoesNotReadTheCurrentDirectory() {
  QTemporaryDir workingDirectory;
  QVERIFY(workingDirectory.isValid());
  const QString accidentalNote =
      workingDirectory.path() + "/20240101010101/README.md";
  QVERIFY(writeFile(accidentalNote, "# Must not be loaded\n"));

  const bool hadRepository = qEnvironmentVariableIsSet("ZETTELKASTEN_DIR");
  const QByteArray previousRepository = qgetenv("ZETTELKASTEN_DIR");
  struct RestoreEnvironment {
    bool wasSet;
    QByteArray value;
    ~RestoreEnvironment() {
      if (wasSet) {
        qputenv("ZETTELKASTEN_DIR", value);
      } else {
        qunsetenv("ZETTELKASTEN_DIR");
      }
    }
  } restoreEnvironment{hadRepository, previousRepository};
  qunsetenv("ZETTELKASTEN_DIR");

  const QString originalDirectory = QDir::currentPath();
  struct RestoreDirectory {
    QString path;
    ~RestoreDirectory() { QDir::setCurrent(path); }
  } restoreDirectory{originalDirectory};
  QVERIFY(QDir::setCurrent(workingDirectory.path()));

  MainWindow unconfigured;
  auto *noteList = unconfigured.findChild<QListWidget *>("noteList");
  auto *status = unconfigured.findChild<QLabel *>("status");
  auto *pull = unconfigured.findChild<QPushButton *>("pullButton");
  auto *save = unconfigured.findChild<QPushButton *>("saveButton");
  QVERIFY(noteList && status && pull && save);
  QCOMPARE(noteList->count(), 1); // Only the empty draft, never the CWD note.
  QVERIFY(status->text().contains("ZETTELKASTEN_DIR"));
  QVERIFY(!pull->isEnabled());
  QVERIFY(!save->isEnabled());
}

void GitWorkflowTest::changedNoteIdsIgnoreUnrelatedFiles() {
  const CommonUi::GitRepository repository(m_notes);
  const QString before = repository.headRevision();
  QVERIFY(!before.isEmpty());

  QVERIFY(writeFile(m_notes + "/20250303030303/README.md", "# Added note\n"));
  QVERIFY(writeFile(m_notes + "/notes.txt", "not a note\n"));
  QVERIFY(
      runGit(m_notes, {"add", "--", "20250303030303/README.md", "notes.txt"}));
  QVERIFY(
      runGit(m_notes, {"commit", "-m", "test: add note and unrelated file"}));

  const QString after = repository.headRevision();
  QVERIFY(!after.isEmpty());
  QVERIFY(before != after);

  QStringList changedIds;
  QString error;
  QVERIFY2(Zettelkasten::changedNoteIdsBetween(repository, before, after,
                                               &changedIds, &error),
           qPrintable(error));
  QCOMPARE(changedIds, QStringList({QStringLiteral("20250303030303")}));
}

bool GitWorkflowTest::runGit(const QString &repository,
                             const QStringList &arguments,
                             QString *output) const {
  QStringList gitArguments;
  if (!repository.isEmpty()) {
    gitArguments << "-C" << repository;
  }
  gitArguments.append(arguments);

  QProcess process;
  process.start("git", gitArguments);
  if (!process.waitForStarted(5000) || !process.waitForFinished(15000)) {
    process.kill();
    process.waitForFinished();
    return false;
  }
  if (output) {
    *output = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
  }
  return process.exitStatus() == QProcess::NormalExit &&
         process.exitCode() == 0;
}

bool GitWorkflowTest::writeFile(const QString &path,
                                const QByteArray &content) const {
  if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
    return false;
  }
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
         file.write(content) == content.size();
}

bool GitWorkflowTest::makeFailingHook(const QString &path) const {
  return writeFile(path, "#!/bin/sh\nexit 1\n") &&
         QFile::setPermissions(path, QFileDevice::ReadOwner |
                                         QFileDevice::WriteOwner |
                                         QFileDevice::ExeOwner);
}

bool GitWorkflowTest::initializeRepositories() {
  if (!runGit({}, {"init", "--bare", "--initial-branch=main", m_origin}) ||
      !runGit({}, {"init", "--initial-branch=main", m_seed}) ||
      // The seed's first commit needs an identity; a CI container has no
      // ~/.gitconfig, so relying on the user's global config is not portable.
      !runGit(m_seed, {"config", "user.name", "Zettelkasten Test"}) ||
      !runGit(m_seed,
              {"config", "user.email", "zettelkasten-test@example.invalid"}) ||
      !writeFile(m_seed + "/" + NOTE_ONE + "/README.md",
                 "# Original note\n\nOriginal body.\n") ||
      !writeFile(m_seed + "/" + NOTE_TWO + "/README.md",
                 "# Second note\n\nSecond body.\n") ||
      !runGit(m_seed, {"add", "."}) ||
      !runGit(m_seed, {"commit", "-m", "test: seed notes"}) ||
      !runGit(m_seed, {"remote", "add", "origin", m_origin}) ||
      !runGit(m_seed, {"push", "-u", "origin", "main"}) ||
      !runGit({}, {"clone", m_origin, m_notes}) ||
      !runGit({}, {"clone", m_origin, m_writer})) {
    return false;
  }

  for (const QString &repository : {m_notes, m_writer}) {
    if (!runGit(repository, {"config", "user.name", "Zettelkasten Test"}) ||
        !runGit(repository, {"config", "user.email",
                             "zettelkasten-test@example.invalid"})) {
      return false;
    }
  }
  return true;
}

bool GitWorkflowTest::commitWriterFile(const QString &relativePath,
                                       const QByteArray &content,
                                       const QString &message) {
  return writeFile(m_writer + "/" + relativePath, content) &&
         runGit(m_writer, {"add", "--", relativePath}) &&
         runGit(m_writer, {"commit", "-m", message}) &&
         runGit(m_writer, {"push", "origin", "main"});
}

QListWidgetItem *GitWorkflowTest::noteItem(const QString &id) const {
  const auto items = m_list->findItems(id, Qt::MatchExactly);
  return items.isEmpty() ? nullptr : items.constFirst();
}

void GitWorkflowTest::selectNote(const QString &id) {
  m_list->setCurrentItem(noteItem(id));
}

void GitWorkflowTest::waitForPull() {
  // pullNotes() runs git on a worker; the button is disabled until the
  // completion callback has applied the changes.
  QTRY_VERIFY_WITH_TIMEOUT(m_pull->isEnabled(), 15000);
}

void GitWorkflowTest::chooseMessageBoxButton(const QString &label) {
  // Pulls run asynchronously now, so the prompt can appear several event-loop
  // turns after the click. Poll for it instead of assuming it is already up.
  auto *timer = new QTimer(qApp);
  timer->setInterval(10);
  QObject::connect(timer, &QTimer::timeout, qApp, [timer, label]() {
    auto *messageBox =
        qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    if (!messageBox) {
      return;
    }
    for (QAbstractButton *button : messageBox->buttons()) {
      if (button->text() == label) {
        timer->stop();
        timer->deleteLater();
        button->click();
        return;
      }
    }
  });
  timer->start();
}

QByteArray GitWorkflowTest::localNote(const QString &id) const {
  QFile file(m_notes + "/" + id + "/README.md");
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return file.readAll();
}

QString GitWorkflowTest::heading() const { return m_heading->text(); }

QString GitWorkflowTest::commitSubject() const {
  QString subject;
  runGit(m_notes, {"log", "-1", "--format=%s"}, &subject);
  return subject;
}

QString GitWorkflowTest::originFile(const QString &relativePath) const {
  QString output;
  if (!runGit({}, {"--git-dir=" + m_origin, "show", "main:" + relativePath},
              &output)) {
    return {};
  }
  return output;
}

void GitWorkflowTest::pullAddsAndUpdatesFolders() {
  QVERIFY(commitWriterFile(NOTE_ONE + "/README.md",
                           "# Updated\n\nRemote edit.\n",
                           "test: update existing note"));
  QVERIFY(commitWriterFile("20250303030303/README.md", "# New remote note\n",
                           "test: add note"));

  m_pull->click();
  waitForPull();

  QVERIFY(noteItem(NOTE_ONE));
  QVERIFY(noteItem("20250303030303"));
  selectNote(NOTE_ONE);
  QCOMPARE(m_editor->toPlainText(), QString("# Updated\n\nRemote edit."));
}

void GitWorkflowTest::pullFailureLeavesExistingNotesUnchanged() {
  selectNote(NOTE_ONE);
  m_editor->setPlainText("Unsaved edit survives pull failure");

  QVERIFY(runGit(m_notes, {"remote", "set-url", "origin",
                           m_temporaryDirectory->path() + "/missing.git"}));
  m_pull->click();
  waitForPull();

  QCOMPARE(m_editor->toPlainText(), "Unsaved edit survives pull failure");
  QCOMPARE(localNote(NOTE_ONE),
           QByteArray("# Original note\n\nOriginal body.\n"));
  QVERIFY(m_status->text().startsWith("Pull failed:"));
}

void GitWorkflowTest::pullReloadsCleanFocusedNote() {
  selectNote(NOTE_ONE);
  QCOMPARE(m_editor->toPlainText(),
           QString("# Original note\n\nOriginal body."));

  QVERIFY(commitWriterFile(NOTE_ONE + "/README.md",
                           "# Remote version\n\nMerged body.\n",
                           "test: modify focused note"));
  m_pull->click();
  waitForPull();

  QCOMPARE(m_editor->toPlainText(),
           QString("# Remote version\n\nMerged body."));
}

void GitWorkflowTest::pullKeepsDirtyFocusedNoteWhenRequested() {
  selectNote(NOTE_ONE);
  m_editor->setPlainText("My local unsaved version");
  QVERIFY(commitWriterFile(NOTE_ONE + "/README.md", "# Remote version\n",
                           "test: remote conflict"));

  chooseMessageBoxButton("Keep my edits");
  m_pull->click();
  waitForPull();

  QCOMPARE(m_editor->toPlainText(), QString("My local unsaved version"));
  QCOMPARE(originFile(NOTE_ONE + "/README.md"), QString("# Remote version"));
}

void GitWorkflowTest::pullDiscardsDirtyFocusedNoteWhenRequested() {
  selectNote(NOTE_ONE);
  m_editor->setPlainText("Throw this local edit away");
  QVERIFY(commitWriterFile(NOTE_ONE + "/README.md",
                           "# Merged version\n\nFrom remote.\n",
                           "test: remote update"));

  chooseMessageBoxButton("Discard edits and reload");
  m_pull->click();
  waitForPull();

  QCOMPARE(m_editor->toPlainText(),
           QString("# Merged version\n\nFrom remote."));
}

void GitWorkflowTest::tagsOnlySearchMatchesTagsAndExcludesBody() {
  QVERIFY(
      commitWriterFile(NOTE_ONE + "/README.md",
                       "# Tagged note\n\nbodyneedle\n\n    #regressiontag\n",
                       "test: add tag-search fixture"));
  m_pull->click();
  waitForPull();

  m_search->setText("regressiontag");
  m_window->activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(m_window));
  m_search->setFocus();
  QTest::keyClick(m_search, Qt::Key_1, Qt::ControlModifier);
  QVERIFY(m_tagsOnly->isChecked());
  QVERIFY(!noteItem(NOTE_ONE)->isHidden());
  QVERIFY(noteItem(NOTE_TWO)->isHidden());

  m_search->setText("bodyneedle");
  QVERIFY(noteItem(NOTE_ONE)->isHidden());

  QTest::keyClick(m_search, Qt::Key_1, Qt::ControlModifier);
  QVERIFY(!m_tagsOnly->isChecked());
  QVERIFY(!noteItem(NOTE_ONE)->isHidden());
}

void GitWorkflowTest::emptyDraftIsNotCreatedUntilSavedWithContent() {
  const QStringList foldersBefore =
      QDir(m_notes).entryList({"[0-9]*"}, QDir::Dirs | QDir::NoDotAndDotDot);

  m_save->click();
  QCOMPARE(QDir(m_notes)
               .entryList({"[0-9]*"}, QDir::Dirs | QDir::NoDotAndDotDot)
               .size(),
           foldersBefore.size());

  m_editor->setPlainText("# Saved draft\n\nContent.");
  m_tagsEditor->setTags({"cpp", "safety"});
  QSignalSpy saveWatcher(m_window, &MainWindow::saveFinished);
  m_save->click();

  const QString createdId = heading();
  const QByteArray saved = localNote(createdId);
  QVERIFY(saved.contains("    #cpp #safety"));

  // The commit/push half runs on a worker; wait for it to settle before asking
  // git about the working tree.
  QTRY_COMPARE(saveWatcher.count(), 1);
  QString status;
  QVERIFY(runGit(m_notes, {"status", "--porcelain"}, &status));
  QVERIFY2(status.isEmpty(), qPrintable(status));
  QCOMPARE(originFile(createdId + "/README.md"),
           QString::fromUtf8(saved).trimmed());
}

void GitWorkflowTest::switchingNotesKeepsPerNoteUndoHistory() {
  selectNote(NOTE_ONE);
  QCOMPARE(m_editor->toPlainText(),
           QStringLiteral("# Original note\n\nOriginal body."));

  m_editor->moveCursor(QTextCursor::End);
  m_editor->insertPlainText("\n\nEdited in note one.");
  QVERIFY(m_editor->document()->isUndoAvailable());

  // Switching notes must not throw that history away: each note keeps its own
  // document, and undo inside note one only undoes note one.
  selectNote(NOTE_TWO);
  QVERIFY(!m_editor->toPlainText().contains("Edited in note one."));

  selectNote(NOTE_ONE);
  QVERIFY(m_editor->toPlainText().contains("Edited in note one."));
  QVERIFY(m_editor->document()->isUndoAvailable());

  m_editor->undo();
  QCOMPARE(m_editor->toPlainText(),
           QStringLiteral("# Original note\n\nOriginal body."));
}

void GitWorkflowTest::undoingNewNoteRemovesTheDraft() {
  selectNote(NOTE_ONE);
  const int notesBefore = m_list->count();

  auto *newButton = m_window->findChild<QPushButton *>("newButton");
  QVERIFY(newButton);
  newButton->click();

  QCOMPARE(m_list->count(), notesBefore + 1);
  QVERIFY(m_window->noteHistory()->canUndo());
  QVERIFY(heading() != NOTE_ONE);

  // With the list focused, Ctrl+Z belongs to the note lifecycle history; the
  // editor's own document history only owns the key while the editor has focus.
  QVERIFY(QTest::qWaitForWindowActive(m_window));
  m_list->setFocus();
  QTRY_VERIFY(qApp->focusWidget() == m_list);
  QTest::keyClick(m_list, Qt::Key_Z, Qt::ControlModifier);

  QTRY_COMPARE(heading(), NOTE_ONE);
  QCOMPARE(m_list->count(), notesBefore);
  QVERIFY(!m_window->noteHistory()->canUndo());

  // Undo puts focus back in the editor, so the list has to be focused again
  // before the note-level redo shortcut applies.
  QVERIFY(QTest::qWaitForWindowActive(m_window));
  m_list->setFocus();
  QTRY_VERIFY(qApp->focusWidget() == m_list);

  // Redo brings the same draft back.
  QTest::keyClick(m_list, Qt::Key_Y, Qt::ControlModifier);
  QTRY_COMPARE(m_list->count(), notesBefore + 1);
}

void GitWorkflowTest::saveSurvivesRemoteFailures() {
  // The remote can reject the push (a pre-receive hook) or be unreachable
  // altogether; either way the note and its commit stay local.
  for (const bool rejectPush : {true, false}) {
    if (rejectPush) {
      QVERIFY(makeFailingHook(m_origin + "/hooks/pre-receive"));
    } else {
      QVERIFY(runGit(m_notes, {"remote", "set-url", "origin",
                               m_temporaryDirectory->path() + "/missing.git"}));
    }

    const QString content =
        rejectPush ? QStringLiteral("Local content survives rejected push")
                   : QStringLiteral("Keep this note without a remote");
    m_editor->setPlainText(content);
    QSignalSpy saveWatcher(m_window, &MainWindow::saveFinished);
    m_save->click();

    const QString createdId = heading();
    QVERIFY(localNote(createdId).contains(content.toUtf8()));
    QTRY_COMPARE(saveWatcher.count(), 1);
    QCOMPARE(commitSubject(), QString("zettelkasten: save notes"));
    if (rejectPush) {
      QVERIFY(originFile(createdId + "/README.md").isEmpty());
    }
  }
}

void GitWorkflowTest::commitFailureLeavesStagedNoteOnDisk() {
  QVERIFY(makeFailingHook(m_notes + "/.git/hooks/pre-commit"));
  m_editor->setPlainText("Local content survives failed commit");

  QSignalSpy saveWatcher(m_window, &MainWindow::saveFinished);
  m_save->click();

  const QString createdId = heading();
  QVERIFY(
      localNote(createdId).contains("Local content survives failed commit"));

  QTRY_COMPARE(saveWatcher.count(), 1);
  QString staged;
  QVERIFY(runGit(m_notes, {"diff", "--cached", "--name-only"}, &staged));
  QVERIFY(staged.contains(createdId + "/README.md"));
}

void GitWorkflowTest::rebaseConflictKeepsLocalAndRemoteCommits() {
  QVERIFY(writeFile(m_notes + "/" + NOTE_ONE + "/README.md",
                    "# Local committed version\n"));
  QVERIFY(runGit(m_notes, {"add", NOTE_ONE + "/README.md"}));
  QVERIFY(runGit(m_notes, {"commit", "-m", "test: local conflicting commit"}));
  QVERIFY(commitWriterFile(NOTE_ONE + "/README.md",
                           "# Remote conflicting version\n",
                           "test: remote conflicting commit"));

  m_pull->click();
  waitForPull();

  const QByteArray conflict = localNote(NOTE_ONE);
  QVERIFY(conflict.contains("<<<<<<<"));
  QVERIFY(conflict.contains("Local committed version"));
  QVERIFY(conflict.contains("Remote conflicting version"));
  QVERIFY(runGit(m_notes, {"rev-parse", "ORIG_HEAD"}));
}

void GitWorkflowTest::saveAllPersistsEveryModifiedNote() {
  selectNote(NOTE_ONE);
  m_editor->setPlainText("Edited first note");
  selectNote(NOTE_TWO);
  m_editor->setPlainText("Edited second note");

  chooseMessageBoxButton("Save All");
  QSignalSpy saveWatcher(m_window, &MainWindow::saveFinished);
  // The window stays open until the background push settles, then closes
  // itself.
  m_window->close();
  QTRY_COMPARE(saveWatcher.count(), 1);
  QTRY_VERIFY(!m_window->isVisible());

  QCOMPARE(originFile(NOTE_ONE + "/README.md"), QString("Edited first note"));
  QCOMPARE(originFile(NOTE_TWO + "/README.md"), QString("Edited second note"));

  QString status;
  QVERIFY(runGit(m_notes, {"status", "--porcelain"}, &status));
  QVERIFY2(status.isEmpty(), qPrintable(status));
}

void GitWorkflowTest::cancelClosePreservesUnsavedNote() {
  selectNote(NOTE_ONE);
  m_editor->setPlainText("Unsaved edit survives cancel");

  chooseMessageBoxButton("Cancel");
  QVERIFY(!m_window->close());

  QCOMPARE(m_editor->toPlainText(), QString("Unsaved edit survives cancel"));
  QCOMPARE(originFile(NOTE_ONE + "/README.md"),
           QString("# Original note\n\nOriginal body."));

  QSignalSpy saveWatcher(m_window, &MainWindow::saveFinished);
  m_save->click();
  QTRY_COMPARE(saveWatcher.count(), 1);
  QCOMPARE(originFile(NOTE_ONE + "/README.md"),
           QString("Unsaved edit survives cancel"));
}

QTEST_MAIN(GitWorkflowTest)
#include "git_workflow_test.moc"
