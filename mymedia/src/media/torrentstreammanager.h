#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include <functional>

class TorrentStreamClient;

/// Torrents are streamed by watchlistd, which owns the torrent engine, the
/// bounded in-memory piece cache and the HTTP stream the player reads from.
/// This manager only verifies that the daemon answers before a stream starts.
class TorrentStreamManager : public QObject {
  Q_OBJECT
public:
  struct Options {
    /// watchlistd API root, for example http://127.0.0.1:8787/api.
    QString apiUrl;
  };

  explicit TorrentStreamManager(QObject *parent = nullptr);
  ~TorrentStreamManager() override = default;

  void setOptions(const Options &options);
  const Options &options() const { return m_options; }
  TorrentStreamClient *client() const { return m_client; }
  bool isReady() const { return m_ready; }

  void ensureRunning(std::function<void(bool ok, const QString &error)> done);

private:
  void finishStart(bool ok, const QString &error);

  Options m_options;
  TorrentStreamClient *m_client = nullptr;
  QList<std::function<void(bool, const QString &)>> m_waiters;
  bool m_ready = false;
  bool m_starting = false;
};
