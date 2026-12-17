#include "spotify_cover_search.h"
#include <common-qt/prelude.h>

#include "spotify_cover_search_internal.h"
#include "config.h"

#include <QMessageAuthenticationCode>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

#include <climits>
#include <cstdlib>

namespace {

constexpr int kThumbnailTargetHeight = 300;

QString normalizeComparableTitle(const QString &raw) {
  QString cleaned;
  int depth = 0;
  for (const QChar ch : raw) {
    if (ch == QLatin1Char('(') || ch == QLatin1Char('[')) {
      ++depth;
      continue;
    }
    if (ch == QLatin1Char(')') || ch == QLatin1Char(']')) {
      depth = qMax(0, depth - 1);
      continue;
    }
    if (depth == 0) {
      cleaned.append(ch.isLetterOrNumber() ? ch : QLatin1Char(' '));
    }
  }
  return cleaned.simplified().toCaseFolded();
}

QStringList artistNames(const QJsonObject &track) {
  QStringList names;
  for (const QJsonValue &value :
       track.value(QStringLiteral("artists")).toObject().value(QStringLiteral("items")).toArray()) {
    const QString name = value.toObject()
                             .value(QStringLiteral("profile"))
                             .toObject()
                             .value(QStringLiteral("name"))
                             .toString()
                             .trimmed();
    if (!name.isEmpty()) {
      names.append(name);
    }
  }
  return names;
}

constexpr int kArtistAvatarPx = 64;

QString artistImageUrl(const QJsonObject &artist) {
  const QJsonArray sources = artist.value(QStringLiteral("visuals"))
                                 .toObject()
                                 .value(QStringLiteral("avatarImage"))
                                 .toObject()
                                 .value(QStringLiteral("sources"))
                                 .toArray();
  QString imageUrl;
  int bestSide = 0;
  for (const auto &value : sources) {
    const QJsonObject source = value.toObject();
    const QString url = source.value(QStringLiteral("url")).toString();
    const int side = std::max(source.value(QStringLiteral("width")).toInt(),
                              source.value(QStringLiteral("height")).toInt());
    if (url.isEmpty()) {
      continue;
    }
    if (imageUrl.isEmpty() || std::abs(side - kArtistAvatarPx) <
                                  std::abs(bestSide - kArtistAvatarPx)) {
      imageUrl = url;
      bestSide = side;
    }
  }
  return imageUrl;
}

QString artistProfileUrl(const QJsonObject &artist, const QString &spotifyId) {
  const QJsonArray urls = artist.value(QStringLiteral("externalUrls"))
                              .toObject()
                              .value(QStringLiteral("items"))
                              .toArray();
  for (const auto &value : urls) {
    const QString url = value.toObject().value(QStringLiteral("url")).toString();
    if (url.startsWith(QStringLiteral("https://open.spotify.com/artist/"))) {
      return url;
    }
  }
  return QStringLiteral("https://open.spotify.com/artist/") + spotifyId;
}

QJsonObject searchItemData(const QJsonValue &value) {
  QJsonObject item = value.toObject();
  if (item.value(QStringLiteral("data")).isObject()) {
    return item.value(QStringLiteral("data")).toObject();
  }
  for (const QString &key : item.keys()) {
    const QJsonObject nested = item.value(key).toObject();
    if (nested.value(QStringLiteral("data")).isObject()) {
      return nested.value(QStringLiteral("data")).toObject();
    }
  }
  return item;
}

QJsonObject searchFromPayload(const QByteArray &payload) {
  QJsonObject root = QJsonDocument::fromJson(payload).object();
  if (root.value(QStringLiteral("data")).isObject()) {
    root = root.value(QStringLiteral("data")).toObject();
  }
  QJsonObject search = root.value(QStringLiteral("searchV2")).toObject();
  if (search.isEmpty()) {
    search = root.value(QStringLiteral("search")).toObject();
  }
  return search;
}

QJsonArray searchTrackItems(const QJsonObject &search) {
  QJsonArray items =
      search.value(QStringLiteral("tracksV2")).toObject().value(QStringLiteral("items")).toArray();
  if (items.isEmpty()) {
    items =
        search.value(QStringLiteral("tracks")).toObject().value(QStringLiteral("items")).toArray();
  }
  return items;
}

QJsonObject searchTrackObject(const QJsonValue &value) {
  QJsonObject track =
      value.toObject().value(QStringLiteral("item")).toObject().value(QStringLiteral("data")).toObject();
  if (track.isEmpty()) {
    track = searchItemData(value);
  }
  return track;
}

} // namespace

