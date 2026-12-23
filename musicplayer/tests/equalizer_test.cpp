#include "ui/config.h"
#include "ui/equalizer_button.h"
#include "ui/mainwindow.h"

#include <common-qt/audio_effects.h>
#include <common-qt/badge_button.h>
#include <common-qt/effect_slider_popover.h>
#include <common-qt/equalizer_panel.h>
#include <common-qt/equalizer_presets.h>
#include <common-qt/json_store.h>
#include <common-qt/media_cli_utils.h>
#include <common-qt/style_contract.h>
#include <common-qt/theme.h>

using CommonUi::AudioEffects;
using CommonUi::EffectSliderPopover;
using CommonUi::EqualizerBand;
using CommonUi::EqualizerPanel;
using CommonUi::EqualizerPreset;
using CommonUi::equalizerBands;
using CommonUi::mpvAudioFilter;
using CommonUi::renderAudioArgs;
using CommonUi::renderAudioFile;
using CommonUi::renderAudioFilter;
namespace EqualizerPresets = CommonUi::EqualizerPresets;

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QSlider>
#include <QSplitter>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QTest>

namespace {

QStringList presetNames(const QList<EqualizerPreset> &presets) {
  QStringList names;
  for (const EqualizerPreset &preset : presets) {
    names.append(preset.name);
  }
  return names;
}

bool runFfmpeg(const QStringList &args, int timeoutMs = 60000) {
  QProcess process;
  process.start(QStringLiteral("ffmpeg"), args);
  return process.waitForFinished(timeoutMs) && process.exitStatus() == QProcess::NormalExit &&
         process.exitCode() == 0;
}

QString makeSine(QTemporaryDir &dir, int seconds) {
  QString path = dir.filePath(QStringLiteral("sine-%1.wav").arg(seconds));
  if (!runFfmpeg({QStringLiteral("-hide_banner"), QStringLiteral("-v"), QStringLiteral("error"),
                  QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
                  QStringLiteral("sine=frequency=440:duration=%1").arg(seconds),
                  QStringLiteral("-y"), path})) {
    return {};
  }
  return path;
}

bool runFilter(const QString &input, const QString &chain, const QString &output) {
  return runFfmpeg({QStringLiteral("-hide_banner"), QStringLiteral("-v"),
                    QStringLiteral("error"), QStringLiteral("-y"), QStringLiteral("-i"), input,
                    QStringLiteral("-filter_complex"),
                    QStringLiteral("[0:a]%1[aout]").arg(chain), QStringLiteral("-map"),
                    QStringLiteral("[aout]"), QStringLiteral("-c:a"),
                    QStringLiteral("pcm_s16le"), output});
}

double meanVolumeDb(const QString &path, double atSeconds) {
  QProcess process;
  process.start(QStringLiteral("ffmpeg"),
                {QStringLiteral("-hide_banner"), QStringLiteral("-v"), QStringLiteral("info"),
                 QStringLiteral("-ss"), QString::number(atSeconds, 'f', 2), QStringLiteral("-t"),
                 QStringLiteral("0.1"), QStringLiteral("-i"), path, QStringLiteral("-af"),
                 QStringLiteral("volumedetect"), QStringLiteral("-f"), QStringLiteral("null"),
                 QStringLiteral("-")});
  if (!process.waitForFinished(30000)) {
    return -999.0;
  }
  const QString output = QString::fromUtf8(process.readAllStandardError());
  static const QRegularExpression expression(QStringLiteral("mean_volume: ([-0-9.]+) dB"));
  const QRegularExpressionMatch match = expression.match(output);
  return match.hasMatch() ? match.captured(1).toDouble() : -999.0;
}

double mediaDurationSeconds(const QString &path) {
  QProcess process;
  process.start(QStringLiteral("ffprobe"),
                {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-show_entries"),
                 QStringLiteral("format=duration"), QStringLiteral("-of"),
                 QStringLiteral("default=nw=1:nk=1"), path});
  if (!process.waitForFinished(10000)) {
    return -1.0;
  }
  return QString::fromUtf8(process.readAllStandardOutput()).trimmed().toDouble();
}

// The badge is painted last, so the bottom-right pixel carries its accent over
// whatever fill or label is underneath.
bool hasRedBadge(QWidget *button) {
  const QImage shot = button->grab().toImage();
  const QColor badge = shot.pixelColor(shot.width() - 4, shot.height() - 4);
  return badge.red() > badge.green() + 40 && badge.red() > badge.blue() + 40;
}

} // namespace

class EqualizerTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void bandsDescribeTheTenBandEqualizer();
  void defaultEffectsProduceNoFilter();
  void effectsBecomeMpvAndRenderFilters();
  void builtInPresetsMatchTheMenu();
  void customPresetsRoundTripAndReplace();
  void exportFolderLivesInTheMachineCache();
  void downloadRendersTempoIntoTheFile();
  void midTrackFadesKeepTheRestOfTheTrack();
  void panelStartsFlatAndUnlocksSaving();
  void windowTogglesTheDeckAndItsBadge();

private:
  QTemporaryDir m_temp;
  QString m_musicDir;
};

void EqualizerTest::initTestCase() {
  QVERIFY(m_temp.isValid());
  qputenv("XDG_CONFIG_HOME", m_temp.filePath(QStringLiteral("config")).toUtf8());
  qputenv("XDG_DATA_HOME", m_temp.filePath(QStringLiteral("share")).toUtf8());
  qputenv("XDG_CACHE_HOME", m_temp.filePath(QStringLiteral("cache")).toUtf8());

  m_musicDir = m_temp.filePath(QStringLiteral("music"));
  const QString playlistDir = m_temp.filePath(QStringLiteral("playlists"));
  QVERIFY(QDir().mkpath(m_musicDir));
  QVERIFY(QDir().mkpath(playlistDir));

  PlayerConfig config;
  config.musicFolders = {m_musicDir};
  config.playlistsDirectory = playlistDir;
  config.save();
}

void EqualizerTest::bandsDescribeTheTenBandEqualizer() {
  const QList<EqualizerBand> &bands = equalizerBands();
  QCOMPARE(bands.size(), 10);
  QCOMPARE(bands.first().frequencyHz, 60);
  QCOMPARE(QString::fromLatin1(bands.first().label), QStringLiteral("60"));
  QCOMPARE(bands.last().frequencyHz, 16000);
  QCOMPARE(QString::fromLatin1(bands.last().label), QStringLiteral("16k"));
  for (int i = 1; i < bands.size(); ++i) {
    QVERIFY(bands.at(i).frequencyHz > bands.at(i - 1).frequencyHz);
  }
  QCOMPARE(AudioEffects::flat().gains.size(), bands.size());
}

void EqualizerTest::defaultEffectsProduceNoFilter() {
  const AudioEffects flat = AudioEffects::flat();
  QVERIFY(flat.isDefault());
  QVERIFY(flat.equalizerIsFlat());
  QVERIFY(!flat.hasPitchOrTempo());
  QVERIFY(mpvAudioFilter(flat).isEmpty());
  QCOMPARE(renderAudioFilter(flat), QStringLiteral("[0:a]anull[aout]"));
}

