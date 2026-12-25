#include "gitguiwindow.h"
#include <common-qt/ui.h>
#include <dotfiles-qt/update_notice.h>

#include "allhistoryview.h"
#include "allrepositoriesview.h"
#include "fileeditorpane.h"
#include "gitquery.h"
#include "mainwindow.h"
#include "repohistory.h"
#include "repopickerdialog.h"
#include "repositorypaths.h"


#include <common-qt/widgets.h>
#include <QSignalBlocker>
#include <QTabBar>

GitGuiWindow::GitGuiWindow(const QString &initialRepo, const QString &initialPattern,
                           QWidget *parent)
    : QWidget(parent), m_initialPattern(initialPattern) {
  setWindowTitle(QStringLiteral("Git History File Finder & Diff Viewer"));
  resize(1200, 750);
  setupUi();

  if (QScreen *screen = QGuiApplication::screenAt(QCursor::pos())) {
    const QRect available = screen->availableGeometry();
    move(available.center() - rect().center());
  }

  m_initializingTabs = true;
  const QStringList stored = m_store.load();
  for (const QString &repository : stored) {
    if (QFileInfo(repository).isDir()) {
      addRepositoryTab(repository, m_initialPattern);
    }
  }

  const QString explicitRepo =
      initialRepo.trimmed().isEmpty() ? QString() : GitQuery::findRepositoryRoot(initialRepo);
  if (!explicitRepo.isEmpty()) {
    addRepositoryTab(explicitRepo, m_initialPattern);
  } else if (openRepositories().isEmpty()) {
    const QString cwdRepo = GitQuery::findRepositoryRoot(QDir::currentPath());
    if (!cwdRepo.isEmpty()) {
      addRepositoryTab(cwdRepo, m_initialPattern);
    } else {
      openRepositoryTabDialog();
    }
  }

  m_initializingTabs = false;
  updateAggregateRepositoryLists();
  m_tabs->setCurrentIndex(0);
  updateShortcutScope();
  updateWindowTitle();
  persistOpenRepositories();
  DotfilesQt::UpdateNotice::attachTo(this, QStringLiteral("gitgui"));
}

GitGuiWindow::~GitGuiWindow() = default;

void GitGuiWindow::setupUi() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(6, 6, 6, 6);
  layout->setSpacing(0);

  m_tabs = new CommonUi::TabWidget(this);
  m_tabs->setObjectName(QStringLiteral("repositoryTabs"));
  m_tabs->tabBar()->setObjectName(QStringLiteral("repositoryTabBar"));
  m_tabs->setMovable(true);
  m_tabs->setCloseButtonsVisible(true);
  m_tabs->setAddTabButtonVisible(true);

  m_allRepositoriesView = new AllRepositoriesView(m_initialPattern, m_tabs);
  m_allRepositoriesView->setObjectName(QStringLiteral("allRepositoriesView"));
  const int allRepositoriesIndex =
      m_tabs->addTab(m_allRepositoriesView, QStringLiteral("All repositories"));
  m_tabs->setTabToolTip(allRepositoriesIndex,
                        QStringLiteral("Working-tree changes across open repositories"));

  // The history view is created only when its tab is first selected, so launch
  // loads nothing but the All repositories working-tree view.
  m_allHistoryContainer = new QWidget(m_tabs);
  m_allHistoryContainer->setObjectName(QStringLiteral("allHistoryContainer"));
  auto *historyLayout = new QVBoxLayout(m_allHistoryContainer);
  historyLayout->setContentsMargins(0, 0, 0, 0);
  const int allHistoryIndex =
      m_tabs->addTab(m_allHistoryContainer, QStringLiteral("All history"));
  m_tabs->setTabToolTip(allHistoryIndex,
                        QStringLiteral("Search history across open repositories"));
  m_tabs->tabBar()->setTabButton(allRepositoriesIndex, QTabBar::RightSide, nullptr);
  m_tabs->tabBar()->setTabButton(allHistoryIndex, QTabBar::RightSide, nullptr);

  layout->addWidget(m_tabs, 1);

  connect(m_tabs, &CommonUi::TabWidget::addTabRequested, this,
          &GitGuiWindow::openRepositoryTabDialog);
  connect(m_tabs, &QTabWidget::tabCloseRequested, this, &GitGuiWindow::closeTab);
  connect(m_tabs, &QTabWidget::currentChanged, this, &GitGuiWindow::onCurrentTabChanged);
  connect(m_tabs->tabBar(), &QTabBar::tabMoved, this,
          [this](int, int) {
            if (m_restoringFixedTabs) {
              return;
            }
            m_restoringFixedTabs = true;
            const int repositoriesIndex = m_tabs->indexOf(m_allRepositoriesView);
            if (repositoriesIndex != 0 && repositoriesIndex >= 0) {
              m_tabs->tabBar()->moveTab(repositoriesIndex, 0);
            }
            const int historyIndex = m_tabs->indexOf(m_allHistoryContainer);
            if (historyIndex != 1 && historyIndex >= 0) {
              m_tabs->tabBar()->moveTab(historyIndex, 1);
            }
            m_restoringFixedTabs = false;
            updateAggregateRepositoryLists();
            persistOpenRepositories();
          });
  connect(m_allRepositoriesView, &AllRepositoriesView::repositoryTabRequested, this,
          [this](const QString &root, const QString &path) {
            addRepositoryTab(root, path);
          });
  connect(m_allRepositoriesView, &AllRepositoriesView::unsavedChangesChanged, this,
          [this](bool) { refreshAggregateTabTitle(); });
}

