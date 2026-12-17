#include "common-qt/media_cli_utils.h"

#include "common-qt/audio_format_info.h"
#include "common-qt/process_runner.h"
#include "media_lua_logic.h"

#include <common-qt/prelude.h>
#include <QTemporaryFile>


namespace CommonUi::MediaCli {

namespace {

double secondsValue(const QJsonValue &value) {
  if (value.isDouble()) {
    return value.toDouble();
  }
  if (value.isString()) {
    bool ok = false;
    const double seconds = value.toString().toDouble(&ok);
    return ok ? seconds : 0.0;
  }
  return 0.0;
}

}
QList<MediaChapter> parseChaptersJson(const QByteArray &json) {
  QList<MediaChapter> chapters;
  if (json.trimmed().isEmpty()) {
    return chapters;
  }
  const QJsonDocument document = QJsonDocument::fromJson(json);
  if (!document.isObject()) {
    return chapters;
  }

  const QJsonArray array = document.object().value(QStringLiteral("chapters")).toArray();
  chapters.reserve(array.size());
  for (const QJsonValue &value : array) {
    if (!value.isObject()) {
      continue;
    }
    const QJsonObject object = value.toObject();
    MediaChapter chapter;
    chapter.startSeconds = secondsValue(object.value(QStringLiteral("start_time")));
    chapter.endSeconds = secondsValue(object.value(QStringLiteral("end_time")));
    chapter.title = object.value(QStringLiteral("tags"))
                        .toObject()
                        .value(QStringLiteral("title"))
                        .toString();
    chapters.append(chapter);
  }
  return chapters;
}

QList<MediaChapter> probeChapters(const QString &filePath, int timeoutMs) {
  if (filePath.trimmed().isEmpty() || !QFileInfo(filePath).isFile()) {
    return {};
  }
  const QString ffprobe = QStandardPaths::findExecutable(QStringLiteral("ffprobe"));
  if (ffprobe.isEmpty()) {
    return {};
  }

  const ProcessResult result = ProcessRunner::runSync(
      ffprobe,
      {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-print_format"),
       QStringLiteral("json"), QStringLiteral("-show_chapters"), filePath},
      timeoutMs);
  if (!result.succeeded()) {
    return {};
  }
  return parseChaptersJson(result.standardOutput);
}

bool isCreditsChapterTitle(const QString &title) {
  return MediaLuaLogic::isCreditsChapterTitle(title);
}

bool isInsideCreditsChapter(const QList<MediaChapter> &chapters, double positionSeconds) {
  return MediaLuaLogic::isInsideCreditsChapter(chapters, positionSeconds);
}

bool isInsideShortFinalChapter(const QList<MediaChapter> &chapters, double positionSeconds) {
  return MediaLuaLogic::isInsideShortFinalChapter(chapters, positionSeconds);
}

QString audioRangeFilter(const QString &operation, qint64 startMs, qint64 endMs) {
  const qint64 safeStart = qMax<qint64>(0, startMs);
  const qint64 safeEnd = qMax(safeStart, endMs);
  const QString start = QString::number(safeStart / 1000.0, 'f', 3);
  const QString end = QString::number(safeEnd / 1000.0, 'f', 3);
  const QString duration =
      QString::number(qMax<qint64>(50, safeEnd - safeStart) / 1000.0, 'f', 3);

  if (operation == QLatin1String("Trim")) {
    return QStringLiteral("aselect='not(between(t,%1,%2))',asetpts=N/SR/TB").arg(start, end);
  }
  if (operation == QLatin1String("Crop")) {
    return QStringLiteral("aselect='between(t,%1,%2)',asetpts=N/SR/TB").arg(start, end);
  }
  // afade rests at silence outside its interval, so a mid-track fade without
  // `enable` mutes everything before it (fade in) or after it (fade out).
  // Gating the filter leaves the rest of the track at its own level.
  if (operation == QLatin1String("Fade In")) {
    return QStringLiteral("afade=t=in:st=%1:d=%2:enable='between(t,%1,%3)'")
        .arg(start)
        .arg(duration)
        .arg(end);
  }
  if (operation == QLatin1String("Fade Out")) {
    return QStringLiteral("afade=t=out:st=%1:d=%2:enable='between(t,%1,%3)'")
        .arg(start)
        .arg(duration)
        .arg(end);
  }
  return {};
}

bool applyAudioEdit(const QString &inputFile, const QString &outputFile,
                    const QString &operation, qint64 startMs, qint64 endMs) {
  if (inputFile.isEmpty() || outputFile.isEmpty() || !QFileInfo(inputFile).isFile()) {
    return false;
  }

  const QString chain = audioRangeFilter(operation, startMs, endMs);
  if (chain.isEmpty()) {
    return false;
  }
  const QString filter = QStringLiteral("[0:a]%1[aout]").arg(chain);

  QStringList args = {QStringLiteral("-y"), QStringLiteral("-i"), inputFile,
                      QStringLiteral("-filter_complex"), filter,
                      QStringLiteral("-map"), QStringLiteral("[aout]"),
                      QStringLiteral("-map_metadata"), QStringLiteral("0")};
  if (QFileInfo(outputFile).suffix().compare(QLatin1String("wav"), Qt::CaseInsensitive) != 0) {
    args << QStringLiteral("-map") << QStringLiteral("0:v?")
         << QStringLiteral("-c:v") << QStringLiteral("copy");
  }
  AudioEncodeOptions encodeOptions;
  if (QFileInfo(outputFile).suffix().compare(QLatin1String("wav"), Qt::CaseInsensitive) == 0) {
    // Audio edits are intermediate renders. Keep them floating point so a
    // chain of edits does not repeatedly quantize back to the source depth.
    encodeOptions.floatOutput = true;
  } else {
    const AudioFormatInfo probed = AudioFormat::probeFile(inputFile);
    if (probed.isValid() && !probed.isFloat && probed.bitsPerSample > 0) {
      encodeOptions.bitsPerSample = probed.bitsPerSample;
    }
  }
  args << AudioFormat::ffmpegCodecArgs(outputFile, encodeOptions);
  args << outputFile;

  // An edit legitimately takes minutes on a feature-length file; 0 disables the
  // timeout rather than killing the encode halfway through.
  const ProcessResult result = ProcessRunner::runSync(QStringLiteral("ffmpeg"), args, 0);
  return result.succeeded() && QFileInfo(outputFile).isFile();
}

QImage extractVideoThumbnail(const QString &filePath, int seekSeconds, const QSize &targetSize) {
  if (filePath.trimmed().isEmpty() || !QFileInfo(filePath).isFile()) {
    return {};
  }

  const QString width = QString::number(qMax(1, targetSize.width()));
  const QString height = QString::number(qMax(1, targetSize.height()));

  // ffmpegthumbnailer honours embedded album/cover art and is much faster on
  // containers it understands. It writes a file, so use a temporary one.
  const QString thumbnailer = QStandardPaths::findExecutable(QStringLiteral("ffmpegthumbnailer"));
  if (!thumbnailer.isEmpty()) {
    QTemporaryFile output(QDir::tempPath() + QStringLiteral("/common-qt-thumb-XXXXXX.jpg"));
    if (output.open()) {
      const QString outputPath = output.fileName();
      output.close();
      const ProcessResult result = ProcessRunner::runSync(
          thumbnailer,
          {QStringLiteral("-i"), filePath, QStringLiteral("-o"), outputPath,
           QStringLiteral("-s"), width, QStringLiteral("-q"), QStringLiteral("3")},
          3000);
      if (result.succeeded()) {
        const QImage image(outputPath);
        if (!image.isNull()) {
          return image;
        }
      }
    }
  }

  const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if (ffmpeg.isEmpty()) {
    return {};
  }

  const ProcessResult result = ProcessRunner::runSync(
      ffmpeg,
      {QStringLiteral("-ss"), QString::number(qMax(0, seekSeconds)), QStringLiteral("-i"), filePath,
       QStringLiteral("-vframes"), QStringLiteral("1"), QStringLiteral("-vf"),
       QStringLiteral("scale=%1:%2:force_original_aspect_ratio=decrease").arg(width, height),
       QStringLiteral("-f"), QStringLiteral("image2pipe"), QStringLiteral("-vcodec"),
       QStringLiteral("png"), QStringLiteral("-")},
      5000);
  if (!result.succeeded()) {
    return {};
  }
  return QImage::fromData(result.standardOutput, "PNG");
}

}
