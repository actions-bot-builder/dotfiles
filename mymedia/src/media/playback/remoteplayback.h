#pragma once

#include "media/playback/playbackresolver.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

/// A title's copy on a LAN peer, resolved from discovery and the peer's own
/// answer; nothing here is configured or persisted.
struct RemoteMediaSource {
  QString address;
  int port = 0;
  QString itemId;
  /// The peer's own path for the item. Empty when the peer named none, which
  /// leaves browsing that folder as the only option.
  QString folder;

  bool isValid() const {
    return !address.trimmed().isEmpty() && port > 0 && !itemId.trimmed().isEmpty();
  }
};

namespace RemotePlayback {

/// `http://<address>:<port>/media/<item>/` — ffmpeg and mpv can open this, the
/// `webdav://` URL only browses.
QString streamBaseUrl(const RemoteMediaSource &source);

/// Where the recorded file sits inside the peer's copy; empty when it does not.
QString relativePath(const QString &recordedPath, const QString &peerFolder);

/// `folderUrl` returns the item root for an empty `relativeFolder`.
QString fileUrl(const QString &baseUrl, const QString &relativePath);
QString fileUrl(const RemoteMediaSource &source, const QString &relativePath);
QString folderUrl(const RemoteMediaSource &source, const QString &relativeFolder);

/// Reported as history, so the entry stays resolvable on the host that owns it.
QString peerPath(const RemoteMediaSource &source, const QString &relativePath);

/// Names inside a WebDAV multistatus reply (the listing a peer's folder returns).
QStringList namesFromDavMultistatus(const QByteArray &xml);

/// The same credits and end-of-file rules a local file uses.
bool episodeFinished(double positionSeconds, double durationSeconds,
                     const QList<MediaChapter> &chapters);

/// Empty when the folder holds no successor.
QString nextEpisodeName(const QString &currentName, const QStringList &names);

/// The recorded file's name in the peer's listing, or the nearest episode it
/// still lists (its copy may have moved on). Empty when it lists none, so the
/// caller browses instead of handing the player a URL that 404s.
QString listedName(const QString &currentName, const QStringList &names);

} // namespace RemotePlayback
