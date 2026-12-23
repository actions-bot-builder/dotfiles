#pragma once

#include <QString>
#include <QStringList>
#include <QUrl>
#include <QtGlobal>

#include <optional>

/// What happened to an item mutation. Offline-tolerant: an unreachable
/// server parks the command in the durable outbox, unlike a refusal.
enum class MutationOutcome {
  Applied,
  Offline,
  Rejected,
};

/// Provider metadata for an item that is not in the watchlist yet, resolved by
/// the daemon so the app never talks to TVMaze or OMDb itself.
struct MetadataPreview {
  QString synopsis;
  QStringList genres;
  QString posterUrl;
  QString status;
  std::optional<quint32> totalUnits;
};

namespace WatchlistLAN {
/// WebDAV URL Dolphin can browse for a title served by another machine.
inline QString mediaUrl(const QString &address, int port, const QString &itemId) {
  const QString host = address.trimmed();
  if (host.isEmpty() || port <= 0) {
    return {};
  }
  const QString encodedId = QString::fromUtf8(QUrl::toPercentEncoding(itemId.trimmed()));
  if (encodedId.isEmpty()) {
    return {};
  }
  return QStringLiteral("webdav://%1:%2/media/%3/").arg(host).arg(port).arg(encodedId);
}
} // namespace WatchlistLAN

struct UntrackedMediaEntry {
  QString path;
  QString name;
  QString root;
  bool isFile = false;
};

/// One playlist the daemon stores, with the watchlist ids it holds. A playlist
/// file is the only source of truth: the client keeps a copy so the details
/// panel and the row menus can answer without a round trip.
struct MediaIssueItem {
  QString showTitle;
  QString showId;
  QString service;
  QString errorMessage;
  bool isIgnored = false;
};

struct PlaylistEntry {
  QString name;
  QStringList itemIds;

  bool contains(const QString &id) const { return itemIds.contains(id, Qt::CaseInsensitive); }
};
