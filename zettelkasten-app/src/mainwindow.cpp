#include "mainwindow.h"
#include "note_git_changes.h"

#include <common-qt/code.h>
#include <common-qt/core.h>
#include <common-qt/ui.h>
#include <dotfiles-qt/update_notice.h>

#include <QDir>
#include <QFileInfo>
#include <QPlainTextDocumentLayout>
#include <utility>
#include <common-qt/widgets.h>

namespace {

QString repositoryConfigurationMessage() {
  return QStringLiteral(
      "Set ZETTELKASTEN_DIR in CommonUI Apps Installer to load and save notes");
}

} // namespace

/// The note editor uses the shared code font size (theme-editable) for both its
/// widget font and the document default font, or the placeholder and the text
/// render at two different sizes.
static QStringList tagsFromLine(const QString &line) {
  QStringList tags;
  static const QRegularExpression tagPattern(R"(#([^\s#]+))");
  auto match = tagPattern.globalMatch(line);
  while (match.hasNext()) {
    tags.append(match.next().captured(1));
  }
  return tags;
}

static Note parseNote(const QString &id, const QString &content) {
  QStringList lines = content.split('\n');
  while (!lines.isEmpty() && lines.constLast().trimmed().isEmpty()) {
    lines.removeLast();
  }

  QStringList tags;
  if (!lines.isEmpty() && lines.constLast().startsWith("    #")) {
    tags = tagsFromLine(lines.takeLast());
    while (!lines.isEmpty() && lines.constLast().trimmed().isEmpty()) {
      lines.removeLast();
    }
  }

  return Note{id, lines.join('\n'), tags};
}

/// "New note" as an undoable lifecycle change. It never touches Git: the draft
/// exists only in this window until it is saved.
class NewNoteCommand : public QUndoCommand {
public:
  NewNoteCommand(MainWindow *window, QString previousId, QString draftId)
      : QUndoCommand(QStringLiteral("New note")), m_window(window),
        m_previousId(std::move(previousId)), m_draftId(std::move(draftId)) {}

  void undo() override {
    if (m_window) {
      m_window->closeDraft(m_previousId, m_draftId);
    }
  }
  void redo() override {
    if (m_window) {
      m_window->openDraft(m_previousId, m_draftId);
    }
  }

private:
  QPointer<MainWindow> m_window;
  QString m_previousId;
  QString m_draftId;
};

MainWindow::MainWindow(QWidget *parent) : QWidget(parent) {
  const QString repositoryPath =
      qEnvironmentVariable("ZETTELKASTEN_DIR").trimmed();
  if (QFileInfo(repositoryPath).isAbsolute()) {
    m_repositoryPath = QDir::cleanPath(repositoryPath);
  }

  setupUi();

  if (QScreen *screen = QGuiApplication::screenAt(QCursor::pos())) {
    const QRect available = screen->availableGeometry();
    move(available.center() - rect().center());
  }

  m_undoController = new CommonUi::UndoController(this);
  m_noteStack = new QUndoStack(this);
  m_undoController->registerStack(QStringLiteral("notes"), m_noteStack);
  // Ctrl+Z follows the focus: the editor undoes its own document, any other
  // widget undoes note lifecycle changes.
  addAction(m_undoController->undoAction());
  addAction(m_undoController->redoAction());
  m_currentId = createTimestampId();
  m_draftIds.insert(m_currentId);
  refreshNotes();
  QTimer::singleShot(0, this, [this]() {
    m_editor->setFocus();
    m_editor->moveCursor(QTextCursor::End);
  });
  if (!qEnvironmentVariableIsSet("ZETTELKASTEN_DISABLE_STARTUP_PULL")) {
    QTimer::singleShot(100, this, &MainWindow::pullNotes);
  }

  m_updateNotice =
      new DotfilesQt::UpdateNotice(QStringLiteral("zettelkasten"), this);
  // The checkout directory is not named after the app.
  m_updateNotice->setUpdateTarget(QStringLiteral("zettelkasten-app"));
  QTimer::singleShot(0, m_updateNotice, [notice = m_updateNotice]() {
    notice->checkForUpdates();
  });
}

