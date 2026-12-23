#include "common-qt/audio_format_info.h"

#include "common-qt/process_runner.h"

#include <common-qt/prelude.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>
#include <limits>

namespace CommonUi {

namespace {

int parseIntField(const QJsonValue &val) {
  if (val.isDouble()) {
    return val.toInt();
  }
  if (val.isString()) {
    bool ok = false;
    const int parsed = val.toString().toInt(&ok);
    return ok ? parsed : 0;
  }
  return 0;
}

qint64 parseInt64Field(const QJsonValue &val) {
  if (val.isDouble()) {
    return static_cast<qint64>(val.toDouble());
  }
  if (val.isString()) {
    bool ok = false;
    const qint64 parsed = val.toString().toLongLong(&ok);
    return ok ? parsed : 0;
  }
  return 0;
}

double parseDoubleField(const QJsonValue &val) {
  if (val.isDouble()) {
    return val.toDouble();
  }
  if (val.isString()) {
    bool ok = false;
    const double parsed = val.toString().toDouble(&ok);
    return ok ? parsed : 0.0;
  }
  return 0.0;
}

void inferSampleFormatDetails(const QString &sampleFmt, const QString &codec, int *bits,
                              bool *isFloat) {
  const QString fmt = sampleFmt.trimmed().toLower();
  const QString c = codec.trimmed().toLower();

  if (fmt.startsWith(QLatin1String("flt")) || c.contains(QLatin1String("f32"))) {
    *isFloat = true;
    if (*bits <= 0) {
      *bits = 32;
    }
    return;
  }
  if (fmt.startsWith(QLatin1String("dbl")) || c.contains(QLatin1String("f64"))) {
    *isFloat = true;
    if (*bits <= 0) {
      *bits = 64;
    }
    return;
  }
  if (*bits > 0) {
    return;
  }
  if (fmt.startsWith(QLatin1String("u8")) || c.contains(QLatin1String("u8")) ||
      c.contains(QLatin1String("s8"))) {
    *bits = 8;
  } else if (fmt.startsWith(QLatin1String("s16")) || c.contains(QLatin1String("16"))) {
    *bits = 16;
  } else if (c.contains(QLatin1String("24"))) {
    *bits = 24;
  } else if (fmt.startsWith(QLatin1String("s32")) || c.contains(QLatin1String("32"))) {
    *bits = 32;
  } else if (fmt.startsWith(QLatin1String("s64")) || c.contains(QLatin1String("64"))) {
    *bits = 64;
  }
}

QString defaultChannelLayout(int channels) {
  switch (channels) {
  case 1:
    return QStringLiteral("mono");
  case 2:
    return QStringLiteral("stereo");
  case 3:
    return QStringLiteral("2.1");
  case 4:
    return QStringLiteral("quad");
  case 5:
    return QStringLiteral("4.1");
  case 6:
    return QStringLiteral("5.1");
  case 7:
    return QStringLiteral("6.1");
  case 8:
    return QStringLiteral("7.1");
  default:
    return channels > 0 ? QStringLiteral("%1ch").arg(channels) : QString();
  }
}

} // namespace

bool AudioFormatInfo::isLossless() const {
  const QString c = codec.trimmed().toLower();
  return c == QLatin1String("flac") || c == QLatin1String("alac") ||
         c == QLatin1String("wavpack") || c == QLatin1String("ape") ||
         c == QLatin1String("tta") || c.startsWith(QLatin1String("pcm_"));
}

QString AudioFormatInfo::summaryText() const {
  if (!isValid()) {
    return {};
  }
  QStringList parts;
  if (!codec.isEmpty()) {
    parts << codec.toUpper();
  }
  parts << QStringLiteral("%1 Hz").arg(sampleRate);
  if (bitsPerSample > 0) {
    parts << (isFloat ? QStringLiteral("%1-bit float").arg(bitsPerSample)
                      : QStringLiteral("%1-bit").arg(bitsPerSample));
  }
  const QString layout = channelLayout.isEmpty() ? defaultChannelLayout(channels) : channelLayout;
  if (!layout.isEmpty()) {
    parts << layout;
  }
  return parts.join(QStringLiteral(" · "));
}

namespace AudioFormat {

AudioFormatInfo parseFfprobeJson(const QByteArray &json) {
  AudioFormatInfo info;
  if (json.trimmed().isEmpty()) {
    return info;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(json);
  if (!doc.isObject()) {
    return info;
  }
  const QJsonObject root = doc.object();
  const QJsonArray streams = root.value(QStringLiteral("streams")).toArray();
  QJsonObject audioStream;
  for (const QJsonValue &v : streams) {
    if (!v.isObject()) {
      continue;
    }
    const QJsonObject obj = v.toObject();
    const QString codecType = obj.value(QStringLiteral("codec_type")).toString();
    if (codecType.isEmpty() || codecType == QLatin1String("audio")) {
      audioStream = obj;
      break;
    }
  }
  if (audioStream.isEmpty()) {
    return info;
  }

  info.codec = audioStream.value(QStringLiteral("codec_name")).toString().trimmed();
  info.sampleFormat = audioStream.value(QStringLiteral("sample_fmt")).toString().trimmed();
  info.sampleRate = parseIntField(audioStream.value(QStringLiteral("sample_rate")));
  info.channels = parseIntField(audioStream.value(QStringLiteral("channels")));
  info.channelLayout = audioStream.value(QStringLiteral("channel_layout")).toString().trimmed();
  if (info.channelLayout.isEmpty() && info.channels > 0) {
    info.channelLayout = defaultChannelLayout(info.channels);
  }

  const int rawBits = parseIntField(audioStream.value(QStringLiteral("bits_per_raw_sample")));
  const int streamBits = parseIntField(audioStream.value(QStringLiteral("bits_per_sample")));
  info.bitsPerSample = rawBits > 0 ? rawBits : streamBits;
  inferSampleFormatDetails(info.sampleFormat, info.codec, &info.bitsPerSample, &info.isFloat);

  qint64 totalSamples = 0;
  if (info.sampleRate > 0) {
    const qint64 durationTicks = parseInt64Field(audioStream.value(QStringLiteral("duration_ts")));
    const QString timeBase = audioStream.value(QStringLiteral("time_base")).toString();
    const QStringList fraction = timeBase.split(QLatin1Char('/'));
    if (durationTicks > 0 && fraction.size() == 2) {
      bool numeratorOk = false;
      bool denominatorOk = false;
      const qint64 numerator = fraction.at(0).toLongLong(&numeratorOk);
      const qint64 denominator = fraction.at(1).toLongLong(&denominatorOk);
      if (numeratorOk && denominatorOk && numerator > 0 && denominator > 0) {
        const long double seconds = static_cast<long double>(durationTicks) * numerator /
                                    static_cast<long double>(denominator);
        const long double samples = seconds * info.sampleRate;
        if (samples > 0 && samples <= std::numeric_limits<qint64>::max()) {
          totalSamples = static_cast<qint64>(std::llround(samples));
        }
      }
    }
  }
  if (totalSamples <= 0 && info.sampleRate > 0) {
    double durationSec = parseDoubleField(audioStream.value(QStringLiteral("duration")));
    if (durationSec <= 0.0) {
      durationSec = parseDoubleField(
          root.value(QStringLiteral("format")).toObject().value(QStringLiteral("duration")));
    }
    if (durationSec > 0.0) {
      totalSamples = static_cast<qint64>(std::llround(durationSec * info.sampleRate));
    }
  }
  info.totalSamples = std::max<qint64>(0, totalSamples);
  return info;
}

AudioFormatInfo probeFile(const QString &filePath, int timeoutMs) {
  if (filePath.trimmed().isEmpty() || !QFileInfo(filePath).isFile()) {
    return {};
  }
  const QString ffprobe = QStandardPaths::findExecutable(QStringLiteral("ffprobe"));
  if (ffprobe.isEmpty()) {
    return {};
  }
  const ProcessResult result = ProcessRunner::runSync(
      ffprobe,
      {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-select_streams"),
       QStringLiteral("a:0"), QStringLiteral("-show_entries"),
       QStringLiteral("stream=codec_type,codec_name,sample_rate,channels,channel_layout,"
                      "bits_per_raw_sample,bits_per_sample,sample_fmt,duration_ts,duration,time_base"),
       QStringLiteral("-show_entries"), QStringLiteral("format=duration"),
       QStringLiteral("-print_format"), QStringLiteral("json"), filePath},
      timeoutMs);
  if (!result.succeeded()) {
    return {};
  }
  return parseFfprobeJson(result.standardOutput);
}

QStringList supportedExtensions() {
  return {QStringLiteral("mp3"), QStringLiteral("flac"), QStringLiteral("ogg"),
          QStringLiteral("m4a"), QStringLiteral("opus"), QStringLiteral("wav")};
}

QString fileDialogFilter() {
  return QStringLiteral(
      "Audio files (*.mp3 *.wav *.flac *.ogg *.opus *.m4a *.aac *.aiff *.wma);;"
      "MP3 (*.mp3);;WAV (*.wav);;FLAC (*.flac);;Ogg / Opus (*.ogg *.opus);;"
      "AAC / M4A (*.m4a *.aac);;All files (*)");
}

QStringList ffmpegCodecArgs(const QString &outputPath, const AudioEncodeOptions &options) {
  QString ext = QFileInfo(outputPath).suffix().toLower();
  if (ext.isEmpty()) {
    ext = outputPath.trimmed().toLower();
  }

  if (ext == QLatin1String("wav")) {
    if (options.floatOutput) {
      return {QStringLiteral("-c:a"), QStringLiteral("pcm_f32le")};
    }
    if (options.bitsPerSample == 24) {
      return {QStringLiteral("-c:a"), QStringLiteral("pcm_s24le")};
    }
    if (options.bitsPerSample == 32) {
      return {QStringLiteral("-c:a"), QStringLiteral("pcm_s32le")};
    }
    return {QStringLiteral("-c:a"), QStringLiteral("pcm_s16le")};
  }

  if (ext == QLatin1String("flac")) {
    QStringList args;
    const int level = std::clamp(options.flacCompressionLevel, 0, 8);
    if (options.bitsPerSample == 32) {
      // FFmpeg requires -strict experimental (-2) for 32-bit FLAC encoding.
      args << QStringLiteral("-strict") << QStringLiteral("-2");
    }
    args << QStringLiteral("-c:a") << QStringLiteral("flac");
    if (options.bitsPerSample == 16) {
      args << QStringLiteral("-sample_fmt") << QStringLiteral("s16")
           << QStringLiteral("-bits_per_raw_sample") << QStringLiteral("16");
    } else if (options.bitsPerSample == 24) {
      args << QStringLiteral("-sample_fmt") << QStringLiteral("s32")
           << QStringLiteral("-bits_per_raw_sample") << QStringLiteral("24");
    } else if (options.bitsPerSample == 32) {
      args << QStringLiteral("-sample_fmt") << QStringLiteral("s32")
           << QStringLiteral("-bits_per_raw_sample") << QStringLiteral("32");
    }
    args << QStringLiteral("-compression_level") << QString::number(level);
    return args;
  }

  if (ext == QLatin1String("ogg")) {
    return {QStringLiteral("-c:a"), QStringLiteral("libvorbis"), QStringLiteral("-q:a"),
            QStringLiteral("6")};
  }
  if (ext == QLatin1String("m4a") || ext == QLatin1String("aac") ||
      ext == QLatin1String("mp4")) {
    const int kbps = options.bitrateKbps > 0 ? options.bitrateKbps : 256;
    return {QStringLiteral("-c:a"), QStringLiteral("aac"), QStringLiteral("-b:a"),
            QStringLiteral("%1k").arg(kbps)};
  }
  if (ext == QLatin1String("opus")) {
    const int kbps = options.bitrateKbps > 0 ? options.bitrateKbps : 192;
    return {QStringLiteral("-c:a"), QStringLiteral("libopus"), QStringLiteral("-b:a"),
            QStringLiteral("%1k").arg(kbps)};
  }
  if (ext == QLatin1String("mp3")) {
    return {QStringLiteral("-c:a"), QStringLiteral("libmp3lame"), QStringLiteral("-q:a"),
            QStringLiteral("0")};
  }
  return {QStringLiteral("-c:a"), QStringLiteral("libmp3lame"), QStringLiteral("-q:a"),
          QStringLiteral("0")};
}

bool ffmpegSupportsSoxr() {
  static const bool supported = []() {
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
      return false;
    }
    const ProcessResult result = ProcessRunner::runSync(
        ffmpeg, {QStringLiteral("-hide_banner"), QStringLiteral("-h"),
                 QStringLiteral("filter=aresample")},
        3000);
    if (!result.succeeded()) {
      return false;
    }
    return result.standardOutput.contains("soxr");
  }();
  return supported;
}

QString ffmpegResampleFilter(int targetSampleRate) {
  const int rate = std::clamp(targetSampleRate, 8000, 192000);
  if (ffmpegSupportsSoxr()) {
    return QStringLiteral("aresample=%1:resampler=soxr:precision=28").arg(rate);
  }
  return QStringLiteral("aresample=%1").arg(rate);
}

} // namespace AudioFormat

} // namespace CommonUi
