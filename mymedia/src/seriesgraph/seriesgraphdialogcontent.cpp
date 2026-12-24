#include "seriesgraph/seriesgraphdialog.h"
#include "core/config.h"
#include "core/models.h"
#include "app/styles.h"
#include "watchorder/watchordermodels.h"

#include <common-qt/browser_launcher.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QGraphicsBlurEffect>


bool SeriesGraphDialog::eventFilter(QObject *obj, QEvent *event) {
  if ((obj == m_episodeDetailOverview || obj == m_episodeDetailOverview->viewport()) &&
      event->type() == QEvent::MouseButtonRelease) {
    auto *me = static_cast<QMouseEvent *>(event);
    if (me->button() == Qt::LeftButton && !m_spoilerRevealed) {
      setSynopsisRevealed(true);
      return true;
    }
  }

  // Escape dismisses the result list without closing the whole dialog.
  if (m_searchPopoverVisible && event->type() == QEvent::KeyPress) {
    auto *ke = static_cast<QKeyEvent *>(event);
    if (ke->key() == Qt::Key_Escape) {
      hideSearchPopover();
      return true;
    }
  }

  // Qt hides the overlay only when we ask; dismiss it on any click that lands
  // outside the results list or the search field. Hit-test the global position
  // rather than the receiver object: some platform plugins deliver the press
  // to a non-widget receiver, and hiding on that press would swallow the
  // release that activates a clicked result.
  if (m_searchPopoverVisible && event->type() == QEvent::MouseButtonPress) {
    auto *me = static_cast<QMouseEvent *>(event);
    const QPoint globalPos = me->globalPosition().toPoint();
    const bool inPopover =
        m_searchPopover->rect().contains(m_searchPopover->mapFromGlobal(globalPos));
    const bool inSearch = m_searchEdit->rect().contains(m_searchEdit->mapFromGlobal(globalPos));
    if (!inPopover && !inSearch) {
      hideSearchPopover();
    }
  }
  if (obj == this && event->type() == QEvent::Resize && m_searchPopoverVisible) {
    updateSearchPopoverPosition();
  }

  // Keep the visible flag in sync when something else hides the overlay.
  if (obj == m_searchPopover && (event->type() == QEvent::Hide || event->type() == QEvent::Close)) {
    m_searchPopoverVisible = false;
  }

  return QDialog::eventFilter(obj, event);
}

void SeriesGraphDialog::startSearch(const QString &title, bool useOverride) {
  m_loader->load(title, m_show.progress.value_or(0), seriesGraphImdbId(m_show.id), 0,
                 useOverride ? m_show.id : QString());
}

void SeriesGraphDialog::onShowResolved(const SeriesGraphShow &show) {
  const QString title = seriesGraphDisplayTitle(show);
  m_titleLabel->setText(title);
  setWindowTitle(QString("%1 — SeriesGraph Episode Ratings").arg(title));
  m_matchWarningLabel->setVisible(show.matchWarning());
  if (show.matchWarning()) {
    m_matchWarningLabel->setToolTip(
        QStringLiteral("SeriesGraph matched IMDb id %1, not this item's %2. "
                       "Set a SeriesGraph ID from the watchlist heatmap's context menu.")
            .arg(show.imdbId.isEmpty() ? QStringLiteral("unknown") : show.imdbId,
                 show.expectedImdbId));
  }
  m_showSynopsisLabel->setText(show.synopsis.trimmed());
  m_showSynopsisLabel->setVisible(!show.synopsis.trimmed().isEmpty());
}

void SeriesGraphDialog::onSeasonsReady(const QList<SeriesGraphSeason> &seasons, quint32) {
  // The announced episodes arrive in a second emission that only adds cells to
  // the seasons already listed, so the filter keeps the user's choice then.
  bool sameSeasons = seasons.size() == m_seasons.size();
  for (int i = 0; sameSeasons && i < seasons.size(); ++i) {
    sameSeasons = seasons[i].seasonNumber == m_seasons[i].seasonNumber;
  }

  m_seasons = seasons;
  updateSummaryHeader();

  if (!sameSeasons) {
    m_seasonFilterCombo->blockSignals(true);
    m_seasonFilterCombo->clear();
    m_seasonFilterCombo->addItem("Show all seasons", 1);
    for (const auto &s : m_seasons) {
      m_seasonFilterCombo->addItem(QString("From Season %1").arg(s.seasonNumber), s.seasonNumber);
    }
    // The popup always opens on the full run; the inline panel keeps its
    // watched-season window.
    m_seasonFilterCombo->setCurrentIndex(0);
    m_seasonFilterCombo->blockSignals(false);
  }

  applySeasonFilter();
}