void MainWindow::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  if (m_updateNotice && m_updateNotice->isVisible()) {
    m_updateNotice->anchorToHost();
  }
}

void MainWindow::activateExisting() {
  CommonUi::SingleInstance::activateWindow(this);
  m_editor->setFocus();
}

QString MainWindow::notePath(const QString &id) const {
  if (m_repositoryPath.isEmpty()) {
    return {};
  }
  return m_repositoryPath + "/" + id + "/README.md";
}

void MainWindow::refreshNotes() {
  m_notes.clear();
  if (m_repositoryPath.isEmpty()) {
    rebuildList();
    showNote(noteForId(m_currentId));
    pruneDocuments();
    m_status->setText(repositoryConfigurationMessage());
    return;
  }
  const QDir repository(m_repositoryPath);
  static const QRegularExpression timestampPattern(R"(^\d{14}$)");
  const QStringList directories = repository.entryList(
      QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);

  for (const QString &id : directories) {
    if (!timestampPattern.match(id).hasMatch()) {
      continue;
    }
    QFile file(notePath(id));
    if (!file.open(QIODevice::ReadOnly)) {
      continue;
    }
    m_notes.append(parseNote(id, QString::fromUtf8(file.readAll())));
  }

  rebuildList();
  for (int row = 0; row < m_noteList->count(); ++row) {
    if (m_noteList->item(row)->data(Qt::UserRole).toString() == m_currentId) {
      const QSignalBlocker blocker(m_noteList);
      m_noteList->setCurrentRow(row);
      break;
    }
  }
  showNote(noteForId(m_currentId));
  pruneDocuments();
  m_status->setText(QString("%1 notes").arg(m_notes.size()));
}

void MainWindow::filterNotes() {
  const QString query = m_search->text().trimmed().toCaseFolded();
  const bool tagsOnly = m_tagsOnly->isChecked();
  for (int row = 0; row < m_noteList->count(); ++row) {
    QListWidgetItem *item = m_noteList->item(row);
    const Note note = noteForId(item->data(Qt::UserRole).toString());
    QStringList foldedTags;
    for (const QString &tag : note.tags) {
      foldedTags.append(tag.toCaseFolded());
    }
    const QString tagText = foldedTags.join(' ');
    const QString bodyText = note.body.toCaseFolded();
    const bool matches = query.isEmpty() || tagText.contains(query) ||
                         (!tagsOnly && bodyText.contains(query));
    item->setHidden(!matches);
  }
}

QString MainWindow::createTimestampId() const {
  QDateTime timestamp = QDateTime::currentDateTime();
  QString id = timestamp.toString("yyyyMMddhhmmss");
  while ((!m_repositoryPath.isEmpty() &&
          (QFileInfo::exists(notePath(id)) ||
           QDir(m_repositoryPath + "/" + id).exists())) ||
         m_draftIds.contains(id)) {
    timestamp = timestamp.addSecs(1);
    id = timestamp.toString("yyyyMMddhhmmss");
  }
  return id;
}

Note MainWindow::noteForId(const QString &id) const {
  if (m_workingNotes.contains(id)) {
    return m_workingNotes.value(id);
  }
  for (const Note &note : std::as_const(m_notes)) {
    if (note.id == id) {
      return note;
    }
  }
  return Note{id, {}, {}};
}

Note MainWindow::currentEditorNote() const {
  QStringList tags;
  const QStringList editorTags = m_tags->tags();
  static const QRegularExpression whitespacePattern(R"(\s+)");
  for (const QString &rawTag : std::as_const(editorTags)) {
    QString tag = rawTag;
    tag = tag.trimmed();
    while (tag.startsWith('#')) {
      tag.remove(0, 1);
    }
    // The note format keeps one whitespace-free token per tag.
    tag.replace(whitespacePattern, "-");
    if (!tag.isEmpty()) {
      tags.append(tag);
    }
  }
  return Note{m_currentId, m_editor->toPlainText(), tags};
}

