#include "mainwindow.h"
#include <common-qt/ui.h>
#include "search_delegate.h"
#include "search_model.h"
#include "settings_dialog.h"

#include <common-qt/file_preview_pane.h>
#include <common-qt/in_app_toast.h>
#include <common-qt/issue_log.h>
#include <common-qt/issues_dialog.h>
#include <dotfiles-qt/update_notice.h>

#include <QFutureWatcher>
#include <QDesktopServices>
#include <QElapsedTimer>
#include <QPromise>
#include <QThread>
#include <thread>

#include <cerrno>
#include <cstring>
#include <spawn.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

#include <common-qt/widgets.h>

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
  setWindowTitle(QStringLiteral("Everything Search"));
  resize(1240, 720);

  m_issueLog = new CommonUi::IssueLog(this);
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

namespace {

/// Publishes paths the GUI just deleted to the search core. The warm index only
/// marks a file gone when its sweep cursor reaches the containing directory, so
/// without this the re-search below answers from the arena and puts the rows the
/// user just trashed straight back into the table.
void reportRemovedToCore(const QList<QByteArray> &paths) {
  if (paths.isEmpty()) {
    return;
  }
  QVector<const uint8_t *> raw;
  QVector<size_t> lengths;
  raw.reserve(paths.size());
  lengths.reserve(paths.size());
  for (const QByteArray &path : paths) {
    raw.append(reinterpret_cast<const uint8_t *>(path.constData()));
    lengths.append(static_cast<size_t>(path.size()));
  }
  es_report_removed_paths_bytes(raw.constData(), lengths.constData(),
                                static_cast<size_t>(raw.size()));
}

struct ByteTrashResult {
  QList<QByteArray> trashed;
  QStringList failures;
};

ByteTrashResult moveToTrashBytePaths(const QList<QByteArray> &paths) {
  ByteTrashResult result;
  for (const QByteArray &path : paths) {
    QByteArray command = QByteArrayLiteral("trash");
    char *arguments[] = {const_cast<char *>("gio"), command.data(),
                         const_cast<char *>(path.constData()), nullptr};
    pid_t child = -1;
    const int spawnError = posix_spawnp(&child, "gio", nullptr, nullptr, arguments, environ);
    if (spawnError != 0) {
      const QString reason = spawnError == ENOENT
                                 ? QStringLiteral("gio is not installed")
                                 : QString::fromLocal8Bit(std::strerror(spawnError));
      result.failures.append(QStringLiteral("%1: %2").arg(QString::fromUtf8(path), reason));
      continue;
    }

    QElapsedTimer timeout;
    timeout.start();
    int status = 0;
    bool finished = false;
    bool timedOut = false;
    bool waitFailed = false;
    while (!finished) {
      const pid_t waited = waitpid(child, &status, WNOHANG);
      if (waited == child) {
        finished = true;
      } else if (waited < 0 && errno != EINTR) {
        waitFailed = true;
        kill(child, SIGTERM);
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
        result.failures.append(QStringLiteral("%1: could not wait for gio")
                                   .arg(QString::fromUtf8(path)));
        finished = true;
      } else if (timeout.elapsed() >= 15000) {
        kill(child, SIGTERM);
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
        }
        timedOut = true;
        finished = true;
      } else {
        QThread::msleep(10);
      }
    }

    if (waitFailed) {
      continue;
    }
    if (!timedOut && !waitFailed && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
      result.trashed.append(path);
    } else if (timedOut) {
      result.failures.append(QStringLiteral("%1: timed out moving to trash")
                                 .arg(QString::fromUtf8(path)));
    } else if (WIFEXITED(status)) {
      result.failures.append(QStringLiteral("%1: gio trash exited with status %2")
                                 .arg(QString::fromUtf8(path))
                                 .arg(WEXITSTATUS(status)));
    } else {
      result.failures.append(QStringLiteral("%1: gio trash failed")
                                 .arg(QString::fromUtf8(path)));
    }
  }
  return result;
}

