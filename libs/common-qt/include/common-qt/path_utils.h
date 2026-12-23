#pragma once

#include <QString>

namespace CommonUi::PathUtils {

/// Expands a leading/bare `~` to home; nothing else is touched, so `$VAR`
/// survives while path completion is still being typed.
QString expandHome(const QString &path);

/// Trims, decodes `file://`, expands `~`; leaves `$` literal — for paths from
/// logs or playlists, where `$` is part of the name, not a variable reference.
QString expandUserPath(const QString &rawPath);

/// Full user-input expansion: trims, decodes `file://`, expands `~`, `$VAR`,
/// `${VAR}`, canonicalizes when the path exists. Unresolvable input is only
/// cleaned, never rejected.
QString expand(const QString &rawPath);

/// Collapses a path under `$HOME` back to `~/…` for display.
QString toDisplay(const QString &absolutePath);

/// `QDir::cleanPath` plus `canonicalFilePath()` when `path` exists, so callers
/// compare the same string the kernel would.
QString cleanCanonical(const QString &path);

/// Human-readable size with binary units ("512 B", "1.5 KB", "1.00 GB").
QString formatBytes(quint64 bytes);

}