void MainWindow::captureCurrentNote() {
  if (m_currentId.isEmpty()) {
    return;
  }
  const Note edited = currentEditorNote();
  const Note *original = nullptr;
  for (const Note &note : std::as_const(m_notes)) {
    if (note.id == m_currentId) {
      original = &note;
      break;
    }
  }
  const bool changed =
      original ? edited.body != original->body || edited.tags != original->tags
               : !edited.body.trimmed().isEmpty();
  if (changed) {
    m_workingNotes.insert(m_currentId, edited);
  } else {
    m_workingNotes.remove(m_currentId);
  }
  updateModifiedIndicator(m_currentId);
}

void MainWindow::rebuildList() {
  const QSignalBlocker blocker(m_noteList);
  QStringList ids;
  for (const Note &note : std::as_const(m_notes)) {
    ids.append(note.id);
  }
  for (const QString &id : std::as_const(m_draftIds)) {
    if (!ids.contains(id)) {
      ids.append(id);
    }
  }
  for (auto it = m_workingNotes.cbegin(); it != m_workingNotes.cend(); ++it) {
    const QString &id = it.key();
    if (!ids.contains(id)) {
      ids.append(id);
    }
  }
  std::sort(ids.begin(), ids.end(), std::greater<QString>());

  m_noteList->clear();
  for (const QString &id : ids) {
    auto *item = new QListWidgetItem(id, m_noteList);
    item->setData(Qt::UserRole, id);
    if (m_workingNotes.contains(id)) {
      item->setIcon(style()->standardIcon(QStyle::SP_DialogSaveButton));
      item->setToolTip("Unsaved changes");
    }
  }
  filterNotes();
}

void MainWindow::updateModifiedIndicator(const QString &id) {
  // Two layers can be dirty: the note body (the document's own history) and the
  // note lifecycle (a draft that has not been saved). The list icon has to
  // reflect either.
  QTextDocument *document = m_documents.value(id);
  const bool documentDirty = document && document->isModified();
  for (int row = 0; row < m_noteList->count(); ++row) {
    QListWidgetItem *item = m_noteList->item(row);
    if (item->data(Qt::UserRole).toString() != id) {
      continue;
    }
    const bool modified = m_workingNotes.contains(id) || documentDirty;
    item->setIcon(modified ? style()->standardIcon(QStyle::SP_DialogSaveButton)
                           : QIcon());
    item->setToolTip(modified ? "Unsaved changes" : QString());
    return;
  }
}

void MainWindow::selectCurrentNote() {
  QListWidgetItem *item = m_noteList->currentItem();
  if (!item) {
    return;
  }
  const QString selectedId = item->data(Qt::UserRole).toString();
  if (selectedId == m_currentId) {
    return;
  }
  captureCurrentNote();
  loadNote(selectedId);
}

void MainWindow::closeEvent(QCloseEvent *event) {
  captureCurrentNote();
  QStringList changedIds = m_workingNotes.keys();
  std::sort(changedIds.begin(), changedIds.end(), std::greater<QString>());
  if (changedIds.isEmpty()) {
    event->accept();
    return;
  }

  QMessageBox prompt(this);
  prompt.setWindowTitle("Unsaved Zettelkasten notes");
  prompt.setText("Save changes to these folders?\n\n" + changedIds.join('\n'));
  prompt.setIcon(QMessageBox::Warning);
  QPushButton *saveAll = prompt.addButton("Save All", QMessageBox::AcceptRole);
  prompt.addButton("Discard", QMessageBox::DestructiveRole);
  QPushButton *cancel = prompt.addButton(QMessageBox::Cancel);
  prompt.setDefaultButton(saveAll);
  prompt.exec();

  if (prompt.clickedButton() == saveAll) {
    if (!savePendingNotes(changedIds)) {
      event->ignore();
      return;
    }
    if (m_saveInFlight) {
      // Prevent terminating the git worker mid-push; finishSave() will close
      // when done.
      m_closeAfterSave = true;
      event->ignore();
      return;
    }
    event->accept();
  } else if (prompt.clickedButton() == cancel) {
    event->ignore();
  } else {
    m_workingNotes.clear();
    event->accept();
  }
}

