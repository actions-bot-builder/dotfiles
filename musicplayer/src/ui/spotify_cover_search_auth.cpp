#include "spotify_cover_search.h"

#include "spotify_cover_search_internal.h"

#include <common-qt/prelude.h>
#include <QMessageAuthenticationCode>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>


namespace {

constexpr char kWebPlayerPrefix[] = "https://open.spotifycdn.com/cdn/build/web-player/";

QString clientVersionFromHtml(const QString &html) {
  static const QRegularExpression tag(QStringLiteral(
      "<script id=\"appServerConfig\" type=\"text/plain\">([^<]+)</script>"));
  const QRegularExpressionMatch match = tag.match(html);
  if (!match.hasMatch()) {
    return {};
  }
  const QByteArray json = QByteArray::fromBase64(match.captured(1).trimmed().toLatin1());
  return QJsonDocument::fromJson(json).object().value(QStringLiteral("clientVersion")).toString();
}

QString webPlayerBundleUrl(const QString &html) {
  static const QRegularExpression link(
      QStringLiteral(R"(https://open\.spotifycdn\.com/cdn/build/web-player/web-player\.[0-9a-f]+\.js)"));
  const QRegularExpressionMatch match = link.match(html);
  return match.hasMatch() ? match.captured(0) : QString();
}

bool totpFromBundle(const QString &js, QString *secret, int *version) {
  static const QRegularExpression entry(QStringLiteral(
      R"(secret\s*:\s*["']([^"']+)["']\s*,?\s*version\s*:\s*(\d+))"));
  int newest = -1;
  QString found;
  auto matches = entry.globalMatch(js);
  while (matches.hasNext()) {
    const QRegularExpressionMatch match = matches.next();
    const int candidate = match.captured(2).toInt();
    if (candidate > newest) {
      newest = candidate;
      found = match.captured(1);
    }
  }
  if (newest < 0 || found.isEmpty()) {
    return false;
  }
  *secret = found;
  *version = newest;
  return true;
}

QString searchHashFromBundle(const QString &js) {
  static const QRegularExpression query(QStringLiteral(
      R"re("searchDesktop"\s*,\s*"query"\s*,\s*"([0-9a-f]{64})")re"));
  const QRegularExpressionMatch match = query.match(js);
  return match.hasMatch() ? match.captured(1) : QString();
}

QString artistOverviewHashFromBundle(const QString &js) {
  static const QRegularExpression query(QStringLiteral(
      R"re("queryArtistOverview"\s*,\s*"query"\s*,\s*"([0-9a-f]{64})")re"));
  const QRegularExpressionMatch match = query.match(js);
  return match.hasMatch() ? match.captured(1) : QString();
}

QStringList searchChunkCandidates(const QString &bundle) {
  const QString marker = QStringLiteral("\"xpui-routes-search\"");
  const int markerAt = bundle.indexOf(marker);
  if (markerAt < 0) {
    return {};
  }
  const int mapStart = bundle.lastIndexOf(QLatin1Char('{'), markerAt);
  const int mapEnd = bundle.indexOf(QLatin1Char('}'), markerAt);
  if (mapStart < 0 || mapEnd <= markerAt) {
    return {};
  }
  static const QRegularExpression nameEntry(
      QStringLiteral(R"((\d+)\s*:\s*"xpui-routes-search")"));
  const QRegularExpressionMatch name = nameEntry.match(bundle.mid(mapStart, mapEnd - mapStart));
  if (!name.hasMatch()) {
    return {};
  }
  const QString id = name.captured(1);
  const QRegularExpression hashEntry(
      QStringLiteral(R"re((?:^|[,{])\s*%1\s*:\s*"([0-9a-f]{8,})")re").arg(id));
  QStringList urls;
  auto hashes = hashEntry.globalMatch(bundle);
  while (hashes.hasNext()) {
    const QString hash = hashes.next().captured(1);
    urls.append(QString::fromLatin1(kWebPlayerPrefix) + QStringLiteral("xpui-routes-search.") +
                hash + QStringLiteral(".js"));
  }
  urls.removeDuplicates();
  return urls;
}

