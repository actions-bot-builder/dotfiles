#pragma once

#include <common-qt/text_file_codec.h>

#include <QByteArray>
#include <QFileSystemWatcher>
#include <QList>
#include <QString>
#include <QTimer>
#include <QWidget>

class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QResizeEvent;

namespace CommonUi {
class CodeTextEdit;
class GripSplitter;
class SyntaxHighlighter;
} // namespace CommonUi

/// Editor for one working-tree file.
///
/// This is a mode of its own rather than the read-only content view: it always
/// edits the file on disk, while the content/diff panes show commit snapshots.
///
/// Three properties are deliberate:
///
///   * undo/redo is the text widget's own stack (Ctrl+Z / Ctrl+Shift+Z), so an
///     edit never has to be reconstructed from diffs.
///   * an external change reloads the file while the editor is clean; while it
///     is dirty the external version is compared in an overlay instead.
///   * saving writes a temporary sibling of the resolved target and renames it
///     into place, so a failed or interrupted write leaves the old file intact
///     and a symlink stays a link. Hardlinked files are written in place (after
///     a backup), because the rename would split the links.
class FileEditorPane : public QWidget {
  Q_OBJECT
public:
  explicit FileEditorPane(QWidget *parent = nullptr);

  /// Loads `filePath` (following symlinks) into the editor. Returns false for
  /// binary, unreadable or missing files, and for another file while the buffer
  /// has unsaved edits (they are never dropped silently); the reason goes to
  /// `errorMessage`.
  bool openFile(const QString &filePath, QString *errorMessage = nullptr);
  /// Opens a historical version as an editable buffer while retaining the
  /// current disk bytes as the overwrite-conflict baseline.
  bool openHistoricalContent(const QString &filePath, const QString &text,
                             QString *errorMessage = nullptr);
  /// Drops the open file and, optionally, reports `message`.
  void clear(const QString &message = QString());
  /// The path as it was passed to openFile() (possibly a symlink).
  QString filePath() const { return m_path; }
  /// The resolved target of filePath(), or filePath() when it is not a link.
  QString targetPath() const { return m_targetPath; }
  /// True while the buffer differs from what is on disk. Computed from the text
  /// itself rather than the debounced flag, so a close or a file switch right
  /// after an edit/undo never sees a stale answer.
  bool isDirty() const;
  /// True when the file this buffer belongs to was removed on disk: the edits
  /// (or the file's last content) then exist only in this pane.
  bool isDeletedOnDisk() const {
    return m_deletedOnDisk && !m_path.isEmpty() && !(m_historicalContent && !isDirty());
  }
  bool isHistoricalContent() const { return m_historicalContent; }

  /// True while the overlay comparing the buffer with an external edit is up.
  bool isExternalDiffVisible() const;
  /// The text currently rendered by that overlay.
  QString externalDiffText() const;

  bool historyVisible() const;
  int historyCount() const;
  QString historyLabelAt(int index) const;
  /// The diff between history entry `index` and the entry before it.
  QString historyDiffAt(int index) const;

  CommonUi::CodeTextEdit *editor() const { return m_editor; }

  /// Name of the syntax definition the editor is highlighted with, empty when
  /// the file's language is unknown.
  QString syntaxDefinitionName() const;

public slots:
  /// Writes the editor to disk. Returns false without writing when the file
  /// changed on disk since it was loaded, and shows the external diff.
  bool save();
  /// Writes the editor over an external change the user reviewed.
  bool saveOverDisk();
  /// Replaces the editor with the file currently on disk. Asks first when that
  /// would throw away unsaved edits.
  void revert();
  /// Hides the external diff overlay without touching the buffer.
  void dismissExternalDiff();
  /// Writes the unsaved buffer to the recovery directory, for a process that is
  /// being terminated without a chance to close its windows.
  void saveRecoveryDraft();
  /// Drops the buffer and any recovery draft of it, because the user chose to
  /// discard those changes.
  void discardUnsavedChanges();
  /// Toggles soft wrapping for long lines (Alt+Z).
  void toggleWrap();
  void setHistoryVisible(bool visible);
  void toggleHistory();

signals:
  void dirtyChanged(bool dirty);
  /// True while the pane holds work that is not on disk (edits, or a buffer
  /// whose file was deleted). What a tab title and close prompt key off.
  void unsavedStateChanged(bool unsaved);
  void statusMessage(const QString &message);
  void historyVisibleChanged(bool visible);

protected:
  void resizeEvent(QResizeEvent *event) override;

private:
  struct HistoryEntry {
    QString label;
    QString text;
    QString timestamp;
  };

