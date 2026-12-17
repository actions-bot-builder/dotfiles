#pragma once

#include <common-qt/recent_values.h>

#include <QString>
#include <QStringList>

/// Ordered list of the repositories open as tabs, persisted per machine under
/// the cache directory (~/.cache/gitgui/open_repositories.json).
///
/// The tab order is the list order: the first entry is the first tab. This is
/// separate from RepoHistory, which is the newest-first "recently opened" list
/// the picker shows and lives in the config directory.
class OpenRepositories {
public:
  static constexpr int kMaxEntries = 25;

  explicit OpenRepositories(QString storageFilePath = defaultStorageFilePath());

  /// Stored repositories in tab order; malformed or missing file reads empty.
  QStringList load() const;

  /// Replaces the stored list, normalized and deduplicated in the given order.
  bool save(const QStringList &repositories);

  QString storageFilePath() const { return m_values.storageFilePath(); }

  static QString defaultStorageFilePath();

private:
  CommonUi::RecentValues m_values;
};