QString totpCode(const QString &secret) {
  QByteArray key;
  key.reserve(secret.size() * 2);
  for (int i = 0; i < secret.size(); ++i) {
    // Spotify obfuscates the key as decimal ASCII codes with a rolling XOR.
    key += QByteArray::number(secret.at(i).unicode() ^ ((i % 33) + 9));
  }

  quint64 counter = QDateTime::currentSecsSinceEpoch() / 30;
  QByteArray message(8, '\0');
  for (int i = 7; i >= 0; --i) {
    message[i] = static_cast<char>(counter & 0xff);
    counter >>= 8;
  }

  const QByteArray digest =
      QMessageAuthenticationCode::hash(message, key, QCryptographicHash::Sha1);
  const int offset = digest.at(digest.size() - 1) & 0x0f;
  const quint32 binary = (static_cast<quint8>(digest.at(offset)) << 24) |
                         (static_cast<quint8>(digest.at(offset + 1)) << 16) |
                         (static_cast<quint8>(digest.at(offset + 2)) << 8) |
                         static_cast<quint8>(digest.at(offset + 3));
  return QString::number((binary & 0x7fffffff) % 1000000).rightJustified(6, QLatin1Char('0'));
}

} // namespace

void SpotifyCoverSearch::initialize() {
  if (m_initializing) {
    return;
  }
  m_initializing = true;
  if (m_clientVersion.isEmpty() || m_searchHash.isEmpty() || m_totpSecret.isEmpty()) {
    fetchHome();
  } else {
    fetchToken();
  }
}

void SpotifyCoverSearch::fetchHome() {
  QNetworkReply *reply = get(QUrl(QStringLiteral("https://open.spotify.com/")));
  connect(reply, &QNetworkReply::finished, this, [this, reply]() {
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
      fail(QStringLiteral("Spotify search is unavailable: %1").arg(reply->errorString()));
      return;
    }
    const QString html = QString::fromUtf8(reply->readAll());
    m_clientVersion = clientVersionFromHtml(html);
    const QString bundle = webPlayerBundleUrl(html);
    if (m_clientVersion.isEmpty() || bundle.isEmpty()) {
      fail(QStringLiteral("Spotify's web player configuration could not be read."));
      return;
    }
    fetchWebPlayer(bundle);
  });
}

void SpotifyCoverSearch::fetchWebPlayer(const QString &url) {
  QNetworkReply *reply = get(QUrl(url));
  connect(reply, &QNetworkReply::finished, this, [this, reply]() {
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
      fail(QStringLiteral("Spotify's web player bundle could not be downloaded."));
      return;
    }
    const QString js = QString::fromUtf8(reply->readAll());
    if (!totpFromBundle(js, &m_totpSecret, &m_totpVersion)) {
      fail(QStringLiteral("Spotify's token signature could not be found."));
      return;
    }
    m_searchHash = searchHashFromBundle(js);
    const QString overviewHash = artistOverviewHashFromBundle(js);
    if (!overviewHash.isEmpty()) {
      m_artistOverviewHash = overviewHash;
    }
    if (!m_searchHash.isEmpty()) {
      fetchToken();
      return;
    }
    m_chunkCandidates = searchChunkCandidates(js);
    m_chunkIndex = 0;
    if (m_chunkCandidates.isEmpty()) {
      fail(QStringLiteral("Spotify's search query could not be found."));
      return;
    }
    fetchSearchChunk();
  });
}

void SpotifyCoverSearch::fetchSearchChunk() {
  if (m_chunkIndex >= m_chunkCandidates.size()) {
    fail(QStringLiteral("Spotify's search query could not be found."));
    return;
  }
  const QString url = m_chunkCandidates.at(m_chunkIndex++);
  QNetworkReply *reply = get(QUrl(url));
  connect(reply, &QNetworkReply::finished, this, [this, reply]() {
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
      fetchSearchChunk();
      return;
    }
    m_searchHash = searchHashFromBundle(QString::fromUtf8(reply->readAll()));
    if (m_searchHash.isEmpty()) {
      fetchSearchChunk();
      return;
    }
    fetchToken();
  });
}

