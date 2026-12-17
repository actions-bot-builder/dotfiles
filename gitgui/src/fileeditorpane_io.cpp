#include "fileeditorpane.h"

#include "fileeditorpane_internal.h"

#include "gitquery.h"
#include "gitsnapshot.h"
#include "recovery_drafts.h"
#include <common-qt/ui.h>
#include <common-qt/code.h>
#include <common-qt/file_backup.h>
#include <common-qt/widgets.h>
#include <QTime>
#include <QVector>
#include <sys/stat.h>
#include <unistd.h>

using namespace gitgui_editor;

namespace {

bool isWritablePath(const QFileInfo &path) {
  constexpr QFileDevice::Permissions writePermissions =
      QFileDevice::WriteOwner | QFileDevice::WriteGroup | QFileDevice::WriteOther;
  return path.isWritable() && path.permissions().testAnyFlags(writePermissions);
}

} // namespace

// Reading, saving, reverting and watching the file on disk.

bool FileEditorPane::openFile(const QString &filePath, QString *errorMessage) {
  const QFileInfo requested(filePath);
  if (filePath.isEmpty() || !requested.exists() || !requested.isFile()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("%1 does not exist or is not a file.").arg(filePath);
    }
    return false;
  }

  // Opening another file would drop the buffer, and with it every edit the user
  // has not saved yet (or, for a file deleted on disk, the last copy of it).
  // Refuse instead: the caller decides (MainWindow keeps that buffer on screen,
  // closing asks first, revert() is the way to reload the same file).
  if ((isDirty() || isDeletedOnDisk()) && !m_path.isEmpty()) {
    if (errorMessage) {
      *errorMessage =
          QStringLiteral("%1 has unsaved changes or was deleted on disk. Save or revert it "
                         "before opening another file.")
              .arg(QFileInfo(m_path).fileName());
    }
    return false;
  }

  // Everything is read and decoded before the pane's state changes, so a file
  // that cannot be edited leaves the previous buffer (and its history) intact.
  QByteArray bytes;
  QFile file(requested.absoluteFilePath());
  if (!file.open(QIODevice::ReadOnly)) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not read %1: %2").arg(filePath, file.errorString());
    }
    return false;
  }
  constexpr qint64 kMaxEditableBytes = 64LL * 1024 * 1024;
  if (file.size() > kMaxEditableBytes) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("%1 is %2 MiB; files above %3 MiB are previewed instead of "
                                     "opened in the editor.")
                          .arg(filePath)
                          .arg(file.size() / (1024 * 1024))
                          .arg(kMaxEditableBytes / (1024 * 1024));
    }
    return false;
  }
  bytes = file.readAll();
  file.close();

  CommonUi::TextFileCodec codec;
  QString decodeError;
  if (!CommonUi::TextFileCodec::decode(bytes, &codec, &decodeError)) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("%1 cannot be edited: %2.").arg(filePath, decodeError);
    }
    return false;
  }

  // QPlainTextEdit turns U+2028 and U+2029 into line breaks on load and writes
  // them back as '\n', so such a file cannot be represented by this editor.
  // Checked before any member is touched: a refused file must leave the buffer,
  // its history and its watches exactly as they were.
  if (codec.text().contains(QChar(0x2028)) || codec.text().contains(QChar(0x2029))) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("%1 cannot be edited: it contains line or paragraph separator "
                                     "characters that the editor cannot preserve.")
                          .arg(filePath);
    }
    return false;
  }

  const QString absolutePath = requested.absoluteFilePath();
  const QString canonical = requested.canonicalFilePath();
  const QString targetPath = canonical.isEmpty() ? absolutePath : canonical;

  const QStringList watched = m_watcher.files() + m_watcher.directories();
  if (!watched.isEmpty()) {
    m_watcher.removePaths(watched);
  }
  m_externalDebounce.stop();
  m_dirtyCheck.stop();

  m_path = absolutePath;
  m_targetPath = targetPath;
  m_deletedOnDisk = false;
  m_historicalContent = false;
  m_externalDiffDismissed = false;
  m_history.clear();
  refreshHistoryUi();

  if (!applyDiskContent(bytes, false, errorMessage)) {
    m_editor->setEnabled(false);
    m_overwriteButton->setEnabled(false);
    return false;
  }

  recordHistory(QStringLiteral("Opened"));
  m_overwriteButton->setEnabled(true);
  watchFile();

  // A read-only file can still be read and copied, but letting the user type
  // edits that can never be written would be a trap.
  const QFileInfo targetInfo(targetPath);
  const bool writable = targetInfo.exists() ? isWritablePath(targetInfo)
                                            : isWritablePath(QFileInfo(targetInfo.absolutePath()));
  m_editor->setReadOnly(!writable);
  if (!writable) {
    emit statusMessage(QStringLiteral("%1 is read-only; the editor is read-only too.")
                           .arg(QFileInfo(absolutePath).fileName()));
  }
  offerRecoveryDraft(writable);
  return true;
}

