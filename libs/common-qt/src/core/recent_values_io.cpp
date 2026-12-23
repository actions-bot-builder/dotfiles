#include "recent_values_io.h"

#include <common-qt/file_lock.h>

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>

namespace CommonUi::RecentValuesIo {

namespace {

enum class ReadStatus { Missing, Invalid, Loaded };

struct ReadResult {
  ReadStatus status = ReadStatus::Missing;
  bool arrayRoot = false;
  QJsonObject object;
  QJsonArray array;
};

ReadResult readFile(const QString &path) {
  const QFileInfo info(path);
  if (!info.exists() && !info.isSymLink()) {
    return {};
  }
  ReadResult result;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    qWarning().noquote() << "RecentValues: cannot read" << path << file.errorString();
    result.status = ReadStatus::Invalid;
    return result;
  }
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
  if (parseError.error != QJsonParseError::NoError) {
    qWarning().noquote() << "RecentValues: leaving invalid JSON in" << path;
    result.status = ReadStatus::Invalid;
    return result;
  }
  if (document.isArray()) {
    result.status = ReadStatus::Loaded;
    result.arrayRoot = true;
    result.array = document.array();
    return result;
  }
  if (document.isObject()) {
    result.status = ReadStatus::Loaded;
    result.object = document.object();
    return result;
  }
  qWarning().noquote() << "RecentValues: leaving unexpected JSON root in" << path;
  result.status = ReadStatus::Invalid;
  return result;
}

bool writeFile(const QString &path, const QJsonObject &root) {
  const QFileInfo outputInfo(path);
  const QString parentDirectory = outputInfo.dir().absolutePath();
  if (!QDir().mkpath(parentDirectory)) {
    qWarning().noquote() << "RecentValues: cannot create" << parentDirectory;
    return false;
  }
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) {
    qWarning().noquote() << "RecentValues: cannot write" << path << file.errorString();
    return false;
  }
  const QByteArray json = QJsonDocument(root).toJson(QJsonDocument::Indented);
  if (file.write(json) != json.size()) {
    qWarning().noquote() << "RecentValues: cannot write" << path << file.errorString();
    file.cancelWriting();
    return false;
  }
  if (!file.commit()) {
    qWarning().noquote() << "RecentValues: cannot commit" << path << file.errorString();
    return false;
  }
  return true;
}

} // namespace

StoredFile read(const QString &path) {
  const ReadResult result = readFile(path);
  StoredFile stored;
  if (result.status == ReadStatus::Missing) {
    return stored;
  }
  stored.exists = true;
  stored.valid = result.status == ReadStatus::Loaded;
  stored.arrayRoot = result.arrayRoot;
  stored.object = result.object;
  stored.array = result.array;
  return stored;
}

bool update(const QString &path, const Mutator &mutate) {
  FileLock lock(path + QStringLiteral(".lock"));
  if (!lock.held()) {
    qWarning().noquote() << "RecentValues: cannot lock" << path;
    return false;
  }

  const ReadResult result = readFile(path);
  if (result.status == ReadStatus::Invalid) {
    return false;
  }
  StoredFile stored;
  if (result.status == ReadStatus::Loaded) {
    stored.exists = true;
    stored.arrayRoot = result.arrayRoot;
    stored.object = result.object;
    stored.array = result.array;
  }

  const UpdateResult updated = mutate(stored);
  if (!updated.write) {
    return false;
  }
  return writeFile(path, updated.object);
}

} // namespace CommonUi::RecentValuesIo
