#pragma once

#include "streaming/core/streamassignments.h"

#include <QObject>
#include <QString>

/// Application service shared by the stream dialog, details pane, inline watch
/// order and Media & History tabs. It owns reads/writes of the torrent
/// assignment store and notifies views when the file changes.
class StreamAssignmentService : public QObject {
  Q_OBJECT
public:
  explicit StreamAssignmentService(
      QString filePath = StreamAssignmentStore::defaultFilePath(),
      QObject *parent = nullptr);

  QString filePath() const { return m_path; }
  void setFilePath(const QString &path);
  void reload();

  QList<StreamAssignment> entries() const;
  QList<StreamAssignment> forItem(const QString &itemID) const;
  const StreamAssignment *find(const QString &itemID, const QString &targetKey) const;

  bool save(const StreamAssignment &assignment);
  bool remove(const QString &itemID, const QString &targetKey);

  /// Changes whenever the service writes, changes file, or observes another
  /// writer modifying the assignments file. Used by view render keys.
  quint64 revision() const;

signals:
  void changed();

private:
  void refreshIfChanged() const;
  QString fileStamp() const;

  mutable StreamAssignmentStore m_store;
  QString m_path;
  mutable QString m_diskStamp;
  mutable quint64 m_revision = 0;
};