QNetworkRequest makeRequest(const QUrl &url) {
  QNetworkRequest request(url);
  request.setHeader(QNetworkRequest::UserAgentHeader, QString::fromLatin1(kUserAgent));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setTransferTimeout(15000);
  return request;
}

SpotifyCoverSearch::SpotifyCoverSearch(QNetworkAccessManager *network, QObject *parent)
    : QObject(parent), m_network(network) {}

void SpotifyCoverSearch::search(const QString &term, int limit, Done done) {
  m_artistSearch = false;
  m_matchMode = false;
  m_matchAllMode = false;
  m_searchTerm = term.trimmed();
  m_searchLimit = qBound(1, limit, 50);
  m_searchId += 1;
  m_retried = false;
  m_pendingDone = std::move(done);
  m_pendingArtistDone = {};
  m_pendingMatchDone = {};
  m_pendingArtistsMatchDone = {};

  if (m_searchTerm.isEmpty()) {
    auto callback = std::move(m_pendingDone);
    if (callback) {
      callback({}, QString());
    }
    return;
  }
  if (m_ready && m_tokenExpiryMs > QDateTime::currentMSecsSinceEpoch() + 60000) {
    runSearch();
    return;
  }
  resetCredentials();
  initialize();
}

void SpotifyCoverSearch::searchArtists(const QString &term, int limit, ArtistDone done) {
  m_artistSearch = true;
  m_matchMode = false;
  m_matchAllMode = false;
  m_searchTerm = term.trimmed();
  m_searchLimit = qBound(1, limit, 50);
  m_searchId += 1;
  m_retried = false;
  m_pendingArtistDone = std::move(done);
  m_pendingDone = {};
  m_pendingMatchDone = {};
  m_pendingArtistsMatchDone = {};

  if (m_searchTerm.isEmpty()) {
    auto callback = std::move(m_pendingArtistDone);
    if (callback) {
      callback({}, QString());
    }
    return;
  }
  if (m_ready && m_tokenExpiryMs > QDateTime::currentMSecsSinceEpoch() + 60000) {
    runSearch();
    return;
  }
  resetCredentials();
  initialize();
}

void SpotifyCoverSearch::matchArtistWithTrack(const QString &artistName,
                                              const QString &songTitle,
                                              ArtistMatchDone done) {
  m_artistSearch = false;
  m_matchMode = true;
  m_matchAllMode = false;
  m_matchArtist = artistName.trimmed();
  m_matchTitle = songTitle.trimmed();
  m_searchTerm = (m_matchArtist + QLatin1Char(' ') + m_matchTitle).trimmed();
  m_searchLimit = 20;
  m_searchId += 1;
  m_retried = false;
  m_pendingMatchDone = std::move(done);
  m_pendingDone = {};
  m_pendingArtistDone = {};
  m_pendingArtistsMatchDone = {};

  if (m_matchArtist.isEmpty() || m_matchTitle.isEmpty()) {
    auto callback = std::move(m_pendingMatchDone);
    if (callback) {
      callback(ArtistMatchResult{}, QString());
    }
    return;
  }
  if (m_ready && m_tokenExpiryMs > QDateTime::currentMSecsSinceEpoch() + 60000) {
    runArtistMatch();
    return;
  }
  resetCredentials();
  initialize();
}

