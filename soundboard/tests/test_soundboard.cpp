#include "audio_router.hpp"
#include "keyboard_widget.hpp"
#include "main_window.hpp"
#include "midi_listener.hpp"
#include "soundboard_core.hpp"

#include <common-qt/json_store.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>
#include <QtTest>
#include <alsa/asoundlib.h>

class SoundboardCoreTest : public QObject {
  Q_OBJECT

private slots:
  void migratesLegacyConfiguration();
  void persistsLegacyMigration();
  void loadsBackupWhenPrimaryConfigIsCorrupt();
  void savesTheActiveProfile();
  void migratesLegacyGeometryToLocalStorage();
  void localGeometryRevisionAndUnknownKeysArePreserved();
  void localGeometryRejectsFutureAndCorruptData();
  void configSaveRefusesNewerRevision();
  void saveKeepsKeysFromNewerBuilds();
  void parsesPipeWireLinks();
  void removesDiscordRoutesInGameMode();
  void routesSoundboardOnlyToGameWithoutMic();
  void routesSoundboardOnlyToGameAndVoiceOnlyToDiscord();
  void switchesRoutesAndReportsCompletion();
  void mappingTableShowsMappingsInUserOrder();
  void filtersMappingTableWithSearchBar();
  void hoveringTableRowHighlightsKeyboardKey();
  void miniLabControlClick();
  void miniLabMappingPresentation();
  void loadedDestinationApplied();
  void receivesAlsaSequencerEvents();
  void ccProfileChangeIgnoresZero();
  void ccUsesLeadingEdgeDebounce();
};

void SoundboardCoreTest::migratesLegacyConfiguration() {
  QJsonObject data{
      {QStringLiteral("destination_sink"), QStringLiteral("Virtual_Mic_Sink")},
      {QStringLiteral("mappings"),
       QJsonObject{{QStringLiteral("48"), QStringLiteral("sound.mp3")}}}};

  QVERIFY(ConfigStore::migrate(data));
  QCOMPARE(data.value(QStringLiteral("destination_sink")).toString(),
           QStringLiteral("DISCORD_ONLY"));
  const auto mappings = data.value(QStringLiteral("profiles"))
                            .toObject()
                            .value(QStringLiteral("Default"))
                            .toObject()
                            .value(QStringLiteral("mappings"))
                            .toObject();
  QVERIFY(mappings.contains(QStringLiteral("0_48")));
  QCOMPARE(mappings.value(QStringLiteral("0_48"))
               .toObject()
               .value(QStringLiteral("volume"))
               .toInt(),
           80);
}

void SoundboardCoreTest::persistsLegacyMigration() {
  QTemporaryDir directory;
  const QString path = directory.filePath(QStringLiteral("config.json"));
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(R"({"destination_sink":"BOTH","mappings":{"48":"sound.mp3"}})");
  file.close();

  AppConfig config;
  QString error;
  QVERIFY2(ConfigStore::load(path, config, &error), qPrintable(error));
  QCOMPARE(config.destinationSink, QStringLiteral("BOTH_FULL"));

  QVERIFY(file.open(QIODevice::ReadOnly));
  const QJsonObject saved = QJsonDocument::fromJson(file.readAll()).object();
  QVERIFY(saved.contains(QStringLiteral("profiles")));
  QCOMPARE(saved.value(QStringLiteral("destination_sink")).toString(),
           QStringLiteral("BOTH_FULL"));
  QCOMPARE(CommonUi::JsonStore::dataRevision(saved), ConfigStore::kDataRevision);

  AppConfig loadedAgain;
  QVERIFY(ConfigStore::load(path, loadedAgain, &error));
  QCOMPARE(CommonUi::JsonStore::readObject(path), saved);
}

void SoundboardCoreTest::loadsBackupWhenPrimaryConfigIsCorrupt() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("config.json"));

  AppConfig backup;
  backup.activeProfile = QStringLiteral("Studio");
  backup.profiles.insert(QStringLiteral("Studio"), Profile{});
  backup.profiles[backup.activeProfile].mappings.insert(
      QStringLiteral("0_48"),
      {QStringLiteral("recovered.mp3"), 63, QStringLiteral("Recovered"), 4});
  QFile backupFile(path + QStringLiteral(".bak"));
  QVERIFY(backupFile.open(QIODevice::WriteOnly));
  backupFile.write(QJsonDocument(ConfigStore::toJson(backup)).toJson());
  backupFile.close();

  QFile primaryFile(path);
  QVERIFY(primaryFile.open(QIODevice::WriteOnly));
  primaryFile.write("{ malformed json");
  primaryFile.close();

  AppConfig loaded;
  QString error;
  QVERIFY2(ConfigStore::load(path, loaded, &error), qPrintable(error));
  QCOMPARE(loaded.activeProfile, QStringLiteral("Studio"));
  const SoundMapping mapping = loaded.profiles.value(QStringLiteral("Studio"))
                                   .mappings.value(QStringLiteral("0_48"));
  QCOMPARE(mapping.filePath, QStringLiteral("recovered.mp3"));
  QCOMPARE(mapping.volume, 63);
  QCOMPARE(mapping.alias, QStringLiteral("Recovered"));
}

