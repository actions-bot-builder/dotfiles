#include "aggregategitmodel.h"

#include <common-qt/standard_list_item_delegate.h>

#include <QFileIconProvider>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QMimeType>
#include <QIcon>
#include <QVariant>

#include <algorithm>
#include <functional>

namespace {

QIcon fileTypeIcon(const QString &fileName) {
  const QMimeType mime = QMimeDatabase().mimeTypeForFile(fileName, QMimeDatabase::MatchExtension);
  QIcon icon = QIcon::fromTheme(mime.iconName());
  if (icon.isNull()) {
    icon = QFileIconProvider().icon(QFileIconProvider::File);
  }
  return icon;
}

QString canonicalRoot(const QString &repositoryRoot) {
  const QString canonical = QFileInfo(repositoryRoot).canonicalFilePath();
  return canonical.isEmpty() ? QDir::cleanPath(QFileInfo(repositoryRoot).absoluteFilePath())
                            : canonical;
}

} // namespace

AggregateGitModel::AggregateGitModel(QObject *parent) : QStandardItemModel(parent) {
  setColumnCount(1);
}

bool AggregateGitModel::hasStagedChanges(const GitItem &item) {
  return !item.untracked && item.indexStatus != ' ' && item.indexStatus != '?' &&
         item.indexStatus != '!';
}

bool AggregateGitModel::hasUnstagedChanges(const GitItem &item) {
  if (!hasStagedChanges(item)) {
    return true;
  }
  return item.worktreeStatus != ' ' && item.worktreeStatus != '!';
}

void AggregateGitModel::setEmptyMessage(const QString &message) {
  clear();
  setColumnCount(1);
  appendRow(makeEmpty(message));
  m_repositoryRoots.clear();
}

void AggregateGitModel::setResults(const QStringList &repositoryRoots,
                                   const QHash<QString, GitSearchResult> &results,
                                   Presentation presentation, bool coalesceByCommit,
                                   const QStringList &repositoryNameRoots) {
  clear();
  setColumnCount(1);
  m_repositoryRoots.clear();
  m_repositoryRoots.reserve(repositoryRoots.size());
  for (const QString &root : repositoryRoots) {
    const QString canonical = canonicalRoot(root);
    if (!m_repositoryRoots.contains(canonical)) {
      m_repositoryRoots.append(canonical);
    }
  }

  QStringList rootsForNames;
  const QStringList &sourceRoots = repositoryNameRoots.isEmpty() ? m_repositoryRoots
                                                                  : repositoryNameRoots;
  for (const QString &root : sourceRoots) {
    const QString canonical = canonicalRoot(root);
    if (!canonical.isEmpty() && !rootsForNames.contains(canonical)) {
      rootsForNames.append(canonical);
    }
  }

  QHash<QString, int> nameCounts;
  for (const QString &root : rootsForNames) {
    const QString name = QFileInfo(root).fileName();
    nameCounts[name] = nameCounts.value(name) + 1;
  }

  QHash<QString, QString> names;
  for (const QString &root : rootsForNames) {
    QString name = QFileInfo(root).fileName();
    if (nameCounts.value(name) > 1) {
      name += QStringLiteral(" — %1").arg(QFileInfo(root).absolutePath());
    }
    names.insert(root, name);
  }

  if (m_repositoryRoots.isEmpty()) {
    appendRow(makeEmpty(QStringLiteral("No repositories open")));
    return;
  }

  if (presentation == Presentation::Timeline) {
    auto *history = makeHeading(ItemKind::Section, QStringLiteral("History"), QString(),
                                QStringLiteral("section:timeline:history"));
    appendRow(history);

    QList<RepositoryCommitGroup> groups;
    for (const QString &root : m_repositoryRoots) {
      const GitSearchResult result = results.value(root);
      if (!result.error.isEmpty()) {
        history->appendRow(makeError(root, result.error));
      }
      const QList<GitItem> &items = coalesceByCommit ? result.commitHistory : result.history;
      for (const GitCommitGroup &group : GitQuery::groupByCommit(items)) {
        groups.append({root, group});
      }
    }

    std::stable_sort(groups.begin(), groups.end(), [](const RepositoryCommitGroup &left,
                                                       const RepositoryCommitGroup &right) {
      const QDateTime leftDate = left.group.commitTimestamp;
      const QDateTime rightDate = right.group.commitTimestamp;
      if (leftDate.isValid() != rightDate.isValid()) {
        return leftDate.isValid();
      }
      if (leftDate.isValid() && leftDate.toMSecsSinceEpoch() != rightDate.toMSecsSinceEpoch()) {
        return leftDate.toMSecsSinceEpoch() > rightDate.toMSecsSinceEpoch();
      }
      const int rootOrder = QString::compare(left.repositoryRoot, right.repositoryRoot,
                                             Qt::CaseInsensitive);
      if (rootOrder != 0) {
        return rootOrder < 0;
      }
      return left.group.commitHash < right.group.commitHash;
    });

    for (const RepositoryCommitGroup &group : groups) {
      const QString root = canonicalRoot(group.repositoryRoot);
      QStandardItem *row = makeCommit(group, names.value(root));
      appendHistoryFiles(row, group, names.value(root));
      history->appendRow(row);
    }
    if (groups.isEmpty() && history->rowCount() == 0) {
      history->appendRow(makeEmpty(QStringLiteral("No matching commits")));
    }
    return;
  }

  for (const QString &root : m_repositoryRoots) {
    const QString name = names.value(root);
    const GitSearchResult result = results.value(root);
    auto *repository = makeHeading(ItemKind::Repository, name, root,
                                   QStringLiteral("repository:") + root);
    repository->setData(root, RepositoryRootRole);
    appendRow(repository);

    if (presentation == Presentation::Changes) {
      appendChanges(repository, root, name, result);
    } else {
      appendGroupedHistory(repository, root, name, result, coalesceByCommit);
    }
  }
}