void GitGuiWindow::wireRepositoryView(MainWindow *view) {
  connect(view, &MainWindow::repositoryChanged, this, [this, view](const QString &newRepoPath) {
    m_originUrlCache.remove(newRepoPath);
    const int index = m_tabs->indexOf(view);
    if (index >= 0) {
      m_tabs->setTabToolTip(index, QDir::toNativeSeparators(newRepoPath));
      refreshTabTitle(view);
    }
    if (!m_initializingTabs) {
      updateAggregateRepositoryLists();
    }
    persistOpenRepositories();
    updateWindowTitle();
  });
  connect(view, &MainWindow::unsavedChangesChanged, this,
          [this, view](bool) { refreshTabTitle(view); });
  connect(view, &MainWindow::repositoryWorkingTreeChanged, this,
          [this](const QString &root) {
            if (m_allRepositoriesView) {
              m_allRepositoriesView->refreshRepository(root);
            }
            if (m_allHistoryView) {
              m_allHistoryView->refreshRepository(root);
            }
          });
  connect(view, &MainWindow::repositoryHistoryChanged, this,
          [this](const QString &root) {
            if (m_allHistoryView) {
              m_allHistoryView->refreshRepository(root);
            }
            if (m_allRepositoriesView) {
              m_allRepositoriesView->refreshRepository(root);
            }
          });
  connect(view, &MainWindow::showAllRepositoryChangesRequested, this,
          [this]() { m_tabs->setCurrentWidget(m_allRepositoriesView); });
}

QWidget *GitGuiWindow::createRepositoryPlaceholder(const QString &repoPath,
                                                    const QString &pattern) {
  auto *placeholder = new QWidget(m_tabs);
  placeholder->setObjectName(QStringLiteral("repositoryPlaceholder"));
  placeholder->setProperty("repositoryRoot", repoPath);
  placeholder->setProperty("initialPattern", pattern);
  return placeholder;
}

void GitGuiWindow::ensureAllHistoryView() {
  if (m_allHistoryView || !m_allHistoryContainer) {
    return;
  }
  auto *view = new AllHistoryView(m_initialPattern, m_allHistoryContainer);
  view->setObjectName(QStringLiteral("allHistoryView"));
  if (QLayout *layout = m_allHistoryContainer->layout()) {
    layout->addWidget(view);
  }
  m_allHistoryView = view;
  connect(view, &AllHistoryView::repositoryTabRequested, this,
          [this](const QString &root, const QString &path) {
            addRepositoryTab(root, path);
          });
  connect(view, &AllHistoryView::seeAllRepositoryChangesRequested, this,
          [this]() { m_tabs->setCurrentWidget(m_allRepositoriesView); });
  view->setRepositories(openRepositories());
  view->show();
}

