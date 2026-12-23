#include "mainwindow.h"

#include "fileeditorpane.h"

#include <common-qt/ui.h>
#include <common-qt/code.h>
#include <common-qt/widgets.h>

#include <QStackedWidget>
#include <QTabBar>


void MainWindow::showCommitContentTabs(const QList<GitItem> &items) {
  if (!m_commitContent || !m_fileTabs) {
    return;
  }
  if (m_commitFilesLabel) {
    m_commitFilesLabel->setText(m_coalesceByCommit ? QStringLiteral("Files in this commit")
                                                   : QStringLiteral("Files in the selection"));
  }
  rebuildCommitFileList(items);
  if (m_fileTabs->count() == 0) {
    addFileTab(items.isEmpty() ? nullptr : &items.first());
  }
  m_commitContent->show();
  QWidget *tab = currentFileTab();
  m_copyContentBtn->setEnabled(tab && m_fileTabStates.value(tab).hasItem);
  updateEditorChrome();
}

void MainWindow::hideCommitContentTabs() {
  if (m_commitContent) {
    m_commitContent->hide();
  }
  if (m_commitFileList) {
    m_commitFileList->clear();
  }
  m_commitFileItems.clear();
  // The tabs themselves stay: only their host is hidden, so returning to this
  // mode brings the opened files back.
}

QWidget *MainWindow::currentFileTab() const {
  return m_fileTabs ? m_fileTabs->currentWidget() : nullptr;
}

FileEditorPane *MainWindow::activeEditorPane() const {
  if (m_viewMode == ViewMode::Edit) {
    return m_editorPane;
  }
  if (m_viewMode != ViewMode::Content) {
    return nullptr;
  }
  QWidget *page = currentFileTab();
  if (!page) {
    return nullptr;
  }
  const auto state = m_fileTabStates.constFind(page);
  return state != m_fileTabStates.constEnd() ? state->editorPane : nullptr;
}

CommonUi::CodeTextEdit *MainWindow::activeTabEditor() const {
  if (FileEditorPane *pane = activeEditorPane(); pane && m_viewMode == ViewMode::Content) {
    return pane->editor();
  }
  QWidget *page = currentFileTab();
  if (!page) {
    return nullptr;
  }
  return page->findChild<CommonUi::CodeTextEdit *>(QStringLiteral("fileTabEditor"));
}

bool MainWindow::tabEditorKeepsBuffer(const FileEditorPane *pane) const {
  return paneKeepsBuffer(pane);
}

void MainWindow::updateFileTabTitle(QWidget *page) {
  if (!m_fileTabs || !page) {
    return;
  }
  const int index = m_fileTabs->indexOf(page);
  if (index < 0) {
    return;
  }
  const auto state = m_fileTabStates.constFind(page);
  if (state == m_fileTabStates.constEnd() || !state->hasItem) {
    m_fileTabs->setTabText(index, QStringLiteral("New tab"));
    m_fileTabs->setTabToolTip(index, QStringLiteral("Empty tab: pick a file from the list"));
    return;
  }

  const GitItem &item = state->item;
  const QString fileName = QFileInfo(item.filePath).fileName();
  m_fileTabs->setTabText(index, tabEditorKeepsBuffer(state->editorPane)
                                    ? QStringLiteral("* %1").arg(fileName)
                                    : fileName);
  m_fileTabs->setTabToolTip(
      index, item.workingTree
                 ? QStringLiteral("%1\nNot committed yet").arg(item.filePath)
                 : QStringLiteral("%1\nCommit %2").arg(item.filePath, item.commitAbbrev));
}

void MainWindow::updateEditorChrome() {
  FileEditorPane *pane = activeEditorPane();
  if (m_historyBtn) {
    m_historyBtn->setVisible(pane != nullptr);
    m_historyBtn->setChecked(pane && pane->historyVisible());
  }
  if (!m_editFileBtn) {
    return;
  }
  if (m_viewMode == ViewMode::Content) {
    m_editFileBtn->hide();
    return;
  }
  m_editFileBtn->show();
  m_editFileBtn->setText(m_viewMode == ViewMode::Edit
                             ? (pane && pane->isDirty() ? QStringLiteral("Editing (unsaved)")
                                                        : QStringLiteral("Close editor"))
                             : QStringLiteral("Edit file"));
  m_editFileBtn->setToolTip(m_viewMode == ViewMode::Edit
                                ? QStringLiteral("Close the editor and show changes")
                                : QStringLiteral("Open the selected file in the editable view "
                                                 "(Ctrl+E)"));
}

