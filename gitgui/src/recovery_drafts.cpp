#include "recovery_drafts.h"

#include <common-qt/text_file_codec.h>

#include <common-qt/prelude.h>

namespace {

/// Absolute path of `filePath`, the form the draft is keyed and stored under.
QString normalizedPath(const QString &filePath) {
  return QFileInfo(filePath).absoluteFilePath();
}

} // namespace

QString RecoveryDrafts::directory() {
  QString dataHome = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  if (dataHome.isEmpty()) {
    dataHome = QDir::homePath() + QStringLiteral("/.local/share");
  }
  return QDir(dataHome).filePath(QStringLiteral("gitgui/recovery"));
}

QString RecoveryDrafts::keyFor(const QString &filePath) {
  const QByteArray hash =
      QCryptographicHash::hash(normalizedPath(filePath).toUtf8(), QCryptographicHash::Sha1)
          .toHex();
  return QString::fromLatin1(hash);
}

QString RecoveryDrafts::textPath(const QString &filePath) {
  return QDir(directory()).filePath(keyFor(filePath) + QStringLiteral(".txt"));
}

QString RecoveryDrafts::metaPath(const QString &filePath) {
  return QDir(directory()).filePath(keyFor(filePath) + QStringLiteral(".json"));
}

bool RecoveryDrafts::read(const QString &filePath, Draft *draft) {
  if (filePath.isEmpty() || !draft) {
    return false;
  }

  QFile meta(metaPath(filePath));
  if (!meta.open(QIODevice::ReadOnly)) {
    return false;
  }
  const QJsonObject object = QJsonDocument::fromJson(meta.readAll()).object();
  if (object.value(QStringLiteral("path")).toString() != normalizedPath(filePath)) {
    return false;
  }

  QFile textFile(textPath(filePath));
  if (!textFile.open(QIODevice::ReadOnly)) {
    return false;
  }
  const QString text = QString::fromUtf8(textFile.readAll());

  QFile onDisk(normalizedPath(filePath));
  if (onDisk.open(QIODevice::ReadOnly)) {
    const QByteArray diskBytes = onDisk.readAll();
    // A draft that matches the file has nothing left to recover; report it as
    // absent so the caller does not prompt for it. The comparison goes through
    // the codec, so a CRLF file is not "different" just for its line endings.
    CommonUi::TextFileCodec codec;
    if (CommonUi::TextFileCodec::decode(diskBytes, &codec) && codec.text() == text) {
      return false;
    }
    // Was the file edited on disk after the buffer was loaded? Then recovering
    // the draft also puts older file content back over that edit, which the
    // prompt has to say rather than silently discarding it.
    const QString base = object.value(QStringLiteral("base")).toString();
    draft->diskChanged =
        !base.isEmpty() &&
        base != QString::fromLatin1(QCryptographicHash::hash(diskBytes, QCryptographicHash::Sha1)
                                        .toHex());
  }

  draft->text = text;
  const qint64 savedAtMs = object.value(QStringLiteral("savedAt")).toInteger();
  draft->savedAt = savedAtMs > 0
                       ? QDateTime::fromMSecsSinceEpoch(savedAtMs).toString(
                             QStringLiteral("yyyy-MM-dd HH:mm"))
                       : QStringLiteral("an earlier session");
  return true;
}

bool RecoveryDrafts::write(const QString &filePath, const QString &text, const QByteArray &baseBytes,
                           QString *errorMessage) {
  if (filePath.isEmpty()) {
    return false;
  }

  const QString directoryPath = directory();
  if (!QDir().mkpath(directoryPath)) {
    if (errorMessage) {
      *errorMessage = QStringLiteral("could not create %1").arg(directoryPath);
    }
    return false;
  }

  // The text goes first: a metadata file then always describes a complete
  // draft, never a half-written one.
  QSaveFile textFile(textPath(filePath));
  if (!textFile.open(QIODevice::WriteOnly) || textFile.write(text.toUtf8()) < 0 ||
      !textFile.commit()) {
    if (errorMessage) {
      *errorMessage = textFile.errorString().isEmpty() ? QStringLiteral("the write failed")
                                                       : textFile.errorString();
    }
    return false;
  }

  QJsonObject object;
  object.insert(QStringLiteral("path"), normalizedPath(filePath));
  object.insert(QStringLiteral("savedAt"), QDateTime::currentMSecsSinceEpoch());
  object.insert(QStringLiteral("base"),
                QString::fromLatin1(
                    QCryptographicHash::hash(baseBytes, QCryptographicHash::Sha1).toHex()));

  QSaveFile metaFile(metaPath(filePath));
  if (!metaFile.open(QIODevice::WriteOnly) ||
      metaFile.write(QJsonDocument(object).toJson(QJsonDocument::Compact)) < 0 ||
      !metaFile.commit()) {
    if (errorMessage) {
      *errorMessage = metaFile.errorString().isEmpty() ? QStringLiteral("the write failed")
                                                       : metaFile.errorString();
    }
    return false;
  }

  prune();
  return true;
}

void RecoveryDrafts::discard(const QString &filePath) {
  if (filePath.isEmpty()) {
    return;
  }
  QFile::remove(textPath(filePath));
  QFile::remove(metaPath(filePath));
}

void RecoveryDrafts::prune(int keepDays) {
  const QDir dir(directory());
  const QDateTime cutoff = QDateTime::currentDateTime().addDays(-qMax(1, keepDays));
  const QStringList metas = dir.entryList({QStringLiteral("*.json")}, QDir::Files);
  for (const QString &name : metas) {
    const QFileInfo info(dir.filePath(name));
    if (info.lastModified() >= cutoff) {
      continue;
    }
    const QString base = name.left(name.size() - 5);
    QFile::remove(dir.filePath(base + QStringLiteral(".json")));
    QFile::remove(dir.filePath(base + QStringLiteral(".txt")));
  }
}