void EqualizerTest::effectsBecomeMpvAndRenderFilters() {
  AudioEffects effects = AudioEffects::flat();
  effects.preampDb = 3;
  effects.gains[0] = 6;
  effects.gains[9] = -4;
  effects.pitchPercent = 5;
  effects.tempoPercent = 120;
  QVERIFY(!effects.isDefault());
  QVERIFY(!effects.equalizerIsFlat());

  const QString mpv = mpvAudioFilter(effects);
  QVERIFY2(mpv.contains(QStringLiteral("lavfi=[volume=3.0dB,equalizer=")),
           qPrintable(mpv));
  QVERIFY2(mpv.contains(QStringLiteral("gain=-4.0]")),
           qPrintable(mpv));
  QVERIFY2(mpv.contains(QStringLiteral("volume=3.0dB")), qPrintable(mpv));
  QVERIFY2(mpv.contains(QStringLiteral("frequency=60:width_type=o:width=1:gain=6.0")),
           qPrintable(mpv));
  QVERIFY2(mpv.contains(QStringLiteral("frequency=16000:width_type=o:width=1:gain=-4.0")),
           qPrintable(mpv));
  QVERIFY2(mpv.contains(QStringLiteral("rubberband=pitch-scale=1.050")), qPrintable(mpv));
  QVERIFY(!mpv.contains(QStringLiteral("engine=faster")));
  const QString lowCpuMpv = mpvAudioFilter(effects, true);
  QVERIFY2(lowCpuMpv.contains(QStringLiteral("rubberband=pitch-scale=1.050:engine=faster")),
           qPrintable(lowCpuMpv));
  // mpv's speed property owns tempo; a tempo filter would double-apply it.
  QVERIFY(!mpv.contains(QStringLiteral("tempo")));

  const QString render = renderAudioFilter(effects);
  QVERIFY2(render.contains(QStringLiteral("rubberband=tempo=1.200:pitch=1.050")),
           qPrintable(render));
  // The offline render asks rubberband for its high-quality stretch rather
  // than the library's speed-oriented defaults.
  QVERIFY2(render.contains(QStringLiteral("pitchq=quality:formant=preserved:smoothing=on")),
           qPrintable(render));

  const QStringList args = renderAudioArgs(effects, QStringLiteral("/tmp/in.flac"),
                                           QStringLiteral("/tmp/out.flac"));
  QVERIFY(args.contains(QStringLiteral("/tmp/in.flac")));
  QVERIFY(args.contains(QStringLiteral("/tmp/out.flac")));
  QVERIFY(args.contains(QStringLiteral("flac")));
  QVERIFY(args.contains(render));
}

void EqualizerTest::builtInPresetsMatchTheMenu() {
  const QList<EqualizerPreset> presets = EqualizerPresets::builtIn();
  const QStringList expected = {QStringLiteral("Default"),     QStringLiteral("Classic"),
                                QStringLiteral("Dance"),       QStringLiteral("Club"),
                                QStringLiteral("Full bass"),   QStringLiteral("Full bass treble"),
                                QStringLiteral("Full treble"), QStringLiteral("Laptop speakers"),
                                QStringLiteral("Large hall"),  QStringLiteral("Live"),
                                QStringLiteral("Party Pop"),   QStringLiteral("Reggae"),
                                QStringLiteral("Rock"),        QStringLiteral("Ska"),
                                QStringLiteral("Soft"),        QStringLiteral("Soft rock"),
                                QStringLiteral("Techno rock")};
  QCOMPARE(presetNames(presets), expected);

  for (const EqualizerPreset &preset : presets) {
    QCOMPARE(preset.gains.size(), equalizerBands().size());
    for (const double gain : preset.gains) {
      QVERIFY(gain >= -12.0 && gain <= 12.0);
    }
  }

  const EqualizerPreset &flat = presets.first();
  for (const double gain : flat.gains) {
    QCOMPARE(gain, 0.0);
  }
}

