#pragma once

#include <QString>
#include <QStringList>
#include <common-qt/app_config.h>
#include <common-qt/json_store.h>
#include <tuple>

// Persisted MyMedia configuration with migrations.

class Config : public CommonUi::AppConfigBase<Config> {
public:
  static constexpr int kDataRevision = 1;

  // DATA CONTRACT: watchlistd reads the non-secret settings from config.json.
  // The API key fields remain mapped only so older files can be migrated to
  // dotfiles/.env; Config::toJson() never writes them back.
  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields = std::tuple{
        field("bookmarks_path", &Config::bookmarksPath, false),
        field("browser_command", &Config::browserCommand, false),
        field("bookmark_scan_folders", &Config::bookmarkScanFolders, false),
        field("available_tags", &Config::availableTags, false),
        field("ignored_bookmark_ids", &Config::ignoredBookmarkIds, false),
        field("untracked_ignored_folders", &Config::untrackedIgnoredFolders,
              false),
        field("ignored_anilist_shows", &Config::ignoredAnilistShows, false),
        field("disabled_series_graph_ids", &Config::disabledSeriesGraphIds, false),
        field("watchlist_api_url", &Config::watchlistApiUrl, false),
        field("watchlist_dir", &Config::watchlistDir, false),
        field("omdb_api_key", &Config::omdbApiKey, false),
        field("books_directory", &Config::booksDirectory, false),
        field("kindle_host", &Config::kindleHost, false),
        field("kindle_port", &Config::kindlePort, false),
        field("kindle_user", &Config::kindleUser, false),
        field("kindle_documents_dir", &Config::kindleDocumentsDir, false),
        field("watchlist_preload_count", &Config::watchlistPreloadCount, false),
        field("watchlist_postload_count", &Config::watchlistPostloadCount,
              false),
        field("watch_order_track_anime", &Config::watchOrderTrackAnime, false),
        field("watch_order_track_manga", &Config::watchOrderTrackManga, false),
        field("jackett_url", &Config::jackettUrl, false),
        field("jackett_api_key", &Config::jackettApiKey, false),
        field("rutor_url", &Config::rutorUrl, false)};
    return fields;
  }

  static Config defaults();
  static Config load();
  /// Writes the fields changed since load() against the current document.
  /// Returns false when the file could not be written or declares a newer
  /// data revision.
  bool save() const;
  void afterLoad();
  QJsonObject toJson() const;

  QString bookmarksPath;
  QString browserCommand;
  QStringList bookmarkScanFolders;
  QStringList availableTags;
  QStringList ignoredBookmarkIds;
  QStringList untrackedIgnoredFolders;
  QStringList ignoredAnilistShows;
  QStringList disabledSeriesGraphIds;

  QString watchlistApiUrl;
  QString watchlistDir;
  QString omdbApiKey;

  QString booksDirectory;

  QString kindleHost;
  int kindlePort = 2222;
  QString kindleUser;
  QString kindleDocumentsDir;

  int watchlistPreloadCount = 15;
  int watchlistPostloadCount = 20;

  QStringList watchOrderTrackAnime;
  QStringList watchOrderTrackManga;

  // Torrent search settings. The API key is migrated from config.json to the
  // private environment file; only the URL fields remain in config.json.
  QString jackettUrl;
  QString jackettApiKey;
  QString rutorUrl;

  QString resolvedBookmarksPath() const;
  QString resolvedWatchlistDir() const;
  QString resolvedWatchlistApiUrl() const;
  QString resolvedBooksDirectory() const;

  static QString defaultDataDir();
  static QString configFilePath();
  static QString defaultWatchlistDir();

private:
  mutable bool m_privateKeySnapshotLoaded = false;
  mutable QString m_loadedOmdbApiKey;
  mutable QString m_loadedJackettApiKey;
  mutable bool m_migrateOmdbApiKey = false;
  mutable QString m_legacyOmdbApiKey;
  mutable bool m_migrateJackettApiKey = false;
  mutable QString m_legacyJackettApiKey;
  mutable bool m_cleanupLegacyKeys = false;
};
