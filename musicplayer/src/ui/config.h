#pragma once

#include <common-qt/app_config.h>

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QtGlobal>
#include <tuple>

// Common shared configuration across all machines
class PlayerConfig : public CommonUi::AppConfigBase<PlayerConfig> {
public:
  // Bump when the stored keys change: older builds then leave config.json alone.
  static constexpr int kDataRevision = 6;

  static PlayerConfig defaults();
  static PlayerConfig load();
  void save() const;

  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields = std::tuple{
        field("music_folders", &PlayerConfig::musicFolders, false),
        field("hidden_folders", &PlayerConfig::hiddenFolders, false),
        field("ignored_folders", &PlayerConfig::ignoredFolders, false),
        field("artist_aliases", &PlayerConfig::artistAliases, false),
        field("playlists_directory", &PlayerConfig::playlistsDirectory, false),
        field("playlist_export_directory", &PlayerConfig::playlistExportDirectory, false),
        field("playlist_export_relative", &PlayerConfig::playlistExportRelative, false),
        field("listenbrainz_enabled", &PlayerConfig::listenBrainzEnabled, false),
        field("listenbrainz_username", &PlayerConfig::listenBrainzUsername, false),
        field("listenbrainz_user_token", &PlayerConfig::listenBrainzUserToken, false)};
    return fields;
  }

  QStringList musicFolders;
  QStringList hiddenFolders;
  QStringList ignoredFolders;
  /// Case-folded tagged artist name → known artist name it aliases.
  QHash<QString, QString> artistAliases;
  QString playlistsDirectory;

  // M3U8 copies exported for the shared-folder sync. The internal XSPF is always
  // authoritative; this folder is only a bridge.
  QString playlistExportDirectory;
  bool playlistExportRelative = true;

  bool listenBrainzEnabled = false;
  QString listenBrainzUsername;
  QString listenBrainzUserToken;
};

/// XDG autostart entry that launches the Music Player window at login.
QString autostartDesktopPath();
/// Writes or removes that entry. An empty error means success.
bool setAutostartEnabled(bool enabled, QString *error = nullptr);

/// Artist → Spotify page/avatar URLs, per machine and outside config.json.
class ArtistLinksConfig : public CommonUi::AppConfigBase<ArtistLinksConfig> {
public:
  static QString path();
  /// Imports the copy older builds kept in config.json, then removes it there.
  static ArtistLinksConfig load();
  bool save() const;

  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields =
        std::tuple{field("spotify_artist_urls", &ArtistLinksConfig::urls, false),
                   field("spotify_artist_images", &ArtistLinksConfig::images, false)};
    return fields;
  }

  QHash<QString, QString> urls;
  QHash<QString, QString> images;
};

/// Splits tagged artist credits and removes duplicate names case-insensitively.
QStringList spotifyArtistNames(const QString &artistField);
QString spotifyArtistKey(const QString &artistName);
QString spotifyArtistImageCacheKey(const QString &imageUrl);
/// Where high-resolution artist images live: the synced media config directory,
/// so they survive a cache clean and remain available offline.
QString spotifyArtistImagesDir();
/// Where the small, optimized artist avatars used in table rows live.
QString spotifyArtistThumbnailsDir();
/// Where builds before that move kept them (the musicplayer cache directory).
QString legacySpotifyArtistImagesDir();
/// Rebuilds missing or incorrectly sized thumbnails from full-size art, then
/// fills remaining gaps from the old cache.
int migrateSpotifyArtistImages();

/// Side of the stored avatar files, in pixels. The extra resolution keeps the
/// 25-point artist circles sharp after downscaling.
constexpr int kSpotifyArtistAvatarPx = 128;
/// Maximum side of the stored artist image used by hover previews.
constexpr int kSpotifyArtistImageMaxPx = 512;

/// Center-crops an image to a square and resizes it for the Links column.
QImage artistAvatarThumbnail(const QImage &image);

/// ImageMagick arguments that crop and optimize an image to a square of `sidePx`.
QStringList artistImageResizeArgs(int sidePx);
/// ImageMagick arguments for the rounded table avatar thumbnail.
QStringList artistAvatarResizeArgs();

// Machine-specific local state stored in ${HOSTNAME}_config.json
class MachineConfig : public CommonUi::AppConfigBase<MachineConfig> {
public:
  static QString hostConfigPath();
  static MachineConfig load();
  void save() const;

  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields =
        std::tuple{field("window_geometry", &MachineConfig::windowGeometry),
                   field("sort_column", &MachineConfig::sortColumn, false),
                   field("sort_order", &MachineConfig::sortOrder, false),
                   field("last_played_file", &MachineConfig::lastPlayedFilePath, false),
                   field("last_played_position_ms", &MachineConfig::lastPlayedPositionMs, false),
                   field("volume", &MachineConfig::volume, false),
                   field("repeat_mode", &MachineConfig::repeatMode, false),
                   field("shuffle_enabled", &MachineConfig::shuffleEnabled, false),
                   field("last_playlist", &MachineConfig::lastPlaylistName, false),
                   field("search_query", &MachineConfig::searchQuery, false),
                   field("loop_a_ms", &MachineConfig::loopAMs, false),
                   field("loop_b_ms", &MachineConfig::loopBMs, false),
                   field("audio_buffer_ms", &MachineConfig::audioBufferMs, false),
                   field("low_cpu_pitch", &MachineConfig::lowCpuPitch, false)};
    return fields;
  }

  QByteArray windowGeometry;

  // The library's sort. Column widths, order and visibility are owned by
  // CommonUi::ColumnPersistence in its own per-machine file. -1 keeps the rows
  // as scanned.
  int sortColumn = -1;
  Qt::SortOrder sortOrder = Qt::AscendingOrder;
  bool hasStoredSort = false;

  QString lastPlayedFilePath;
  qint64 lastPlayedPositionMs = 0;
  int volume = 100;
  /// Repeat mode: 0 = off, 1 = one song, 2 = all songs.
  int repeatMode = 0;
  /// Whether shuffle mode was on when the app last closed.
  bool shuffleEnabled = false;
  /// The playlist whose view was open when the app last closed; empty means the
  /// library view was open.
  QString lastPlaylistName;
  /// Search query of the running session, restored on the next launch.
  QString searchQuery;
  /// A-B repeat markers of the running session, restored on the next launch.
  qint64 loopAMs = -1;
  qint64 loopBMs = -1;
  int audioBufferMs = 200;
  bool lowCpuPitch = false;
};
