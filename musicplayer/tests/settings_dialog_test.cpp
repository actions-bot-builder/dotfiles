#include <common-qt/audio_engine.h>
using CommonUi::PlaybackState;
#include "config.h"
#include "cover_search_dialog.h"
#include "listenbrainz_scrobbler.h"
#include "settings_dialog.h"
#include "spotify_cover_search.h"

#include <common-qt/app_ui_scale.h>
#include <common-qt/json_store.h>
#include <common-qt/design_tokens.h>
#include <common-qt/path_list_editor.h>
#include <common-qt/settings_dialog_base.h>
#include <common-qt/small_button.h>
#include <common-qt/table_widget.h>
#include <common-qt/theme.h>
#include <common-qt/waveform_bar.h>

#include "support/mock_http_server.h"

#include <common-qt/network_image_cache.h>
#include <common-qt/widgets.h>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QHostAddress>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QPushButton>
#include <common-qt/path_list_editor.h>
#include <QScopeGuard>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QSignalSpy>
#include <QTest>

class SettingsDialogTest : public QObject {
  Q_OBJECT

private slots:
  void ignoredFoldersCanBeEditedAndSaved();
  void pathListSplitterResizesTheWindow();
  void sharedConfigKeepsANewerFileIntact();
  void playbackSettingsRoundTripAndLegacyDefaults();
  void spotifySettingsShowArtistArtAndFollowActions();
  void spotifyArtistTableSortsByArtistActionAndSongs();
  void spotifyArtistButtonsFitTheirRowsAndLabels();
  void spotifyArtistSongsShareOneMiniPreviewPlayer();
  void settingsShowNoExplanatorySlopHints();
  void autostartSettingWritesAndRemovesDesktopEntry();
  void listenBrainzTokenValidationAndSubmissions();
  void listenBrainzSettingsConnectAndDisconnect();
  void closingListenBrainzSettingsDuringValidationDoesNotCommitCredentials();
  void artistAliasesRoundTripInSharedConfig();
  void spotifyArtistLinksRoundTripAndNormalizeNames();
  void artistLinksLiveOutsideTheSharedConfig();
  void omkarArtistResultsParseLinksAndImages();
  void spotifyArtistUrlPastesUseThatProfile();
  void spotifyArtistResultsParseSpotapiShapes();
  void artistImagesDirLivesInTheSyncedConfigDir();
  void artistImagesMigrateOutOfTheCacheDir();
  void aStoredAvatarIsUsedWithoutNetwork();
  void artistAvatarResizeArgsFillTheStoredSquare();
  void spotifySearchMatchesArtistOnlyWhenSongTitleMatches();
  void spotifySearchFindsEveryArtistCreditedOnTheSong();
  void spotifySearchKeepsOnlyTheArtistCreditedOnTheSong();
  void spotifySearchRanksTheNamingArtistFirst();
  void spotifyArtistOverviewDetectsTrackTitleAndAvatar();
};

void SettingsDialogTest::ignoredFoldersCanBeEditedAndSaved() {
  PlayerConfig config;
  config.ignoredFolders = {QStringLiteral("/music/archive")};
  MachineConfig machineConfig;
  SettingsDialog dialog(&config, &machineConfig, nullptr);
  const auto editors = dialog.findChildren<CommonUi::PathListEditor *>();
  QCOMPARE(editors.size(), 3);
  QPushButton *save = nullptr;
  const QList<QPushButton *> buttons = dialog.findChildren<QPushButton *>();
  for (QPushButton *button : buttons) {
    if (button->text() == QStringLiteral("Save")) save = button;
  }
  QVERIFY(save);
  if (!save) return;

  editors.at(2)->addPath(QStringLiteral("/music/incomplete"));
  save->click();
  QCOMPARE(config.ignoredFolders,
           (QStringList{QStringLiteral("/music/archive"), QStringLiteral("/music/incomplete")}));
}

namespace {

void sendDrag(QWidget *handle, const QPoint &fromGlobal, const QPoint &toGlobal) {
  QMouseEvent press(QEvent::MouseButtonPress, handle->rect().center().toPointF(),
                    fromGlobal.toPointF(), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &press);

  QMouseEvent move(QEvent::MouseMove, handle->mapFromGlobal(toGlobal).toPointF(),
                   toGlobal.toPointF(), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &move);
  QApplication::processEvents();

  QMouseEvent release(QEvent::MouseButtonRelease, handle->mapFromGlobal(toGlobal).toPointF(),
                      toGlobal.toPointF(), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &release);
  QApplication::processEvents();
}

} // namespace

void SettingsDialogTest::listenBrainzTokenValidationAndSubmissions() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path == QStringLiteral("/1/validate-token")) {
      return QByteArrayLiteral(R"JSON({"valid":true,"user_name":"listener"})JSON");
    }
    return QByteArrayLiteral("{}");
  };

  const QUrl apiRoot(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  ListenBrainzScrobbler scrobbler(apiRoot);
  bool validationFinished = false;
  bool validationSucceeded = false;
  QString validationResult;
  scrobbler.validateToken(QStringLiteral("test-user-token"),
                          [&](bool success, const QString &result) {
                            validationFinished = true;
                            validationSucceeded = success;
                            validationResult = result;
                          });
  QTRY_VERIFY(validationFinished);
  QVERIFY(validationSucceeded);
  QCOMPARE(validationResult, QStringLiteral("listener"));
  QVERIFY(!scrobbler.isAuthenticated());
  scrobbler.setCredentials(validationResult, QStringLiteral("test-user-token"));
  QVERIFY(scrobbler.isAuthenticated());
  QCOMPARE(scrobbler.username(), QStringLiteral("listener"));

  auto request = waitForRequest(server, QStringLiteral("/1/validate-token"),
                                QStringLiteral("GET"));
  QCOMPARE(request.headers.value("authorization"),
           QByteArrayLiteral("Token test-user-token"));
  QVERIFY(request.headers.value("user-agent").startsWith("musicplayer/"));

  scrobbler.setEnabled(true);
  TrackItem track;
  track.title = QStringLiteral("Signal");
  track.artist = QStringLiteral("Fever Ray");
  track.album = QStringLiteral("Plunge");
  track.durationMs = 180000;
  track.trackNumber = 2;

  scrobbler.updateNowPlaying(track);
  request = waitForRequest(server, QStringLiteral("/1/submit-listens"),
                           QStringLiteral("POST"));
  QCOMPARE(request.headers.value("authorization"),
           QByteArrayLiteral("Token test-user-token"));
  QVERIFY(request.headers.value("content-type").startsWith("application/json"));
  QVERIFY(request.headers.value("user-agent").startsWith("musicplayer/"));
  QJsonObject body = QJsonDocument::fromJson(request.body).object();
  QCOMPARE(body.value(QStringLiteral("listen_type")).toString(),
           QStringLiteral("playing_now"));
  QJsonObject listen = body.value(QStringLiteral("payload")).toArray().first().toObject();
  QVERIFY(!listen.contains(QStringLiteral("listened_at")));
  QJsonObject metadata = listen.value(QStringLiteral("track_metadata")).toObject();
  QCOMPARE(metadata.value(QStringLiteral("artist_name")).toString(), QStringLiteral("Fever Ray"));
  QCOMPARE(metadata.value(QStringLiteral("track_name")).toString(), QStringLiteral("Signal"));
  QCOMPARE(metadata.value(QStringLiteral("release_name")).toString(), QStringLiteral("Plunge"));
  QJsonObject additionalInfo = metadata.value(QStringLiteral("additional_info")).toObject();
  QCOMPARE(additionalInfo.value(QStringLiteral("media_player")).toString(),
           QStringLiteral("musicplayer"));
  QCOMPARE(additionalInfo.value(QStringLiteral("submission_client")).toString(),
           QStringLiteral("musicplayer"));
  QCOMPARE(additionalInfo.value(QStringLiteral("duration_ms")).toInt(), 180000);
  QCOMPARE(additionalInfo.value(QStringLiteral("tracknumber")).toInt(), 2);

  scrobbler.scrobble(track, 1733870000);
  request = waitForRequest(server, QStringLiteral("/1/submit-listens"),
                           QStringLiteral("POST"));
  body = QJsonDocument::fromJson(request.body).object();
  QCOMPARE(body.value(QStringLiteral("listen_type")).toString(), QStringLiteral("single"));
  listen = body.value(QStringLiteral("payload")).toArray().first().toObject();
  QCOMPARE(listen.value(QStringLiteral("listened_at")).toDouble(), 1733870000.0);
}