void GitGuiWindow::materializeRepositoryTab(int index) {
  if (!m_tabs || index < 2 || index >= m_tabs->count()) {
    return;
  }
  QWidget *placeholder = m_tabs->widget(index);
  if (!placeholder || qobject_cast<MainWindow *>(placeholder)) {
    return;
  }
  const QString root = placeholder->property("repositoryRoot").toString();
  if (root.isEmpty()) {
    return;
  }
  const QString pattern = placeholder->property("initialPattern").toString();
  auto *view = new MainWindow(root, pattern, m_tabs);
  wireRepositoryView(view);

  const bool wasCurrent = m_tabs->currentIndex() == index;
  const QString title = m_tabs->tabText(index);
  const QString toolTip = m_tabs->tabToolTip(index);
  {
    QSignalBlocker blocker(m_tabs);
    m_tabs->removeTab(index);
    const int newIndex = m_tabs->insertTab(index, view, title);
    m_tabs->setTabToolTip(newIndex, toolTip);
    if (wasCurrent) {
      m_tabs->setCurrentIndex(newIndex);
    }
  }
  placeholder->deleteLater();
  refreshTabTitle(view);
  updateShortcutScope();
}

void GitGuiWindow::onCurrentTabChanged(int index) {
  updateShortcutScope();
  if (m_initializingTabs || !m_tabs) {
    return;
  }
  QWidget *widget = m_tabs->widget(index);
  if (widget == m_allHistoryContainer) {
    ensureAllHistoryView();
  } else if (index >= 2 && widget && !qobject_cast<MainWindow *>(widget)) {
    materializeRepositoryTab(index);
  }
  updateShortcutScope();
  updateWindowTitle();
}

void GitGuiWindow::addRepositoryTab(const QString &repoPath, const QString &pattern) {
  const QString root = GitQuery::findRepositoryRoot(repoPath);
  if (root.isEmpty()) {
    return;
  }
  const QString effectivePattern = pattern.isEmpty() ? m_initialPattern : pattern;

  const int existing = indexOfRepository(root);
  if (existing >= 0) {
    m_tabs->setCurrentIndex(existing);
    if (!pattern.isEmpty()) {
      if (MainWindow *view = tabAt(existing)) {
        view->setSearchQuery(pattern);
      }
    }
    return;
  }

  if (m_initializingTabs) {
    QWidget *placeholder = createRepositoryPlaceholder(root, effectivePattern);
    const int index = m_tabs->addTab(placeholder, QFileInfo(root).fileName());
    m_tabs->setTabToolTip(index, QDir::toNativeSeparators(root));
    return;
  }

  auto *view = new MainWindow(root, effectivePattern, m_tabs);
  wireRepositoryView(view);
  const int index = m_tabs->addTab(view, QFileInfo(root).fileName());
  m_tabs->setTabToolTip(index, QDir::toNativeSeparators(root));
  m_tabs->setCurrentIndex(index);
  updateShortcutScope();
  updateAggregateRepositoryLists();
  persistOpenRepositories();
  updateWindowTitle();
}

void GitGuiWindow::updateShortcutScope() {
  const int current = currentIndex();
  if (m_allRepositoriesView) {
    const bool active = (current == 0);
    for (QShortcut *shortcut : m_allRepositoriesView->findChildren<QShortcut *>()) {
      shortcut->setEnabled(active);
    }
  }
  if (m_allHistoryView) {
    const bool active = (current == 1);
    for (QShortcut *shortcut : m_allHistoryView->findChildren<QShortcut *>()) {
      shortcut->setEnabled(active);
    }
  }
  for (int index = 2; index < tabCount(); ++index) {
    QWidget *widget = m_tabs ? m_tabs->widget(index) : nullptr;
    MainWindow *view = qobject_cast<MainWindow *>(widget);
    if (!view) {
      continue;
    }
    const bool active = index == current;
    for (QShortcut *shortcut : view->findChildren<QShortcut *>()) {
      shortcut->setEnabled(active);
    }
  }
}

int GitGuiWindow::tabCount() const {
  return m_tabs ? m_tabs->count() : 0;
}

int GitGuiWindow::currentIndex() const {
  return m_tabs ? m_tabs->currentIndex() : -1;
}

MainWindow *GitGuiWindow::tabAt(int index) {
  if (!m_tabs || index < 2 || index >= m_tabs->count()) {
    return nullptr;
  }
  QWidget *widget = m_tabs->widget(index);
  if (auto *view = qobject_cast<MainWindow *>(widget)) {
    return view;
  }
  materializeRepositoryTab(index);
  return qobject_cast<MainWindow *>(m_tabs->widget(index));
}