void EqualizerTest::customPresetsRoundTripAndReplace() {
  QFile::remove(EqualizerPresets::configPath());
  QVERIFY(EqualizerPresets::custom().isEmpty());

  EqualizerPreset mine{QStringLiteral("My Curve"), 1.0, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}};
  QVERIFY(EqualizerPresets::save(mine));
  QVERIFY(EqualizerPresets::configPath().startsWith(qEnvironmentVariable("XDG_CONFIG_HOME")));

  const QList<EqualizerPreset> stored = EqualizerPresets::custom();
  QCOMPARE(stored.size(), 1);
  QCOMPARE(stored.first().name, QStringLiteral("My Curve"));
  QCOMPARE(stored.first().preampDb, 1.0);
  QCOMPARE(stored.first().gains.size(), mine.gains.size());
  QCOMPARE(stored.first().gains.first(), 1.0);
  QCOMPARE(stored.first().gains.last(), 10.0);
  QVERIFY(EqualizerPresets::contains(QStringLiteral("my curve")));

  // Saving the same name again replaces it instead of adding a second entry.
  mine.gains[0] = -5;
  QVERIFY(EqualizerPresets::save(mine));
  const QList<EqualizerPreset> replaced = EqualizerPresets::custom();
  QCOMPARE(replaced.size(), 1);
  QCOMPARE(replaced.constFirst().gains.constFirst(), -5.0);

  // A saved preset with a built-in's name shadows it in the menu.
  EqualizerPreset shadow{QStringLiteral("Rock"), 0.0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}};
  QVERIFY(EqualizerPresets::save(shadow));
  const QStringList names = presetNames(EqualizerPresets::all());
  QCOMPARE(names.count(QStringLiteral("Rock")), 1);
  QCOMPARE(names.size(), EqualizerPresets::builtIn().size() + 1);

  // Reset selects "Default" by name, so that name may never be shadowed.
  EqualizerPreset reserved{QStringLiteral("default"), 0.0, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1}};
  QVERIFY(!EqualizerPresets::save(reserved));
  QVERIFY(EqualizerPresets::custom().size() == 2);
}

void EqualizerTest::exportFolderLivesInTheMachineCache() {
  const QString folder = m_temp.filePath(QStringLiteral("downloads"));
  EqualizerPresets::setExportDir(folder);
  QCOMPARE(EqualizerPresets::exportDir(), folder);

  const QString statePath = EqualizerPresets::exportStatePath();
  QVERIFY2(statePath.startsWith(qEnvironmentVariable("XDG_CACHE_HOME")), qPrintable(statePath));
  QVERIFY2(!statePath.startsWith(qEnvironmentVariable("XDG_CONFIG_HOME")), qPrintable(statePath));
  QVERIFY2(statePath.contains(CommonUi::JsonStore::hostName()), qPrintable(statePath));
}

void EqualizerTest::downloadRendersTempoIntoTheFile() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty() ||
      QStandardPaths::findExecutable(QStringLiteral("ffprobe")).isEmpty()) {
    QSKIP("ffmpeg/ffprobe are not installed");
  }

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString input = makeSine(dir, 4);
  QVERIFY(!input.isEmpty());

  AudioEffects effects = AudioEffects::flat();
  effects.gains[0] = 6;
  effects.tempoPercent = 200;
  const QString output = dir.filePath(QStringLiteral("rendered.wav"));
  QVERIFY(renderAudioFile(effects, input, output));
  QVERIFY(QFileInfo(output).size() > 0);

  const double sourceDuration = mediaDurationSeconds(input);
  const double renderedDuration = mediaDurationSeconds(output);
  QVERIFY(sourceDuration > 3.5);
  // rubberband tempo=2 halves the length; a snug tolerance keeps the check
  // about tempo rather than about encoder padding.
  QVERIFY2(qAbs(renderedDuration - sourceDuration / 2.0) < 0.5,
           qPrintable(QStringLiteral("%1 vs %2").arg(renderedDuration).arg(sourceDuration)));

  // Rendering onto the source must be refused rather than truncating it.
  QVERIFY(!renderAudioFile(effects, input, input));
}