void SettingsDialogTest::listenBrainzSettingsConnectAndDisconnect() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previousConfigHome = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const auto restoreConfigHome = qScopeGuard([previousConfigHome] {
    previousConfigHome.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                                 : qputenv("XDG_CONFIG_HOME", previousConfigHome);
  });

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return QByteArrayLiteral(R"JSON({"valid":true,"user_name":"listener"})JSON");
  };

  PlayerConfig config = PlayerConfig::defaults();
  MachineConfig machineConfig;
  const QUrl apiRoot(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  ListenBrainzScrobbler scrobbler(apiRoot);
  SettingsDialog dialog(&config, &machineConfig, &scrobbler);
  auto *token = dialog.findChild<QLineEdit *>(QStringLiteral("listenBrainzUserToken"));
  auto *connectButton = dialog.findChild<QPushButton *>(QStringLiteral("listenBrainzConnect"));
  auto *disconnectButton =
      dialog.findChild<QPushButton *>(QStringLiteral("listenBrainzDisconnect"));
  QVERIFY(token);
  QVERIFY(connectButton);
  QVERIFY(disconnectButton);
  QCOMPARE(token->echoMode(), QLineEdit::Password);
  token->setText(QStringLiteral("test-user-token"));
  connectButton->click();

  QTRY_COMPARE(config.listenBrainzUsername, QStringLiteral("listener"));
  QCOMPARE(config.listenBrainzUserToken, QStringLiteral("test-user-token"));
  QVERIFY(scrobbler.isAuthenticated());
  QVERIFY(!connectButton->isEnabled());
  QVERIFY(disconnectButton->isEnabled());

  const QString configPath = CommonUi::JsonStore::configPath(
      QStringLiteral("musicplayer"), QStringLiteral("config.json"));
  QJsonObject stored = CommonUi::JsonStore::read(configPath);
  QCOMPARE(stored.value(QStringLiteral("listenbrainz_username")).toString(),
           QStringLiteral("listener"));
  QCOMPARE(stored.value(QStringLiteral("listenbrainz_user_token")).toString(),
           QStringLiteral("test-user-token"));

  disconnectButton->click();
  QVERIFY(!scrobbler.isAuthenticated());
  QVERIFY(config.listenBrainzUsername.isEmpty());
  QVERIFY(config.listenBrainzUserToken.isEmpty());
  QVERIFY(connectButton->isEnabled());
  QVERIFY(!disconnectButton->isEnabled());
}

void SettingsDialogTest::closingListenBrainzSettingsDuringValidationDoesNotCommitCredentials() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previousConfigHome = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const auto restoreConfigHome = qScopeGuard([previousConfigHome] {
    previousConfigHome.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                                 : qputenv("XDG_CONFIG_HOME", previousConfigHome);
  });

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 200;
  server.responseHandler = [](const MockHttpServer::Request &) {
    return QByteArrayLiteral(R"JSON({"valid":true,"user_name":"listener"})JSON");
  };

  PlayerConfig config = PlayerConfig::defaults();
  MachineConfig machineConfig;
  const QUrl apiRoot(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  ListenBrainzScrobbler scrobbler(apiRoot);
  auto *dialog = new SettingsDialog(&config, &machineConfig, &scrobbler);
  auto *token = dialog->findChild<QLineEdit *>(QStringLiteral("listenBrainzUserToken"));
  auto *connectButton = dialog->findChild<QPushButton *>(QStringLiteral("listenBrainzConnect"));
  QVERIFY(token);
  QVERIFY(connectButton);

  token->setText(QStringLiteral("test-user-token"));
  connectButton->click();
  QTRY_COMPARE(server.requestCount(QStringLiteral("GET"),
                                   QStringLiteral("/1/validate-token")), 1);
  QVERIFY(!scrobbler.isAuthenticated());

  // The dialog is destroyed before the delayed validation callback runs.
  // That callback must not commit an account after its owner has gone away.
  delete dialog;
  QTRY_COMPARE(server.responsesSent, 1);

  QVERIFY(!scrobbler.isAuthenticated());
  QVERIFY(config.listenBrainzUsername.isEmpty());
  QVERIFY(config.listenBrainzUserToken.isEmpty());
  const QString configPath = CommonUi::JsonStore::configPath(
      QStringLiteral("musicplayer"), QStringLiteral("config.json"));
  QVERIFY(!QFileInfo::exists(configPath));
}

// The folders tab stacks two path lists. Dragging the upper list's grip has to
// grow the dialog with the list, and releasing it has to give the window its own
// minimum back so it can still be resized smaller afterwards.
void SettingsDialogTest::pathListSplitterResizesTheWindow() {
  // The dialogs size their controls from the shared stylesheet, so the drag has
  // to work at the user's scale as well as at 100%.
  CommonUi::applyTheme(qApp);
  CommonUi::setUiScaleFactor(1.25);

  PlayerConfig config;
  MachineConfig machineConfig;
  SettingsDialog dialog(&config, &machineConfig, nullptr, nullptr);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  QApplication::processEvents();

  const QList<CommonUi::PathListEditor *> editors =
      dialog.findChildren<CommonUi::PathListEditor *>();
  QVERIFY(editors.size() >= 2);

  auto *splitter = editors.first()->findChild<QSplitter *>();
  QVERIFY(splitter);
  QVERIFY(splitter->count() >= 2);
  QWidget *handle = splitter->handle(1);
  QVERIFY(handle);

  const int initialWindowHeight = dialog.height();
  const int initialWindowMinimum = dialog.minimumHeight();
  const int initialListHeight = splitter->sizes().value(0);

  const QPoint start = handle->mapToGlobal(handle->rect().center());
  sendDrag(handle, start, start + QPoint(0, 36));
  QCOMPARE(dialog.height(), initialWindowHeight + 36);
  QCOMPARE(splitter->sizes().value(0), initialListHeight + 36);
  // A drag must not leave the window pinned at the grown height.
  QCOMPARE(dialog.minimumHeight(), initialWindowMinimum);

  const QPoint grownHandle = handle->mapToGlobal(handle->rect().center());
  sendDrag(handle, grownHandle, grownHandle - QPoint(0, 36));
  QCOMPARE(dialog.height(), initialWindowHeight);
  QCOMPARE(splitter->sizes().value(0), initialListHeight);

  // The window is still the user's to resize: shrinking it afterwards works.
  const int shrinkTo = qMax(initialWindowHeight - 100, dialog.minimumHeight());
  dialog.resize(dialog.width(), shrinkTo);
  QApplication::processEvents();
  QCOMPARE(dialog.height(), shrinkTo);
}

void SettingsDialogTest::sharedConfigKeepsANewerFileIntact() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previousConfigHome = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const auto restoreConfigHome = qScopeGuard([previousConfigHome] {
    previousConfigHome.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                                 : qputenv("XDG_CONFIG_HOME", previousConfigHome);
  });

  const QString path = CommonUi::JsonStore::configPath(QStringLiteral("musicplayer"),
                                                      QStringLiteral("config.json"));
  PlayerConfig config = PlayerConfig::defaults();
  config.listenBrainzEnabled = true;
  config.listenBrainzUsername = QStringLiteral("before");
  config.listenBrainzUserToken = QStringLiteral("before-token");
  config.save();

  QJsonObject stored = CommonUi::JsonStore::read(path);
  QCOMPARE(stored.value(QStringLiteral("data_revision")).toInt(),
           PlayerConfig::kDataRevision);
  stored.insert(QStringLiteral("a_field_from_a_newer_build"), true);
  QVERIFY(CommonUi::JsonStore::write(path, stored));

  config.listenBrainzUsername = QStringLiteral("after");
  config.save();
  stored = CommonUi::JsonStore::read(path);
  QCOMPARE(stored.value(QStringLiteral("listenbrainz_enabled")).toBool(), true);
  QCOMPARE(stored.value(QStringLiteral("listenbrainz_username")).toString(),
           QStringLiteral("after"));
  QCOMPARE(stored.value(QStringLiteral("listenbrainz_user_token")).toString(),
           QStringLiteral("before-token"));
  QCOMPARE(stored.value(QStringLiteral("a_field_from_a_newer_build")).toBool(), true);

  stored.insert(QStringLiteral("data_revision"), PlayerConfig::kDataRevision + 1);
  QVERIFY(CommonUi::JsonStore::write(path, stored));
  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QByteArray owned = file.readAll();
  file.close();

  config.listenBrainzUsername = QStringLiteral("older build");
  config.save();
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), owned);
}

