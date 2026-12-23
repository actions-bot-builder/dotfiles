#pragma once

#include <QList>
#include <QString>

#include <functional>

namespace CommonUi {

/// Crash-recovery journal for a window's in-progress document.
///
/// Each window owns a directory named after the nanosecond epoch it started at,
/// so two windows opened at the same time never share a backup. Every `record()`
/// runs the caller's state writer and appends a line to `history.log`; a clean
/// `end()` deletes the directory while a crash leaves it behind for
/// `listRecoverable()` to offer on the next launch.
class SessionJournal {
public:
  struct Entry {
    QString directoryPath;
    QString stateFilePath;
    qint64 startedAtNs = 0;
    QString startedAtLabel; // HH:mm:ss, local time
  };

  /// Writes the current document into `stateFilePath()`; return false and set
  /// `error` when it cannot be written.
  using StateWriter = std::function<bool(QString *error)>;

  SessionJournal(QString rootDirectory, QString appName);
  ~SessionJournal();

  SessionJournal(const SessionJournal &) = delete;
  SessionJournal &operator=(const SessionJournal &) = delete;

  static qint64 currentEpochNanoseconds();

  /// Creates `<rootDirectory>/<epoch-ns>/` and writes the initial state.
  /// A same-nanosecond collision takes the next free name.
  bool begin(QString stateFileName, StateWriter writer, qint64 startedAtNs = 0);
  void end();
  bool isActive() const { return m_writer != nullptr; }
  QString directoryPath() const { return m_directoryPath; }
  QString stateFilePath() const;

  bool record(const QString &tag, const QString &text);

  /// Copies the journaled state to `targetPath` after refreshing it, so the
  /// copy matches what the window currently shows.
  bool exportTo(const QString &targetPath, QString *error = nullptr);

  /// Journals in `rootDirectory` written by `appName` whose owning process is
  /// gone, newest first. Live windows (including this process) are skipped.
  static QList<Entry> listRecoverable(const QString &rootDirectory, const QString &appName,
                                      const QString &stateFileName);

private:
  bool ensureDirectory();
  bool writeMeta();
  void appendLog(const QString &tag, const QString &text);

  QString m_rootDirectory;
  QString m_appName;
  QString m_stateFileName;
  QString m_directoryPath;
  StateWriter m_writer;
  qint64 m_startedAtNs = 0;
};

} // namespace CommonUi
