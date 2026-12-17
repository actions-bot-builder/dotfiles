#include "watchlist/watchlistwidget.h"
#include "core/annasarchiveresolver.h"
#include "watchlist/itemdetailswidget.h"

#include <common-qt/browser_launcher.h>
#include <common-qt/dialog_helpers.h>
#include <common-qt/prelude.h>
#include <common-qt/widgets.h>
#include <common-qt/ui.h>

#include <QDesktopServices>

void WatchlistWidget::openSeasonWatchedPopup(const MediaItem *s) {
  if (!s || s->isDeleted || m_model->isSessionDeleted(s->id))
    return;

  const quint32 watched = s->progress.value_or(0);
  const quint32 latest = s->totalUnits.value_or(0);
  const quint32 maxSeason = std::max({latest, watched, 1u});

  QStringList availableSeasons;
  for (quint32 i = 1; i <= maxSeason; ++i) {
    availableSeasons.append(QString("Season %1").arg(i));
  }

  QStringList selectedSeasons;
  if (watched > 0) {
    selectedSeasons.append(QString("Season %1").arg(watched));
  }

  auto *popup = new CommonUi::SelectionPopupBox(availableSeasons, selectedSeasons, this, true,
                                                QStringLiteral("Mark Watched Season:"),
                                                QStringLiteral("Filter seasons..."));

  const MediaItem item = *s;
  connect(popup, &CommonUi::SelectionPopupBox::selectionChanged, this,
          [this, item, totalUnits = s->totalUnits](const QStringList &selected) {
            if (selected.isEmpty()) {
              m_client->setWatchedSeason(item.id, std::nullopt, totalUnits);
            } else {
              static const QRegularExpression seasonRegex(R"(\d+)");
              auto match = seasonRegex.match(selected.first());
              if (match.hasMatch()) {
                const quint32 seasonNum = match.captured(0).toUInt();
                if (seasonNum > item.progress.value_or(0) &&
                    !confirmWatchOrderPredecessors(item, seasonNum)) {
                  return;
                }
                m_client->setWatchedSeason(item.id, seasonNum, totalUnits);
              }
            }
          });

  popup->setObjectName(QStringLiteral("watchlistSeasonPopup"));

  QPoint globalPos = QCursor::pos();
  QScreen *screen = QGuiApplication::screenAt(globalPos);
  if (!screen) {
    screen = QGuiApplication::primaryScreen();
  }
  if (screen) {
    const QRect avail = screen->availableGeometry();
    const QSize hint = popup->sizeHint();
    if (globalPos.x() + hint.width() > avail.right()) {
      globalPos.setX(std::max(avail.left(), avail.right() - hint.width()));
    }
    if (globalPos.y() + hint.height() > avail.bottom()) {
      globalPos.setY(std::max(avail.top(), avail.bottom() - hint.height()));
    }
    globalPos.setX(std::max(avail.left(), globalPos.x()));
    globalPos.setY(std::max(avail.top(), globalPos.y()));
  }
  popup->move(globalPos);
  popup->show();
  popup->focusSearch();
}

void WatchlistWidget::openSelectedInImdb() {
  const MediaItem *s = detailsItem();
  if (s && !s->id.isEmpty()) {
    CommonUi::openUrlInBrowser(s->providerUrl());
  }
}

void WatchlistWidget::openSelectedInAnnasArchive() {
  openInAnnasArchive(QString());
}

void WatchlistWidget::openInAnnasArchive(const QString &imdbId) {
  const MediaItem *s = imdbId.isEmpty() ? detailsItem() : m_model->showById(imdbId);
  if (!s || !s->isReading()) {
    return;
  }
  const QString url =
      AnnasArchiveResolver::buildSearchUrl(m_config.annasArchiveMirror, s->title, s->creator);
  if (url.isEmpty() || CommonUi::externalLaunchSuppressed()) {
    return;
  }
  QDesktopServices::openUrl(QUrl(url));
}

void WatchlistWidget::toggleSelectedWatched() {
  if (!m_pendingAddedImdbId.isEmpty()) {
    return;
  }
  // Use the details panel's title; a model reset may clear the list selection
  // while the panel still displays the item.
  const MediaItem *s = activeDetailsItem();
  if (!s) {
    return;
  }

  if (s->isMovie()) {
    if (!s->isWatched() && !confirmWatchOrderPredecessors(*s, 1)) {
      return;
    }
    m_client->toggleMovieWatched(s->id);
  } else if (s->isReading() || s->isGame()) {
    const MediaItem item = *s;
    const bool completed = !item.isCompleted();
    std::optional<quint32> newProgress = item.progress;
    const quint32 total = item.totalUnits.value_or(0);
    if (!completed && total > 0 && item.progress.value_or(0) >= total) {
      newProgress = total > 1 ? total - 1 : 0;
    }
    m_model->setProgress(item.id, newProgress, completed);
    m_client->setItemCompleted(item, completed);
    if (item.isGame() && completed) {
      m_model->setStatus(item.id, QString());
      m_client->setItemStatus(item.id, QString());
    }
    finishDetailsMutation(item.id);
  } else {
    openSeasonWatchedPopup(s);
  }
}