void SoundboardCoreTest::savesTheActiveProfile() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  AppConfig config;
  config.profiles.insert(QStringLiteral("Profile 2"), Profile{});
  config.activeProfile = QStringLiteral("Profile 2");
  config.profiles[config.activeProfile].mappings.insert(
      QStringLiteral("0_48"), {QStringLiteral("profile-2.mp3"), 65,
                               QStringLiteral("Profile sound"), 0});

  const QString path = directory.filePath(QStringLiteral("config.json"));
  QString error;
  QVERIFY2(ConfigStore::save(path, config, &error), qPrintable(error));
  AppConfig loaded;
  QVERIFY2(ConfigStore::load(path, loaded, &error), qPrintable(error));
  QCOMPARE(loaded.activeProfile, QStringLiteral("Profile 2"));
  QCOMPARE(loaded.profiles.value(QStringLiteral("Profile 2"))
               .mappings.value(QStringLiteral("0_48"))
               .filePath,
           QStringLiteral("profile-2.mp3"));
}

void SoundboardCoreTest::migratesLegacyGeometryToLocalStorage() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("config.json"));
  const QString geometryPath =
      directory.filePath(QStringLiteral("local/geometry.json"));
  const QString host = CommonUi::JsonStore::hostName();
  const QByteArray legacyGeometry = QByteArrayLiteral("legacy-host-geometry");

  AppConfig initial;
  QVERIFY(ConfigStore::save(path, initial));
  QJsonObject shared = CommonUi::JsonStore::readObject(path);
  shared.insert(QStringLiteral("window_geometry"),
                QJsonObject{{host, QString::fromLatin1(legacyGeometry.toBase64())},
                            {QStringLiteral("other-machine"), QStringLiteral("other")}});
  QVERIFY(CommonUi::JsonStore::write(path, shared));

  AppConfig loaded;
  QVERIFY(ConfigStore::load(path, loaded));
  QCOMPARE(loaded.windowGeometry, legacyGeometry);

  QByteArray localGeometry;
  bool storedLocally = false;
  QString error;
  QVERIFY2(GeometryStore::load(geometryPath, loaded.windowGeometry,
                               localGeometry, &storedLocally, &error),
           qPrintable(error));
  QCOMPARE(localGeometry, legacyGeometry);
  QVERIFY(storedLocally);
  loaded.windowGeometry = localGeometry;
  loaded.geometryStoredLocally = storedLocally;
  QVERIFY(ConfigStore::save(path, loaded));

  shared = CommonUi::JsonStore::readObject(path);
  const QJsonObject remainingLegacy =
      shared.value(QStringLiteral("window_geometry")).toObject();
  QVERIFY(!remainingLegacy.contains(host));
  QCOMPARE(remainingLegacy.value(QStringLiteral("other-machine")).toString(),
           QStringLiteral("other"));
  QVERIFY(!ConfigStore::toJson(loaded).contains(QStringLiteral("window_geometry")));
  const QJsonObject local = CommonUi::JsonStore::readObject(geometryPath);
  QCOMPARE(CommonUi::JsonStore::dataRevision(local), 1);
  QCOMPARE(local.value(QStringLiteral("geometry")).toString(),
           QString::fromLatin1(legacyGeometry.toBase64()));
}

void SoundboardCoreTest::localGeometryRevisionAndUnknownKeysArePreserved() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("geometry.json"));
  const QByteArray initialGeometry = QByteArrayLiteral("old geometry");
  const QByteArray updatedGeometry = QByteArrayLiteral("new geometry");
  const QJsonObject unknown{{QStringLiteral("nested"),
                             QJsonObject{{QStringLiteral("future"), true}}}};
  QVERIFY(CommonUi::JsonStore::write(
      path, {{QStringLiteral("geometry"),
              QString::fromLatin1(initialGeometry.toBase64())},
             {QStringLiteral("unknown_key"), unknown}}));

  QByteArray loaded;
  bool storedLocally = false;
  QString error;
  QVERIFY2(GeometryStore::load(path, {}, loaded, &storedLocally, &error),
           qPrintable(error));
  QCOMPARE(loaded, initialGeometry);
  QVERIFY(storedLocally);
  QCOMPARE(CommonUi::JsonStore::dataRevision(
               CommonUi::JsonStore::readObject(path)),
           1);
  const QJsonObject migrated = CommonUi::JsonStore::readObject(path);
  QByteArray loadedAgain;
  QVERIFY2(GeometryStore::load(path, {}, loadedAgain, &storedLocally, &error),
           qPrintable(error));
  QCOMPARE(loadedAgain, initialGeometry);
  QCOMPARE(CommonUi::JsonStore::readObject(path), migrated);

  QVERIFY2(GeometryStore::save(path, updatedGeometry, &error), qPrintable(error));
  const QJsonObject saved = CommonUi::JsonStore::readObject(path);
  QCOMPARE(saved.value(QStringLiteral("geometry")).toString(),
           QString::fromLatin1(updatedGeometry.toBase64()));
  QCOMPARE(saved.value(QStringLiteral("unknown_key")).toObject(), unknown);
  QCOMPARE(CommonUi::JsonStore::dataRevision(saved), 1);
}