void MainWindow::loadNote(const QString &id) { showNote(noteForId(id)); }

QTextDocument *MainWindow::documentForId(const QString &id) {
  if (auto it = m_documents.constFind(id); it != m_documents.constEnd()) {
    return it.value();
  }
  auto *document = new QTextDocument(this);
  // QPlainTextEdit only accepts documents laid out by QPlainTextDocumentLayout;
  // a default QTextDocument is laid out for QTextEdit.
  document->setDocumentLayout(new QPlainTextDocumentLayout(document));
  // The document is highlighted and laid out before it reaches the editor, so
  // its default font -- not the editor's widget font -- is what the note text
  // renders with.
  CommonUi::applyCodeFont(document);
  document->setPlainText(noteForId(id).body);
  document->setModified(false);
  m_documents.insert(id, document);

  new CommonUi::SyntaxHighlighter(document, QStringLiteral("Markdown"));
  return document;
}

void MainWindow::applyDocumentToEditor(const QString &id) {
  QTextDocument *document = documentForId(id);
  if (m_editor->document() != document) {
    // Each document carries its own undo/redo history, so attaching the note's
    // document is what makes switching notes non-destructive for undo.
    m_editor->setDocument(document);
  }
  QTextCursor cursor(document);
  cursor.movePosition(QTextCursor::End);
  m_editor->setTextCursor(cursor);
}

void MainWindow::replaceDocumentContent(QTextDocument *document,
                                        const QString &body) {
  if (!document) {
    return;
  }
  const bool wasLoading = m_loadingNote;
  m_loadingNote = true;
  QTextCursor cursor(document);
  cursor.beginEditBlock();
  cursor.select(QTextCursor::Document);
  cursor.insertText(body);
  cursor.endEditBlock();
  // The content changed underneath the user (pull, reload): the previous text's
  // history no longer applies to it.
  document->clearUndoRedoStacks();
  document->setModified(false);
  m_loadingNote = wasLoading;
}

void MainWindow::removeDocument(const QString &id) {
  QTextDocument *document = m_documents.take(id);
  if (!document) {
    return;
  }
  if (m_editor && m_editor->document() == document) {
    // Still attached to the editor; it is parented to the window, so let the
    // window's teardown own it rather than deleting a live document.
    return;
  }
  delete document;
}

void MainWindow::pruneDocuments() {
  const QStringList ids = m_documents.keys();
  for (const QString &id : ids) {
    if (id == m_currentId || m_draftIds.contains(id) ||
        m_workingNotes.contains(id)) {
      continue;
    }
    const bool exists =
        std::any_of(m_notes.cbegin(), m_notes.cend(),
                    [&id](const Note &note) { return note.id == id; });
    if (!exists) {
      removeDocument(id);
    }
  }
}

void MainWindow::selectRowForId(const QString &id) {
  const QSignalBlocker blocker(m_noteList);
  for (int row = 0; row < m_noteList->count(); ++row) {
    if (m_noteList->item(row)->data(Qt::UserRole).toString() == id) {
      m_noteList->setCurrentRow(row);
      return;
    }
  }
}

void MainWindow::showNote(const Note &note) {
  m_loadingNote = true;
  m_currentId = note.id;
  m_noteHeading->setText(note.id);

  QTextDocument *document = documentForId(note.id);
  if (document->toPlainText() != note.body) {
    replaceDocumentContent(document, note.body);
  }
  applyDocumentToEditor(note.id);
  m_tags->setTags(note.tags);
  m_loadingNote = false;
}

