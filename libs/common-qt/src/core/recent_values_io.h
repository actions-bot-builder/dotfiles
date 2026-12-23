#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>

namespace CommonUi::RecentValuesIo {

/// Snapshot of the JSON file behind RecentValues. `exists` is false when the
/// file is missing; `valid` is false when the file exists but cannot be read,
/// is malformed JSON, or has neither an array nor an object root.
struct StoredFile {
  bool exists = false;
  bool valid = true;
  bool arrayRoot = false;
  QJsonObject object;
  QJsonArray array;
};

StoredFile read(const QString &path);

struct UpdateResult {
  bool write = false;
  QJsonObject object;
};

/// Locks `path`, reads the current file, calls `mutate`, and atomically writes
/// its returned object when `write` is true. Malformed JSON and unexpected
/// roots are refused without overwriting them.
using Mutator = std::function<UpdateResult(const StoredFile &)>;
bool update(const QString &path, const Mutator &mutate);

} // namespace CommonUi::RecentValuesIo