// The search grammar the core understands, shown from the field's help button.
} // namespace

void MainWindow::activateExisting() {
  CommonUi::SingleInstance::activateWindow(this);
  m_searchEdit->setFocus();
  m_searchEdit->selectAll();
}

void MainWindow::checkSystemWarnings() {
  QStringList warnings;
  if (es_is_hdd_stale()) {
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
  if (m_currentSession) {
    es_search_cancel(m_currentSession);
    es_search_free(m_currentSession);
    m_currentSession = nullptr;
  }

  // Remember only queries the user settled on, like the idle delay in the GTK app.
  if (m_searchEdit->text().trimmed().isEmpty()) {
    m_historyTimer->stop();
  } else {
    m_historyTimer->start();
  }

  const QByteArray queryBytes = m_searchEdit->text().trimmed().toUtf8();

  bool ok = false;
  const uint32_t limit = m_limitEdit->text().toUInt(&ok);

  EsSearchRequest req;
  req.query = queryBytes.constData();
  req.fuzzy = m_fuzzyCheck->isChecked();
  req.case_sensitive = m_caseCheck->isChecked();
  req.folders_only = m_foldersOnlyCheck->isChecked();
  req.backend = m_backendCombo->currentIndex();
  req.max_results = ok ? limit : 1000;

  checkSystemWarnings();
  m_statusLabel->setText(QStringLiteral("Searching…"));
  // Freeing the previous session fences its C callback, but that callback may
  // already have posted results to the event loop. Bump the generation so the
  // queued handler discards them.
  m_receivedResults = false;
  m_userMovedSelection = false;
  m_searchGeneration.fetch_add(1, std::memory_order_relaxed);
  m_currentSession = es_search_start(&req, &MainWindow::onSearchCallback, this);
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

QStringList MainWindow::queryHistory() {
  char *json = es_config_get_json();
  if (!json) {
    return {};
  }
  const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(json));
  es_string_free(json);

  QStringList history;
  const QJsonArray saved = doc.object().value(QStringLiteral("query_history")).toArray();
  for (const QJsonValue &entry : saved) {
    const QString query = entry.toString().trimmed();
    if (!query.isEmpty()) {
      history.append(query);
    }
  }
  return history;
}

void MainWindow::showQueryHistory() {
  // Re-read the settings: the history grows while the app runs, and the list
  // loaded at startup is not the only one to offer.
  m_searchEdit->setHistoryEntries(queryHistory());
  m_searchEdit->toggleHistoryCompletions();
}

void MainWindow::rememberQuery(const QString &query) {
  if (query.trimmed().isEmpty()) {
    return;
  }

  char *error = nullptr;
  if (!es_remember_query(query.toUtf8().constData(), &error)) {
    m_statusLabel->setText(QStringLiteral("Could not save search history: %1")
                               .arg(QString::fromUtf8(error ? error : "")));
    if (error) {
      es_string_free(error);
    }
    return;
  }

  // Keep the suggestions in step with what was just stored.
  m_searchEdit->setHistoryEntries(queryHistory());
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

  const ByteTrashResult result = moveToTrashBytePaths(paths);
  reportRemovedToCore(result.trashed);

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
  if (m_reindexRunning) {
    return;
  }
  m_reindexRunning = true;
  m_reindexHddBtn->setEnabled(false);
  const QString previousStatus = m_statusLabel->text();
  const QString rebuildingStatus = QStringLiteral("Rebuilding the warm index in the background…");
  m_statusLabel->setText(rebuildingStatus);

  // The crawl now covers home, extra roots and the HDD roots, which takes far
  // longer than a paint. Run it off the GUI thread and report back on it.
  struct CrawlResult {
    bool ok;
    QString error;
    qulonglong indexed;
  };
  QPromise<CrawlResult> promise;
  auto *watcher = new QFutureWatcher<CrawlResult>(this);
  connect(watcher, &QFutureWatcher<CrawlResult>::finished, this,
          [this, watcher, previousStatus, rebuildingStatus]() {
    const auto result = watcher->result();
    watcher->deleteLater();
    m_reindexRunning = false;
    m_reindexHddBtn->setEnabled(true);
    if (result.ok) {
      m_issueLog->remove(QStringLiteral("index-rebuild"));
      CommonUi::InAppToast::post(
          this, QStringLiteral("Index rebuilt"),
          QStringLiteral("%1 entries are available in the warm index.").arg(result.indexed));
      checkSystemWarnings();
      m_preserveSelectionAfterRebuild = true;
      triggerSearch();
    } else if (result.error.startsWith(QStringLiteral("Partial crawl:"))) {
      const QString detail =
          QStringLiteral("%1 entries were available.\n%2").arg(result.indexed).arg(result.error);
      m_issueLog->add(QStringLiteral("index-rebuild"), CommonUi::IssueSeverity::Warning,
                      QStringLiteral("Warm index rebuild was partial"), detail);
      CommonUi::InAppToast::post(
          this, QStringLiteral("Index rebuild was partial"), detail, 8000);
      checkSystemWarnings();
      m_preserveSelectionAfterRebuild = true;
      triggerSearch();
    } else {
      if (m_statusLabel->text() == rebuildingStatus) {
        m_statusLabel->setText(previousStatus);
      }
      const QString detail = result.error.isEmpty() ? QStringLiteral("Unknown error.") : result.error;
      m_issueLog->add(QStringLiteral("index-rebuild"), CommonUi::IssueSeverity::Error,
                      QStringLiteral("Warm index rebuild failed"), detail);
      CommonUi::InAppToast::post(this, QStringLiteral("Index rebuild failed"), detail, 8000);
    }
  });
  watcher->setFuture(promise.future());
  std::thread([promise = std::move(promise)]() mutable {
    promise.start();
    char *error = nullptr;
    const bool ok = es_index_hdd(&error);
    promise.addResult(CrawlResult{ok, QString::fromUtf8(error), es_in_memory_index_len()});
    es_string_free(error);
    promise.finish();
  }).detach();
}

bool MainWindow::event(QEvent *event) {
  switch (event->type()) {
  case QEvent::WindowActivate:
    // The Rust core parks its stat sweeps and OCR while this is false.
    es_set_ui_active(true);
    break;
  case QEvent::Show:
    // Start parked unless the window manager actually activates us; the
    // WindowActivate that follows a real focus change turns upkeep back on.
    es_set_ui_active(isActiveWindow());
    break;
  case QEvent::WindowDeactivate:
  case QEvent::Hide:
    es_set_ui_active(false);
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

void MainWindow::onSearchCallback(const EsSearchResultPayload *payload, void *userData) {
  if (!payload || !userData)
    return;
  auto *self = static_cast<MainWindow *>(userData);

  std::vector<SearchResultItem> results;
  results.reserve(payload->count);

  for (size_t i = 0; i < payload->count; ++i) {
    const auto &item = payload->items[i];
    SearchResultItem row;
    row.fullPath = QString::fromUtf8(item.full_path);
    if (item.full_path_bytes && item.full_path_bytes_len > 0) {
      row.fullPathBytes = QByteArray(reinterpret_cast<const char *>(item.full_path_bytes),
                                     static_cast<qsizetype>(item.full_path_bytes_len));
    } else {
      row.fullPathBytes = row.fullPath.toUtf8();
    }
    row.name = QString::fromUtf8(item.name);
    row.dir = QString::fromUtf8(item.dir);
    row.symlinkTarget = QString::fromUtf8(item.symlink_target);
    row.sizeBytes = item.size_bytes;
    row.mtimeSec = item.mtime_sec;
    row.sortTimeSec = item.sort_time_sec;
    row.kind = static_cast<EsFileKind>(item.kind);
    row.dolphinStatus = static_cast<EsDolphinStatus>(item.dolphin_status);
    row.isDir = item.is_dir;
    row.deprioritized = item.deprioritized;
    row.matchPriority = item.match_priority;
    results.push_back(std::move(row));
  }

  const size_t totalMatched = payload->total_matched;
  const double elapsedSec = payload->elapsed_sec;
  const bool isPreview = payload->is_preview;
  const QString warning =
      payload->warning_message ? QString::fromUtf8(payload->warning_message) : QString();

  const quint64 generation = self->m_searchGeneration.load(std::memory_order_relaxed);
  QMetaObject::invokeMethod(
      self,
      [self, generation, results = std::move(results), totalMatched, elapsedSec, warning,
       isPreview]() mutable {
        if (self->m_searchGeneration.load(std::memory_order_relaxed) != generation) {
          return;
        }
        self->handleIncomingResults(std::move(results), totalMatched, elapsedSec, warning, isPreview);
      },
      Qt::QueuedConnection);
}

void MainWindow::handleIncomingResults(std::vector<SearchResultItem> results, size_t totalMatched,
                                       double elapsedSec, const QString &warning, bool isPreview) {
  const size_t count = results.size();
  // The warm response can arrive after the user has selected snapshot rows.
  // Keep actions and the preview attached to those paths across the model reset.
  auto *selection = m_tableView->selectionModel();
  const bool refresh = m_receivedResults;
  const bool preserveUserPosition =
      (refresh && m_userMovedSelection) || m_preserveSelectionAfterRebuild;
  m_preserveSelectionAfterRebuild = false;
  m_applyingResults = true;
  m_receivedResults = true;
  QSet<QByteArray> selectedPaths;
  const QByteArray currentPath =
      selection->currentIndex().data(SearchModel::PathIdentityRole).toByteArray();
  if (preserveUserPosition) {
    for (const auto &index : selection->selectedRows()) {
      selectedPaths.insert(index.data(SearchModel::PathIdentityRole).toByteArray());
    }
  }
  m_model->setResults(std::move(results));

  const qulonglong indexed = es_in_memory_index_len();
  const QString indexSuffix =
      indexed > 0 ? QStringLiteral(" · %1 in warm index").arg(indexed) : QString();
  if (isPreview) {
    m_statusLabel->setText(QStringLiteral("Showing %1 recent entries · Index preview").arg(count));
  } else {
    m_statusLabel->setText(QStringLiteral("Showing %1 of %2 matches (%3s)%4")
                               .arg(count)
                               .arg(totalMatched)
                               .arg(elapsedSec, 0, 'f', 3)
                               .arg(indexSuffix));
  }

  if (!warning.isEmpty()) {
    m_warningBar->setText(warning);
    m_warningNotice->show();
  } else {
    checkSystemWarnings();
  }

  if (preserveUserPosition) {
    QItemSelection restored;
    QModelIndex current;
    for (int row = 0; row < m_model->rowCount(); ++row) {
      const auto path = m_model->itemAt(row)->pathIdentity();
      const QModelIndex index = m_model->index(row, 0);
      if (selectedPaths.contains(path)) {
        restored.select(index, index);
      }
      if (path == currentPath) {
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
  } else if (refresh && m_model->rowCount() > 0) {
    m_tableView->selectRow(0);
    m_tableView->scrollTo(m_model->index(0, 0), QAbstractItemView::PositionAtTop);
  } else if (refresh) {
    m_previewPane->clear();
  } else if (m_model->rowCount() > 0) {
    m_tableView->selectRow(0);
  } else {
    m_previewPane->clear();
  }

  m_applyingResults = false;

  // The search pipeline's buffers are gone by now; hand the freed pages back
  // so the resident set drops to the size of what the UI actually keeps.
  es_core_trim_memory();
}
