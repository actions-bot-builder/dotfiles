#pragma once

#include "gitquery.h"
#include "gitrevert.h"
#include "gitsnapshot.h"
#include "imagediffview.h"

#include <common-qt/debouncer.h>
#include <common-qt/file_preview_pane.h>
#include <common-qt/job_queue.h>
#include <common-qt/lru_cache.h>
#include <common-qt/standard_list_item_delegate.h>

// Per-repository Git GUI window and its views.

class GitStatusWatcher;
class FileEditorPane;
class DiffView;

#include <QComboBox>
#include <QDateEdit>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QItemSelection>
#include <QPushButton>
#include <QSet>
#include <QStandardItemModel>
#include <QWidget>

#include <optional>

class QListWidget;
class QStackedWidget;
class QVBoxLayout;

namespace CommonUi {
class CodeTextEdit;
class FindBar;
class MasterDetailView;
class SearchBar;
class SearchHighlighter;
class SearchLineEdit;
class SyntaxHighlighter;
class TabWidget;
} // namespace CommonUi

class GitItemDelegate : public CommonUi::StandardListItemDelegate {
  Q_OBJECT
public:
  using CommonUi::StandardListItemDelegate::StandardListItemDelegate;

  enum Roles {
    CommitHashRole = Qt::UserRole + 200,
    CommitAbbrevRole,
    CommitDateRole,
    AuthorRole,
    CommitSubjectRole,
    StatusRole,
    FilePathRole,
    OldFilePathRole,
    IndexRole,
    InvalidSelectionRole,
    CoalescedRole,
    FileCountRole,
    WorkingTreeRole,
    DirtyRole
  };

protected:
  CommonUi::StandardListItemOptions extractOptions(const QStyleOptionViewItem &option,
                                                   const QModelIndex &index) const override;
  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;
  void paintSubtitle(QPainter *painter, const QRect &rect, const QFont &font,
                     const CommonUi::StandardListItemOptions &options,
                     const QModelIndex &index) const override;
};

class MainWindow : public QWidget {
  Q_OBJECT
public:
  enum class ViewMode { Content, Diff, Edit };

  explicit MainWindow(const QString &initialRepo = QString(),
                      const QString &initialPattern = QString(), QWidget *parent = nullptr);
  ~MainWindow() override;

  void activateWithPayload(const QString &payload);
  /// Sets the repository-local search without interpreting the text as an
  /// absolute file path. Used when a repository-aware aggregate row is opened.
  void setSearchQuery(const QString &query);
  void setRepositoryPath(const QString &repoPath);
  QString repositoryPath() const { return m_repoPath; }

  ViewMode currentViewMode() const { return m_viewMode; }
  void setViewMode(ViewMode mode);

  /// One list row per commit instead of one per changed file. The detail pane
  /// then shows that commit's diff, or one content panel per file when the
  /// content mode is on.
  bool coalescedByCommit() const { return m_coalesceByCommit; }
  void setCoalesceByCommit(bool coalesced);

