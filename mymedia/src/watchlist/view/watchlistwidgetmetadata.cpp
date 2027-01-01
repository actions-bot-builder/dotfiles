#include "watchlist/view/watchlistwidget.h"
#include "catalogue/recommendationsdialog.h"
#include "catalogue/cataloguecontroller.h"
#include "catalogue/relatedtitlesdialog.h"
#include "seriesgraph/seriesgraphdialog.h"
#include "watchlist/view/tvmazesyncdialog.h"
#include "watchlist/view/itemdetailswidget.h"
#include "api/watchlistclient.h"

#include <common-qt/widgets.h>
#include <common-qt/ui.h>
#include "watchorder/watchordermodels.h"

#include <common-qt/issue_log.h>

#include <QPointer>

void WatchlistWidget::refreshSelectedData() {
  const MediaItem *s = activeDetailsItem();
  if (!s) {
    return;
  }
  if (s->isMovie()) {
    m_client->ensureMovieSynopsis(s->id, true);
  } else {
    m_client->refreshTvmaze(s->id);
  }
  if (s->tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive)) {
    refreshWatchOrderFor(*s);
  }
}

void WatchlistWidget::refreshWatchOrderFor(const MediaItem &item) {
  if (!item.isTV() && !item.isMovie()) {
    return;
  }
  m_client->refreshWatchOrder(item);
}

void WatchlistWidget::refreshAllWatchOrders() {
  // Refresh data means every anime, not just the ones older than the weekly
  // interval. The daemon paces AniList requests and reports per-title failures.
  m_statusController->showNeutral(QStringLiteral("Refreshing anime watch orders from AniList…"));
  // The callback can arrive inside the shutdown's nested event loop, after the
  // widget started tearing down: a guarded pointer drops it then.
  QPointer<WatchlistWidget> self(this);
  m_client->checkAnimeWatchOrders(
      true, [self](bool success, int updatedCount, const QStringList &failures) {
        if (!self) {
          return;
        }
        const QString key = QStringLiteral("anime:watch-orders");
        if (!success) {
          self->m_issueLog->add(key, CommonUi::IssueSeverity::Error,
                                QStringLiteral("AniList watch order refresh failed"),
                                QStringLiteral("Could not reach the watchlist daemon or "
                                               "AniList."));
          return;
        }
        if (failures.isEmpty()) {
          self->m_issueLog->remove(key);
          self->m_lastAnimeFailures.clear();
          self->refreshMediaIssuesButton();
          if (updatedCount > 0) {
            self->m_statusController->showSuccess(
                QStringLiteral("✓ Updated %1 anime watch order(s).").arg(updatedCount));
          }
          return;
        }
        self->m_lastAnimeFailures = failures;
        self->refreshMediaIssuesButton();
        self->m_issueLog->add(
            key, CommonUi::IssueSeverity::Warning,
            QStringLiteral("%1 AniList watch order query/queries failed").arg(failures.size()),
            failures.join(QStringLiteral("\n")));
      });
}

bool WatchlistWidget::confirmWatchOrderPredecessors(const MediaItem &item, quint32 season) {
  if (!item.tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive) ||
      (!item.isTV() && !item.isMovie())) {
    return true;
  }
  const WatchOrderRecord record = m_client->cachedWatchOrder(item.id);
  const QStringList missing = watchOrderPredecessors(record, item.id, season);
  if (missing.isEmpty()) {
    return true;
  }

  QMessageBox box(this);
  box.setIcon(QMessageBox::Warning);
  box.setWindowTitle(QStringLiteral("Watch order warning"));
  box.setText(QStringLiteral("%1 was released after titles you have not marked watched:")
                  .arg(item.title));
  box.setInformativeText(missing.join(QStringLiteral("\n")));
  QPushButton *continueButton =
      box.addButton(QStringLiteral("Continue anyway"), QMessageBox::AcceptRole);
  box.addButton(QStringLiteral("Cancel"), QMessageBox::RejectRole);
  box.setDefaultButton(continueButton);
  box.exec();
  return box.clickedButton() == continueButton;
}