void SettingsDialogTest::autostartSettingWritesAndRemovesDesktopEntry() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previousConfigHome = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const auto restoreConfigHome = qScopeGuard([previousConfigHome] {
    previousConfigHome.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                                 : qputenv("XDG_CONFIG_HOME", previousConfigHome);
  });
  QVERIFY(setAutostartEnabled(false));

  PlayerConfig config = PlayerConfig::defaults();
  MachineConfig machineConfig;
  SettingsDialog dialog(&config, &machineConfig, nullptr);
  auto *check = dialog.findChild<QCheckBox *>(QStringLiteral("autostartOnLogin"));
  QVERIFY(check);
  QVERIFY(!check->isChecked());

  check->setChecked(true);
  QVERIFY(dialog.saveNow());
  QVERIFY(QFileInfo::exists(autostartDesktopPath()));

  QFile entry(autostartDesktopPath());
  QVERIFY(entry.open(QIODevice::ReadOnly));
  const QByteArray desktop = entry.readAll();
  QVERIFY(desktop.contains("Exec=\""));
  QVERIFY(!desktop.contains("--headless"));
  QVERIFY(desktop.contains("X-GNOME-Autostart-enabled=true"));
  QVERIFY(desktop.contains("NoDisplay=true"));

  SettingsDialog second(&config, &machineConfig, nullptr);
  auto *secondCheck = second.findChild<QCheckBox *>(QStringLiteral("autostartOnLogin"));
  QVERIFY(secondCheck);
  QVERIFY(secondCheck->isChecked());
  secondCheck->setChecked(false);
  QVERIFY(second.saveNow());
  QVERIFY(!QFileInfo::exists(autostartDesktopPath()));
}

void SettingsDialogTest::playbackSettingsRoundTripAndLegacyDefaults() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previousConfigHome = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const auto restoreConfigHome = qScopeGuard([previousConfigHome] {
    previousConfigHome.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                                 : qputenv("XDG_CONFIG_HOME", previousConfigHome);
  });

  MachineConfig config;
  QCOMPARE(config.audioBufferMs, 200);
  QCOMPARE(config.lowCpuPitch, false);

  PlayerConfig playerConfig = PlayerConfig::defaults();
  SettingsDialog dialog(&playerConfig, &config, nullptr);
  auto *buffer = dialog.findChild<QSpinBox *>(QStringLiteral("audioBufferMs"));
  auto *lowCpuPitch = dialog.findChild<QCheckBox *>(QStringLiteral("lowCpuPitch"));
  QVERIFY(buffer);
  QVERIFY(lowCpuPitch);
  buffer->setValue(375);
  lowCpuPitch->setChecked(true);
  QVERIFY(dialog.saveNow());

  QCOMPARE(config.audioBufferMs, 375);
  QCOMPARE(config.lowCpuPitch, true);

  const MachineConfig loaded = MachineConfig::load();
  QCOMPARE(loaded.audioBufferMs, 375);
  QCOMPARE(loaded.lowCpuPitch, true);

  QJsonObject oldSettings;
  oldSettings.insert(QStringLiteral("volume"), 80);
  QVERIFY(CommonUi::JsonStore::write(MachineConfig::hostConfigPath(), oldSettings));
  const MachineConfig legacy = MachineConfig::load();
  QCOMPARE(legacy.audioBufferMs, 200);
  QCOMPARE(legacy.lowCpuPitch, false);
}

void SettingsDialogTest::spotifySettingsShowArtistArtAndFollowActions() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString imagePath = dir.filePath(QStringLiteral("artist.png"));
  QImage art(32, 32, QImage::Format_RGB32);
  art.fill(Qt::green);
  QVERIFY(art.save(imagePath));

  PlayerConfig config;
  MachineConfig machineConfig;
  SettingsDialog dialog(&config, &machineConfig, nullptr);
  dialog.setSpotifyArtists(
      {{QStringLiteral("artist-new"), QStringLiteral("New Artist"),
        QStringLiteral("https://open.spotify.com/artist/artist-new"), imagePath, {}},
       {QStringLiteral("artist-saved"), QStringLiteral("Saved Artist"),
        QStringLiteral("https://open.spotify.com/artist/artist-saved"), imagePath, {}}},
      {QStringLiteral("artist-saved")}, true);

  auto *table = dialog.findChild<CommonUi::TableWidget *>(QStringLiteral("spotifyArtistsTable"));
  QVERIFY(table);
  QCOMPARE(table->rowCount(), 2);
  QCOMPARE(table->item(0, 1)->text(), QStringLiteral("New Artist"));
  QVERIFY(!table->item(0, 0)->icon().isNull());
  auto *statusLabel = dialog.findChild<QLabel *>(QStringLiteral("spotifyFollowStatus"));
  QVERIFY(statusLabel);
  QVERIFY(statusLabel->isHidden());
  QVERIFY(statusLabel->text().isEmpty());

  auto *followCell = table->cellWidget(0, 3);
  auto *unfollowCell = table->cellWidget(1, 3);
  QVERIFY(followCell);
  QVERIFY(unfollowCell);
  auto *followButton = followCell->findChild<QPushButton *>(
      QStringLiteral("spotifyArtistFollowButton"));
  auto *unfollowButton = unfollowCell->findChild<QPushButton *>(
      QStringLiteral("spotifyArtistFollowButton"));
  QVERIFY(followButton);
  QVERIFY(unfollowButton);
  QCOMPARE(followButton->cursor().shape(), Qt::PointingHandCursor);
  QCOMPARE(unfollowButton->cursor().shape(), Qt::PointingHandCursor);
  QCOMPARE(followButton->text(), QStringLiteral("Follow"));
  QCOMPARE(unfollowButton->text(), QStringLiteral("Unfollow"));
  QCOMPARE(CommonUi::styleVariantName(*CommonUi::styleVariant(followButton)),
           QStringLiteral("success"));
  QCOMPARE(CommonUi::styleVariantName(*CommonUi::styleVariant(unfollowButton)),
           QStringLiteral("danger"));

  QSignalSpy followSpy(&dialog, &SettingsDialog::spotifyArtistFollowChangeRequested);
  followButton->click();
  QCOMPARE(followSpy.size(), 1);
  QCOMPARE(followSpy.first().at(0).toString(), QStringLiteral("New Artist"));
  QCOMPARE(followSpy.first().at(1).toString(),
           QStringLiteral("https://open.spotify.com/artist/artist-new"));
  QCOMPARE(followSpy.first().at(2).toBool(), true);
  QVERIFY(!followButton->isEnabled());
  QCOMPARE(followButton->text(), QStringLiteral("Following…"));

  dialog.completeSpotifyArtistFollowChange(
      QStringLiteral("artist-new"), false, QStringLiteral("offline"),
      {QStringLiteral("artist-saved")}, true);
  QVERIFY(followButton->isEnabled());
  QCOMPARE(followButton->text(), QStringLiteral("Follow"));
  QCOMPARE(followButton->toolTip(), QStringLiteral("offline"));

  followButton->click();
  QCOMPARE(followSpy.size(), 2);
  QCOMPARE(followSpy.last().at(2).toBool(), true);
  dialog.completeSpotifyArtistFollowChange(
      QStringLiteral("artist-new"), true, QString(),
      {QStringLiteral("artist-new"), QStringLiteral("artist-saved")}, true);
  QCOMPARE(followButton->text(), QStringLiteral("Unfollow"));
  QCOMPARE(CommonUi::styleVariantName(*CommonUi::styleVariant(followButton)),
           QStringLiteral("danger"));

  unfollowButton->click();
  QCOMPARE(followSpy.size(), 3);
  QCOMPARE(followSpy.last().at(0).toString(), QStringLiteral("Saved Artist"));
  QCOMPARE(followSpy.last().at(2).toBool(), false);
  QCOMPARE(unfollowButton->text(), QStringLiteral("Unfollowing…"));
  dialog.completeSpotifyArtistFollowChange(QStringLiteral("artist-saved"), true, QString(),
                                           {QStringLiteral("artist-new")}, true);
  QCOMPARE(unfollowButton->text(), QStringLiteral("Follow"));
  QCOMPARE(CommonUi::styleVariantName(*CommonUi::styleVariant(unfollowButton)),
           QStringLiteral("success"));
}