bool FileEditorPane::openHistoricalContent(const QString &filePath, const QString &text,
                                          QString *errorMessage) {
  const QFileInfo requested(filePath);
  if (filePath.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("The historical file path is empty.");
    }
    return false;
  }
  if ((isDirty() || isDeletedOnDisk()) && !m_path.isEmpty()) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Save or revert %1 before opening another file.")
                          .arg(QFileInfo(m_path).fileName());
    }
    return false;
  }
  if (text.toUtf8().size() > 64LL * 1024 * 1024 || text.contains(QChar(0x2028)) ||
      text.contains(QChar(0x2029))) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("This historical version cannot be represented safely in the editor.");
    }
    return false;
  }

  QByteArray diskBytes;
  CommonUi::TextFileCodec codec;
  const QString absolutePath = requested.absoluteFilePath();
  const QString canonical = requested.canonicalFilePath();
  const QString targetPath = canonical.isEmpty() ? absolutePath : canonical;
  if (QFileInfo::exists(absolutePath)) {
    QFile diskFile(absolutePath);
    if (!diskFile.open(QIODevice::ReadOnly)) {
      if (errorMessage) {
        *errorMessage = QStringLiteral("Could not read %1: %2")
                            .arg(filePath, diskFile.errorString());
      }
      return false;
    }
    diskBytes = diskFile.readAll();
    CommonUi::TextFileCodec diskCodec;
    if (CommonUi::TextFileCodec::decode(diskBytes, &diskCodec)) {
      codec = diskCodec;
    }
  }

  const QStringList watched = m_watcher.files() + m_watcher.directories();
  if (!watched.isEmpty()) {
    m_watcher.removePaths(watched);
  }
  m_externalDebounce.stop();
  m_dirtyCheck.stop();

  m_path = absolutePath;
  m_targetPath = targetPath;
  m_diskBytes = diskBytes;
  m_codec = codec;
  m_externalBytes.clear();
  m_deletedOnDisk = false;
  m_historicalContent = true;
  m_externalDiffDismissed = false;
  m_history.clear();
  refreshHistoryUi();
  hideExternalDiff();

  m_loading = true;
  m_savedText = text;
  m_editor->setPlainText(text);
  m_editor->document()->clearUndoRedoStacks();
  m_editor->document()->setModified(false);
  m_loading = false;
  if (m_highlighter) {
    m_highlighter->setDefinitionForFile(m_path, text);
  }
  m_editor->setEnabled(true);
  m_dirty = false;
  updateDirtyDot();
  notifyUnsavedState();
  recordHistory(QStringLiteral("Opened historical version"));
  m_overwriteButton->setEnabled(true);

  const QFileInfo targetInfo(targetPath);
  const bool writable = targetInfo.exists() ? isWritablePath(targetInfo)
                                            : isWritablePath(QFileInfo(targetInfo.absolutePath()));
  m_editor->setReadOnly(!writable);
  if (!writable) {
    emit statusMessage(QStringLiteral("%1 is read-only; the editor is read-only too.")
                           .arg(QFileInfo(absolutePath).fileName()));
  }
  watchFile();
  offerRecoveryDraft(writable);
  return true;
}

bool FileEditorPane::readDiskBytes(QByteArray *bytes, QString *errorMessage) const {
  QFile file(m_path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("Could not read %1: %2").arg(m_path, file.errorString());
    }
    return false;
  }
  *bytes = file.readAll();
  return true;
}

