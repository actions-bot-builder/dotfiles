#pragma once

#include <QByteArray>
#include <QList>
#include <QStringList>

// File actions such as moving search results to trash.

namespace SearchFileActions {

struct TrashResult {
  QList<QByteArray> trashed;
  QStringList failures;
};

/// Moves each raw POSIX path to the XDG trash through `gio trash`, preserving
/// bytes that cannot round-trip through QString. Each path is handled
/// independently so one refusal does not hide the others.
TrashResult moveToTrash(const QList<QByteArray> &paths);

} // namespace SearchFileActions