namespace {

QStringList spotifyArtistNamesInTable(CommonUi::TableWidget *table) {
  QStringList names;
  for (int row = 0; row < table->rowCount(); ++row) {
    names.append(table->item(row, 1)->text());
  }
  return names;
}

void showSpotifyTab(SettingsDialog &dialog) {
  auto *tabs = dialog.findChild<QTabWidget *>();
  QVERIFY(tabs);
  for (int index = 0; index < tabs->count(); ++index) {
    if (tabs->tabText(index).contains(QStringLiteral("Spotify"))) {
      tabs->setCurrentIndex(index);
      break;
    }
  }
  QApplication::processEvents();
}

void clickSpotifyHeader(CommonUi::TableWidget *table, int section) {
  QHeaderView *header = table->horizontalHeader();
  const QPoint position(header->sectionViewportPosition(section) +
                            header->sectionSize(section) / 2,
                        header->viewport()->height() / 2);
  QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, position);
  QApplication::processEvents();
}

bool writeSilentWav(const QString &path, int seconds) {
  const quint32 sampleRate = 8000;
  const quint32 dataBytes = sampleRate * 2 * static_cast<quint32>(seconds);
  QByteArray wav;
  QDataStream stream(&wav, QIODevice::WriteOnly);
  stream.setByteOrder(QDataStream::LittleEndian);
  stream.writeRawData("RIFF", 4);
  stream << quint32(36 + dataBytes);
  stream.writeRawData("WAVEfmt ", 8);
  stream << quint32(16) << quint16(1) << quint16(1) << sampleRate << quint32(sampleRate * 2)
         << quint16(2) << quint16(16);
  stream.writeRawData("data", 4);
  stream << dataBytes;
  wav.append(QByteArray(static_cast<qsizetype>(dataBytes), '\0'));
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(wav) == wav.size();
}

} // namespace

void SettingsDialogTest::spotifyArtistTableSortsByArtistActionAndSongs() {
  PlayerConfig config;
  MachineConfig machineConfig;
  SettingsDialog dialog(&config, &machineConfig, nullptr);
  dialog.resize(1000, 700);
  dialog.setSpotifyArtists(
      {{QStringLiteral("artist-z"), QStringLiteral("Zara"),
        QStringLiteral("https://open.spotify.com/artist/artist-z"), QString(),
        {{QStringLiteral("Zeta"), QStringLiteral("/music/z.mp3")}}},
       {QStringLiteral("artist-a"), QStringLiteral("Alpha"),
        QStringLiteral("https://open.spotify.com/artist/artist-a"), QString(),
        {{QStringLiteral("Alpha Song"), QStringLiteral("/music/a.mp3")}}},
       {QStringLiteral("artist-m"), QStringLiteral("Mike"),
        QStringLiteral("https://open.spotify.com/artist/artist-m"), QString(), {}},
       {QStringLiteral("artist-b"), QStringLiteral("Beta"),
        QStringLiteral("https://open.spotify.com/artist/artist-b"), QString(),
        {{QStringLiteral("Beta Song"), QStringLiteral("/music/b.mp3")}}}},
      {QStringLiteral("artist-a"), QStringLiteral("artist-b")}, true);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  showSpotifyTab(dialog);
  QApplication::processEvents();

  auto *table = dialog.findChild<CommonUi::TableWidget *>(QStringLiteral("spotifyArtistsTable"));
  QVERIFY(table);
  QCOMPARE(spotifyArtistNamesInTable(table),
           QStringList({QStringLiteral("Alpha"), QStringLiteral("Beta"), QStringLiteral("Mike"),
                        QStringLiteral("Zara")}));

  clickSpotifyHeader(table, 3);
  QCOMPARE(table->horizontalHeader()->sortIndicatorSection(), 3);
  QCOMPARE(table->horizontalHeader()->sortIndicatorOrder(), Qt::AscendingOrder);
  QCOMPARE(spotifyArtistNamesInTable(table),
           QStringList({QStringLiteral("Mike"), QStringLiteral("Zara"), QStringLiteral("Alpha"),
                        QStringLiteral("Beta")}));

  clickSpotifyHeader(table, 3);
  QCOMPARE(table->horizontalHeader()->sortIndicatorOrder(), Qt::DescendingOrder);
  QCOMPARE(spotifyArtistNamesInTable(table),
           QStringList({QStringLiteral("Beta"), QStringLiteral("Alpha"), QStringLiteral("Zara"),
                        QStringLiteral("Mike")}));

  clickSpotifyHeader(table, 2);
  QCOMPARE(spotifyArtistNamesInTable(table),
           QStringList({QStringLiteral("Alpha"), QStringLiteral("Beta"), QStringLiteral("Zara"),
                        QStringLiteral("Mike")}));

  clickSpotifyHeader(table, 1);
  QCOMPARE(spotifyArtistNamesInTable(table),
           QStringList({QStringLiteral("Alpha"), QStringLiteral("Beta"), QStringLiteral("Mike"),
                        QStringLiteral("Zara")}));
  clickSpotifyHeader(table, 1);
  QCOMPARE(spotifyArtistNamesInTable(table),
           QStringList({QStringLiteral("Zara"), QStringLiteral("Mike"), QStringLiteral("Beta"),
                        QStringLiteral("Alpha")}));

  // Following an artist moves them between the two action groups on resort.
  clickSpotifyHeader(table, 3);
  QCOMPARE(spotifyArtistNamesInTable(table),
           QStringList({QStringLiteral("Mike"), QStringLiteral("Zara"), QStringLiteral("Alpha"),
                        QStringLiteral("Beta")}));
  dialog.setSpotifyFollowStatus(
      {QStringLiteral("artist-a"), QStringLiteral("artist-b"), QStringLiteral("artist-m")}, true);
  QCOMPARE(spotifyArtistNamesInTable(table),
           QStringList({QStringLiteral("Zara"), QStringLiteral("Alpha"), QStringLiteral("Beta"),
                        QStringLiteral("Mike")}));

  auto *statusLabel = dialog.findChild<QLabel *>(QStringLiteral("spotifyFollowStatus"));
  QVERIFY(statusLabel);
  dialog.setSpotifyFollowStatus(
      {QStringLiteral("artist-a"), QStringLiteral("artist-b"), QStringLiteral("artist-m")}, true,
      QStringLiteral("offline"));
  QVERIFY(!statusLabel->isHidden());
  QCOMPARE(statusLabel->text(), QStringLiteral("offline"));
  dialog.setSpotifyFollowStatus(
      {QStringLiteral("artist-a"), QStringLiteral("artist-b"), QStringLiteral("artist-m")}, true);
  QVERIFY(statusLabel->isHidden());
  QVERIFY(statusLabel->text().isEmpty());
}

