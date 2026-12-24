#include "streaming/core/streamassignmentservice.h"

#include <QFileInfo>

#include <utility>

StreamAssignmentService::StreamAssignmentService(QString filePath, QObject *parent)
    : QObject(parent), m_store(filePath), m_path(std::move(filePath)),
      m_diskStamp(fileStamp()) {}

QString StreamAssignmentService::fileStamp() const {
  const QFileInfo info(m_path);
  if (!info.exists() && !info.isSymLink()) {
    return QString();
  }
  return QStringLiteral("%1:%2")
      .arg(info.lastModified().toMSecsSinceEpoch())
      .arg(info.size());
}

void StreamAssignmentService::refreshIfChanged() const {
  const QString stamp = fileStamp();
  if (stamp == m_diskStamp) {
    return;
  }
  m_diskStamp = stamp;
  m_store.reload();
  ++m_revision;
}

void StreamAssignmentService::setFilePath(const QString &path) {
  m_path = path;
  m_store = StreamAssignmentStore(path);
  m_diskStamp = fileStamp();
  ++m_revision;
  emit changed();
}

void StreamAssignmentService::reload() {
  m_store.reload();
  m_diskStamp = fileStamp();
  ++m_revision;
  emit changed();
}

QList<StreamAssignment> StreamAssignmentService::entries() const {
  refreshIfChanged();
  return m_store.entries();
}

QList<StreamAssignment> StreamAssignmentService::forItem(const QString &itemID) const {
  refreshIfChanged();
  return m_store.forItem(itemID);
}

const StreamAssignment *StreamAssignmentService::find(const QString &itemID,
                                                      const QString &targetKey) const {
  refreshIfChanged();
  return m_store.find(itemID, targetKey);
}

bool StreamAssignmentService::save(const StreamAssignment &assignment) {
  if (!m_store.save(assignment)) {
    return false;
  }
  m_diskStamp = fileStamp();
  ++m_revision;
  emit changed();
  return true;
}

bool StreamAssignmentService::remove(const QString &itemID, const QString &targetKey) {
  if (!m_store.remove(itemID, targetKey)) {
    return false;
  }
  m_diskStamp = fileStamp();
  ++m_revision;
  emit changed();
  return true;
}

quint64 StreamAssignmentService::revision() const {
  refreshIfChanged();
  return m_revision;
}