  void setupUi();
  void setupHistoryPanel();
  void setDirty(bool dirty);
  void notifyUnsavedState();
  void scheduleDirtyCheck();
  void clearWatcherPaths();
  void watchFile();
  void onExternalChange();
  bool loadFromDisk(bool keepCaret, QString *errorMessage = nullptr);
  bool applyDiskContent(const QByteArray &bytes, bool keepCaret, QString *errorMessage = nullptr);
  /// Buffer text with LF paragraph breaks and non-breaking spaces preserved.
  QString editorText() const;
  QByteArray editorBytes() const;
  bool readDiskBytes(QByteArray *bytes, QString *errorMessage) const;
  bool saveToDisk(bool force);
  /// Writes `bytes` atomically through the resolved target when the file system
  /// allows it, and in place (with a pre-save backup) for hardlinked files.
  bool writeFileBytes(const QByteArray &bytes, const QByteArray &previousBytes,
                      QString *errorMessage);
  /// Offers the recovery draft of a freshly opened file, if it has one. A file
  /// that is read-only keeps its draft unoffered: restoring it would produce a
  /// buffer that cannot be saved, and the draft may still be usable later.
  void offerRecoveryDraft(bool writable);
  void showExternalDiff(const QByteArray &bytes, bool reveal);
  void refreshExternalDiff();
  void hideExternalDiff();
  void placeExternalDiff();
  void placeDirtyDot();
  void updateDirtyDot();
  void recordHistory(const QString &label);
  void refreshHistoryUi();
  void updateHistoryDiff();

  CommonUi::CodeTextEdit *m_editor = nullptr;
  CommonUi::GripSplitter *m_splitter = nullptr;
  QWidget *m_editorHost = nullptr;
  QWidget *m_dirtyDot = nullptr;

  QWidget *m_diffPopup = nullptr;
  QLabel *m_diffHeader = nullptr;
  QPlainTextEdit *m_diffView = nullptr;
  QPushButton *m_overwriteButton = nullptr;

  QWidget *m_historyPanel = nullptr;
  QListWidget *m_historyList = nullptr;
  QPlainTextEdit *m_historyDiff = nullptr;
  QList<HistoryEntry> m_history;

  QFileSystemWatcher m_watcher;
  QTimer m_externalDebounce;
  QTimer m_dirtyCheck;

  CommonUi::SyntaxHighlighter *m_highlighter = nullptr;

  QString m_path;
  QString m_targetPath;
  QByteArray m_diskBytes;
  QByteArray m_externalBytes;
  /// The buffer as loaded or last saved. Only consulted while the document says
  /// it is unmodified, to catch a wholesale setPlainText() that reset that flag.
  QString m_savedText;
  /// Encoding, byte order mark and line endings of the open file: saving writes
  /// the buffer back in the file's own shape instead of UTF-8 with LF.
  CommonUi::TextFileCodec m_codec;
  bool m_dirty = false;
  bool m_deletedOnDisk = false;
  bool m_loading = false;
  /// Last unsaved state sent to the owner, so unchanged text does not re-emit.
  bool m_lastNotifiedUnsaved = false;
  bool m_externalDiffDismissed = false;
  bool m_historicalContent = false;
};
