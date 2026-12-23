#include "mainwindow.h"
#include "search_delegate.h"
#include "search_file_actions.h"
#include "search_model.h"
#include "settings_dialog.h"

#include <common-qt/file_preview_pane.h>
#include <common-qt/in_app_toast.h>
#include <common-qt/issue_log.h>
#include <common-qt/issues_dialog.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>
#include <dotfiles-qt/update_notice.h>

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QFileInfo>
#include <QItemSelection>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QMimeData>
#include <QScreen>
#include <QSet>
#include <QUrl>

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
  setWindowTitle(QStringLiteral("Everything Search"));
  resize(1240, 720);

  m_issueLog = new CommonUi::IssueLog(this);
  m_searchController = new SearchController(this);
  setupUi();
  connect(m_issueLog, &CommonUi::IssueLog::changed, this, &MainWindow::updateIssueIndicator);
  updateIssueIndicator();
  setupShortcuts();

  if (QScreen *screen = QGuiApplication::screenAt(QCursor::pos())) {
    const QRect available = screen->availableGeometry();
    move(available.center() - rect().center());
  }

  checkSystemWarnings();
  triggerSearch();
  DotfilesQt::UpdateNotice::attachTo(this,
                                     QStringLiteral("everything-search-gui"));
}

void MainWindow::activateExisting() {
  CommonUi::SingleInstance::activateWindow(this);
  m_searchEdit->setFocus();
  m_searchEdit->selectAll();
}

void MainWindow::checkSystemWarnings() {
  QStringList warnings;
  if (m_searchController->indexIsStale()) {
    warnings.append(QStringLiteral("HDD index is stale. Click 'Rebuild Index'."));
  }
  if (!warnings.isEmpty()) {
    m_warningBar->setText(warnings.join(QStringLiteral(" | ")));
    m_warningNotice->show();
  } else {
    m_warningNotice->hide();
  }
}

void MainWindow::updateIssueIndicator() {
  if (!m_issueButton || !m_issueLog) {
    return;
  }
  if (m_issueLog->isEmpty()) {
    m_issueButton->hide();
    return;
  }

  QStringList counts;
  const int errors = m_issueLog->errorCount();
  const int warnings = m_issueLog->warningCount();
  if (errors > 0) {
    counts.append(QStringLiteral("%1 error%2").arg(errors).arg(errors == 1 ? "" : "s"));
  }
  if (warnings > 0) {
    counts.append(QStringLiteral("%1 warning%2").arg(warnings).arg(warnings == 1 ? "" : "s"));
  }
  const QString description = counts.join(QStringLiteral(", "));
  m_issueButton->setIcon(CommonUi::issueSeverityIcon(m_issueLog->highestSeverity()));
  m_issueButton->setToolTip(
      QStringLiteral("Index issues: %1 — click for details").arg(description));
  m_issueButton->setAccessibleName(QStringLiteral("Index issues: %1").arg(description));
  m_issueButton->show();
}

void MainWindow::showIssuesDialog() {
  if (!m_issueLog || m_issueLog->isEmpty()) {
    return;
  }
  CommonUi::IssuesDialog dialog(m_issueLog, this);
  dialog.exec();
}

void MainWindow::triggerSearch() {
  // Remember only queries the user settled on, like the idle delay in the GTK app.
  if (m_searchEdit->text().trimmed().isEmpty()) {
    m_historyTimer->stop();
  } else {
    m_historyTimer->start();
  }

  bool ok = false;
  const uint32_t limit = m_limitEdit->text().toUInt(&ok);

  SearchController::SearchOptions options;
  options.query = m_searchEdit->text().trimmed();
  options.fuzzy = m_fuzzyCheck->isChecked();
  options.caseSensitive = m_caseCheck->isChecked();
  options.foldersOnly = m_foldersOnlyCheck->isChecked();
  options.backend = m_backendCombo->currentIndex();
  options.limit = ok ? limit : 1000;

  checkSystemWarnings();
  m_statusLabel->setText(QStringLiteral("Searching…"));
  m_userMovedSelection = false;
  m_searchController->startSearch(options);
}

void MainWindow::onSelectionChanged() {
  const QModelIndex idx = m_tableView->currentIndex();
  if (!idx.isValid()) {
    m_previewPane->clear();
    return;
  }
  const auto *item = m_model->itemAt(idx.row());
  if (!item) {
    return;
  }
  if (!item->hasLosslessUtf8Display()) {
    m_previewPane->clear();
    return;
  }
  if (item->isDir) {
    m_previewPane->showDirectory(item->fullPath);
  } else {
    m_previewPane->showFile(item->fullPath);
  }
}

