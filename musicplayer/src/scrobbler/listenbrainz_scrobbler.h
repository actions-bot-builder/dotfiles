#pragma once

#include "../models/track_item.h"

#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

// ListenBrainz scrobble submission client.

class ListenBrainzScrobbler : public QObject {
  Q_OBJECT

public:
  explicit ListenBrainzScrobbler(QObject *parent = nullptr);
  explicit ListenBrainzScrobbler(const QUrl &apiRootUrl, QObject *parent = nullptr);

  bool isEnabled() const { return m_enabled; }
  void setEnabled(bool enabled) { m_enabled = enabled; }

  bool isAuthenticated() const { return !m_userToken.isEmpty(); }
  QString username() const { return m_username; }
  void setCredentials(const QString &username, const QString &userToken);
  void clearCredentials();

  /// Validates a ListenBrainz user token without changing the active account;
  /// the callback receives its username on success or a human-readable error
  /// message on failure.
  void validateToken(const QString &userToken,
                     std::function<void(bool success, const QString &result)> callback);

  void updateNowPlaying(const TrackItem &track);
  void scrobble(const TrackItem &track, qint64 timestampSeconds);

signals:
  void authenticationChanged(bool authenticated);
  void errorOccurred(const QString &errorMessage);

private:
  QUrl apiUrl(const QString &path) const;
  QNetworkAccessManager m_network;
  QUrl m_apiRootUrl;
  bool m_enabled = false;
  QString m_username;
  QString m_userToken;
};
