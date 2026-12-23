#pragma once

#include <QString>

/// Drafts of editor buffers that were still unsaved when the process was asked
/// to terminate. `QCoreApplication::quit()` skips `QCloseEvent`, so a save on
/// the way out is the only chance such an edit has; the draft is offered again
/// the next time the file is opened, like KTextEditor's swap file.
///
/// A draft is keyed by the file's absolute path and lives in the user's data
/// directory, never next to the file: writing into the working tree would show
/// up as an untracked change in the very repository being edited.
class RecoveryDrafts {
public:
  struct Draft {
    /// The buffer at the time of the draft, LF endings (as the editor holds it).
    QString text;
    /// Local time of the draft, for the recovery prompt.
    QString savedAt;
    /// True when the file on disk no longer matches the version the buffer was
    /// edited from, so recovering it would also reinstate older file content.
    bool diskChanged = false;
  };

  /// $XDG_DATA_HOME/gitgui/recovery.
  static QString directory();

  /// True when `filePath` has a readable draft, filled into `draft`. A draft
  /// whose recorded path no longer matches is ignored.
  static bool read(const QString &filePath, Draft *draft);

  /// Writes `text` as the draft for `filePath`; `baseBytes` are the file bytes
  /// the buffer was loaded from, recorded so a later read can tell whether the
  /// file moved on in the meantime. Returns false (with a reason in
  /// `errorMessage`) when the data directory cannot be written.
  static bool write(const QString &filePath, const QString &text, const QByteArray &baseBytes,
                    QString *errorMessage = nullptr);

  static void discard(const QString &filePath);

  /// Drops drafts older than `keepDays`, so an exit that never happened again
  /// does not leave prompts for files edited months ago.
  static void prune(int keepDays = 7);

private:
  static QString keyFor(const QString &filePath);
  static QString textPath(const QString &filePath);
  static QString metaPath(const QString &filePath);
};
