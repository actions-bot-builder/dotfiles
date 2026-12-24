#pragma once

#include "streaming/core/streamassignments.h"
#include "streaming/core/torrenthistory.h"
#include "streaming/core/torrentstreamclient.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

class QProcess;
class StreamAssignmentService;
class TorrentStreamManager;

/// Application controller for torrent streaming workflows. It owns the
/// manager-facing operations, assignment/history stores and torrent search
/// history so the stream dialog binds widgets and state without reaching into
/// the manager or persistence classes directly.
class StreamController : public QObject {
  Q_OBJECT
public:
  using ObjectCallback = TorrentStreamClient::ObjectCallback;
  using SearchCallback = TorrentStreamClient::SearchCallback;

  explicit StreamController(TorrentStreamManager *manager, QObject *parent = nullptr,
                            StreamAssignmentService *assignments = nullptr);

  bool isReady() const;
  void ensureRunning(std::function<void(bool ok, const QString &error)> done);
  void addTorrent(const QString &source, const QString &title, ObjectCallback done);
  void fetchTorrent(const QString &hash, ObjectCallback done);
  void searchTorrents(const QString &query, SearchCallback done);
  QUrl streamUrl(const QString &hash, int fileId, const QString &fileName) const;
  QProcess *openStreamInMpv(const QString &streamUrl, const QString &title,
                            const QString &itemID, double startSeconds = 0,
                            const QString &torrentSource = QString(),
                            const QString &torrentFile = QString(),
                            const QString &nextStreamUrl = QString(),
                            const QString &nextTorrentFile = QString());

  const QList<TorrentHistoryEntry> &historyEntries() const;
  const TorrentHistoryEntry *historyEntryForHash(const QString &hash) const;
  bool rememberHistory(const TorrentHistoryEntry &entry);
  bool removeHistory(const QString &hash);

  void setAssignmentStorePath(const QString &path);
  QList<StreamAssignment> assignmentsForItem(const QString &itemID) const;
  const StreamAssignment *findAssignment(const QString &itemID,
                                        const QString &targetKey) const;
  bool saveAssignment(const StreamAssignment &assignment);
  bool removeAssignment(const QString &itemID, const QString &targetKey);

  static QString defaultSearchHistoryPath();
  static QStringList searchHistoryAt(const QString &path);
  static void rememberSearchAt(const QString &path, const QString &query);
  void setSearchHistoryStorePath(const QString &path);
  QString searchHistoryPath() const { return m_searchHistoryPath; }
  QStringList searchHistory() const;
  void rememberSearch(const QString &query);

private:
  void reloadHistoryCache();
  TorrentStreamClient *client() const;

  TorrentStreamManager *m_manager = nullptr;
  TorrentHistory m_history;
  QHash<QString, TorrentHistoryEntry> m_historyByHash;
  StreamAssignmentService *m_assignments = nullptr;
  QString m_searchHistoryPath;
};
