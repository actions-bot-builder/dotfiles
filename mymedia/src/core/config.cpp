#include "core/config.h"
#include "core/models.h"
#include <common-qt/core.h>
#include <common-qt/prelude.h>

#include <QSaveFile>
#include <utility>

namespace {

constexpr auto kOmdbKeyName = "OMDB_API_KEY";
constexpr auto kJackettKeyName = "WATCHLISTD_JACKETT_API_KEY";

struct ParsedEnvValue {
  bool found = false;
  QString value;
};

QString privateRepoPath() {
  return qEnvironmentVariable("DOTFILES_PRIVATE_REPO").trimmed();
}

QString syncRepoPath() {
  return qEnvironmentVariable("DOTFILES_SYNC_REPO").trimmed();
}

QString normalizedPath(const QString &path) {
  const QFileInfo info(path);
  const QString canonical = info.canonicalFilePath();
  return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath()
                                             : canonical);
}

bool privateRepoIsSeparate(QString *error) {
  const QString privatePath = privateRepoPath();
  if (privatePath.isEmpty()) {
    if (error) {
      *error = QStringLiteral(
          "DOTFILES_PRIVATE_REPO is not configured in CommonUI Apps Installer");
    }
    return false;
  }
  if (!QFileInfo(privatePath).isAbsolute()) {
    if (error) {
      *error = QStringLiteral("DOTFILES_PRIVATE_REPO must be an absolute path");
    }
    return false;
  }
  const QString syncPath = syncRepoPath();
  if (syncPath.isEmpty() ||
      normalizedPath(privatePath) != normalizedPath(syncPath)) {
    return true;
  }
  if (error) {
    *error = QStringLiteral(
        "DOTFILES_PRIVATE_REPO must be separate from DOTFILES_SYNC_REPO");
  }
  return false;
}

bool envLineValue(const QString &line, const QString &name, QString *value) {
  QString content = line.trimmed();
  if (content.isEmpty() || content.startsWith(QLatin1Char('#'))) {
    return false;
  }
  if (content.startsWith(QStringLiteral("export "))) {
    content.remove(0, 7);
  }
  const qsizetype separator = content.indexOf(QLatin1Char('='));
  if (separator < 0 || content.left(separator).trimmed() != name) {
    return false;
  }

  QString parsed = content.mid(separator + 1).trimmed();
  if (parsed.size() >= 2 && ((parsed.startsWith(QLatin1Char('\"')) &&
                              parsed.endsWith(QLatin1Char('\"'))) ||
                             (parsed.startsWith(QLatin1Char('\'')) &&
                              parsed.endsWith(QLatin1Char('\''))))) {
    parsed = parsed.mid(1, parsed.size() - 2);
  }
  *value = std::move(parsed);
  return true;
}

bool readPrivateEnv(ParsedEnvValue *omdb, ParsedEnvValue *jackett,
                    QString *error) {
  if (privateRepoPath().isEmpty()) {
    return true;
  }
  if (!privateRepoIsSeparate(error)) {
    return false;
  }
  const QString envPath = privateRepoPath() + QStringLiteral("/.env");
  const QFileInfo info(envPath);
  if (info.isSymLink()) {
    if (error) {
      *error = QStringLiteral("private .env must not be a symlink");
    }
    return false;
  }
  if (!info.exists()) {
    return true;
  }

  QFile file(envPath);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    if (error) {
      *error = QStringLiteral("cannot read private .env: %1")
                   .arg(file.errorString());
    }
    return false;
  }
  const QStringList lines =
      QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
  for (const QString &line : lines) {
    QString value;
    if (envLineValue(line, QString::fromLatin1(kOmdbKeyName), &value)) {
      omdb->found = true;
      omdb->value = value;
    }
    if (envLineValue(line, QString::fromLatin1(kJackettKeyName), &value)) {
      jackett->found = true;
      jackett->value = value;
    }
  }
  return true;
}

