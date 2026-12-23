#include "listenbrainz_scrobbler.h"

#include <common-qt/pending_network_tracker.h>

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkReply>
#include <QNetworkRequest>

namespace {

const QUrl kApiRootUrl(QStringLiteral("https://api.listenbrainz.org"));

QString userAgent() {
  QString version = QCoreApplication::applicationVersion();
  if (version.isEmpty()) {
    version = QStringLiteral("0.0.1");
  }
  return QStringLiteral("musicplayer/%1 (https://github.com/actions-bot-builder/dotfiles)")
      .arg(version);
}

QJsonObject trackMetadata(const TrackItem &track) {
  QJsonObject metadata{
      {QStringLiteral("artist_name"), track.artist.trimmed()},
      {QStringLiteral("track_name"), track.displayTitle().trimmed()},
  };
  if (!track.album.trimmed().isEmpty()) {
    metadata.insert(QStringLiteral("release_name"), track.album.trimmed());
  }

  QJsonObject additionalInfo{
      {QStringLiteral("media_player"), QStringLiteral("musicplayer")},
      {QStringLiteral("submission_client"), QStringLiteral("musicplayer")},
  };
  if (track.durationMs > 0) {
    additionalInfo.insert(QStringLiteral("duration_ms"),
                          static_cast<double>(track.durationMs));
  }
  if (track.trackNumber > 0) {
    additionalInfo.insert(QStringLiteral("tracknumber"), track.trackNumber);
  }
  metadata.insert(QStringLiteral("additional_info"), additionalInfo);
  return metadata;
}

} // namespace

ListenBrainzScrobbler::ListenBrainzScrobbler(QObject *parent)
    : ListenBrainzScrobbler(kApiRootUrl, parent) {}

ListenBrainzScrobbler::ListenBrainzScrobbler(const QUrl &apiRootUrl, QObject *parent)
    : QObject(parent), m_apiRootUrl(apiRootUrl) {
  // Shutdown waits on registered managers instead of dropping a listen in
  // flight when the window closes.
  CommonUi::PendingNetworkTracker::instance().registerManager(&m_network);
}

void ListenBrainzScrobbler::setCredentials(const QString &username, const QString &userToken) {
  m_username = username.trimmed();
  m_userToken = userToken.trimmed();
  emit authenticationChanged(isAuthenticated());
}

void ListenBrainzScrobbler::clearCredentials() {
  m_username.clear();
  m_userToken.clear();
  emit authenticationChanged(false);
}

QUrl ListenBrainzScrobbler::apiUrl(const QString &path) const {
  return m_apiRootUrl.resolved(QUrl(path));
}

void ListenBrainzScrobbler::validateToken(
    const QString &userToken,
    std::function<void(bool success, const QString &result)> callback) {
  const QString token = userToken.trimmed();
  if (token.isEmpty()) {
    if (callback) {
      callback(false, QStringLiteral("Enter a ListenBrainz user token."));
    }
    return;
  }

  QNetworkRequest request(apiUrl(QStringLiteral("/1/validate-token")));
  request.setHeader(QNetworkRequest::UserAgentHeader, userAgent());
  request.setRawHeader("Authorization", QByteArrayLiteral("Token ") + token.toUtf8());

  QNetworkReply *reply = m_network.get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply, token, callback]() {
    const QByteArray response = reply->readAll();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError networkError = reply->error();
    const QString networkErrorText = reply->errorString();
    reply->deleteLater();

    if (networkError != QNetworkReply::NoError || status != 200) {
      const QString message = networkError != QNetworkReply::NoError
                                  ? networkErrorText
                                  : QStringLiteral("ListenBrainz token check failed (HTTP %1).")
                                        .arg(status);
      if (callback) {
        callback(false, message);
      }
      return;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(response, &parseError);
    const QJsonObject object = document.object();
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
      if (callback) {
        callback(false, QStringLiteral("ListenBrainz returned an unexpected response."));
      }
      return;
    }
    if (!object.value(QStringLiteral("valid")).toBool()) {
      if (callback) {
        callback(false, QStringLiteral("ListenBrainz rejected this user token."));
      }
      return;
    }

    const QString userName = object.value(QStringLiteral("user_name")).toString().trimmed();
    if (userName.isEmpty()) {
      if (callback) {
        callback(false, QStringLiteral("ListenBrainz returned no username for this token."));
      }
      return;
    }

    if (callback) {
      callback(true, userName);
    }
  });
}

void ListenBrainzScrobbler::updateNowPlaying(const TrackItem &track) {
  if (!m_enabled || !isAuthenticated() || track.displayTitle().trimmed().isEmpty() ||
      track.artist.trimmed().isEmpty()) {
    return;
  }

  QJsonObject listen{{QStringLiteral("track_metadata"), trackMetadata(track)}};
  QJsonObject payload{{QStringLiteral("listen_type"), QStringLiteral("playing_now")},
                      {QStringLiteral("payload"), QJsonArray{listen}}};

  QNetworkRequest request(apiUrl(QStringLiteral("/1/submit-listens")));
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  request.setHeader(QNetworkRequest::UserAgentHeader, userAgent());
  request.setRawHeader("Authorization", QByteArrayLiteral("Token ") + m_userToken.toUtf8());

  QNetworkReply *reply = m_network.post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

void ListenBrainzScrobbler::scrobble(const TrackItem &track, qint64 timestampSeconds) {
  if (!m_enabled || !isAuthenticated() || track.displayTitle().trimmed().isEmpty() ||
      track.artist.trimmed().isEmpty()) {
    return;
  }

  QJsonObject listen{{QStringLiteral("listened_at"), static_cast<double>(timestampSeconds)},
                     {QStringLiteral("track_metadata"), trackMetadata(track)}};
  QJsonObject payload{{QStringLiteral("listen_type"), QStringLiteral("single")},
                      {QStringLiteral("payload"), QJsonArray{listen}}};

  QNetworkRequest request(apiUrl(QStringLiteral("/1/submit-listens")));
  request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  request.setHeader(QNetworkRequest::UserAgentHeader, userAgent());
  request.setRawHeader("Authorization", QByteArrayLiteral("Token ") + m_userToken.toUtf8());

  QNetworkReply *reply = m_network.post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}