void SpotifyCoverSearch::matchArtistsWithTrack(const QString &artistName,
                                               const QString &songTitle,
                                               ArtistsMatchDone done) {
  m_artistSearch = false;
  m_matchMode = true;
  m_matchAllMode = true;
  m_matchArtist = artistName.trimmed();
  m_matchTitle = songTitle.trimmed();
  m_searchTerm = (m_matchArtist + QLatin1Char(' ') + m_matchTitle).trimmed();
  m_searchLimit = 20;
  m_searchId += 1;
  m_retried = false;
  m_pendingArtistsMatchDone = std::move(done);
  m_pendingDone = {};
  m_pendingArtistDone = {};
  m_pendingMatchDone = {};

  if (m_matchTitle.isEmpty()) {
    auto callback = std::move(m_pendingArtistsMatchDone);
    if (callback) {
      callback({}, QString());
    }
    return;
  }
  if (m_ready && m_tokenExpiryMs > QDateTime::currentMSecsSinceEpoch() + 60000) {
    runArtistMatch();
    return;
  }
  resetCredentials();
  initialize();
}

bool SpotifyCoverSearch::trackTitleMatches(const QString &spotifyTitle,
                                           const QString &localTitle) {
  const QString rawSpotify = spotifyTitle.trimmed().toCaseFolded();
  const QString rawLocal = localTitle.trimmed().toCaseFolded();
  if (rawSpotify.isEmpty() || rawLocal.isEmpty()) {
    return false;
  }
  if (rawSpotify == rawLocal) {
    return true;
  }
  const QString cleanSpotify = normalizeComparableTitle(spotifyTitle);
  const QString cleanLocal = normalizeComparableTitle(localTitle);
  return !cleanSpotify.isEmpty() && !cleanLocal.isEmpty() && cleanSpotify == cleanLocal;
}

bool SpotifyCoverSearch::artistNameMatches(const QString &spotifyArtistName,
                                           const QString &localArtistName) {
  const QString a = spotifyArtistKey(spotifyArtistName);
  const QString b = spotifyArtistKey(localArtistName);
  if (a.isEmpty() || b.isEmpty()) {
    return false;
  }
  if (a == b) {
    return true;
  }
  const QString cleanA = normalizeComparableTitle(spotifyArtistName);
  const QString cleanB = normalizeComparableTitle(localArtistName);
  return !cleanA.isEmpty() && !cleanB.isEmpty() && cleanA == cleanB;
}

SpotifyCoverSearch::ArtistMatchResult
SpotifyCoverSearch::matchArtistInSearchPayload(const QByteArray &payload,
                                               const QString &artistName,
                                               const QString &songTitle) {
  const QJsonObject search = searchFromPayload(payload);
  const QList<ArtistResult> artists = parseArtistResults(payload);
  QHash<QString, ArtistResult> artistById;
  for (const ArtistResult &artist : artists) {
    artistById.insert(artist.spotifyId, artist);
  }

  for (const QJsonValue &value : searchTrackItems(search)) {
    const QJsonObject track = searchTrackObject(value);
    const QString trackName = track.value(QStringLiteral("name")).toString().trimmed();
    if (!trackTitleMatches(trackName, songTitle)) {
      continue;
    }
    const QJsonArray trackArtists =
        track.value(QStringLiteral("artists")).toObject().value(QStringLiteral("items")).toArray();
    for (const QJsonValue &artistValue : trackArtists) {
      const QJsonObject artistObj = artistValue.toObject();
      const QString candidateName =
          artistObj.value(QStringLiteral("profile")).toObject().value(QStringLiteral("name")).toString().trimmed();
      const QString uri = artistObj.value(QStringLiteral("uri")).toString();
      const QString spotifyId = uri.section(QLatin1Char(':'), -1).trimmed();
      if (spotifyId.isEmpty() || !artistNameMatches(candidateName, artistName)) {
        continue;
      }
      const ArtistResult fromArtists = artistById.value(spotifyId);
      return ArtistMatchResult{
          true,
          spotifyId,
          candidateName,
          fromArtists.url.isEmpty() ? QStringLiteral("https://open.spotify.com/artist/") + spotifyId
                                    : fromArtists.url,
          fromArtists.imageUrl,
          QString(),
      };
    }
  }

  return {};
}