void SoundboardCoreTest::localGeometryRejectsFutureAndCorruptData() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());

  const QString futurePath = directory.filePath(QStringLiteral("future.json"));
  const QByteArray futureGeometry = QByteArrayLiteral("future geometry");
  const QJsonObject future{{QStringLiteral("data_revision"), 2},
                           {QStringLiteral("geometry"),
                            QString::fromLatin1(futureGeometry.toBase64())},
                           {QStringLiteral("future_key"), true}};
  QVERIFY(CommonUi::JsonStore::write(futurePath, future));
  QString error;
  QVERIFY(!GeometryStore::save(futurePath, QByteArrayLiteral("replacement"), &error));
  QVERIFY(!error.isEmpty());
  QCOMPARE(CommonUi::JsonStore::readObject(futurePath), future);
  QByteArray loadedGeometry;
  bool storedLocally = true;
  error.clear();
  QVERIFY(GeometryStore::load(futurePath, {}, loadedGeometry, &storedLocally, &error));
  QCOMPARE(loadedGeometry, futureGeometry);
  QVERIFY(!storedLocally);
  QVERIFY(!error.isEmpty());
  QCOMPARE(CommonUi::JsonStore::readObject(futurePath), future);

  const QString corruptPath = directory.filePath(QStringLiteral("corrupt.json"));
  const QByteArray corruptGeometry = QByteArrayLiteral("corrupt-revision geometry");
  const QJsonObject corrupt{{QStringLiteral("data_revision"), QStringLiteral("broken")},
                            {QStringLiteral("geometry"),
                             QString::fromLatin1(corruptGeometry.toBase64())}};
  QVERIFY(CommonUi::JsonStore::write(corruptPath, corrupt));
  error.clear();
  QVERIFY(!GeometryStore::save(corruptPath, QByteArrayLiteral("replacement"), &error));
  QVERIFY(!error.isEmpty());
  QCOMPARE(CommonUi::JsonStore::readObject(corruptPath), corrupt);
  error.clear();
  QVERIFY(GeometryStore::load(corruptPath, {}, loadedGeometry, &storedLocally, &error));
  QCOMPARE(loadedGeometry, corruptGeometry);
  QVERIFY(!storedLocally);
  QVERIFY(!error.isEmpty());
  QCOMPARE(CommonUi::JsonStore::readObject(corruptPath), corrupt);

  const QString invalidPath = directory.filePath(QStringLiteral("invalid.json"));
  QFile invalid(invalidPath);
  QVERIFY(invalid.open(QIODevice::WriteOnly));
  const QByteArray invalidJson = QByteArrayLiteral("{ invalid");
  QCOMPARE(invalid.write(invalidJson), invalidJson.size());
  invalid.close();
  error.clear();
  QVERIFY(!GeometryStore::save(invalidPath, QByteArrayLiteral("replacement"), &error));
  QVERIFY(!error.isEmpty());
  QVERIFY(invalid.open(QIODevice::ReadOnly));
  QCOMPARE(invalid.readAll(), invalidJson);
}