void SeriesGraphDialog::onAiringScheduleReady(const AniListAiringSchedule &schedule) {
  m_airing = schedule;
  if (!m_seasons.isEmpty()) {
    updateSummaryHeader();
  }
}

void SeriesGraphDialog::updateSummaryHeader() {
  double totalSum = 0.0;
  int totalEpisodes = 0;
  int upcomingEpisodes = 0;
  for (const auto &s : m_seasons) {
    for (const auto &ep : s.episodes) {
      if (ep.announced) {
        upcomingEpisodes++;
      } else if (ep.rating > 0.0) {
        totalSum += ep.rating;
        totalEpisodes++;
      }
    }
  }
  const double overallAvg = totalEpisodes > 0 ? (totalSum / totalEpisodes) : 0.0;

  QString summary = QString("Overall Avg: %1  •  %2 Seasons  •  %3 Episodes")
                        .arg(QString::number(overallAvg, 'f', 2))
                        .arg(m_seasons.size())
                        .arg(totalEpisodes);
  if (m_airing.next.has_value()) {
    const QDate airDate = m_airing.next->airDate().toLocalTime().date();
    summary += QString("  •  Next ep %1: %2")
                   .arg(m_airing.next->episode)
                   .arg(airDate.toString(QStringLiteral("d MMM yyyy")));
  }
  if (upcomingEpisodes > 0) {
    summary += QString("  •  %1 announced").arg(upcomingEpisodes);
  }
  m_statusLabel->setText(summary);
}

void SeriesGraphDialog::onSeasonFilterChanged(int) {
  applySeasonFilter();
}

void SeriesGraphDialog::applySeasonFilter() {
  const quint32 startSeason = static_cast<quint32>(m_seasonFilterCombo->currentData().toInt());
  // "You are here": outline the episode this title was last played on.
  const QPair<int, int> watchedEpisode = seasonEpisodeNumbersFromPath(m_show.lastPlayedPath());
  const quint32 watchedSeasons = m_show.isTV() ? m_show.progress.value_or(0) : 0;
  populateSeriesGraphHeatmap(m_graphView, m_seasons, startSeason, watchedEpisode.first,
                             watchedEpisode.second, watchedSeasons);
}

void SeriesGraphDialog::onEpisodeSelected(const SeriesGraphEpisode &episode) {
  m_currentSelectedEpisode = episode;
  const QString title = QString("S%1E%2: %3   •   ★ %4 (%5 reviews)   •   Aired: %6")
                                    .arg(episode.seasonNumber)
                                    .arg(episode.episodeNumber)
                                    .arg(episode.name.isEmpty() ? "Episode" : episode.name)
                                    .arg(QString::number(episode.rating, 'f', 1))
                                    .arg(episode.votes)
                                    .arg(episode.airDate.isEmpty() ? "Unknown" : episode.airDate);
  m_episodeDetailTitle->setText(title);
  // The label clips instead of widening the dialog, so the full line stays
  // readable on hover.
  m_episodeDetailTitle->setToolTip(title);

  const bool hasOverview = !episode.overview.trimmed().isEmpty();
  m_episodeDetailOverview->setPlainText(hasOverview ? episode.overview
                                                    : "(No episode overview available)");
  setSynopsisRevealed(!hasOverview);

  m_openImdbEpisodeBtn->setEnabled(!episode.tconst.isEmpty());
}

void SeriesGraphDialog::setSynopsisRevealed(bool revealed) {
  m_spoilerRevealed = revealed;
  m_overviewBlur->setEnabled(!revealed);
  // Revealed text sits flat on the panel; the spoiler cover is a panel surface
  // so the blur has its own edge.
  CommonUi::setStyleVariant(m_episodeDetailOverview,
                            revealed ? CommonUi::StyleVariant::Flat
                                     : CommonUi::StyleVariant::Panel);
  CommonUi::setTextStyle(m_episodeDetailOverview,
                         {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Base, false});
  m_episodeDetailOverview->viewport()->setCursor(revealed ? Qt::ArrowCursor
                                                          : Qt::PointingHandCursor);
  m_episodeDetailOverview->setToolTip(
      revealed ? QString() : QStringLiteral("Click to reveal synopsis (spoiler protection)"));
}

void SeriesGraphDialog::onEpisodeActivated(const SeriesGraphEpisode &episode) {
  if (!episode.tconst.isEmpty()) {
    CommonUi::openUrlInBrowser(MediaItem::providerUrlForId(episode.tconst));
  }
}

void SeriesGraphDialog::toggleTranspose() {
  const bool nowTransposed = !m_graphView->isTransposed();
  m_graphView->setTransposed(nowTransposed);
  m_transposeBtn->setText(nowTransposed ? "⇄ Transpose (Seasons as Columns)"
                                        : "⇄ Transpose (Seasons as Rows)");
}
