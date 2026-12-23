#include "common-qt/json_store.h"

#include <common-qt/file_lock.h>
#include <common-qt/prelude.h>

#include <cmath>
#include <limits>

namespace CommonUi {

namespace {

// Files are tiny, writes rare: one global lock suffices.
QMutex &storeMutex() {
  static QMutex mutex;
  return mutex;
}

QString xdgLocation(const char *environmentVariable,
                    QStandardPaths::StandardLocation fallback,
                    const QString &homeRelative) {
  const QString fromEnvironment = qEnvironmentVariable(environmentVariable);
  if (!fromEnvironment.isEmpty()) {
    return fromEnvironment;
  }
  const QString standard = QStandardPaths::writableLocation(fallback);
  if (!standard.isEmpty()) {
    return standard;
  }
  return QDir::homePath() + homeRelative;
}

template <typename Root>
Root readRootUnlocked(const QString &absolutePath, QString *error = nullptr) {
  if (error) {
    error->clear();
  }
  QFile file(absolutePath);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error) {
      *error = QStringLiteral("Cannot read %1: %2").arg(absolutePath, file.errorString());
    }
    return {};
  }
  const QByteArray bytes = file.readAll();
  if (file.error() != QFileDevice::NoError) {
    if (error) {
      *error = QStringLiteral("Cannot read %1: %2").arg(absolutePath, file.errorString());
    }
    return {};
  }
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
  if (parseError.error != QJsonParseError::NoError) {
    if (error) {
      *error = QStringLiteral("Invalid JSON in %1: %2")
                   .arg(absolutePath, parseError.errorString());
    }
    return {};
  }
  if constexpr (std::is_same_v<Root, QJsonObject>) {
    if (document.isObject()) {
      return document.object();
    }
    if (error) {
      *error = QStringLiteral("Expected a JSON object in %1").arg(absolutePath);
    }
  } else {
    if (document.isArray()) {
      return document.array();
    }
    if (error) {
      *error = QStringLiteral("Expected a JSON array in %1").arg(absolutePath);
    }
  }
  return {};
}

bool writeJsonUnlocked(const QString &absolutePath, const QJsonDocument &document,
                       QString *error = nullptr) {
  if (error) {
    error->clear();
  }
  if (document.isNull()) {
    if (error) {
      *error = QStringLiteral("Nothing to write to %1").arg(absolutePath);
    }
    return false;
  }
  const QFileInfo info(absolutePath);
  const QString parentDirectory = info.dir().absolutePath();
  if (!QDir().mkpath(parentDirectory)) {
    if (error) {
      *error = QStringLiteral("Cannot create %1").arg(parentDirectory);
    }
    return false;
  }

  QSaveFile file(absolutePath);
  if (!file.open(QIODevice::WriteOnly)) {
    if (error) {
      *error = file.errorString();
    }
    return false;
  }
  const QByteArray json = document.toJson(QJsonDocument::Indented);
  if (file.write(json) != json.size()) {
    if (error) {
      *error = file.errorString();
    }
    file.cancelWriting();
    return false;
  }
  if (!file.commit()) {
    if (error) {
      *error = file.errorString();
    }
    return false;
  }
  return true;
}

template <typename Root>
bool updateRoot(const QString &path, const std::function<bool(Root &)> &mutate) {
  QMutexLocker locker(&storeMutex());
  FileLock fileLock(path + QStringLiteral(".lock"));
  if (!fileLock.held()) {
    qWarning().noquote() << "JsonStore: cannot lock" << path;
    return false;
  }
  Root root;
  const QFileInfo file(path);
  if (file.exists() || file.isSymLink()) {
    QString error;
    root = readRootUnlocked<Root>(path, &error);
    if (!error.isEmpty()) {
      qWarning().noquote() << error;
      return false;
    }
  }
  if (!mutate(root)) {
    return false;
  }
  return writeJsonUnlocked(path, QJsonDocument(root));
}

}

QString JsonStore::configDir(const QString &appName) {
  return xdgLocation("XDG_CONFIG_HOME", QStandardPaths::GenericConfigLocation,
                     QStringLiteral("/.config")) +
         "/" + appName;
}

QString JsonStore::dataDir(const QString &appName) {
  return xdgLocation("XDG_DATA_HOME", QStandardPaths::GenericDataLocation,
                     QStringLiteral("/.local/share")) +
         "/" + appName;
}

QString JsonStore::configPath(const QString &appName, const QString &fileName) {
  return configDir(appName) + "/" + fileName;
}

QString JsonStore::cacheDir(const QString &appName) {
  return xdgLocation("XDG_CACHE_HOME", QStandardPaths::GenericCacheLocation,
                     QStringLiteral("/.cache")) +
         "/" + appName;
}

QString JsonStore::dataPath(const QString &appName, const QString &fileName) {
  return dataDir(appName) + "/" + fileName;
}

QString JsonStore::cachePath(const QString &appName, const QString &fileName) {
  return cacheDir(appName) + "/" + fileName;
}

QString JsonStore::hostName() {
  QString raw = QSysInfo::machineHostName().trimmed();
  if (raw.isEmpty()) {
    raw = qEnvironmentVariable("HOSTNAME").trimmed();
  }
  if (raw.isEmpty()) {
    return QStringLiteral("unknown-host");
  }

  QString sanitized;
  sanitized.reserve(raw.size());
  for (const QChar character : raw) {
    const bool safe = character.isLetterOrNumber() || character == '-' ||
                      character == '_' || character == '.';
    sanitized.append(safe ? character : QLatin1Char('_'));
  }
  return sanitized;
}