void SettingsDialogTest::spotifyArtistButtonsFitTheirRowsAndLabels() {
  PlayerConfig config;
  MachineConfig machineConfig;
  SettingsDialog dialog(&config, &machineConfig, nullptr);
  dialog.resize(1000, 700);
  dialog.setSpotifyArtists(
      {{QStringLiteral("artist-a"), QStringLiteral("New Artist"),
        QStringLiteral("https://open.spotify.com/artist/artist-a"), QString(), {}},
       {QStringLiteral("artist-b"), QStringLiteral("Saved Artist"),
        QStringLiteral("https://open.spotify.com/artist/artist-b"), QString(), {}}},
      {QStringLiteral("artist-b")}, true);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  showSpotifyTab(dialog);
  QApplication::processEvents();

  auto *table = dialog.findChild<CommonUi::TableWidget *>(QStringLiteral("spotifyArtistsTable"));
  QVERIFY(table);
  auto *actionCell = table->cellWidget(0, 3);
  QVERIFY(actionCell);
  auto *button = actionCell->findChild<QPushButton *>(
      QStringLiteral("spotifyArtistFollowButton"));
  QVERIFY(button);
  QVERIFY(qobject_cast<CommonUi::SmallButton *>(button));
  QCOMPARE(button->cursor().shape(), Qt::PointingHandCursor);
  QVERIFY2(button->height() < table->rowHeight(0),
           qPrintable(QStringLiteral("button height %1 should be smaller than row height %2")
                          .arg(button->height())
                          .arg(table->rowHeight(0))));
  const auto assertFits = [&]() {
    const int textWidth = QFontMetrics(button->font()).horizontalAdvance(button->text());
    const int minimumButtonWidth =
        textWidth +
        2 * CommonUi::scalePx(CommonUi::DesignTokens::Button::PaddingHorizontalCompact);
    QVERIFY2(button->width() >= minimumButtonWidth,
             qPrintable(QStringLiteral("button %1 is narrower than its text needs (%2)")
                            .arg(button->width())
                            .arg(minimumButtonWidth)));
    const int horizontalInset =
        CommonUi::scalePx(CommonUi::DesignTokens::Table::CellInsetHorizontal);
    QVERIFY2(actionCell->width() >= button->width() + 2 * horizontalInset,
             qPrintable(QStringLiteral("action cell %1 is narrower than its button %2 plus insets")
                            .arg(actionCell->width())
                            .arg(button->width())));
  };
  assertFits();

  button->click();
  QApplication::processEvents();
  QCOMPARE(button->text(), QStringLiteral("Following…"));
  QVERIFY(!button->isEnabled());
  assertFits();
}

void SettingsDialogTest::spotifyArtistSongsShareOneMiniPreviewPlayer() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString firstPath = dir.filePath(QStringLiteral("first.wav"));
  const QString secondPath = dir.filePath(QStringLiteral("second.wav"));
  QVERIFY(writeSilentWav(firstPath, 4));
  QVERIFY(writeSilentWav(secondPath, 4));

  PlayerConfig config;
  MachineConfig machineConfig;
  SettingsDialog dialog(&config, &machineConfig, nullptr);
  dialog.resize(1000, 700);
  dialog.setSpotifyArtists(
      {{QStringLiteral("artist-other"), QStringLiteral("Other Artist"),
        QStringLiteral("https://open.spotify.com/artist/artist-other"), QString(),
        {{QStringLiteral("Echo"), firstPath}}},
       {QStringLiteral("artist-songs"), QStringLiteral("Song Artist"),
        QStringLiteral("https://open.spotify.com/artist/artist-songs"), QString(),
        {{QStringLiteral("Alpha"), firstPath},
         {QStringLiteral("Bravo"), secondPath},
         {QStringLiteral("Charlie"), firstPath},
         {QStringLiteral("Delta"), secondPath}}}},
      {}, true);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  showSpotifyTab(dialog);
  QApplication::processEvents();

  auto *table = dialog.findChild<CommonUi::TableWidget *>(QStringLiteral("spotifyArtistsTable"));
  QVERIFY(table);
  int songArtistRow = -1;
  for (int row = 0; row < table->rowCount(); ++row) {
    if (table->item(row, 1)->text() == QStringLiteral("Song Artist")) {
      songArtistRow = row;
      break;
    }
  }
  QVERIFY(songArtistRow >= 0);
  QWidget *songsCell = table->cellWidget(songArtistRow, 2);
  QVERIFY(songsCell);
  const QList<QPushButton *> playButtons =
      songsCell->findChildren<QPushButton *>(QStringLiteral("spotifySongPlayButton"));
  QCOMPARE(playButtons.size(), 3);
  QStringList shownTitles;
  for (QPushButton *playButton : playButtons) {
    QVERIFY(!playButton->icon().isNull());
    QCOMPARE(playButton->cursor().shape(), Qt::PointingHandCursor);
    shownTitles.append(playButton->property("spotifySongTitle").toString());
  }
  QCOMPARE(shownTitles, QStringList({QStringLiteral("Alpha"), QStringLiteral("Bravo"),
                                     QStringLiteral("Charlie")}));
  const QList<QLabel *> titleLabels =
      songsCell->findChildren<QLabel *>(QStringLiteral("spotifySongTitle"));
  QCOMPARE(titleLabels.size(), 3);
  QCOMPARE(titleLabels.at(0)->text(), QStringLiteral("Alpha"));
  QCOMPARE(titleLabels.at(2)->text(), QStringLiteral("Charlie"));

  auto *previewPlayer = dialog.findChild<QWidget *>(QStringLiteral("spotifyPreviewPlayer"));
  auto *previewTitle = dialog.findChild<QLabel *>(QStringLiteral("spotifyPreviewTitle"));
  auto *previewTime = dialog.findChild<QLabel *>(QStringLiteral("spotifyPreviewTime"));
  auto *previewPlayPause = dialog.findChild<QPushButton *>(
      QStringLiteral("spotifyPreviewPlayPause"));
  auto *waveform = dialog.findChild<CommonUi::WaveformBar *>(
      QStringLiteral("spotifyPreviewWaveform"));
  QVERIFY(previewPlayer);
  QVERIFY(previewTitle);
  QVERIFY(previewTime);
  QVERIFY(previewPlayPause);
  QVERIFY(waveform);
  QVERIFY(previewPlayer->isHidden());
  QVERIFY(!waveform->rangeSelectionEnabled());
  QVERIFY(dialog.findChildren<CommonUi::AudioEngine *>().isEmpty());

  QSignalSpy previewSpy(&dialog, &SettingsDialog::spotifyPreviewStarted);
  playButtons.at(0)->click();
  QCOMPARE(previewSpy.size(), 1);
  QVERIFY(!previewPlayer->isHidden());
  QCOMPARE(previewTitle->text(), QStringLiteral("Alpha"));
  auto *previewAudio = dialog.findChild<CommonUi::AudioEngine *>(
      QStringLiteral("spotifyPreviewAudio"));
  QVERIFY(previewAudio);
  QCOMPARE(previewAudio->currentFilePath(), firstPath);
  QTRY_COMPARE(previewAudio->state(), PlaybackState::Playing);
  QCOMPARE(dialog.findChildren<CommonUi::AudioEngine *>().size(), 1);

  playButtons.at(1)->click();
  QCOMPARE(previewSpy.size(), 2);
  QCOMPARE(dialog.findChild<CommonUi::AudioEngine *>(QStringLiteral("spotifyPreviewAudio")),
           previewAudio);
  QCOMPARE(previewAudio->currentFilePath(), secondPath);
  QCOMPARE(previewTitle->text(), QStringLiteral("Bravo"));
  QCOMPARE(dialog.findChildren<CommonUi::AudioEngine *>().size(), 1);

  previewPlayPause->click();
  QTRY_COMPARE(previewAudio->state(), PlaybackState::Paused);
  previewPlayPause->click();
  QTRY_COMPARE(previewAudio->state(), PlaybackState::Playing);

  emit waveform->seekRequested(1000);
  QCOMPARE(previewAudio->positionMs(), 1000);
  QVERIFY(previewTime->text().contains(QStringLiteral(" / ")));
}

void SettingsDialogTest::settingsShowNoExplanatorySlopHints() {
  PlayerConfig config;
  MachineConfig machineConfig;
  SettingsDialog dialog(&config, &machineConfig, nullptr);
  const QStringList forbidden{
      QStringLiteral("Follow or unfollow linked artists"),
      QStringLiteral("Increase this if playback drops out"),
      QStringLiteral("Reduces CPU use when shifting pitch"),
      QStringLiteral("NOTE: Playback settings take effect"),
      QStringLiteral("Starts Music Player in the background at login"),
      QStringLiteral("Get your user token from"),
      QStringLiteral("Applies the next time Music Player starts.")};
  const QList<QLabel *> labels = dialog.findChildren<QLabel *>();
  for (QLabel *label : labels) {
    for (const QString &text : forbidden) {
      QVERIFY2(!label->text().contains(text), qPrintable(label->text()));
    }
  }

  auto *statusLabel = dialog.findChild<QLabel *>(QStringLiteral("spotifyFollowStatus"));
  QVERIFY(statusLabel);
  QVERIFY(statusLabel->isHidden());
  QVERIFY(statusLabel->text().isEmpty());

  dialog.setSpotifyArtists(
      {{QStringLiteral("artist-a"), QStringLiteral("Artist"),
        QStringLiteral("https://open.spotify.com/artist/artist-a"), QString(), {}}},
      {}, true);
  QVERIFY(statusLabel->isHidden());
  QVERIFY(statusLabel->text().isEmpty());
}

