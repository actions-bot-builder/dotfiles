#include "watchlist/view/itemdetailswidget.h"
#include "watchlist/view/itemdetailswidgetinternal.h"
#include <common-qt/score_badge.h>
#include <common-qt/date_utils.h>
#include <common-qt/text_utils.h>

#include "watchorder/watchordermodels.h"
#include "watchorder/inlinewatchorderwidget.h"
#include "media/playback/foldermanager.h"
#include "streaming/core/streamassignmentservice.h"
#include "media/playback/playbackresolver.h"
#include "streaming/core/streamassignments.h"
#include "streaming/core/torrentmetadata.h"
#include "seriesgraph/seriesgraphpanel.h"
#include <common-qt/perf_timer.h>
#include "app/styles.h"
#include "watchlist/controller/itemdetailspresenter.h"
#include "api/watchlistclient.h"
#include "watchlist/model/watchlistmodel.h"
#include <common-qt/async_video_frame_extractor.h>
#include <common-qt/ui.h>

#include <common-qt/widgets.h>
#include <QCheckBox>
#include <QLocale>
#include <QPointer>
#include <qnamespace.h>

#include <optional>

using namespace ItemDetails;

namespace {

QString providerRatingText(const QString &provider, double score, qint64 votes,
                           std::optional<int> season = std::nullopt) {
  QString text = QStringLiteral("%1: %2").arg(provider, QString::number(score, 'f', 1));
  if (season.has_value()) {
    text += *season > 0 ? QStringLiteral(" S%1").arg(*season) : QStringLiteral(" S?");
  }
  if (votes > 0) {
    text += QStringLiteral(" (%1)").arg(CommonUi::Text::compactCount(votes));
  }
  return text;
}

void showProviderRating(CommonUi::ScoreBadge *badge, const QString &provider, double score,
                        qint64 votes, const QString &url,
                        std::optional<int> season = std::nullopt) {
  badge->setScore(score, providerRatingText(provider, score, votes, season));
  badge->setToolTip(url.isEmpty() ? QString() : QStringLiteral("Open %1 page").arg(provider));
  if (url.isEmpty()) {
    badge->unsetCursor();
  } else {
    badge->setCursor(Qt::PointingHandCursor);
  }
  badge->show();
}

void clearProviderRating(CommonUi::ScoreBadge *badge) {
  badge->setScore(0.0, QString());
  badge->setToolTip(QString());
  badge->unsetCursor();
  badge->hide();
}

} // namespace

int ItemDetailsWidget::torrentSeasonForItem(const MediaItem &item) const {
  if (!item.hasTorrentPlayback()) {
    return 0;
  }
  int fallback = 0;
  if (!m_streamAssignments) {
    return 0;
  }
  for (const StreamAssignment &assignment : m_streamAssignments->forItem(item.id)) {
    if (!assignment.targetKey.startsWith(QStringLiteral("season:"))) {
      continue;
    }
    bool ok = false;
    const int season = assignment.targetKey.mid(7).toInt(&ok);
    if (!ok || season <= 0) {
      continue;
    }
    if (!item.torrentLastWatchedHash.isEmpty() && !assignment.hash.isEmpty() &&
        assignment.hash.compare(item.torrentLastWatchedHash, Qt::CaseInsensitive) != 0) {
      continue;
    }
    if (!assignment.folder.isEmpty() && !item.torrentLastWatchedPath.isEmpty() &&
        streamAssignmentFolderContains(assignment.folder, item.torrentLastWatchedPath)) {
      return season;
    }
    if (fallback == 0) {
      fallback = season;
    }
  }
  return fallback;
}

void ItemDetailsWidget::updateTitleEditor(const MediaItem &item) {
  if (!m_titleEditor->isEditing()) {
    m_titleEditor->setText(item.title);
  }
}

void ItemDetailsWidget::updateNotesEditor(const MediaItem &item, bool isItemDeleted) {
  m_notesEdit->editor()->setEnabled(!isItemDeleted);

  // Reloading the details (a background sync, a daemon broadcast, a selection
  // resync) must not rebuild unchanged note text: setPlainText() moves the caret
  // to the start, so the user loses their place mid-sentence after an autosave.
  QPlainTextEdit *notesEditor = m_notesEdit->editor();
  const bool notesSavePending = m_notesSaver && m_notesSaver->isDirty(item.id);
  if (!notesSavePending && notesEditor->toPlainText() != item.notes) {
    const int caretPosition = notesEditor->textCursor().position();
    const int scrollValue = notesEditor->verticalScrollBar()->value();
    {
      const QSignalBlocker blocker(notesEditor);
      notesEditor->setPlainText(item.notes);
      QTextCursor caret = notesEditor->textCursor();
      caret.setPosition(qMin(caretPosition, notesEditor->document()->characterCount() - 1));
      notesEditor->setTextCursor(caret);
    }
    notesEditor->verticalScrollBar()->setValue(scrollValue);
  }
}