void GitGuiWindow::refreshTabTitle(MainWindow *view) {
  if (!m_tabs || !view) {
    return;
  }
  const int index = m_tabs->indexOf(view);
  if (index < 0) {
    return;
  }
  const QString name = QFileInfo(view->repositoryPath()).fileName();
  m_tabs->setTabText(index, view->hasUnsavedChanges() ? QStringLiteral("* %1").arg(name) : name);
  updateWindowTitle();
}

void GitGuiWindow::refreshAggregateTabTitle() {
  if (!m_tabs || !m_allRepositoriesView) {
    return;
  }
  const int index = m_tabs->indexOf(m_allRepositoriesView);
  if (index >= 0) {
    m_tabs->setTabText(index, m_allRepositoriesView->unsavedEditors().isEmpty()
                                  ? QStringLiteral("All repositories")
                                  : QStringLiteral("* All repositories"));
    updateWindowTitle();
  }
}

bool GitGuiWindow::confirmCloseTab(int index) {
  if (!m_tabs || index < 2 || index >= m_tabs->count()) {
    return true;
  }
  if (!confirmAggregateEditors(repositoryPathForTab(index))) {
    return false;
  }
  MainWindow *view = qobject_cast<MainWindow *>(m_tabs->widget(index));
  if (!view) {
    // A restored placeholder has no loaded buffer to save, so closing it never
    // materializes the repository view.
    return true;
  }
  if (!view->hasUnsavedChanges()) {
    return true;
  }

  m_tabs->setCurrentIndex(index);
  const QString fileName = QFileInfo(view->unsavedFilePath()).fileName();
  const CommonUi::UnsavedChangesChoice choice = CommonUi::promptUnsavedChanges(
      this, QStringLiteral("\u201c%1\u201d has unsaved changes.").arg(fileName));
  switch (choice) {
  case CommonUi::UnsavedChangesChoice::Save:
    return view->saveUnsavedChanges();
  case CommonUi::UnsavedChangesChoice::Discard:
    view->discardUnsavedChanges();
    return true;
  case CommonUi::UnsavedChangesChoice::Cancel:
    break;
  }
  return false;
}

bool GitGuiWindow::confirmAggregateEditors(const QString &repositoryRoot) {
  if (!m_allRepositoriesView) {
    return true;
  }
  for (FileEditorPane *pane : m_allRepositoriesView->unsavedEditors(repositoryRoot)) {
    const QString fileName = QFileInfo(pane->filePath()).fileName();
    const CommonUi::UnsavedChangesChoice choice = CommonUi::promptUnsavedChanges(
        this, QStringLiteral("\u201c%1\u201d has unsaved changes in All repositories.")
                  .arg(fileName));
    switch (choice) {
    case CommonUi::UnsavedChangesChoice::Save:
      if (!pane->save()) {
        return false;
      }
      break;
    case CommonUi::UnsavedChangesChoice::Discard:
      pane->discardUnsavedChanges();
      break;
    case CommonUi::UnsavedChangesChoice::Cancel:
      return false;
    }
  }
  return true;
}

void GitGuiWindow::closeEvent(QCloseEvent *event) {
  if (!confirmAggregateEditors()) {
    event->ignore();
    return;
  }
  for (int index = 2; index < tabCount(); ++index) {
    if (!confirmCloseTab(index)) {
      event->ignore();
      return;
    }
  }
  QWidget::closeEvent(event);
}

void GitGuiWindow::writeRecoveryDrafts() {
  if (m_allRepositoriesView) {
    m_allRepositoriesView->writeRecoveryDrafts();
  }
  for (int index = 2; index < tabCount(); ++index) {
    if (MainWindow *view = qobject_cast<MainWindow *>(m_tabs->widget(index))) {
      view->writeRecoveryDrafts();
    }
  }
}

void GitGuiWindow::closeTab(int index) {
  if (!m_tabs || index < 2 || index >= m_tabs->count()) {
    return;
  }

  QWidget *tab = m_tabs->widget(index);
  if (!confirmCloseTab(index)) {
    return;
  }

  const int currentIndex = m_tabs->indexOf(tab);
  if (currentIndex < 0) {
    return;
  }

  m_tabs->removeTab(currentIndex);
  if (tab) {
    tab->deleteLater();
  }
  updateShortcutScope();
  updateAggregateRepositoryLists();
  persistOpenRepositories();
  updateWindowTitle();
}

QStringList GitGuiWindow::openRepositories() const {
  QStringList repositories;
  if (!m_tabs) {
    return repositories;
  }
  for (int index = 2; index < m_tabs->count(); ++index) {
    const QString root = repositoryPathForTab(index);
    if (!root.isEmpty() && !repositories.contains(root)) {
      repositories.append(root);
    }
  }
  return repositories;
}

