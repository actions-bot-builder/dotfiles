#pragma once

#include "allchangescanvas.h"
#include "aggregategitmodel.h"
#include "gitoperations.h"
#include "imagediffview.h"

#include <common-qt/job_queue.h>
#include <common-qt/lru_cache.h>

#include <QHash>
#include <QList>
#include <QSet>
#include <QStringList>
#include <QWidget>

#include <memory>

class QCheckBox;
class QLineEdit;
class QModelIndex;
class QLabel;
class QPoint;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTreeView;
class QTimer;
class QScrollArea;
class QVBoxLayout;

namespace CommonUi {
class SearchBar;
class SearchHighlighter;
}

class SideBySideDiffView;
class AggregateGitItemDelegate;
class FileEditorPane;
class GitStatusWatcher;

struct RepositoryStatusRequest {
  QString repositoryRoot;
};

struct RepositoryStatusResult {
  QString repositoryRoot;
  QList<GitItem> workingTree;
  QString error;
};

struct RepositoryDiffResult {
  QString identity;
  QString diff;
  QString error;
  bool isImage = false;
  ImageDiffLoadResult image;
};

/// Working-tree-only view of the changes across open repositories.
class AllRepositoriesView : public QWidget {
  Q_OBJECT
public:
  explicit AllRepositoriesView(const QString &initialPattern = QString(),
                              QWidget *parent = nullptr);
  ~AllRepositoriesView() override;

  void setRepositories(const QStringList &repositoryRoots);
  void refreshRepository(const QString &repositoryRoot);
  void setSearchText(const QString &text);
  QStringList repositoryRoots() const { return m_repositoryRoots; }
  QList<RepositoryGitItem> selectedRepositoryItems() const;
  QString commitTargetRepository() const;
  bool repositoryHasStagedChanges(const QString &repositoryRoot) const;
  QList<FileEditorPane *> unsavedEditors(const QString &repositoryRoot = QString()) const;
  void writeRecoveryDrafts();

public slots:
  void stageSelectedFiles();
  void unstageSelectedFiles();
  void discardSelectedFiles();
  void commitStaged();
  void openRevertBackups();
  void updateActionStates();
  void toggleSelectedEditor();
  void saveActiveEditor();

signals:
  void repositoryTabRequested(const QString &repositoryRoot, const QString &path);
  void unsavedChangesChanged(bool unsaved);

private:
  void setupUi(const QString &initialPattern);
  void ensureQueue();
  void startRefresh(const QStringList &repositoryRoots);
  void drainPendingRefreshes();
  void applyStatusResult(const RepositoryStatusResult &result);
  void rebuildModel();
  void updatePreview();
  struct SelectedDiffItem {
    RepositoryGitItem record;
    WorkingTreeDiffScope scope = WorkingTreeDiffScope::Combined;
  };
  QList<SelectedDiffItem> previewItems(const QList<RepositoryGitItem> &selected) const;
  void selectHeaderDescendants(const QModelIndex &index);
  QString diffCacheKey(const RepositoryGitItem &record, WorkingTreeDiffScope scope) const;
  void updateSelectedChanges(const QList<SelectedDiffItem> &selected);
  void updateAllChanges();
  void updateUnsavedMarkers();
  bool editorIsUnsaved(const RepositoryGitItem &record) const;
  void openEditorFor(const RepositoryGitItem &record);
  void restartDiffQueue();
  void cancelPendingImagePreview();
  void applyImagePreviewResult(const ImageDiffLoadResult &result);
  void updateVisibleDiffRequests(const QVector<AllChangesDiffRequest> &requests);
  void startNextVisibleDiff();
  void setShowingAllChanges(bool showing);
  void openSelectedInRepositoryTab();
  FileEditorPane *editorFor(const RepositoryGitItem &record, bool create);
  QString editorIdentity(const QString &root, const QString &path) const;
  enum class FileSelectionOperation { Stage, Unstage, Discard };
  void runSelectionOperation(FileSelectionOperation operation);
  QString recordBackup(const QString &repositoryRoot, const GitOperationResult &result);
  void refreshAfterMutation(const QStringList &roots);
  void clearDiffCachesForRoot(const QString &root);
  void syncStatusWatchers();
  void showTreeContextMenu(const QPoint &pos);

  struct EditorRecord {
    QString repositoryRoot;
    QString path;
    FileEditorPane *pane = nullptr;
  };

  QStringList m_repositoryRoots;
  QHash<QString, GitSearchResult> m_results;
  QSet<QString> m_pendingRefreshRoots;
  quint64 m_activeGeneration = 0;
  QString m_queryText;
  bool m_hasTreeState = false;
  bool m_showingAllChanges = false;
  QHash<QString, EditorRecord> m_editors;
  QHash<QString, GitStatusWatcher *> m_statusWatchers;

  CommonUi::SearchBar *m_searchBar = nullptr;
  CommonUi::SearchHighlighter *m_highlighter = nullptr;
  QPushButton *m_openRepositoryButton = nullptr;
  QLabel *m_statusLabel = nullptr;
  QLineEdit *m_commitEdit = nullptr;
  QCheckBox *m_amendCheck = nullptr;
  QPushButton *m_commitButton = nullptr;
  QPushButton *m_stageButton = nullptr;
  QPushButton *m_unstageButton = nullptr;
  QPushButton *m_discardButton = nullptr;
  QPushButton *m_revertBackupsButton = nullptr;
  QTreeView *m_treeView = nullptr;
  AggregateGitModel *m_model = nullptr;
  AggregateGitItemDelegate *m_delegate = nullptr;
  QStackedWidget *m_detailStack = nullptr;
  QWidget *m_diffPage = nullptr;
  SideBySideDiffView *m_diffView = nullptr;
  ImageDiffView *m_imageDiffView = nullptr;
  QScrollArea *m_allChangesScroll = nullptr;
  AllChangesCanvas *m_allChangesContent = nullptr;
  QPushButton *m_editFileButton = nullptr;
  QPushButton *m_seeAllChangesButton = nullptr;
  QTimer *m_refreshDebounce = nullptr;

  CommonUi::JobQueue<RepositoryStatusRequest, RepositoryStatusResult> *m_statusQueue = nullptr;
  std::unique_ptr<CommonUi::JobQueue<AllChangesDiffRequest, RepositoryDiffResult>> m_diffQueue;
  std::unique_ptr<CommonUi::JobQueue<ImageDiffRequest, ImageDiffLoadResult>> m_imagePreviewQueue;
  quint64 m_activeImagePreviewGeneration = 0;
  quint64 m_activeDiffGeneration = 0;
  QString m_activeDiffIdentity;
  QVector<AllChangesDiffRequest> m_visibleDiffRequests;
  CommonUi::LruCache<QString, QString> m_diffErrors{64};
  mutable CommonUi::LruCache<QString, QString> m_diffCache{250};
  mutable CommonUi::LruCache<QString, ImageDiffLoadResult> m_imageDiffCache{8};
};