void ItemDetailsWidget::updateDetails() {
  // Permanently instrumented: a selection must stay cheap enough that the
  // window does not freeze (see the watch order table's incremental render).
  CommonUi::PerfTimer perfTotal("ItemDetailsWidget::updateDetails", "MYMEDIA_PERF");
  const MediaItem *s = currentItem();

  if (!s) {
    m_seriesGraphPanelActive = false;
    m_activeImdbId.clear();
    m_titleEditor->setText("No title selected");
    m_tagsEditor->hide();
    m_seasonsLabel->clear();
    clearProviderRating(m_imdbRatingBadge);
    clearProviderRating(m_anilistRatingBadge);
    m_imdbRatingUrl.clear();
    m_anilistRatingUrl.clear();
    m_watchHistoryBtn->hide();
    m_watchHistoryBtn->setToolTip(QString());
    // A model rebuild can briefly drop the selection; clearing the resolving
    // key makes the same title resolve again when the row comes back instead of
    // keeping the blank frame the deselection left behind.
    clearHistoryResolution();
    m_statusInfoLabel->clear();
    m_statusInfoLabel->hide();
    m_notesEdit->editor()->clear();
    m_notesEdit->editor()->setEnabled(false);
    m_posterSource = QPixmap();
    m_posterDisplay = QPixmap();
    m_posterLabel->setPixmap(QPixmap());
    m_posterLabel->setText("[No Selection]");
    applyPosterPixmap();
    resetActionButtons();
    m_deleteBtn->setEnabled(false);
    m_deleteBtn->setText("✕ Remove");
    CommonUi::setStyleVariant(m_deleteBtn, CommonUi::StyleVariant::Error);
    m_refreshDataBtn->setEnabled(false);
    m_posterLabel->setToolTip(QString());
    m_inlineWatchOrder->setItem(nullptr);
    m_seriesGraphPanel->setShow(nullptr);
    m_seriesGraphPanel->hide();
    m_bottomSpacer->changeSize(0, 0, QSizePolicy::Minimum, QSizePolicy::Minimum);
    if (auto *box = qobject_cast<QBoxLayout *>(layout())) {
      box->setStretchFactor(m_inlineWatchOrder, 0);
      box->setStretchFactor(m_seriesGraphPanel, 0);
      box->setStretch(box->count() - 1, 0);
      box->invalidate();
    }
    refreshPlaylistPanel();
    return;
  }

  const bool isItemDeleted = m_presenter->isItemDeleted(*s);
  m_activeImdbId = s->id;
  m_goToMainTitleId = isItemDeleted ? QString() : m_presenter->mainWatchlistIdFor(s->id);
  m_goToMainTitleBtn->setVisible(!m_goToMainTitleId.isEmpty());
  m_goToMainTitleBtn->setEnabled(!m_goToMainTitleId.isEmpty());
  const bool canStream = !isItemDeleted && (s->isTV() || s->isMovie());
  m_streamBtn->setVisible(canStream);
  m_streamBtn->setEnabled(canStream);

  updateTitleEditor(*s);

  m_tagsEditor->show();
  m_tagsEditor->setTags(s->tags);
  m_tagsEditor->setEditable(!isItemDeleted);

  updateNotesEditor(*s, isItemDeleted);

  if (isItemDeleted) {
    setTextStyle(m_seasonsLabel, {DimText, FontScale::Sm, true});
    m_seasonsLabel->setText("Title is in transient trash (soft-deleted)");
    resetActionButtons();
    m_refreshDataBtn->setEnabled(false);
    m_deleteBtn->setEnabled(true);
    m_deleteBtn->setText("↺ Restore");
    m_deleteBtn->setToolTip("Restore title to active watchlist");
    CommonUi::setStyleVariant(m_deleteBtn, CommonUi::StyleVariant::Primary);
    m_permanentDeleteBtn->setEnabled(true);
    m_permanentDeleteBtn->setVisible(true);
  } else if (s->isMovie()) {
    m_trackNextSeasonCheck->hide();
    m_updateProgressBtn->setVisible(false);
    m_refreshDataBtn->setEnabled(true);
    m_refreshDataBtn->setToolTip("Refresh movie synopsis and data from OMDb");

    if (s->completedAt.isValid()) {
      setTextStyle(m_seasonsLabel, {Accent, FontScale::Sm, false});
      m_seasonsLabel->setText(
          QString("Watched on %1").arg(s->completedAt.toLocalTime().toString("dd/MM/yyyy")));
      m_markWatchedBtn->setText("Mark Unwatched");
      CommonUi::setStyleVariant(m_markWatchedBtn, CommonUi::StyleVariant::Success);
      m_backlogBtn->setEnabled(false);
      m_backlogBtn->setText("Backlog");
  
    } else {
      if (s->isBacklog) {
        setTextStyle(m_seasonsLabel, TextStyles::SectionWide);
        m_seasonsLabel->setText("Backlog: Movie");
      } else if (s->hasPlaybackHistory()) {
        setTextStyle(m_seasonsLabel, {Orange, FontScale::Base, true});
        m_seasonsLabel->setText("Watching (Movie started)");
      } else {
        setTextStyle(m_seasonsLabel, {Orange, FontScale::Base, true});
        m_seasonsLabel->setText("Pending Movie (Unwatched)");
      }
      m_markWatchedBtn->setText("Mark as watched");
      CommonUi::setStyleVariant(m_markWatchedBtn, CommonUi::StyleVariant::DarkGreen);
      setBacklogButton(s->isBacklog, "Remove from Backlog", "Move movie to Backlog");
    }
    m_markWatchedBtn->setEnabled(true);
  } else if (s->isReading() || s->isGame()) {
    m_trackNextSeasonCheck->hide();
    m_updateProgressBtn->setVisible(true);
    m_updateProgressBtn->setEnabled(true);
    m_updateProgressBtn->setText(s->isGame() ? QStringLiteral("Set status")
                                             : QStringLiteral("Update progress"));
    m_updateProgressBtn->setToolTip(
        s->isGame()
            ? QStringLiteral("Set this game's playing status")
            : QStringLiteral("Record your current %1").arg(s->unitNameOrDefault().toLower()));
    m_refreshDataBtn->setEnabled(false);
    m_refreshDataBtn->setToolTip("Metadata refresh is only available for video titles");
    m_recommendationsBtn->setVisible(false);
    m_relatedBtn->setVisible(false);

    setTextStyle(m_seasonsLabel, {Teal, FontScale::Sm, true});
    QString summary;
    if (s->isCompleted()) {
      summary =
          s->completedAt.isValid()
              ? QString("Finished on %1").arg(s->completedAt.toLocalTime().toString("dd/MM/yyyy"))
              : QString("Finished");
    } else if (s->isGame()) {
      summary = s->status.isEmpty() ? QString("Not played") : s->status;
    } else if (!s->progress.has_value() || s->progress.value() == 0) {
      summary = s->creator.isEmpty() ? QString("Not started")
                                     : QString("%1  •  Not started").arg(s->creator);
    } else if (s->totalUnits.has_value()) {
      summary = QString("%1 %2 of %3")
                    .arg(s->unitNameOrDefault())
                    .arg(s->progress.value())
                    .arg(s->totalUnits.value());
    } else {
      summary = QString("%1 %2").arg(s->unitNameOrDefault()).arg(s->progress.value());
    }
    if (!s->nextReleaseDate.isEmpty()) {
      summary += QString("  •  Next release %1").arg(s->nextReleaseDate);
    }
    m_seasonsLabel->setText(summary);

    setBacklogButton(s->isBacklog, "Remove title from Backlog", "Move title to Backlog");

    m_markWatchedBtn->setText(s->isCompleted() ? "Mark unfinished" : "Mark completed");
    CommonUi::setStyleVariant(m_markWatchedBtn, s->isCompleted() ? CommonUi::StyleVariant::Success
                                                                 : CommonUi::StyleVariant::DarkGreen);
    m_markWatchedBtn->setEnabled(true);
  } else {
    m_refreshDataBtn->setEnabled(true);
    m_refreshDataBtn->setToolTip("Refresh series air dates and data from TVmaze");

    const quint32 watched = s->progress.value_or(0);
    const quint32 latest = s->totalUnits.value_or(0);
    const int priority = m_model ? m_model->priorityFor(*s) : s->priority();
    // Season counters only move when a whole season is marked watched, so an
    // episode watched mid-season shows up through playback instead.
    const bool played = s->hasPlaybackHistory();
    const QString episodeTag = lastPlayedEpisodeTag(*s);

    QString formattedLastAir;
    if (!s->lastAirDate.isEmpty()) {
      formattedLastAir = CommonUi::Dates::dayMonthYear(s->lastAirDate);
    }
    const QString dateSuffix =
        formattedLastAir.isEmpty() ? QString() : QString(" - %1").arg(formattedLastAir);

    // Only the completed-show summary names the next episode relative to today;
    // every other state keeps its existing suffix.
    m_airingSuffixRelative = false;

    if (s->isBacklog) {
      setTextStyle(m_seasonsLabel, TextStyles::SectionWide);
      if (s->isWatched()) {
        m_seasonsLabel->setText("Backlog: REWATCH");
      } else if (watched > 0 && latest > watched) {
        m_seasonsLabel->setText(
            QString("Backlog: Season %1 available (Watched up to: S%2)").arg(latest).arg(watched));
      } else if (latest > 0) {
        m_seasonsLabel->setText(
            QString("Backlog: Not started yet (Latest aired: S%1%2)").arg(latest).arg(dateSuffix));
      } else {
        m_seasonsLabel->setText("Backlog: Not started yet");
      }
    } else if (s->hasTrackedSeasonAired() || priority == 0) {
      // REGRESSION GUARD: Never print "NEW SEASON AVAILABLE: Season 2 (Watched up to: S2)"
      // when the user is already caught up through that season.
      const quint32 targetSeason =
          s->hasTrackedSeasonAired() ? s->premiereStartedSeason.value() : latest;
      setTextStyle(m_seasonsLabel, {SuccessText, FontScale::Base, true});
      if (targetSeason > 0 && watched >= targetSeason) {
        m_seasonsLabel->setText(
            QString("SEASON %1 AIRING · Caught up through S%2").arg(targetSeason).arg(watched));
      } else {
        m_seasonsLabel->setText(
            QString("NEW SEASON AVAILABLE: Season %1 (Watched up to: S%2)")
                .arg(targetSeason)
                .arg(watched));
      }
    } else if (priority == 1 || (priority == 3 && s->hasIncomingPremiere())) {
      setTextStyle(m_seasonsLabel, {Orange, FontScale::Sm, true});
      if (s->premiereHasStarted()) {
        m_seasonsLabel->setText(QString("Season %1 started (Watched up to: S%2)")
                                    .arg(s->premiereStartedSeason.value_or(0))
                                    .arg(watched));
      } else if (!s->nextReleaseDate.isEmpty()) {
        const QDate nextDate = CommonUi::Dates::day(s->nextReleaseDate);
        if (nextDate.isValid() && ((nextDate.month() == 12 && nextDate.day() == 31) ||
                                   (nextDate.month() == 1 && nextDate.day() == 1))) {
          m_seasonsLabel->setText(QString("Upcoming Premiere: In %1 (Watched up to: S%2)")
                                      .arg(nextDate.year())
                                      .arg(watched));
        } else {
          m_seasonsLabel->setText(QString("Upcoming Premiere: %1 (Watched up to: S%2)")
                                      .arg(s->nextReleaseDate)
                                      .arg(watched));
        }
      } else if (latest > watched + 1) {
        m_seasonsLabel->setText(
            QString("Season %1 available (Watched up to: S%2)").arg(latest).arg(watched));
      } else {
        m_seasonsLabel->setText(
            QString("Premiere date unavailable (Watched up to: S%1)").arg(watched));
      }
    } else if (priority == 3) {
      setTextStyle(m_seasonsLabel, {Accent, FontScale::Sm, true});
      if (watched > 0 && latest > watched) {
        m_seasonsLabel->setText(QString("Watched through S%1 (Latest aired: S%2%3)")
                                    .arg(watched)
                                    .arg(latest)
                                    .arg(dateSuffix));
      } else if (played) {
        // mpv played an episode before any whole season was marked: the show is
        // being watched, so it must not read as untouched.
        setTextStyle(m_seasonsLabel, {Orange, FontScale::Sm, true});
        m_seasonsLabel->setText(
            QString("Watching%1%2")
                .arg(episodeTag.isEmpty() ? QString() : QStringLiteral(" (") + episodeTag + ")",
                     latest > 0
                         ? QStringLiteral(" - latest aired: S%1%2").arg(latest).arg(dateSuffix)
                         : QString()));
      } else if (latest > 0) {
        m_seasonsLabel->setText(
            QString("Not started yet (Latest aired: S%1%2)").arg(latest).arg(dateSuffix));
      } else {
        m_seasonsLabel->setText("Not started yet");
      }
    } else {
      setTextStyle(m_seasonsLabel, {Accent, FontScale::Sm, false});
      m_airingSuffixRelative = true;
      // The latest aired season is the one just named: repeating it as "of 2"
      // and again as "Latest aired: S2" only made the label longer.
      if (watched > 0 && watched == latest) {
        m_seasonsLabel->setText(QString("Up to date: Season %1 aired").arg(watched));
      } else if (watched > 0 && latest > 0) {
        m_seasonsLabel->setText(
            QString("Season %1 of %2 aired").arg(watched).arg(latest));
      } else {
        m_seasonsLabel->setText("Up to date");
      }
    }

    setBacklogButton(s->isBacklog, "Remove title from Backlog",
                     s->isWatched() ? "Move completed title to Backlog for rewatching"
                                    : "Move title to Backlog");

    m_trackNextSeasonCheck->blockSignals(true);
    m_trackNextSeasonCheck->setChecked(s->trackNextSeason);
    m_trackNextSeasonCheck->setEnabled(true);
    m_trackNextSeasonCheck->blockSignals(false);
    m_trackNextSeasonCheck->show();

    if (watched > 0) {
      m_markWatchedBtn->setText(QString("Watched (S%1)").arg(watched));
      CommonUi::setStyleVariant(m_markWatchedBtn, CommonUi::StyleVariant::Success);
    } else {
      m_markWatchedBtn->setText("Mark as watched");
      CommonUi::setStyleVariant(m_markWatchedBtn, CommonUi::StyleVariant::DarkGreen);
    }
    m_markWatchedBtn->setEnabled(true);
    m_updateProgressBtn->setVisible(false);
  }

  setMarkWatchedIcon(m_markWatchedBtn,
                     s->isCompleted() || (s->isTV() && s->hasWatchedUnits()));

  if (!isItemDeleted) {
    m_deleteBtn->setEnabled(true);
    m_deleteBtn->setText(m_confirmingDelete ? "Confirm deletion" : "✕ Remove");
    m_deleteBtn->setToolTip(QString());
    CommonUi::setStyleVariant(m_deleteBtn, CommonUi::StyleVariant::Error);
    m_permanentDeleteBtn->setEnabled(false);
    m_permanentDeleteBtn->setVisible(false);
  }

  m_ignoreBtn->setEnabled(!isItemDeleted);
  m_fullyIgnoreBtn->setEnabled(!isItemDeleted && s->isIgnored);
  m_fullyIgnoreBtn->setVisible(!isItemDeleted && s->isIgnored);
  if (s->isIgnored) {
    m_ignoreBtn->setText("✓ Ignored");
    m_ignoreBtn->setToolTip("Unignore title");
    CommonUi::setStyleVariant(m_ignoreBtn, CommonUi::StyleVariant::Muted);
    setTextStyle(m_seasonsLabel, {DimText, FontScale::Sm, true});
    m_seasonsLabel->setText("Title is ignored (moved to bottom of list)");
  } else {
    m_ignoreBtn->setText("Ignore");
    m_ignoreBtn->setToolTip("Ignore title (move to bottom of list)");
    CommonUi::clearStyleVariant(m_ignoreBtn);
  }

  updateAiringSuffix(s, isItemDeleted);

  m_statusInfoLabel->setText(s->status.isEmpty() ? "" : QString("Status: %1").arg(s->status));
  m_statusInfoLabel->setVisible(!s->status.isEmpty());

  m_inlineWatchOrder->setItem(isItemDeleted ? nullptr : s);

  updateRatings(*s, isItemDeleted);

  const bool isAnime = s->tags.contains("ANIME", Qt::CaseInsensitive);
  const bool hasAnimeGenre = s->genres.contains("Anime", Qt::CaseInsensitive);
  const bool isVideo = s->isMovie() || s->isTV();
  // AniList already models anime franchises.
  const bool showsRelated = isVideo && !isAnime && !hasAnimeGenre;
  const int relatedCount = showsRelated ? m_presenter->relatedTitlesCount(s->id) : 0;
  if (showsRelated && !isItemDeleted) {
    m_presenter->ensureRelatedTitlesLoaded(s->id);
  }
  m_recommendationsBtn->setVisible(!isItemDeleted && isAnime);
  m_recommendationsBtn->setEnabled(!isItemDeleted && isAnime);
  m_relatedBtn->setText(relatedCount > 0 ? QStringLiteral("Related (%1)").arg(relatedCount)
                                         : QStringLiteral("Related"));
  m_relatedBtn->setVisible(!isItemDeleted && showsRelated);
  m_relatedBtn->setEnabled(!isItemDeleted && showsRelated && relatedCount > 0);

  // The watch order takes the panel's leftover height only when the title has
  // one; otherwise its row (the tracking checkboxes) keeps its own height.
  const bool hasWatchOrder = !isItemDeleted && (isAnime || s->isManga() || s->isNovel());
  // The row's view toggle swaps the table for the SeriesGraph heatmap in the
  // same space; a series without a watch order already shows it there, under
  // the "Force new season tracking" row.
  const bool showsRatings = hasWatchOrder && m_inlineWatchOrder->showsRatings();
  const bool wantsSeriesGraph = !isItemDeleted && (showsRatings || (s->isTV() && !hasWatchOrder));
  const QString seriesGraphBlockedReason =
      s->isUnreleased()
          ? QStringLiteral("SeriesGraph is unavailable for unreleased titles.")
          : isSeriesGraphDisabled(s->id)
                ? QStringLiteral("SeriesGraph is disabled for this title.")
                : QString();
  const bool showsSeriesGraph = wantsSeriesGraph && seriesGraphBlockedReason.isEmpty();
  // The dialog button stays usable for any series: the inline panel hides
  // itself when the watch order owns the space, and a hidden button would
  // otherwise take the only route to the dialog with it. Trashed titles do not
  // present the control as actionable.
  m_seriesGraphBtn->setEnabled(!isItemDeleted && s->isTV() && seriesGraphBlockedReason.isEmpty());
  m_seriesGraphBtn->setToolTip(seriesGraphBlockedReason.isEmpty()
                                   ? QStringLiteral("Open SeriesGraph in a dialog")
                                   : seriesGraphBlockedReason);
  const bool panelActivated = showsSeriesGraph && !m_seriesGraphPanelActive;
  m_seriesGraphPanelActive = showsSeriesGraph;
  if (showsSeriesGraph) {
    m_seriesGraphPanel->setShow(s);
  } else if (wantsSeriesGraph) {
    m_seriesGraphPanel->setBlockedMessage(seriesGraphBlockedReason);
  } else {
    m_seriesGraphPanel->setShow(nullptr);
  }
  m_seriesGraphPanel->setVisible(wantsSeriesGraph);
  if (panelActivated) {
    emit seriesGraphPanelActivated();
  }
  const bool alignContentTop = s->isBook() || s->isMovie();
  m_bottomSpacer->changeSize(0, 0, QSizePolicy::Minimum,
                             alignContentTop ? QSizePolicy::Expanding : QSizePolicy::Minimum);
  if (auto *box = qobject_cast<QBoxLayout *>(m_inlineWatchOrder->parentWidget()->layout())) {
    box->setStretchFactor(m_inlineWatchOrder, hasWatchOrder && !showsRatings ? 1 : 0);
    box->setStretchFactor(m_seriesGraphPanel, wantsSeriesGraph ? 1 : 0);
    box->setStretch(box->count() - 1, alignContentTop ? 1 : 0);
    box->invalidate();
  }

  m_openImdbBtn->setEnabled(!isItemDeleted);
  m_openImdbBtn->setText(providerName(*s));
  m_openImdbBtn->setToolTip(QStringLiteral("Open this title on %1").arg(providerName(*s)));
  const bool torrentPlayback = m_model->lastPlaybackIsTorrent(s->id);
  const QString recordedHistoryPath = torrentPlayback
                                          ? m_model->lastTorrentPath(s->id)
                                          : m_model->lastWatchedPath(s->id);
  const int torrentSeason = torrentPlayback ? torrentSeasonForItem(*s) : 0;
  const QString torrentCode =
      torrentPlayback ? TorrentMeta::episodeCode(recordedHistoryPath, torrentSeason) : QString();
  if (torrentPlayback) {
    showTorrentFramePreview(recordedHistoryPath, torrentCode);
  } else {
    // Relocating and canonicalizing on a slow mount froze the window; do it off-thread.
    resolveHistoryPath(recordedHistoryPath, s->localPath,
                       m_model->lastWatchedPosition(s->id, recordedHistoryPath));
  }
  updateNextEpisodeButton();

  const TorrentMeta::Episode torrentEpisode =
      TorrentMeta::episodeFromPath(recordedHistoryPath, torrentSeason);
  const QPair<int, int> watchedEpisode = torrentPlayback
                                             ? qMakePair(torrentEpisode.season, torrentEpisode.episode)
                                             : seasonEpisodeNumbersFromPath(recordedHistoryPath);
  m_seriesGraphPanel->setWatchedEpisode(watchedEpisode.first, watchedEpisode.second,
                                        m_currentEpisodeFinished);
  const QString historyEpisodeCode = watchedEpisode.first > 0 && watchedEpisode.second > 0
                                         ? QStringLiteral("S%1E%2")
                                               .arg(watchedEpisode.first, 2, 10, QLatin1Char('0'))
                                               .arg(watchedEpisode.second, 2, 10, QLatin1Char('0'))
                                         : QStringLiteral("S??E??");
  m_watchHistoryBtn->setText(historyEpisodeCode);
  // The dropdown carries the newest plays for every kind of title, including
  // movies whose recorded paths carry no episode code; the old label only
  // appeared when a code could be parsed from the last path.
  const bool hasViewHistory = m_historyProvider && !s->viewHistory.isEmpty();
  m_watchHistoryBtn->setVisible(hasViewHistory);
  m_watchHistoryBtn->setToolTip(hasViewHistory ? QStringLiteral("Latest watch history")
                                               : QString());

  if (isItemDeleted) {
    m_posterLabel->setToolTip(QString());
  } else if (!s->synopsis.isEmpty()) {
    m_posterLabel->setToolTip(s->synopsis);
  } else {
    m_posterLabel->setToolTip("No synopsis available.");
    m_presenter->ensureSynopsisFor(*s);
  }

  const QPixmap poster = m_presenter->cachedPoster(s->id);
  if (poster.cacheKey() != m_posterSource.cacheKey()) {
    m_posterSource = poster;
    m_posterDisplay = QPixmap();
  }
  if (!m_posterSource.isNull()) {
    applyPosterPixmap();
  } else {
    m_posterLabel->setPixmap(QPixmap());
    m_posterLabel->setText("[Loading poster…]");
    applyPosterPixmap();
    m_presenter->ensurePosterFor(*s);
  }

  refreshPlaylistPanel();
}