void WatchlistWidget::updateSelectedProgress() {
  const MediaItem *s = activeDetailsItem();
  if (!s) {
    return;
  }

  const MediaItem item = *s;
  const QString id = item.id;
  const QString unit = item.unitNameOrDefault();
  const quint32 current = item.progress.value_or(0);
  const quint32 total = item.totalUnits.value_or(0);

  if (item.isGame()) {
    const QStringList statuses{QStringLiteral("Playing"), QStringLiteral("On hold"),
                               QStringLiteral("Not started")};
    const int currentIndex = statuses.indexOf(item.status);
    bool ok = false;
    const QString chosen =
        QInputDialog::getItem(this, tr("Game status"), tr("%1 status").arg(item.title), statuses,
                              currentIndex >= 0 ? currentIndex : statuses.size() - 1, false, &ok);
    if (!ok || chosen.isEmpty()) {
      return;
    }
    const QString newStatus = chosen == QStringLiteral("Not started") ? QString() : chosen;
    m_model->setStatus(id, newStatus);
    m_client->setItemStatus(id, newStatus);
    finishDetailsMutation(id);
    return;
  }

  bool ok = false;
  const int value = QInputDialog::getInt(this, tr("%1 progress").arg(unit),
                                         tr("%1 (currently %2%3)")
                                             .arg(unit)
                                             .arg(current)
                                             .arg(total > 0 ? tr(" of %1").arg(total) : QString()),
                                         static_cast<int>(current), 0,
                                         total > 0 ? static_cast<int>(total) : 100000, 1, &ok);
  if (!ok) {
    return;
  }
  const quint32 newProgress = static_cast<quint32>(value);
  const bool completed = total > 0 && newProgress >= total;
  m_model->setProgress(id, newProgress, completed);
  m_client->setItemProgress(item, newProgress);
  finishDetailsMutation(id);
}

void WatchlistWidget::toggleSelectedBacklog() {
  setBacklogFor(QString());
}

void WatchlistWidget::setBacklogFor(const QString &imdbId) {
  const MediaItem *s = activeDetailsItem(imdbId);
  if (!s) {
    return;
  }
  const bool newBacklog = !s->isBacklog;
  const QString id = s->id;
  m_model->setBacklog(id, newBacklog);
  m_client->setBacklog(id, newBacklog);
  finishDetailsMutation(id);
}

void WatchlistWidget::setTrackNextSeasonForSelected(bool track) {
  const MediaItem *s = activeDetailsItem();
  if (!s) {
    return;
  }
  const QString id = s->id;
  m_model->setTrackNextSeason(id, track);
  m_client->setTrackNextSeason(id, track);
  finishDetailsMutation(id);
}

void WatchlistWidget::toggleSelectedIgnored() {
  setIgnoredFor(QString());
}

void WatchlistWidget::setIgnoredFor(const QString &imdbId) {
  const MediaItem *s = activeDetailsItem(imdbId);
  if (!s) {
    return;
  }
  const bool newIgnored = !s->isIgnored;
  const QString id = s->id;
  m_model->setIgnored(id, newIgnored);
  m_client->setIgnored(id, newIgnored);
  finishDetailsMutation(id);
}

void WatchlistWidget::fullyIgnoreSelected() {
  fullyIgnoreShowFor(QString());
}

void WatchlistWidget::fullyIgnoreShowFor(const QString &imdbId) {
  const MediaItem *s = activeDetailsItem(imdbId);
  if (!s) {
    return;
  }
  const QString id = s->id;
  clearLatestWatchedIfMatching(id);
  m_client->fullyIgnoreShow(id);
}

void WatchlistWidget::deleteSelected(QString imdbId) {
  m_confirmDeleteImdbId.clear();
  if (m_deleteConfirmTimer) {
    m_deleteConfirmTimer->stop();
  }
  // A copy, not a pointer into the model: markSessionDeleted()/applyFilter()
  // below re-sort the store, so the pointer would dangle before requestDelete().
  std::optional<MediaItem> show;
  if (imdbId.isEmpty()) {
    if (const MediaItem *current = currentItem()) {
      show = *current;
    }
  } else {
    show = m_model->findShow(imdbId);
  }
  if (!show)
    return;

  if (m_detailsWidget) {
    m_detailsWidget->flushPendingSaves();
  }
  const QString id = show->id;
  m_model->markSessionDeleted(id);
  applyFilter(id);

  m_deleter->requestDelete(id);
}