void SpotifyCoverSearch::fetchToken() {
  const QString code = totpCode(m_totpSecret);
  if (code.isEmpty()) {
    fail(QStringLiteral("Spotify's token signature could not be generated."));
    return;
  }

  QUrl url(QStringLiteral("https://open.spotify.com/api/token"));
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("reason"), QStringLiteral("init"));
  query.addQueryItem(QStringLiteral("productType"), QStringLiteral("web-player"));
  query.addQueryItem(QStringLiteral("totp"), code);
  query.addQueryItem(QStringLiteral("totpServer"), code);
  query.addQueryItem(QStringLiteral("totpVer"), QString::number(m_totpVersion));
  url.setQuery(query);

  QNetworkReply *reply = get(url);
  connect(reply, &QNetworkReply::finished, this, [this, reply]() {
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
      fail(QStringLiteral("Spotify did not issue an anonymous token."));
      return;
    }
    const QJsonObject body = QJsonDocument::fromJson(reply->readAll()).object();
    m_accessToken = body.value(QStringLiteral("accessToken")).toString();
    m_clientId = body.value(QStringLiteral("clientId")).toString();
    m_tokenExpiryMs =
        static_cast<qint64>(body.value(QStringLiteral("accessTokenExpirationTimestampMs")).toDouble());
    if (m_accessToken.isEmpty() || m_clientId.isEmpty()) {
      fail(QStringLiteral("Spotify did not issue an anonymous token."));
      return;
    }
    fetchClientToken();
  });
}

void SpotifyCoverSearch::fetchClientToken() {
  QJsonObject device{
      {QStringLiteral("device_brand"), QStringLiteral("unknown")},
      {QStringLiteral("device_model"), QStringLiteral("unknown")},
      {QStringLiteral("os"), QStringLiteral("linux")},
      {QStringLiteral("os_version"), QSysInfo::kernelVersion()},
      {QStringLiteral("device_id"), QJsonValue::Null},
      {QStringLiteral("device_type"), QStringLiteral("computer")},
  };
  QJsonObject clientData{
      {QStringLiteral("client_version"), m_clientVersion},
      {QStringLiteral("client_id"), m_clientId},
      {QStringLiteral("js_sdk_data"), device},
  };
  const QJsonObject body{{QStringLiteral("client_data"), clientData}};

  const QList<QPair<QByteArray, QByteArray>> headers{
      {"accept", "application/json"},
      {"content-type", "application/json"},
  };
  QNetworkReply *reply = postJson(QUrl(QStringLiteral("https://clienttoken.spotify.com/v1/clienttoken")),
                                  QJsonDocument(body).toJson(QJsonDocument::Compact), headers);
  connect(reply, &QNetworkReply::finished, this, [this, reply]() {
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
      fail(QStringLiteral("Spotify did not issue a client token."));
      return;
    }
    m_clientToken = QJsonDocument::fromJson(reply->readAll())
                        .object()
                        .value(QStringLiteral("granted_token"))
                        .toObject()
                        .value(QStringLiteral("token"))
                        .toString();
    if (m_clientToken.isEmpty()) {
      fail(QStringLiteral("Spotify did not issue a client token."));
      return;
    }
    m_ready = true;
    finishInitialization();
  });
}

void SpotifyCoverSearch::finishInitialization() {
  m_initializing = false;
  if (m_matchMode && (m_pendingMatchDone || m_pendingArtistsMatchDone)) {
    runArtistMatch();
  } else if (m_pendingDone || m_pendingArtistDone) {
    runSearch();
  }
}

void SpotifyCoverSearch::fail(const QString &error) {
  m_initializing = false;
  m_ready = false;
  resetCredentials();
  finishWithError(error);
}

void SpotifyCoverSearch::finishWithError(const QString &error) {
  if (m_matchMode) {
    if (m_matchAllMode) {
      auto callback = std::move(m_pendingArtistsMatchDone);
      if (callback) {
        callback({}, error);
      }
      return;
    }
    auto callback = std::move(m_pendingMatchDone);
    if (callback) {
      callback(ArtistMatchResult{}, error);
    }
    return;
  }
  if (m_artistSearch) {
    auto callback = std::move(m_pendingArtistDone);
    if (callback) {
      callback({}, error);
    }
    return;
  }
  auto callback = std::move(m_pendingDone);
  if (callback) {
    callback({}, error);
  }
}

void SpotifyCoverSearch::resetCredentials() {
  m_ready = false;
  m_accessToken.clear();
  m_clientToken.clear();
  m_clientId.clear();
  m_tokenExpiryMs = 0;
}

QNetworkReply *SpotifyCoverSearch::get(const QUrl &url) {
  return m_network->get(makeRequest(url));
}

QNetworkReply *SpotifyCoverSearch::postJson(
    const QUrl &url, const QByteArray &body,
    const QList<QPair<QByteArray, QByteArray>> &headers) {
  QNetworkRequest request = makeRequest(url);
  request.setHeader(QNetworkRequest::ContentTypeHeader,
                    QStringLiteral("application/json;charset=UTF-8"));
  for (const auto &header : headers) {
    request.setRawHeader(header.first, header.second);
  }
  return m_network->post(request, body);
}
