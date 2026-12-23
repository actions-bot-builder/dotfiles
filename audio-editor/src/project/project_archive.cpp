#include "project_archive.h"

#include <common-qt/path_utils.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryFile>

#include <zip.h>

#include <algorithm>
#include <cstdio>
#include <memory>

namespace {

constexpr const char *kManifestName = "project.conf";
constexpr qint64 kMaxManifestBytes = 16 * 1024 * 1024;

void setError(QString *error, const QString &message) {
  if (error) {
    *error = message;
  }
}

QString openError(int code) {
  zip_error_t error;
  zip_error_init_with_code(&error, code);
  const QString message = QString::fromLocal8Bit(zip_error_strerror(&error));
  zip_error_fini(&error);
  return message;
}

QString archiveError(zip_t *archive) {
  return QString::fromLocal8Bit(zip_strerror(archive));
}

QString fileError(zip_file_t *file) {
  return QString::fromLocal8Bit(zip_file_strerror(file));
}

QString canonicalSource(const QString &path) {
  const QFileInfo info(CommonUi::PathUtils::cleanCanonical(path));
  const QString canonical = info.canonicalFilePath();
  return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}

QString sanitizeEntryBase(const QString &fileName) {
  QString name = QFileInfo(fileName).fileName();
  if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")) {
    name = QStringLiteral("audio");
  }
  static const QString forbidden = QStringLiteral("\\/:*?\"<>|");
  for (int i = 0; i < name.size(); ++i) {
    const QChar ch = name.at(i);
    if (ch.unicode() < 32 || forbidden.contains(ch)) {
      name[i] = QLatin1Char('_');
    }
  }
  return name;
}

QString nextEntryName(const QString &path, int *nextIndex, const QSet<QString> &used) {
  for (;;) {
    const QString name = QStringLiteral("audio/%1-%2")
                             .arg(*nextIndex, 4, 10, QLatin1Char('0'))
                             .arg(sanitizeEntryBase(path));
    ++*nextIndex;
    if (!used.contains(name)) {
      return name;
    }
  }
}

bool readArchiveEntry(zip_t *archive, const QString &name, qint64 maxBytes, QByteArray *out,
                      QString *error) {
  const zip_int64_t index = zip_name_locate(archive, name.toUtf8().constData(), 0);
  if (index < 0) {
    setError(error, QStringLiteral("archive is missing \"%1\"").arg(name));
    return false;
  }
  zip_stat_t stat;
  zip_stat_init(&stat);
  if (zip_stat_index(archive, index, 0, &stat) < 0) {
    setError(error, QStringLiteral("cannot inspect \"%1\": %2").arg(name, archiveError(archive)));
    return false;
  }
  if ((stat.valid & ZIP_STAT_SIZE) == 0 ||
      (maxBytes >= 0 && stat.size > static_cast<zip_uint64_t>(maxBytes))) {
    setError(error, QStringLiteral("\"%1\" is too large").arg(name));
    return false;
  }
  zip_file_t *file = zip_fopen_index(archive, index, 0);
  if (!file) {
    setError(error, QStringLiteral("cannot read \"%1\": %2").arg(name, archiveError(archive)));
    return false;
  }
  out->clear();
  char buffer[64 * 1024];
  for (;;) {
    const zip_int64_t count = zip_fread(file, buffer, sizeof(buffer));
    if (count < 0) {
      setError(error, QStringLiteral("cannot read \"%1\": %2").arg(name, fileError(file)));
      zip_fclose(file);
      return false;
    }
    if (count == 0) {
      break;
    }
    out->append(buffer, static_cast<int>(count));
  }
  if (zip_fclose(file) != 0) {
    setError(error, QStringLiteral("cannot finish reading \"%1\"").arg(name));
    return false;
  }
  return true;
}

