#pragma once

#include <QString>
#include <QStringList>

#include <functional>

namespace CommonUi {

/// Newest-first, capped list of values a user has entered, persisted as a JSON
/// array. Values are trimmed; empty entries are dropped. `remember()` moves an
/// existing value to the front instead of duplicating it.
class RecentValues {
public:
  struct Options {
    int maxEntries = 50;
    /// Case-sensitive for filesystem paths, insensitive for search queries.
    Qt::CaseSensitivity duplicateMatch = Qt::CaseInsensitive;
    /// Optional normalizer applied before deduplication and storage (a path's
    /// canonical spelling, for example). It is called synchronously and must
    /// not retain its QString argument. Values that normalize to empty are
    /// dropped.
    std::function<QString(const QString &)> normalizer;
  };

  explicit RecentValues(QString storageFilePath);
  RecentValues(QString storageFilePath, Options options);

  /// Stored values, newest first, truncated to `maxEntries`.
  QStringList load() const;

  /// Prepends `value`, removes the previous occurrence and writes the list.
  /// An empty value is ignored and returns false.
  bool remember(const QString &value);

  /// Replaces the stored list with `values`, normalized the same way load()
  /// normalizes a file.
  bool save(const QStringList &values) const;

  const QString &storageFilePath() const { return m_storageFilePath; }

private:
  QStringList normalize(const QStringList &values) const;

  QString m_storageFilePath;
  Options m_options;
};

} // namespace CommonUi