bool FileEditorPane::loadFromDisk(bool keepCaret, QString *errorMessage) {
  QByteArray bytes;
  if (!readDiskBytes(&bytes, errorMessage)) {
    return false;
  }
  QString decodeError;
  if (!applyDiskContent(bytes, keepCaret, &decodeError)) {
    if (errorMessage) {
      *errorMessage = decodeError.isEmpty()
                          ? QStringLiteral("%1 is a binary file and cannot be edited.").arg(m_path)
                          : QStringLiteral("%1 cannot be edited: %2.").arg(m_path, decodeError);
    }
    return false;
  }
  return true;
}

bool FileEditorPane::applyDiskContent(const QByteArray &bytes, bool keepCaret,
                                      QString *errorMessage) {
  CommonUi::TextFileCodec codec;
  QString decodeError;
  if (!CommonUi::TextFileCodec::decode(bytes, &codec, &decodeError)) {
    if (errorMessage) {
      *errorMessage = decodeError;
    }
    return false;
  }

  // QPlainTextEdit turns U+2028 and U+2029 into line breaks on load and writes
  // them back as '\n', so such a file cannot be represented by this editor.
  // Refuse it instead of silently rewriting those characters on the first save.
  if (codec.text().contains(QChar(0x2028)) || codec.text().contains(QChar(0x2029))) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("it contains line or paragraph separator characters that the "
                                     "editor cannot preserve");
    }
    return false;
  }

  m_externalDebounce.stop();
  m_dirtyCheck.stop();
  m_diskBytes = bytes;
  m_codec = codec;
  m_deletedOnDisk = false;
  m_historicalContent = false;

  const int caret = m_editor->textCursor().position();
  const int scroll = m_editor->verticalScrollBar()->value();

  // The baseline is the LF-normalised text the editor itself holds, so undoing
  // back to the loaded text clears the dirty flag.
  const QString loadedText = codec.text();
  m_loading = true;
  m_savedText = loadedText;
  m_editor->setPlainText(loadedText);
  if (m_highlighter) {
    // The editor is a real file: pick the language from its name first, so a
    // .py buffer is Python even before it looks like Python.
    m_highlighter->setDefinitionForFile(m_path, loadedText);
  }
  // The loaded file is the baseline: undo must not walk back into an empty
  // document, only through the edits made in this session.
  m_editor->document()->clearUndoRedoStacks();
  m_editor->document()->setModified(false);
  m_loading = false;

  if (keepCaret) {
    QTextCursor cursor = m_editor->textCursor();
    cursor.setPosition(qMin(caret, qMax(0, m_editor->document()->characterCount() - 1)));
    m_editor->setTextCursor(cursor);
    m_editor->verticalScrollBar()->setValue(scroll);
  }

  m_externalBytes.clear();
  m_externalDiffDismissed = false;
  hideExternalDiff();
  m_editor->setEnabled(true);
  setDirty(false);
  return true;
}

void FileEditorPane::watchFile() {
  const QStringList watched = m_watcher.files() + m_watcher.directories();
  if (!watched.isEmpty()) {
    m_watcher.removePaths(watched);
  }
  if (m_path.isEmpty()) {
    return;
  }

  QStringList paths{m_path};
  if (m_targetPath != m_path) {
    paths.append(m_targetPath);
  }
  // Many editors save by writing a sibling and renaming it over the file, which
  // drops the file watch; the directory reports that. Both directories are
  // watched because a symlink's target can live somewhere else than the link.
  for (const QString &directory :
       {QFileInfo(m_path).absolutePath(), QFileInfo(m_targetPath).absolutePath()}) {
    if (QFileInfo::exists(directory) && !paths.contains(directory)) {
      paths.append(directory);
    }
  }
  for (const QString &path : paths) {
    if (QFileInfo::exists(path)) {
      m_watcher.addPath(path);
    }
  }
}

