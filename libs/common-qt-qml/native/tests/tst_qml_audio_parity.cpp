#include <common-qt/audio_effects.h>
#include <common-qt/audio_format_info.h>
#include <common-qt/equalizer_presets.h>
#include <common-qt/json_store.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

namespace {

constexpr auto kParityHarness = R"QML(
import QtQuick
import CommonUi

QtObject {
    id: root
    property var presetStore: EqualizerPresets {}

    function effectBands() { return AudioEffects.bands }
    function flatEffects() { return AudioEffects.flat() }

    function effectState(effects) {
        return {
            equalizerIsFlat: AudioEffects.equalizerIsFlat(effects),
            hasPitchOrTempo: AudioEffects.hasPitchOrTempo(effects),
            isDefault: AudioEffects.isDefault(effects),
            pitchScale: AudioEffects.pitchScale(effects),
            tempoScale: AudioEffects.tempoScale(effects)
        }
    }

    function mpvFilter(input) {
        return AudioEffects.mpvAudioFilter(input.effects, input.lowCpuPitch)
    }

    function renderFilter(effects) {
        return AudioEffects.renderAudioFilter(effects)
    }

    function renderArgs(input) {
        return AudioEffects.renderAudioArgs(input.effects, input.inputFile,
                                            input.outputFile, input.codecArgs)
    }

    function setPresetScope(input) {
        presetStore.appId = input.appId
        presetStore.configFilePath = input.configFilePath
    }

    function builtInPresets() { return presetStore.builtIn() }
    function customPresets() { return presetStore.custom() }
    function allPresets() { return presetStore.all() }
    function containsPreset(name) { return presetStore.contains(name) }
    function savePreset(preset) { return presetStore.save(preset) }
    function exportDir(input) { return presetStore.exportDir(input.fallback) }
    function setExportDir(path) { return presetStore.setExportDir(path) }
}
)QML";

CommonUi::AudioEffects cppEffects(const QVariantMap &value) {
  CommonUi::AudioEffects effects;
  const QVariantList gains = value.value(QStringLiteral("gains")).toList();
  for (const QVariant &gain : gains) {
    effects.gains.append(gain.toDouble());
  }
  if (value.contains(QStringLiteral("preampDb"))) {
    effects.preampDb = value.value(QStringLiteral("preampDb")).toDouble();
  }
  if (value.contains(QStringLiteral("tempoPercent"))) {
    effects.tempoPercent = value.value(QStringLiteral("tempoPercent")).toInt();
  }
  if (value.contains(QStringLiteral("pitchPercent"))) {
    effects.pitchPercent = value.value(QStringLiteral("pitchPercent")).toInt();
  }
  return effects;
}

QVariantList gainsAsVariantList(const QList<double> &gains) {
  QVariantList result;
  for (const double gain : gains) {
    result.append(gain);
  }
  return result;
}

void comparePresetList(const QList<CommonUi::EqualizerPreset> &expected,
                       const QVariantList &actual) {
  QCOMPARE(actual.size(), expected.size());
  for (qsizetype i = 0; i < expected.size(); ++i) {
    const QVariantMap preset = actual.at(i).toMap();
    QCOMPARE(preset.value(QStringLiteral("name")).toString(), expected.at(i).name);
    QCOMPARE(preset.value(QStringLiteral("preampDb")).toDouble(), expected.at(i).preampDb);
    QCOMPARE(preset.value(QStringLiteral("gains")).toList(),
             gainsAsVariantList(expected.at(i).gains));
  }
}

} // namespace

class QmlAudioParityTest final : public QObject {
  Q_OBJECT

private:
  QTemporaryDir m_configRoot;
  std::unique_ptr<QQmlEngine> m_engine;
  QObject *m_root = nullptr;
  QString m_appId;

  bool invoke(const char *method, QVariant *result) const {
    return QMetaObject::invokeMethod(m_root, method, Q_RETURN_ARG(QVariant, *result));
  }