bool extractEntry(zip_t *archive, const QString &entry, const QString &destination,
                  QString *error) {
  const zip_int64_t index = zip_name_locate(archive, entry.toUtf8().constData(), 0);
  if (index < 0) {
    setError(error, QStringLiteral("archive is missing \"%1\"").arg(entry));
    return false;
  }
  zip_stat_t stat;
  zip_stat_init(&stat);
  if (zip_stat_index(archive, index, 0, &stat) < 0) {
    setError(error, QStringLiteral("cannot inspect \"%1\": %2").arg(entry, archiveError(archive)));
    return false;
  }
  zip_file_t *file = zip_fopen_index(archive, index, 0);
  if (!file) {
    setError(error, QStringLiteral("cannot read \"%1\": %2").arg(entry, archiveError(archive)));
    return false;
  }
  QDir().mkpath(QFileInfo(destination).absolutePath());
  QSaveFile output(destination);
  if (!output.open(QIODevice::WriteOnly)) {
    setError(error, QStringLiteral("cannot write \"%1\": %2").arg(destination, output.errorString()));
    zip_fclose(file);
    return false;
  }
  char buffer[64 * 1024];
  for (;;) {
    const zip_int64_t count = zip_fread(file, buffer, sizeof(buffer));
    if (count < 0) {
      setError(error, QStringLiteral("cannot read \"%1\": %2").arg(entry, fileError(file)));
      zip_fclose(file);
      output.cancelWriting();
      return false;
    }
    if (count == 0) {
      break;
    }
    if (output.write(buffer, count) != count) {
      setError(error, QStringLiteral("cannot write \"%1\": %2").arg(destination, output.errorString()));
      zip_fclose(file);
      output.cancelWriting();
      return false;
    }
  }
  if (zip_fclose(file) != 0) {
    setError(error, QStringLiteral("cannot finish reading \"%1\"").arg(entry));
    output.cancelWriting();
    return false;
  }
  if (!output.commit()) {
    setError(error, QStringLiteral("cannot write \"%1\": %2").arg(destination, output.errorString()));
    return false;
  }
  if (stat.valid & ZIP_STAT_MTIME) {
    QFile extracted(destination);
    if (extracted.open(QIODevice::ReadWrite)) {
      extracted.setFileTime(QDateTime::fromSecsSinceEpoch(stat.mtime),
                            QFileDevice::FileModificationTime);
    }
  }
  return true;
}

bool addArchiveEntry(zip_t *archive, const QString &name, const QString &filePath,
                     const QByteArray *buffer, QString *error) {
  zip_source_t *source =
      buffer ? zip_source_buffer(archive, buffer->constData(), buffer->size(), 0)
             : zip_source_file(archive, filePath.toUtf8().constData(), 0, -1);
  if (!source) {
    setError(error, QStringLiteral("cannot add \"%1\": %2").arg(name, archiveError(archive)));
    return false;
  }
  const zip_int64_t index =
      zip_file_add(archive, name.toUtf8().constData(), source, ZIP_FL_ENC_UTF_8);
  if (index < 0) {
    zip_source_free(source);
    setError(error, QStringLiteral("cannot add \"%1\": %2").arg(name, archiveError(archive)));
    return false;
  }
  if (zip_set_file_compression(archive, index, ZIP_CM_STORE, 0) < 0) {
    setError(error, QStringLiteral("cannot store \"%1\": %2").arg(name, archiveError(archive)));
    return false;
  }
  if (!filePath.isEmpty()) {
    const QDateTime mtime = QFileInfo(filePath).lastModified();
    if (mtime.isValid()) {
      zip_file_set_mtime(archive, index, mtime.toSecsSinceEpoch(), 0);
    }
  }
  return true;
}

} // namespace

bool ProjectArchive::hasZipMagic(const QString &filePath) {
  QFile file(filePath);
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  const QByteArray magic = file.read(4);
  return magic.size() == 4 && magic.at(0) == 'P' && magic.at(1) == 'K' &&
         ((magic.at(2) == 3 && magic.at(3) == 4) ||
          (magic.at(2) == 5 && magic.at(3) == 6) ||
          (magic.at(2) == 7 && magic.at(3) == 8));
}

