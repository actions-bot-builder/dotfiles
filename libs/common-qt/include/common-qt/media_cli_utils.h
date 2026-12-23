#pragma once

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QSize>
#include <QString>

namespace CommonUi {

/// One container chapter, as reported by ffprobe.
struct MediaChapter {
  double startSeconds = 0.0;
  double endSeconds = 0.0;
  QString title;
};

/// ffmpeg/ffprobe command-line helpers for media applications.
///
/// Everything here is a CLI invocation with a structured result: none of the
/// applications link libav*, so this is the one place that knows the arguments,
/// the JSON shape and the failure modes of those tools. Blocking calls must run
/// off the GUI thread unless the comment says otherwise.
namespace MediaCli {

/// Parses the JSON printed by `ffprobe -print_format json -show_chapters`.
QList<MediaChapter> parseChaptersJson(const QByteArray &json);

/// Chapter list for `filePath`, empty when the file has none, ffprobe is
/// missing or the probe fails. Blocking (bounded by `timeoutMs`).
QList<MediaChapter> probeChapters(const QString &filePath, int timeoutMs = 5000);

/// True when a chapter title marks the ending of an episode. Anime releases use
/// "ED" and "Staff Roll", TV releases use "End Credits"/"Outro"; titles often
/// compound the word ("Credits start", "credits_end").
bool isCreditsChapterTitle(const QString &title);

/// True when `positionSeconds` falls in an ending chapter and no later chapter
/// is ordinary playable content (a post-credits scene keeps the file playing).
/// A stop in the credits or in the next-episode preview that follows them both
/// count as finished, because "Next"/"Preview" is the tail of the episode.
bool isInsideCreditsChapter(const QList<MediaChapter> &chapters, double positionSeconds);

/// True when `positionSeconds` falls in the file's last chapter and that
/// chapter is shorter than twenty seconds: the epilogue, endcard or stinger
/// releases append after the credits. The name does not matter, only that the
/// stop is inside a short tail chapter, so a stop there means the episode has
/// played out.
bool isInsideShortFinalChapter(const QList<MediaChapter> &chapters, double positionSeconds);

/// Filter chain (without input or output labels) for Trim, Crop, "Fade In" or
/// "Fade Out". A fade is gated to the selection, so the audio before and after
/// it keeps its level instead of being silenced by the ramp's resting state.
/// Empty for an unknown operation.
QString audioRangeFilter(const QString &operation, qint64 startMs, qint64 endMs);

/// Applies Trim, Crop, "Fade In" or "Fade Out" to `inputFile` and writes
/// `outputFile`. Returns false when ffmpeg cannot be started or fails.
/// Blocking; may take minutes for a long file.
bool applyAudioEdit(const QString &inputFile, const QString &outputFile,
                    const QString &operation, qint64 startMs, qint64 endMs);

/// One video frame at `seekSeconds`, scaled to fit `targetSize`. Tries
/// ffmpegthumbnailer first (it honours the container's own thumbnail) and then
/// ffmpeg; returns a null image when neither produces one. Blocking.
QImage extractVideoThumbnail(const QString &filePath, int seekSeconds = 5,
                             const QSize &targetSize = QSize(96, 54));

}
}