  bool invoke(const char *method, const QVariant &argument, QVariant *result) const {
    return QMetaObject::invokeMethod(m_root, method, Q_RETURN_ARG(QVariant, *result),
                                     Q_ARG(QVariant, argument));
  }

private slots:
  void initTestCase() {
    QVERIFY(m_configRoot.isValid());
    qputenv("XDG_CONFIG_HOME", m_configRoot.path().toLocal8Bit());
    qputenv("XDG_CACHE_HOME", (m_configRoot.path() + QStringLiteral("/cache")).toLocal8Bit());

    m_appId = QStringLiteral("commonui-qml-audio-parity-%1")
                 .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    m_engine = std::make_unique<QQmlEngine>();
    m_engine->addImportPath(QString::fromUtf8(COMMON_UI_QML_IMPORT_PATH));
    m_engine->addImportPath(QString::fromUtf8(WATCHERS_NATIVE_QML_IMPORT_PATH));

    QQmlComponent component(m_engine.get());
    component.setData(QByteArray(kParityHarness), QUrl(QStringLiteral("file:///audio-parity.qml")));
    m_root = component.create();
    if (!m_root) {
      QStringList errors;
      for (const QQmlError &error : component.errors()) {
        errors.append(error.toString());
      }
      QFAIL(qPrintable(errors.join(QLatin1Char('\n'))));
    }
  }

  void cleanupTestCase() {
    delete m_root;
    m_root = nullptr;
    m_engine.reset();
  }

  void audioEffectsMatchCpp_data() {
    QTest::addColumn<QVariantMap>("effects");
    QTest::addColumn<bool>("lowCpuPitch");

    QTest::newRow("default-struct") << QVariantMap{} << false;
    QTest::newRow("flat-ten-band")
        << QVariantMap{{QStringLiteral("gains"), QVariantList{0, 0, 0, 0, 0, 0, 0, 0, 0, 0}}}
        << false;
    QTest::newRow("sub-threshold-gain")
        << QVariantMap{{QStringLiteral("gains"), QVariantList{0.009, 0, 0, 0, 0, 0, 0, 0, 0, 0}},
                       {QStringLiteral("preampDb"), -0.009}}
        << false;
    QTest::newRow("equalizer-pitch-tempo")
        << QVariantMap{{QStringLiteral("gains"), QVariantList{6, 0, 0, 0, 0, 0, 0, 0, 0, -3}},
                       {QStringLiteral("preampDb"), -1.5},
                       {QStringLiteral("tempoPercent"), 92},
                       {QStringLiteral("pitchPercent"), 12}}
        << false;
    QTest::newRow("low-cpu-pitch")
        << QVariantMap{{QStringLiteral("pitchPercent"), -12}}
        << true;
    QTest::newRow("extra-gain-outside-rendered-bands")
        << QVariantMap{{QStringLiteral("gains"), QVariantList{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}}}
        << false;
  }

