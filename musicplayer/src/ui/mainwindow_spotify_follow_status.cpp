#include "mainwindow.h"
#include "mainwindow_helpers.h"
#include "settings_dialog.h"

#include <common-qt/process_runner.h>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPointer>
#include <QStandardPaths>
#include <QUrl>

namespace {

QString spotifyArtistId(const QString &url) {
  const QUrl parsed(url);
  if (parsed.host().compare(QStringLiteral("open.spotify.com"), Qt::CaseInsensitive) != 0) {
    return {};
  }

  const QStringList segments = parsed.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
  for (qsizetype i = 0; i + 1 < segments.size(); ++i) {
    if (segments.at(i) == QLatin1String("artist")) {
      return segments.at(i + 1);
    }
  }
  return {};
}

QString spotifyUvPath() {
  QString uvPath = QStandardPaths::findExecutable(QStringLiteral("uv"));
  if (uvPath.isEmpty()) {
    uvPath = QStandardPaths::findExecutable(
        QStringLiteral("uv"), {QDir::homePath() + QStringLiteral("/.local/bin")});
  }
  return uvPath;
}

} // namespace

QString spotifyBridgePathForApplication(const QString &applicationDirectory) {
  QString override = qEnvironmentVariable("MUSICPLAYER_SPOTIFY_BRIDGE").trimmed();
  if (!override.isEmpty() && QFileInfo(override).isFile()) {
    return override;
  }

  const QDir appDir(applicationDirectory);
  QString besideExecutable = appDir.filePath(QStringLiteral("spotify_bridge.py"));
  if (QFileInfo(besideExecutable).isFile()) {
    return besideExecutable;
  }

  QString dataLocation = QStandardPaths::locate(
      QStandardPaths::GenericDataLocation, QStringLiteral("musicplayer/spotify_bridge.py"));
  if (!dataLocation.isEmpty()) {
    return dataLocation;
  }

  const QString installed =
      appDir.absoluteFilePath(QStringLiteral("../share/musicplayer/spotify_bridge.py"));
  return QFileInfo(installed).isFile() ? installed : QString();
}

TrackTable::ArtistLinkInfo MainWindow::artistLinkInfoFor(const QString &artistName) {
  const QString key = spotifyArtistKey(artistName);
  const QString url = m_artistLinks.urls.value(key);
  if (url.isEmpty()) {
    return {};
  }
  std::optional<bool> isFollowing;
  const QString artistId = spotifyArtistId(url);
  if (m_spotifyFollowStatusLoaded && !artistId.isEmpty()) {
    isFollowing = m_followedSpotifyArtistIds.contains(artistId);
  }
  return TrackTable::ArtistLinkInfo{url, isFollowing};
}

void MainWindow::refreshSpotifyFollowedArtists() {
  if (qEnvironmentVariable("SPOTIFY_COOKIE").trimmed().isEmpty()) {
    if (m_spotifySettingsDialog) {
      m_spotifySettingsDialog->setSpotifyFollowStatus(
          m_followedSpotifyArtistIds, false,
          QStringLiteral("Set SPOTIFY_COOKIE to load and change Spotify follow status."));
    }
    return;
  }
  if (m_spotifyFollowStatusRefreshInFlight) {
    return;
  }

  const QString uvPath = spotifyUvPath();
  const QString bridgePath =
      spotifyBridgePathForApplication(QCoreApplication::applicationDirPath());
  if (uvPath.isEmpty() || bridgePath.isEmpty()) {
    const QString error =
        QStringLiteral("Spotify follow status is unavailable: uv or the bridge script was not found.");
    qWarning() << error;
    if (m_spotifySettingsDialog) {
      m_spotifySettingsDialog->setSpotifyFollowStatus(
          m_followedSpotifyArtistIds, m_spotifyFollowStatusLoaded, error);
    }
    return;
  }

  m_spotifyFollowStatusRefreshInFlight = true;
  CommonUi::ProcessRunner::runAsync(
      this, uvPath,
      {QStringLiteral("run"), QStringLiteral("--script"), bridgePath, QStringLiteral("list")},
      120000, [this](const CommonUi::ProcessResult &result) {
        m_spotifyFollowStatusRefreshInFlight = false;
        if (!result.succeeded()) {
          const QString error = result.standardError.trimmed().isEmpty()
                                    ? QStringLiteral("Spotify follow status could not be loaded.")
                                    : result.standardError.trimmed();
          qWarning() << "Spotify follow-status bridge failed with exit code " << result.exitCode
                     << error;
          if (m_spotifySettingsDialog) {
            m_spotifySettingsDialog->setSpotifyFollowStatus(
                m_followedSpotifyArtistIds, m_spotifyFollowStatusLoaded, error);
          }
          return;
        }

        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(result.standardOutput, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
          const QString error = QStringLiteral("Spotify follow status returned invalid data.");
          qWarning() << error;
          if (m_spotifySettingsDialog) {
            m_spotifySettingsDialog->setSpotifyFollowStatus(
                m_followedSpotifyArtistIds, m_spotifyFollowStatusLoaded, error);
          }
          return;
        }
        const QJsonObject response = document.object();
        const QJsonValue followedArtists = response.value(QStringLiteral("followed_artist_ids"));
        if (!response.value(QStringLiteral("ok")).toBool() || !followedArtists.isArray()) {
          const QString error = QStringLiteral("Spotify follow status returned invalid data.");
          qWarning() << error;
          if (m_spotifySettingsDialog) {
            m_spotifySettingsDialog->setSpotifyFollowStatus(
                m_followedSpotifyArtistIds, m_spotifyFollowStatusLoaded, error);
          }
          return;
        }

        QSet<QString> artistIds;
        for (const QJsonValue &value : followedArtists.toArray()) {
          const QString artistId = value.toString().trimmed();
          if (value.isString() && !artistId.isEmpty()) {
            artistIds.insert(artistId);
          }
        }
        m_followedSpotifyArtistIds = artistIds;
        m_spotifyFollowStatusLoaded = true;
        if (m_spotifySettingsDialog) {
          m_spotifySettingsDialog->setSpotifyFollowStatus(m_followedSpotifyArtistIds, true);
        }
      });
}

