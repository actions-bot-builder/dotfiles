#pragma once

#include <QString>
#include <QVector>

#include <atomic>
#include <memory>

namespace CommonUi::AudioPeaks {

/// RMS and peak columns for one audio file, each value in [0, 1].
struct PeakData {
  QVector<float> peaks;
  QVector<float> rms;
  QString error;
  bool cancelled = false;

  bool ok() const { return error.isEmpty() && !cancelled && !peaks.isEmpty(); }
};

/// Decodes `filePath` to mono 16-bit PCM at 2 kHz and buckets it into
/// `peakCount` columns. Blocking; call from a worker thread. `cancelled` is an
/// optional shared flag polled between ffmpeg reads. Results are cached by
/// source path, size, modification time and peak count under
/// `$XDG_CACHE_HOME/common-qt/waveforms`;
/// `cacheDirectory` overrides that directory (tests use it).
PeakData compute(const QString &filePath, int peakCount,
                 std::shared_ptr<const std::atomic_bool> cancelled = {},
                 const QString &cacheDirectory = {});

/// Removes the cached peaks for `filePath`, whatever peak count produced them.
void clearCache(const QString &filePath, const QString &cacheDirectory = {});

} // namespace CommonUi::AudioPeaks