QList<SpotifyCoverSearch::ArtistMatchResult>
SpotifyCoverSearch::matchArtistsInSearchPayload(const QByteArray &payload,
                                                const QString &artistName,
                                                const QString &songTitle) {
  const QJsonObject search = searchFromPayload(payload);
  const QList<ArtistResult> artists = parseArtistResults(payload);
  QHash<QString, ArtistResult> artistById;
  for (const ArtistResult &artist : artists) {
    artistById.insert(artist.spotifyId, artist);
  }

  const QString wantedArtist = artistName.trimmed();
  QList<ArtistMatchResult> matches;
  QSet<QString> seen;
  for (const QJsonValue &value : searchTrackItems(search)) {
    const QJsonObject track = searchTrackObject(value);
    const QString trackName = track.value(QStringLiteral("name")).toString().trimmed();
    if (!trackTitleMatches(trackName, songTitle)) {
      continue;
    }

    QList<QPair<QString, QString>> credited;
    QStringList creditedNames;
    const QJsonArray trackArtists =
        track.value(QStringLiteral("artists")).toObject().value(QStringLiteral("items")).toArray();
    for (const QJsonValue &artistValue : trackArtists) {
      const QJsonObject artistObj = artistValue.toObject();
      const QString candidateName =
          artistObj.value(QStringLiteral("profile")).toObject().value(QStringLiteral("name")).toString().trimmed();
      const QString uri = artistObj.value(QStringLiteral("uri")).toString();
      const QString spotifyId = uri.section(QLatin1Char(':'), -1).trimmed();
      if (candidateName.isEmpty() || spotifyId.isEmpty()) {
        continue;
      }
      credited.append({spotifyId, candidateName});
      creditedNames.append(candidateName);
    }

    // The search also returns other artists' songs under the same title, so a
    // title match alone proves nothing. Only a track whose credits name this
    // artist is this artist's track; anything else is someone else's song and
    // must not be offered as a match.
    const QString trackLabel =
        creditedNames.join(QStringLiteral(", ")) + QStringLiteral(" - ") + trackName;
    if (!wantedArtist.isEmpty() &&
        !trackLabel.contains(wantedArtist, Qt::CaseInsensitive)) {
      continue;
    }

    for (const auto &[spotifyId, candidateName] : credited) {
      if (seen.contains(spotifyId)) {
        continue;
      }
      seen.insert(spotifyId);
      const ArtistResult fromArtists = artistById.value(spotifyId);
      matches.append(ArtistMatchResult{
          true,
          spotifyId,
          candidateName,
          fromArtists.url.isEmpty() ? QStringLiteral("https://open.spotify.com/artist/") + spotifyId
                                    : fromArtists.url,
          fromArtists.imageUrl,
          trackLabel,
      });
    }
  }

  // A featured artist is credited on the same track, but the row that carries
  // the name the user searched for is the one they are after.
  if (!wantedArtist.isEmpty()) {
    std::stable_sort(matches.begin(), matches.end(),
                     [&wantedArtist](const ArtistMatchResult &lhs, const ArtistMatchResult &rhs) {
                       return lhs.name.contains(wantedArtist, Qt::CaseInsensitive) &&
                              !rhs.name.contains(wantedArtist, Qt::CaseInsensitive);
                     });
  }
  return matches;
}

bool SpotifyCoverSearch::artistOverviewHasTrackTitle(const QByteArray &payload,
                                                     const QString &songTitle,
                                                     QString *imageUrl) {
  const QJsonObject root = QJsonDocument::fromJson(payload).object();
  QJsonObject data = root.value(QStringLiteral("data")).toObject();
  if (data.isEmpty()) {
    data = root;
  }
  const QJsonObject artist = data.value(QStringLiteral("artistUnion")).toObject();
  if (artist.isEmpty()) {
    return false;
  }
  if (imageUrl) {
    *imageUrl = artistImageUrl(artist);
  }

  const QJsonObject discography = artist.value(QStringLiteral("discography")).toObject();
  for (const QJsonValue &item : discography.value(QStringLiteral("topTracks")).toObject().value(QStringLiteral("items")).toArray()) {
    const QString name = item.toObject().value(QStringLiteral("track")).toObject().value(QStringLiteral("name")).toString();
    if (trackTitleMatches(name, songTitle)) {
      return true;
    }
  }
  for (const QJsonValue &item : discography.value(QStringLiteral("popularReleasesAlbums")).toObject().value(QStringLiteral("items")).toArray()) {
    if (trackTitleMatches(item.toObject().value(QStringLiteral("name")).toString(), songTitle)) {
      return true;
    }
  }
  for (const char *section : {"albums", "singles", "compilations"}) {
    const QJsonArray groups = discography.value(QLatin1String(section)).toObject().value(QStringLiteral("items")).toArray();
    for (const QJsonValue &group : groups) {
      const QJsonArray releases = group.toObject().value(QStringLiteral("releases")).toObject().value(QStringLiteral("items")).toArray();
      for (const QJsonValue &release : releases) {
        if (trackTitleMatches(release.toObject().value(QStringLiteral("name")).toString(), songTitle)) {
          return true;
        }
      }
    }
  }
  return false;
}

