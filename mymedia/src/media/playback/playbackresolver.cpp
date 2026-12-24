#include "media/playback/playbackresolver.h"
#include <common-qt/core.h>
#include "media/history/historyloader.h"
#include "streaming/core/torrentmetadata.h"
#include <common-qt/media_filename_parser.h>

#include <common-qt/prelude.h>
#include <common-qt/text_utils.h>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUrl>


// IMPORTANT: not worth moving into watchlistd.

namespace {

QString comparableShowTitle(QString title) {
  static const QSet<QString> articles = {QStringLiteral("the"), QStringLiteral("a"),
                                         QStringLiteral("an")};
  QStringList words = CommonUi::Text::sanitizedWords(title);
  if (!words.isEmpty() && articles.contains(words.first())) {
    words.removeFirst();
  }
  const QString &last = words.isEmpty() ? QString() : words.last();
  if (words.size() > 1 && last.size() == 4 &&
      std::all_of(last.cbegin(), last.cend(), [](QChar c) { return c.isDigit(); })) {
    words.removeLast();
  }
  return CommonUi::Text::alphanumericKey(words.join(QLatin1Char(' ')));
}

bool isGenericMediaFolder(const QString &name) {
  static const QRegularExpression generic(
      QStringLiteral(R"(^(?:season|series|s)[\s._-]*\d*$|^(?:specials?|extras?)$)"),
      QRegularExpression::CaseInsensitiveOption);
  return name.trimmed().isEmpty() || generic.match(name.trimmed()).hasMatch();
}

QString recordedShowTitle(const QFileInfo &recordedInfo) {
  const QString fromFile = CommonUi::MediaFilenameParser::showTitle(recordedInfo.fileName());
  if (!fromFile.isEmpty()) {
    return fromFile;
  }
  QDir dir = recordedInfo.dir();
  while (!dir.isRoot()) {
    const QString folder = CommonUi::MediaFilenameParser::cleanTitle(dir.dirName());
    if (!isGenericMediaFolder(folder)) {
      return folder;
    }
    if (!dir.cdUp()) {
      break;
    }
  }
  return {};
}

void appendNextUpArgument(QStringList &arguments, const QString &nextUp,
                          const QString &nextTitle = QString()) {
  if (nextUp.isEmpty()) {
    return;
  }
  const QString configScript = QStandardPaths::writableLocation(
                                   QStandardPaths::GenericConfigLocation) +
                               QStringLiteral("/mpv/scripts/mymedia_next_episode.lua");
  if (!QFileInfo(configScript).isFile()) {
    QString script = qEnvironmentVariable("MYMEDIA_NEXT_EPISODE_SCRIPT").trimmed();
    if (script.isEmpty()) {
      script = QStandardPaths::locate(
          QStandardPaths::GenericDataLocation,
          QStringLiteral("mymedia/mpv/scripts/mymedia_next_episode.lua"));
    }
    if (QFileInfo(script).isFile()) {
      arguments << QStringLiteral("--script=%1").arg(QFileInfo(script).absoluteFilePath());
    }
  }
  const QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(nextUp));
  arguments << QStringLiteral("--script-opt=mymedia_next_episode-next_up=%1").arg(encoded);
  if (!nextTitle.isEmpty()) {
    const QString encodedTitle = QString::fromLatin1(QUrl::toPercentEncoding(nextTitle));
    arguments << QStringLiteral("--script-opt=mymedia_next_episode-next_title=%1")
                     .arg(encodedTitle);
  }
}

QString cleanComparablePath(const QString &path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) {
    return {};
  }
  const QString absolute = QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath());
  const QString canonical = QFileInfo(absolute).canonicalFilePath();
  return canonical.isEmpty() ? absolute : canonical;
}

constexpr double kEndOfFileThresholdSeconds = 1.0;

struct ProbedMediaInfo {
  QList<MediaChapter> chapters;
  double durationSeconds = 0.0;
};

ProbedMediaInfo probeMediaInfo(const QString &filePath) {
  ProbedMediaInfo info;
  const QString path = filePath.trimmed();
  if (path.isEmpty()) {
    return info;
  }
  const CommonUi::ProcessResult result = CommonUi::ProcessRunner::runSync(
      QStringLiteral("ffprobe"),
      {QStringLiteral("-v"), QStringLiteral("quiet"), QStringLiteral("-print_format"),
       QStringLiteral("json"), QStringLiteral("-show_format"), QStringLiteral("-show_chapters"),
       QStringLiteral("-i"), path},
      5000);
  if (!result.succeeded()) {
    return info;
  }
  info.chapters = PlaybackResolver::parseChaptersJson(result.standardOutput);
  info.durationSeconds = PlaybackResolver::parseDurationJson(result.standardOutput);
  return info;
}

}
QString PlaybackResolver::defaultHistoryLogPath() {
  QString configDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
  if (configDir.isEmpty()) {
    configDir = QDir::homePath() + QStringLiteral("/.config");
  }
  return configDir + QStringLiteral("/mpv/mpvHistory.log");
}

