#include "spotify_link_launcher.h"

#include <common-qt/browser_launcher.h>
#include <common-qt/desktop_entry.h>

#include <QFileInfo>
#include <QList>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>
#include <QUrl>

#include <algorithm>

namespace {

using DesktopEntry = CommonUi::DesktopEntry::Application;

QString executablePath(const QString &name) {
  if (name.isEmpty()) {
    return {};
  }
  const QFileInfo info(name);
  if (info.isAbsolute()) {
    return info.isExecutable() ? info.absoluteFilePath() : QString();
  }
  return QStandardPaths::findExecutable(name);
}

QList<DesktopEntry> spotifyDesktopEntries() {
  QList<DesktopEntry> entries;
  const QStringList appDirs =
      QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
  for (const DesktopEntry &entry :
       CommonUi::DesktopEntry::applications(appDirs, true)) {
    if (entry.name.contains(QStringLiteral("spotify"), Qt::CaseInsensitive)) {
      entries.append(entry);
    }
  }
  return entries;
}
bool hasSpotifySchemeHandler(const DesktopEntry &entry) {
  return entry.mimeTypes.contains(QStringLiteral("x-scheme-handler/spotify"));
}

QStringList splitExec(const QString &exec) {
  return QProcess::splitCommand(exec);
}

bool isSpotifySpa(const DesktopEntry &entry) {
  if (entry.command.isEmpty()) {
    return false;
  }
  const QStringList args = splitExec(entry.command);
  return std::any_of(args.cbegin(), args.cend(), [](const QString &arg) {
    return arg.startsWith(QStringLiteral("--app-id=")) ||
           arg == QLatin1String("--app-id") || arg == QLatin1String("--app") ||
           arg.startsWith(QStringLiteral("--app="));
  });
}

bool launchDesktopEntry(const DesktopEntry &entry, const QString &spotifyUri,
                        const QString &artistUrl, bool spa) {
  const QString flatpakAppId = QFileInfo(entry.desktopFile).completeBaseName();
  const bool flatpakSpotify = flatpakAppId.startsWith(QStringLiteral("com.spotify."));
  if (!entry.tryExec.isEmpty() && executablePath(entry.tryExec).isEmpty() &&
      !flatpakSpotify) {
    return false;
  }

  QStringList command = splitExec(entry.command);
  if (command.isEmpty()) {
    return false;
  }
  const QString commandName = command.takeFirst();
  const QString program = executablePath(commandName);
  if (program.isEmpty()) {
    if (!spa && flatpakSpotify) {
      const QString flatpak = executablePath(QStringLiteral("flatpak"));
      return !flatpak.isEmpty() && QProcess::startDetached(
          flatpak, {QStringLiteral("run"), flatpakAppId,
                    QStringLiteral("--uri=") + spotifyUri});
    }
    return false;
  }

  if (!spa && QFileInfo(commandName).fileName().contains(QStringLiteral("flatpak"),
                                                       Qt::CaseInsensitive)) {
    const auto appId = std::find_if(command.cbegin(), command.cend(), [](const QString &arg) {
      return arg.startsWith(QStringLiteral("com.spotify."));
    });
    if (appId != command.cend()) {
      QStringList args;
      for (auto it = command.cbegin(); it != appId + 1; ++it) {
        const QString &arg = *it;
        if (arg != QLatin1String("--file-forwarding") && arg != QLatin1String("@@u") &&
            arg != QLatin1String("@@")) {
          args.append(arg);
        }
      }
      args.append(QStringLiteral("--uri=") + spotifyUri);
      return QProcess::startDetached(program, args);
    }
  }

  QStringList args;
  bool urlAdded = false;
  const bool hasUriFlag =
      !spa && std::any_of(command.cbegin(), command.cend(), [](const QString &arg) {
        return arg == QLatin1String("--uri") || arg.startsWith(QStringLiteral("--uri="));
      });
  for (int i = 0; i < command.size(); ++i) {
    QString arg = command.at(i);
    if (arg == QLatin1String("%u") || arg == QLatin1String("%U")) {
      args.append(spa ? artistUrl
                      : (hasUriFlag ? spotifyUri : QStringLiteral("--uri=") + spotifyUri));
      urlAdded = true;
    } else if (arg == QLatin1String("%f") || arg == QLatin1String("%F") ||
               arg == QLatin1String("%i")) {
      continue;
    } else if (arg == QLatin1String("%c")) {
      args.append(entry.name);
    } else if (arg == QLatin1String("%k")) {
      args.append(entry.desktopFile);
    } else {
      if (arg.contains(QStringLiteral("%u")) || arg.contains(QStringLiteral("%U"))) {
        urlAdded = true;
      }
      arg.replace(QStringLiteral("%u"), spa ? artistUrl : spotifyUri);
      arg.replace(QStringLiteral("%U"), spa ? artistUrl : spotifyUri);
      arg.replace(QStringLiteral("%%"), QStringLiteral("%"));

      if (spa && (arg.startsWith(QStringLiteral("--app-id=")) ||
                  arg == QLatin1String("--app-id") || arg == QLatin1String("--app"))) {
        if ((arg == QLatin1String("--app-id") || arg == QLatin1String("--app")) &&
            i + 1 < command.size()) {
          ++i;
        }
        // Keep the installed app's browser profile and open the artist route
        // directly in its standalone window.
        args.append(QStringLiteral("--app=") + artistUrl);
        urlAdded = true;
      } else if (spa && arg.startsWith(QStringLiteral("--app="))) {
        args.append(QStringLiteral("--app=") + artistUrl);
        urlAdded = true;
      } else {
        args.append(arg);
      }
    }
  }

  if (!urlAdded) {
    args.append(spa ? artistUrl : QStringLiteral("--uri=") + spotifyUri);
  }
  return QProcess::startDetached(program, args);
}

bool spotifyArtistId(const QString &text, QString *artistId) {
  static const QRegularExpression spotifyUriPattern(
      QStringLiteral(R"(^spotify:artist:([A-Za-z0-9]{22})$)"),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch uriMatch = spotifyUriPattern.match(text.trimmed());
  if (uriMatch.hasMatch()) {
    *artistId = uriMatch.captured(1);
    return true;
  }

  const QUrl url(text.trimmed());
  if ((url.scheme() != QLatin1String("https") && url.scheme() != QLatin1String("http")) ||
      url.host().compare(QStringLiteral("open.spotify.com"), Qt::CaseInsensitive) != 0) {
    return false;
  }
  static const QRegularExpression artistPathPattern(
      QStringLiteral(R"(^/(?:intl-[^/]+/)?artist/([A-Za-z0-9]{22})/?$)"),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch pathMatch = artistPathPattern.match(url.path());
  if (!pathMatch.hasMatch()) {
    return false;
  }
  *artistId = pathMatch.captured(1);
  return true;
}

bool openNativeClient(const QList<DesktopEntry> &entries, const QString &spotifyUri) {
  for (const DesktopEntry &entry : entries) {
    if (hasSpotifySchemeHandler(entry) &&
        launchDesktopEntry(entry, spotifyUri, {}, false)) {
      return true;
    }
  }
  return false;
}

bool openInstalledSpa(const QList<DesktopEntry> &entries, const QString &artistUrl) {
  for (const DesktopEntry &entry : entries) {
    if (isSpotifySpa(entry) && launchDesktopEntry(entry, {}, artistUrl, true)) {
      return true;
    }
  }
  return false;
}

} // namespace

void SpotifyLinkLauncher::openArtistUrl(const QString &url) {
  if (CommonUi::externalLaunchSuppressed()) {
    return;
  }

  QString artistId;
  if (!spotifyArtistId(url, &artistId)) {
    return;
  }

  const QString spotifyUri = QStringLiteral("spotify:artist:") + artistId;
  const QString artistUrl = QStringLiteral("https://open.spotify.com/artist/") + artistId;
  const QString spotify = executablePath(QStringLiteral("spotify"));
  if (!spotify.isEmpty() &&
      QProcess::startDetached(spotify, {QStringLiteral("--uri=") + spotifyUri})) {
    return;
  }

  const QList<DesktopEntry> entries = spotifyDesktopEntries();
  if (openNativeClient(entries, spotifyUri) || openInstalledSpa(entries, artistUrl)) {
    return;
  }
  CommonUi::openUrlInBrowser(artistUrl);
}
