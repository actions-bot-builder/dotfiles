#include "watchlist/watchlistclient.h"

#include "OAICreatePlaylistInput.h"
#include "OAIPlaylist.h"
#include "OAIPlaylistList.h"
#include "OAISetPlaylistItemsInput.h"
#include "watchlist/watchlistapicall.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

using OpenAPI::OAIDefaultApi;
using OpenAPI::OAIPlaylist;
using OpenAPI::OAIPlaylistList;

namespace {

void sortPlaylists(QList<PlaylistEntry> &playlists) {
  std::sort(playlists.begin(), playlists.end(), [](const PlaylistEntry &lhs,
                                                   const PlaylistEntry &rhs) {
    const int folded = QString::compare(lhs.name, rhs.name, Qt::CaseInsensitive);
    return folded == 0 ? lhs.name < rhs.name : folded < 0;
  });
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

QList<PlaylistEntry> toEntries(const OpenAPI::OAIPlaylistList &summary) {
  QList<PlaylistEntry> entries;
  entries.reserve(summary.getPlaylists().size());
  for (const OpenAPI::OAIPlaylist &value : summary.getPlaylists()) {
    PlaylistEntry entry;
    entry.name = value.getName();
    entry.itemIds = value.getItemIds();
    entries.append(entry);
  }
  return entries;
}

PlaylistEntry toEntry(const OpenAPI::OAIPlaylist &value) {
  PlaylistEntry entry;
  entry.name = value.getName();
  entry.itemIds = value.getItemIds();
  return entry;
}

} // namespace

// Playlists live one file per list in the daemon, so every call here answers
// with whole playlists: the client replaces its copy instead of patching it.

void WatchlistClient::fetchPlaylists(std::function<void(bool success)> callback) {
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getPlaylists"), &OAIDefaultApi::getPlaylistsSignalFull,
      &OAIDefaultApi::getPlaylistsSignalErrorFull,
      [](OAIDefaultApi *api) { api->getPlaylists(); },
      [this, callback](const ApiCallResult &, const OAIPlaylistList &summary) {
        m_serverOnline = true;
        m_cachedPlaylists = toEntries(summary);
        emit playlistsUpdated();
        if (callback) {
          callback(true);
        }
      },
      [this, callback](const ApiCallResult &) {
        if (callback) {
          callback(false);
        }
      });
}

void WatchlistClient::createPlaylist(
    const QString &name, std::function<void(bool success, const QString &error)> completion) {
  OpenAPI::OAICreatePlaylistInput input;
  input.setName(name);
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("createPlaylist"), &OAIDefaultApi::createPlaylistSignalFull,
      &OAIDefaultApi::createPlaylistSignalErrorFull,
      [input](OAIDefaultApi *api) { api->createPlaylist(input); },
      [this, completion](const ApiCallResult &, const OAIPlaylist &created) {
        m_serverOnline = true;
        PlaylistEntry entry = toEntry(created);
        bool replaced = false;
        for (PlaylistEntry &existing : m_cachedPlaylists) {
          if (existing.name == entry.name) {
            existing = entry;
            replaced = true;
            break;
          }
        }
        if (!replaced) {
          m_cachedPlaylists.append(entry);
        }
        sortPlaylists(m_cachedPlaylists);
        emit playlistsUpdated();
        if (completion) {
          completion(true, QString());
        }
      },
      [this, completion](const ApiCallResult &result) {
        if (completion) {
          completion(false, failureMessage(result));
        }
      });
}

void WatchlistClient::deletePlaylist(
    const QString &name, std::function<void(bool success, const QString &error)> completion) {
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("deletePlaylist"), &OAIDefaultApi::deletePlaylistSignalFull,
      &OAIDefaultApi::deletePlaylistSignalErrorFull,
      [name](OAIDefaultApi *api) { api->deletePlaylist(name); },
      [this, name, completion](const ApiCallResult &) {
        m_serverOnline = true;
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
      [this, completion](const ApiCallResult &result) {
        if (completion) {
          completion(false, failureMessage(result));
        }
      });
}

void WatchlistClient::setPlaylistMembership(
    const QString &name, const QStringList &ids, bool present,
    std::function<void(bool success, const QString &error)> completion) {
  OpenAPI::OAISetPlaylistItemsInput input;
  input.setItemIds(ids);
  input.setPresent(present);
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("setPlaylistItems"),
      &OAIDefaultApi::setPlaylistItemsSignalFull,
      &OAIDefaultApi::setPlaylistItemsSignalErrorFull,
      [name, input](OAIDefaultApi *api) { api->setPlaylistItems(name, input); },
      [this, completion](const ApiCallResult &, const OAIPlaylist &updated) {
        m_serverOnline = true;
        bool replaced = false;
        for (PlaylistEntry &existing : m_cachedPlaylists) {
          if (existing.name == updated.getName()) {
            existing = toEntry(updated);
            replaced = true;
            break;
          }
        }
        if (!replaced) {
          m_cachedPlaylists.append(toEntry(updated));
        }
        sortPlaylists(m_cachedPlaylists);
        emit playlistsUpdated();
        if (completion) {
          completion(true, QString());
        }
      },
      [this, completion](const ApiCallResult &result) {
        if (completion) {
          completion(false, failureMessage(result));
        }
      });
}