bool ProjectArchive::read(const QString &filePath, const QString &extractionDirectory,
                          ProjectData *out, QHash<QString, QString> *sourceEntries,
                          QString *error) {
  int openCode = 0;
  zip_t *archive = zip_open(filePath.toUtf8().constData(), ZIP_RDONLY, &openCode);
  if (!archive) {
    setError(error, QStringLiteral("cannot open .mue archive: %1").arg(openError(openCode)));
    return false;
  }

  QByteArray manifest;
  if (!readArchiveEntry(archive, QLatin1String(kManifestName), kMaxManifestBytes, &manifest,
                        error)) {
    zip_discard(archive);
    return false;
  }
  ProjectData data;
  if (!ProjectFile::readText(QString::fromUtf8(manifest), &data, error)) {
    zip_discard(archive);
    return false;
  }

  const QString archiveDir = QFileInfo(filePath).absolutePath();

  if (data.embeddedAudio) {
    QStringList entries = ProjectFile::sourcePaths(data.state);
    if (!data.primarySourcePath.isEmpty() && !entries.contains(data.primarySourcePath)) {
      data.primarySourcePath.clear();
    }
    if (!data.metadataSourcePath.isEmpty() && !entries.contains(data.metadataSourcePath)) {
      data.metadataSourcePath.clear();
    }

    QHash<QString, QString> extractedByEntry;
    for (const QString &entry : entries) {
      if (extractedByEntry.contains(entry)) {
        continue;
      }
      const QString destination = QDir(extractionDirectory).filePath(entry);
      if (!extractEntry(archive, entry, destination, error)) {
        zip_discard(archive);
        return false;
      }
      extractedByEntry.insert(entry, destination);
    }

    for (AudioClip &clip : data.state.clips) {
      const QString entry = clip.source ? clip.source->filePath : QString();
      const QString extracted = extractedByEntry.value(entry);
      if (extracted.isEmpty()) {
        setError(error, QStringLiteral("no extracted audio for \"%1\"").arg(entry));
        zip_discard(archive);
        return false;
      }
      auto placeholder = std::make_shared<AudioSource>();
      placeholder->filePath = extracted;
      placeholder->displayName = clip.source->displayName;
      clip.source = placeholder;
    }
    if (!data.primarySourcePath.isEmpty()) {
      data.primarySourcePath = extractedByEntry.value(data.primarySourcePath);
    }
    if (!data.metadataSourcePath.isEmpty()) {
      data.metadataSourcePath = extractedByEntry.value(data.metadataSourcePath);
    }

    if (zip_close(archive) != 0) {
      setError(error, QStringLiteral("cannot finish reading archive: %1").arg(archiveError(archive)));
      zip_discard(archive);
      return false;
    }
    if (sourceEntries) {
      sourceEntries->clear();
      for (auto it = extractedByEntry.constBegin(); it != extractedByEntry.constEnd(); ++it) {
        sourceEntries->insert(it.value(), it.key());
      }
    }
  } else {
    // Referenced project: manifest contains paths relative to the archive or absolute.
    // Resolve relative paths against the archive directory.
    for (AudioClip &clip : data.state.clips) {
      const QString path = clip.source ? clip.source->filePath : QString();
      if (path.isEmpty()) {
        setError(error, QStringLiteral("clip \"%1\" has no source file").arg(clip.name));
        zip_discard(archive);
        return false;
      }
      QString resolvedPath = path;
      if (!QDir::isAbsolutePath(path)) {
        resolvedPath = QDir(archiveDir).filePath(path);
        resolvedPath = QDir::cleanPath(resolvedPath);
      }
      const QFileInfo info(resolvedPath);
      if (!info.isFile()) {
        setError(error, QStringLiteral("referenced audio file not found: %1").arg(resolvedPath));
        zip_discard(archive);
        return false;
      }
      auto placeholder = std::make_shared<AudioSource>();
      placeholder->filePath = resolvedPath;
      placeholder->displayName = clip.source->displayName;
      clip.source = placeholder;
    }
    if (!data.primarySourcePath.isEmpty()) {
      QString resolvedPrimary = data.primarySourcePath;
      if (!QDir::isAbsolutePath(data.primarySourcePath)) {
        resolvedPrimary = QDir(archiveDir).filePath(data.primarySourcePath);
        resolvedPrimary = QDir::cleanPath(resolvedPrimary);
      }
      data.primarySourcePath = resolvedPrimary;
    }
    if (!data.metadataSourcePath.isEmpty()) {
      QString resolvedMetadata = data.metadataSourcePath;
      if (!QDir::isAbsolutePath(data.metadataSourcePath)) {
        resolvedMetadata = QDir(archiveDir).filePath(data.metadataSourcePath);
        resolvedMetadata = QDir::cleanPath(resolvedMetadata);
      }
      data.metadataSourcePath = resolvedMetadata;
    }

    if (zip_close(archive) != 0) {
      setError(error, QStringLiteral("cannot finish reading archive: %1").arg(archiveError(archive)));
      zip_discard(archive);
      return false;
    }
    if (sourceEntries) {
      sourceEntries->clear();
    }
  }

  if (out) {
    *out = std::move(data);
  }
  return true;
}