QWidget *MainWindow::addFileTab(const GitItem *item) {
  if (!m_fileTabs) {
    return nullptr;
  }

  auto *page = new QWidget(m_fileTabs);
  page->setObjectName(QStringLiteral("fileTabPage"));
  auto *pageLayout = new QVBoxLayout(page);
  pageLayout->setContentsMargins(4, 4, 4, 4);
  pageLayout->setSpacing(0);

  auto *stack = new QStackedWidget(page);
  stack->setObjectName(QStringLiteral("fileTabStack"));
  pageLayout->addWidget(stack);

  auto *pane = new FileEditorPane(stack);
  pane->setObjectName(QStringLiteral("fileTabEditorPane"));
  pane->editor()->setObjectName(QStringLiteral("fileTabEditor"));
  pane->editor()->setLineWrapMode(QPlainTextEdit::NoWrap);
  stack->addWidget(pane);

  FileTabState state;
  // A new tab starts empty, carrying the selection the user is looking at; a
  // later change of the left selection only belongs to the active tab.
  state.selection = selectedRowKeys();
  state.stack = stack;
  state.editorPane = pane;
  if (item) {
    state.item = *item;
    state.hasItem = true;
  }
  m_fileTabStates.insert(page, state);

  connect(pane, &FileEditorPane::statusMessage, this,
          [this](const QString &message) { m_statusMessage->setText(message); });
  connect(pane, &FileEditorPane::dirtyChanged, this, [this, page](bool) {
    updateDirtyRowIndicators();
    updateFileTabTitle(page);
    updateEditorChrome();
    emit unsavedChangesChanged(hasUnsavedChanges());
  });
  connect(pane, &FileEditorPane::unsavedStateChanged, this, [this, page](bool unsaved) {
    updateDirtyRowIndicators();
    updateFileTabTitle(page);
    emit unsavedChangesChanged(unsaved);
  });
  connect(pane, &FileEditorPane::historyVisibleChanged, this, [this, page](bool visible) {
    if (currentFileTab() == page && activeEditorPane() == m_fileTabStates.value(page).editorPane) {
      m_historyBtn->setChecked(visible);
    }
  });

  const int index = m_fileTabs->addTab(page, QStringLiteral("New tab"));
  m_fileTabs->setCurrentIndex(index);
  loadFileTab(page);
  return page;
}

void MainWindow::loadFileTab(QWidget *page) {
  if (!page) {
    return;
  }
  auto state = m_fileTabStates.find(page);
  if (state == m_fileTabStates.end()) {
    return;
  }
  FileEditorPane *pane = state->editorPane;
  if (!pane) {
    return;
  }

  if (!state->hasItem) {
    if (!tabEditorKeepsBuffer(pane)) {
      pane->clear(QStringLiteral("Select a file from the list to open it here."));
      state->loadedCommitHash.clear();
      state->loadedWorkingTree = false;
    }
    updateFileTabTitle(page);
    return;
  }

  const GitItem &item = state->item;
  const QString absolute =
      QFileInfo(m_repoPath + QLatin1Char('/') + item.filePath).absoluteFilePath();
  const bool sameVersion = pane->filePath() == absolute &&
                           state->loadedWorkingTree == item.workingTree &&
                           (item.workingTree || state->loadedCommitHash == item.commitHash);
  if (sameVersion) {
    updateFileTabTitle(page);
    return;
  }
  if (tabEditorKeepsBuffer(pane)) {
    m_statusMessage->setText(
        QStringLiteral("Unsaved changes in %1. Save or revert before opening another file.")
            .arg(QFileInfo(pane->filePath()).fileName()));
    return;
  }
  QString error;
  bool opened = false;
  if (item.workingTree && QFileInfo(absolute).isFile()) {
    opened = pane->openFile(absolute, &error);
  } else {
    QString text = GitQuery::getFileContent(m_repoPath, item, &error);
    if (error.isEmpty()) {
      opened = pane->openHistoricalContent(absolute, text, &error);
    }
  }
  if (opened) {
    state->loadedCommitHash = item.commitHash;
    state->loadedWorkingTree = item.workingTree;
  } else {
    pane->clear(error);
    m_statusMessage->setText(error);
  }
  updateFileTabTitle(page);
}

void MainWindow::toggleTabEditor() {
  QWidget *page = currentFileTab();
  if (!page) {
    page = addFileTab(nullptr);
  }
  if (!page) {
    return;
  }
  const auto state = m_fileTabStates.constFind(page);
  if (state == m_fileTabStates.constEnd() || !state->editorPane) {
    return;
  }
  state->editorPane->editor()->setFocus();
}

void MainWindow::openFileInActiveTab(const GitItem &item) {
  QWidget *page = currentFileTab();
  if (!page || !m_fileTabStates.contains(page)) {
    addFileTab(&item);
    return;
  }

  FileTabState &state = m_fileTabStates[page];
  // A hidden editor can still own unsaved work. Switching the tab to another
  // file would leave that buffer attached to a title that no longer describes
  // it, so the switch waits for the user to save, revert or close the editor.
  if (tabEditorKeepsBuffer(state.editorPane) && state.hasItem &&
      state.item.filePath != item.filePath) {
    m_statusMessage->setText(
        QStringLiteral("Unsaved changes in %1. Save or close the editor before opening another "
                       "file.")
            .arg(QFileInfo(state.editorPane->filePath()).fileName()));
    return;
  }
  state.item = item;
  state.hasItem = true;
  // The file belongs to the commit the tab was showing; keep the selection the
  // user has now, so a tab switch later comes back to it.
  state.selection = selectedRowKeys();
  loadFileTab(page);
  m_copyContentBtn->setEnabled(true);
  updateEditorChrome();
}

