#include <common-qt/equalizer_presets.h>
#include <common-qt/json_store.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>
#include <QUuid>

#include <limits>

namespace {

CommonUi::EqualizerPreset preset(QString name, double gain) {
  return {std::move(name), 0.0, {gain, 0, 0, 0, 0, 0, 0, 0, 0, 0}};
}

QJsonArray gains(double value) {
  QJsonArray result;
  result.append(value);
  for (int index = 1; index < 10; ++index) {
    result.append(0);
  }
  return result;
}

QByteArray readBytes(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return file.readAll();
}

class ScopedCacheHome final {
public:
  explicit ScopedCacheHome(const QString &path)
      : m_wasSet(qEnvironmentVariableIsSet("XDG_CACHE_HOME")),
        m_previous(qgetenv("XDG_CACHE_HOME")) {
    qputenv("XDG_CACHE_HOME", path.toLocal8Bit());
  }
  ~ScopedCacheHome() {
    if (m_wasSet) {
      qputenv("XDG_CACHE_HOME", m_previous);
    } else {
      qunsetenv("XDG_CACHE_HOME");
    }
  }

private:
  bool m_wasSet;
  QByteArray m_previous;
};

} // namespace

class EqualizerPresetsTest final : public QObject {
  Q_OBJECT

private slots:
  void legacyWritesStampRevisionAndPreserveUnknownFields();
  void futureAndCorruptRevisionsRefuseWrites();
  void malformedJsonIsPreserved();
  void exportStateOverlaysKnownFieldsAndGuardsNewerData();
};

void EqualizerPresetsTest::legacyWritesStampRevisionAndPreserveUnknownFields() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("equalizer_presets.json"));

  QJsonObject existing{{QStringLiteral("name"), QStringLiteral("Rock")},
                       {QStringLiteral("preamp"), 0},
                       {QStringLiteral("gains"), gains(1)},
                       {QStringLiteral("future_nested"),
                        QJsonObject{{QStringLiteral("kept"), true}}}};
  QJsonObject malformed{{QStringLiteral("future_entry"), QStringLiteral("keep")}};
  QVERIFY(CommonUi::JsonStore::write(
      path, {{QStringLiteral("future_root"), QJsonObject{{QStringLiteral("kept"), 9}}},
             {QStringLiteral("presets"), QJsonArray{existing, malformed}}}));
  QCOMPARE(CommonUi::JsonStore::dataRevision(CommonUi::JsonStore::read(path)), 0);

  QVERIFY(CommonUi::EqualizerPresets::saveToFile(preset(QStringLiteral("rock"), 4), path));
  QJsonObject saved = CommonUi::JsonStore::readObject(path);
  QCOMPARE(CommonUi::JsonStore::dataRevision(saved),
           CommonUi::EqualizerPresets::kDataRevision);
  QCOMPARE(saved.value(QStringLiteral("future_root")).toObject()
               .value(QStringLiteral("kept")).toInt(), 9);
  QJsonArray entries = saved.value(QStringLiteral("presets")).toArray();
  QCOMPARE(entries.size(), 2);
  QCOMPARE(entries.at(0).toObject().value(QStringLiteral("name")).toString(),
           QStringLiteral("rock"));
  QCOMPARE(entries.at(0).toObject().value(QStringLiteral("future_nested")).toObject()
               .value(QStringLiteral("kept")).toBool(), true);
  QCOMPARE(entries.at(1).toObject().value(QStringLiteral("future_entry")).toString(),
           QStringLiteral("keep"));

  QVERIFY(CommonUi::EqualizerPresets::saveToFile(preset(QStringLiteral("ROCK"), 5), path));
  saved = CommonUi::JsonStore::readObject(path);
  entries = saved.value(QStringLiteral("presets")).toArray();
  QCOMPARE(entries.size(), 2);
  QCOMPARE(entries.at(0).toObject().value(QStringLiteral("gains")).toArray().at(0).toDouble(),
           5.0);
}

void EqualizerPresetsTest::futureAndCorruptRevisionsRefuseWrites() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("equalizer_presets.json"));

  for (const QJsonValue &revision : {QJsonValue(2), QJsonValue(QStringLiteral("bad")),
                                    QJsonValue(true), QJsonValue(-1), QJsonValue(1.5),
                                    QJsonValue(std::numeric_limits<int>::max())}) {
    QJsonObject root{{QStringLiteral("data_revision"), revision},
                     {QStringLiteral("future_root"), true},
                     {QStringLiteral("presets"),
                      QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Rock")},
                                             {QStringLiteral("preamp"), 0},
                                             {QStringLiteral("gains"), gains(1)}}}}};
    QVERIFY(CommonUi::JsonStore::write(path, root));
    const QByteArray before = readBytes(path);
    QVERIFY(!CommonUi::EqualizerPresets::saveToFile(preset(QStringLiteral("Rock"), 9), path));
    QCOMPARE(readBytes(path), before);
    QCOMPARE(CommonUi::EqualizerPresets::customFromFile(path).size(), 1);
  }
}

void EqualizerPresetsTest::malformedJsonIsPreserved() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("equalizer_presets.json"));
  const QByteArray invalid = "{\"presets\":[";
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(invalid), static_cast<qint64>(invalid.size()));
  file.close();

  QVERIFY(!CommonUi::EqualizerPresets::saveToFile(preset(QStringLiteral("Rock"), 1), path));
  QCOMPARE(readBytes(path), invalid);
}

void EqualizerPresetsTest::exportStateOverlaysKnownFieldsAndGuardsNewerData() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  ScopedCacheHome cacheHome(directory.path());
  const QString appId = QStringLiteral("equalizer-presets-test-%1").arg(QUuid::createUuid().toString());
  const QString path = CommonUi::EqualizerPresets::exportStatePath(appId);
  QVERIFY(CommonUi::JsonStore::write(
      path, {{QStringLiteral("future_root"), QJsonObject{{QStringLiteral("kept"), true}}}}));

  CommonUi::EqualizerPresets::setExportDir(QStringLiteral("/tmp/exports"), appId);
  QJsonObject state = CommonUi::JsonStore::readObject(path);
  QCOMPARE(state.value(QStringLiteral("data_revision")).toInt(), 1);
  QCOMPARE(state.value(QStringLiteral("future_root")).toObject()
               .value(QStringLiteral("kept")).toBool(), true);
  QCOMPARE(CommonUi::EqualizerPresets::exportDir(appId), QStringLiteral("/tmp/exports"));

  state.insert(QStringLiteral("data_revision"), 2);
  QVERIFY(CommonUi::JsonStore::write(path, state));
  const QByteArray before = readBytes(path);
  CommonUi::EqualizerPresets::setExportDir(QStringLiteral("/tmp/changed"), appId);
  QCOMPARE(readBytes(path), before);
}

QTEST_MAIN(EqualizerPresetsTest)
#include "equalizer_presets_test.moc"
