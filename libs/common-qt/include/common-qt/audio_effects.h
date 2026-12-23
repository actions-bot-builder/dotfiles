#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QtMath>

namespace CommonUi {

/// Centre frequency and short label of one equalizer band.
struct EqualizerBand {
  int frequencyHz;
  const char *label;
};

/// The player's bands, low to high: the ten frequencies of the classic
/// ten-band graphical equalizer.
const QList<EqualizerBand> &equalizerBands();

/// Equalizer, pitch and tempo applied to live playback and rendered exports.
/// `gains` holds one dB value per equalizerBands() entry; `preampDb` is the
/// overall output gain.
struct AudioEffects {
  QList<double> gains;
  double preampDb = 0.0;
  int tempoPercent = 100;
  int pitchPercent = 0;

  static AudioEffects flat();

  /// True when playback would sound exactly like the untouched file.
  bool isDefault() const;
  bool equalizerIsFlat() const;
  bool hasPitchOrTempo() const;

  /// Pitch as a frequency scale: +12% is 1.12.
  double pitchScale() const;
  double tempoScale() const;

  bool operator==(const AudioEffects &other) const {
    if (qAbs(preampDb - other.preampDb) > 1e-4 || tempoPercent != other.tempoPercent ||
        pitchPercent != other.pitchPercent || gains.size() != other.gains.size()) {
      return false;
    }
    for (int i = 0; i < gains.size(); ++i) {
      if (qAbs(gains.at(i) - other.gains.at(i)) > 1e-4) {
        return false;
      }
    }
    return true;
  }

  bool operator!=(const AudioEffects &other) const { return !(*this == other); }
};

/// mpv's `af` chain for the effects, empty when no filter is needed. Tempo is
/// not part of it: mpv's speed property changes tempo while keeping the pitch.
QString mpvAudioFilter(const AudioEffects &effects, bool lowCpuPitch = false);

/// The `-filter_complex` graph used to bake the effects into a file.
QString renderAudioFilter(const AudioEffects &effects);

/// Complete `ffmpeg` argument list rendering `inputFile` to `outputFile`.
QStringList renderAudioArgs(const AudioEffects &effects, const QString &inputFile,
                            const QString &outputFile);

/// Renders a copy of `inputFile` with `effects` applied to `outputFile`.
/// Blocking: run it off the GUI thread. Returns false and removes the partial
/// output when ffmpeg cannot be started or fails.
bool renderAudioFile(const AudioEffects &effects, const QString &inputFile,
                     const QString &outputFile);

} // namespace CommonUi
