#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QNetworkRequest>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;

struct TorrentFileInfo {
  int id = 0;
  QString path;
  qint64 length = 0;
};

struct TorrentSearchResult {
  QString name;
  qint64 sizeBytes = 0;
  int seeders = -1;
  int leechers = -1;
  /// A magnet, an infohash or a .torrent URL the daemon can add directly.
  QString source;
  QString engine;
  QString pageUrl;
};

/// Talks to watchlistd's torrent streaming API. The daemon owns the torrent
/// engine, its bounded in-memory cache and every downloaded piece.
class TorrentStreamClient : public QObject {
  Q_OBJECT
public:
  using ObjectCallback =
      std::function<void(bool ok, const QJsonObject &object, const QString &error)>;
  using ArrayCallback = std::function<void(bool ok, const QJsonArray &array, const QString &error)>;
  using ResultCallback = std::function<void(bool ok, const QString &error)>;
  using SearchCallback =
      std::function<void(bool ok, const QList<TorrentSearchResult> &results,
                         const QStringList &warnings, const QString &error)>;

  explicit TorrentStreamClient(QObject *parent = nullptr);

  /// watchlistd API root, for example http://127.0.0.1:8787/api.
  QUrl baseUrl() const { return m_baseUrl; }
  void setBaseUrl(const QUrl &baseUrl);

  /// GET /api/ping. Cheap liveness probe used before every stream.
  void ping(ResultCallback done);

  void addTorrent(const QString &link, const QString &title, ObjectCallback done);
  void addTorrentFile(const QString &filePath, const QString &title, ObjectCallback done);
  void getTorrent(const QString &hash, ObjectCallback done);
  void dropTorrent(const QString &hash, ResultCallback done);
  void listTorrents(ArrayCallback done);

  /// Searches The Pirate Bay, Nyaa, and the engines configured in mymedia's
  /// Streaming settings (Jackett and Rutor) through watchlistd.
  void searchTorrents(const QString &query, SearchCallback done);
  static QList<TorrentSearchResult> parseSearchResults(const QJsonObject &payload,
                                                      QStringList *warnings = nullptr);

  /// `<base>/torrents/<hash>/stream/<id>/<name>`; the name lets mpv and the
  /// history scanner recognize the file.
  QUrl streamUrl(const QString &hash, int fileId, const QString &fileName) const;
  static QUrl streamUrlFor(const QUrl &baseUrl, const QString &hash, int fileId,
                           const QString &fileName);

  static QString infoHash(const QString &magnetOrHash);
  static QList<TorrentFileInfo> parseFileStats(const QJsonObject &status);
  static int chooseFile(const QList<TorrentFileInfo> &files,
                        const QString &episodeHint = QString());
  static bool isVideoFile(const QString &path);

private:
  QUrl apiUrl(const QString &relativePath) const;
  QNetworkRequest request(const QString &relativePath) const;
  void postJson(const QString &relativePath, const QJsonObject &payload, ObjectCallback done);

signals:
  /// The daemon could not be reached at the transport level.
  void transportFailed();

private:
  QNetworkAccessManager *m_nam;
  QUrl m_baseUrl;
};
