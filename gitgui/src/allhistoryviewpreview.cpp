#include "allhistoryview.h"

#include "diffview.h"

#include <common-qt/file_preview_pane.h>
#include <common-qt/search_bar.h>
#include <common-qt/ui.h>

#include <QFileInfo>
#include <QPushButton>
#include <QSet>
#include <QStackedWidget>
#include <QTreeView>

QString AllHistoryView::fileCacheKey(const QString &prefix, const RepositoryGitItem &item) const {
  return prefix + QChar(0) + item.identity();
}

QString AllHistoryView::commitCacheKey(const QString &prefix,
                                       const RepositoryCommitGroup &group) const {
  QStringList paths;
  for (const GitItem &item : group.group.files) {
    paths.append(item.filePath);
  }
  return prefix + QChar(0) + group.identity() + QChar(0) + paths.join(QChar(0));
}

void AllHistoryView::setDetailMode(DetailMode mode) {
  if (m_detailMode == mode) {
    return;
  }
  m_detailMode = mode;
  m_diffButton->setChecked(mode == DetailMode::Diff);
  m_contentButton->setChecked(mode == DetailMode::Content);
  m_detailStack->setCurrentWidget(mode == DetailMode::Diff
                                      ? static_cast<QWidget *>(m_diffView)
                                      : static_cast<QWidget *>(m_contentPreview));
  updatePreview();
}

void AllHistoryView::updatePreview() {
  const QModelIndex index = m_treeView->currentIndex();
  RepositoryGitItem file;
  RepositoryCommitGroup commit;
  const bool isFile = m_model->repositoryItemAt(index, &file);
  const bool isCommit = !isFile && m_model->commitGroupAt(index, &commit);
  if (!isFile && !isCommit) {
    m_openRepositoryButton->setEnabled(false);
    m_diffView->clear();
    m_contentPreview->clear();
    return;
  }

  m_openRepositoryButton->setEnabled(true);
  m_detailStack->setCurrentWidget(m_detailMode == DetailMode::Diff
                                      ? static_cast<QWidget *>(m_diffView)
                                      : static_cast<QWidget *>(m_contentPreview));
  QString path;
  if (isFile) {
    path = file.item.filePath;
  } else if (!commit.group.files.isEmpty()) {
    path = commit.group.files.first().filePath;
  }

  if (m_detailMode == DetailMode::Diff) {
    QString diff;
    if (isFile) {
      const QString key = fileCacheKey(QStringLiteral("history-file-diff"), file);
      if (auto cached = m_diffCache.get(key)) {
        diff = *cached;
      } else {
        QString error;
        diff = GitQuery::getFileDiff(file.repositoryRoot, file.item, &error);
        if (!error.isEmpty()) {
          diff = QStringLiteral("/* Error retrieving diff: %1 */").arg(error);
        }
        m_diffCache.insert(key, diff);
      }
    } else {
      const QString key = commitCacheKey(QStringLiteral("history-commit-diff"), commit);
      if (auto cached = m_diffCache.get(key)) {
        diff = *cached;
      } else {
        QString error;
        diff = GitQuery::getCommitDiff(commit.repositoryRoot, commit.group.files, &error);
        if (!error.isEmpty()) {
          diff = QStringLiteral("/* Error retrieving commit diff: %1 */").arg(error);
        }
        m_diffCache.insert(key, diff);
      }
    }
    m_diffView->setDiff(diff, path);
    return;
  }

  QString content;
  if (isFile) {
    const QString key = fileCacheKey(QStringLiteral("history-file-content"), file);
    if (auto cached = m_contentCache.get(key)) {
      content = *cached;
    } else {
      QString error;
      content = GitQuery::getFileContent(file.repositoryRoot, file.item, &error);
      if (!error.isEmpty()) {
        content = QStringLiteral("/* Error retrieving content: %1 */").arg(error);
      }
      m_contentCache.insert(key, content);
    }
  } else {
    const QString key = commitCacheKey(QStringLiteral("history-commit-content"), commit);
    if (auto cached = m_contentCache.get(key)) {
      content = *cached;
    } else {
      QStringList chunks;
      QSet<QString> seen;
      for (const GitItem &item : commit.group.files) {
        if (seen.contains(item.filePath)) {
          continue;
        }
        seen.insert(item.filePath);
        QString error;
        QString text = GitQuery::getFileContent(commit.repositoryRoot, item, &error);
        if (!error.isEmpty()) {
          text = QStringLiteral("/* Error retrieving content: %1 */").arg(error);
        }
        chunks.append(QStringLiteral("===== %1 =====\n%2").arg(item.filePath, text));
      }
      content = chunks.join(QStringLiteral("\n"));
      m_contentCache.insert(key, content);
    }
  }
  m_contentPreview->showText(content);
}

void AllHistoryView::openSelectedInRepositoryTab() {
  const QModelIndex index = m_treeView->currentIndex();
  RepositoryGitItem file;
  if (m_model->repositoryItemAt(index, &file)) {
    emit repositoryTabRequested(file.repositoryRoot, file.item.filePath);
    return;
  }
  RepositoryCommitGroup commit;
  if (m_model->commitGroupAt(index, &commit)) {
    const QString path =
        commit.group.files.isEmpty() ? QString() : commit.group.files.first().filePath;
    emit repositoryTabRequested(commit.repositoryRoot, path);
  }
}