bool ProjectArchive::write(const QString &filePath, const ProjectData &data,
                           const QHash<QString, QString> &preferredEntries,
                           QHash<QString, QString> *writtenEntries, QString *error) {
  struct Source {
    QString rawPath;
    QString canonicalPath;
    QString entry;
  };

  QList<Source> sources;
  QHash<QString, int> sourceIndex;
  for (const AudioClip &clip : data.state.clips) {
    const QString rawPath = clip.source ? clip.source->filePath : QString();
    if (rawPath.trimmed().isEmpty()) {
      setError(error, QStringLiteral("clip \"%1\" has no source file").arg(clip.name));
      return false;
    }
    const QString canonical = canonicalSource(rawPath);
    const QFileInfo info(canonical);
    if (!info.isFile()) {
      setError(error, QStringLiteral("missing audio file \"%1\"").arg(rawPath));
      return false;
    }
    if (!sourceIndex.contains(canonical)) {
      sourceIndex.insert(canonical, sources.size());
      sources.append(Source{rawPath, canonical, QString()});
    }
  }

  QSet<QString> usedEntries;
  int nextIndex = 1;
  for (Source &source : sources) {
    QString entry = preferredEntries.value(source.canonicalPath);
    if (entry.isEmpty()) {
      entry = preferredEntries.value(source.rawPath);
    }
    if (!ProjectFile::isSafeEmbeddedSourcePath(entry) || usedEntries.contains(entry)) {
      entry = nextEntryName(source.rawPath, &nextIndex, usedEntries);
    }
    source.entry = entry;
    usedEntries.insert(entry);
  }

  QHash<QString, QString> overrides;
  for (const AudioClip &clip : data.state.clips) {
    const QString rawPath = clip.source ? clip.source->filePath : QString();
    const int index = sourceIndex.value(canonicalSource(rawPath), -1);
    if (index < 0) {
      setError(error, QStringLiteral("clip \"%1\" has no embedded source").arg(clip.name));
      return false;
    }
    overrides.insert(rawPath, sources.at(index).entry);
  }

  ProjectData manifest = data;
  manifest.embeddedAudio = true;
  manifest.primarySourcePath.clear();
  manifest.metadataSourcePath.clear();
  if (!data.primarySourcePath.isEmpty()) {
    const int index = sourceIndex.value(canonicalSource(data.primarySourcePath), -1);
    if (index >= 0) {
      manifest.primarySourcePath = sources.at(index).entry;
    }
  }
  if (!data.metadataSourcePath.isEmpty()) {
    const int index = sourceIndex.value(canonicalSource(data.metadataSourcePath), -1);
    if (index >= 0) {
      manifest.metadataSourcePath = sources.at(index).entry;
    }
  }

  const QString manifestText =
      ProjectFile::serialize(manifest, ProjectWriteOptions{overrides});
  QByteArray manifestBytes = manifestText.toUtf8();

  const QFileInfo target(filePath);
  QDir targetDirectory(target.absolutePath());
  if (!targetDirectory.exists()) {
    setError(error, QStringLiteral("project folder does not exist: %1").arg(target.absolutePath()));
    return false;
  }

  QTemporaryFile temporary(
      targetDirectory.filePath(QStringLiteral(".%1.XXXXXX.tmp").arg(target.fileName())));
  temporary.setAutoRemove(false);
  if (!temporary.open()) {
    setError(error, QStringLiteral("cannot create a temporary archive: %1")
                        .arg(temporary.errorString()));
    return false;
  }
  const QString temporaryPath = temporary.fileName();
  temporary.close();

  int openCode = 0;
  zip_t *archive = zip_open(temporaryPath.toUtf8().constData(), ZIP_CREATE | ZIP_TRUNCATE,
                            &openCode);
  if (!archive) {
    QFile::remove(temporaryPath);
    setError(error, QStringLiteral("cannot create .mue archive: %1").arg(openError(openCode)));
    return false;
  }

  if (!addArchiveEntry(archive, QLatin1String(kManifestName), QString(), &manifestBytes, error)) {
    zip_discard(archive);
    QFile::remove(temporaryPath);
    return false;
  }
  for (const Source &source : sources) {
    if (!addArchiveEntry(archive, source.entry, source.canonicalPath, nullptr, error)) {
      zip_discard(archive);
      QFile::remove(temporaryPath);
      return false;
    }
  }

  if (zip_close(archive) != 0) {
    setError(error, QStringLiteral("cannot finish .mue archive: %1").arg(archiveError(archive)));
    zip_discard(archive);
    QFile::remove(temporaryPath);
    return false;
  }

  const QByteArray temporaryName = QFile::encodeName(temporaryPath);
  const QByteArray targetName = QFile::encodeName(target.absoluteFilePath());
  if (std::rename(temporaryName.constData(), targetName.constData()) != 0) {
    QFile::remove(temporaryPath);
    setError(error, QStringLiteral("cannot replace \"%1\"").arg(target.absoluteFilePath()));
    return false;
  }
  QFile::setPermissions(target.absoluteFilePath(),
                        QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                            QFileDevice::ReadGroup | QFileDevice::ReadOther);

  if (writtenEntries) {
    writtenEntries->clear();
    for (const Source &source : sources) {
      writtenEntries->insert(source.canonicalPath, source.entry);
    }
  }
  return true;
}