void MainWindow::createNote() { startDraft(); }

void MainWindow::startDraft() {
  captureCurrentNote();
  const QString previousId = m_currentId;
  if (m_draftIds.contains(previousId) && !m_workingNotes.contains(previousId)) {
    m_draftIds.remove(previousId);
  }
  const QString draftId = createTimestampId();
  m_noteStack->push(new NewNoteCommand(this, previousId, draftId));
}

void MainWindow::openDraft(const QString &, const QString &draftId) {
  captureCurrentNote();
  m_currentId = draftId;
  m_draftIds.insert(draftId);
  m_workingNotes.remove(draftId);
  rebuildList();
  selectRowForId(draftId);

  m_loadingNote = true;
  m_noteHeading->setText(draftId);
  replaceDocumentContent(documentForId(draftId), QString());
  applyDocumentToEditor(draftId);
  m_tags->setTags({});
  m_loadingNote = false;

  m_editor->setFocus();
  m_status->setText("New note");
}

void MainWindow::closeDraft(const QString &previousId, const QString &draftId) {
  // Undoing the creation of a note discards its draft content.
  m_draftIds.remove(draftId);
  m_workingNotes.remove(draftId);
  m_currentId.clear();

  bool hasPrevious = !previousId.isEmpty();
  if (hasPrevious) {
    hasPrevious = m_draftIds.contains(previousId) ||
                  m_workingNotes.contains(previousId) ||
                  std::any_of(m_notes.cbegin(), m_notes.cend(),
                              [&previousId](const Note &note) {
                                return note.id == previousId;
                              });
  }

  if (hasPrevious) {
    m_currentId = previousId;
    rebuildList();
    selectRowForId(previousId);
    loadNote(previousId);
  } else {
    // Nothing to go back to: leave an empty draft that is not itself a
    // history entry (pushing one here would wipe the redo branch).
    m_currentId = createTimestampId();
    m_draftIds.insert(m_currentId);
    rebuildList();
    selectRowForId(m_currentId);
    m_loadingNote = true;
    m_noteHeading->setText(m_currentId);
    replaceDocumentContent(documentForId(m_currentId), QString());
    applyDocumentToEditor(m_currentId);
    m_tags->setTags({});
    m_loadingNote = false;
  }

  removeDocument(draftId);
  m_editor->setFocus();
  m_status->setText("New note undone");
}

namespace {

/// The pull/merge half of a save, free of window state so it can run on the
/// background thread that performs the git synchronization.
bool pullRemoteChangesAt(const QString &repositoryPath, QStringList *changedIds,
                         QString *error) {
  const CommonUi::GitRepository repository(repositoryPath);

  QString revisionError;
  const QString before = repository.headRevision(&revisionError);
  if (before.isEmpty()) {
    if (error) {
      *error = revisionError.isEmpty()
                   ? QStringLiteral("repository has no commits yet")
                   : revisionError;
    }
    return false;
  }

  const CommonUi::GitResult pull = repository.pullRebase();
  if (!pull.succeeded()) {
    if (error) {
      *error = pull.error;
    }
    return false;
  }

  const QString after = repository.headRevision(&revisionError);
  if (after.isEmpty()) {
    if (error) {
      *error = std::move(revisionError);
    }
    return false;
  }
  if (before == after) {
    return true;
  }

  if (!Zettelkasten::changedNoteIdsBetween(repository, before, after,
                                           changedIds, error)) {
    return false;
  }
  return true;
}

} // namespace

bool MainWindow::pullRemoteChanges(QStringList *changedIds,
                                   QString *error) const {
  return pullRemoteChangesAt(m_repositoryPath, changedIds, error);
}