AggregateGitModel::ItemKind AggregateGitModel::kindAt(const QModelIndex &index) const {
  if (!index.isValid()) {
    return ItemKind::Empty;
  }
  return static_cast<ItemKind>(index.data(KindRole).toInt());
}

bool AggregateGitModel::repositoryItemAt(const QModelIndex &index, RepositoryGitItem *item) const {
  if (!index.isValid() || kindAt(index) != ItemKind::File || !item) {
    return false;
  }
  *item = index.data(GitItemRole).value<RepositoryGitItem>();
  return !item->repositoryRoot.isEmpty() && !item->item.filePath.isEmpty();
}

bool AggregateGitModel::commitGroupAt(const QModelIndex &index,
                                     RepositoryCommitGroup *group) const {
  if (!index.isValid() || kindAt(index) != ItemKind::Commit || !group) {
    return false;
  }
  *group = index.data(CommitGroupRole).value<RepositoryCommitGroup>();
  return !group->repositoryRoot.isEmpty() && !group->group.commitHash.isEmpty();
}

QModelIndex AggregateGitModel::indexForIdentity(const QString &identity) const {
  if (identity.isEmpty()) {
    return {};
  }
  std::function<QModelIndex(const QModelIndex &)> find =
      [this, &find, &identity](const QModelIndex &parent) -> QModelIndex {
    for (int row = 0; row < rowCount(parent); ++row) {
      const QModelIndex candidate = index(row, 0, parent);
      if (candidate.data(IdentityRole).toString() == identity) {
        return candidate;
      }
      const QModelIndex child = find(candidate);
      if (child.isValid()) {
        return child;
      }
    }
    return {};
  };
  return find({});
}

QString AggregateGitModel::displayNameFor(const QString &repositoryRoot) const {
  return QFileInfo(repositoryRoot).fileName();
}

QStandardItem *AggregateGitModel::makeHeading(ItemKind kind, const QString &title,
                                               const QString &subtitle, const QString &identity,
                                               int count) const {
  auto *item = new QStandardItem(title);
  item->setData(static_cast<int>(kind), KindRole);
  item->setData(title, Qt::DisplayRole);
  item->setData(subtitle, CommonUi::SubtitleRole);
  item->setData(identity, IdentityRole);
  item->setData(true, CommonUi::TitleBoldRole);
  item->setData(kind == ItemKind::Repository ? 28 : 24, CommonUi::HeightRole);
  if (count >= 0) {
    item->setData(QString::number(count), CommonUi::TrailingTextRole);
  }
  item->setFlags(Qt::ItemIsEnabled);
  return item;
}

QStandardItem *AggregateGitModel::makeFile(const QString &repositoryRoot,
                                           const QString &repositoryName, const GitItem &item,
                                           bool staged) const {
  const QString fileName = QFileInfo(item.filePath).fileName();
  QString relativeDirectory = QFileInfo(item.filePath).path();
  if (relativeDirectory == QStringLiteral(".")) {
    relativeDirectory.clear();
  }
  const QString secondary = repositoryName +
                            (relativeDirectory.isEmpty()
                                 ? QString()
                                 : QStringLiteral("/") + relativeDirectory);
  RepositoryGitItem record{canonicalRoot(repositoryRoot), item};

  auto *row = new QStandardItem(fileName);
  row->setData(static_cast<int>(ItemKind::File), KindRole);
  row->setData(fileName, FileNameRole);
  row->setData(secondary, CommonUi::SubtitleRole);
  row->setData(repositoryName, RepositoryNameRole);
  row->setData(relativeDirectory, RelativeDirectoryRole);
  row->setData(record.repositoryRoot, RepositoryRootRole);
  row->setData(QVariant::fromValue(record), GitItemRole);
  row->setData(record.identity(), IdentityRole);
  row->setData(QString(item.status), StatusRole);
  row->setData(staged, StagedRole);
  row->setData(false, UnsavedRole);
  row->setData(fileTypeIcon(fileName), CommonUi::LeadingIconRole);
  row->setData(24, CommonUi::HeightRole);
  row->setToolTip(QStringLiteral("%1\n%2")
                      .arg(record.repositoryRoot,
                           QDir(record.repositoryRoot).filePath(item.filePath)));
  return row;
}