void FileEditorPane::onExternalChange() {
  if (m_path.isEmpty()) {
    return;
  }

  QByteArray bytes;
  QString error;
  if (!readDiskBytes(&bytes, &error)) {
    if (!QFileInfo::exists(m_path)) {
      // Gone from disk: the buffer is now the only copy, so it counts as
      // unsaved work (closing asks) and Ctrl+S offers to recreate the file.
      m_deletedOnDisk = true;
      updateDirtyDot();
      notifyUnsavedState();
      emit statusMessage(
          QStringLiteral("%1 was deleted on disk. The buffer is the only copy; Ctrl+S recreates "
                         "the file.")
              .arg(QFileInfo(m_path).fileName()));
    } else {
      emit statusMessage(
          QStringLiteral("File changed on disk and cannot be read back: %1").arg(error));
    }
    watchFile();
    return;
  }
  if (m_deletedOnDisk) {
    m_deletedOnDisk = false;
    updateDirtyDot();
    notifyUnsavedState();
    emit statusMessage(QStringLiteral("%1 is back on disk.").arg(QFileInfo(m_path).fileName()));
  }
  if (bytes == m_diskBytes) {
    // A rewrite with the same bytes (an editor saving without changes, or our
    // own save) is not worth reloading for, and it ends any external divergence.
    m_externalBytes.clear();
    hideExternalDiff();
    watchFile();
    return;
  }

  if (m_historicalContent) {
    // Keep the selected revision in the buffer. A newer working-tree version
    // is shown as an external diff so a save cannot silently replace it.
    showExternalDiff(bytes, false);
    emit statusMessage(
        QStringLiteral("The working-tree file changed while a historical version was open. "
                       "Review the diff before saving."));
    watchFile();
    return;
  }

  if (m_dirty) {
    showExternalDiff(bytes, false);
    emit statusMessage(
        QStringLiteral("%1 changed on disk; unsaved changes were kept. Review the diff before "
                       "saving.")
            .arg(QFileInfo(m_path).fileName()));
    watchFile();
    return;
  }

  QString decodeError;
  if (!applyDiskContent(bytes, true, &decodeError)) {
    emit statusMessage(QStringLiteral("%1 changed on disk and can no longer be edited: %2.")
                           .arg(QFileInfo(m_path).fileName(), decodeError));
    watchFile();
    return;
  }
  recordHistory(QStringLiteral("Reloaded (external)"));
  watchFile();
  emit statusMessage(
      QStringLiteral("Reloaded %1 after an external change.").arg(QFileInfo(m_path).fileName()));
}

QByteArray FileEditorPane::editorBytes() const {
  // Written back in the file's own shape: original encoding, byte order mark
  // and each line's own ending. A non-UTF-8 file is therefore saved without a
  // single byte of its untouched text changing.
  return m_codec.encode(editorText());
}

QString FileEditorPane::syntaxDefinitionName() const {
  return m_highlighter ? m_highlighter->definition().name() : QString();
}

bool FileEditorPane::save() {
  return saveToDisk(false);
}

bool FileEditorPane::saveOverDisk() {
  return saveToDisk(true);
}