  void audioEffectsMatchCpp() {
    QFETCH(QVariantMap, effects);
    QFETCH(bool, lowCpuPitch);

    const CommonUi::AudioEffects reference = cppEffects(effects);
    QVariant qmlValue;
    QVERIFY(invoke("effectBands", &qmlValue));
    const QVariantList qmlBands = qmlValue.toList();
    const QList<CommonUi::EqualizerBand> &referenceBands = CommonUi::equalizerBands();
    QCOMPARE(qmlBands.size(), referenceBands.size());
    for (qsizetype i = 0; i < referenceBands.size(); ++i) {
      const QVariantMap band = qmlBands.at(i).toMap();
      QCOMPARE(band.value(QStringLiteral("frequencyHz")).toInt(),
               referenceBands.at(i).frequencyHz);
      QCOMPARE(band.value(QStringLiteral("label")).toString(),
               QString::fromLatin1(referenceBands.at(i).label));
    }

    QVERIFY(invoke("flatEffects", &qmlValue));
    const QVariantMap flat = qmlValue.toMap();
    const CommonUi::AudioEffects referenceFlat = CommonUi::AudioEffects::flat();
    QCOMPARE(flat.value(QStringLiteral("gains")).toList(),
             gainsAsVariantList(referenceFlat.gains));
    QCOMPARE(flat.value(QStringLiteral("preampDb")).toDouble(), referenceFlat.preampDb);
    QCOMPARE(flat.value(QStringLiteral("tempoPercent")).toInt(), referenceFlat.tempoPercent);
    QCOMPARE(flat.value(QStringLiteral("pitchPercent")).toInt(), referenceFlat.pitchPercent);

    QVERIFY(invoke("effectState", QVariant::fromValue(effects), &qmlValue));
    const QVariantMap state = qmlValue.toMap();
    QCOMPARE(state.value(QStringLiteral("equalizerIsFlat")).toBool(), reference.equalizerIsFlat());
    QCOMPARE(state.value(QStringLiteral("hasPitchOrTempo")).toBool(), reference.hasPitchOrTempo());
    QCOMPARE(state.value(QStringLiteral("isDefault")).toBool(), reference.isDefault());
    QVERIFY(qAbs(state.value(QStringLiteral("pitchScale")).toDouble() - reference.pitchScale()) < 1e-12);
    QVERIFY(qAbs(state.value(QStringLiteral("tempoScale")).toDouble() - reference.tempoScale()) < 1e-12);

    const QVariantMap input{{QStringLiteral("effects"), effects},
                            {QStringLiteral("lowCpuPitch"), lowCpuPitch}};
    QVERIFY(invoke("mpvFilter", QVariant::fromValue(input), &qmlValue));
    QCOMPARE(qmlValue.toString(), CommonUi::mpvAudioFilter(reference, lowCpuPitch));

    QVERIFY(invoke("renderFilter", QVariant::fromValue(effects), &qmlValue));
    QCOMPARE(qmlValue.toString(), CommonUi::renderAudioFilter(reference));

    const QString inputPath = m_configRoot.filePath(QStringLiteral("missing-input.flac"));
    const QString outputPath = m_configRoot.filePath(QStringLiteral("rendered.flac"));
    const QStringList codecArgs = CommonUi::AudioFormat::ffmpegCodecArgs(outputPath);
    const QVariantMap renderInput{{QStringLiteral("effects"), effects},
                                  {QStringLiteral("inputFile"), inputPath},
                                  {QStringLiteral("outputFile"), outputPath},
                                  {QStringLiteral("codecArgs"), codecArgs}};
    QVERIFY(invoke("renderArgs", QVariant::fromValue(renderInput), &qmlValue));
    QCOMPARE(qmlValue.toStringList(),
             CommonUi::renderAudioArgs(reference, inputPath, outputPath));
  }

  void presetBuiltInsMatchCpp() {
    QVariant qmlValue;
    QVERIFY(invoke("builtInPresets", &qmlValue));
    comparePresetList(CommonUi::EqualizerPresets::builtIn(), qmlValue.toList());
  }

  void persistedPresetsMatchCppInBothDirections() {
    const QString configPath = CommonUi::EqualizerPresets::configPath(m_appId);
    const QVariantMap scope{{QStringLiteral("appId"), m_appId},
                            {QStringLiteral("configFilePath"), configPath}};
    QVariant qmlValue;
    QVERIFY(invoke("setPresetScope", QVariant::fromValue(scope), &qmlValue));

    CommonUi::EqualizerPreset cppPreset{QStringLiteral("QML parity"), -1.25,
                                       {6, 4, 2, 0, 0, 0, 0, 0, 0, -3}};
    QVERIFY(CommonUi::EqualizerPresets::save(cppPreset, m_appId));
    QVERIFY(invoke("customPresets", &qmlValue));
    comparePresetList(CommonUi::EqualizerPresets::custom(m_appId), qmlValue.toList());
    QVERIFY(invoke("containsPreset", QVariant::fromValue(QStringLiteral("qml PARITY")),
                   &qmlValue));
    QCOMPARE(qmlValue.toBool(), CommonUi::EqualizerPresets::contains("qml PARITY", m_appId));

    const QVariantMap qmlPreset{{QStringLiteral("name"), QStringLiteral("Rock")},
                                {QStringLiteral("preampDb"), 2.5},
                                {QStringLiteral("gains"), QVariantList{1, 2, 3, 4, 5, 6, 7, 8, 9, 10}}};
    QVERIFY(invoke("savePreset", QVariant::fromValue(qmlPreset), &qmlValue));
    QVERIFY(qmlValue.toBool());
    comparePresetList(CommonUi::EqualizerPresets::custom(m_appId),
                      invoke("customPresets", &qmlValue) ? qmlValue.toList() : QVariantList{});
    comparePresetList(CommonUi::EqualizerPresets::all(m_appId),
                      invoke("allPresets", &qmlValue) ? qmlValue.toList() : QVariantList{});
  }