void SoundboardCoreTest::configSaveRefusesNewerRevision() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("config.json"));
  AppConfig config;
  QVERIFY(ConfigStore::save(path, config));

  QJsonObject newer = CommonUi::JsonStore::readObject(path);
  newer.insert(QStringLiteral("data_revision"), 2);
  newer.insert(QStringLiteral("newer_key"), true);
  QVERIFY(CommonUi::JsonStore::write(path, newer));
  AppConfig loaded;
  QString error;
  QVERIFY2(ConfigStore::load(path, loaded, &error), qPrintable(error));
  QCOMPARE(loaded.selectedKeyboard, config.selectedKeyboard);

  config.selectedKeyboard = QStringLiteral("Must not overwrite");
  QVERIFY(!ConfigStore::save(path, config, &error));
  QVERIFY(!error.isEmpty());
  QCOMPARE(CommonUi::JsonStore::readObject(path), newer);

  const QString corruptPath = directory.filePath(QStringLiteral("corrupt-config.json"));
  const QJsonObject corrupt{{QStringLiteral("data_revision"), QStringLiteral("bad")},
                            {QStringLiteral("setting"), true}};
  QVERIFY(CommonUi::JsonStore::write(corruptPath, corrupt));
  error.clear();
  QVERIFY(!ConfigStore::save(corruptPath, config, &error));
  QVERIFY(!error.isEmpty());
  QCOMPARE(CommonUi::JsonStore::readObject(corruptPath), corrupt);

  const QString invalidPath = directory.filePath(QStringLiteral("invalid-config.json"));
  QFile invalid(invalidPath);
  QVERIFY(invalid.open(QIODevice::WriteOnly));
  const QByteArray invalidJson = QByteArrayLiteral("{ invalid");
  QCOMPARE(invalid.write(invalidJson), static_cast<qint64>(invalidJson.size()));
  invalid.close();
  error.clear();
  QVERIFY(!ConfigStore::save(invalidPath, config, &error));
  QVERIFY(!error.isEmpty());
  QVERIFY(invalid.open(QIODevice::ReadOnly));
  QCOMPARE(invalid.readAll(), invalidJson);
}

void SoundboardCoreTest::saveKeepsKeysFromNewerBuilds() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("config.json"));

  AppConfig config;
  config.selectedKeyboard = QStringLiteral("Launchpad");
  config.profiles[config.activeProfile].mappings.insert(
      QStringLiteral("0_48"),
      {QStringLiteral("tone.mp3"), 80, QStringLiteral("Tone"), 0});
  QVERIFY(ConfigStore::save(path, config));

  // A newer build added this key; the config is synced between machines.
  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  QJsonObject saved = QJsonDocument::fromJson(file.readAll()).object();
  file.close();
  saved.insert(QStringLiteral("a_setting_from_a_newer_build"),
               QJsonObject{{QStringLiteral("nested"), true}});
  QJsonObject profiles = saved.value(QStringLiteral("profiles")).toObject();
  QJsonObject profile =
      profiles.value(QStringLiteral("Default")).toObject();
  profile.insert(QStringLiteral("profile_future_field"),
                 QJsonObject{{QStringLiteral("nested"), true}});
  QJsonObject mappings = profile.value(QStringLiteral("mappings")).toObject();
  QJsonObject mapping = mappings.value(QStringLiteral("0_48")).toObject();
  mapping.insert(QStringLiteral("mapping_future_field"),
                 QJsonObject{{QStringLiteral("nested"), true}});
  mappings.insert(QStringLiteral("0_48"), mapping);
  profile.insert(QStringLiteral("mappings"), mappings);
  profiles.insert(QStringLiteral("Default"), profile);
  saved.insert(QStringLiteral("profiles"), profiles);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  file.write(QJsonDocument(saved).toJson());
  file.close();

  config.selectedKeyboard = QStringLiteral("MPK mini");
  QVERIFY(ConfigStore::save(path, config));

  QVERIFY(file.open(QIODevice::ReadOnly));
  saved = QJsonDocument::fromJson(file.readAll()).object();
  file.close();
  QCOMPARE(saved.value(QStringLiteral("selected_keyboard")).toString(),
           QStringLiteral("MPK mini"));
  QVERIFY(saved.value(QStringLiteral("a_setting_from_a_newer_build")).isObject());
  profile = saved.value(QStringLiteral("profiles"))
                .toObject()
                .value(QStringLiteral("Default"))
                .toObject();
  QVERIFY(profile.value(QStringLiteral("profile_future_field")).isObject());
  QVERIFY(profile.value(QStringLiteral("mappings"))
              .toObject()
              .value(QStringLiteral("0_48"))
              .toObject()
              .value(QStringLiteral("mapping_future_field"))
              .isObject());
}

void SoundboardCoreTest::parsesPipeWireLinks() {
  const QString output =
      QStringLiteral("Soundboard_Sink:monitor_FL\n"
                     "  |-> Virtual_Mic_Sink:playback_FL\n"
                     "  |-> Game_Voice_Mic_Sink:playback_FL\n"
                     "Virtual_Mic_Source:capture_FL\n"
                     "  |-> WEBRTC VoiceEngine:input_FL\n");
  const QVector<AudioLink> active = parseActiveLinks(output);
  QVERIFY(active.contains({QStringLiteral("Soundboard_Sink:monitor_FL"),
                           QStringLiteral("Virtual_Mic_Sink:playback_FL")}));
  QVERIFY(active.contains({QStringLiteral("Virtual_Mic_Source:capture_FL"),
                           QStringLiteral("WEBRTC VoiceEngine:input_FL")}));
}