QString GitGuiWindow::repositoryPathForTab(int index) const {
  if (!m_tabs || index < 2 || index >= m_tabs->count()) {
    return QString();
  }
  QWidget *widget = m_tabs->widget(index);
  if (auto *view = qobject_cast<MainWindow *>(widget)) {
    return view->repositoryPath();
  }
  return widget ? widget->property("repositoryRoot").toString() : QString();
}

int GitGuiWindow::indexOfRepository(const QString &repoPath) const {
  if (!m_tabs) {
    return -1;
  }
  const QString canonical = canonicalRepositoryPath(repoPath);
  if (canonical.isEmpty()) {
    return -1;
  }
  for (int index = 2; index < m_tabs->count(); ++index) {
    const QString existing = canonicalRepositoryPath(repositoryPathForTab(index));
    if (!existing.isEmpty() && existing == canonical) {
      return index;
    }
  }
  return -1;
}

void GitGuiWindow::openRepositoryTabDialog() {
  QStringList recent = m_store.load();
  for (const QString &repository : RepoHistory().load()) {
    if (!recent.contains(repository)) {
      recent.append(repository);
    }
  }

  bool accepted = false;
  const QString chosen = RepoPickerDialog::pickRepository(recent, this, &accepted);
  if (accepted && !chosen.isEmpty()) {
    addRepositoryTab(chosen, m_initialPattern);
  }
}

void GitGuiWindow::persistOpenRepositories() {
  m_store.save(openRepositories());
}

void GitGuiWindow::updateAggregateRepositoryLists() {
  const QStringList repositories = openRepositories();
  if (m_allRepositoriesView) {
    m_allRepositoriesView->setRepositories(repositories);
  }
  if (m_allHistoryView) {
    m_allHistoryView->setRepositories(repositories);
  }
}

QString GitGuiWindow::repositoryTitle(const QString &repoPath) const {
  if (repoPath.isEmpty()) {
    return QString();
  }
  auto found = m_originUrlCache.constFind(repoPath);
  if (found != m_originUrlCache.constEnd()) {
    return found.value();
  }
  QString remote = GitQuery::remoteOriginUrl(repoPath);
  if (remote.isEmpty()) {
    remote = QDir::toNativeSeparators(repoPath);
  }
  m_originUrlCache.insert(repoPath, remote);
  return remote;
}

void GitGuiWindow::updateWindowTitle() {
  const int index = currentIndex();
  if (index < 0 || !m_tabs) {
    setWindowTitle(QStringLiteral("Git History File Finder & Diff Viewer"));
    return;
  }
  if (index == 0) {
    setWindowTitle(m_tabs->tabText(0));
    return;
  }
  if (index == 1) {
    setWindowTitle(m_tabs->tabText(1));
    return;
  }
  const QString repoPath = repositoryPathForTab(index);
  MainWindow *view = qobject_cast<MainWindow *>(m_tabs->widget(index));
  const bool dirty = view ? view->hasUnsavedChanges()
                          : m_tabs->tabText(index).startsWith(QLatin1String("* "));

  QString title = repositoryTitle(repoPath);
  if (title.isEmpty()) {
    title = m_tabs->tabText(index);
  }
  if (dirty && !title.startsWith(QLatin1String("* "))) {
    title = QStringLiteral("* %1").arg(title);
  }
  setWindowTitle(title);
}

void GitGuiWindow::activateWithPayload(const QString &payload) {
  CommonUi::SingleInstance::activateWindow(this);

  const QString trimmed = payload.trimmed();
  if (!trimmed.isEmpty() && QFileInfo::exists(trimmed)) {
    const QString root = GitQuery::findRepositoryRoot(trimmed);
    if (!root.isEmpty()) {
      addRepositoryTab(root, m_initialPattern);
      return;
    }
  }

  if (MainWindow *view = tabAt(currentIndex())) {
    view->activateWithPayload(trimmed);
  } else if (m_tabs && m_tabs->currentWidget() == m_allHistoryContainer) {
    ensureAllHistoryView();
    if (m_allHistoryView) {
      m_allHistoryView->activateWithPayload(trimmed);
    }
  } else if (m_allRepositoriesView) {
    m_allRepositoriesView->setSearchText(trimmed);
  }
}