void EqualizerTest::midTrackFadesKeepTheRestOfTheTrack() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg is not installed");
  }

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString input = makeSine(dir, 6);
  QVERIFY(!input.isEmpty());
  const double reference = meanVolumeDb(input, 0.5);
  QVERIFY(reference < -10.0);

  // A fade in the middle of the track must not gate the whole file: afade
  // rests at silence outside its interval, so the filter has to be enabled
  // only across the selection.
  const QString fadeIn = CommonUi::MediaCli::audioRangeFilter(QStringLiteral("Fade In"), 2000, 3000);
  QVERIFY2(fadeIn.contains(QStringLiteral("st=2.000")), qPrintable(fadeIn));
  QVERIFY2(fadeIn.contains(QStringLiteral("enable='between(t,2.000,3.000)'")), qPrintable(fadeIn));
  QVERIFY(!fadeIn.contains(QStringLiteral("ss=")));

  const QString fadeInPath = dir.filePath(QStringLiteral("fade-in.wav"));
  QVERIFY(runFilter(input, fadeIn, fadeInPath));
  const double before = meanVolumeDb(fadeInPath, 0.5);
  const double inside = meanVolumeDb(fadeInPath, 2.4);
  const double after = meanVolumeDb(fadeInPath, 3.5);
  QVERIFY2(qAbs(before - reference) < 3.0,
           qPrintable(QStringLiteral("before=%1 reference=%2").arg(before).arg(reference)));
  QVERIFY2(inside < before - 5.0,
           qPrintable(QStringLiteral("inside=%1 before=%2").arg(inside).arg(before)));
  QVERIFY2(qAbs(after - reference) < 3.0,
           qPrintable(QStringLiteral("after=%1 reference=%2").arg(after).arg(reference)));

  const QString fadeOut =
      CommonUi::MediaCli::audioRangeFilter(QStringLiteral("Fade Out"), 2000, 3000);
  QVERIFY2(fadeOut.contains(QStringLiteral("enable='between(t,2.000,3.000)'")), qPrintable(fadeOut));
  const QString fadeOutPath = dir.filePath(QStringLiteral("fade-out.wav"));
  QVERIFY(runFilter(input, fadeOut, fadeOutPath));
  const double outInside = meanVolumeDb(fadeOutPath, 2.4);
  const double outAfter = meanVolumeDb(fadeOutPath, 3.5);
  QVERIFY2(outInside < reference - 4.0,
           qPrintable(QStringLiteral("inside=%1 reference=%2").arg(outInside).arg(reference)));
  QVERIFY2(qAbs(outAfter - reference) < 3.0,
           qPrintable(QStringLiteral("after=%1 reference=%2").arg(outAfter).arg(reference)));
}