bool FileEditorPane::writeFileBytes(const QByteArray &bytes, const QByteArray &previousBytes,
                                    QString *errorMessage) {
  // Write through an existing symlink, but recreate a deleted link at its
  // original path rather than writing to its former target.
  const bool linkExists = QFileInfo(m_path).isSymLink();
  const QString target = linkExists && !m_targetPath.isEmpty() ? m_targetPath : m_path;
  const QFileInfo targetInfo(target);
  const QByteArray encodedTarget = QFile::encodeName(target);

  struct stat info{};
  const bool haveInfo = ::stat(encodedTarget.constData(), &info) == 0;
  const bool hardLinked = haveInfo && S_ISREG(info.st_mode) && info.st_nlink > 1;

  // A temporary file in the same directory renamed into place is crash-safe: a
  // failed or killed write leaves the old file exactly as it was, instead of a
  // truncated one. Hardlinked files are the exception, because the rename would
  // split the links.
  if (!hardLinked) {
    QSaveFile file(target);
    if (file.open(QIODevice::WriteOnly)) {
      if (targetInfo.exists()) {
        file.setPermissions(targetInfo.permissions());
      }
      if (file.write(bytes) == bytes.size() && file.commit()) {
        return true;
      }
      if (errorMessage) {
        *errorMessage =
            file.errorString().isEmpty() ? QStringLiteral("the write failed") : file.errorString();
      }
      // The temporary file holds the failed attempt; the original is untouched.
      // Falling back to the truncating path here would turn a full disk into an
      // empty file, so this branch only continues when there was no temporary
      // file to begin with (an unwritable directory), which the in-place write
      // can still handle for a writable file.
      file.cancelWriting();
      return false;
    }
    if (isWritablePath(QFileInfo(targetInfo.absolutePath()))) {
      // The directory accepts files, so the failure was the temporary file or
      // its write itself: truncating the original now could only make it worse.
      if (errorMessage) {
        *errorMessage = file.errorString().isEmpty() ? QStringLiteral("the write failed")
                                                     : file.errorString();
      }
      return false;
    }
  }

  // In place, for hardlinked files and for a file whose directory cannot hold
  // the temporary file (a writable file in a read-only directory). A copy of
  // the previous contents is taken first, because truncating is the only way to
  // keep the inode.
  if (targetInfo.exists() && !isWritablePath(targetInfo)) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("%1 is read-only").arg(target);
    }
    return false;
  }
  if (targetInfo.exists()) {
    CommonUi::FileBackup::backup(target, QStringLiteral("gitgui"));
  }

  QFile file(target);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (errorMessage) {
      *errorMessage = file.errorString();
    }
    return false;
  }
  const bool written = file.write(bytes) == bytes.size() && file.flush();
  if (written) {
    // flush() only pushes userspace buffers; fsync() is what makes the bytes
    // survive a crash between this write and the next one.
    ::fsync(file.handle());
  }
  const QString writeError = file.errorString();
  file.close();
  if (written) {
    return true;
  }

  // The truncate already happened, so a failed write (a full disk, say) leaves
  // a half-written file. Put the previous contents back and say whether that
  // worked: the buffer still holds the edits either way.
  bool restored = false;
  if (!previousBytes.isEmpty()) {
    QFile restore(target);
    if (restore.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      restored = restore.write(previousBytes) == previousBytes.size() && restore.flush();
      if (restored) {
        ::fsync(restore.handle());
      }
    }
  }
  if (errorMessage) {
    *errorMessage =
        restored ? QStringLiteral("%1; the previous file contents were restored").arg(writeError)
                 : QStringLiteral("%1; the previous file contents could not be restored")
                       .arg(writeError);
  }
  return false;
}