void ItemDetailsWidget::updateAiringSuffix(const MediaItem *item, bool isItemDeleted) {
  const bool wantsAiring = item && !isItemDeleted && !item->isIgnored && item->isTV() &&
                           item->tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive);
  if (!wantsAiring) {
    m_airingItemId.clear();
    m_airingRequestedAnilistId = 0;
    m_airing = {};
    return;
  }
  if (!m_presenter->hasClient()) {
    return;
  }
  // The title usually resolves to the finished first season; the watch order
  // knows which season airs. Wait for the startup snapshots so the lookup uses
  // the real AniList id instead of a title search.
  const quint64 availableId = m_presenter->airingAnilistIdFor(item->id);
  if (m_presenter->listFetchPending()) {
    return;
  }
  // One lookup per selected title; the summary is rebuilt on every model
  // update, so a cached schedule is what gets re-applied. A record that later
  // supplies the real AniList id replaces a title-only request once.
  if (m_airingItemId == item->id &&
      (m_airingRequestedAnilistId > 0 || availableId == 0)) {
    applyAiringSuffix();
    return;
  }
  m_airingItemId = item->id;
  m_airingRequestedAnilistId = availableId;
  m_airing = {};
  const QString itemId = item->id;
  const QPointer<ItemDetailsWidget> self(this);
  m_presenter->fetchAnimeAiring(
      item->title, availableId,
      [self, itemId](bool ok, const AniListAiringSchedule &schedule) {
        if (!self || self->m_airingItemId != itemId) {
          return;
        }
        self->m_airing = ok ? schedule : AniListAiringSchedule();
        self->applyAiringSuffix();
      });
}

