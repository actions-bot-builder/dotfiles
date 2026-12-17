#pragma once

#include "project_file.h"

#include <QHash>
#include <QString>

/// .mue archive: a ZIP with project.conf and referenced audio/ entries.
/// Entries are stored uncompressed because speed matters more than size.
namespace ProjectArchive {

/// True when the file starts with the ZIP local-file signature.
bool hasZipMagic(const QString &filePath);

/// Extracts embedded audio below extractionDirectory and rewrites clip paths
/// to the extracted files. sourceEntries maps extracted paths to entry names.
bool read(const QString &filePath, const QString &extractionDirectory, ProjectData *out,
          QHash<QString, QString> *sourceEntries, QString *error = nullptr);

/// Rewrites the archive with only the sources referenced by current clips.
/// Builds a sibling temporary file and renames it into place on success.
bool write(const QString &filePath, const ProjectData &data,
           const QHash<QString, QString> &preferredEntries,
           QHash<QString, QString> *writtenEntries, QString *error = nullptr);

/// Writes a .mue archive with embed_audio=0, storing source paths in the
/// manifest instead of embedding audio files. The archive contains only
/// project.conf; callers must ensure source files exist at the written paths.
bool writeReferenced(const QString &filePath, const ProjectData &data,
                     QString *error = nullptr);

} // namespace ProjectArchive