QString JsonStore::hostConfigPath(const QString &appName,
                                  const QString &fileName) {
  const QString suffix = QFileInfo(fileName).suffix();
  const QString stem =
      suffix.isEmpty() ? fileName : QFileInfo(fileName).completeBaseName();
  const QString host = hostName();
  const QString hostScopedName =
      suffix.isEmpty() ? stem + "_" + host : stem + "_" + host + "." + suffix;
  return configDir(appName) + "/" + hostScopedName;
}

QJsonObject JsonStore::read(const QString &absolutePath) {
  QMutexLocker locker(&storeMutex());
  return readRootUnlocked<QJsonObject>(absolutePath);
}

QJsonObject JsonStore::readObject(const QString &absolutePath, QString *error) {
  QMutexLocker locker(&storeMutex());
  return readRootUnlocked<QJsonObject>(absolutePath, error);
}

bool JsonStore::write(const QString &absolutePath, const QJsonObject &object, QString *error) {
  QMutexLocker locker(&storeMutex());
  FileLock fileLock(absolutePath + QStringLiteral(".lock"));
  if (!fileLock.held()) {
    if (error) {
      *error = QStringLiteral("Cannot lock %1").arg(absolutePath);
    }
    return false;
  }
  return writeJsonUnlocked(absolutePath, QJsonDocument(object), error);
}

bool JsonStore::update(const QString &absolutePath,
                       const std::function<void(QJsonObject &)> &mutate) {
  return updateRoot<QJsonObject>(absolutePath, [&mutate](QJsonObject &root) {
    mutate(root);
    return true;
  });
}

bool JsonStore::updateIf(const QString &absolutePath,
                         const std::function<bool(QJsonObject &)> &mutate) {
  return updateRoot<QJsonObject>(absolutePath, mutate);
}

int JsonStore::dataRevision(const QJsonObject &object) {
  if (!object.contains(QLatin1String(kDataRevisionKey))) {
    return 0;
  }
  const QJsonValue value = object.value(QLatin1String(kDataRevisionKey));
  const double raw = value.toDouble(-1);
  if (!value.isDouble() || !std::isfinite(raw) || raw < 0 || raw != std::trunc(raw) ||
      raw >= std::numeric_limits<int>::max()) {
    return std::numeric_limits<int>::max();
  }
  return static_cast<int>(raw);
}

bool JsonStore::saveShared(const QString &absolutePath, const QJsonObject &mapped,
                           int revision) {
  QMutexLocker locker(&storeMutex());
  FileLock fileLock(absolutePath + QStringLiteral(".lock"));
  if (!fileLock.held()) {
    qWarning().noquote() << "JsonStore: cannot lock" << absolutePath;
    return false;
  }
  QJsonObject root;
  const QFileInfo file(absolutePath);
  if (file.exists() || file.isSymLink()) {
    QString error;
    root = readRootUnlocked<QJsonObject>(absolutePath, &error);
    if (!error.isEmpty()) {
      qWarning().noquote() << error;
      return false;
    }
  }

  // Revision 0 opts out: no stamp, and no guard against a stamped file.
  const int stored = dataRevision(root);
  if (revision > 0 && stored > revision) {
    qWarning().noquote() << "JsonStore: leaving" << absolutePath
                         << "untouched: it declares data revision" << stored
                         << "but this build writes" << revision;
    return false;
  }

  for (auto it = mapped.constBegin(); it != mapped.constEnd(); ++it) {
    root.insert(it.key(), it.value());
  }
  if (revision > 0) {
    root.insert(QLatin1String(kDataRevisionKey), revision);
  }
  return writeJsonUnlocked(absolutePath, QJsonDocument(root));
}

QStringList JsonStore::mergeListEdit(const QStringList &current, const QStringList &before,
                                     const QStringList &after) {
  QStringList next;
  for (const QString &entry : current) {
    if (!(before.contains(entry) && !after.contains(entry))) {
      next.append(entry);
    }
  }
  for (const QString &entry : after) {
    if (!before.contains(entry) && !next.contains(entry)) {
      next.append(entry);
    }
  }
  return next;
}

QJsonArray JsonStore::readArray(const QString &absolutePath) {
  QMutexLocker locker(&storeMutex());
  return readRootUnlocked<QJsonArray>(absolutePath);
}

bool JsonStore::writeArray(const QString &absolutePath, const QJsonArray &array) {
  QMutexLocker locker(&storeMutex());
  FileLock fileLock(absolutePath + QStringLiteral(".lock"));
  if (!fileLock.held()) {
    qWarning().noquote() << "JsonStore: cannot lock" << absolutePath;
    return false;
  }
  return writeJsonUnlocked(absolutePath, QJsonDocument(array));
}

bool JsonStore::updateArray(const QString &absolutePath,
                            const std::function<void(QJsonArray &)> &mutate) {
  return updateRoot<QJsonArray>(absolutePath, [&mutate](QJsonArray &root) {
    mutate(root);
    return true;
  });
}

bool JsonStore::updateArrayIf(const QString &absolutePath,
                              const std::function<bool(QJsonArray &)> &mutate) {
  return updateRoot<QJsonArray>(absolutePath, [&mutate](QJsonArray &root) {
    return mutate(root);
  });
}

}
