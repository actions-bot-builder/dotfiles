#pragma once

#include <QObject>
#include <QString>

#include <functional>

class StreamController;
class QJsonObject;

/// Reopens a torrent stream and mpv at the saved position. The recorded file
/// name decides which file is played; the stored id is only the fallback when
/// the release no longer has a file with that name. All daemon and history
/// access goes through StreamController.
class TorrentResume : public QObject {
  Q_OBJECT
public:
  struct Request {
    QString itemID;
    QString title;
    /// Magnet or .torrent path; `hash` is the fallback.
    QString source;
    QString hash;
    /// Torrent-relative name of the file that was being watched.
    QString fileName;
    qint64 fileID = 0;
    double positionSeconds = 0;
  };

  using Done = std::function<void(bool ok, const QString &error)>;

  /// Starts the asynchronous resume; `done` receives the result when mpv exits
  /// or when the request fails before playback starts.
  static void play(StreamController *controller, const Request &request, Done done = {});

private:
  TorrentResume(StreamController *controller, Request request, Done done);

  void start();
  void addTorrent();
  void handleAdd(bool ok, const QJsonObject &status, const QString &error);
  void pollMetadata();
  void playResolved(const QJsonObject &status, int fileID, const QString &filePath);
  void finish(bool ok, const QString &error);

  StreamController *m_controller = nullptr;
  Request m_request;
  Done m_done;
  QString m_hash;
  QString m_historySaveError;
  int m_pollAttempts = 0;
  bool m_finished = false;
};