bool ProjectArchive::writeReferenced(const QString &filePath, const ProjectData &data,
                                     QString *error) {
  struct Source {
    QString rawPath;
    QString canonicalPath;
  };

  QList<Source> sources;
  QHash<QString, int> sourceIndex;
  for (const AudioClip &clip : data.state.clips) {
    const QString rawPath = clip.source ? clip.source->filePath : QString();
    if (rawPath.trimmed().isEmpty()) {
      setError(error, QStringLiteral("clip \"%1\" has no source file").arg(clip.name));
      return false;
    }
    const QString canonical = canonicalSource(rawPath);
    const QFileInfo info(canonical);
    if (!info.isFile()) {
      setError(error, QStringLiteral("missing audio file \"%1\"").arg(rawPath));
      return false;
    }
    if (!sourceIndex.contains(canonical)) {
      sourceIndex.insert(canonical, sources.size());
      sources.append(Source{rawPath, canonical});
    }
  }

  QHash<QString, QString> overrides;
  for (const AudioClip &clip : data.state.clips) {
    const QString rawPath = clip.source ? clip.source->filePath : QString();
    const int index = sourceIndex.value(canonicalSource(rawPath), -1);
    if (index < 0) {
      setError(error, QStringLiteral("clip \"%1\" has no embedded source").arg(clip.name));
      return false;
    }
    const Source &source = sources.at(index);
    QString storedPath = source.canonicalPath;
    const QFileInfo targetFileInfo(filePath);
    const QString targetDir = targetFileInfo.absolutePath();
    const QString relative = QDir(targetDir).relativeFilePath(storedPath);
    if (!relative.startsWith(QStringLiteral("..")) && !QDir::isAbsolutePath(relative)) {
      storedPath = relative;
    }
    overrides.insert(rawPath, storedPath);
  }

  ProjectData manifest = data;
  manifest.embeddedAudio = false;
  manifest.primarySourcePath.clear();
  manifest.metadataSourcePath.clear();
  if (!data.primarySourcePath.isEmpty()) {
    const int index = sourceIndex.value(canonicalSource(data.primarySourcePath), -1);
    if (index >= 0) {
      const Source &source = sources.at(index);
      QString storedPath = source.canonicalPath;
      const QFileInfo targetFileInfo(filePath);
      const QString targetDir = targetFileInfo.absolutePath();
      const QString relative = QDir(targetDir).relativeFilePath(storedPath);
      if (!relative.startsWith(QStringLiteral("..")) && !QDir::isAbsolutePath(relative)) {
        storedPath = relative;
      }
      manifest.primarySourcePath = storedPath;
    }
  }
  if (!data.metadataSourcePath.isEmpty()) {
    const int index = sourceIndex.value(canonicalSource(data.metadataSourcePath), -1);
    if (index >= 0) {
      const Source &source = sources.at(index);
      QString storedPath = source.canonicalPath;
      const QFileInfo targetFileInfo(filePath);
      const QString targetDir = targetFileInfo.absolutePath();
      const QString relative = QDir(targetDir).relativeFilePath(storedPath);
      if (!relative.startsWith(QStringLiteral("..")) && !QDir::isAbsolutePath(relative)) {
        storedPath = relative;
      }
      manifest.metadataSourcePath = storedPath;
    }
  }

  const QString manifestText =
      ProjectFile::serialize(manifest, ProjectWriteOptions{overrides});
  QByteArray manifestBytes = manifestText.toUtf8();

  const QFileInfo target(filePath);
  QDir targetDirectory(target.absolutePath());
  if (!targetDirectory.exists()) {
    setError(error, QStringLiteral("project folder does not exist: %1").arg(target.absolutePath()));
    return false;
  }

  QTemporaryFile temporary(
      targetDirectory.filePath(QStringLiteral(".%1.XXXXXX.tmp").arg(target.fileName())));
  temporary.setAutoRemove(false);
  if (!temporary.open()) {
    setError(error, QStringLiteral("cannot create a temporary archive: %1")
                        .arg(temporary.errorString()));
    return false;
  }
  const QString temporaryPath = temporary.fileName();
  temporary.close();

  int openCode = 0;
  zip_t *archive = zip_open(temporaryPath.toUtf8().constData(), ZIP_CREATE | ZIP_TRUNCATE,
                            &openCode);
  if (!archive) {
    QFile::remove(temporaryPath);
    setError(error, QStringLiteral("cannot create .mue archive: %1").arg(openError(openCode)));
    return false;
  }

  if (!addArchiveEntry(archive, QLatin1String(kManifestName), QString(), &manifestBytes, error)) {
    zip_discard(archive);
    QFile::remove(temporaryPath);
    return false;
  }

  if (zip_close(archive) != 0) {
    setError(error, QStringLiteral("cannot finish .mue archive: %1").arg(archiveError(archive)));
    zip_discard(archive);
    QFile::remove(temporaryPath);
    return false;
  }

  const QByteArray temporaryName = QFile::encodeName(temporaryPath);
  const QByteArray targetName = QFile::encodeName(target.absoluteFilePath());
  if (std::rename(temporaryName.constData(), targetName.constData()) != 0) {
    QFile::remove(temporaryPath);
    setError(error, QStringLiteral("cannot replace \"%1\"").arg(target.absoluteFilePath()));
    return false;
  }
  QFile::setPermissions(target.absoluteFilePath(),
                        QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                            QFileDevice::ReadGroup | QFileDevice::ReadOther);

  return true;
}