void EqualizerTest::panelStartsFlatAndUnlocksSaving() {
  QFile::remove(EqualizerPresets::configPath());

  EqualizerPanel panel(AudioEffects::flat());
  panel.resize(panel.sizeHint());
  panel.show();
  QVERIFY(QTest::qWaitForWindowExposed(&panel));
  auto *combo = panel.findChild<QComboBox *>(QStringLiteral("equalizerPresetCombo"));
  auto *saveAs = panel.findChild<QPushButton *>(QStringLiteral("equalizerSaveAs"));
  auto *reset = panel.findChild<QPushButton *>(QStringLiteral("equalizerReset"));
  auto *curve = panel.findChild<QWidget *>(QStringLiteral("equalizerCurveGraph"));
  auto *tempoBtn = panel.findChild<CommonUi::BadgeButton *>(QStringLiteral("equalizerTempoButton"));
  auto *pitchBtn = panel.findChild<CommonUi::BadgeButton *>(QStringLiteral("equalizerPitchButton"));
  auto *download = panel.findChild<QPushButton *>(QStringLiteral("equalizerDownload"));
  QVERIFY(combo && saveAs && reset && curve && tempoBtn && pitchBtn && download);
  QCOMPARE(panel.findChildren<QSlider *>().size(), 1);
  // The download glyph is self-explanatory; it carries no label.
  QVERIFY(download->text().isEmpty());
  QVERIFY(!download->icon().isNull());

  QCOMPARE(combo->count(), EqualizerPresets::builtIn().size());
  QCOMPARE(combo->currentText(), QStringLiteral("Default"));
  QVERIFY(!saveAs->isEnabled());
  QVERIFY(panel.effects().isDefault());
  QVERIFY(!tempoBtn->changesPending());
  QVERIFY(!pitchBtn->changesPending());

  QSignalSpy effectsSpy(&panel, &EqualizerPanel::effectsChanged);
  const QPoint band0High(46, qMax(10, curve->height() / 4));
  QTest::mousePress(curve, Qt::LeftButton, Qt::NoModifier, band0High);
  QTest::mouseRelease(curve, Qt::LeftButton, Qt::NoModifier, band0High);
  QCOMPARE(effectsSpy.count(), 1);
  QVERIFY(panel.effects().gains.first() > 0.0);
  QCOMPARE(combo->currentIndex(), -1);
  QVERIFY(combo->currentText().isEmpty());
  // Bands no longer match the selected preset, so the preset can be stored.
  QVERIFY(saveAs->isEnabled());

  QTimer::singleShot(0, &panel, []() {
    auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
    if (dialog) {
      dialog->setTextValue(QStringLiteral("Saved Custom Curve"));
      dialog->accept();
    }
  });
  saveAs->click();
  QCOMPARE(combo->currentText(), QStringLiteral("Saved Custom Curve"));
  QCOMPARE(combo->currentIndex(), combo->findText(QStringLiteral("Saved Custom Curve")));
  QVERIFY(!saveAs->isEnabled());

  const QPoint band1Changed(80, qMax(10, curve->height() / 3));
  QTest::mouseClick(curve, Qt::LeftButton, Qt::NoModifier, band1Changed);
  QCOMPARE(combo->currentIndex(), -1);
  QVERIFY(combo->currentText().isEmpty());
  QVERIFY(saveAs->isEnabled());

  // A band change leaves tempo and pitch at default, so neither is badged.
  QVERIFY(!tempoBtn->changesPending());
  QVERIFY(!pitchBtn->changesPending());

  tempoBtn->click();
  auto *tempoPopover = panel.findChild<EffectSliderPopover *>();
  QVERIFY(tempoPopover);
  auto *tempoSlider = tempoPopover->findChild<QSlider *>();
  QVERIFY(tempoSlider);
  tempoSlider->setValue(150);
  QCOMPARE(panel.effects().tempoPercent, 150);
  QVERIFY(tempoBtn->changesPending());
  QCOMPARE(tempoBtn->property(CommonUi::StyleProperties::Ink).value<QColor>(),
           CommonUi::themeColor(CommonUi::ColorRole::Error));
  QVERIFY(hasRedBadge(tempoBtn));
  QVERIFY(!pitchBtn->changesPending());
  tempoPopover->close();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

  pitchBtn->click();
  auto *pitchPopover = panel.findChild<EffectSliderPopover *>();
  QVERIFY(pitchPopover);
  auto *pitchSlider = pitchPopover->findChild<QSlider *>();
  QVERIFY(pitchSlider);
  pitchSlider->setValue(-10);
  QCOMPARE(panel.effects().pitchPercent, -10);
  QVERIFY(pitchBtn->changesPending());
  QVERIFY(hasRedBadge(pitchBtn));
  QVERIFY(tempoBtn->changesPending());
  pitchPopover->close();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

  QSignalSpy downloadSpy(&panel, &EqualizerPanel::downloadRequested);
  download->click();
  QCOMPARE(downloadSpy.count(), 1);

  const int rockIndex = combo->findText(QStringLiteral("Rock"));
  QVERIFY(rockIndex >= 0);
  QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, rockIndex));
  QCOMPARE(panel.effects().gains.first(), 6.0);
  QVERIFY(!saveAs->isEnabled());

  reset->click();
  QVERIFY(panel.effects().isDefault());
  QCOMPARE(combo->currentText(), QStringLiteral("Default"));
  QVERIFY(!saveAs->isEnabled());
  // Back at default the ink and badges are cleared again.
  QVERIFY(!tempoBtn->changesPending());
  QVERIFY(!pitchBtn->changesPending());
  QVERIFY(!tempoBtn->property(CommonUi::StyleProperties::Ink).value<QColor>().isValid());
}