void SettingsDialogTest::artistAliasesRoundTripInSharedConfig() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previousConfigHome = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const auto restoreConfigHome = qScopeGuard([previousConfigHome] {
    previousConfigHome.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                                 : qputenv("XDG_CONFIG_HOME", previousConfigHome);
  });

  PlayerConfig config = PlayerConfig::defaults();
  config.artistAliases.insert(QStringLiteral("артист пример"),
                              QStringLiteral("Example Artist"));
  config.artistAliases.insert(QStringLiteral("márton example"), QStringLiteral("Example Artist"));
  config.save();

  const QString path = CommonUi::JsonStore::configPath(QStringLiteral("musicplayer"),
                                                       QStringLiteral("config.json"));
  const QJsonObject stored = CommonUi::JsonStore::read(path);
  QCOMPARE(stored.value(QStringLiteral("data_revision")).toInt(),
           PlayerConfig::kDataRevision);
  const QJsonObject aliases = stored.value(QStringLiteral("artist_aliases")).toObject();
  QCOMPARE(aliases.value(QStringLiteral("артист пример")).toString(),
           QStringLiteral("Example Artist"));
  QCOMPARE(aliases.value(QStringLiteral("márton example")).toString(),
           QStringLiteral("Example Artist"));

  const PlayerConfig loaded = PlayerConfig::load();
  QCOMPARE(loaded.artistAliases, config.artistAliases);
}

void SettingsDialogTest::spotifyArtistLinksRoundTripAndNormalizeNames() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previousConfigHome = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const auto restoreConfigHome = qScopeGuard([previousConfigHome] {
    previousConfigHome.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                                 : qputenv("XDG_CONFIG_HOME", previousConfigHome);
  });

  ArtistLinksConfig links;
  const QString key = spotifyArtistKey(QStringLiteral("  KENØK "));
  links.urls.insert(key, QStringLiteral("https://open.spotify.com/artist/example"));
  links.images.insert(key, QStringLiteral("https://i.scdn.co/image/example"));
  links.save();

  const ArtistLinksConfig loaded = ArtistLinksConfig::load();
  QCOMPARE(loaded.urls.value(QStringLiteral("kenøk")),
           QStringLiteral("https://open.spotify.com/artist/example"));
  QCOMPARE(loaded.images.value(QStringLiteral("kenøk")),
           QStringLiteral("https://i.scdn.co/image/example"));
  QCOMPARE(spotifyArtistNames(QStringLiteral("KENØK， Owl Vera; kenøk")),
           QStringList({QStringLiteral("KENØK"), QStringLiteral("Owl Vera")}));
  QCOMPARE(spotifyArtistKey(QStringLiteral("  OWL VERA  ")), QStringLiteral("owl vera"));
}

void SettingsDialogTest::omkarArtistResultsParseLinksAndImages() {
  const QByteArray payload = R"JSON({"results":[
    {"type":"artist","id":"4tGnFjmjmMdZZh7NxWjNaw","name":"wiv",
     "link":"https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw",
     "images":[{"link":"https://i.scdn.co/image/small","width":160,"height":160},
                {"link":"https://i.scdn.co/image/large","width":640,"height":640}]},
    {"type":"artist","id":"4tGnFjmjmMdZZh7NxWjNaw","name":"duplicate",
     "link":"https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw","images":[]},
    {"type":"track","id":"not-an-artist-id","name":"ignored","images":[]}
  ]})JSON";

  const QList<SpotifyArtistLink> results = parseOmkarArtistResults(payload);
  QCOMPARE(results.size(), 1);
  QCOMPARE(results.first().spotifyId, QStringLiteral("4tGnFjmjmMdZZh7NxWjNaw"));
  QCOMPARE(results.first().name, QStringLiteral("wiv"));
  QCOMPARE(results.first().url,
           QStringLiteral("https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw"));
  QCOMPARE(results.first().imageUrl, QStringLiteral("https://i.scdn.co/image/large"));
}

void SettingsDialogTest::spotifyArtistUrlPastesUseThatProfile() {
  const auto link = spotifyArtistLinkFromUrl(
      QStringLiteral("https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw?si=abc123"));
  QVERIFY(link.has_value());
  QCOMPARE(link->spotifyId, QStringLiteral("4tGnFjmjmMdZZh7NxWjNaw"));
  QCOMPARE(link->name, QStringLiteral("Unknown artist"));
  QCOMPARE(link->url,
           QStringLiteral("https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw"));
  QVERIFY(link->imageUrl.isEmpty());

  const auto localized = spotifyArtistLinkFromUrl(
      QStringLiteral("  open.spotify.com/intl-de/artist/4tGnFjmjmMdZZh7NxWjNaw/  "));
  QVERIFY(localized.has_value());
  QCOMPARE(localized->spotifyId, QStringLiteral("4tGnFjmjmMdZZh7NxWjNaw"));
  QCOMPARE(localized->url,
           QStringLiteral("https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw"));

  QVERIFY(!spotifyArtistLinkFromUrl(QStringLiteral("wiv")).has_value());
  QVERIFY(!spotifyArtistLinkFromUrl(
               QStringLiteral("https://open.spotify.com/track/4tGnFjmjmMdZZh7NxWjNaw"))
               .has_value());
  QVERIFY(!spotifyArtistLinkFromUrl(
               QStringLiteral("https://open.spotify.com/artist/not-a-valid-id"))
               .has_value());
}

void SettingsDialogTest::spotifyArtistResultsParseSpotapiShapes() {
  const QByteArray payload = R"JSON({"data":{"searchV2":{"artists":{"items":[
    {"data":{"uri":"spotify:artist:4tGnFjmjmMdZZh7NxWjNaw","profile":{"name":"wiv"},
      "visuals":{"avatarImage":{"sources":[
        {"url":"https://i.scdn.co/image/wiv","width":640,"height":640}]}}}}
  ]}}}})JSON";

  const QList<SpotifyCoverSearch::ArtistResult> results =
      SpotifyCoverSearch::parseArtistResults(payload);
  QCOMPARE(results.size(), 1);
  QCOMPARE(results.first().spotifyId, QStringLiteral("4tGnFjmjmMdZZh7NxWjNaw"));
  QCOMPARE(results.first().name, QStringLiteral("wiv"));
  QCOMPARE(results.first().url,
           QStringLiteral("https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw"));
  QCOMPARE(results.first().imageUrl, QStringLiteral("https://i.scdn.co/image/wiv"));
}

void SettingsDialogTest::artistLinksLiveOutsideTheSharedConfig() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previous = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const auto restore = qScopeGuard([previous] {
    previous.isEmpty() ? qunsetenv("XDG_CONFIG_HOME") : qputenv("XDG_CONFIG_HOME", previous);
  });

  // A config.json written by an older build still has the mapping.
  const QString sharedPath =
      CommonUi::JsonStore::configPath(QStringLiteral("musicplayer"),
                                      QStringLiteral("config.json"));
  QJsonObject legacy;
  legacy.insert(QStringLiteral("data_revision"), 2);
  legacy.insert(QStringLiteral("music_folders"), QJsonArray{QStringLiteral("/old")});
  legacy.insert(QStringLiteral("spotify_artist_urls"),
                QJsonObject{{QStringLiteral("kenøk"),
                             QStringLiteral("https://open.spotify.com/artist/example")}});
  legacy.insert(QStringLiteral("spotify_artist_images"),
                QJsonObject{{QStringLiteral("kenøk"),
                             QStringLiteral("https://i.scdn.co/image/example")}});
  QVERIFY(CommonUi::JsonStore::write(sharedPath, legacy));

  const ArtistLinksConfig links = ArtistLinksConfig::load();
  QCOMPARE(links.urls.value(QStringLiteral("kenøk")),
           QStringLiteral("https://open.spotify.com/artist/example"));
  QCOMPARE(links.images.value(QStringLiteral("kenøk")),
           QStringLiteral("https://i.scdn.co/image/example"));
  QVERIFY(ArtistLinksConfig::path().contains(QStringLiteral("artist_links")));

  // The old copy is gone, and the rest of the shared config is untouched.
  const QJsonObject shared = CommonUi::JsonStore::read(sharedPath);
  QVERIFY(!shared.contains(QStringLiteral("spotify_artist_urls")));
  QVERIFY(!shared.contains(QStringLiteral("spotify_artist_images")));
  QCOMPARE(shared.value(QStringLiteral("music_folders")).toArray(),
           QJsonArray{QStringLiteral("/old")});
}