PlaybackPosition PlaybackResolver::latestPositionForPath(const QString &historyLogPath,
                                                         const QString &mediaPath) {
  PlaybackPosition position;
  const QString wantedPath = cleanComparablePath(mediaPath);
  if (historyLogPath.trimmed().isEmpty() || wantedPath.isEmpty()) {
    return position;
  }

  static const QRegularExpression lengthPattern(
      QStringLiteral(R"(length\s*=\s*([0-9]+(?:\.[0-9]+)?))"));
  static const QRegularExpression timePattern(
      QStringLiteral(R"(time\s*=\s*([0-9]+(?:\.[0-9]+)?))"));

  HistoryLoader::visitNewestFirst(historyLogPath, [&](const QString &line) {
    if (!line.contains(QStringLiteral("time="))) {
      return true;
    }
    const QString loggedPath = HistoryLoader::extractPathFromLine(line);
    if (cleanComparablePath(loggedPath) != wantedPath) {
      return true;
    }
    const QRegularExpressionMatch timeMatch = timePattern.match(line);
    if (!timeMatch.hasMatch()) {
      return true;
    }
    position.timeSeconds = timeMatch.captured(1).toDouble();
    const QRegularExpressionMatch lengthMatch = lengthPattern.match(line);
    position.lengthSeconds = lengthMatch.hasMatch() ? lengthMatch.captured(1).toDouble() : 0.0;
    position.found = true;
    return false;
  });
  return position;
}

QList<MediaChapter> PlaybackResolver::parseChaptersJson(const QByteArray &json) {
  return CommonUi::MediaCli::parseChaptersJson(json);
}

QList<MediaChapter> PlaybackResolver::probeChapters(const QString &filePath) {
  return CommonUi::MediaCli::probeChapters(filePath);
}

double PlaybackResolver::parseDurationJson(const QByteArray &json) {
  const QJsonDocument doc = QJsonDocument::fromJson(json);
  if (!doc.isObject()) {
    return 0.0;
  }
  const QJsonValue durationValue =
      doc.object().value(QStringLiteral("format")).toObject().value(QStringLiteral("duration"));
  double duration = 0.0;
  if (durationValue.isString()) {
    bool ok = false;
    duration = durationValue.toString().toDouble(&ok);
    if (!ok) {
      return 0.0;
    }
  } else if (durationValue.isDouble()) {
    duration = durationValue.toDouble();
  } else {
    return 0.0;
  }
  return std::isfinite(duration) && duration > 0.0 ? duration : 0.0;
}

double PlaybackResolver::probeDuration(const QString &filePath) {
  return probeMediaInfo(filePath).durationSeconds;
}

ProbedMedia PlaybackResolver::probeMedia(const QString &filePath) {
  const ProbedMediaInfo info = probeMediaInfo(filePath);
  return ProbedMedia{info.chapters, info.durationSeconds};
}

bool PlaybackResolver::isNearEndOfFile(const PlaybackPosition &position) {
  return position.found && position.lengthSeconds > 0.0 && position.timeSeconds > 0.0 &&
         (position.lengthSeconds - position.timeSeconds) < kEndOfFileThresholdSeconds;
}

bool PlaybackResolver::isCreditsChapterTitle(const QString &title) {
  return CommonUi::MediaCli::isCreditsChapterTitle(title);
}

bool PlaybackResolver::isInsideCreditsChapter(const QList<MediaChapter> &chapters,
                                              double positionSeconds) {
  return CommonUi::MediaCli::isInsideCreditsChapter(chapters, positionSeconds);
}

bool PlaybackResolver::isInsideShortFinalChapter(const QList<MediaChapter> &chapters,
                                                 double positionSeconds) {
  return CommonUi::MediaCli::isInsideShortFinalChapter(chapters, positionSeconds);
}

SeasonEpisodeNumber PlaybackResolver::seasonEpisodeFromPath(const QString &path) {
  return CommonUi::MediaFilenameParser::parseSeasonEpisode(path);
}