  /// True while the editor holds edits that are not on disk. Closing the tab or
  /// the window has to ask before dropping them.
  bool hasUnsavedChanges() const;
  /// Absolute path of the file those edits belong to.
  QString unsavedFilePath() const;
  /// Writes the unsaved edits; false when the write failed or the file changed
  /// on disk meanwhile (the user then chooses explicitly).
  bool saveUnsavedChanges();
  /// Asks about unsaved edits before `action` ("switch to another repository").
  /// Save writes them, Discard drops the buffer, Cancel returns false so the
  /// caller does not proceed.
  bool resolveUnsavedChanges(const QString &action);
  /// Drops the editor's buffer, and any recovery draft of it, because the user
  /// chose to discard those changes.
  void discardUnsavedChanges();
  /// True while the editor buffer must not be replaced or cleared: it has edits
  /// that are nowhere else, it belongs to a file deleted on disk, or that file
  /// is missing right now.
  bool keepsEditorBuffer() const;
  /// Keeps the editor's unsaved buffer as a recovery draft, for a termination
  /// signal that never gets a chance to ask about it.
  void writeRecoveryDrafts();

signals:
  void repositoryChanged(const QString &repoPath);
  void showAllRepositoryChangesRequested();
  /// Forwarded watcher notifications let the aggregate view refresh just the
  /// affected repository while this tab keeps its own list current.
  void repositoryWorkingTreeChanged(const QString &repoPath);
  void repositoryHistoryChanged(const QString &repoPath);
  /// A search (or a working-tree refresh) finished and its rows are in the
  /// list; the work itself runs on a worker thread.
  void searchFinished();
  /// The editor gained or lost work that is not on disk, so a tab title can
  /// keep saying so while the editor is hidden in another view mode.
  void unsavedChangesChanged(bool unsaved);

public slots:
  void startSearch();
  void toggleViewMode();
  /// Shows the editor for the selected file, or returns to the previous mode.
  void toggleEditMode();
  void copyCurrentPreview();
  void copyCurrentPath();
  void copyCurrentCommitHash();
  void revealCurrentInDolphin();
  void chooseRepository();
  /// Opens the revert dialog for the selected rows (one file per row, or every
  /// file of the selected commits) and applies the files the user keeps ticked.
  void revertSelected();
  /// Opens the shadow-index snapshot dialog to checkpoint or restore files.
  void openSnapshotsDialog();

private slots:
  void onSearchFilterChanged();
  void onSelectionChanged(const QItemSelection &selected, const QItemSelection &deselected);

private:
  void setupUi();
  void setupFilterBar(QVBoxLayout *rootLayout);
  void setupMasterDetail();
  void setupDetailPane();
  void setupPreviewAndEditor(QVBoxLayout *detailLayout);
  void setupCommitContentTabs(QVBoxLayout *detailLayout);
  void setupStatusBar(QVBoxLayout *rootLayout);
  /// True while an editor pane holds work that is not on disk: unsaved edits, or
  /// a buffer whose file was deleted.
  static bool paneKeepsBuffer(const FileEditorPane *pane);
  void updatePreview();
  /// Rebuilds the list from the current working-tree and history items:
  /// uncommitted changes always come first.
  void populateResultsList();
  /// Re-reads `git status` on a worker and rebuilds the list only when it
  /// changed.
  void refreshWorkingTree();
  void applySearchResult(const GitSearchResult &result);
  /// Applies a finished `git status` refresh, keeping the selected row.
  void applyWorkingTreeResult(const GitSearchResult &result);
  void ensureSearchQueues();
  void ensureImageDiffQueue();
  void cancelPendingImageDiff();
  void applyImageDiffResult(const ImageDiffLoadResult &result);
  QString workingTreeDiffForItems(const QList<GitItem> &items);
  bool selectItemByPath(const QString &filePath, const QString &commitHash);
  void selectFirstResult();
  std::optional<GitItem> currentItem() const;
  std::optional<GitCommitGroup> currentCommitGroup() const;
  QList<GitItem> validSelectedItems() const;
  /// Rows in the list model: commits when coalescing, changes otherwise.
  int listEntryCount() const;
  /// One row of a file tab's remembered left-panel selection.
  struct RowSelectionKey {
    QString commitHash;
    QString filePath;
    bool workingTree = false;
  };
  /// An editable file tab: either an empty tab created with "+", or one file
  /// from the current selection. Each tab remembers the left-panel selection
  /// it was last shown with, so switching tabs restores that selection.
  struct FileTabState {
    QList<RowSelectionKey> selection;
    GitItem item;
    bool hasItem = false;
    QString loadedCommitHash;
    bool loadedWorkingTree = false;
    QStackedWidget *stack = nullptr;
    FileEditorPane *editorPane = nullptr;
  };

  /// The content view: the selected files and the panel of editor tabs. Open
  /// tabs are left alone when the selection changes.
  void showCommitContentTabs(const QList<GitItem> &items);
  void rebuildCommitFileList(const QList<GitItem> &items);
  void hideCommitContentTabs();
  /// Returns the new tab's page (empty when `item` is null).
  QWidget *addFileTab(const GitItem *item);
  void loadFileTab(QWidget *page);
  void openFileInActiveTab(const GitItem &item);
  void closeFileTab(int index);
  QWidget *currentFileTab() const;
  CommonUi::CodeTextEdit *activeTabEditor() const;
  /// The editable pane of the active tab, or the standalone edit-mode pane.
  FileEditorPane *activeEditorPane() const;
  /// Opens the active tab's file in an editable pane inside that tab, or closes
  /// that pane again. Editing never replaces the content view.
  void toggleTabEditor();
  /// Rewrites the tab title, including the unsaved marker, and its tooltip.
  void updateFileTabTitle(QWidget *page);
  /// Keeps the Edit file / Close editor label and the history toggle in step
  /// with whichever editor is actually active.
  void updateEditorChrome();
  /// True while the tab's editor holds work that exists nowhere else.
  bool tabEditorKeepsBuffer(const FileEditorPane *pane) const;
  /// The files the selected rows pertain to, deduplicated by path.
  QList<GitItem> selectedFileItems(const QList<GitItem> &items) const;
  QList<RowSelectionKey> selectedRowKeys() const;
  bool applyRowSelection(const QList<RowSelectionKey> &keys);
  void storeActiveTabSelection();
  void restoreActiveTabSelection();
  void setDetailActionsVisible(bool visible);
  void updateDirtyRowIndicators();
  QString commitDiffForGroup(const GitCommitGroup &group);
  /// Shows `text` in the minimal diff pane, one labelled section per file.
  void showDiffText(const QString &text, const QString &fallbackLabel = QString());
  /// Absolute path of the one selected file when it exists in the working
  /// tree, empty otherwise. Edit mode writes to the file on disk, so a commit
  /// row is editable only through the file it still points at.
  QString currentEditablePath() const;
  void showEditorForSelection();
  void updateRevertAction();
  /// Applies `items` and reports per-file outcomes; the cache and the list are
  /// refreshed afterwards because a revert changes what the search matches.
  void applyReverts(const QList<RevertPlanItem> &items);
  /// Switches to `repositoryRoot` after settling unsaved editor buffers.
  bool switchRepository(const QString &repositoryRoot);
  /// Header for the buffer an editor kept because it is dirty, which may not be
  /// the row the list has selected.
  void showHeaderForEditorBuffer(const QString &editorPath, const QList<GitItem> &items);
  /// Opens the find bar over the right pane when it has focus, or hands the
  /// keyboard to the search field otherwise.
  void openFindOrFocusSearch();