namespace {

struct PullOutcome {
  bool ok = false;
  QString error;
  QStringList changedIds;
};

PullOutcome pullRepository(const QString &repositoryPath) {
  PullOutcome outcome;
  const CommonUi::GitRepository repository(repositoryPath);

  QString error;
  const QString before = repository.headRevision(&error);
  if (before.isEmpty()) {
    outcome.error = error.isEmpty()
                        ? QStringLiteral("repository has no commits yet")
                        : std::move(error);
    return outcome;
  }

  const CommonUi::GitResult pull = repository.pullRebase();
  if (!pull.succeeded()) {
    outcome.error = pull.error;
    return outcome;
  }

  const QString after = repository.headRevision(&error);
  if (after.isEmpty()) {
    outcome.error = std::move(error);
    return outcome;
  }
  if (before != after) {
    if (!Zettelkasten::changedNoteIdsBetween(repository, before, after,
                                             &outcome.changedIds, &error)) {
      outcome.error = std::move(error);
      return outcome;
    }
  }

  outcome.ok = true;
  return outcome;
}

} // namespace

void MainWindow::pullNotes() {
  if (m_repositoryPath.isEmpty()) {
    m_status->setText(repositoryConfigurationMessage());
    return;
  }
  if (m_pullInFlight) {
    return;
  }
  m_pullInFlight = true;
  if (m_pullButton) {
    m_pullButton->setEnabled(false);
  }
  m_status->setText("Pulling changes...");

  const QString repositoryPath = m_repositoryPath;
  CommonUi::AsyncTask<PullOutcome>::run(
      this,
      [repositoryPath](const auto &) { return pullRepository(repositoryPath); },
      [this](const PullOutcome &outcome) {
        if (!outcome.ok) {
          const QString message = "Pull failed: " + outcome.error;
          m_status->setText(message);
          notifyGitFailure(message);
        } else if (outcome.changedIds.isEmpty()) {
          m_status->setText("Already up to date");
        } else {
          applyPulledChanges(outcome.changedIds);
          m_status->setText(QString("Pulled updates to %1 folder(s)")
                                .arg(outcome.changedIds.size()));
        }
        // Re-enable last: applyPulledChanges() can open a modal prompt, and a
        // caller waiting on the button must not proceed until it is closed.
        m_pullInFlight = false;
        if (m_pullButton) {
          m_pullButton->setEnabled(true);
        }
      },
      [this](const QString &error) {
        m_pullInFlight = false;
        if (m_pullButton) {
          m_pullButton->setEnabled(true);
        }
        const QString message = "Pull failed: " + error;
        m_status->setText(message);
        notifyGitFailure(message);
      });
}

void MainWindow::applyPulledChanges(const QStringList &changedIds) {
  captureCurrentNote();
  const bool focusedChanged = changedIds.contains(m_currentId);
  const bool focusedHasEdits =
      focusedChanged && m_workingNotes.contains(m_currentId);

  for (const QString &id : changedIds) {
    QFile file(notePath(id));
    m_notes.erase(
        std::remove_if(m_notes.begin(), m_notes.end(),
                       [&id](const Note &note) { return note.id == id; }),
        m_notes.end());
    if (file.open(QIODevice::ReadOnly)) {
      m_notes.append(parseNote(id, QString::fromUtf8(file.readAll())));
      m_draftIds.remove(id);
    }
  }
  std::sort(
      m_notes.begin(), m_notes.end(),
      [](const Note &left, const Note &right) { return left.id > right.id; });
  rebuildList();
  for (int row = 0; row < m_noteList->count(); ++row) {
    if (m_noteList->item(row)->data(Qt::UserRole).toString() == m_currentId) {
      const QSignalBlocker blocker(m_noteList);
      m_noteList->setCurrentRow(row);
      break;
    }
  }

  if (!focusedChanged) {
    return;
  }
  if (focusedHasEdits) {
    QMessageBox prompt(this);
    prompt.setWindowTitle("Remote note changed");
    prompt.setText(QString("Folder %1 was changed by the pull, and this note "
                           "has unsaved edits.")
                       .arg(m_currentId));
    prompt.setInformativeText("Discard your edits and reload the merged note?");
    QPushButton *reloadMerged =
        prompt.addButton("Discard edits and reload", QMessageBox::AcceptRole);
    QPushButton *keepEdits =
        prompt.addButton("Keep my edits", QMessageBox::RejectRole);
    prompt.setDefaultButton(keepEdits);
    prompt.exec();
    if (prompt.clickedButton() == reloadMerged) {
      m_workingNotes.remove(m_currentId);
      if (std::any_of(
              m_notes.cbegin(), m_notes.cend(),
              [this](const Note &note) { return note.id == m_currentId; })) {
        loadNote(m_currentId);
      } else {
        m_currentId.clear();
        startDraft();
      }
      rebuildList();
    }
    return;
  }

  if (std::any_of(m_notes.cbegin(), m_notes.cend(), [this](const Note &note) {
        return note.id == m_currentId;
      })) {
    loadNote(m_currentId);
  } else {
    m_currentId.clear();
    startDraft();
  }
}

