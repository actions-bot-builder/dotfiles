#include "settings_dialog.h"
#include <common-qt/dialog_helpers.h>
#include <common-qt/ui.h>

#include <common-qt/audio_engine.h>
using CommonUi::PlaybackOptions;

#include <common-qt/widgets.h>

#include <QFileInfo>
#include <QPointer>
#include <QSpinBox>

SettingsDialog::SettingsDialog(PlayerConfig *config, MachineConfig *machineConfig,
                               ListenBrainzScrobbler *scrobbler, QWidget *parent)
    : CommonUi::SettingsDialogBase(QStringLiteral("Music Player Settings"), parent),
      m_config(config), m_machineConfig(machineConfig), m_scrobbler(scrobbler) {
  resize(920, 700);
  setSaveOnReject(false);
  setSaveOnClose(false);
  addSaveHandler([this] { save(); });
  setupUi();
}

void SettingsDialog::setupUi() {
  // Each editor brings its own list/add-row grip, so no outer splitter between them.
  auto *genLayout = addTab(QStringLiteral("Folders && Playlists"));

  m_musicEditor = new CommonUi::PathListEditor(QStringLiteral("Music Folders:"), QString(), this);
  m_musicEditor->setResizeWindowWithView(true);
  m_musicEditor->setBrowseDialogTitle(QStringLiteral("Select Music Folder"));
  m_musicEditor->setPaths(m_config->musicFolders);
  genLayout->addWidget(m_musicEditor, 1);

  m_hiddenEditor = new CommonUi::PathListEditor(
      QStringLiteral("Hidden Folders (Hidden from \"All Tracks\" view):"), QString(),
      this);
  m_hiddenEditor->setResizeWindowWithView(true);
  m_hiddenEditor->setBrowseDialogTitle(QStringLiteral("Select Folder to Hide"));
  m_hiddenEditor->setPaths(m_config->hiddenFolders);
  genLayout->addWidget(m_hiddenEditor, 1);

  m_ignoredEditor = new CommonUi::PathListEditor(QStringLiteral("Ignored Folders:"), QString(), this);
  m_ignoredEditor->setResizeWindowWithView(true);
  m_ignoredEditor->setBrowseDialogTitle(QStringLiteral("Select Folder to Ignore"));
  m_ignoredEditor->setPaths(m_config->ignoredFolders);
  genLayout->addWidget(m_ignoredEditor, 1);

  m_playlistsDirRow = addPathRow(genLayout, QStringLiteral("Playlists Storage Directory:"),
                                 QStringLiteral("Select Playlists Directory"));
  m_playlistsDirRow->setPath(m_config->playlistsDirectory);

  m_playlistExportDirRow =
      addPathRow(genLayout, QStringLiteral("Shared Playlist Directory (M3U8):"),
                 QStringLiteral("Select Shared Playlist Directory"));
  m_playlistExportDirRow->setPath(m_config->playlistExportDirectory);

  m_playlistExportRelativeCheck =
      addCheckBox(genLayout, QStringLiteral("Write relative paths in exported M3U8 files"),
                  m_config->playlistExportRelative);

  auto *playbackLayout = addTab(QStringLiteral("Playback"));
  m_audioBufferMs = new QSpinBox(this);
  m_audioBufferMs->setRange(PlaybackOptions::kMinBufferMs, PlaybackOptions::kMaxBufferMs);
  m_audioBufferMs->setSuffix(QStringLiteral(" ms"));
  m_audioBufferMs->setObjectName(QStringLiteral("audioBufferMs"));
  m_audioBufferMs->setValue(qBound(PlaybackOptions::kMinBufferMs, m_machineConfig->audioBufferMs,
                                   PlaybackOptions::kMaxBufferMs));
  addField(playbackLayout, QStringLiteral("Audio output buffer"), m_audioBufferMs);
  m_lowCpuPitch = addCheckBox(
      playbackLayout, QStringLiteral("Use low-CPU pitch processing"),
      m_machineConfig->lowCpuPitch);
  m_lowCpuPitch->setObjectName(QStringLiteral("lowCpuPitch"));
  playbackLayout->addStretch(1);

  auto *desktopLayout = addTab(QStringLiteral("Desktop"));
  m_autostartCheck = addCheckBox(
      desktopLayout, QStringLiteral("Autostart on login"),
      QFileInfo::exists(autostartDesktopPath()));
  m_autostartCheck->setObjectName(QStringLiteral("autostartOnLogin"));
  desktopLayout->addStretch(1);

  auto *scrobbleLayout = addTab(QStringLiteral("Scrobbling"));

  m_listenBrainzEnabledCheck = new QCheckBox("Enable ListenBrainz scrobbling", this);
  m_listenBrainzEnabledCheck->setChecked(m_config->listenBrainzEnabled);
  scrobbleLayout->addWidget(m_listenBrainzEnabledCheck);

  m_listenBrainzTokenEdit = new QLineEdit(m_config->listenBrainzUserToken, this);
  m_listenBrainzTokenEdit->setObjectName(QStringLiteral("listenBrainzUserToken"));
  m_listenBrainzTokenEdit->setEchoMode(QLineEdit::Password);
  m_listenBrainzTokenEdit->setPlaceholderText(QStringLiteral("Paste your user token"));
  addField(scrobbleLayout, QStringLiteral("User Token:"), m_listenBrainzTokenEdit);

  auto *tokenHint = new QLabel(
      QStringLiteral("<a href=\"https://listenbrainz.org/settings/\">ListenBrainz settings</a>"),
      this);
  tokenHint->setTextFormat(Qt::RichText);
  tokenHint->setTextInteractionFlags(Qt::TextBrowserInteraction);
  tokenHint->setOpenExternalLinks(true);
  tokenHint->setWordWrap(true);
  scrobbleLayout->addWidget(tokenHint);

  auto *authBtnRow = new QHBoxLayout();
  m_listenBrainzConnectBtn = new QPushButton("Connect", this);
  m_listenBrainzConnectBtn->setObjectName(QStringLiteral("listenBrainzConnect"));
  CommonUi::setStyleVariant(m_listenBrainzConnectBtn, CommonUi::StyleVariant::Success);
  connect(m_listenBrainzConnectBtn, &QPushButton::clicked, this,
          &SettingsDialog::onListenBrainzConnectClicked);
  authBtnRow->addWidget(m_listenBrainzConnectBtn);

  m_listenBrainzDisconnectBtn = new QPushButton("Disconnect", this);
  m_listenBrainzDisconnectBtn->setObjectName(QStringLiteral("listenBrainzDisconnect"));
  CommonUi::setStyleVariant(m_listenBrainzDisconnectBtn, CommonUi::StyleVariant::Danger);
  connect(m_listenBrainzDisconnectBtn, &QPushButton::clicked, this,
          &SettingsDialog::onListenBrainzDisconnectClicked);
  authBtnRow->addWidget(m_listenBrainzDisconnectBtn);
  authBtnRow->addStretch(1);
  scrobbleLayout->addLayout(authBtnRow);

  m_scrobblingStatusLabel = new QLabel(this);
  m_scrobblingStatusLabel->setWordWrap(true);
  updateScrobblingStatus();
  scrobbleLayout->addWidget(m_scrobblingStatusLabel);

  scrobbleLayout->addStretch(1);

  setupSpotifyTab();

  auto *uiLayout = addTab(QStringLiteral("UI"));
  m_uiScale = new CommonUi::UiScaleSelector(this);
  m_uiScale->setPercent(CommonUi::loadUiScalePercent(QStringLiteral("musicplayer")));
  addField(uiLayout, QStringLiteral("UI Scale:"), m_uiScale);
  uiLayout->addStretch(1);
}