  QString m_repoPath;
  ViewMode m_viewMode = ViewMode::Diff;

  CommonUi::MasterDetailView *m_masterDetail = nullptr;
  CommonUi::SearchBar *m_searchBar = nullptr;
  CommonUi::SearchLineEdit *m_searchEdit = nullptr;
  CommonUi::SearchHighlighter *m_highlighter = nullptr;
  QComboBox *m_diffFilterCombo = nullptr;
  QComboBox *m_dateRangeCombo = nullptr;
  QComboBox *m_maxCountCombo = nullptr;
  QPushButton *m_chooseRepoBtn = nullptr;
  QPushButton *m_snapshotsBtn = nullptr;

  QListView *m_listView = nullptr;
  QStandardItemModel m_listModel;
  GitItemDelegate *m_itemDelegate = nullptr;

  QWidget *m_detailPane = nullptr;
  QLabel *m_fileTitleLabel = nullptr;
  QLabel *m_commitInfoLabel = nullptr;
  /// "N file(s)" for the selected commit; opens the path list.
  QPushButton *m_commitFilesButton = nullptr;

  QPushButton *m_toggleModeBtn = nullptr;
  QPushButton *m_editFileBtn = nullptr;
  QPushButton *m_coalesceBtn = nullptr;
  QPushButton *m_copyContentBtn = nullptr;
  QPushButton *m_historyBtn = nullptr;
  QPushButton *m_revertBtn = nullptr;

  CommonUi::FilePreviewPane *m_previewPane = nullptr;
  DiffView *m_diffView = nullptr;
  ImageDiffView *m_imageDiffView = nullptr;
  FileEditorPane *m_editorPane = nullptr;
  CommonUi::FindBar *m_findBar = nullptr;

  /// Content view: the selected files, then the editor tabs.
  QWidget *m_commitContent = nullptr;
  QLabel *m_commitFilesLabel = nullptr;
  QListWidget *m_commitFileList = nullptr;
  CommonUi::TabWidget *m_fileTabs = nullptr;
  QHash<QWidget *, FileTabState> m_fileTabStates;
  /// File rows in `m_commitFileList`, indexed by the row's UserRole.
  QList<GitItem> m_commitFileItems;
  /// Set while a tab switch puts that tab's selection back on the list, so the
  /// restored selection is not mistaken for a user change to the new tab.
  bool m_restoringTabSelection = false;

  QLabel *m_statusMessage = nullptr;

  CommonUi::Debouncer *m_searchDebouncer = nullptr;

  GitStatusWatcher *m_statusWatcher = nullptr;

  /// `git log` and `git status` take seconds on a large repository; both run
  /// here so the window keeps painting. A new search supersedes the previous.
  CommonUi::JobQueue<GitSearchRequest, GitSearchResult> *m_searchQueue = nullptr;
  CommonUi::JobQueue<GitSearchRequest, GitSearchResult> *m_workingTreeQueue = nullptr;
  CommonUi::JobQueue<ImageDiffRequest, ImageDiffLoadResult> *m_imageDiffQueue = nullptr;
  quint64 m_activeImageDiffGeneration = 0;
  mutable CommonUi::LruCache<QString, ImageDiffLoadResult> m_imageDiffCache{8};
  bool m_searchInFlight = false;
  bool m_workingTreeRefreshPending = false;
  /// Row the working-tree refresh must keep selected when its rows land.
  QString m_refreshKeepPath;
  QString m_refreshKeepHash;

  /// Working-tree rows first, then the history hits.
  QList<GitItem> m_currentItems;
  QList<GitItem> m_historyItems;
  QList<GitItem> m_commitHistoryItems;
  QList<GitItem> m_workingTreeItems;
  QString m_workingTreeFingerprint;
  QList<GitCommitGroup> m_commitGroups;
  bool m_coalesceByCommit = false;
  ViewMode m_modeBeforeEdit = ViewMode::Diff;
  int m_validStartRow = -1;
  int m_validEndRow = -1;
  QSet<int> m_invalidSelectedRows;
  QString m_lastSearchStatus;
  mutable CommonUi::LruCache<QString, QString> m_diffCache{500};
};
