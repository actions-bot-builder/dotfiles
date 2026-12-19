#include "config.h"
#include <common-qt/audio_engine.h>
using CommonUi::PlaybackOptions;

#include <common-qt/core.h>
#include <common-qt/image_utils.h>

#include <common-qt/prelude.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QSaveFile>
#include <QStandardPaths>

static QString sharedConfigPath() {
  return CommonUi::JsonStore::configPath(QStringLiteral("musicplayer"),
                                         QStringLiteral("config.json"));
}

PlayerConfig PlayerConfig::defaults() {
  PlayerConfig cfg;

  // Playlists are stored by this app, not in Quod Libet's directory: external
  // M3U8/XSPF files are import sources only, never rewritten in place.
  cfg.playlistsDirectory = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
                           "/musicplayer/playlists";
  cfg.musicFolders = {QDir::homePath() + "/Music"};
  cfg.playlistExportDirectory = QDir::homePath() + "/Music/Playlists";
  return cfg;
}

PlayerConfig PlayerConfig::load() {
  const QString path = sharedConfigPath();
  const bool existed = QFileInfo::exists(path);
  PlayerConfig cfg = loadFrom(path);
  if (!existed) {
    cfg.save();
  }
  return cfg;
}

void PlayerConfig::save() const {
  saveTo(sharedConfigPath());
}

QString autostartDesktopPath() {
  return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
         QStringLiteral("/autostart/musicplayer.desktop");
}

bool setAutostartEnabled(bool enabled, QString *error) {
  const QString path = autostartDesktopPath();
  if (!enabled) {
    if (!QFileInfo::exists(path) || QFile::remove(path)) {
      return true;
    }
    if (error) {
      *error = QStringLiteral("Could not remove %1").arg(path);
    }
    return false;
  }

  if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
    if (error) {
      *error = QStringLiteral("Could not create the autostart directory for %1").arg(path);
    }
    return false;
  }

  QString executable =
      QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
      QStringLiteral("/commonui-apps-launcher/wrappers/musicplayer-musicplayer");
  if (!QFileInfo(executable).isExecutable()) {
    executable = QStandardPaths::findExecutable(QStringLiteral("musicplayer"));
  }
  if (executable.isEmpty()) {
    executable = QCoreApplication::applicationFilePath();
  }
  executable.replace(QLatin1Char('"'), QStringLiteral("\\\""));
  const QString entry =
      QStringLiteral("[Desktop Entry]\n"
                     "Type=Application\n"
                     "Name=Music Player (background)\n"
                     "Comment=Starts the Music Player backend for the Plasma widgets\n"
                     // The widgets need a live D-Bus backend, not the library
                     // window: start the same player minimized so the session
                     // gets both from one process.
                     "Exec=\"%1\" --minimized\n"
                     "Icon=musicplayer\n"
                     "Terminal=false\n"
                     "NoDisplay=true\n"
                     "X-GNOME-Autostart-enabled=true\n")
          .arg(executable);

  const QByteArray bytes = entry.toUtf8();
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
    if (error) {
      *error = QStringLiteral("Could not write %1").arg(path);
    }
    return false;
  }
  return true;
}

QStringList spotifyArtistNames(const QString &artistField) {
  static const QRegularExpression separators(QStringLiteral("[，;]"));
  QStringList names;
  QSet<QString> seen;
  for (const QString &part : artistField.split(separators, Qt::SkipEmptyParts)) {
    const QString name = part.trimmed();
    const QString key = spotifyArtistKey(name);
    if (!key.isEmpty() && !seen.contains(key)) {
      seen.insert(key);
      names.append(name);
    }
  }
  return names;
}

QString spotifyArtistKey(const QString &artistName) {
  return artistName.trimmed().toCaseFolded();
}

QString spotifyArtistImageCacheKey(const QString &imageUrl) {
  const QByteArray digest = QCryptographicHash::hash(imageUrl.trimmed().toUtf8(),
                                                     QCryptographicHash::Sha256)
                                .toHex();
  return QStringLiteral("spotify-artist-") + QString::fromLatin1(digest);
}

QString spotifyArtistImagesDir() {
  // Synced, not cached: high-resolution previews must survive a cache clean
  // and be there offline on every machine.
  return CommonUi::JsonStore::configDir(QStringLiteral("mymedia")) +
         QStringLiteral("/spotify-artist-images");
}

QString spotifyArtistThumbnailsDir() {
  return spotifyArtistImagesDir() + QStringLiteral("/thumbnails");
}

