// Prompter's repository tabs and their persisted open order.
#include "prompter_window.h"

#include "main_window.h"

#include <common-qt/json_store.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonValue>
#include <QTabBar>

namespace Prompter {
namespace {
QStringList storedRepositories() {
  QStringList paths;
  for (const QJsonValue &value : CommonUi::JsonStore::readArray(
           CommonUi::JsonStore::cachePath(QStringLiteral("prompter"),
                                          QStringLiteral("open_repositories.json")))) {
    if (value.isString() && QFileInfo(value.toString()).isDir() &&
        !paths.contains(value.toString())) {
      paths.append(value.toString());
    }
  }
  return paths;
}
} // namespace

PrompterWindow::PrompterWindow(const QString &initialDirectory, QWidget *parent)
    : QMainWindow(parent) {
  setWindowTitle(QStringLiteral("LLM Patch Prompter"));
  resize(1280, 900);
  auto *central = new QWidget(this);
  auto *layout = new QVBoxLayout(central);
  layout->setContentsMargins(6, 6, 6, 6);
  layout->setSpacing(0);

  tabs_ = new CommonUi::TabWidget(central);
  tabs_->setObjectName(QStringLiteral("repositoryTabs"));
  tabs_->tabBar()->setObjectName(QStringLiteral("repositoryTabBar"));
  tabs_->setMovable(true);
  tabs_->setCloseButtonsVisible(true);
  tabs_->setAddTabButtonVisible(true);
  layout->addWidget(tabs_);
  setCentralWidget(central);
  connect(tabs_, &CommonUi::TabWidget::addTabRequested, this, &PrompterWindow::openRepository);
  connect(tabs_, &QTabWidget::tabCloseRequested, this, &PrompterWindow::closeTab);
  connect(tabs_->tabBar(), &QTabBar::tabMoved, this, &PrompterWindow::persistTabs);
  connect(tabs_, &QTabWidget::currentChanged, this, &PrompterWindow::persistTabs);

  for (const QString &directory : storedRepositories()) {
    addRepositoryTab(directory);
  }
  if (!initialDirectory.trimmed().isEmpty()) {
    addRepositoryTab(initialDirectory);
  } else if (tabs_->count() == 0) {
    addRepositoryTab(QDir::currentPath());
  }
  persistTabs();
}

void PrompterWindow::addRepositoryTab(const QString &directory) {
  const QFileInfo info(directory);
  if (!info.isDir()) {
    return;
  }
  const QString path = info.canonicalFilePath().isEmpty() ? info.absoluteFilePath()
                                                         : info.canonicalFilePath();
  for (int index = 0; index < tabs_->count(); ++index) {
    auto *view = qobject_cast<MainWindow *>(tabs_->widget(index));
    if (view && QFileInfo(view->repositoryPath()).canonicalFilePath() == path) {
      tabs_->setCurrentIndex(index);
      return;
    }
  }
  auto *view = new MainWindow(path, tabs_);
  view->setProperty("repositoryPath", path);
  const int index = tabs_->addTab(view, info.fileName().isEmpty() ? path : info.fileName());
  tabs_->setTabToolTip(index, QDir::toNativeSeparators(path));
  connect(view, &MainWindow::repositoryPathChanged, this, [this, view](const QString &updated) {
    const QFileInfo updatedInfo(updated);
    if (!updatedInfo.isDir()) {
      return;
    }
    const QString canonical = updatedInfo.canonicalFilePath().isEmpty()
                                  ? updatedInfo.absoluteFilePath()
                                  : updatedInfo.canonicalFilePath();
    const int tabIndex = tabs_->indexOf(view);
    if (tabIndex < 0) {
      return;
    }
    view->setProperty("repositoryPath", canonical);
    const QString label = updatedInfo.fileName().isEmpty() ? canonical : updatedInfo.fileName();
    tabs_->setTabText(tabIndex, label);
    tabs_->setTabToolTip(tabIndex, QDir::toNativeSeparators(canonical));
    persistTabs();
  });
  tabs_->setCurrentIndex(index);
  persistTabs();
}

void PrompterWindow::openRepository() {
  const QString selected = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Open repository"), QDir::currentPath());
  if (!selected.isEmpty()) {
    addRepositoryTab(selected);
  }
}

void PrompterWindow::closeTab(int index) {
  if (index < 0 || index >= tabs_->count()) {
    return;
  }
  QWidget *tab = tabs_->widget(index);
  tabs_->removeTab(index);
  tab->deleteLater();
  if (tabs_->count() == 0) {
    close();
  }
  persistTabs();
}

void PrompterWindow::persistTabs() {
  QStringList paths;
  for (int index = 0; index < tabs_->count(); ++index) {
    if (QWidget *tab = tabs_->widget(index)) {
      const QString path = tab->property("repositoryPath").toString();
      if (!path.isEmpty() && !paths.contains(path)) {
        paths.append(path);
      }
    }
  }
  CommonUi::JsonStore::writeArray(
      CommonUi::JsonStore::cachePath(QStringLiteral("prompter"),
                                     QStringLiteral("open_repositories.json")),
      QJsonArray::fromStringList(paths));
}
} // namespace Prompter