QString PlaybackResolver::mpvTitleForFile(const QString &filePath) {
  const QString name = QFileInfo(QDir::fromNativeSeparators(filePath.trimmed())).fileName();
  if (name.isEmpty()) {
    return {};
  }
  const QString code = TorrentMeta::episodeCode(filePath);
  // Only a full SxxExx code is worth showing; an episode without a season
  // ("E05") stays out of the title, as does a plain movie name.
  if (!code.startsWith(QLatin1Char('S'))) {
    return name;
  }
  return QStringLiteral("%1 · %2").arg(code, name);
}

QString PlaybackResolver::findNextEpisodeFile(const QString &currentPath,
                                              const SeasonEpisodeNumber &current) {
  Q_UNUSED(current);
  const QFileInfo currentInfo(currentPath);
  const QDir folder(currentInfo.absolutePath());
  if (!folder.exists()) {
    return {};
  }

  QStringList candidates;
  const QFileInfoList files = folder.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo &file : files) {
    candidates.append(file.absoluteFilePath());
  }
  return CommonUi::MediaFilenameParser::findNextEpisodeFile(
      currentInfo.absoluteFilePath(), candidates);
}

QStringList PlaybackResolver::mpvArgumentsForFile(const QString &filePath,
                                                  const QString &itemID,
                                                  double startSeconds) {
  const QString path = filePath.trimmed();
  if (path.isEmpty()) {
    return {};
  }

  QStringList arguments;
  const QString id = itemID.trimmed();
  if (!id.isEmpty()) {
    arguments << QStringLiteral("--script-opt=watchlist_reporter-watchlist_id=%1").arg(id);
  }

  const QString nextUp = findNextEpisodeFile(path, seasonEpisodeFromPath(path));
  appendNextUpArgument(arguments, nextUp, mpvTitleForFile(nextUp));

  arguments << QStringLiteral("--{");
  const QString title = mpvTitleForFile(path);
  if (!title.isEmpty()) {
    arguments << QStringLiteral("--force-media-title=%1").arg(title);
  }
  if (startSeconds > 1.0) {
    arguments << QStringLiteral("--start=%1").arg(QString::number(startSeconds - 1, 'f', 3));
  }
  arguments << QFileInfo(path).absoluteFilePath();
  arguments << QStringLiteral("--}");
  return arguments;
}

QString PlaybackResolver::relocateRecordedPath(const QString &recordedPath,
                                               const QString &localFolder) {
  const QString recorded = cleanComparablePath(recordedPath);
  if (recorded.isEmpty()) {
    return {};
  }
  const QFileInfo recordedInfo(recorded);
  if (recordedInfo.isFile()) {
    return recorded;
  }

  const SeasonEpisodeNumber wanted = seasonEpisodeFromPath(recorded);
  if (!wanted.isValid()) {
    return {};
  }

  struct SearchRoot {
    QString path;
    bool recursive;
  };
  QList<SearchRoot> roots;
  const auto addRoot = [&roots](const QString &path, bool recursive) {
    if (path.trimmed().isEmpty()) {
      return;
    }
    const QString root = cleanComparablePath(path);
    const bool known = std::any_of(roots.cbegin(), roots.cend(),
                                   [&root](const SearchRoot &entry) { return entry.path == root; });
    if (!root.isEmpty() && QFileInfo(root).isDir() && !known) {
      roots.append(SearchRoot{root, recursive});
    }
  };
  addRoot(localFolder, true);
  addRoot(recordedInfo.absolutePath(), false);

  const QString wantedTitle = comparableShowTitle(recordedShowTitle(recordedInfo));
  const QString recordedName = recordedInfo.fileName();
  for (const SearchRoot &root : roots) {
    QStringList matches;
    QStringList sameNameMatches;
    QDirIterator it(root.path, QDir::Files | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                    root.recursive ? QDirIterator::Subdirectories
                                   : QDirIterator::NoIteratorFlags);
    while (it.hasNext()) {
      const QString path = it.next();
      if (!CommonUi::MediaFilenameParser::isMediaFile(it.fileName())) {
        continue;
      }
      const SeasonEpisodeNumber candidate = seasonEpisodeFromPath(path);
      if (candidate.season != wanted.season || candidate.episode != wanted.episode) {
        continue;
      }
      const QString candidateTitle = CommonUi::MediaFilenameParser::showTitle(path);
      if (!root.recursive && !wantedTitle.isEmpty() && !candidateTitle.isEmpty() &&
          comparableShowTitle(candidateTitle) != wantedTitle) {
        continue;
      }
      if (it.fileName().compare(recordedName, Qt::CaseInsensitive) == 0) {
        sameNameMatches.append(path);
      } else {
        matches.append(path);
      }
    }

    QStringList &preferredMatches = sameNameMatches.isEmpty() ? matches : sameNameMatches;
    if (preferredMatches.isEmpty()) {
      continue;
    }
    std::sort(preferredMatches.begin(), preferredMatches.end(),
              [](const QString &left, const QString &right) {
                return left.compare(right, Qt::CaseInsensitive) < 0;
              });
    return QFileInfo(preferredMatches.first()).absoluteFilePath();
  }
  return {};
}