void SoundboardCoreTest::removesDiscordRoutesInGameMode() {
  const QVector<AudioLink> required =
      requiredLinks(QStringLiteral("GAME_ONLY"));
  QVERIFY(!required.contains({QStringLiteral("Soundboard_Sink:monitor_FL"),
                              QStringLiteral("Virtual_Mic_Sink:playback_FL")}));
  QVERIFY(
      required.contains({QStringLiteral("Soundboard_Sink:monitor_FL"),
                         QStringLiteral("Game_Voice_Mic_Sink:playback_FL")}));
}

void SoundboardCoreTest::routesSoundboardOnlyToGameWithoutMic() {
  const QVector<AudioLink> required =
      requiredLinks(QStringLiteral("GAME_SOUNDBOARD_ONLY"));
  QVERIFY(
      required.contains({QStringLiteral("Soundboard_Sink:monitor_FL"),
                         QStringLiteral("Game_Voice_Mic_Sink:playback_FL")}));
  QVERIFY(!required.contains({QStringLiteral("easyeffects_source:capture_FL"),
                              QStringLiteral("Game_Voice_Mic_Sink:playback_FL")}));
  QVERIFY(!required.contains({QStringLiteral("Soundboard_Sink:monitor_FL"),
                              QStringLiteral("Virtual_Mic_Sink:playback_FL")}));
  QVERIFY(!required.contains({QStringLiteral("easyeffects_source:capture_FL"),
                              QStringLiteral("Virtual_Mic_Sink:playback_FL")}));
}

void SoundboardCoreTest::routesSoundboardOnlyToGameAndVoiceOnlyToDiscord() {
  const QVector<AudioLink> required =
      requiredLinks(QStringLiteral("GAME_SB_ONLY_VOICE_DISCORD"));
  QVERIFY(
      required.contains({QStringLiteral("Soundboard_Sink:monitor_FL"),
                         QStringLiteral("Game_Voice_Mic_Sink:playback_FL")}));
  QVERIFY(required.contains({QStringLiteral("easyeffects_source:capture_FL"),
                             QStringLiteral("Virtual_Mic_Sink:playback_FL")}));
  QVERIFY(!required.contains({QStringLiteral("Soundboard_Sink:monitor_FL"),
                              QStringLiteral("Virtual_Mic_Sink:playback_FL")}));
  QVERIFY(
      !required.contains({QStringLiteral("easyeffects_source:capture_FL"),
                          QStringLiteral("Game_Voice_Mic_Sink:playback_FL")}));
  QCOMPARE(required.size(), 6);
}

void SoundboardCoreTest::switchesRoutesAndReportsCompletion() {
  QVector<AudioLink> active = requiredLinks(QStringLiteral("DISCORD_ONLY"));
  const QString outputs = QStringLiteral(
      "easyeffects_source:capture_FL\neasyeffects_source:capture_FR\n"
      "Soundboard_Sink:monitor_FL\nSoundboard_Sink:monitor_FR\n");
  const QString inputs = QStringLiteral(
      "Virtual_Mic_Sink:playback_FL\nVirtual_Mic_Sink:playback_FR\n"
      "Game_Voice_Mic_Sink:playback_FL\nGame_Voice_Mic_Sink:playback_FR\n"
      "easyeffects_sink:playback_FL\neasyeffects_sink:playback_FR\n");
  const auto runner = [&active, &outputs, &inputs](const QString &program,
                                                   const QStringList &arguments,
                                                   int) {
    if (program != QStringLiteral("pw-link"))
      return AudioRouter::CommandResult{0, {}, {}};
    if (arguments == QStringList{QStringLiteral("-o")})
      return AudioRouter::CommandResult{0, outputs, {}};
    if (arguments == QStringList{QStringLiteral("-i")})
      return AudioRouter::CommandResult{0, inputs, {}};
    if (arguments == QStringList{QStringLiteral("-l")}) {
      QString listed;
      for (const AudioLink &link : active)
        listed += link.first + QStringLiteral("\n  |-> ") + link.second +
                  QLatin1Char('\n');
      return AudioRouter::CommandResult{0, listed, {}};
    }
    if (arguments.size() == 3 && arguments.first() == QStringLiteral("-d")) {
      active.removeAll({arguments.at(1), arguments.at(2)});
      return AudioRouter::CommandResult{0, {}, {}};
    }
    if (arguments.size() == 2) {
      const AudioLink link{arguments.at(0), arguments.at(1)};
      if (!active.contains(link))
        active.append(link);
      return AudioRouter::CommandResult{0, {}, {}};
    }
    return AudioRouter::CommandResult{
        1, {}, QStringLiteral("Unexpected command")};
  };

  AudioRouter router(runner);
  QSignalSpy messages(&router, &AudioRouter::routingMessage);
  router.setDestination(QStringLiteral("DISCORD_ONLY"));
  QCOMPARE(router.updateRoutesOnce(), QString{});
  messages.clear();

  router.setDestination(QStringLiteral("GAME_SB_ONLY_VOICE_DISCORD"));
  QCOMPARE(messages.count(), 1);
  QCOMPARE(messages.first().first().toString(),
           QStringLiteral("Updating soundboard virtual-microphone route..."));
  QCOMPARE(router.updateRoutesOnce(), QString{});
  QCOMPARE(active, requiredLinks(QStringLiteral("GAME_SB_ONLY_VOICE_DISCORD")));
  QCOMPARE(messages.count(), 2);
  QCOMPARE(messages.last().first().toString(),
           QStringLiteral("Audio routing updated."));
}