QList<SpotifyCoverSearch::ArtistResult>
SpotifyCoverSearch::parseArtistResults(const QByteArray &payload) {
  QJsonObject root = QJsonDocument::fromJson(payload).object();
  if (root.value(QStringLiteral("data")).isObject()) {
    root = root.value(QStringLiteral("data")).toObject();
  }
  QJsonObject search = root.value(QStringLiteral("searchV2")).toObject();
  if (search.isEmpty()) {
    search = root.value(QStringLiteral("search")).toObject();
  }

  QJsonArray items = search.value(QStringLiteral("artists")).toObject()
                         .value(QStringLiteral("items"))
                         .toArray();
  if (items.isEmpty()) {
    items = search.value(QStringLiteral("artistsV2")).toObject()
                .value(QStringLiteral("items"))
                .toArray();
  }

  QList<ArtistResult> results;
  QSet<QString> seen;
  for (const auto &value : items) {
    const QJsonObject artist = searchItemData(value);
    const QString name = artist.value(QStringLiteral("profile"))
                             .toObject()
                             .value(QStringLiteral("name"))
                             .toString()
                             .trimmed();
    const QString uri = artist.value(QStringLiteral("uri")).toString();
    const QString spotifyId = uri.section(QLatin1Char(':'), -1).trimmed();
    if (name.isEmpty() || spotifyId.isEmpty() || seen.contains(spotifyId)) {
      continue;
    }
    seen.insert(spotifyId);
    results.append({spotifyId, artistProfileUrl(artist, spotifyId),
                    artistImageUrl(artist), name});
  }
  return results;
}

void SpotifyCoverSearch::fetchArtistOverview(
    const QString &spotifyId,
    std::function<void(const QByteArray &body, const QString &error)> done) {
  const QString hash =
      m_artistOverviewHash.isEmpty() ? QString::fromLatin1(kFallbackArtistOverviewHash)
                                     : m_artistOverviewHash;
  const QJsonObject variables{
      {QStringLiteral("uri"), QStringLiteral("spotify:artist:") + spotifyId},
      {QStringLiteral("locale"), QString()},
      {QStringLiteral("preReleaseV2"), false},
      {QStringLiteral("includeMusicVideoPreviews"), false},
  };
  const QJsonObject payload{
      {QStringLiteral("variables"), variables},
      {QStringLiteral("operationName"), QStringLiteral("queryArtistOverview")},
      {QStringLiteral("extensions"),
       QJsonObject{{QStringLiteral("persistedQuery"),
                    QJsonObject{{QStringLiteral("version"), 1},
                                {QStringLiteral("sha256Hash"), hash}}}}},
  };
  const QList<QPair<QByteArray, QByteArray>> headers{
      {"accept", "application/json"},
      {"authorization", "Bearer " + m_accessToken.toUtf8()},
      {"client-token", m_clientToken.toUtf8()},
      {"spotify-app-version", m_clientVersion.toUtf8()},
      {"app-platform", "WebPlayer"},
      {"origin", "https://open.spotify.com"},
      {"referer", "https://open.spotify.com/"},
      {"accept-language", "en"},
  };
  QNetworkReply *reply = postJson(
      QUrl(QStringLiteral("https://api-partner.spotify.com/pathfinder/v2/query")),
      QJsonDocument(payload).toJson(QJsonDocument::Compact), headers);
  connect(reply, &QNetworkReply::finished, this, [reply, done = std::move(done)]() {
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
      done({}, reply->errorString());
      return;
    }
    done(reply->readAll(), QString());
  });
}

