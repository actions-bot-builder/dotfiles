#pragma once

#include "gitquery.h"
#include "repositorygititem.h"

#include <QHash>
#include <QStandardItemModel>
#include <QStringList>

// Model backing the aggregate cross-repository change list.

class AggregateGitModel : public QStandardItemModel {
  Q_OBJECT
public:
  enum class Presentation { Changes, GroupedHistory, Timeline };
  enum class ItemKind { Repository, Section, Commit, File, Empty, Error };

  enum Roles {
    KindRole = Qt::UserRole + 400,
    RepositoryRootRole,
    RepositoryNameRole,
    FileNameRole,
    RelativeDirectoryRole,
    GitItemRole,
    CommitGroupRole,
    IdentityRole,
    StatusRole,
    StagedRole,
    UnsavedRole
  };

  explicit AggregateGitModel(QObject *parent = nullptr);

  /// True when the item has an index change (staged) distinct from the
  /// working tree. Untracked files are never staged.
  static bool hasStagedChanges(const GitItem &item);
  /// True when the item still has working-tree or untracked changes.
  static bool hasUnstagedChanges(const GitItem &item);

  void setResults(const QStringList &repositoryRoots,
                  const QHash<QString, GitSearchResult> &results, Presentation presentation,
                  bool coalesceByCommit,
                  const QStringList &repositoryNameRoots = QStringList());
  void setEmptyMessage(const QString &message);

  ItemKind kindAt(const QModelIndex &index) const;
  bool repositoryItemAt(const QModelIndex &index, RepositoryGitItem *item) const;
  bool commitGroupAt(const QModelIndex &index, RepositoryCommitGroup *group) const;
  QModelIndex indexForIdentity(const QString &identity) const;

private:
  QStandardItem *makeHeading(ItemKind kind, const QString &title, const QString &subtitle,
                             const QString &identity, int count = -1,
                             bool selectable = false) const;
  QStandardItem *makeFile(const QString &repositoryRoot, const QString &repositoryName,
                          const GitItem &item, bool staged) const;
  QStandardItem *makeCommit(const RepositoryCommitGroup &group,
                            const QString &repositoryName) const;
  QStandardItem *makeEmpty(const QString &text) const;
  QStandardItem *makeError(const QString &repositoryRoot, const QString &error) const;
  void appendHistoryFiles(QStandardItem *parent, const RepositoryCommitGroup &group,
                          const QString &repositoryName) const;
  void appendGroupedHistory(QStandardItem *repositoryItem, const QString &repositoryRoot,
                            const QString &repositoryName, const GitSearchResult &result,
                            bool coalesceByCommit) const;
  void appendChanges(QStandardItem *parent, const QString &repositoryRoot,
                     const QString &repositoryName, const GitSearchResult &result) const;

  QStringList m_repositoryRoots;
};