  void malformedStoredPresetsMatchCpp() {
    const QString configPath = CommonUi::EqualizerPresets::configPath(m_appId);
    const QVariantMap scope{{QStringLiteral("appId"), m_appId},
                            {QStringLiteral("configFilePath"), configPath}};
    QVariant qmlValue;
    QVERIFY(invoke("setPresetScope", QVariant::fromValue(scope), &qmlValue));

    QJsonArray gains;
    for (int i = 0; i < 10; ++i) {
      gains.append(i);
    }
    QJsonArray entries{
        QJsonObject{{QStringLiteral("name"), QStringLiteral("Good")},
                    {QStringLiteral("preamp"), -2},
                    {QStringLiteral("gains"), gains}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("String gain")},
                    {QStringLiteral("preamp"), 0},
                    {QStringLiteral("gains"), QJsonArray{QStringLiteral("1"), 0, 0, 0, 0,
                                                          0, 0, 0, 0, 0}}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("String preamp")},
                    {QStringLiteral("preamp"), QStringLiteral("1")},
                    {QStringLiteral("gains"), gains}}
    };
    QVERIFY(CommonUi::JsonStore::write(
        configPath, QJsonObject{{QStringLiteral("presets"), entries}}));

    QVERIFY(invoke("customPresets", &qmlValue));
    comparePresetList(CommonUi::EqualizerPresets::custom(m_appId), qmlValue.toList());
  }

  void presetExportFolderStateMatchesCpp() {
    const QString firstFolder = m_configRoot.filePath(QStringLiteral("first-export"));
    const QString secondFolder = m_configRoot.filePath(QStringLiteral("second-export"));
    CommonUi::EqualizerPresets::setExportDir(firstFolder, m_appId);

    QVariant qmlValue;
    QVERIFY(invoke("exportDir", QVariant::fromValue(
                                    QVariantMap{{QStringLiteral("fallback"), QStringLiteral("/fallback")}}),
                   &qmlValue));
    QCOMPARE(qmlValue.toString(), CommonUi::EqualizerPresets::exportDir(m_appId));

    QVERIFY(invoke("setExportDir", QVariant::fromValue(secondFolder), &qmlValue));
    QVERIFY(qmlValue.toBool());
    QCOMPARE(CommonUi::EqualizerPresets::exportDir(m_appId), secondFolder);
  }

  void presetWriteFailuresMatchCpp() {
    const QString blockedAppId = QStringLiteral("blocked-config-root");
    QFile blocker(CommonUi::JsonStore::configDir(blockedAppId));
    QVERIFY(blocker.open(QIODevice::WriteOnly));
    QCOMPARE(blocker.write("file"), qint64(4));
    blocker.close();

    const QString configPath = CommonUi::EqualizerPresets::configPath(blockedAppId);
    const QVariantMap scope{{QStringLiteral("appId"), blockedAppId},
                            {QStringLiteral("configFilePath"), configPath}};
    QVariant qmlValue;
    QVERIFY(invoke("setPresetScope", QVariant::fromValue(scope), &qmlValue));

    const CommonUi::EqualizerPreset cppPreset{QStringLiteral("Cannot write"), 0,
                                               {0, 0, 0, 0, 0, 0, 0, 0, 0, 0}};
    QVERIFY(!CommonUi::EqualizerPresets::save(cppPreset, blockedAppId));
    const QVariantMap qmlPreset{{QStringLiteral("name"), cppPreset.name},
                                {QStringLiteral("preampDb"), cppPreset.preampDb},
                                {QStringLiteral("gains"), gainsAsVariantList(cppPreset.gains)}};
    QVERIFY(invoke("savePreset", QVariant::fromValue(qmlPreset), &qmlValue));
    QVERIFY(!qmlValue.toBool());
  }
};

QTEST_MAIN(QmlAudioParityTest)

#include "tst_qml_audio_parity.moc"