void MainWindow::notifyGitFailure(const QString &message) const {
  CommonUi::Notification::sendNotification(
      QStringLiteral("Zettelkasten save problem"), message,
      QStringLiteral("dialog-error"));
}

void MainWindow::saveNote() {
  captureCurrentNote();
  savePendingNotes({m_currentId});
}

bool MainWindow::savePendingNotes(const QStringList &ids) {
  captureCurrentNote();
  if (m_repositoryPath.isEmpty()) {
    m_status->setText(repositoryConfigurationMessage());
    return false;
  }
  QStringList failures;
  bool localWriteFailed = false;
  QString gitError;
  QStringList changedIds;
  if (!pullRemoteChanges(&changedIds, &gitError)) {
    failures.append("Pull failed: " + gitError);
  } else if (!changedIds.isEmpty()) {
    applyPulledChanges(changedIds);
  }

  QStringList writtenIds;
  QStringList relativePaths;
  for (QString id : ids) {
    if (!m_workingNotes.contains(id)) {
      continue;
    }
    Note note = m_workingNotes.value(id);
    if (note.body.trimmed().isEmpty()) {
      m_status->setText(
          "A note needs non-empty Markdown content before it can be saved");
      return false;
    }

    if (m_draftIds.contains(id) &&
        (QFileInfo::exists(notePath(id)) ||
         QDir(m_repositoryPath + "/" + id).exists())) {
      const QString replacementId = createTimestampId();
      m_workingNotes.remove(id);
      m_draftIds.remove(id);
      note.id = replacementId;
      m_workingNotes.insert(replacementId, note);
      m_draftIds.insert(replacementId);
      if (m_currentId == id) {
        m_currentId = replacementId;
        m_noteHeading->setText(replacementId);
      }
      id = replacementId;
    }

    QString markdown = note.body;
    while (markdown.endsWith('\n')) {
      markdown.chop(1);
    }
    if (!note.tags.isEmpty()) {
      markdown += "\n\n    #" + note.tags.join(" #");
    }
    markdown += '\n';

    const QString folderPath = m_repositoryPath + "/" + id;
    if (!QDir().mkpath(folderPath)) {
      failures.append("Could not create note directory: " + folderPath);
      localWriteFailed = true;
      continue;
    }
    QFile file(notePath(id));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        file.write(markdown.toUtf8()) != markdown.toUtf8().size()) {
      failures.append("Could not write " + notePath(id));
      localWriteFailed = true;
      continue;
    }
    writtenIds.append(id);
    relativePaths.append(id + "/README.md");
  }

  if (relativePaths.isEmpty()) {
    m_status->setText(failures.isEmpty() ? "No changes to save"
                                         : failures.join('\n'));
    if (!failures.isEmpty()) {
      notifyGitFailure(failures.join('\n'));
    }
    return failures.isEmpty();
  }

  for (const QString &id : writtenIds) {
    m_workingNotes.remove(id);
    m_draftIds.remove(id);
    if (QTextDocument *document = m_documents.value(id)) {
      document->setModified(false);
    }
  }
  refreshNotes();

  m_status->setText(QString("Saving %1 note(s)...").arg(writtenIds.size()));
  syncSavedNotes(relativePaths);
  return !localWriteFailed;
}

