#include "common-qt/session_journal.h"

#include "common-qt/ini_document.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <utility>

#ifndef Q_OS_UNIX
#include <windows.h>
#endif

namespace CommonUi {

namespace {

constexpr const char *kMetaFileName = "session.meta";
constexpr const char *kLogFileName = "history.log";

bool isProcessAlive(qint64 pid) {
  if (pid <= 0) {
    return false;
  }
#ifdef Q_OS_UNIX
  return ::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#else
  HANDLE handle = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
  if (!handle) {
    return false;
  }
  DWORD exitCode = 0;
  const bool alive = ::GetExitCodeProcess(handle, &exitCode) && exitCode == STILL_ACTIVE;
  ::CloseHandle(handle);
  return alive;
#endif
}

QString timestampLabel(qint64 epochNanoseconds) {
  return QDateTime::fromMSecsSinceEpoch(epochNanoseconds / 1000000)
      .toString(QStringLiteral("HH:mm:ss"));
}

} // namespace

SessionJournal::SessionJournal(QString rootDirectory, QString appName)
    : m_rootDirectory(std::move(rootDirectory)), m_appName(std::move(appName)) {}

SessionJournal::~SessionJournal() { end(); }

qint64 SessionJournal::currentEpochNanoseconds() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

QString SessionJournal::stateFilePath() const {
  return m_directoryPath.isEmpty() ? QString()
                                   : QDir(m_directoryPath).filePath(m_stateFileName);
}

bool SessionJournal::begin(QString stateFileName, StateWriter writer, qint64 startedAtNs) {
  end();
  if (!writer) {
    return false;
  }
  m_stateFileName = std::move(stateFileName);
  m_writer = std::move(writer);

  QDir root(m_rootDirectory);
  if (!QDir().mkpath(root.absolutePath())) {
    m_writer = {};
    return false;
  }

  qint64 candidate =
      std::max<qint64>(1, startedAtNs > 0 ? startedAtNs : currentEpochNanoseconds());
  QString directory;
  while (true) {
    directory = root.filePath(QString::number(candidate));
    if (!QFileInfo::exists(directory)) {
      break;
    }
    ++candidate;
  }
  if (!QDir().mkpath(directory)) {
    m_writer = {};
    return false;
  }

  m_startedAtNs = candidate;
  m_directoryPath = directory;
  if (!writeMeta()) {
    end();
    return false;
  }
  QString error;
  if (m_writer && !m_writer(&error)) {
    end();
    return false;
  }
  appendLog(QStringLiteral("reset"), QStringLiteral("Session opened"));
  return true;
}

void SessionJournal::end() {
  if (!m_directoryPath.isEmpty() && QDir(m_directoryPath).exists()) {
    QDir(m_directoryPath).removeRecursively();
  }
  m_directoryPath.clear();
  m_stateFileName.clear();
  m_writer = {};
  m_startedAtNs = 0;
}

bool SessionJournal::record(const QString &tag, const QString &text) {
  if (!m_writer) {
    return false;
  }
  // A /tmp cleaner may have removed the directory mid-run; recreate it so the
  // window keeps a backup.
  if (!ensureDirectory()) {
    return false;
  }
  QString error;
  const bool written = m_writer(&error);
  appendLog(tag, text);
  return written;
}

bool SessionJournal::exportTo(const QString &targetPath, QString *error) {
  if (targetPath.isEmpty()) {
    if (error) {
      *error = QStringLiteral("no target path");
    }
    return false;
  }
  if (!m_writer) {
    if (error) {
      *error = QStringLiteral("session journaling is not active");
    }
    return false;
  }
  QString writeError;
  if (!m_writer(&writeError)) {
    if (error) {
      *error = writeError.isEmpty() ? QStringLiteral("cannot journal the current state")
                                    : writeError;
    }
    return false;
  }

  const QString sourcePath = stateFilePath();
  if (QFileInfo(sourcePath) == QFileInfo(targetPath)) {
    return true;
  }
  QFile source(sourcePath);
  if (!source.open(QIODevice::ReadOnly)) {
    if (error) {
      *error = QStringLiteral("cannot read the session state: %1").arg(source.errorString());
    }
    return false;
  }
  const QByteArray payload = source.readAll();
  QSaveFile target(targetPath);
  if (!target.open(QIODevice::WriteOnly) || target.write(payload) != payload.size() ||
      !target.commit()) {
    if (error) {
      *error = QStringLiteral("cannot write %1: %2").arg(targetPath, target.errorString());
    }
    return false;
  }
  return true;
}

bool SessionJournal::ensureDirectory() {
  if (m_directoryPath.isEmpty()) {
    return false;
  }
  if (QFileInfo::exists(m_directoryPath)) {
    return true;
  }
  return QDir().mkpath(m_directoryPath) && writeMeta();
}

bool SessionJournal::writeMeta() {
  if (m_directoryPath.isEmpty()) {
    return false;
  }
  IniDocument meta;
  meta.setValue(QStringLiteral("session"), QStringLiteral("started_ns"),
                QString::number(m_startedAtNs));
  meta.setValue(QStringLiteral("session"), QStringLiteral("pid"),
                QString::number(QCoreApplication::applicationPid()));
  meta.setValue(QStringLiteral("session"), QStringLiteral("app"), m_appName);
  return meta.writeFile(QDir(m_directoryPath).filePath(QLatin1String(kMetaFileName)));
}

void SessionJournal::appendLog(const QString &tag, const QString &text) {
  if (m_directoryPath.isEmpty()) {
    return;
  }
  QFile log(QDir(m_directoryPath).filePath(QLatin1String(kLogFileName)));
  if (!log.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
    return;
  }
  QString safeText = text;
  safeText.replace(QLatin1Char('\t'), QLatin1Char(' '));
  safeText.replace(QLatin1Char('\n'), QLatin1Char(' '));
  log.write(QStringLiteral("%1\t%2\t%3\n")
                .arg(currentEpochNanoseconds())
                .arg(tag, safeText)
                .toUtf8());
}

QList<SessionJournal::Entry> SessionJournal::listRecoverable(const QString &rootDirectory,
                                                             const QString &appName,
                                                             const QString &stateFileName) {
  QList<Entry> entries;
  const QDir root(rootDirectory);
  if (!root.exists()) {
    return entries;
  }
  const QFileInfoList candidates =
      root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo &candidate : candidates) {
    bool numeric = false;
    const qint64 directoryNs = candidate.fileName().toLongLong(&numeric);
    if (!numeric) {
      continue;
    }

    IniDocument meta;
    if (!IniDocument::readFile(candidate.filePath() + QLatin1Char('/') + QLatin1String(kMetaFileName),
                               &meta)) {
      continue;
    }
    if (meta.value(QStringLiteral("session"), QStringLiteral("app")) != appName) {
      continue;
    }
    const QString statePath = QDir(candidate.filePath()).filePath(stateFileName);
    if (!QFileInfo::exists(statePath)) {
      continue;
    }

    bool nsOk = false;
    const qint64 metaNs =
        meta.value(QStringLiteral("session"), QStringLiteral("started_ns")).toLongLong(&nsOk);
    const qint64 startedAtNs = (nsOk && metaNs > 0) ? metaNs : directoryNs;
    bool pidOk = false;
    const qint64 pid =
        meta.value(QStringLiteral("session"), QStringLiteral("pid")).toLongLong(&pidOk);
    // Our own window and any still-running window are not crash leftovers.
    if (pidOk && pid > 0 &&
        (pid == QCoreApplication::applicationPid() || isProcessAlive(pid))) {
      continue;
    }

    Entry entry;
    entry.directoryPath = candidate.filePath();
    entry.stateFilePath = statePath;
    entry.startedAtNs = startedAtNs;
    entry.startedAtLabel = timestampLabel(startedAtNs);
    entries.append(entry);
  }
  std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    return a.startedAtNs > b.startedAtNs;
  });
  return entries;
}

} // namespace CommonUi