QImage artistAvatarThumbnail(const QImage &image) {
  if (image.isNull()) {
    return {};
  }
  // centerCropSquare only selects pixels; scale that square to the stored size.
  const QImage square = CommonUi::ImageUtils::centerCropSquare(
      image, qMin(image.width(), image.height()));
  return square.scaled(kSpotifyArtistAvatarPx, kSpotifyArtistAvatarPx,
                       Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QString legacySpotifyArtistImagesDir() {
  return CommonUi::JsonStore::cacheDir(QStringLiteral("musicplayer")) +
         QStringLiteral("/spotify-artist-images");
}

namespace {

bool isStoredAvatarSize(const QString &path) {
  return QImageReader(path).size().width() <= kSpotifyArtistAvatarPx;
}

/// Rewrites a padded canvas left by a build before the size change.
bool shrinkStoredAvatar(const QString &path) {
  const QImage full = CommonUi::ImageUtils::readScaledToFit(
      path, QSize(kSpotifyArtistAvatarPx, kSpotifyArtistAvatarPx));
  const QImage square = CommonUi::ImageUtils::centerCropSquare(full, kSpotifyArtistAvatarPx);
  return !square.isNull() && square.save(path, "JPG", 85);
}

} // namespace

int migrateSpotifyArtistImages() {
  const QDir from{legacySpotifyArtistImagesDir()};
  const QString to = spotifyArtistThumbnailsDir();
  if (!QDir().mkpath(to)) {
    return 0;
  }

  const QDir toDir{to};
  int rewritten = 0;
  const auto fileFilter = QStringList{QStringLiteral("*.jpg"), QStringLiteral("*.jpeg")};

  // Rebuild missing small copies from the synced full-size images first. This
  // also repairs a deleted thumbnails directory without another download.
  const QDir imageDir{spotifyArtistImagesDir()};
  const QSize avatarSize(kSpotifyArtistAvatarPx, kSpotifyArtistAvatarPx);
  for (const QString &file : imageDir.entryList(fileFilter, QDir::Files)) {
    const QString target = toDir.filePath(file);
    if (QFileInfo::exists(target) && QImageReader(target).size() == avatarSize) {
      continue;
    }
    const QImage avatar = artistAvatarThumbnail(QImage(imageDir.filePath(file)));
    if (!avatar.isNull() && avatar.save(target, "JPG", 85)) {
      ++rewritten;
    }
  }

  if (from.exists() && from.absolutePath() != to) {
    for (const QString &file : from.entryList(fileFilter, QDir::Files)) {
      const QString source = from.filePath(file);
      const QString target = toDir.filePath(file);
      if (QFileInfo::exists(target)) {
        continue;
      }
      // An oversized cache file is no better than the padded copy it replaces.
      if (!isStoredAvatarSize(source)) {
        continue;
      }
      // The cache copy stays: a binary from before this move still reads it.
      if (QFile::copy(source, target) || (QFile::remove(target) && QFile::copy(source, target))) {
        ++rewritten;
      }
    }
  }

  // Avatars the cache never had: keep the picture, drop the padding.
  for (const QString &file : toDir.entryList(fileFilter, QDir::Files)) {
    const QString stored = toDir.filePath(file);
    if (!isStoredAvatarSize(stored) && shrinkStoredAvatar(stored)) {
      ++rewritten;
    }
  }
  return rewritten;
}

QStringList artistAvatarResizeArgs() {
  return artistImageResizeArgs(kSpotifyArtistAvatarPx);
}

QStringList artistImageResizeArgs(int sidePx) {
  if (sidePx <= 0) {
    return {};
  }
  const QString side = QStringLiteral("%1x%1").arg(sidePx);
  return {QStringLiteral("-strip"),   QStringLiteral("-thumbnail"),
          side + QStringLiteral("^"), QStringLiteral("-gravity"),
          QStringLiteral("center"),   QStringLiteral("-extent"),
          side,                       QStringLiteral("-quality"),
          QStringLiteral("85")};
}

QString ArtistLinksConfig::path() {
  return CommonUi::JsonStore::hostConfigPath(QStringLiteral("musicplayer"),
                                             QStringLiteral("artist_links.json"));
}

ArtistLinksConfig ArtistLinksConfig::load() {
  ArtistLinksConfig links = loadFrom(path());
  if (QFileInfo::exists(path())) {
    return links;
  }

  const QString legacyPath =
      CommonUi::JsonStore::configPath(QStringLiteral("musicplayer"),
                                      QStringLiteral("config.json"));
  QJsonObject legacy = CommonUi::JsonStore::read(legacyPath);
  CommonUi::JsonMapping::readInto(legacy, links, jsonFields());
  if (links.urls.isEmpty() && links.images.isEmpty()) {
    return links;
  }
  // Keep the old copy until the new file is on disk; a failed write here must
  // not lose the mapping.
  if (!links.save()) {
    return links;
  }
  CommonUi::JsonStore::updateIf(legacyPath, [](QJsonObject &object) {
    if (CommonUi::JsonStore::dataRevision(object) > PlayerConfig::kDataRevision) {
      return false;
    }
    object.remove(QStringLiteral("spotify_artist_urls"));
    object.remove(QStringLiteral("spotify_artist_images"));
    return true;
  });
  return links;
}

bool ArtistLinksConfig::save() const { return saveTo(path()); }

QString MachineConfig::hostConfigPath() {
  const QString host = CommonUi::JsonStore::hostName();
  return CommonUi::JsonStore::configDir(QStringLiteral("musicplayer")) + "/" + host +
         "_config.json";
}

MachineConfig MachineConfig::load() {
  MachineConfig mc;
  const QJsonObject root = CommonUi::JsonStore::read(hostConfigPath());
  if (root.isEmpty()) {
    return mc;
  }

  CommonUi::JsonMapping::readInto(root, mc, jsonFields());
  mc.audioBufferMs = qBound(PlaybackOptions::kMinBufferMs, mc.audioBufferMs,
                            PlaybackOptions::kMaxBufferMs);
  mc.hasStoredSort = root.contains(QStringLiteral("sort_column"));
  mc.sortOrder = mc.sortOrder == Qt::DescendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
  return mc;
}

void MachineConfig::save() const {
  saveTo(hostConfigPath());
}
