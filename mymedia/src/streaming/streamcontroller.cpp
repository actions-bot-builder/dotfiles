#include "streaming/streamcontroller.h"

#include "media/playback/playbackresolver.h"
#include "streaming/core/streamassignmentservice.h"
#include "streaming/core/torrentstreammanager.h"

#include <common-qt/json_store.h>
#include <common-qt/recent_values.h>

#include <QFileInfo>
#include <QHash>
#include <QProcess>

#include <utility>

namespace {

constexpr int kMaxTorrentSearchHistory = 50;
constexpr int kTorrentSearchHistoryRevision = 1;

CommonUi::RecentValues searchHistoryStore(const QString &path) {
  return CommonUi::RecentValues(
      path, {.maxEntries = kMaxTorrentSearchHistory,
             .duplicateMatch = Qt::CaseInsensitive,
             .normalizer = {},
             .dataRevision = kTorrentSearchHistoryRevision,
             .valuesKey = QStringLiteral("queries")});
}

} // namespace

StreamController::StreamController(TorrentStreamManager *manager, QObject *parent,
                                   StreamAssignmentService *assignments)
    : QObject(parent), m_manager(manager),
      m_searchHistoryPath(defaultSearchHistoryPath()) {
  m_assignments = assignments ? assignments
                              : new StreamAssignmentService(
                                    StreamAssignmentStore::defaultFilePath(), this);
  reloadHistoryCache();
}

bool StreamController::isReady() const {
  return m_manager && m_manager->isReady();
}

TorrentStreamClient *StreamController::client() const {
  return m_manager ? m_manager->client() : nullptr;
}

void StreamController::ensureRunning(std::function<void(bool ok, const QString &error)> done) {
  if (!m_manager) {
    if (done) {
      done(false, QStringLiteral("watchlistd is not available."));
    }
    return;
  }
  m_manager->ensureRunning(std::move(done));
}

void StreamController::addTorrent(const QString &source, const QString &title,
                                  ObjectCallback done) {
  TorrentStreamClient *streamClient = client();
  if (!streamClient) {
    if (done) {
      done(false, {}, QStringLiteral("watchlistd's client is not available."));
    }
    return;
  }
  if (QFileInfo(source).isFile()) {
    streamClient->addTorrentFile(source, title, std::move(done));
  } else {
    streamClient->addTorrent(source, title, std::move(done));
  }
}

void StreamController::fetchTorrent(const QString &hash, ObjectCallback done) {
  TorrentStreamClient *streamClient = client();
  if (!streamClient) {
    if (done) {
      done(false, {}, QStringLiteral("watchlistd's client is not available."));
    }
    return;
  }
  streamClient->getTorrent(hash, std::move(done));
}

void StreamController::searchTorrents(const QString &query, SearchCallback done) {
  ensureRunning([this, query, done = std::move(done)](bool ok, const QString &error) {
    if (!ok) {
      if (done) {
        done(false, {}, {},
             QStringLiteral("watchlistd is not reachable: %1").arg(error));
      }
      return;
    }
    TorrentStreamClient *streamClient = client();
    if (!streamClient) {
      if (done) {
        done(false, {}, {}, QStringLiteral("watchlistd's client is not available."));
      }
      return;
    }
    streamClient->searchTorrents(query, done);
  });
}

QUrl StreamController::streamUrl(const QString &hash, int fileId, const QString &fileName) const {
  TorrentStreamClient *streamClient = client();
  return streamClient ? streamClient->streamUrl(hash, fileId, fileName) : QUrl();
}

QProcess *StreamController::openStreamInMpv(const QString &streamUrl, const QString &title,
                                            const QString &itemID, double startSeconds,
                                            const QString &torrentSource,
                                            const QString &torrentFile,
                                            const QString &nextStreamUrl,
                                            const QString &nextTorrentFile) {
  return PlaybackResolver::openStreamInMpv(streamUrl, title, itemID, m_manager, startSeconds,
                                           torrentSource, torrentFile, nextStreamUrl,
                                           nextTorrentFile);
}

const QList<TorrentHistoryEntry> &StreamController::historyEntries() const {
  return m_history.entries();
}

const TorrentHistoryEntry *StreamController::historyEntryForHash(const QString &hash) const {
  if (hash.isEmpty()) {
    return nullptr;
  }
  const auto it = m_historyByHash.constFind(hash.toLower());
  return it == m_historyByHash.cend() ? nullptr : &it.value();
}

void StreamController::reloadHistoryCache() {
  m_historyByHash.clear();
  for (const TorrentHistoryEntry &entry : m_history.entries()) {
    m_historyByHash.insert(entry.hash.toLower(), entry);
  }
}

bool StreamController::rememberHistory(const TorrentHistoryEntry &entry) {
  if (!m_history.remember(entry)) {
    return false;
  }
  reloadHistoryCache();
  return true;
}

bool StreamController::removeHistory(const QString &hash) {
  if (!m_history.remove(hash)) {
    return false;
  }
  reloadHistoryCache();
  return true;
}

void StreamController::setAssignmentStorePath(const QString &path) {
  if (m_assignments) {
    m_assignments->setFilePath(path);
  }
}

QList<StreamAssignment> StreamController::assignmentsForItem(const QString &itemID) const {
  return m_assignments ? m_assignments->forItem(itemID) : QList<StreamAssignment>();
}

const StreamAssignment *StreamController::findAssignment(const QString &itemID,
                                                         const QString &targetKey) const {
  return m_assignments ? m_assignments->find(itemID, targetKey) : nullptr;
}

bool StreamController::saveAssignment(const StreamAssignment &assignment) {
  return m_assignments && m_assignments->save(assignment);
}

bool StreamController::removeAssignment(const QString &itemID, const QString &targetKey) {
  return m_assignments && m_assignments->remove(itemID, targetKey);
}

QString StreamController::defaultSearchHistoryPath() {
  return CommonUi::JsonStore::hostConfigPath(QStringLiteral("mymedia"),
                                             QStringLiteral("torrent_search_history.json"));
}

QStringList StreamController::searchHistoryAt(const QString &path) {
  return searchHistoryStore(path).load();
}

void StreamController::rememberSearchAt(const QString &path, const QString &query) {
  searchHistoryStore(path).remember(query);
}

void StreamController::setSearchHistoryStorePath(const QString &path) {
  m_searchHistoryPath = path.trimmed().isEmpty() ? defaultSearchHistoryPath() : path;
}

QStringList StreamController::searchHistory() const {
  return searchHistoryAt(m_searchHistoryPath);
}

void StreamController::rememberSearch(const QString &query) {
  rememberSearchAt(m_searchHistoryPath, query);
}
