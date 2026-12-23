#pragma once

#include <QString>
#include <QStringList>

#include <optional>

namespace CommonUi {

/// Season and episode decoded from a media file name. `isValid()` means a
/// season was found; episode-only names resolve the season from a parent
/// `Season N` folder.
struct SeasonEpisode {
  int season = 0;
  int episode = 0;

  bool isValid() const { return season > 0 && episode >= 0; }
  /// Zero-padded `S01E02`.
  QString code() const;
};

/// Filename heuristics shared by media browsers, history logs and download
/// watchers: everything that would otherwise be a slightly different regex in
/// every application.
namespace MediaFilenameParser {

/// Finds S01E02 / 1x02 / Season 1 Episode 2 / E02, Ep02 or Episode 2 (the
/// episode-only forms take the season from a `Season N` ancestor folder).
/// Accepts a full path or a bare file name.
SeasonEpisode parseSeasonEpisode(const QString &fileNameOrPath);

/// A search query for a folder or file name: bracketed release tags removed,
/// separators (`._-+`) turned into spaces. "(2024) [1080p] Show.Name" becomes
/// "Show Name".
QString cleanTitle(const QString &rawName);

/// Show title from a media file name: the text before its season/episode code,
/// cleaned of release tags. Empty when the name carries no useful title (e.g.
/// "S01E02.mkv" or "Episode 3.mkv").
QString showTitle(const QString &fileNameOrPath);

/// True for the video/audio containers the suite handles. A qBittorrent
/// `.!qB` suffix is ignored while classifying.
bool isMediaFile(const QString &fileName);

/// Episode number parsed from common release naming conventions (for files
/// without a season/episode code), or `std::nullopt` when none is present.
std::optional<int> releaseEpisodeNumber(const QString &fileNameOrPath);

/// First candidate that follows `currentPath` in its episode sequence. The
/// candidate order is preserved; names may be paths or file names from the
/// same folder.
QString findNextEpisodeFile(const QString &currentPath, const QStringList &candidates);

/// Rewrites `path` from a qBittorrent `.!qB` placeholder to the completed file
/// once the download finished and the placeholder is gone. Returns true when
/// the path changed.
bool resolveIncompleteDownload(QString &path);

}
}