bool writePrivateEnv(const QString &omdbValue, bool writeOmdb,
                     const QString &jackettValue, bool writeJackett,
                     QString *error) {
  if (omdbValue.contains(QLatin1Char('\n')) ||
      omdbValue.contains(QLatin1Char('\r')) ||
      omdbValue.contains(QChar::Null) ||
      jackettValue.contains(QLatin1Char('\n')) ||
      jackettValue.contains(QLatin1Char('\r')) ||
      jackettValue.contains(QChar::Null)) {
    if (error) {
      *error =
          QStringLiteral("private API keys cannot contain line breaks or NUL");
    }
    return false;
  }
  if (!privateRepoIsSeparate(error)) {
    return false;
  }

  const QString repoPath = privateRepoPath();
  const QString envPath = repoPath + QStringLiteral("/.env");
  const QFileInfo existingInfo(envPath);
  if (existingInfo.isSymLink()) {
    if (error) {
      *error = QStringLiteral("private .env must not be a symlink");
    }
    return false;
  }
  if (!existingInfo.exists() && omdbValue.isEmpty() && jackettValue.isEmpty()) {
    return true;
  }
  if (!QDir(repoPath).exists()) {
    if (error) {
      *error = QStringLiteral("DOTFILES_PRIVATE_REPO does not exist");
    }
    return false;
  }

  QByteArray original;
  if (existingInfo.exists()) {
    QFile input(envPath);
    if (!input.open(QIODevice::ReadOnly)) {
      if (error) {
        *error = QStringLiteral("cannot read private .env: %1")
                     .arg(input.errorString());
      }
      return false;
    }
    original = input.readAll();
    if (input.error() != QFileDevice::NoError) {
      if (error) {
        *error = QStringLiteral("cannot read private .env: %1")
                     .arg(input.errorString());
      }
      return false;
    }
  }

  const QStringList names{QString::fromLatin1(kOmdbKeyName),
                          QString::fromLatin1(kJackettKeyName)};
  const QStringList values{omdbValue, jackettValue};
  const bool writeValues[] = {writeOmdb, writeJackett};
  bool foundValues[] = {false, false};
  const QStringList lines =
      QString::fromUtf8(original).split(QLatin1Char('\n'));
  QStringList output;
  for (const QString &line : lines) {
    QString ignored;
    int matched = -1;
    for (int i = 0; i < names.size(); ++i) {
      if (envLineValue(line, names.at(i), &ignored)) {
        matched = i;
        break;
      }
    }
    if (matched < 0) {
      output.append(line);
      continue;
    }
    if (!writeValues[matched]) {
      output.append(line);
      continue;
    }
    if (foundValues[matched]) {
      continue;
    }
    foundValues[matched] = true;
    if (!values.at(matched).isEmpty()) {
      QString replacement =
          names.at(matched) + QLatin1Char('=') + values.at(matched);
      if (line.endsWith(QLatin1Char('\r'))) {
        replacement.append(QLatin1Char('\r'));
      }
      output.append(replacement);
    }
  }
  for (int i = 0; i < names.size(); ++i) {
    if (writeValues[i] && !values.at(i).isEmpty() && !foundValues[i]) {
      output.append(names.at(i) + QLatin1Char('=') + values.at(i));
    }
  }

  QByteArray contents = output.join(QLatin1Char('\n')).toUtf8();
  if (!contents.isEmpty() && !contents.endsWith('\n')) {
    contents.append('\n');
  }
  QSaveFile file(envPath);
  if (!file.open(QIODevice::WriteOnly)) {
    if (error) {
      *error = QStringLiteral("cannot write private .env: %1")
                   .arg(file.errorString());
    }
    return false;
  }
  if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
    if (error) {
      *error = QStringLiteral("cannot restrict private .env permissions");
    }
    file.cancelWriting();
    return false;
  }
  if (file.write(contents) != contents.size()) {
    if (error) {
      *error = QStringLiteral("cannot write private .env: %1")
                   .arg(file.errorString());
    }
    file.cancelWriting();
    return false;
  }
  if (!file.commit()) {
    if (error) {
      *error = QStringLiteral("cannot commit private .env: %1")
                   .arg(file.errorString());
    }
    return false;
  }
  return true;
}

} // namespace

static QString defaultBookmarksPath() {
  QString detected = CommonUi::ChromiumBookmarks::defaultBookmarksPath();
  if (!detected.isEmpty()) {
    return detected;
  }
  const QString configHome =
      qEnvironmentVariable("XDG_CONFIG_HOME", QDir::homePath() + "/.config");
  return configHome + "/google-chrome/Default/Bookmarks";
}

QString Config::defaultDataDir() {
  return CommonUi::JsonStore::configDir(QStringLiteral("mymedia"));
}

QString Config::configFilePath() { return defaultDataDir() + "/config.json"; }

QString Config::defaultWatchlistDir() {
  return defaultDataDir() + "/watchlist";
}

QString Config::resolvedBookmarksPath() const {
  QString configuredPath = CommonUi::PathUtils::expand(bookmarksPath);
  if (!configuredPath.isEmpty() && QFileInfo::exists(configuredPath)) {
    return configuredPath;
  }
  return defaultBookmarksPath();
}

QString Config::resolvedWatchlistDir() const {
  QString configured = CommonUi::PathUtils::expand(watchlistDir);
  if (!configured.isEmpty() && QFileInfo::exists(configured)) {
    return configured;
  }
  QString fallback = defaultWatchlistDir();
  if (QFileInfo::exists(fallback)) {
    return fallback;
  }
  return configured.isEmpty() ? fallback : configured;
}

