#include "watchlist/watchlistclient.h"

#include "watchlist/watchlistapicall.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace {

void sortPlaylists(QList<PlaylistEntry> &playlists) {
  std::sort(playlists.begin(), playlists.end(),
            [](const PlaylistEntry &lhs, const PlaylistEntry &rhs) {
              const int folded = QString::compare(lhs.name, rhs.name, Qt::CaseInsensitive);
              return folded == 0 ? lhs.name < rhs.name : folded < 0;
            });
}

void upsertPlaylist(QList<PlaylistEntry> &playlists, const PlaylistEntry &entry) {
  const auto existing =
      std::find_if(playlists.begin(), playlists.end(), [&entry](const PlaylistEntry &candidate) {
        return candidate.name == entry.name;
      });
  if (existing != playlists.end()) {
    *existing = entry;
  } else {
    playlists.append(entry);
  }
  sortPlaylists(playlists);
}

/// The daemon answers a refusal with an ApiError body; a transport failure has
/// only its own string, so fall back to that.
QString failureMessage(const ApiCallResult &result) {
  const QJsonObject error = result.parsedJson().object();
  const QString message = error.value(QStringLiteral("message")).toString();
  if (!message.isEmpty()) {
    return message;
  }
  if (!result.errorString.isEmpty()) {
    return result.errorString;
  }
  return QStringLiteral("the watchlist daemon did not answer");
}

QStringList stringList(const QJsonValue &value) {
  QStringList values;
  const QJsonArray array = value.toArray();
  values.reserve(array.size());
  for (const QJsonValue &item : array) {
    values.append(item.toString());
  }
  return values;
}

PlaylistEntry toEntry(const QJsonObject &value) {
  PlaylistEntry entry;
  entry.name = value.value(QStringLiteral("name")).toString();
  entry.itemIds = stringList(value.value(QStringLiteral("item_ids")));
  return entry;
}

QList<PlaylistEntry> toEntries(const QJsonObject &summary) {
  const QJsonArray playlists = summary.value(QStringLiteral("playlists")).toArray();
  QList<PlaylistEntry> entries;
  entries.reserve(playlists.size());
  for (const QJsonValue &value : playlists) {
    entries.append(toEntry(value.toObject()));
  }
  return entries;
}

} // namespace

// Playlists live one file per list in the daemon, so every call here answers
// with whole playlists: the client replaces its copy instead of patching it.

void WatchlistClient::fetchPlaylists(std::function<void(bool success)> callback) {
  // The details panel and the startup list can ask at the same moment; one
  // request serves both callers while keeping later refreshes live.
  if (callback) {
    m_pendingPlaylistsCallbacks.append(std::move(callback));
  }
  if (m_playlistsFetchInFlight) {
    return;
  }
  m_playlistsFetchInFlight = true;
  const auto settle = [this](bool success) {
    m_playlistsFetchInFlight = false;
    const QList<std::function<void(bool)>> callbacks = std::move(m_pendingPlaylistsCallbacks);
    m_pendingPlaylistsCallbacks.clear();
    for (const auto &done : callbacks) {
      if (done) {
        done(success);
      }
    }
  };
  callApi(
      WatchlistApi::getPlaylists(),
      [this, settle](const ApiCallResult &result) {
        m_cachedPlaylists = toEntries(result.parsedJson().object());
        emit playlistsUpdated();
        settle(true);
      },
      [settle](const ApiCallResult &) { settle(false); });
}

void WatchlistClient::createPlaylist(
    const QString &name, std::function<void(bool success, const QString &error)> completion) {
  const QJsonObject input{{QStringLiteral("name"), name}};
  callApi(
      WatchlistApi::createPlaylist(input),
      [this, completion](const ApiCallResult &result) {
        upsertPlaylist(m_cachedPlaylists, toEntry(result.parsedJson().object()));
        emit playlistsUpdated();
        if (completion) {
          completion(true, QString());
        }
      },
      [completion](const ApiCallResult &result) {
        if (completion) {
          completion(false, failureMessage(result));
        }
      });
}

void WatchlistClient::deletePlaylist(
    const QString &name, std::function<void(bool success, const QString &error)> completion) {
  callApi(
      WatchlistApi::deletePlaylist(name),
      [this, name, completion](const ApiCallResult &) {
        for (int i = m_cachedPlaylists.size() - 1; i >= 0; --i) {
          if (m_cachedPlaylists.at(i).name == name) {
            m_cachedPlaylists.removeAt(i);
          }
        }
        emit playlistsUpdated();
        if (completion) {
          completion(true, QString());
        }
      },
      [completion](const ApiCallResult &result) {
        if (completion) {
          completion(false, failureMessage(result));
        }
      });
}

void WatchlistClient::setPlaylistMembership(
    const QString &name, const QStringList &ids, bool present,
    std::function<void(bool success, const QString &error)> completion) {
  const QJsonObject input{{QStringLiteral("item_ids"), QJsonArray::fromStringList(ids)},
                          {QStringLiteral("present"), present}};
  callApi(
      WatchlistApi::setPlaylistItems(name, input),
      [this, completion](const ApiCallResult &result) {
        upsertPlaylist(m_cachedPlaylists, toEntry(result.parsedJson().object()));
        emit playlistsUpdated();
        if (completion) {
          completion(true, QString());
        }
      },
      [completion](const ApiCallResult &result) {
        if (completion) {
          completion(false, failureMessage(result));
        }
      });
}