void WatchlistWidget::openTvmazeSyncDialog() {
  if (m_detailsWidget) {
    m_detailsWidget->flushPendingSaves();
  }
  refreshAllWatchOrders();
  if (auto *existing = findChild<TvmazeSyncDialog *>()) {
    existing->show();
    existing->raise();
    existing->activateWindow();
    return;
  }
  // The daemon plans the scan; the dialog never filters the show list itself.
  auto *dlg = new TvmazeSyncDialog(m_client, this);
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setModal(false);
  connect(dlg, &QDialog::finished, this, [this]() { m_client->fetchShows(); });
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

void WatchlistWidget::showIssuesDialog() {
  if (!m_issueLog || m_issueLog->isEmpty()) {
    return;
  }
  CommonUi::IssuesDialog dialog(m_issueLog, this);
  dialog.exec();
}

void WatchlistWidget::updateIssueIndicator() {
  if (!m_issueButton || !m_issueLog) {
    return;
  }
  if (m_issueLog->isEmpty()) {
    m_issueButton->hide();
    updateStatusRowVisibility();
    return;
  }

  const int errors = m_issueLog->errorCount();
  const int warnings = m_issueLog->warningCount();
  QStringList parts;
  if (errors > 0) {
    parts.append(QStringLiteral("%1 error%2").arg(errors).arg(errors == 1 ? "" : "s"));
  }
  if (warnings > 0) {
    parts.append(QStringLiteral("%1 warning%2").arg(warnings).arg(warnings == 1 ? "" : "s"));
  }
  const QString description = parts.join(", ");
  m_issueButton->setIcon(issueSeverityIcon(m_issueLog->highestSeverity()));
  m_issueButton->setToolTip(
      QStringLiteral("Watchlist issues: %1 — click for details").arg(description));
  m_issueButton->setAccessibleName(QStringLiteral("Watchlist issues: %1").arg(description));
  m_issueButton->show();
  updateStatusRowVisibility();
}

void WatchlistWidget::updateStatusRowVisibility() {
  if (!m_statusRow) {
    return;
  }
  const bool hasMessage = m_statusLabel && !m_statusLabel->isHidden();
  const bool hasUntracked = m_untrackedButton && !m_untrackedButton->isHidden();
  const bool hasIssues = m_issueButton && !m_issueButton->isHidden();
  m_statusRow->setVisible(hasMessage || hasUntracked || hasIssues);
}

void WatchlistWidget::hideStatusMessage() {
  if (m_statusLabel) {
    m_statusLabel->hide();
  }
  if (m_statusDismissButton) {
    m_statusDismissButton->hide();
  }
  updateStatusRowVisibility();
}

void WatchlistWidget::openSeriesGraph() {
  if (!m_model) {
    return;
  }
  // Use the details panel's title; a model reset may clear the list selection
  // while the panel still displays the item.
  const QString panelId = m_detailsWidget ? m_detailsWidget->currentImdbId() : QString();
  const MediaItem *s = panelId.isEmpty() ? currentItem() : m_model->showById(panelId);
  if (!s) {
    qWarning().noquote() << "[SeriesGraph] cannot open dialog: no title is selected";
    return;
  }
  if (s->isMovie() || s->isDeleted || m_model->isSessionDeleted(s->id) ||
      isSeriesGraphDisabledFor(*s)) {
    return;
  }
  if (m_seriesGraphDialog) {
    m_seriesGraphDialog->close();
  }
  auto *dlg = new SeriesGraphDialog(*s, this, m_client, m_seriesGraphLoader,
                                    m_catalogue);
  m_seriesGraphDialog = dlg;
  connect(dlg, &QDialog::finished, this, [this, dlg]() {
    if (m_seriesGraphDialog == dlg) {
      m_seriesGraphDialog.clear();
    }
    m_detailsWidget->resumeSeriesGraphPanelLoading();
  });
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

void WatchlistWidget::showSynopsisPopover(const QString &synopsis, const QPoint &globalPos) {
  if (!m_synopsisPopover) {
    QWidget *owner = nullptr;
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM") ||
        qgetenv("QT_QPA_PLATFORM") != "offscreen") {
      owner = window();
    }
    m_synopsisPopover = new NotesPopover(owner);
  }
  m_synopsisPopover->showNotes(synopsis, globalPos);
}

void WatchlistWidget::hideSynopsisPopover() {
  if (m_synopsisHover) {
    m_synopsisHover->cancel();
  }
  if (m_synopsisPopover && m_synopsisPopover->isVisible()) {
    m_synopsisPopover->hide();
  }
}

void WatchlistWidget::openRecommendations() {
  const MediaItem *s = detailsItem();
  if (!s) {
    return;
  }
  // Watch order rows are separate AniList entries ("Season 2", movies), so a
  // recommendation that names one must count as already tracked. That record
  // also holds the show's AniList entry, which spares the daemon a paced title
  // search before it can ask for recommendations.
  const WatchOrderRecord record = m_client->cachedWatchOrder(s->id);
  auto *dlg = new RecommendationsDialog(s->title, m_catalogue,
                                        static_cast<qint64>(record.anilistId), this);
  connect(dlg, &RecommendationsDialog::addShowRequested, this,
          [this](const QString &title, const QString &format) {
            showAddDialog(title, QString(), format);
          });
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

void WatchlistWidget::openRelatedTitles() {
  const MediaItem *s = activeDetailsItem();
  if (!s || (!s->isMovie() && !s->isTV()) ||
      s->tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive) ||
      s->genres.contains(QStringLiteral("Anime"), Qt::CaseInsensitive)) {
    return;
  }
  auto *dlg = new RelatedTitlesDialog(*s, m_model->allShowsRef(), m_catalogue, this);
  connect(dlg, &RelatedTitlesDialog::addTitleRequested, this,
          [this](const QString &imdbId, const QString &title, const QString &type) {
            showAddDialog(title, imdbId, type);
          });
  connect(dlg, &RelatedTitlesDialog::viewWatchlistItemRequested, this,
          &WatchlistWidget::selectAndRevealItem);
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}