void MainWindow::openItem(const SearchResultItem &item) {
  if (m_historyTimer && m_historyTimer->isActive()) {
    m_historyTimer->stop();
    rememberQuery(m_searchEdit->text());
  }
  if (item.hasLosslessUtf8Display()) {
    CommonUi::ShellActions::openFile(item.fullPath);
  } else {
    QDesktopServices::openUrl(fileUrlForPathBytes(item.pathIdentity()));
  }
}

void MainWindow::openSelected() {
  const QModelIndex idx = m_tableView->currentIndex();
  if (!idx.isValid())
    return;
  const auto *item = m_model->itemAt(idx.row());
  if (item) {
    openItem(*item);
  }
}

void MainWindow::openSelectedWith() {
  const QModelIndex idx = m_tableView->currentIndex();
  if (!idx.isValid())
    return;
  const auto *item = m_model->itemAt(idx.row());
  if (!item)
    return;

  if (!item->hasLosslessUtf8Display()) {
    m_statusLabel->setText(QStringLiteral("Open With is unavailable for a path that is not valid UTF-8."));
    return;
  }

  if (!CommonUi::ShellActions::openWithDialog(item->fullPath, this)) {
    CommonUi::ShellActions::openFile(item->fullPath);
  }
}

void MainWindow::showQueryHistory() {
  // Re-read the settings: the history grows while the app runs, and the list
  // loaded at startup is not the only one to offer.
  m_searchEdit->setHistoryEntries(m_searchController->queryHistory());
  m_searchEdit->toggleHistoryCompletions();
}

void MainWindow::rememberQuery(const QString &query) {
  if (query.trimmed().isEmpty()) {
    return;
  }

  QString error;
  if (!m_searchController->rememberQuery(query, &error)) {
    m_statusLabel->setText(QStringLiteral("Could not save search history: %1").arg(error));
    return;
  }

  // Keep the suggestions in step with what was just stored.
  m_searchEdit->setHistoryEntries(m_searchController->queryHistory());
}

void MainWindow::openSelectedContainingFolder() {
  const QModelIndex idx = m_tableView->currentIndex();
  if (!idx.isValid())
    return;
  const auto *item = m_model->itemAt(idx.row());
  if (item) {
    if (item->hasLosslessUtf8Display()) {
      CommonUi::ShellActions::revealInFileManager(item->fullPath);
    } else {
      QByteArray parentPath = item->pathIdentity();
      const qsizetype slash = parentPath.lastIndexOf('/');
      if (slash > 0) {
        parentPath.truncate(slash);
      } else if (slash == 0) {
        parentPath = QByteArrayLiteral("/");
      }
      QDesktopServices::openUrl(fileUrlForPathBytes(parentPath));
    }
  }
}

void MainWindow::openSelectedTerminal() {
  const QModelIndex idx = m_tableView->currentIndex();
  if (!idx.isValid())
    return;
  const auto *item = m_model->itemAt(idx.row());
  if (!item)
    return;

  if (!item->hasLosslessUtf8Display()) {
    m_statusLabel->setText(QStringLiteral("Open Terminal is unavailable for a path that is not valid UTF-8."));
    return;
  }

  const QString dir = item->isDir ? item->fullPath : item->dir;
  CommonUi::ShellActions::openTerminal(dir);
}

void MainWindow::copySelectedPaths() {
  const QModelIndexList rows = CommonUi::ModelUtils::sortedSelectedRows(m_tableView);
  if (rows.isEmpty())
    return;

  QStringList paths;
  QList<QUrl> urls;
  for (const auto &r : rows) {
    const auto *item = m_model->itemAt(r.row());
    if (item) {
      paths.append(item->fullPath);
      urls.append(fileUrlForPathBytes(item->pathIdentity()));
    }
  }

  auto *mime = new QMimeData();
  mime->setText(paths.join(QLatin1Char('\n')));
  mime->setUrls(urls);
  QApplication::clipboard()->setMimeData(mime);
}

