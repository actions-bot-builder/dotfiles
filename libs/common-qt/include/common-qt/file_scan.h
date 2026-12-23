#pragma once

#include <QPair>
#include <QString>

#include <optional>

namespace CommonUi::FileScan {

/// Lines in a text file, or std::nullopt when it is larger than
/// `maxSizeBytes`, unreadable, or contains NUL bytes in its first block.
std::optional<quint64> countTextLines(const QString &path, quint64 sizeBytes,
                                      quint64 maxSizeBytes = 50ULL * 1024 * 1024);

/// Recursive byte and line total for a directory. Dot entries and the usual
/// build directories are skipped, and the walk stops after `maxDirectories`.
QPair<quint64, quint64> directoryTotals(const QString &dirPath, int maxDirectories = 1500);

}