// The avatars belong to the synced media config directory: a cache clean must
// not wipe them, and every machine needs them with no network.
void SettingsDialogTest::artistImagesDirLivesInTheSyncedConfigDir() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previous = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const auto restore = qScopeGuard([previous] {
    previous.isEmpty() ? qunsetenv("XDG_CONFIG_HOME") : qputenv("XDG_CONFIG_HOME", previous);
  });
  QCOMPARE(spotifyArtistImagesDir(),
           dir.filePath(QStringLiteral("mymedia/spotify-artist-images")));
  QVERIFY(!spotifyArtistImagesDir().contains(QStringLiteral("/.cache/")));
}

namespace {

bool writeAvatar(const QString &path, int side) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QImage image(side, side, QImage::Format_RGB32);
  image.fill(Qt::darkGray);
  return image.save(path, "JPG", 85);
}

} // namespace

// The cache copy is the optimized square; the synced directory can still hold
// the padded canvas an older build wrote. Upgrading must not re-download what
// the cache already has, and must not carry the big files across.
void SettingsDialogTest::artistImagesMigrateOutOfTheCacheDir() {
  QTemporaryDir configHome;
  QTemporaryDir cacheHome;
  QVERIFY(configHome.isValid() && cacheHome.isValid());
  const QByteArray previousConfig = qgetenv("XDG_CONFIG_HOME");
  const QByteArray previousCache = qgetenv("XDG_CACHE_HOME");
  qputenv("XDG_CONFIG_HOME", configHome.path().toUtf8());
  qputenv("XDG_CACHE_HOME", cacheHome.path().toUtf8());
  const auto restore = qScopeGuard([previousConfig, previousCache] {
    previousConfig.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                             : qputenv("XDG_CONFIG_HOME", previousConfig);
    previousCache.isEmpty() ? qunsetenv("XDG_CACHE_HOME")
                            : qputenv("XDG_CACHE_HOME", previousCache);
  });

  const QString key = spotifyArtistImageCacheKey(
      QStringLiteral("https://i.scdn.co/image/example")) +
                      QStringLiteral(".jpg");
  const QString cached = legacySpotifyArtistImagesDir() + QStringLiteral("/") + key;
  const QString stored = spotifyArtistThumbnailsDir() + QStringLiteral("/") + key;
  QVERIFY(writeAvatar(cached, kSpotifyArtistAvatarPx));
  // What the older build left behind: a bigger picture on a padded canvas.
  QVERIFY(writeAvatar(stored, 256));

  // A cache file that is itself oversized is not copied either.
  const QString bigKey = spotifyArtistImageCacheKey(
                             QStringLiteral("https://i.scdn.co/image/big")) +
                         QStringLiteral(".jpg");
  QVERIFY(writeAvatar(legacySpotifyArtistImagesDir() + QStringLiteral("/") + bigKey, 640));

  // An avatar the cache never had, so nothing would replace its padded canvas.
  const QString orphanKey = spotifyArtistImageCacheKey(
                                QStringLiteral("https://i.scdn.co/image/orphan")) +
                            QStringLiteral(".jpg");
  const QString orphan = spotifyArtistThumbnailsDir() + QStringLiteral("/") + orphanKey;
  QVERIFY(writeAvatar(orphan, 256));

  QCOMPARE(migrateSpotifyArtistImages(), 2);
  QCOMPARE(QImageReader(stored).size(), QSize(kSpotifyArtistAvatarPx, kSpotifyArtistAvatarPx));
  QCOMPARE(QImageReader(orphan).size(), QSize(kSpotifyArtistAvatarPx, kSpotifyArtistAvatarPx));
  QVERIFY(QFileInfo(orphan).size() < 8192);
  QVERIFY(!QFileInfo::exists(spotifyArtistThumbnailsDir() + QStringLiteral("/") + bigKey));

  // Launching again does no work, and the cache copy stays for older binaries.
  QCOMPARE(migrateSpotifyArtistImages(), 0);
  QVERIFY(QFileInfo::exists(cached));
}

// The point of keeping the files: a row paints from disk without a request.
void SettingsDialogTest::aStoredAvatarIsUsedWithoutNetwork() {
  QTemporaryDir configHome;
  QVERIFY(configHome.isValid());
  const QByteArray previous = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", configHome.path().toUtf8());
  const auto restore = qScopeGuard([previous] {
    previous.isEmpty() ? qunsetenv("XDG_CONFIG_HOME") : qputenv("XDG_CONFIG_HOME", previous);
  });

  CommonUi::NetworkImageCache cache;
  cache.setCacheDirectory(spotifyArtistImagesDir());
  const QString key = spotifyArtistImageCacheKey(
      QStringLiteral("https://i.scdn.co/image/example"));
  QVERIFY(writeAvatar(cache.resolveDiskPath(key, false), kSpotifyArtistAvatarPx));

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  bool answered = false;
  server.responseHandler = [&answered](const MockHttpServer::Request &) {
    answered = true;
    return CommonQtTest::httpResponse(200, "OK", QByteArray(),
                                      "Content-Type: image/jpeg\r\n");
  };
  cache.request(QUrl(QStringLiteral("http://127.0.0.1:%1/avatar.jpg").arg(server.serverPort())),
                key);
  QTest::qWait(150);

  QVERIFY2(!answered, "a stored avatar must not be fetched again");
  QVERIFY(!cache.cached(key).isNull());
}

// The stored avatar has to be exactly the square the circles draw. The command
// this guards against used a larger box with `>` (never enlarge), so a small
// picture stayed small and -extent padded it onto a white canvas.
void SettingsDialogTest::artistAvatarResizeArgsFillTheStoredSquare() {
  const QStringList args = artistAvatarResizeArgs();
  const QString side = QStringLiteral("%1x%1").arg(kSpotifyArtistAvatarPx);

  const int thumbnail = args.indexOf(QStringLiteral("-thumbnail"));
  QVERIFY(thumbnail >= 0);
  QCOMPARE(args.value(thumbnail + 1), side + QStringLiteral("^"));

  const int extent = args.indexOf(QStringLiteral("-extent"));
  QVERIFY(extent >= 0);
  QCOMPARE(args.value(extent + 1), side);

  QVERIFY(!args.join(QLatin1Char(' ')).contains(QLatin1Char('>')));
}

void SettingsDialogTest::spotifySearchMatchesArtistOnlyWhenSongTitleMatches() {
  const QByteArray payload = R"JSON({
    "data": {
      "searchV2": {
        "tracksV2": {
          "items": [
            {"item": {"data": {
              "uri": "spotify:track:111",
              "name": "Midnight Echo (feat. Guest)",
              "artists": {"items": [
                {"uri": "spotify:artist:4tGnFjmjmMdZZh7NxWjNaw", "profile": {"name": "wiv"}}
              ]}
            }}}
          ]
        },
        "artists": {
          "items": [
            {"data": {
              "uri": "spotify:artist:4tGnFjmjmMdZZh7NxWjNaw",
              "profile": {"name": "wiv"},
              "visuals": {"avatarImage": {"sources": [
                {"url": "https://i.scdn.co/image/wiv", "width": 640, "height": 640}
              ]}}
            }}
          ]
        }
      }
    }
  })JSON";

  const SpotifyCoverSearch::ArtistMatchResult matched =
      SpotifyCoverSearch::matchArtistInSearchPayload(payload, QStringLiteral("wiv"),
                                                     QStringLiteral("Midnight Echo"));
  QVERIFY(matched.found);
  QCOMPARE(matched.spotifyId, QStringLiteral("4tGnFjmjmMdZZh7NxWjNaw"));
  QCOMPARE(matched.url, QStringLiteral("https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw"));
  QCOMPARE(matched.imageUrl, QStringLiteral("https://i.scdn.co/image/wiv"));

  QVERIFY(!SpotifyCoverSearch::matchArtistInSearchPayload(payload, QStringLiteral("wiv"),
                                                          QStringLiteral("Different Song")).found);
  QVERIFY(!SpotifyCoverSearch::matchArtistInSearchPayload(payload, QStringLiteral("Other Artist"),
                                                          QStringLiteral("Midnight Echo")).found);
}