void SoundboardCoreTest::mappingTableShowsMappingsInUserOrder() {
  QTemporaryDir directory;
  MainWindow window(false, directory.filePath(QStringLiteral("config.json")), nullptr,
                    directory.filePath(QStringLiteral("geometry.json")));
  Profile profile;
  profile.mappings.insert(
    QStringLiteral("CC_0_87"),
    {QStringLiteral("/sounds/second.mp3"), 50, QStringLiteral("Second"), 1});
  profile.mappings.insert(
    QStringLiteral("0_48"),
    {QStringLiteral("/sounds/third.mp3"), 50, QStringLiteral("Third"), 2});
  profile.mappings.insert(
    QStringLiteral("CC_0_86"),
    {QStringLiteral("/sounds/first.mp3"), 50, QStringLiteral("First"), 0});
  window.setProfilesForTest({{QStringLiteral("Default"), profile}},
              QStringLiteral("Default"));

  auto *table = window.findChild<QTableWidget *>(QStringLiteral("mappingTable"));
  QVERIFY(table);
  QCOMPARE(table->columnCount(), 4);
  QCOMPARE(table->horizontalHeaderItem(0)->text(), QStringLiteral("Audio File"));
  QCOMPARE(table->horizontalHeaderItem(3)->text(), QStringLiteral("Alias"));
  QCOMPARE(table->rowCount(), 3);
  QCOMPARE(table->item(0, 0)->text(), QStringLiteral("first.mp3"));
  QCOMPARE(table->item(0, 3)->text(), QStringLiteral("First"));
  QCOMPARE(table->item(1, 0)->text(), QStringLiteral("second.mp3"));
  QCOMPARE(table->item(1, 3)->text(), QStringLiteral("Second"));
  QCOMPARE(table->item(2, 0)->text(), QStringLiteral("third.mp3"));
  QCOMPARE(table->item(2, 3)->text(), QStringLiteral("Third"));
  QWidget *actions = table->cellWidget(0, 2);
  QVERIFY(actions);
  QVERIFY(table->columnWidth(2) >= actions->layout()->sizeHint().width());
}

void SoundboardCoreTest::filtersMappingTableWithSearchBar() {
  QTemporaryDir directory;
  MainWindow window(false, directory.filePath(QStringLiteral("config.json")), nullptr,
                    directory.filePath(QStringLiteral("geometry.json")));
  Profile profile;
  profile.mappings.insert(
      QStringLiteral("CC_0_86"),
      {QStringLiteral("/sounds/airhorn.mp3"), 50, QStringLiteral("LOUD"), 0});
  profile.mappings.insert(
      QStringLiteral("CC_0_87"),
      {QStringLiteral("/sounds/violin.mp3"), 50, QStringLiteral("SAD"), 1});
  window.setProfilesForTest({{QStringLiteral("Default"), profile}},
                            QStringLiteral("Default"));

  auto *search = window.findChild<QLineEdit *>(QStringLiteral("mappingSearchBar"));
  auto *table = window.findChild<QTableWidget *>(QStringLiteral("mappingTable"));
  QVERIFY(search);
  QVERIFY(table);

  search->setText(QStringLiteral("violin"));
  QVERIFY(table->isRowHidden(0));
  QVERIFY(!table->isRowHidden(1));

  search->setText(QStringLiteral("loud"));
  QVERIFY(!table->isRowHidden(0));
  QVERIFY(table->isRowHidden(1));

  search->clear();
  QVERIFY(!table->isRowHidden(0));
  QVERIFY(!table->isRowHidden(1));
}