void SettingsDialog::updateScrobblingStatus() {
  if (m_scrobbler && m_scrobbler->isAuthenticated()) {
    CommonUi::setTextStyle(m_scrobblingStatusLabel,
                           {CommonUi::ColorRole::SuccessText, CommonUi::FontScale::Xs, true});
    const QString username = m_scrobbler->username();
    m_scrobblingStatusLabel->setText(
        username.isEmpty() ? QStringLiteral("✓ Token configured; account name not validated.")
                           : QStringLiteral("✓ Connected as: %1").arg(username));
    m_listenBrainzConnectBtn->setEnabled(username.isEmpty());
    m_listenBrainzDisconnectBtn->setEnabled(true);
  } else {
    CommonUi::setTextStyle(m_scrobblingStatusLabel, CommonUi::TextStyles::Caption);
    m_scrobblingStatusLabel->setText(QStringLiteral("Not connected to ListenBrainz."));
    m_listenBrainzConnectBtn->setEnabled(true);
    m_listenBrainzDisconnectBtn->setEnabled(false);
  }
}

void SettingsDialog::onListenBrainzConnectClicked() {
  const QString token = m_listenBrainzTokenEdit->text().trimmed();
  if (!m_scrobbler || token.isEmpty()) {
    CommonUi::setTextStyle(m_scrobblingStatusLabel,
                           {CommonUi::ColorRole::ErrorText, CommonUi::FontScale::Xs, true});
    m_scrobblingStatusLabel->setText(QStringLiteral("Enter a ListenBrainz user token."));
    return;
  }

  CommonUi::setTextStyle(m_scrobblingStatusLabel,
                         {CommonUi::ColorRole::Accent, CommonUi::FontScale::Xs});
  m_scrobblingStatusLabel->setText(QStringLiteral("Connecting to ListenBrainz..."));
  m_listenBrainzConnectBtn->setEnabled(false);
  const QPointer<SettingsDialog> self(this);
  m_scrobbler->validateToken(token, [self, token](bool success, const QString &result) {
    if (!self) {
      return;
    }
    if (success) {
      self->m_scrobbler->setCredentials(result, token);
      self->m_config->listenBrainzUsername = result;
      self->m_config->listenBrainzUserToken = token;
      self->m_config->save();
      self->updateScrobblingStatus();
    } else {
      CommonUi::setTextStyle(self->m_scrobblingStatusLabel,
                             {CommonUi::ColorRole::ErrorText, CommonUi::FontScale::Xs, true});
      self->m_scrobblingStatusLabel->setText(
          QStringLiteral("Connection failed: %1").arg(result));
      self->m_listenBrainzConnectBtn->setEnabled(true);
    }
  });
}