void SettingsDialogTest::spotifySearchFindsEveryArtistCreditedOnTheSong() {
  const QByteArray payload = R"JSON({
    "data": {
      "searchV2": {
        "tracksV2": {
          "items": [
            {"item": {"data": {
              "uri": "spotify:track:111",
              "name": "Midnight Echo",
              "artists": {"items": [
                {"uri": "spotify:artist:4tGnFjmjmMdZZh7NxWjNaw", "profile": {"name": "wiv"}},
                {"uri": "spotify:artist:2222222222222222222222", "profile": {"name": "Guest"}}
              ]}
            }}}
          ]
        },
        "artists": {
          "items": [
            {"data": {
              "uri": "spotify:artist:4tGnFjmjmMdZZh7NxWjNaw",
              "profile": {"name": "wiv"},
              "visuals": {"avatarImage": {"sources": [
                {"url": "https://i.scdn.co/image/wiv", "width": 640, "height": 640}
              ]}}
            }},
            {"data": {
              "uri": "spotify:artist:2222222222222222222222",
              "profile": {"name": "Guest"},
              "visuals": {"avatarImage": {"sources": [
                {"url": "https://i.scdn.co/image/guest", "width": 640, "height": 640}
              ]}}
            }}
          ]
        }
      }
    }
  })JSON";

  // Both credited artists belong to a track whose title matches the local song,
  // so the dialog can prefer both rows over the rest of the artist search. The
  // searched artist names the track, so it is the first of the two.
  const QList<SpotifyCoverSearch::ArtistMatchResult> matches =
      SpotifyCoverSearch::matchArtistsInSearchPayload(payload, QStringLiteral("wiv"),
                                                      QStringLiteral("Midnight Echo"));
  QCOMPARE(matches.size(), 2);
  QCOMPARE(matches.at(0).spotifyId, QStringLiteral("4tGnFjmjmMdZZh7NxWjNaw"));
  QCOMPARE(matches.at(0).url,
           QStringLiteral("https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw"));
  QCOMPARE(matches.at(0).imageUrl, QStringLiteral("https://i.scdn.co/image/wiv"));
  QCOMPARE(matches.at(0).trackLabel, QStringLiteral("wiv, Guest - Midnight Echo"));
  QCOMPARE(matches.at(1).spotifyId, QStringLiteral("2222222222222222222222"));
  QCOMPARE(matches.at(1).name, QStringLiteral("Guest"));
  QCOMPARE(matches.at(1).imageUrl, QStringLiteral("https://i.scdn.co/image/guest"));

  QVERIFY(SpotifyCoverSearch::matchArtistsInSearchPayload(payload, QStringLiteral("wiv"),
                                                          QStringLiteral("Other Song"))
              .isEmpty());
  // A different artist's song under the same title is not this artist's track.
  QVERIFY(SpotifyCoverSearch::matchArtistsInSearchPayload(payload,
                                                          QStringLiteral("Other Artist"),
                                                          QStringLiteral("Midnight Echo"))
              .isEmpty());
}

// The reported bug: "Save Me" exists by many artists, so a title-only match
// labelled all of them as matches and pushed the real one down the list.
void SettingsDialogTest::spotifySearchKeepsOnlyTheArtistCreditedOnTheSong() {
  const QByteArray payload = R"JSON({
    "data": {
      "searchV2": {
        "tracksV2": {
          "items": [
            {"item": {"data": {
              "uri": "spotify:track:1",
              "name": "Save Me",
              "artists": {"items": [
                {"uri": "spotify:artist:AAAAAAAAAAAAAAAAAAAAAA", "profile": {"name": "Someone Else"}}
              ]}
            }}},
            {"item": {"data": {
              "uri": "spotify:track:2",
              "name": "Save Me (Remastered)",
              "artists": {"items": [
                {"uri": "spotify:artist:BBBBBBBBBBBBBBBBBBBBBB", "profile": {"name": "Another Band"}}
              ]}
            }}},
            {"item": {"data": {
              "uri": "spotify:track:3",
              "name": "Save Me",
              "artists": {"items": [
                {"uri": "spotify:artist:CCCCCCCCCCCCCCCCCCCCCC", "profile": {"name": "Space Whales"}}
              ]}
            }}}
          ]
        },
        "artists": {
          "items": [
            {"data": {
              "uri": "spotify:artist:CCCCCCCCCCCCCCCCCCCCCC",
              "profile": {"name": "Space Whales"},
              "visuals": {"avatarImage": {"sources": [
                {"url": "https://i.scdn.co/image/whales", "width": 640, "height": 640}
              ]}}
            }}
          ]
        }
      }
    }
  })JSON";

  const QList<SpotifyCoverSearch::ArtistMatchResult> matches =
      SpotifyCoverSearch::matchArtistsInSearchPayload(payload, QStringLiteral("Space Whales"),
                                                      QStringLiteral("Save Me"));
  QCOMPARE(matches.size(), 1);
  QCOMPARE(matches.at(0).name, QStringLiteral("Space Whales"));
  QCOMPARE(matches.at(0).trackLabel, QStringLiteral("Space Whales - Save Me"));

  // The artist name is checked case-insensitively against the track credits.
  const QList<SpotifyCoverSearch::ArtistMatchResult> caseInsensitive =
      SpotifyCoverSearch::matchArtistsInSearchPayload(payload, QStringLiteral("space WHALES"),
                                                      QStringLiteral("Save Me"));
  QCOMPARE(caseInsensitive.size(), 1);
  QCOMPARE(caseInsensitive.at(0).spotifyId, QStringLiteral("CCCCCCCCCCCCCCCCCCCCCC"));
}

// A featured artist is on the same track, but the row carrying the searched
// name must come first.
void SettingsDialogTest::spotifySearchRanksTheNamingArtistFirst() {
  const QByteArray payload = R"JSON({
    "data": {
      "searchV2": {
        "tracksV2": {
          "items": [
            {"item": {"data": {
              "uri": "spotify:track:1",
              "name": "Save Me",
              "artists": {"items": [
                {"uri": "spotify:artist:FFFFFFFFFFFFFFFFFFFFFF", "profile": {"name": "Feature Guest"}},
                {"uri": "spotify:artist:CCCCCCCCCCCCCCCCCCCCCC", "profile": {"name": "Space Whales"}}
              ]}
            }}}
          ]
        },
        "artists": {"items": []}
      }
    }
  })JSON";

  const QList<SpotifyCoverSearch::ArtistMatchResult> matches =
      SpotifyCoverSearch::matchArtistsInSearchPayload(payload, QStringLiteral("Space Whales"),
                                                      QStringLiteral("Save Me"));
  QCOMPARE(matches.size(), 2);
  QCOMPARE(matches.at(0).name, QStringLiteral("Space Whales"));
  QCOMPARE(matches.at(1).name, QStringLiteral("Feature Guest"));
  QCOMPARE(matches.at(0).trackLabel, matches.at(1).trackLabel);
}

void SettingsDialogTest::spotifyArtistOverviewDetectsTrackTitleAndAvatar() {
  const QByteArray payload = R"JSON({
    "data": {
      "artistUnion": {
        "uri": "spotify:artist:4tGnFjmjmMdZZh7NxWjNaw",
        "profile": {"name": "wiv"},
        "visuals": {"avatarImage": {"sources": [
          {"url": "https://i.scdn.co/image/wiv-avatar", "width": 640, "height": 640}
        ]}},
        "discography": {
          "topTracks": {"items": [{"track": {"name": "Silver Lining"}}]},
          "popularReleasesAlbums": {"items": []},
          "albums": {"items": []},
          "singles": {"items": []}
        }
      }
    }
  })JSON";

  QString imageUrl;
  QVERIFY(SpotifyCoverSearch::artistOverviewHasTrackTitle(payload, QStringLiteral("silver lining"),
                                                          &imageUrl));
  QCOMPARE(imageUrl, QStringLiteral("https://i.scdn.co/image/wiv-avatar"));
  QVERIFY(!SpotifyCoverSearch::artistOverviewHasTrackTitle(payload, QStringLiteral("Not Present")));
}

QTEST_MAIN(SettingsDialogTest)
#include "settings_dialog_test.moc"