void SpotifyCoverSearch::verifyArtistCandidates(QList<ArtistResult> candidates, int index,
                                                const QString &songTitle, quint64 id,
                                                ArtistMatchDone done) {
  if (id != m_searchId) {
    return;
  }
  if (index >= candidates.size()) {
    if (done) {
      done(ArtistMatchResult{}, QString());
    }
    return;
  }
  const ArtistResult candidate = candidates.at(index);
  fetchArtistOverview(
      candidate.spotifyId,
      [this, candidates = std::move(candidates), index, songTitle, id, candidate,
       done = std::move(done)](const QByteArray &body, const QString &) mutable {
        if (id != m_searchId) {
          return;
        }
        QString overviewImage;
        if (!body.isEmpty() && artistOverviewHasTrackTitle(body, songTitle, &overviewImage)) {
          if (done) {
            done(ArtistMatchResult{true, candidate.spotifyId, candidate.name, candidate.url,
                                   overviewImage.isEmpty() ? candidate.imageUrl : overviewImage,
                                   QString()},
                 QString());
          }
          return;
        }
        verifyArtistCandidates(std::move(candidates), index + 1, songTitle, id, std::move(done));
      });
}

void SpotifyCoverSearch::runArtistMatch() {
  if (!m_pendingMatchDone && !m_pendingArtistsMatchDone) {
    return;
  }
  const quint64 id = m_searchId;
  const QString artistName = m_matchArtist;
  const QString songTitle = m_matchTitle;
  const QJsonObject variables{
      {QStringLiteral("searchTerm"), m_searchTerm},
      {QStringLiteral("offset"), 0},
      {QStringLiteral("limit"), m_searchLimit},
      {QStringLiteral("numberOfTopResults"), 5},
      {QStringLiteral("includeAudiobooks"), false},
      {QStringLiteral("includeArtistHasConcertsField"), false},
      {QStringLiteral("includePreReleases"), false},
      {QStringLiteral("includeAlbumPreReleases"), false},
      {QStringLiteral("includeAuthors"), false},
      {QStringLiteral("includeEpisodeContentRatingsV2"), false},
      {QStringLiteral("isPrefix"), QJsonValue::Null},
      {QStringLiteral("sectionFilters"), QJsonArray{QStringLiteral("GENERIC")}},
  };
  const QJsonObject payload{
      {QStringLiteral("variables"), variables},
      {QStringLiteral("operationName"), QStringLiteral("searchDesktop")},
      {QStringLiteral("extensions"),
       QJsonObject{{QStringLiteral("persistedQuery"),
                    QJsonObject{{QStringLiteral("version"), 1},
                                {QStringLiteral("sha256Hash"), m_searchHash}}}}},
  };
  const QList<QPair<QByteArray, QByteArray>> headers{
      {"accept", "application/json"},
      {"authorization", "Bearer " + m_accessToken.toUtf8()},
      {"client-token", m_clientToken.toUtf8()},
      {"spotify-app-version", m_clientVersion.toUtf8()},
      {"app-platform", "WebPlayer"},
      {"origin", "https://open.spotify.com"},
      {"referer", "https://open.spotify.com/"},
      {"accept-language", "en"},
  };

  QNetworkReply *reply = postJson(
      QUrl(QStringLiteral("https://api-partner.spotify.com/pathfinder/v2/query")),
      QJsonDocument(payload).toJson(QJsonDocument::Compact), headers);
  connect(reply, &QNetworkReply::finished, this, [this, reply, id, artistName, songTitle]() {
    reply->deleteLater();
    if (id != m_searchId) {
      return;
    }
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool authFailure = status == 401 || status == 403;
    if (reply->error() != QNetworkReply::NoError) {
      if (authFailure && !m_retried) {
        m_retried = true;
        resetCredentials();
        initialize();
        return;
      }
      finishWithError(QStringLiteral("Spotify search failed: %1").arg(reply->errorString()));
      return;
    }

    const QByteArray body = reply->readAll();
    const QJsonObject document = QJsonDocument::fromJson(body).object();
    if (!document.value(QStringLiteral("data")).isObject()) {
      if (!m_retried) {
        m_retried = true;
        m_searchHash.clear();
        resetCredentials();
        initialize();
        return;
      }
      finishWithError(QStringLiteral("Spotify returned no search results."));
      return;
    }

    if (m_matchAllMode) {
      QList<ArtistMatchResult> matches =
          matchArtistsInSearchPayload(body, artistName, songTitle);
      auto callback = std::move(m_pendingArtistsMatchDone);
      if (!matches.isEmpty()) {
        if (callback) {
          callback(std::move(matches), QString());
        }
        return;
      }

      QList<ArtistResult> candidates;
      for (const ArtistResult &candidate : parseArtistResults(body)) {
        if (artistNameMatches(candidate.name, artistName)) {
          candidates.append(candidate);
          if (candidates.size() >= 3) {
            break;
          }
        }
      }
      if (!candidates.isEmpty()) {
        verifyArtistCandidates(
            std::move(candidates), 0, songTitle, id,
            [callback = std::move(callback)](const ArtistMatchResult &match,
                                             const QString &error) mutable {
              QList<ArtistMatchResult> found;
              if (match.found) {
                found.append(match);
              }
              if (callback) {
                callback(std::move(found), error);
              }
            });
        return;
      }
      if (callback) {
        callback({}, QString());
      }
      return;
    }

    ArtistMatchResult match = matchArtistInSearchPayload(body, artistName, songTitle);
    if (match.found) {
      auto callback = std::move(m_pendingMatchDone);
      if (!match.imageUrl.isEmpty()) {
        if (callback) {
          callback(match, QString());
        }
        return;
      }
      fetchArtistOverview(
          match.spotifyId,
          [id, match, callback = std::move(callback)](const QByteArray &overviewBody,
                                                      const QString &) mutable {
            if (!overviewBody.isEmpty()) {
              QString img;
              artistOverviewHasTrackTitle(overviewBody, QString(), &img);
              if (!img.isEmpty()) {
                match.imageUrl = img;
              }
            }
            Q_UNUSED(id);
            if (callback) {
              callback(match, QString());
            }
          });
      return;
    }

    QList<ArtistResult> candidates;
    for (const ArtistResult &candidate : parseArtistResults(body)) {
      if (artistNameMatches(candidate.name, artistName)) {
        candidates.append(candidate);
        if (candidates.size() >= 3) {
          break;
        }
      }
    }
    auto callback = std::move(m_pendingMatchDone);
    if (!candidates.isEmpty()) {
      verifyArtistCandidates(std::move(candidates), 0, songTitle, id, std::move(callback));
      return;
    }
    if (callback) {
      callback(ArtistMatchResult{}, QString());
    }
  });
}