bool FileEditorPane::saveToDisk(bool force) {
  if (m_path.isEmpty()) {
    emit statusMessage(QStringLiteral("No file is open to save."));
    return false;
  }
  if (m_editor->isReadOnly()) {
    emit statusMessage(
        QStringLiteral("%1 is read-only; nothing was saved.").arg(QFileInfo(m_path).fileName()));
    return false;
  }

  // Both debounces belong to the state before this save: the dirty check would
  // otherwise re-evaluate against the old baseline, and the external check would
  // report this write as somebody else's.
  m_externalDebounce.stop();
  m_dirtyCheck.stop();

  const QByteArray bytes = editorBytes();
  const QString bufferText = editorText();
  const bool encodingChanges = m_codec.changesEncoding(bufferText);
  const QString originalEncoding = m_codec.encodingName();
  const QString fileName = QFileInfo(m_path).fileName();

  // The version on disk is read before it is overwritten, both to refuse a
  // stale overwrite and to be able to put it back when the write itself fails.
  QByteArray previousBytes;
  QString error;
  const bool hasPreviousBytes = readDiskBytes(&previousBytes, &error);

  if (!hasPreviousBytes && QFileInfo::exists(m_path)) {
    // Still there but unreadable: saving over it blind is not worth it.
    emit statusMessage(QStringLiteral("Could not save %1: %2").arg(m_path, error));
    return false;
  }

  if (!hasPreviousBytes) {
    // Deleted or moved on disk: this buffer is the only copy left. Saving has to
    // be possible (recreating the file) but never silently.
    m_deletedOnDisk = true;
    if (!force &&
        !CommonUi::confirmDestructiveAction(
            this, QStringLiteral("File no longer exists"),
            QStringLiteral("%1 was deleted or moved on disk. Save the buffer as that file again?")
                .arg(fileName),
            QStringLiteral("Recreate file"),
            QStringLiteral("The buffer is the only remaining copy of its contents."))) {
      emit statusMessage(
          QStringLiteral("%1 is gone from disk and nothing was saved. The buffer is unchanged.")
              .arg(fileName));
      return false;
    }
  } else if (!force && previousBytes != m_diskBytes && previousBytes != bytes) {
    // A newer disk version than the one this buffer was loaded from must not be
    // overwritten silently: show what would be lost and let the user choose.
    showExternalDiff(previousBytes, true);
    emit statusMessage(
        QStringLiteral("%1 changed on disk since it was loaded. Nothing was saved; review the "
                       "diff and choose Overwrite disk or Load disk version.")
            .arg(fileName));
    return false;
  }

  if (encodingChanges &&
      !CommonUi::confirmDestructiveAction(
          this, QStringLiteral("Change the file's encoding"),
          QStringLiteral(
              "%1 is stored as %2, which cannot represent every character in the buffer. "
              "Save it as UTF-8 instead?")
              .arg(fileName, originalEncoding),
          QStringLiteral("Save as UTF-8"),
          QStringLiteral(
              "The whole file is rewritten in UTF-8. Bytes that %1 encoded outside ASCII "
              "no longer mean the same thing in an editor that assumes %1.")
              .arg(originalEncoding))) {
    emit statusMessage(
        QStringLiteral("Nothing was saved: %1 cannot hold every character in the buffer.")
            .arg(originalEncoding));
    return false;
  }

  // Snapshot the external change before overwriting it, so edits made in the
  // background (for example by an LLM) can still be recovered from Snapshots.
  if (force && hasPreviousBytes && previousBytes != m_diskBytes) {
    const QString repoRoot = GitQuery::findRepositoryRoot(m_path);
    if (!repoRoot.isEmpty()) {
      GitSnapshot::create(repoRoot, QStringLiteral("Before overwriting %1").arg(fileName), true);
    }
  }

  if (force && hasPreviousBytes && previousBytes != m_diskBytes) {
    const QString repoRoot = GitQuery::findRepositoryRoot(m_path);
    if (!repoRoot.isEmpty()) {
      GitSnapshot::create(repoRoot, QStringLiteral("Before overwriting %1").arg(fileName), true);
    }
  }

  if (!writeFileBytes(bytes, previousBytes, &error)) {
    emit statusMessage(QStringLiteral("Could not write %1: %2").arg(m_path, error));
    return false;
  }

  m_deletedOnDisk = false;
  m_historicalContent = false;
  m_diskBytes = bytes;
  m_savedText = bufferText;
  m_editor->document()->setModified(false);
  // Re-read format in case save upgraded encoding (e.g. Latin-1 to UTF-8).
  CommonUi::TextFileCodec writtenCodec;
  if (CommonUi::TextFileCodec::decode(bytes, &writtenCodec)) {
    m_codec = writtenCodec;
  }
  m_externalBytes.clear();
  hideExternalDiff();
  RecoveryDrafts::discard(m_path);
  setDirty(false);
  recordHistory(QStringLiteral("Saved"));
  m_overwriteButton->setEnabled(true);
  watchFile();
  emit statusMessage(
      encodingChanges
          ? QStringLiteral("Saved %1 as UTF-8: the buffer contains characters %2 cannot represent.")
                .arg(QFileInfo(m_path).fileName(), originalEncoding)
          : QStringLiteral("Saved %1.").arg(QFileInfo(m_path).fileName()));
  return true;
}

void FileEditorPane::revert() {
  if (m_path.isEmpty()) {
    return;
  }
  // Reloading replaces the buffer and the undo stack, so it has to be a choice
  // when there are edits that exist nowhere else.
  if (isDirty() && !CommonUi::confirmDestructiveAction(
                       this, QStringLiteral("Reload from disk"),
                       QStringLiteral("Reload %1 from disk? Unsaved changes will be lost.")
                           .arg(QFileInfo(m_path).fileName()),
                       QStringLiteral("Reload and discard changes"),
                       QStringLiteral("The buffer and its undo history are replaced by the file "
                                      "contents."))) {
    emit statusMessage(QStringLiteral("Reload cancelled; the buffer was not changed."));
    return;
  }
  QString error;
  if (!loadFromDisk(false, &error)) {
    emit statusMessage(error);
    return;
  }
  RecoveryDrafts::discard(m_path);
  recordHistory(QStringLiteral("Reverted"));
  watchFile();
  emit statusMessage(
      QStringLiteral("Reverted %1 to the version on disk.").arg(QFileInfo(m_path).fileName()));
}