bool WatchlistWidget::confirmPermanentDeletion(const MediaItem &item) {
  const QString firstPrompt =
      QStringLiteral("Delete %1 permanently?\n\n"
                     "It will be removed from the trash. This cannot be undone.")
          .arg(item.title);
  if (!CommonUi::askConfirmation(this, QStringLiteral("Delete permanently"), firstPrompt,
                                 QStringLiteral("Delete permanently"), true)) {
    return false;
  }

  const QString finalPrompt =
      QStringLiteral("Erase %1 forever?\n\n"
                     "The entry is deleted entirely. Adding the title again starts from a "
                     "completely new watchlist entry.")
          .arg(item.title);
  return CommonUi::askConfirmation(this, QStringLiteral("Delete permanently"), finalPrompt,
                                   QStringLiteral("Erase forever"), true);
}

void WatchlistWidget::permanentlyDeleteSelected() {
  // Like the Restore button, act on the title the details panel shows rather
  // than the list's current row, which can drift after a sort or refresh.
  const QString panelId = m_detailsWidget ? m_detailsWidget->currentImdbId() : QString();
  const MediaItem *s = panelId.isEmpty() ? currentItem() : m_model->showById(panelId);
  if (!s) {
    return;
  }
  if (!s->isDeleted && !m_model->isSessionDeleted(s->id)) {
    return;
  }

  const QString id = s->id;
  const QString title = s->title;
  if (!confirmPermanentDeletion(*s)) {
    return;
  }

  m_confirmDeleteImdbId.clear();
  if (m_deleteConfirmTimer) {
    m_deleteConfirmTimer->stop();
  }
  clearLatestWatchedIfMatching(id);
  if (m_deleter) {
    m_deleter->forget(id);
  }
  m_model->clearSessionDeleted(id);
  QPointer<WatchlistWidget> self(this);
  m_client->permanentlyDeleteShow(id, [self, title](MutationOutcome outcome) {
    if (self) {
      self->onPermanentDeleteFinished(title, outcome);
    }
  });
}

void WatchlistWidget::onPermanentDeleteFinished(const QString &title, MutationOutcome outcome) {
  if (outcome == MutationOutcome::Offline) {
    m_statusController->showWarning(
        QStringLiteral("Server unreachable: %1 was deleted only locally.").arg(title));
  } else if (outcome == MutationOutcome::Rejected) {
    m_statusController->showWarning(
        QStringLiteral("The server refused to delete %1 permanently.").arg(title));
    m_client->fetchShows();
  } else {
    m_statusController->showSuccess(QStringLiteral("Permanently deleted %1.").arg(title));
  }
  applyFilter();
}

void WatchlistWidget::restoreSelected(QString imdbId) {
  m_confirmDeleteImdbId.clear();
  if (m_deleteConfirmTimer) {
    m_deleteConfirmTimer->stop();
  }
  const MediaItem *s = imdbId.isEmpty() ? currentItem() : m_model->showById(imdbId);
  if (!s) {
    m_statusController->showNeutral(QStringLiteral("Select a title to restore."));
    return;
  }

  requestRestore(s->id);
}

// Takes the id by value on purpose: callers pass `MediaItem::id` from the
// model's vector, and applyFilter() below re-sorts it, which would dangle a
// reference and send the mutation to whichever title landed in that memory.

void WatchlistWidget::requestRestore(QString id) {
  if (!m_deleter) {
    return;
  }
  // The controller announces the intent (restoreRequested), which is where the
  // row leaves the transient trash, so the toast's Undo and this path agree.
  if (m_deleter->isDeleteInFlight(id)) {
    m_statusController->showNeutral(QStringLiteral("Restoring when the deletion completes…"));
  } else {
    m_statusController->showNeutral(QStringLiteral("Restoring…"));
  }
  m_deleter->requestRestore(id);
}

void WatchlistWidget::handleDeleteButton() {
  const QString panelId = m_detailsWidget ? m_detailsWidget->currentImdbId() : QString();
  const MediaItem *s = panelId.isEmpty() ? currentItem() : m_model->showById(panelId);
  if (!s) {
    m_statusController->showNeutral(QStringLiteral("Select a title first."));
    return;
  }
  if (s->isDeleted || m_model->isSessionDeleted(s->id)) {
    m_confirmDeleteImdbId.clear();
    if (m_deleteConfirmTimer) {
      m_deleteConfirmTimer->stop();
    }
    restoreSelected(s->id);
    return;
  }
  if (m_confirmDeleteImdbId != s->id) {
    m_confirmDeleteImdbId = s->id;
    updateDetails();
    if (m_deleteConfirmTimer) {
      m_deleteConfirmTimer->start(4000);
    }
    return;
  }
  if (m_deleteConfirmTimer) {
    m_deleteConfirmTimer->stop();
  }
  m_confirmDeleteImdbId.clear();
  deleteSelected(s->id);
}
