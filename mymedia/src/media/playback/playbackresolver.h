#pragma once

#include <common-qt/media_cli_utils.h>
#include <common-qt/media_filename_parser.h>

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

// Resolves playback targets, positions and probed media.

class QObject;
class QProcess;

struct PlaybackPosition {
  double lengthSeconds = 0.0;
  double timeSeconds = 0.0;
  bool found = false;
};

/// One ffprobe run's facts about a file, local or served.
struct ProbedMedia {
  QList<CommonUi::MediaChapter> chapters;
  double durationSeconds = 0.0;
};

using MediaChapter = CommonUi::MediaChapter;
using SeasonEpisodeNumber = CommonUi::SeasonEpisode;

namespace PlaybackResolver {

QString defaultHistoryLogPath();
PlaybackPosition latestPositionForPath(const QString &historyLogPath, const QString &mediaPath);
QList<MediaChapter> parseChaptersJson(const QByteArray &json);
QList<MediaChapter> probeChapters(const QString &filePath);
double parseDurationJson(const QByteArray &json);
double probeDuration(const QString &filePath);
/// One run; the http URL a peer serves is valid input.
ProbedMedia probeMedia(const QString &filePath);
bool isCreditsChapterTitle(const QString &title);
bool isInsideCreditsChapter(const QList<MediaChapter> &chapters, double positionSeconds);
bool isInsideShortFinalChapter(const QList<MediaChapter> &chapters, double positionSeconds);
bool isNearEndOfFile(const PlaybackPosition &position);
SeasonEpisodeNumber seasonEpisodeFromPath(const QString &path);
/// "S02E05 · name.mkv" (or "name.mkv" when the name carries no season).
/// Passed to mpv as `--force-media-title` so the window title shows the
/// episode instead of whatever title the container embeds.
QString mpvTitleForFile(const QString &filePath);
QString findNextEpisodeFile(const QString &currentPath, const SeasonEpisodeNumber &current);
[[nodiscard]] QString relocateRecordedPath(const QString &recordedPath, const QString &localFolder);
/// True when `position` lands inside a credits/short-final chapter or near EOF.
bool isEpisodeFinished(const PlaybackPosition &position,
                       const QList<MediaChapter> &chapters);
QString choosePlayTarget(const QString &currentPath, const PlaybackPosition &position,
                         const QList<MediaChapter> &chapters);
QString resolvePlayTarget(const QString &currentPath, const QString &historyLogPath,
                          std::optional<double> storedPositionSeconds);
bool openInMpv(const QString &filePath, const QString &itemID, double startSeconds);
/// Arguments for opening one local file in mpv, including the next episode
/// option when a sibling episode exists. The path is percent-encoded because
/// mpv parses script options as a comma-separated key/value list.
QStringList mpvArgumentsForFile(const QString &filePath, const QString &itemID,
                                double startSeconds);
/// `remotePath` is what the player reports as history, not the stream URL.
bool openRemoteInMpv(const QString &streamUrl, const QString &remotePath, const QString &itemID,
                     double startSeconds, const QString &nextStreamUrl = QString(),
                     const QString &nextRemotePath = QString());
/// `torrentSource` lets the mpv reporter store how to reopen the release;
/// `torrentFile` is its torrent-relative path, which keeps the season folder
/// that the stream URL's base name loses. When set, it also supplies the mpv
/// window title (see mpvTitleForFile); `title` is only the fallback.
QProcess *openStreamInMpv(const QString &streamUrl, const QString &title, const QString &itemID,
                          QObject *parent, double startSeconds = 0,
                          const QString &torrentSource = QString(),
                          const QString &torrentFile = QString(),
                          const QString &nextStreamUrl = QString(),
                          const QString &nextTorrentFile = QString());

}