bool PlaybackResolver::isEpisodeFinished(const PlaybackPosition &position,
                                         const QList<MediaChapter> &chapters) {
  return position.found &&
         (isInsideCreditsChapter(chapters, position.timeSeconds) ||
          isInsideShortFinalChapter(chapters, position.timeSeconds) ||
          isNearEndOfFile(position));
}

QString PlaybackResolver::choosePlayTarget(const QString &currentPath,
                                           const PlaybackPosition &position,
                                           const QList<MediaChapter> &chapters) {
  if (!isEpisodeFinished(position, chapters)) {
    return currentPath;
  }
  const QString next = findNextEpisodeFile(currentPath, seasonEpisodeFromPath(currentPath));
  return next.isEmpty() ? currentPath : next;
}

bool PlaybackResolver::openInMpv(const QString &filePath, const QString &itemID,
                                 double startSeconds) {
  const QString path = filePath.trimmed();
  if (path.isEmpty() || !QFileInfo(path).isFile()) {
    return false;
  }
  if (QStandardPaths::isTestModeEnabled()) {
    return true;
  }
  const QString mpv = QStandardPaths::findExecutable(QStringLiteral("mpv"));
  if (mpv.isEmpty()) {
    return false;
  }

  const QStringList arguments = mpvArgumentsForFile(path, itemID, startSeconds);
  return QProcess::startDetached(mpv, arguments);
}

bool PlaybackResolver::openRemoteInMpv(const QString &streamUrl, const QString &remotePath,
                                       const QString &itemID, double startSeconds,
                                       const QString &nextStreamUrl,
                                       const QString &nextRemotePath) {
  const QString url = streamUrl.trimmed();
  if (url.isEmpty() || !QUrl(url).isValid()) {
    return false;
  }
  // The suites must never spawn a player, exactly like openInMpv().
  if (QStandardPaths::isTestModeEnabled()) {
    return true;
  }
  const QString mpv = QStandardPaths::findExecutable(QStringLiteral("mpv"));
  if (mpv.isEmpty()) {
    return false;
  }

  QStringList arguments;
  arguments << QStringLiteral("--profile=streaming");
  const QString id = itemID.trimmed();
  if (!id.isEmpty()) {
    arguments << QStringLiteral("--script-opt=watchlist_reporter-watchlist_id=%1").arg(id);
  }
  appendNextUpArgument(arguments, nextStreamUrl, mpvTitleForFile(nextRemotePath));

  arguments << QStringLiteral("--{");
  const QString title = mpvTitleForFile(remotePath);
  if (!title.isEmpty()) {
    arguments << QStringLiteral("--force-media-title=%1").arg(title);
  }
  if (startSeconds > 1.0) {
    arguments << QStringLiteral("--start=%1").arg(QString::number(startSeconds - 0.5, 'f', 3));
  }
  arguments << url;
  arguments << QStringLiteral("--}");

  // The reporter stores this path instead of the URL it was handed, so the
  // history entry names the file on the host that owns it.
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  if (!remotePath.trimmed().isEmpty()) {
    environment.insert(QStringLiteral("WATCHLIST_REMOTE_PATH"), remotePath.trimmed());
  }
  if (!nextStreamUrl.trimmed().isEmpty() && !nextRemotePath.trimmed().isEmpty()) {
    environment.insert(QStringLiteral("WATCHLIST_REMOTE_NEXT_URL"), nextStreamUrl.trimmed());
    environment.insert(QStringLiteral("WATCHLIST_REMOTE_NEXT_PATH"), nextRemotePath.trimmed());
  }
  QProcess process;
  process.setProcessEnvironment(environment);
  process.setProgram(mpv);
  process.setArguments(arguments);
  process.setStandardOutputFile(QProcess::nullDevice());
  process.setStandardErrorFile(QProcess::nullDevice());
  return process.startDetached();
}