void EqualizerTest::windowTogglesTheDeckAndItsBadge() {
  MainWindow window;
  window.resize(1000, 700);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *equalizerBtn = window.findChild<EqualizerButton *>();
  QVERIFY(equalizerBtn);
  // The glyph comes from the app's resource bundle, not the desktop theme.
  QVERIFY(!equalizerBtn->icon().isNull());
  QVERIFY(!equalizerBtn->changesPending());
  QVERIFY(!equalizerBtn->isChecked());
  QVERIFY(!equalizerBtn->property(CommonUi::StyleProperties::Ink).value<QColor>().isValid());
  QVERIFY(window.findChild<EqualizerPanel *>() == nullptr);

  QTest::mouseClick(equalizerBtn, Qt::LeftButton);
  QCoreApplication::processEvents();
  auto *panel = window.findChild<EqualizerPanel *>();
  QVERIFY(panel);
  QVERIFY(equalizerBtn->isChecked());

  auto *splitter = qobject_cast<QSplitter *>(panel->parentWidget());
  QVERIFY(splitter);
  QCOMPARE(splitter->orientation(), Qt::Vertical);
  QCOMPARE(splitter->count(), 2);
  // The deck sits above the table and takes the table's top half.
  QCOMPARE(splitter->widget(0), static_cast<QWidget *>(panel));
  const QList<int> sizes = splitter->sizes();
  QVERIFY2(qAbs(sizes.at(0) - sizes.at(1)) < 40,
           qPrintable(QStringLiteral("%1 / %2").arg(sizes.at(0)).arg(sizes.at(1))));

  auto *curve = panel->findChild<QWidget *>(QStringLiteral("equalizerCurveGraph"));
  QVERIFY(curve);
  const QPoint band0High(46, qMax(10, curve->height() / 4));
  QTest::mousePress(curve, Qt::LeftButton, Qt::NoModifier, band0High);
  QTest::mouseRelease(curve, Qt::LeftButton, Qt::NoModifier, band0High);
  const double setGain = panel->effects().gains.first();
  QVERIFY(setGain > 0.0);
  QVERIFY(equalizerBtn->changesPending());
  // The red glyph follows the shared style's ink property, and the badge sits
  // over whatever fill is underneath.
  const QColor ink = equalizerBtn->property(CommonUi::StyleProperties::Ink).value<QColor>();
  QCOMPARE(ink, CommonUi::themeColor(CommonUi::ColorRole::Error));
  QVERIFY(hasRedBadge(equalizerBtn));
  QTRY_COMPARE(window.audioEngine()->audioEffects().gains.first(), setGain);

auto *tempoBtn =
      panel->findChild<CommonUi::BadgeButton *>(QStringLiteral("equalizerTempoButton"));
auto *pitchBtn =
      panel->findChild<CommonUi::BadgeButton *>(QStringLiteral("equalizerPitchButton"));
  QVERIFY(tempoBtn && pitchBtn);
  QVERIFY(!tempoBtn->changesPending());
  QVERIFY(!pitchBtn->changesPending());
  tempoBtn->click();
  auto *tempoPopover = panel->findChild<EffectSliderPopover *>();
  QVERIFY(tempoPopover);
  auto *tempoSlider = tempoPopover->findChild<QSlider *>();
  QVERIFY(tempoSlider);
  tempoSlider->setValue(110);
  // A tempo change badges its own header button in place, without opening
  // anything again.
  QVERIFY(tempoBtn->changesPending());
  QCOMPARE(tempoBtn->property(CommonUi::StyleProperties::Ink).value<QColor>(),
           CommonUi::themeColor(CommonUi::ColorRole::Error));
  QVERIFY(hasRedBadge(tempoBtn));
  QVERIFY(!pitchBtn->changesPending());
  tempoPopover->close();
  QTRY_COMPARE(window.audioEngine()->audioEffects().tempoPercent, 110);
  QVERIFY(equalizerBtn->changesPending());

  pitchBtn->click();
  auto *pitchPopover = panel->findChild<EffectSliderPopover *>();
  QVERIFY(pitchPopover);
  auto *pitchSlider = pitchPopover->findChild<QSlider *>();
  QVERIFY(pitchSlider);
  pitchSlider->setValue(-10);
  QVERIFY(pitchBtn->changesPending());
  pitchPopover->close();
  QTRY_COMPARE(window.audioEngine()->audioEffects().pitchPercent, -10);

  // Right-click bypasses every effect while keeping the configured values in
  // the open panel, then restores those values on the next right-click.
  QPixmap activeButton(equalizerBtn->size());
  activeButton.fill(Qt::transparent);
  equalizerBtn->render(&activeButton);
  QTest::mouseClick(equalizerBtn, Qt::RightButton);
  QTRY_VERIFY(window.audioEngine()->audioEffects().isDefault());
  QVERIFY(equalizerBtn->bypassed());
  QPixmap bypassedButton(equalizerBtn->size());
  bypassedButton.fill(Qt::transparent);
  equalizerBtn->render(&bypassedButton);
  QVERIFY(activeButton.toImage() != bypassedButton.toImage());
  QVERIFY(equalizerBtn->isChecked());
  QCOMPARE(window.findChild<EqualizerPanel *>(), panel);
  QCOMPARE(equalizerBtn->toolTip(), QStringLiteral("Effects bypassed (right-click to restore)"));
  QCOMPARE(panel->effects().gains.first(), setGain);
  QCOMPARE(panel->effects().tempoPercent, 110);
  QCOMPARE(panel->effects().pitchPercent, -10);

  QTest::mouseClick(equalizerBtn, Qt::RightButton);
  QVERIFY(!equalizerBtn->bypassed());
  QTRY_COMPARE(window.audioEngine()->audioEffects().gains.first(), setGain);
  QTRY_COMPARE(window.audioEngine()->audioEffects().tempoPercent, 110);
  QTRY_COMPARE(window.audioEngine()->audioEffects().pitchPercent, -10);
  QCOMPARE(equalizerBtn->toolTip(),
           QStringLiteral("Equalizer (modified; right-click to bypass effects)"));

  // Clicking again destroys the deck, returning its memory and the full width.
  QTest::mouseClick(equalizerBtn, Qt::LeftButton);
  QCoreApplication::processEvents();
  QVERIFY(window.findChild<EqualizerPanel *>() == nullptr);
  QVERIFY(!equalizerBtn->isChecked());
  QCOMPARE(splitter->count(), 1);
  // The effects survive the deck's destruction and come back with it.
  QVERIFY(equalizerBtn->changesPending());
  QCOMPARE(window.audioEngine()->audioEffects().gains.first(), setGain);

  QTest::mouseClick(equalizerBtn, Qt::LeftButton);
  QCoreApplication::processEvents();
  auto *reopened = window.findChild<EqualizerPanel *>();
  QVERIFY(reopened);
  QVERIFY(equalizerBtn->isChecked());
  QCOMPARE(reopened->effects().gains.first(), setGain);
  QCOMPARE(reopened->effects().tempoPercent, 110);
  // The reopened deck derives the badges from the stored effects again.
  auto *reopenedTempoBtn =
      reopened->findChild<CommonUi::BadgeButton *>(QStringLiteral("equalizerTempoButton"));
  auto *reopenedPitchBtn =
      reopened->findChild<CommonUi::BadgeButton *>(QStringLiteral("equalizerPitchButton"));
  QVERIFY(reopenedTempoBtn && reopenedTempoBtn->changesPending());
  QVERIFY(reopenedPitchBtn && reopenedPitchBtn->changesPending());
  QCOMPARE(reopened->effects().pitchPercent, -10);
}

QTEST_MAIN(EqualizerTest)
#include "equalizer_test.moc"