void MainWindow::copySelectedShellPaths() {
  const QModelIndexList rows = CommonUi::ModelUtils::sortedSelectedRows(m_tableView);
  if (rows.isEmpty())
    return;

  QStringList paths;
  for (const auto &r : rows) {
    const auto *item = m_model->itemAt(r.row());
    if (item) {
      if (!item->hasLosslessUtf8Display()) {
        m_statusLabel->setText(
            QStringLiteral("Shell path copy is unavailable for a path that is not valid UTF-8."));
        return;
      }
      paths.append(item->fullPath);
    }
  }
  CommonUi::ShellActions::copyShellQuoted(paths);
}

void MainWindow::trashSelected() {
  const QModelIndexList rows = m_tableView->selectionModel()->selectedRows();

  QList<QByteArray> paths;
  for (const auto &r : rows) {
    if (const auto *item = m_model->itemAt(r.row())) {
      paths.append(item->pathIdentity());
    }
  }
  if (paths.isEmpty())
    return;

  const QString question =
      paths.size() == 1
          ? QStringLiteral("Move \"%1\" to the trash?")
                .arg(QFileInfo(QString::fromUtf8(paths.first())).fileName())
          : QStringLiteral("Move %1 items to the trash?").arg(paths.size());
  if (!CommonUi::askConfirmation(this, QStringLiteral("Move to trash"), question,
                                 QStringLiteral("Move to trash"), /*destructive=*/true)) {
    return;
  }

  const SearchFileActions::TrashResult result = SearchFileActions::moveToTrash(paths);
  m_searchController->reportRemovedPaths(result.trashed);

  if (!result.failures.isEmpty()) {
    // The row is still on disk: say which one and why instead of re-running
    // the search and leaving the user to guess.
    m_statusLabel->setText(QStringLiteral("Could not move %1 item(s) to the trash: %2")
                               .arg(result.failures.size())
                               .arg(result.failures.join(QStringLiteral("; "))));
    m_statusLabel->setToolTip(m_statusLabel->text());
  } else {
    m_statusLabel->setText(
        QStringLiteral("Moved %1 item(s) to the trash").arg(result.trashed.size()));
    m_statusLabel->setToolTip(QString());
  }

  triggerSearch();
}

void MainWindow::openSettings() {
  SettingsDialog dlg(this);
  if (dlg.exec() == QDialog::Accepted) {
    checkSystemWarnings();
    triggerSearch();
  }
}

void MainWindow::reindexHdd() {
  if (m_searchController->isRebuilding()) {
    return;
  }
  m_reindexHddBtn->setEnabled(false);
  m_statusBeforeRebuild = m_statusLabel->text();
  m_statusLabel->setText(QStringLiteral("Rebuilding the warm index in the background…"));
  m_searchController->rebuildIndex();
}

void MainWindow::handleRebuildFinished(bool ok, const QString &error, qulonglong indexed) {
  m_reindexHddBtn->setEnabled(true);
  if (ok) {
    m_issueLog->remove(QStringLiteral("index-rebuild"));
    CommonUi::InAppToast::post(
        this, QStringLiteral("Index rebuilt"),
        QStringLiteral("%1 entries are available in the warm index.").arg(indexed));
    checkSystemWarnings();
    m_preserveSelectionAfterRebuild = true;
    triggerSearch();
  } else if (error.startsWith(QStringLiteral("Partial crawl:"))) {
    const QString detail =
        QStringLiteral("%1 entries were available.\n%2").arg(indexed).arg(error);
    m_issueLog->add(QStringLiteral("index-rebuild"), CommonUi::IssueSeverity::Warning,
                    QStringLiteral("Warm index rebuild was partial"), detail);
    CommonUi::InAppToast::post(
        this, QStringLiteral("Index rebuild was partial"), detail, 8000);
    checkSystemWarnings();
    m_preserveSelectionAfterRebuild = true;
    triggerSearch();
  } else {
    if (m_statusLabel->text() ==
        QStringLiteral("Rebuilding the warm index in the background…")) {
      m_statusLabel->setText(m_statusBeforeRebuild);
    }
    const QString detail = error.isEmpty() ? QStringLiteral("Unknown error.") : error;
    m_issueLog->add(QStringLiteral("index-rebuild"), CommonUi::IssueSeverity::Error,
                    QStringLiteral("Warm index rebuild failed"), detail);
    CommonUi::InAppToast::post(this, QStringLiteral("Index rebuild failed"), detail, 8000);
  }
}