void SoundboardCoreTest::hoveringTableRowHighlightsKeyboardKey() {
  QTemporaryDir directory;
  MainWindow window(false, directory.filePath(QStringLiteral("config.json")), nullptr,
                    directory.filePath(QStringLiteral("geometry.json")));
  Profile profile;
  profile.mappings.insert(
      QStringLiteral("0_48"),
      {QStringLiteral("/sounds/key.mp3"), 50, QStringLiteral("KEY"), 0});
  profile.mappings.insert(
      QStringLiteral("CC_0_86"),
      {QStringLiteral("/sounds/knob.mp3"), 50, QStringLiteral("KNOB"), 1});
  window.setProfilesForTest({{QStringLiteral("Default"), profile}},
                            QStringLiteral("Default"));
  window.resize(1120, 860);
  window.show();
  QCoreApplication::processEvents();

  auto *table = window.findChild<QTableWidget *>(QStringLiteral("mappingTable"));
  auto *search = window.findChild<QLineEdit *>(QStringLiteral("mappingSearchBar"));
  auto *keyboard = window.findChild<KeyboardMapWidget *>();
  QVERIFY(table);
  QVERIFY(search);
  QVERIFY(keyboard);

  // Hovering the first row highlights MIDI note 48 in accentRed (ColorRole::Error).
  const QPoint rowZeroPos = table->visualItemRect(table->item(0, 0)).center();
  QTest::mouseMove(table->viewport(), rowZeroPos);
  QCOMPARE(keyboard->hoveredKey(), QStringLiteral("0_48"));
  const QColor accentRed = CommonUi::themeColor(CommonUi::ColorRole::Error);
  const QImage hoveredImg = keyboard->grab().toImage();
  const qreal dpr = hoveredImg.devicePixelRatio();
  const QPoint keySample(qRound(22 * dpr), qRound((keyboard->height() - 25) * dpr));
  QCOMPARE(hoveredImg.pixelColor(keySample), accentRed);

  // Hovering a cell widget (volume) or its nested slider tracks that row's control.
  QWidget *volumeWidget = table->cellWidget(1, 1);
  QVERIFY(volumeWidget);
  QTest::mouseMove(volumeWidget, volumeWidget->rect().center());
  QCOMPARE(keyboard->hoveredKey(), QStringLiteral("CC_0_86"));
  auto *slider = volumeWidget->findChild<QSlider *>();
  QVERIFY(slider);
  QTest::mouseMove(slider, slider->rect().center());
  QCOMPARE(keyboard->hoveredKey(), QStringLiteral("CC_0_86"));
  // Leaving a nested child back to its cell container must not clear the highlight.
  QEvent childLeave(QEvent::Leave);
  QCoreApplication::sendEvent(slider, &childLeave);
  QCOMPARE(keyboard->hoveredKey(), QStringLiteral("CC_0_86"));

  // Filtering out the currently hovered row clears the keyboard highlight.
  search->setText(QStringLiteral("key"));
  QVERIFY(keyboard->hoveredKey().isEmpty());

  // Leaving the table viewport clears the keyboard highlight.
  search->clear();
  QTest::mouseMove(table->viewport(), table->visualItemRect(table->item(0, 0)).center());
  QCOMPARE(keyboard->hoveredKey(), QStringLiteral("0_48"));
  QEvent leaveEvent(QEvent::Leave);
  QCoreApplication::sendEvent(table->viewport(), &leaveEvent);
  QVERIFY(keyboard->hoveredKey().isEmpty());
  const QImage clearedImg = keyboard->grab().toImage();
  QVERIFY(clearedImg.pixelColor(keySample) != accentRed);
}

void SoundboardCoreTest::miniLabControlClick() {
  KeyboardMapWidget widget;
  widget.resize(900, 370);
  QSignalSpy spy(&widget, &KeyboardMapWidget::controlClicked);
  QTest::mouseClick(&widget, Qt::LeftButton, Qt::NoModifier, QPoint(40, 60));
  QCOMPARE(spy.count(), 1);
  const QList<QVariant> arguments = spy.takeFirst();
  QCOMPARE(arguments.at(0).toInt(), 0);
  QCOMPARE(arguments.at(1).toInt(), 118);
  QCOMPARE(arguments.at(2).toInt(), 127);
}

void SoundboardCoreTest::miniLabMappingPresentation() {
  KeyboardMapWidget widget;
  const QMap<QString, SoundMapping> mappings{
      {QStringLiteral("CC_0_86"),
       {QStringLiteral("/path/to/sound.mp3"), 80, QStringLiteral("AIRHORN"),
        1}}};
  widget.setMappings(mappings, QStringLiteral("9_43"), QStringLiteral("9_42"));
  QCOMPARE(widget.controlMappingKey(86), QStringLiteral("CC_0_86"));
  QVERIFY(widget.isMapped(QStringLiteral("CC_0_86")));
  QCOMPARE(widget.mappingLabel(QStringLiteral("CC_0_86")),
           QStringLiteral("AIRHORN"));
  QVERIFY(widget.isToggleKey(QStringLiteral("9_42")));
  QVERIFY(widget.isToggleKey(widget.padMappingKey(43)));
  QCOMPARE(widget.toggleLabel(QStringLiteral("9_42")), QStringLiteral("ROUTING"));
  QCOMPARE(widget.toggleLabel(widget.padMappingKey(43)), QStringLiteral("PLAYBACK"));
  QVERIFY(widget.toggleLabel(QStringLiteral("CC_0_86")).isEmpty());
}