QStandardItem *AggregateGitModel::makeCommit(const RepositoryCommitGroup &record,
                                              const QString &repositoryName) const {
  const QString title = record.group.commitSubject.isEmpty()
                            ? record.group.commitAbbrev
                            : record.group.commitSubject;
  const QString subtitle =
      QStringLiteral("%1 · %2 · %3")
          .arg(repositoryName, record.group.commitDate, record.group.author);
  auto *row = makeHeading(ItemKind::Commit, title, subtitle, record.identity(),
                          record.group.fileCount());
  row->setData(record.repositoryRoot, RepositoryRootRole);
  row->setData(QVariant::fromValue(record), CommitGroupRole);
  return row;
}

QStandardItem *AggregateGitModel::makeEmpty(const QString &text) const {
  auto *item = makeHeading(ItemKind::Empty, text, QString(), QString());
  item->setFlags(Qt::ItemIsEnabled);
  return item;
}

QStandardItem *AggregateGitModel::makeError(const QString &repositoryRoot,
                                             const QString &error) const {
  const QString name = QFileInfo(repositoryRoot).fileName();
  auto *item = makeHeading(ItemKind::Error, QStringLiteral("Repository unavailable"),
                           QStringLiteral("%1 · %2").arg(name, error),
                           QStringLiteral("error:") + canonicalRoot(repositoryRoot));
  item->setData(repositoryRoot, RepositoryRootRole);
  item->setFlags(Qt::ItemIsEnabled);
  return item;
}

void AggregateGitModel::appendHistoryFiles(QStandardItem *parent,
                                           const RepositoryCommitGroup &group,
                                           const QString &repositoryName) const {
  for (const GitItem &item : group.group.files) {
    parent->appendRow(makeFile(group.repositoryRoot, repositoryName, item, false));
  }
}

void AggregateGitModel::appendGroupedHistory(QStandardItem *repositoryItem,
                                              const QString &repositoryRoot,
                                              const QString &repositoryName,
                                              const GitSearchResult &result,
                                              bool coalesceByCommit) const {
  if (!result.error.isEmpty()) {
    repositoryItem->appendRow(makeError(repositoryRoot, result.error));
    return;
  }
  const QList<GitItem> &items = coalesceByCommit ? result.commitHistory : result.history;
  const QList<GitCommitGroup> groups = GitQuery::groupByCommit(items);
  auto *history = makeHeading(ItemKind::Section, QStringLiteral("History"), QString(),
                              QStringLiteral("section:history:") + canonicalRoot(repositoryRoot),
                              groups.size());
  repositoryItem->appendRow(history);
  if (groups.isEmpty()) {
    history->appendRow(makeEmpty(QStringLiteral("No matching commits")));
    return;
  }
  for (const GitCommitGroup &group : groups) {
    RepositoryCommitGroup record{canonicalRoot(repositoryRoot), group};
    QStandardItem *row = makeCommit(record, repositoryName);
    appendHistoryFiles(row, record, repositoryName);
    history->appendRow(row);
  }
}

void AggregateGitModel::appendChanges(QStandardItem *parent, const QString &repositoryRoot,
                                       const QString &repositoryName,
                                       const GitSearchResult &result) const {
  if (!result.error.isEmpty()) {
    parent->appendRow(makeError(repositoryRoot, result.error));
    return;
  }

  QList<GitItem> stagedItems;
  QList<GitItem> unstagedItems;
  for (const GitItem &item : result.workingTree) {
    // Each file lives in one branch at a time: staging moves it from Changes
    // to Staged, and unstaging moves it back.
    if (hasStagedChanges(item)) {
      stagedItems.append(item);
    } else {
      unstagedItems.append(item);
    }
  }

  auto *staged = makeHeading(ItemKind::Section, QStringLiteral("Staged"), QString(),
                             QStringLiteral("section:staged:") + canonicalRoot(repositoryRoot),
                             stagedItems.size());
  parent->appendRow(staged);
  if (stagedItems.isEmpty()) {
    staged->appendRow(makeEmpty(QStringLiteral("Nothing staged")));
  } else {
    for (const GitItem &item : stagedItems) {
      staged->appendRow(makeFile(repositoryRoot, repositoryName, item, true));
    }
  }

  auto *changes = makeHeading(ItemKind::Section, QStringLiteral("Changes"), QString(),
                              QStringLiteral("section:changes:") + canonicalRoot(repositoryRoot),
                              unstagedItems.size());
  parent->appendRow(changes);
  if (unstagedItems.isEmpty()) {
    changes->appendRow(makeEmpty(QStringLiteral("Working tree clean")));
  } else {
    for (const GitItem &item : unstagedItems) {
      changes->appendRow(makeFile(repositoryRoot, repositoryName, item, false));
    }
  }
}
