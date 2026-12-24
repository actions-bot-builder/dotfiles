#pragma once

#include "media/history/historyentry.h"
#include <common-qt/multi_token_filter_proxy_model.h>
#include <QStringList>

// Watch-history table model and roles.

class HistoryModel : public CommonUi::MultiTokenFilterProxyModel {
  Q_OBJECT
public:
  enum Roles {
    PathRole = Qt::UserRole + 1,
    FileNameRole,
    DirectoryRole,
    ExistsRole,
    IsIncompleteRole,
    IsTorrentRole
  };

  explicit HistoryModel(QObject *parent = nullptr);

  void setEntries(QList<HistoryEntry> entries);
  void setIgnoredFolders(const QStringList &ignored);
  void setExcludeMissing(bool exclude);
  bool excludeMissing() const { return m_excludeMissing; }
  void setFilter(const QString &query);

  const HistoryEntry *entryAt(int row) const;
  const HistoryEntry *entryForIndex(const QModelIndex &index) const;

  bool checkIncompleteFiles();
  QStringList incompleteFilePaths() const;

private:
  void rebuildActiveEntries();
  class Rows;
  Rows *m_rows;

  QStringList m_ignoredFolders;
  bool m_excludeMissing = false;
};