void MainWindow::closeFileTab(int index) {
  if (!m_fileTabs || index < 0 || index >= m_fileTabs->count()) {
    return;
  }
  QWidget *page = m_fileTabs->widget(index);
  auto state = m_fileTabStates.find(page);
  if (state != m_fileTabStates.end() && tabEditorKeepsBuffer(state->editorPane)) {
    FileEditorPane *pane = state->editorPane;
    const QString fileName = QFileInfo(pane->filePath()).fileName();
    const CommonUi::UnsavedChangesChoice choice = CommonUi::promptUnsavedChanges(
        this, QStringLiteral("\u201c%1\u201d has unsaved changes.").arg(fileName));
    switch (choice) {
    case CommonUi::UnsavedChangesChoice::Save:
      if (!pane->save()) {
        return;
      }
      break;
    case CommonUi::UnsavedChangesChoice::Discard:
      pane->discardUnsavedChanges();
      break;
    case CommonUi::UnsavedChangesChoice::Cancel:
      return;
    }
  }

  m_fileTabs->removeTab(index);
  m_fileTabStates.remove(page);
  if (page) {
    page->deleteLater();
  }
  updateEditorChrome();
  updateDirtyRowIndicators();
  emit unsavedChangesChanged(hasUnsavedChanges());
}

QList<MainWindow::RowSelectionKey> MainWindow::selectedRowKeys() const {
  QList<RowSelectionKey> keys;
  if (!m_listView || !m_listView->selectionModel()) {
    return keys;
  }
  const QModelIndexList rows = m_listView->selectionModel()->selectedRows();
  for (const QModelIndex &index : rows) {
    const int row = index.row();
    if (m_coalesceByCommit) {
      if (row < 0 || row >= m_commitGroups.size()) {
        continue;
      }
      const GitCommitGroup &group = m_commitGroups.at(row);
      keys.append({group.commitHash, QString(), group.workingTree});
    } else {
      if (row < 0 || row >= m_currentItems.size()) {
        continue;
      }
      const GitItem &item = m_currentItems.at(row);
      keys.append({item.commitHash, item.filePath, item.workingTree});
    }
  }
  return keys;
}

bool MainWindow::applyRowSelection(const QList<RowSelectionKey> &keys) {
  if (keys.isEmpty() || !m_listView || !m_listView->selectionModel()) {
    return false;
  }

  QItemSelection selection;
  QModelIndex first;
  const int rows = listEntryCount();
  for (int row = 0; row < rows; ++row) {
    bool matches = false;
    if (m_coalesceByCommit) {
      const GitCommitGroup &group = m_commitGroups.at(row);
      for (const RowSelectionKey &key : keys) {
        if (key.filePath.isEmpty() && key.workingTree == group.workingTree &&
            key.commitHash == group.commitHash) {
          matches = true;
          break;
        }
      }
    } else {
      const GitItem &item = m_currentItems.at(row);
      for (const RowSelectionKey &key : keys) {
        if (key.workingTree == item.workingTree && key.commitHash == item.commitHash &&
            key.filePath == item.filePath) {
          matches = true;
          break;
        }
      }
    }
    if (!matches) {
      continue;
    }
    const QModelIndex index = m_listModel.index(row, 0);
    selection.select(index, index);
    if (!first.isValid()) {
      first = index;
    }
  }

  if (selection.isEmpty()) {
    // The results changed under the remembered selection (a new search); leave
    // whatever the list has selected now.
    return false;
  }
  // The current row moves with NoUpdate on purpose: setCurrentIndex() would
  // apply the view's selection command and collapse a multi-row memory down to
  // that one row.
  if (first.isValid()) {
    m_listView->selectionModel()->setCurrentIndex(first, QItemSelectionModel::NoUpdate);
  }
  m_listView->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect |
                                                      QItemSelectionModel::Rows);
  return true;
}

void MainWindow::storeActiveTabSelection() {
  // Only the tabbed content view is a per-tab navigation context; selections
  // made in diff or edit mode are not the tabs' to remember.
  if (m_restoringTabSelection || m_viewMode != ViewMode::Content) {
    return;
  }
  QWidget *page = currentFileTab();
  if (!page || !m_fileTabStates.contains(page)) {
    return;
  }
  m_fileTabStates[page].selection = selectedRowKeys();
}

void MainWindow::restoreActiveTabSelection() {
  QWidget *page = currentFileTab();
  if (!page) {
    return;
  }
  const auto state = m_fileTabStates.constFind(page);
  if (state == m_fileTabStates.constEnd() || state->selection.isEmpty()) {
    return;
  }
  m_restoringTabSelection = true;
  applyRowSelection(state->selection);
  m_restoringTabSelection = false;
}
