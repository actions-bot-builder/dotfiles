#include "session_store.h"

#include "../audio/clip_timeline.h"
#include "../debuglog.h"
#include "project_file.h"

#include <QDir>

#include <algorithm>
#include <utility>

namespace {

constexpr const char *kAppName = "audioeditor";

QString kindName(TimelineHistoryEventKind kind) {
  switch (kind) {
  case TimelineHistoryEventKind::Applied:
    return QStringLiteral("apply");
  case TimelineHistoryEventKind::Undone:
    return QStringLiteral("undo");
  case TimelineHistoryEventKind::Redone:
    return QStringLiteral("redo");
  case TimelineHistoryEventKind::Reset:
    return QStringLiteral("reset");
  }
  return QStringLiteral("unknown");
}

} // namespace

SessionStore::SessionStore(QString rootDirectory, QObject *parent)
    : QObject(parent), m_journal(std::move(rootDirectory), QLatin1String(kAppName)) {}

SessionStore::~SessionStore() { end(); }

QString SessionStore::defaultRootDirectory() {
  const QString override = qEnvironmentVariable("AUDIOEDITOR_SESSION_ROOT").trimmed();
  return override.isEmpty() ? QDir::tempPath() : override;
}

QString SessionStore::projectFileName() { return QStringLiteral("project.conf"); }

QString SessionStore::projectFilePathIn(const QString &directoryPath) {
  return QDir(directoryPath).filePath(projectFileName());
}

bool SessionStore::begin(const TimelineDocument *timeline, qint64 startedAtNs) {
  end();
  m_timeline = timeline;
  if (!timeline) {
    return false;
  }
  // The journal listens to the document itself: every applied command (and the
  // undo/redo walk over them) exports the state here.
  m_subscription = connect(
      timeline, &TimelineDocument::historyEvent, this,
      [this](TimelineHistoryEventKind kind, const QString &text) { record(kind, text); });
  const bool started = m_journal.begin(
      projectFileName(), [this](QString *error) { return writeProject(error); }, startedAtNs);
  if (!started) {
    m_timeline = nullptr;
    qCWarning(lcAudioEditor) << "cannot start the session journal in"
                             << m_journal.directoryPath();
    return false;
  }
  qCDebug(lcAudioEditor) << "session recording to" << m_journal.directoryPath();
  return true;
}

void SessionStore::end() {
  if (m_subscription) {
    QObject::disconnect(m_subscription);
    m_subscription = {};
  }
  if (!m_journal.directoryPath().isEmpty()) {
    qCDebug(lcAudioEditor) << "closing session" << m_journal.directoryPath();
  }
  m_journal.end();
  m_timeline = nullptr;
}

bool SessionStore::record(TimelineHistoryEventKind kind, const QString &text) {
  if (!m_timeline) {
    return false;
  }
  const bool written = m_journal.record(kindName(kind), text);
  if (!written) {
    qCWarning(lcAudioEditor) << "cannot journal command" << text;
  }
  return written;
}

void SessionStore::setProjectSettings(const QString &primarySourcePath,
                                      const QString &metadataSourcePath,
                                      const CommonUi::AudioMetadata &metadataSnapshot,
                                      bool hasMetadataSnapshot, int clippingPolicy,
                                      int exportBitDepth) {
  m_primarySourcePath = primarySourcePath;
  m_metadataSourcePath = metadataSourcePath;
  m_metadataSnapshot = metadataSnapshot;
  m_hasMetadataSnapshot = hasMetadataSnapshot;
  m_clippingPolicy = std::clamp(clippingPolicy, 0, 2);
  m_exportBitDepth = (exportBitDepth == 16 || exportBitDepth == 24 || exportBitDepth == 32)
                         ? exportBitDepth
                         : 0;
}

bool SessionStore::writeProject(QString *error) {
  if (!m_timeline) {
    if (error) {
      *error = QStringLiteral("no document to journal");
    }
    return false;
  }
  ProjectData data;
  data.sampleRate = m_timeline->sampleRate();
  data.nextTrackId = m_timeline->nextTrackId();
  data.nextClipId = m_timeline->nextClipId();
  data.primarySourcePath = m_primarySourcePath;
  data.metadataSourcePath = m_metadataSourcePath;
  data.metadataSnapshot = m_metadataSnapshot;
  data.hasMetadataSnapshot = m_hasMetadataSnapshot;
  data.clippingPolicy = m_clippingPolicy;
  data.exportBitDepth = m_exportBitDepth;
  data.state = m_timeline->state();
  return ProjectFile::write(m_journal.stateFilePath(), data, error);
}

QList<SessionStore::RecoverableSession> SessionStore::listRecoverable(
    const QString &rootDirectory) {
  QList<RecoverableSession> sessions;
  const QList<CommonUi::SessionJournal::Entry> entries =
      CommonUi::SessionJournal::listRecoverable(rootDirectory, QLatin1String(kAppName),
                                                projectFileName());
  for (const CommonUi::SessionJournal::Entry &entry : entries) {
    ProjectData data;
    QString error;
    if (!ProjectFile::read(entry.stateFilePath, &data, &error)) {
      qCDebug(lcAudioEditor) << "skipping unreadable session" << entry.directoryPath << error;
      continue;
    }
    RecoverableSession session;
    session.directoryPath = entry.directoryPath;
    session.projectFilePath = entry.stateFilePath;
    session.startedAtNs = entry.startedAtNs;
    session.startedAtLabel = entry.startedAtLabel;
    session.trackCount = static_cast<int>(data.state.tracks.size());
    session.clipCount = static_cast<int>(data.state.clips.size());
    sessions.append(session);
  }
  return sessions;
}
