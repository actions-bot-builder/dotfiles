#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QtGlobal>

namespace CommonUi {

/// Stream-level audio properties probed from a container before decoding.
struct AudioFormatInfo {
  QString codec;
  QString channelLayout;
  QString sampleFormat;
  int sampleRate = 0;
  int bitsPerSample = 0;
  int channels = 0;
  qint64 totalSamples = 0;
  bool isFloat = false;

  bool isValid() const { return sampleRate > 0 && channels > 0; }
  bool isLossless() const;
  QString summaryText() const;

  bool operator==(const AudioFormatInfo &other) const = default;
};

/// Explicit audio encoding parameters passed to ffmpeg.
struct AudioEncodeOptions {
  int sampleRate = 0;           ///< >0 requests explicit `-ar` when needed by caller.
  int channels = 0;             ///< >0 requests explicit `-ac` when needed by caller.
  int bitsPerSample = 0;        ///< 0 = automatic, else 16, 24, or 32.
  int flacCompressionLevel = 5; ///< 0..8 for FLAC.
  bool floatOutput = false;     ///< True selects `pcm_f32le` for WAV outputs.
  int bitrateKbps = 0;          ///< Optional bitrate override for AAC/Opus.
};

namespace AudioFormat {

/// Containers the shared media components can scan, play, probe and tag. The
/// dialog filter below adds the import-only formats the editor accepts.
QStringList supportedExtensions();

/// File-dialog filter string advertising every importable audio container.
QString fileDialogFilter();

/// Parses `ffprobe -print_format json -show_streams -show_format` JSON output
/// for the first audio stream.
AudioFormatInfo parseFfprobeJson(const QByteArray &json);

/// Probes `filePath` via `ffprobe`. Returns an invalid struct when probing fails.
AudioFormatInfo probeFile(const QString &filePath, int timeoutMs = 5000);

/// Returns canonical ffmpeg audio encoder arguments for `outputPath`.
QStringList ffmpegCodecArgs(const QString &outputPath, const AudioEncodeOptions &options = {});

/// True when the `ffmpeg` binary in PATH supports libsoxr inside `aresample`.
bool ffmpegSupportsSoxr();

/// Returns an `-af` filter string that resamples to `targetSampleRate`, preferring
/// libsoxr when compiled into ffmpeg.
QString ffmpegResampleFilter(int targetSampleRate);

} // namespace AudioFormat

} // namespace CommonUi