void MainWindow::followSpotifyArtist(const QString &artistName, const QString &spotifyUrl) {
  setSpotifyArtistFollowing(artistName, spotifyUrl, true);
}

void MainWindow::setSpotifyArtistFollowing(const QString &artistName, const QString &spotifyUrl,
                                           bool following, SettingsDialog *settingsDialog) {
  const QPointer<SettingsDialog> settingsDialogGuard(settingsDialog);
  const QString artistId = spotifyArtistId(spotifyUrl);
  const auto complete = [this, settingsDialogGuard, artistId, following](bool succeeded,
                                                                         const QString &error) {
    if (settingsDialogGuard) {
      settingsDialogGuard->completeSpotifyArtistFollowChange(
          artistId, succeeded, error, m_followedSpotifyArtistIds,
          m_spotifyFollowStatusLoaded);
    }
  };

  if (artistId.isEmpty()) {
    const QString error = QStringLiteral("Cannot change Spotify follow status for an invalid profile URL.");
    qWarning() << error << spotifyUrl;
    complete(false, error);
    return;
  }

  const QString uvPath = spotifyUvPath();
  const QString bridgePath =
      spotifyBridgePathForApplication(QCoreApplication::applicationDirPath());
  if (uvPath.isEmpty() || bridgePath.isEmpty()) {
    const QString error = QStringLiteral("Spotify follow is unavailable: uv or the bridge script was not found.");
    qWarning() << error;
    complete(false, error);
    return;
  }

  const QString operation = following ? QStringLiteral("follow") : QStringLiteral("unfollow");
  CommonUi::ProcessRunner::runAsync(
      this, uvPath,
      {QStringLiteral("run"), QStringLiteral("--script"), bridgePath, operation, artistId},
      120000, [this, artistId, artistName, following, settingsDialogGuard, complete](
                  const CommonUi::ProcessResult &result) {
        QString error;
        if (!result.succeeded()) {
          error = QStringLiteral("Spotify %1 bridge failed with exit code %2")
                      .arg(following ? QStringLiteral("follow") : QStringLiteral("unfollow"))
                      .arg(result.exitCode);
          if (!result.standardError.trimmed().isEmpty()) {
            error += QStringLiteral(": ") + result.standardError.trimmed();
          }
        } else {
          QJsonParseError parseError;
          const QJsonDocument document = QJsonDocument::fromJson(result.standardOutput, &parseError);
          if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            error = QStringLiteral("Spotify follow bridge returned invalid JSON.");
          } else {
            const QJsonObject response = document.object();
            const QString responseKey = following ? QStringLiteral("followed_artist_id")
                                                  : QStringLiteral("unfollowed_artist_id");
            if (!response.value(QStringLiteral("ok")).toBool() ||
                response.value(responseKey).toString() != artistId) {
              error = QStringLiteral("Spotify follow bridge returned an invalid response.");
            }
          }
        }

        if (error.isEmpty()) {
          if (following) {
            m_followedSpotifyArtistIds.insert(artistId);
          } else {
            m_followedSpotifyArtistIds.remove(artistId);
          }
          m_spotifyFollowStatusLoaded = true;
          qInfo() << (following ? "Followed" : "Unfollowed") << "Spotify artist" << artistName;
        } else {
          qWarning() << error;
        }

        complete(error.isEmpty(), error);
        if (m_spotifySettingsDialog &&
            m_spotifySettingsDialog != settingsDialogGuard.data()) {
          m_spotifySettingsDialog->setSpotifyFollowStatus(
              m_followedSpotifyArtistIds, m_spotifyFollowStatusLoaded, error);
        }
      });
}