QString Config::resolvedBooksDirectory() const {
  const QString configured = CommonUi::PathUtils::expand(booksDirectory);
  return configured.isEmpty()
             ? QDir::homePath() + QStringLiteral("/OneDrive/Books")
             : configured;
}

QString Config::resolvedWatchlistApiUrl() const {
  QString url = watchlistApiUrl.trimmed();
  if (url.isEmpty()) {
    url = qEnvironmentVariable("WATCHLIST_API_URL",
                               QStringLiteral("http://127.0.0.1:8787/api"));
  }
  while (url.endsWith('/')) {
    url.chop(1);
  }
  return url;
}

Config Config::defaults() {
  Config cfg;
  cfg.bookmarksPath = defaultBookmarksPath();
  cfg.bookmarkScanFolders = {"TODO_WATCH", "anime"};
  cfg.availableTags = {"ANIME"};
  cfg.watchlistApiUrl = qEnvironmentVariable(
      "WATCHLIST_API_URL", QStringLiteral("http://127.0.0.1:8787/api"));
  cfg.watchlistDir = defaultWatchlistDir();
  cfg.booksDirectory = qEnvironmentVariable(
      "MYMEDIA_BOOKS_DIR",
      QDir::homePath() + QStringLiteral("/OneDrive/Books"));
  cfg.kindleHost = QStringLiteral("kindle");
  cfg.kindlePort = 2222;
  cfg.kindleUser = QStringLiteral("root");
  cfg.kindleDocumentsDir = QStringLiteral("/mnt/us/documents");
  cfg.jackettUrl = QStringLiteral("http://127.0.0.1:9117");
  cfg.rutorUrl = QStringLiteral("https://rutor.info");
  return cfg;
}

void Config::afterLoad() {
  const Config fallback = defaults();
  bookmarksPath = bookmarksPath.trimmed().isEmpty() ? fallback.bookmarksPath
                                                    : bookmarksPath.trimmed();
  browserCommand = browserCommand.trimmed();
  auto cleanList = [](QStringList &values, bool deduplicate) {
    QStringList cleaned;
    for (QString value : values) {
      value = value.trimmed();
      if (value.isEmpty() || (deduplicate && cleaned.contains(value)))
        continue;
      cleaned.append(value);
    }
    values = std::move(cleaned);
  };
  cleanList(bookmarkScanFolders, true);
  cleanList(availableTags, false);
  availableTags = sortTagList(normalizeTags(availableTags));
  cleanList(ignoredBookmarkIds, true);
  cleanList(untrackedIgnoredFolders, true);
  cleanList(ignoredAnilistShows, true);
  cleanList(disabledSeriesGraphIds, true);
  watchlistApiUrl = watchlistApiUrl.trimmed();
  watchlistDir = watchlistDir.trimmed();
  omdbApiKey = omdbApiKey.trimmed();
  booksDirectory = booksDirectory.trimmed().isEmpty()
                       ? fallback.booksDirectory
                       : booksDirectory.trimmed();
  kindleHost = kindleHost.trimmed().isEmpty() ? fallback.kindleHost
                                              : kindleHost.trimmed();
  kindleUser = kindleUser.trimmed().isEmpty() ? fallback.kindleUser
                                              : kindleUser.trimmed();
  kindleDocumentsDir = kindleDocumentsDir.trimmed().isEmpty()
                           ? fallback.kindleDocumentsDir
                           : kindleDocumentsDir.trimmed();
  jackettUrl = jackettUrl.trimmed().isEmpty() ? fallback.jackettUrl
                                              : jackettUrl.trimmed();
  jackettApiKey = jackettApiKey.trimmed();
  rutorUrl =
      rutorUrl.trimmed().isEmpty() ? fallback.rutorUrl : rutorUrl.trimmed();
  if (kindlePort <= 0 || kindlePort > 65535)
    kindlePort = fallback.kindlePort;
  if (watchlistPreloadCount < 0)
    watchlistPreloadCount = fallback.watchlistPreloadCount;
  if (watchlistPostloadCount < 0)
    watchlistPostloadCount = fallback.watchlistPostloadCount;
}

QJsonObject Config::toJson() const {
  QJsonObject mapped = CommonUi::JsonMapping::toObject(*this, jsonFields());
  mapped.remove(QStringLiteral("omdb_api_key"));
  mapped.remove(QStringLiteral("jackett_api_key"));
  mapped.insert(QStringLiteral("available_tags"),
                QJsonArray::fromStringList(normalizeTags(availableTags)));
  return mapped;
}