void SoundboardCoreTest::loadedDestinationApplied() {
  QTemporaryDir directory;
  AppConfig config;
  config.destinationSink = QStringLiteral("GAME_SB_ONLY_VOICE_DISCORD");
  const QString path = directory.filePath(QStringLiteral("config.json"));
  QVERIFY(ConfigStore::save(path, config));
  MainWindow window(false, path, nullptr,
                    directory.filePath(QStringLiteral("geometry.json")));
  QCOMPARE(window.routingDestinationForTest(),
           QStringLiteral("GAME_SB_ONLY_VOICE_DISCORD"));
}

void SoundboardCoreTest::receivesAlsaSequencerEvents() {
  snd_seq_t *sequence = nullptr;
  const int openResult =
      snd_seq_open(&sequence, "default", SND_SEQ_OPEN_OUTPUT, SND_SEQ_NONBLOCK);
  if (openResult < 0) {
    QSKIP(
        qPrintable(QStringLiteral("ALSA sequencer unavailable: %1")
                       .arg(QString::fromLocal8Bit(snd_strerror(openResult)))));
  }
  snd_seq_set_client_name(sequence, "soundboard-test-source");
  const int sourcePort = snd_seq_create_simple_port(
      sequence, "Output", SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
      SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
  QVERIFY(sourcePort >= 0);

  const int sourceClient = snd_seq_client_id(sequence);
  const auto ports = MidiListener::availablePorts();
  const auto selected = std::find_if(
      ports.cbegin(), ports.cend(),
      [sourceClient, sourcePort](const MidiPortInfo &port) {
        return port.client == sourceClient && port.port == sourcePort;
      });
  QVERIFY(selected != ports.cend());

  MidiListener listener(selected->name);
  QSignalSpy notes(&listener, &MidiListener::noteReceived);
  QSignalSpy errors(&listener, &MidiListener::listenerError);
  listener.start();
  QTRY_VERIFY_WITH_TIMEOUT(listener.isRunning(), 1000);
  QTest::qWait(50);

  snd_seq_event_t event;
  snd_seq_ev_clear(&event);
  snd_seq_ev_set_source(&event, sourcePort);
  snd_seq_ev_set_subs(&event);
  snd_seq_ev_set_direct(&event);
  snd_seq_ev_set_noteon(&event, 3, 64, 100);
  QVERIFY(snd_seq_event_output_direct(sequence, &event) >= 0);

  QTRY_COMPARE_WITH_TIMEOUT(notes.count(), 1, 2000);
  QCOMPARE(notes.takeFirst(), QList<QVariant>({3, 64}));
  QVERIFY2(errors.isEmpty(),
           errors.isEmpty() ? ""
                            : qPrintable(errors.first().first().toString()));
  listener.stop();
  QVERIFY(listener.wait(1000));
  snd_seq_close(sequence);
}

void SoundboardCoreTest::ccProfileChangeIgnoresZero() {
  QTemporaryDir directory;
  MainWindow window(false, directory.filePath(QStringLiteral("config.json")), nullptr,
                    directory.filePath(QStringLiteral("geometry.json")));
  window.setProfilesForTest({{QStringLiteral("Profile A"), Profile{}},
                             {QStringLiteral("Profile B"), Profile{}}},
                            QStringLiteral("Profile A"));
  window.onMidiControlReceived(0, 28, 65);
  QCOMPARE(window.activeProfileForTest(), QStringLiteral("Profile B"));
  window.onMidiControlReceived(0, 28, 0);
  QCOMPARE(window.activeProfileForTest(), QStringLiteral("Profile B"));
}

void SoundboardCoreTest::ccUsesLeadingEdgeDebounce() {
  QTemporaryDir directory;
  MainWindow window(false, directory.filePath(QStringLiteral("config.json")), nullptr,
                    directory.filePath(QStringLiteral("geometry.json")));
  window.setPendingLearnFileForTest(QStringLiteral("/fake/sound.mp3"));
  window.onMidiControlReceived(0, 86, 65);
  QVERIFY(window.mappingsForTest().contains(QStringLiteral("CC_0_86")));
  QVERIFY(window.ccActiveForTest(QStringLiteral("CC_0_86")));
  window.onMidiControlReceived(0, 86, 67);
  QVERIFY(window.ccActiveForTest(QStringLiteral("CC_0_86")));
  window.onMidiControlReceived(0, 86, 0);
  QVERIFY(!window.ccActiveForTest(QStringLiteral("CC_0_86")));
  window.onMidiControlReceived(0, 86, 68);
  QVERIFY(window.ccActiveForTest(QStringLiteral("CC_0_86")));
}

QTEST_MAIN(SoundboardCoreTest)
#include "test_soundboard.moc"
