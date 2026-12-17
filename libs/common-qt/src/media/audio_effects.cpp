#include "common-qt/audio_effects.h"

#include "common-qt/audio_format_info.h"

#include <QFile>
#include <QFileInfo>
#include <QProcess>

namespace CommonUi {

namespace {

constexpr double kSilentGainDb = 0.01;

QString number(double value, int decimals = 1) {
  return QString::number(value, 'f', decimals);
}

QStringList effectFilters(const AudioEffects &effects) {
  QStringList filters;
  if (qAbs(effects.preampDb) >= kSilentGainDb) {
    filters << QStringLiteral("volume=%1dB").arg(number(effects.preampDb));
  }

  const QList<EqualizerBand> &bands = equalizerBands();
  for (int i = 0; i < bands.size() && i < effects.gains.size(); ++i) {
    if (qAbs(effects.gains.at(i)) < kSilentGainDb) {
      continue;
    }
    filters << QStringLiteral("equalizer=frequency=%1:width_type=o:width=1:gain=%2")
                   .arg(bands.at(i).frequencyHz)
                   .arg(number(effects.gains.at(i)));
  }
  return filters;
}

} // namespace

const QList<EqualizerBand> &equalizerBands() {
  static const QList<EqualizerBand> bands = {
      {60, "60"},     {170, "170"},   {310, "310"},   {600, "600"},   {1000, "1k"},
      {3000, "3k"},   {6000, "6k"},   {12000, "12k"}, {14000, "14k"}, {16000, "16k"},
  };
  return bands;
}

AudioEffects AudioEffects::flat() {
  AudioEffects effects;
  effects.gains = QList<double>(equalizerBands().size(), 0.0);
  return effects;
}

bool AudioEffects::equalizerIsFlat() const {
  if (qAbs(preampDb) >= kSilentGainDb) {
    return false;
  }
  for (const double gain : gains) {
    if (qAbs(gain) >= kSilentGainDb) {
      return false;
    }
  }
  return true;
}

bool AudioEffects::hasPitchOrTempo() const {
  return tempoPercent != 100 || pitchPercent != 0;
}

bool AudioEffects::isDefault() const { return equalizerIsFlat() && !hasPitchOrTempo(); }

double AudioEffects::pitchScale() const { return 1.0 + pitchPercent / 100.0; }

double AudioEffects::tempoScale() const { return tempoPercent / 100.0; }

QString mpvAudioFilter(const AudioEffects &effects, bool lowCpuPitch) {
  QStringList filters;
  const QStringList eqFilters = effectFilters(effects);
  if (!eqFilters.isEmpty()) {
    filters << QStringLiteral("lavfi=[%1]").arg(eqFilters.join(QLatin1Char(',')));
  }
  if (effects.pitchPercent != 0) {
    filters << QStringLiteral("rubberband=pitch-scale=%1%2")
                   .arg(number(effects.pitchScale(), 3),
                        lowCpuPitch ? QStringLiteral(":engine=faster") : QString());
  }
  return filters.join(QLatin1Char(','));
}

QString renderAudioFilter(const AudioEffects &effects) {
  QStringList filters;
  if (effects.hasPitchOrTempo()) {
    filters << QStringLiteral("rubberband=tempo=%1:pitch=%2:pitchq=quality:formant=preserved:"
                              "smoothing=on")
                   .arg(number(effects.tempoScale(), 3))
                   .arg(number(effects.pitchScale(), 3));
  }
  filters << effectFilters(effects);
  if (filters.isEmpty()) {
    filters << QStringLiteral("anull");
  }
  return QStringLiteral("[0:a]%1[aout]").arg(filters.join(QLatin1Char(',')));
}

QStringList renderAudioArgs(const AudioEffects &effects, const QString &inputFile,
                            const QString &outputFile) {
  QStringList args = {QStringLiteral("-y"),
                      QStringLiteral("-i"),
                      inputFile,
                      QStringLiteral("-filter_complex"),
                      renderAudioFilter(effects),
                      QStringLiteral("-map"),
                      QStringLiteral("[aout]"),
                      QStringLiteral("-map"),
                      QStringLiteral("0:v?"),
                      QStringLiteral("-c:v"),
                      QStringLiteral("copy"),
                      QStringLiteral("-map_metadata"),
                      QStringLiteral("0")};
  AudioEncodeOptions encodeOptions;
  if (QFileInfo::exists(inputFile)) {
    const AudioFormatInfo probed = AudioFormat::probeFile(inputFile);
    if (probed.isValid() && !probed.isFloat && probed.bitsPerSample > 0) {
      encodeOptions.bitsPerSample = probed.bitsPerSample;
    }
  }
  args << AudioFormat::ffmpegCodecArgs(outputFile, encodeOptions);
  args << outputFile;
  return args;
}

bool renderAudioFile(const AudioEffects &effects, const QString &inputFile,
                     const QString &outputFile) {
  if (inputFile.isEmpty() || outputFile.isEmpty() || !QFileInfo(inputFile).isFile() ||
      QFileInfo(inputFile) == QFileInfo(outputFile)) {
    return false;
  }

  QProcess process;
  process.start(QStringLiteral("ffmpeg"), renderAudioArgs(effects, inputFile, outputFile));
  const bool finished = process.waitForFinished(-1);
  if (!finished || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
      !QFileInfo(outputFile).isFile() || QFileInfo(outputFile).size() == 0) {
    QFile::remove(outputFile);
    return false;
  }
  return true;
}

} // namespace CommonUi