void MainWindow::syncSavedNotes(const QStringList &relativePaths) {
  if (m_saveInFlight) {
    // git would fail on its index lock; queue these paths for the running sync.
    m_pendingSyncPaths.append(relativePaths);
    return;
  }
  m_saveInFlight = true;

  const int writtenCount = static_cast<int>(relativePaths.size());
  const QString repositoryPath = m_repositoryPath;
  QPointer<MainWindow> self(this);
  CommonUi::AsyncTask<SyncOutcome>::run(
      this,
      [repositoryPath, relativePaths](const auto &) {
        SyncOutcome outcome;
        CommonUi::GitRepository repository(repositoryPath);

        QStringList changedIds;
        QString gitError;
        if (!pullRemoteChangesAt(repositoryPath, &changedIds, &gitError)) {
          outcome.failures.append("Pull failed: " + gitError);
        } else {
          outcome.changedIds = changedIds;
        }

        const CommonUi::GitResult addResult = repository.add(relativePaths);
        if (!addResult.succeeded()) {
          outcome.failures.append("git add failed: " + addResult.error);
        } else {
          const CommonUi::GitResult commitResult = repository.commit(
              relativePaths, QStringLiteral("zettelkasten: save notes"));
          if (!commitResult.succeeded() &&
              !commitResult.error.contains("nothing to commit",
                                           Qt::CaseInsensitive)) {
            outcome.failures.append("Commit failed: " + commitResult.error);
          }
        }

        const CommonUi::GitResult pushResult = repository.push();
        if (!pushResult.succeeded()) {
          const QString firstPushError = pushResult.error;
          QStringList retryChangedIds;
          if (pullRemoteChangesAt(repositoryPath, &retryChangedIds,
                                  &gitError)) {
            outcome.changedIds.append(retryChangedIds);
            const CommonUi::GitResult retriedPush = repository.push();
            if (!retriedPush.succeeded()) {
              outcome.failures.append("Push failed after rebasing: " +
                                      retriedPush.error);
            }
          } else {
            outcome.failures.append("Push failed: " + firstPushError);
            outcome.failures.append("Automatic rebase failed: " + gitError);
          }
        }
        return outcome;
      },
      [self, writtenCount](const SyncOutcome &outcome) {
        if (!self) {
          return;
        }
        self->finishSave(writtenCount, outcome);
      },
      [self](const QString &error) {
        if (!self) {
          return;
        }
        SyncOutcome outcome;
        outcome.failures.append(error);
        self->finishSave(0, outcome);
      });
}

void MainWindow::finishSave(int writtenCount, const SyncOutcome &outcome) {
  if (!outcome.changedIds.isEmpty()) {
    applyPulledChanges(outcome.changedIds);
  }

  QStringList pending = m_pendingSyncPaths;
  m_pendingSyncPaths.clear();
  m_saveInFlight = false;

  m_status->setText(outcome.failures.isEmpty()
                        ? QString("Saved %1 note(s)").arg(writtenCount)
                        : "Saved locally; synchronization needs attention");
  if (!outcome.failures.isEmpty()) {
    notifyGitFailure(outcome.failures.join('\n'));
  }

  emit saveFinished();

  if (!pending.isEmpty()) {
    syncSavedNotes(pending);
    return;
  }

  if (m_closeAfterSave) {
    m_closeAfterSave = false;
    // Working notes are empty now, so the close is accepted without prompting.
    close();
  }
}