QProcess *PlaybackResolver::openStreamInMpv(const QString &streamUrl, const QString &title,
                                           const QString &itemID, QObject *parent,
                                           double startSeconds, const QString &torrentSource,
                                           const QString &torrentFile,
                                           const QString &nextStreamUrl,
                                           const QString &nextTorrentFile) {
  const QString url = streamUrl.trimmed();
  if (url.isEmpty() || !QUrl(url).isValid()) {
    return nullptr;
  }
  // The suites must never spawn a player, exactly like openInMpv().
  if (QStandardPaths::isTestModeEnabled()) {
    return nullptr;
  }
  const QString mpv = QStandardPaths::findExecutable(QStringLiteral("mpv"));
  if (mpv.isEmpty()) {
    return nullptr;
  }

  auto *process = new QProcess(parent);
  QStringList arguments;
  arguments << QStringLiteral("--profile=streaming");
  // The container's embedded title (often the release name) is rarely useful;
  // show the episode and the file name instead.
  const QString windowTitle =
      torrentFile.trimmed().isEmpty() ? title.trimmed() : mpvTitleForFile(torrentFile);
  const QString id = itemID.trimmed();
  if (!id.isEmpty()) {
    arguments << QStringLiteral("--script-opt=watchlist_reporter-watchlist_id=%1").arg(id);
  }
  appendNextUpArgument(arguments, nextStreamUrl, mpvTitleForFile(nextTorrentFile));

  arguments << QStringLiteral("--{");
  if (!windowTitle.isEmpty()) {
    arguments << QStringLiteral("--force-media-title=%1").arg(windowTitle);
  }
  if (startSeconds > 1.0) {
    arguments << QStringLiteral("--start=%1").arg(QString::number(startSeconds - 0.5, 'f', 3));
  }
  arguments << url;
  arguments << QStringLiteral("--}");

  process->setProgram(mpv);
  process->setArguments(arguments);
  // script-opts cannot carry a magnet (commas split options); use the environment.
  if (!torrentSource.trimmed().isEmpty() || !torrentFile.trimmed().isEmpty() ||
      (!nextStreamUrl.trimmed().isEmpty() && !nextTorrentFile.trimmed().isEmpty())) {
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    if (!torrentSource.trimmed().isEmpty()) {
      environment.insert(QStringLiteral("WATCHLIST_TORRENT_SOURCE"),
                         torrentSource.trimmed());
    }
    if (!torrentFile.trimmed().isEmpty()) {
      environment.insert(QStringLiteral("WATCHLIST_TORRENT_FILE"), torrentFile.trimmed());
    }
    if (!nextStreamUrl.trimmed().isEmpty() && !nextTorrentFile.trimmed().isEmpty()) {
      environment.insert(QStringLiteral("WATCHLIST_TORRENT_NEXT_URL"), nextStreamUrl.trimmed());
      environment.insert(QStringLiteral("WATCHLIST_TORRENT_NEXT_FILE"), nextTorrentFile.trimmed());
    }
    process->setProcessEnvironment(environment);
  }
  process->setStandardOutputFile(QProcess::nullDevice());
  process->setStandardErrorFile(QProcess::nullDevice());
  process->start();
  if (!process->waitForStarted(5000)) {
    delete process;
    return nullptr;
  }
  return process;
}

QString PlaybackResolver::resolvePlayTarget(const QString &currentPath,
                                            const QString &historyLogPath,
                                            std::optional<double> storedPositionSeconds) {
  if (currentPath.trimmed().isEmpty()) {
    return currentPath;
  }
  if (findNextEpisodeFile(currentPath, seasonEpisodeFromPath(currentPath)).isEmpty()) {
    return currentPath;
  }
  PlaybackPosition position;
  if (storedPositionSeconds.has_value()) {
    position.timeSeconds = *storedPositionSeconds;
    position.found = true;
  } else {
    position = latestPositionForPath(historyLogPath, currentPath);
  }
  if (!position.found) {
    return currentPath;
  }
  const ProbedMediaInfo probed = probeMediaInfo(currentPath);
  if (probed.durationSeconds > 0.0) {
    position.lengthSeconds = probed.durationSeconds;
  } else if (storedPositionSeconds.has_value() && position.lengthSeconds <= 0.0 &&
             !historyLogPath.trimmed().isEmpty()) {
    position.lengthSeconds = latestPositionForPath(historyLogPath, currentPath).lengthSeconds;
  }
  return choosePlayTarget(currentPath, position, probed.chapters);
}
