#pragma once

#include "aggregategitmodel.h"

#include <common-qt/job_queue.h>
#include <common-qt/lru_cache.h>

#include <QHash>
#include <QSet>
#include <QStringList>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTimer;
class QTreeView;
class AggregateGitItemDelegate;
class DiffView;

namespace CommonUi {
class ButtonGroup;
class FilePreviewPane;
class SearchBar;
class SearchHighlighter;
}

struct RepositoryHistoryResult {
  QString repositoryRoot;
  GitSearchResult result;
};

/// Cross-repository commit search, separate from the working-tree-only view.
class AllHistoryView : public QWidget {
  Q_OBJECT
public:
  explicit AllHistoryView(const QString &initialPattern = QString(),
                          QWidget *parent = nullptr);
  ~AllHistoryView() override;

  void setRepositories(const QStringList &repositoryRoots);
  void refreshRepository(const QString &repositoryRoot);
  void activateWithPayload(const QString &payload);

signals:
  void repositoryTabRequested(const QString &repositoryRoot, const QString &path);
  void seeAllRepositoryChangesRequested();

private:
  enum class Presentation { Grouped, Timeline };
  enum class DetailMode { Diff, Content };

  void setupUi(const QString &initialPattern);
  void ensureQueue();
  void startSearch();
  void startSearchForRoots(const QStringList &roots, bool clearResults);
  void drainPendingRefreshes();
  void applySearchResult(const RepositoryHistoryResult &result);
  void rebuildModel();
  void updatePreview();
  void openSelectedInRepositoryTab();
  void setPresentation(Presentation presentation);
  void setDetailMode(DetailMode mode);
  GitSearchRequest currentRequest(const QString &repositoryRoot) const;
  QString fileCacheKey(const QString &prefix, const RepositoryGitItem &item) const;
  QString commitCacheKey(const QString &prefix, const RepositoryCommitGroup &group) const;

  QStringList m_repositoryRoots;
  QHash<QString, GitSearchResult> m_results;
  QSet<QString> m_pendingRefreshRoots;
  quint64 m_activeGeneration = 0;
  Presentation m_presentation = Presentation::Grouped;
  DetailMode m_detailMode = DetailMode::Diff;
  bool m_coalesceByCommit = false;
  bool m_hasTreeState = false;

  CommonUi::SearchBar *m_searchBar = nullptr;
  CommonUi::SearchHighlighter *m_highlighter = nullptr;
  QComboBox *m_diffFilterCombo = nullptr;
  QComboBox *m_dateRangeCombo = nullptr;
  QComboBox *m_maxCountCombo = nullptr;
  CommonUi::ButtonGroup *m_presentationButtons = nullptr;
  QPushButton *m_coalesceButton = nullptr;
  QPushButton *m_diffButton = nullptr;
  QPushButton *m_contentButton = nullptr;
  QPushButton *m_openRepositoryButton = nullptr;
  QPushButton *m_seeChangesButton = nullptr;
  QTreeView *m_treeView = nullptr;
  QLabel *m_statusLabel = nullptr;
  AggregateGitModel *m_model = nullptr;
  AggregateGitItemDelegate *m_delegate = nullptr;
  QStackedWidget *m_detailStack = nullptr;
  DiffView *m_diffView = nullptr;
  CommonUi::FilePreviewPane *m_contentPreview = nullptr;
  QTimer *m_searchDebounce = nullptr;
  QTimer *m_refreshDebounce = nullptr;

  CommonUi::JobQueue<GitSearchRequest, RepositoryHistoryResult> *m_searchQueue = nullptr;
  mutable CommonUi::LruCache<QString, QString> m_contentCache{250};
  mutable CommonUi::LruCache<QString, QString> m_diffCache{250};
};
