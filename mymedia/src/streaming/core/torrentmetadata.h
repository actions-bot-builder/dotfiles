#pragma once

#include <QString>

/// Episode numbers as they appear in release file names; season may come from the target.
namespace TorrentMeta {

struct Episode {
  int season = 0;
  int episode = 0;

  bool isValid() const { return episode > 0; }
};

/// `fallbackSeason` is the assignment's season; when set it wins over any
/// season code in the file name, because the assignment knows the folder.
Episode episodeFromPath(const QString &filePath, int fallbackSeason = 0);

/// Episode number alone (0 when the name carries none) for callers that have
/// no season to apply, e.g. advancing to the next local file. Reads the same
/// release-name forms as episodeFromPath.
int episodeNumberFromFileName(const QString &fileNameOrPath);

/// "S02E05", "E05", or empty when the file name carries no episode number.
QString episodeCode(const QString &filePath, int fallbackSeason = 0);

/// "S02E05 · name.mkv" for release files, the plain name otherwise.
QString labelForFile(const QString &filePath, int fallbackSeason = 0);

} // namespace TorrentMeta
