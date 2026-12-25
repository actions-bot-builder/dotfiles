#pragma once

#include "openrepositories.h"

#include <QWidget>
#include <QString>
#include <QStringList>

class MainWindow;
class AllRepositoriesView;
class AllHistoryView;
class QCloseEvent;

namespace CommonUi {
class TabWidget;
}

/// One window with fixed aggregate changes/history views followed by a tab per
/// repository. Each repository tab is a MainWindow with its own search, list
/// and detail panes.
///
/// The open tabs are persisted (OpenRepositories, under ~/.cache/gitgui) so the
/// same repositories reopen on the next launch. On a first launch, or when none
/// of the stored repositories still exists, the current directory is opened if
/// it is a repository, otherwise the repository picker is shown.
class GitGuiWindow : public QWidget {
  Q_OBJECT
public:
  explicit GitGuiWindow(const QString &initialRepo = QString(),
                        const QString &initialPattern = QString(), QWidget *parent = nullptr);
  ~GitGuiWindow() override;

  void activateWithPayload(const QString &payload);

  /// Opens a repository in a new tab (or activates its existing tab). The
  /// optional pattern is applied to an already-open view as a search query.
  void addRepositoryTab(const QString &repoPath, const QString &pattern = QString());
  /// Number of visible tabs, including the two fixed aggregate views.
  int tabCount() const;
  int currentIndex() const;
  /// Returns a MainWindow only for a repository tab; fixed aggregate tabs return
  /// nullptr. A repository tab restored at startup is created lazily on first use.
  MainWindow *tabAt(int index);
  /// Closes a repository tab at its visible tab index. Fixed aggregate tabs
  /// cannot be closed. Unsaved editor changes are always guarded.
  void closeTab(int index);
  /// Repositories in tab order, as persisted.
  QStringList openRepositories() const;

  /// Writes every tab's unsaved editor buffer to the recovery directory. Called
  /// when the process is told to terminate, which skips closeEvent() (and with
  /// it every prompt and save).
  void writeRecoveryDrafts();

protected:
  /// Asks about every tab's unsaved edits before the window closes.
  void closeEvent(QCloseEvent *event) override;

private:
  void updateWindowTitle();
  QString repositoryTitle(const QString &repoPath) const;

  /// False when closing `index` must not happen (cancel, or a failed save).
  bool confirmCloseTab(int index);
  bool confirmAggregateEditors(const QString &repositoryRoot = QString());
  /// Tab label from the repository name, marked while it has unsaved edits.
  void refreshTabTitle(MainWindow *view);
  void refreshAggregateTabTitle();
  void setupUi();
  void openRepositoryTabDialog();
  void persistOpenRepositories();
  void updateAggregateRepositoryLists();
  void onCurrentTabChanged(int index);
  void ensureAllHistoryView();
  void materializeRepositoryTab(int index);
  void wireRepositoryView(MainWindow *view);
  QWidget *createRepositoryPlaceholder(const QString &repoPath, const QString &pattern);
  QString repositoryPathForTab(int index) const;
  int indexOfRepository(const QString &repoPath) const;
  /// Keeps only the current tab's QShortcuts enabled: every tab lives in the
  /// same window, so equal WindowShortcut keys in two tabs would be ambiguous
  /// and none of them would fire.
  void updateShortcutScope();

  CommonUi::TabWidget *m_tabs = nullptr;
  AllRepositoriesView *m_allRepositoriesView = nullptr;
  QWidget *m_allHistoryContainer = nullptr;
  AllHistoryView *m_allHistoryView = nullptr;
  OpenRepositories m_store;
  QString m_initialPattern;
  bool m_initializingTabs = false;
  bool m_restoringFixedTabs = false;
  mutable QHash<QString, QString> m_originUrlCache;
};
