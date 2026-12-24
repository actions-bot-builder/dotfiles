#include "streaming/core/torrentmetadata.h"
#include <common-qt/prelude.h>

#include <common-qt/media_filename_parser.h>



namespace {

std::optional<int> episodeFromFileName(const QString &path) {
  return CommonUi::MediaFilenameParser::releaseEpisodeNumber(path);
}

} // namespace

TorrentMeta::Episode TorrentMeta::episodeFromPath(const QString &filePath, int fallbackSeason) {
  Episode episode;
  const CommonUi::SeasonEpisode parsed =
      CommonUi::MediaFilenameParser::parseSeasonEpisode(QDir::fromNativeSeparators(filePath));
  if (parsed.isValid()) {
    episode.season = parsed.season;
    episode.episode = parsed.episode;
  } else if (const std::optional<int> number = episodeFromFileName(filePath);
             number.has_value()) {
    episode.episode = *number;
  }
  // The assigned season is authoritative: a season pack's file name may omit
  // it, or an extra feature may carry another season's code.
  if (fallbackSeason > 0 && episode.isValid()) {
    episode.season = fallbackSeason;
  }
  return episode;
}

int TorrentMeta::episodeNumberFromFileName(const QString &fileNameOrPath) {
  return episodeFromPath(fileNameOrPath).episode;
}

QString TorrentMeta::episodeCode(const QString &filePath, int fallbackSeason) {
  const Episode episode = episodeFromPath(filePath, fallbackSeason);
  if (!episode.isValid()) {
    return {};
  }
  if (episode.season > 0) {
    return QStringLiteral("S%1E%2")
        .arg(episode.season, 2, 10, QLatin1Char('0'))
        .arg(episode.episode, 2, 10, QLatin1Char('0'));
  }
  return QStringLiteral("E%1").arg(episode.episode, 2, 10, QLatin1Char('0'));
}

QString TorrentMeta::labelForFile(const QString &filePath, int fallbackSeason) {
  const QString name = QFileInfo(QDir::fromNativeSeparators(filePath)).fileName();
  const QString code = episodeCode(filePath, fallbackSeason);
  if (code.isEmpty()) {
    return name;
  }
  return QStringLiteral("%1 · %2").arg(code, name);
}