Config Config::load() {
  const QString filePath = configFilePath();
  const bool existed = QFileInfo::exists(filePath);
  const QJsonObject stored = CommonUi::JsonStore::readObject(filePath);
  Config cfg = loadFrom(filePath);
  const QString legacyOmdbKey = cfg.omdbApiKey;
  const QString legacyJackettKey = cfg.jackettApiKey;
  ParsedEnvValue omdb;
  ParsedEnvValue jackett;
  QString envError;
  if (!readPrivateEnv(&omdb, &jackett, &envError)) {
    qWarning().noquote() << "Config: could not read private API keys:"
                         << envError;
  }
  if (qEnvironmentVariableIsSet(kOmdbKeyName)) {
    cfg.omdbApiKey = qEnvironmentVariable(kOmdbKeyName).trimmed();
  } else if (omdb.found) {
    cfg.omdbApiKey = omdb.value.trimmed();
  }
  if (qEnvironmentVariableIsSet(kJackettKeyName)) {
    cfg.jackettApiKey = qEnvironmentVariable(kJackettKeyName).trimmed();
  } else if (jackett.found) {
    cfg.jackettApiKey = jackett.value.trimmed();
  }

  const bool hasLegacySecrets =
      stored.contains(QStringLiteral("omdb_api_key")) ||
      stored.contains(QStringLiteral("jackett_api_key"));
  const bool hasRetiredAnnasArchiveSetting =
      stored.contains(QStringLiteral("annas_archive_mirror"));
  cfg.m_privateKeySnapshotLoaded = true;
  cfg.m_loadedOmdbApiKey = cfg.omdbApiKey.trimmed();
  cfg.m_loadedJackettApiKey = cfg.jackettApiKey.trimmed();
  cfg.m_cleanupLegacyKeys = hasLegacySecrets || hasRetiredAnnasArchiveSetting;
  if (!existed || cfg.m_cleanupLegacyKeys) {
    // Migrate old JSON values even if a process environment override takes
    // precedence for this run. save() writes these first, then removes them
    // from config.json so a failed private write leaves the old file intact.
    if ((!omdb.found || omdb.value.trimmed().isEmpty()) &&
        !legacyOmdbKey.isEmpty()) {
      cfg.m_migrateOmdbApiKey = true;
      cfg.m_legacyOmdbApiKey = legacyOmdbKey;
    }
    if ((!jackett.found || jackett.value.trimmed().isEmpty()) &&
        !legacyJackettKey.isEmpty()) {
      cfg.m_migrateJackettApiKey = true;
      cfg.m_legacyJackettApiKey = legacyJackettKey;
    }
    if (!cfg.save()) {
      qWarning().noquote() << "Config: could not persist configuration "
                              "migrations";
    }
  }
  return cfg;
}

bool Config::save() const {
  const QString configPath = configFilePath();
  CommonUi::FileLock lock(defaultDataDir() +
                          QStringLiteral("/.watchlist.lock"));
  if (!lock.held()) {
    return false;
  }
  const bool omdbChanged =
      m_privateKeySnapshotLoaded && omdbApiKey.trimmed() != m_loadedOmdbApiKey;
  const bool jackettChanged = m_privateKeySnapshotLoaded &&
                              jackettApiKey.trimmed() != m_loadedJackettApiKey;
  const bool writeOmdb =
      omdbChanged || m_migrateOmdbApiKey ||
      (!m_privateKeySnapshotLoaded && !omdbApiKey.trimmed().isEmpty());
  const bool writeJackett =
      jackettChanged || m_migrateJackettApiKey ||
      (!m_privateKeySnapshotLoaded && !jackettApiKey.trimmed().isEmpty());
  const QString omdbValue =
      omdbChanged ? omdbApiKey.trimmed() : m_legacyOmdbApiKey;
  const QString jackettValue =
      jackettChanged ? jackettApiKey.trimmed() : m_legacyJackettApiKey;
  QString error;
  if ((writeOmdb || writeJackett) &&
      !writePrivateEnv(omdbValue, writeOmdb, jackettValue, writeJackett,
                       &error)) {
    qWarning().noquote() << "Config: could not save private API keys:" << error;
    return false;
  }
  if (!saveTo(configPath)) {
    return false;
  }
  const bool removeLegacyKeys =
      m_cleanupLegacyKeys || m_migrateOmdbApiKey || m_migrateJackettApiKey;
  if (removeLegacyKeys &&
      !CommonUi::JsonStore::updateIf(configPath, [](QJsonObject &object) {
        object.remove(QStringLiteral("omdb_api_key"));
        object.remove(QStringLiteral("jackett_api_key"));
        object.remove(QStringLiteral("annas_archive_mirror"));
        return true;
      })) {
    return false;
  }
  m_privateKeySnapshotLoaded = true;
  m_loadedOmdbApiKey = omdbApiKey.trimmed();
  m_loadedJackettApiKey = jackettApiKey.trimmed();
  m_migrateOmdbApiKey = false;
  m_legacyOmdbApiKey.clear();
  m_migrateJackettApiKey = false;
  m_legacyJackettApiKey.clear();
  m_cleanupLegacyKeys = false;
  return true;
}