// Scores ride along on the item the daemon refreshed on its provider-check
// cycle, so opening a title never costs a lookup. Each provider's badge is
// independent: a missing score only hides that provider's badge.
void ItemDetailsWidget::updateRatings(const MediaItem &item, bool isItemDeleted) {
  if (isItemDeleted || (!item.isMovie() && !item.isTV())) {
    clearProviderRating(m_imdbRatingBadge);
    clearProviderRating(m_anilistRatingBadge);
    m_imdbRatingUrl.clear();
    m_anilistRatingUrl.clear();
    return;
  }

  if (item.imdbRating.value_or(0.0f) > 0.0f) {
    // The GraphQL source needs a client-name header a browser link cannot send,
    // so the badge opens the title page instead of the API answer.
    m_imdbRatingUrl = MediaItem::providerUrlForId(item.id);
    showProviderRating(m_imdbRatingBadge, QStringLiteral("IMDB"), *item.imdbRating,
                       item.imdbVotes.value_or(0), m_imdbRatingUrl);
  } else {
    clearProviderRating(m_imdbRatingBadge);
    m_imdbRatingUrl.clear();
  }

  const bool isAnime = item.id.startsWith(QStringLiteral("al:")) ||
                       item.tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive) ||
                       item.genres.contains(QStringLiteral("Anime"), Qt::CaseInsensitive);
  if (!isAnime || item.anilistRating.value_or(0.0f) <= 0.0f) {
    clearProviderRating(m_anilistRatingBadge);
    m_anilistRatingUrl.clear();
    return;
  }
  // Zero means the watch order could not name the season; the badge shows S?.
  m_anilistRatingUrl = anilistRatingUrl(item);
  showProviderRating(m_anilistRatingBadge, QStringLiteral("ANILIST"), *item.anilistRating,
                     item.anilistVotes.value_or(0), m_anilistRatingUrl,
                     static_cast<int>(item.anilistSeason.value_or(0)));
}