void SpotifyCoverSearch::runSearch() {
  if (!m_pendingDone && !m_pendingArtistDone) {
    return;
  }
  const quint64 id = m_searchId;
  const QJsonObject variables{
      {QStringLiteral("searchTerm"), m_searchTerm},
      {QStringLiteral("offset"), 0},
      {QStringLiteral("limit"), m_searchLimit},
      {QStringLiteral("numberOfTopResults"), 5},
      {QStringLiteral("includeAudiobooks"), false},
      {QStringLiteral("includeArtistHasConcertsField"), false},
      {QStringLiteral("includePreReleases"), false},
      {QStringLiteral("includeAlbumPreReleases"), false},
      {QStringLiteral("includeAuthors"), false},
      {QStringLiteral("includeEpisodeContentRatingsV2"), false},
      {QStringLiteral("isPrefix"), QJsonValue::Null},
      {QStringLiteral("sectionFilters"), QJsonArray{QStringLiteral("GENERIC")}},
  };
  const QJsonObject payload{
      {QStringLiteral("variables"), variables},
      {QStringLiteral("operationName"), QStringLiteral("searchDesktop")},
      {QStringLiteral("extensions"),
       QJsonObject{{QStringLiteral("persistedQuery"),
                    QJsonObject{{QStringLiteral("version"), 1},
                                {QStringLiteral("sha256Hash"), m_searchHash}}}}},
  };
  const QList<QPair<QByteArray, QByteArray>> headers{
      {"accept", "application/json"},
      {"authorization", "Bearer " + m_accessToken.toUtf8()},
      {"client-token", m_clientToken.toUtf8()},
      {"spotify-app-version", m_clientVersion.toUtf8()},
      {"app-platform", "WebPlayer"},
      {"origin", "https://open.spotify.com"},
      {"referer", "https://open.spotify.com/"},
      {"accept-language", "en"},
  };

  QNetworkReply *reply = postJson(
      QUrl(QStringLiteral("https://api-partner.spotify.com/pathfinder/v2/query")),
      QJsonDocument(payload).toJson(QJsonDocument::Compact), headers);
  connect(reply, &QNetworkReply::finished, this, [this, reply, id]() {
    reply->deleteLater();
    if (id != m_searchId) {
      return;
    }

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool authFailure = status == 401 || status == 403;
    if (reply->error() != QNetworkReply::NoError) {
      if (authFailure && !m_retried) {
        m_retried = true;
        resetCredentials();
        initialize();
        return;
      }
      finishWithError(QStringLiteral("Spotify search failed: %1").arg(reply->errorString()));
      return;
    }

    const QByteArray body = reply->readAll();
    const QJsonObject document = QJsonDocument::fromJson(body).object();
    if (!document.value(QStringLiteral("data")).isObject()) {
      if (!m_retried) {
        m_retried = true;
        m_searchHash.clear();
        resetCredentials();
        initialize();
        return;
      }
      finishWithError(QStringLiteral("Spotify returned no search results."));
      return;
    }

    const QJsonObject search = document.value(QStringLiteral("data"))
                                   .toObject()
                                   .value(QStringLiteral("searchV2"))
                                   .toObject();
    if (m_artistSearch) {
      QList<ArtistResult> results = parseArtistResults(body);
      if (results.size() > m_searchLimit) {
        results = results.mid(0, m_searchLimit);
      }
      auto callback = std::move(m_pendingArtistDone);
      if (callback) {
        callback(results, QString());
      }
      return;
    }

    const QJsonArray items = search
                                 .value(QStringLiteral("tracksV2"))
                                 .toObject()
                                 .value(QStringLiteral("items"))
                                 .toArray();
    QList<Result> results;
    QSet<QString> seen;
    for (const QJsonValue &value : items) {
      const QJsonObject track =
          value.toObject().value(QStringLiteral("item")).toObject().value(QStringLiteral("data")).toObject();
      const QString title = track.value(QStringLiteral("name")).toString().trimmed();
      const QString key = track.value(QStringLiteral("uri")).toString();
      if (title.isEmpty() || key.isEmpty() || seen.contains(key)) {
        continue;
      }

      const QJsonObject album = track.value(QStringLiteral("albumOfTrack")).toObject();
      QString thumbnail;
      QString fullSize;
      int thumbnailDistance = INT_MAX;
      int fullHeight = 0;
      for (const QJsonValue &sourceValue :
           album.value(QStringLiteral("coverArt")).toObject().value(QStringLiteral("sources")).toArray()) {
        const QJsonObject source = sourceValue.toObject();
        const QString url = source.value(QStringLiteral("url")).toString();
        const int height = source.value(QStringLiteral("height")).toInt();
        if (url.isEmpty()) {
          continue;
        }
        if (height > fullHeight) {
          fullHeight = height;
          fullSize = url;
        }
        const int distance = qAbs(height - kThumbnailTargetHeight);
        if (distance < thumbnailDistance) {
          thumbnailDistance = distance;
          thumbnail = url;
        }
      }
      if (thumbnail.isEmpty()) {
        continue;
      }

      const QStringList artists = artistNames(track);
      const QString albumName = album.value(QStringLiteral("name")).toString().trimmed();
      seen.insert(key);
      Result result;
      result.key = key;
      result.thumbnailUrl = thumbnail;
      result.fullSizeUrl = fullSize.isEmpty() ? thumbnail : fullSize;
      result.label = artists.isEmpty()
                         ? title
                         : artists.join(QStringLiteral(", ")) + QStringLiteral(" - ") + title;
      result.tooltip = albumName.isEmpty() ? QStringLiteral("Spotify")
                                           : albumName + QStringLiteral(" · Spotify");
      results.append(result);
      if (results.size() >= m_searchLimit) {
        break;
      }
    }

    auto callback = std::move(m_pendingDone);
    if (callback) {
      callback(results, QString());
    }
  });
}
