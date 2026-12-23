#pragma once

#include <common-qt/recent_values.h>

#include <QString>
#include <QStringList>

/// Newest-first list of repositories opened by gitgui, persisted per machine.
class RepoHistory {
public:
  static constexpr int kMaxEntries = 25;

  explicit RepoHistory(QString storageFilePath = defaultStorageFilePath());

  QStringList load() const;
  bool add(const QString &repositoryPath);
  QString storageFilePath() const { return m_values.storageFilePath(); }

  static QString defaultStorageFilePath();

private:
  CommonUi::RecentValues m_values;
};
