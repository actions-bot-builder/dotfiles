#pragma once

#include "../scrobbler/listenbrainz_scrobbler.h"
#include "config.h"
#include <common-qt/path_input_row.h>
#include <common-qt/path_list_editor.h>
#include <common-qt/settings_dialog_base.h>
#include <common-qt/app_ui_scale.h>
#include <QCheckBox>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QSet>
#include <QSpinBox>
#include <QString>

// Musicplayer settings dialog and Spotify artist settings.

namespace CommonUi {
class AudioEngine;
class TableWidget;
class WaveformBar;
}

struct SpotifyArtistSong {
  QString title;
  QString filePath;
};

struct SpotifyArtistSetting {
  QString artistId;
  QString name;
  QString url;
  QString imagePath;
  QList<SpotifyArtistSong> songs;
};

class SettingsDialog : public CommonUi::SettingsDialogBase {
  Q_OBJECT

public:
  explicit SettingsDialog(PlayerConfig *config, MachineConfig *machineConfig,
                          ListenBrainzScrobbler *scrobbler,
                          QWidget *parent = nullptr);

  void setSpotifyArtists(QList<SpotifyArtistSetting> artists,
                         const QSet<QString> &followedArtistIds, bool statusLoaded);
  void setSpotifyFollowStatus(const QSet<QString> &followedArtistIds, bool statusLoaded,
                              const QString &error = QString());
  void completeSpotifyArtistFollowChange(const QString &artistId, bool succeeded,
                                        const QString &error,
                                        const QSet<QString> &followedArtistIds,
                                        bool statusLoaded);

signals:
  void configSaved();
  void autoIndexSpotifyArtistsRequested();
  void reindexSpotifyArtistsRequested();
  void spotifyArtistFollowChangeRequested(const QString &artistName, const QString &spotifyUrl,
                                          bool following);
  /// Emitted before the shared Spotify-tab preview starts so the main player stops.
  void spotifyPreviewStarted();

private slots:
  void onListenBrainzConnectClicked();
  void onListenBrainzDisconnectClicked();

private:
  void setupUi();
  void setupSpotifyTab();
  void sortSpotifyArtists();
  void populateSpotifyArtistsTable();
  void refreshSpotifyArtistRows();
  void updateSpotifyArtistButtons();
  void updateSpotifyActionColumnWidth();
  void updateSpotifyFollowStatusLabel(const QString &error);
  CommonUi::AudioEngine *ensureSpotifyPreviewAudio();
  void playSpotifySong(const SpotifyArtistSong &song);
  void updateSpotifyPreviewControls();
  void updateSpotifyPreviewTime();
  void updateScrobblingStatus();
  void save();

  PlayerConfig *m_config = nullptr;
  MachineConfig *m_machineConfig = nullptr;
  ListenBrainzScrobbler *m_scrobbler = nullptr;

  CommonUi::PathListEditor *m_musicEditor = nullptr;
  CommonUi::PathListEditor *m_hiddenEditor = nullptr;
  CommonUi::PathListEditor *m_ignoredEditor = nullptr;
  CommonUi::PathInputRow *m_playlistsDirRow = nullptr;
  CommonUi::PathInputRow *m_playlistExportDirRow = nullptr;
  QCheckBox *m_playlistExportRelativeCheck = nullptr;
  QCheckBox *m_autostartCheck = nullptr;
  QSpinBox *m_audioBufferMs = nullptr;
  QCheckBox *m_lowCpuPitch = nullptr;

  QCheckBox *m_listenBrainzEnabledCheck = nullptr;
  QLineEdit *m_listenBrainzTokenEdit = nullptr;
  QPushButton *m_listenBrainzConnectBtn = nullptr;
  QPushButton *m_listenBrainzDisconnectBtn = nullptr;
  QLabel *m_scrobblingStatusLabel = nullptr;
  QLabel *m_spotifyFollowStatusLabel = nullptr;
  CommonUi::TableWidget *m_spotifyArtistsTable = nullptr;
  QWidget *m_spotifyPreviewPlayer = nullptr;
  QLabel *m_spotifyPreviewTitle = nullptr;
  QLabel *m_spotifyPreviewTime = nullptr;
  QPushButton *m_spotifyPreviewPlayButton = nullptr;
  CommonUi::WaveformBar *m_spotifyPreviewWaveform = nullptr;
  CommonUi::AudioEngine *m_spotifyPreviewAudio = nullptr;
  QList<SpotifyArtistSetting> m_spotifyArtists;
  QSet<QString> m_followedSpotifyArtistIds;
  QSet<QString> m_pendingSpotifyArtistIds;
  QHash<QString, QString> m_spotifyFollowErrors;
  int m_spotifySortColumn = 1;
  Qt::SortOrder m_spotifySortOrder = Qt::AscendingOrder;
  qint64 m_spotifyPreviewDurationMs = 0;
  bool m_spotifyFollowStatusLoaded = false;
  CommonUi::UiScaleSelector *m_uiScale = nullptr;
};