QString ItemDetailsWidget::anilistRatingUrl(const MediaItem &item) const {
  if (!item.anilistId.has_value() || *item.anilistId <= 0) {
    return {};
  }
  const quint64 animeId = static_cast<quint64>(*item.anilistId);
  const WatchOrderRecord record = m_presenter->cachedWatchOrder(item.id);
  if (const WatchOrderStoredEntry *entry = record.entryFor(animeId);
      entry && !entry->node.siteUrl.isEmpty()) {
    return entry->node.siteUrl;
  }
  // A season tracked as its own row has no record of its own; its franchise
  // row still knows the AniList page for the entry the score came from.
  for (const WatchOrderRecord &candidate : m_presenter->cachedWatchOrdersById()) {
    if (const WatchOrderStoredEntry *entry = candidate.entryFor(animeId);
        entry && !entry->node.siteUrl.isEmpty()) {
      return entry->node.siteUrl;
    }
  }
  return QStringLiteral("https://anilist.co/anime/%1").arg(animeId);
}

void ItemDetailsWidget::applyAiringSuffix() {
  if (!m_airing.next.has_value() || m_activeImdbId != m_airingItemId ||
      m_seasonsLabel->text().trimmed().isEmpty()) {
    return;
  }
  const QDate airDate = m_airing.next->airDate().toLocalTime().date();
  QString suffix;
  if (m_airingSuffixRelative && airDate.isValid()) {
    // "in 6 days" is what the up-to-date summary is for: the exact date alone
    // made the viewer do the arithmetic against today. Both sides are local on
    // purpose -- unlike the rule engine's UTC comparisons, this is the day the
    // viewer will see the episode on their own clock.
    const int days = QDate::currentDate().daysTo(airDate);
    const QString when = days < 0    ? airDate.toString(QStringLiteral("d MMM yyyy"))
                         : days == 0 ? QStringLiteral("today")
                         : days == 1 ? QStringLiteral("tomorrow")
                                     : QStringLiteral("in %1 days").arg(days);
    suffix = QStringLiteral(" - Next ep %1: %2 (%3)")
                 .arg(m_airing.next->episode)
                 .arg(when, airDate.toString(QStringLiteral("d MMM yyyy")));
  } else {
    suffix = airDate.isValid() ? QStringLiteral("  •  Next ep %1: %2")
                                     .arg(m_airing.next->episode)
                                     .arg(airDate.toString(QStringLiteral("d MMM yyyy")))
                               : QStringLiteral("  •  Next ep %1").arg(m_airing.next->episode);
  }
  m_seasonsLabel->setText(m_seasonsLabel->text() + suffix);
  // The scheduled episode is the live part of the summary, so it takes the
  // label's colour: yellow, whichever state its own text described. Inherit
  // keeps the size of the state style and the label's current weight.
  setTextStyle(m_seasonsLabel,
               {WarningText, FontScale::Inherit, m_seasonsLabel->font().bold()});
}
