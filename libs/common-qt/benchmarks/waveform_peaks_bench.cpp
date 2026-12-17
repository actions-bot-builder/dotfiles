// Cost of one waveform: the ffmpeg decode behind AudioPeaks::compute(), which
// is what a WaveformBar waits for, measured cold and from its own cache.
//
//   c++ -std=c++23 -O2 -DNDEBUG $(pkg-config --cflags Qt6Core) -I include \
//     benchmarks/waveform_peaks_bench.cpp src/media/audio_peaks.cpp \
//     $(pkg-config --libs Qt6Core) -o /tmp/waveform-peaks-bench
//   /tmp/waveform-peaks-bench /tmp/audiobook.mp3 1200

#include <common-qt/audio_peaks.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTextStream>

#include <sys/resource.h>

#include <atomic>
#include <memory>

namespace {

/// Highest resident set the process has reached, from the kernel's own account.
qint64 peakRssKiB() {
  rusage usage{};
  if (getrusage(RUSAGE_SELF, &usage) != 0) {
    return -1;
  }
  return usage.ru_maxrss;
}

} // namespace

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  const QStringList args = app.arguments();
  QTextStream out(stdout);
  if (args.size() < 2) {
    QTextStream(stderr) << "usage: waveform_peaks_bench <audio file> [columns]\n";
    return 2;
  }

  const QString path = args.at(1);
  const int columns = args.size() > 2 ? args.at(2).toInt() : 1200;
  QTemporaryDir cacheDir;
  if (!cacheDir.isValid()) {
    QTextStream(stderr) << "cannot create a cache directory\n";
    return 1;
  }

  const auto cancelled = std::make_shared<std::atomic_bool>(false);
  QElapsedTimer timer;
  timer.start();
  const CommonUi::AudioPeaks::PeakData cold =
      CommonUi::AudioPeaks::compute(path, columns, cancelled, cacheDir.path());
  const qint64 coldMs = timer.elapsed();

  timer.restart();
  const CommonUi::AudioPeaks::PeakData warm =
      CommonUi::AudioPeaks::compute(path, columns, cancelled, cacheDir.path());
  const qint64 warmMs = timer.elapsed();

  out << "file=" << path << '\n'
      << "size_mib=" << QFileInfo(path).size() / (1024.0 * 1024.0) << '\n'
      << "columns=" << columns << '\n'
      << "cold_ms=" << coldMs << '\n'
      << "warm_ms=" << warmMs << '\n'
      << "peak_rss_mib=" << peakRssKiB() / 1024.0 << '\n'
      << "ok=" << (cold.ok() && warm.ok()) << '\n';
  if (!cold.error.isEmpty()) {
    out << "error=" << cold.error << '\n';
  }
  return cold.ok() ? 0 : 1;
}