bool MainWindow::event(QEvent *event) {
  switch (event->type()) {
  case QEvent::WindowActivate:
    // The Rust core parks its stat sweeps and OCR while this is false.
    m_searchController->setUiActive(true);
    break;
  case QEvent::Show:
    // Start parked unless the window manager actually activates us; the
    // WindowActivate that follows a real focus change turns upkeep back on.
    m_searchController->setUiActive(isActiveWindow());
    break;
  case QEvent::WindowDeactivate:
  case QEvent::Hide:
    m_searchController->setUiActive(false);
    break;
  default:
    break;
  }
  return QMainWindow::event(event);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
  if (m_tableView && watched == m_tableView->viewport()) {
    // The row band is painted from the pointer, not from the view's hover index.
    // A click and a leave both change which row the band belongs to without the
    // view repainting that row, so repaint the viewport once here.
    switch (event->type()) {
    case QEvent::Leave:
    case QEvent::HoverLeave:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
      m_tableView->viewport()->update();
      break;
    default:
      break;
    }
  }
  // Navigation comes from SearchListController; Ctrl+Enter and Space are this
  // app's own actions.
  if (watched == m_tableView && event->type() == QEvent::KeyPress) {
    auto *ke = static_cast<QKeyEvent *>(event);
    if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
      if (ke->modifiers() & Qt::ControlModifier) {
        openSelectedContainingFolder();
        return true;
      }
    }
    if (ke->key() == Qt::Key_Space) {
      openSelectedContainingFolder();
      return true;
    }
  }
  return QMainWindow::eventFilter(watched, event);
}

void MainWindow::handleResultsAboutToApply(const SearchBatch &batch) {
  // The warm response can arrive after the user has selected snapshot rows.
  // Keep actions and the preview attached to those paths across the model reset.
  m_applyingResults = true;
  m_restoreSelectionAfterReset =
      (batch.isRefresh && m_userMovedSelection) || m_preserveSelectionAfterRebuild;
  m_preserveSelectionAfterRebuild = false;
  m_selectedPathsBeforeReset.clear();
  m_currentPathBeforeReset.clear();
  if (!m_restoreSelectionAfterReset) {
    return;
  }
  auto *selection = m_tableView->selectionModel();
  m_currentPathBeforeReset =
      selection->currentIndex().data(SearchModel::PathIdentityRole).toByteArray();
  for (const auto &index : selection->selectedRows()) {
    m_selectedPathsBeforeReset.insert(index.data(SearchModel::PathIdentityRole).toByteArray());
  }
}

void MainWindow::handleSearchResults(const SearchBatch &batch) {
  const size_t count = static_cast<size_t>(m_model->rowCount());
  auto *selection = m_tableView->selectionModel();
  const qulonglong indexed = batch.indexLength;
  const QString indexSuffix =
      indexed > 0 ? QStringLiteral(" · %1 in warm index").arg(indexed) : QString();
  if (batch.isPreview) {
    m_statusLabel->setText(QStringLiteral("Showing %1 recent entries · Index preview").arg(count));
  } else {
    m_statusLabel->setText(QStringLiteral("Showing %1 of %2 matches (%3s)%4")
                               .arg(count)
                               .arg(batch.totalMatched)
                               .arg(batch.elapsedSec, 0, 'f', 3)
                               .arg(indexSuffix));
  }

  if (!batch.warning.isEmpty()) {
    m_warningBar->setText(batch.warning);
    m_warningNotice->show();
  } else {
    checkSystemWarnings();
  }

  if (m_restoreSelectionAfterReset) {
    QItemSelection restored;
    QModelIndex current;
    for (int row = 0; row < m_model->rowCount(); ++row) {
      const auto path = m_model->itemAt(row)->pathIdentity();
      const QModelIndex index = m_model->index(row, 0);
      if (m_selectedPathsBeforeReset.contains(path)) {
        restored.select(index, index);
      }
      if (path == m_currentPathBeforeReset) {
        current = index;
      }
    }
    selection->select(restored, QItemSelectionModel::Select | QItemSelectionModel::Rows);
    selection->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
    if (current.isValid()) {
      m_tableView->scrollTo(current, QAbstractItemView::EnsureVisible);
    } else {
      m_previewPane->clear();
    }
  } else if (batch.isRefresh && m_model->rowCount() > 0) {
    m_tableView->selectRow(0);
    m_tableView->scrollTo(m_model->index(0, 0), QAbstractItemView::PositionAtTop);
  } else if (batch.isRefresh) {
    m_previewPane->clear();
  } else if (m_model->rowCount() > 0) {
    m_tableView->selectRow(0);
  } else {
    m_previewPane->clear();
  }

  m_restoreSelectionAfterReset = false;
  m_applyingResults = false;
}