void SettingsDialog::onListenBrainzDisconnectClicked() {
  if (!m_scrobbler) {
    return;
  }
  m_scrobbler->clearCredentials();
  m_config->listenBrainzUserToken.clear();
  m_config->listenBrainzUsername.clear();
  m_listenBrainzTokenEdit->clear();
  m_config->save();
  updateScrobblingStatus();
}

void SettingsDialog::save() {
  m_config->musicFolders = m_musicEditor->paths();
  m_config->hiddenFolders = m_hiddenEditor->paths();
  m_config->ignoredFolders = m_ignoredEditor->paths();

  m_config->playlistsDirectory = m_playlistsDirRow->path();
  m_config->playlistExportDirectory = m_playlistExportDirRow->path();
  m_config->playlistExportRelative = m_playlistExportRelativeCheck->isChecked();
  m_config->listenBrainzEnabled = m_listenBrainzEnabledCheck->isChecked();

  const bool autostart = m_autostartCheck->isChecked();
  QString autostartError;
  if (!setAutostartEnabled(autostart, &autostartError)) {
    CommonUi::showWarning(this, QStringLiteral("Autostart"), autostartError);
    markSaveFailed();
    return;
  }
  m_config->save();
  m_machineConfig->audioBufferMs = m_audioBufferMs->value();
  m_machineConfig->lowCpuPitch = m_lowCpuPitch->isChecked();

  if (m_uiScale) {
    CommonUi::saveUiScalePercent(QStringLiteral("musicplayer"), m_uiScale->percent());
  }

  m_machineConfig->save();

  if (m_scrobbler) {
    m_scrobbler->setEnabled(m_config->listenBrainzEnabled);
  }

  emit configSaved();
}
