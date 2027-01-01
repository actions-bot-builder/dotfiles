#include "seriesgraph/seriesgraphpanel.h"
#include <common-qt/ui.h>
#include "api/watchlistclient.h"

#include "core/models.h"
#include "app/styles.h"
#include "watchorder/watchordermodels.h"
#include <common-qt/browser_launcher.h>
#include <common-qt/small_button.h>
#include <QPointer>
#include <QResizeEvent>

#include <common-qt/widgets.h>

SeriesGraphPanel::SeriesGraphPanel(QWidget *parent, SeriesGraphLoader *loader)
  : QWidget(parent), m_loader(loader) {
  setObjectName(QStringLiteral("watchlistSeriesGraphPanel"));

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(6, 4, 6, 6);
  layout->setSpacing(4);

  m_showLabel = new QLabel(this);
  m_showLabel->setObjectName(QStringLiteral("watchlistSeriesGraphTitle"));
  m_showLabel->setTextFormat(Qt::PlainText);
  CommonUi::setTextStyle(m_showLabel,
                         {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Sm, true});
  m_showLabel->hide();
  layout->addWidget(m_showLabel);

  m_statusLabel = new QLabel(this);
  m_statusLabel->setObjectName(QStringLiteral("watchlistSeriesGraphStatus"));
  m_statusLabel->setWordWrap(true);
  m_statusLabel->setAlignment(Qt::AlignCenter);
  m_statusLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  CommonUi::setTextStyle(m_statusLabel,
                         {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Md, false});
  layout->addWidget(m_statusLabel, 1);

  m_scrollArea = new QScrollArea(this);
  m_scrollArea->setObjectName(QStringLiteral("watchlistSeriesGraphScroll"));
  m_scrollArea->setWidgetResizable(true);
  // The graph sits straight on the panel: clear the frame and the viewport fill
  // through the style's flat variant. A stylesheet here would put the scroll
  // area under QStyleSheetStyle, whose scrollbar is the platform one instead of
  // the theme's.
  CommonUi::makeFlat(m_scrollArea);

  m_graphView = new CommonUi::HeatmapGridWidget(m_scrollArea);
  m_graphView->setFocusPolicy(Qt::StrongFocus);
  m_graphView->setObjectName(QStringLiteral("watchlistSeriesGraphView"));
  m_scrollArea->setWidget(m_graphView);
  m_scrollArea->hide();
  layout->addWidget(m_scrollArea, 1);

  if (!m_loader) {
    m_loader = new SeriesGraphLoader(this);
  }
  connect(m_loader, &SeriesGraphLoader::statusChanged, this, &SeriesGraphPanel::onStatusChanged);
  connect(m_loader, &SeriesGraphLoader::showResolved, this, &SeriesGraphPanel::onShowResolved);
  connect(m_loader, &SeriesGraphLoader::seasonsReady, this, &SeriesGraphPanel::onSeasonsReady);
  connect(m_loader, &SeriesGraphLoader::airingScheduleReady, this,
          &SeriesGraphPanel::onAiringScheduleReady);

  setContextMenuPolicy(Qt::CustomContextMenu);
  connect(this, &QWidget::customContextMenuRequested, this,
          [this](const QPoint &pos) { showContextMenu(mapToGlobal(pos)); });
  m_graphView->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_graphView, &QWidget::customContextMenuRequested, this,
          [this](const QPoint &pos) { showContextMenu(m_graphView->mapToGlobal(pos)); });
  m_scrollArea->viewport()->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_scrollArea->viewport(), &QWidget::customContextMenuRequested, this,
          [this](const QPoint &pos) {
            showContextMenu(m_scrollArea->viewport()->mapToGlobal(pos));
          });

  m_loadTimer = new QTimer(this);
  m_loadTimer->setSingleShot(true);
  m_loadTimer->setInterval(300);
  connect(m_loadTimer, &QTimer::timeout, this, [this]() {
    if (!m_showId.isEmpty()) {
      // Fetch the complete graph so watched seasons remain visible for the
      // panel's watched-state overlay.
      m_loader->load(m_title, 0, m_imdbId, 0, m_showId);
    }
  });
}

void SeriesGraphPanel::setLoadDelay(int msec) { m_loadTimer->setInterval(qMax(0, msec)); }

void SeriesGraphPanel::setDialogButton(CommonUi::SmallButton *button) {
  m_dialogButton = button;
  if (m_dialogButton) {
    m_dialogButton->raise();
    m_dialogButton->adjustSize();
    m_dialogButton->move(width() - m_dialogButton->width() - 12,
                         height() - m_dialogButton->height() - 12);
  }
}

void SeriesGraphPanel::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  if (m_dialogButton) {
    m_dialogButton->adjustSize();
    m_dialogButton->move(width() - m_dialogButton->width() - 12,
                         height() - m_dialogButton->height() - 12);
    m_dialogButton->raise();
  }
}

void SeriesGraphPanel::setController(WatchlistClient *controller) {
  m_controller = controller;
  if (m_loader) {
    m_loader->setController(controller);
  }
  if (controller) {
    controller->fetchSeriesGraphOverrides();
  }
}

void SeriesGraphPanel::setWatchedEpisode(int seasonNumber, int episodeNumber, bool finished) {
  m_watchedSeason = seasonNumber;
  m_watchedEpisode = episodeNumber;
  m_watchedEpisodeFinished = finished;
  if (!m_seasons.isEmpty()) {
    populateSeriesGraphHeatmap(m_graphView, m_seasons, 1, seasonNumber, episodeNumber,
                               m_watchedSeasons, finished);
  }
}

void SeriesGraphPanel::setShow(const MediaItem *show) {
  if (show && show->isUnreleased()) {
    setBlockedMessage(QStringLiteral("SeriesGraph is unavailable for unreleased titles."));
    return;
  }
  const QString id = show ? show->id : QString();
  const quint32 watchedSeasons = show && show->isTV() ? show->progress.value_or(0) : 0;
  if (id == m_showId) {
    if (m_watchedSeasons != watchedSeasons) {
      m_watchedSeasons = watchedSeasons;
      if (!m_seasons.isEmpty()) {
        populateSeriesGraphHeatmap(m_graphView, m_seasons, 1, m_watchedSeason,
                                   m_watchedEpisode, m_watchedSeasons,
                                   m_watchedEpisodeFinished);
      }
    }
    return;
  }
  m_showId = id;
  m_title.clear();
  m_imdbId.clear();
  m_watchedSeasons = watchedSeasons;
  m_seasons.clear();
  m_watchedSeason = 0;
  m_watchedEpisode = 0;
  m_watchedEpisodeFinished = false;
  m_resolvedShow = {};
  m_airing = {};
  m_loader->setAnimeContext(QString());
  // Drop the previous title's graph before the new fetch, so a slow reply never
  // paints over another show.
  m_loadTimer->stop();
  m_loader->cancel();
  populateSeriesGraphHeatmap(m_graphView, {}, 1);
  m_graphView->hide();
  m_scrollArea->hide();
  m_showLabel->clear();
  m_showLabel->hide();
  m_statusLabel->clear();
  m_statusLabel->show();

  if (!show) {
    return;
  }
  m_title = show->title;
  // Only query AniList for anime to avoid wasting rate limits on Western series.
  const bool isAnime = show->tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive);
  if (isAnime) {
    const quint64 airingId = m_controller ? m_controller->airingAnilistIdFor(show->id) : 0;
    m_loader->setAnimeContext(m_title, airingId);
  } else {
    m_loader->setAnimeContext(QString());
  }
  m_imdbId = seriesGraphImdbId(show->id);
  m_statusLabel->setText(QStringLiteral("Loading SeriesGraph ratings…"));
  m_loadTimer->start();
}

void SeriesGraphPanel::setBlockedMessage(const QString &message) {
  setShow(nullptr);
  m_statusLabel->setText(message);
  m_statusLabel->show();
}

void SeriesGraphPanel::resumeLoading() {
  if (!m_showId.isEmpty()) {
    reload();
  }
}

void SeriesGraphPanel::onStatusChanged(const QString &status) {
  m_statusLabel->setText(status);
  m_statusLabel->show();
}

void SeriesGraphPanel::onShowResolved(const SeriesGraphShow &show) {
  m_resolvedShow = show;
  updateShowLabel();
}

void SeriesGraphPanel::onAiringScheduleReady(const AniListAiringSchedule &schedule) {
  m_airing = schedule;
  updateShowLabel();
}

void SeriesGraphPanel::updateShowLabel() {
  QString label = seriesGraphDisplayTitle(m_resolvedShow);
  if (m_resolvedShow.matchWarning()) {
    label += QStringLiteral("  ⚠ Not matched");
    m_showLabel->setToolTip(
        QStringLiteral("SeriesGraph matched IMDb id %1, not this item's %2. "
                       "Right-click to set the SeriesGraph ID.")
            .arg(m_resolvedShow.imdbId.isEmpty() ? QStringLiteral("unknown")
                                                 : m_resolvedShow.imdbId,
                 m_resolvedShow.expectedImdbId));
    CommonUi::setTextStyle(m_showLabel,
                           {CommonUi::ColorRole::Orange, CommonUi::FontScale::Sm, true});
  } else {
    m_showLabel->setToolTip(QStringLiteral("SeriesGraph show: %1").arg(label));
    CommonUi::setTextStyle(m_showLabel,
                           {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Sm, true});
  }
  if (m_airing.next.has_value()) {
    const QDate airDate = m_airing.next->airDate().toLocalTime().date();
    label += QStringLiteral("  •  Next ep %1: %2")
                 .arg(m_airing.next->episode)
                 .arg(airDate.toString(QStringLiteral("d MMM yyyy")));
  }
  m_showLabel->setText(label);
  m_showLabel->setVisible(!label.trimmed().isEmpty());
}

void SeriesGraphPanel::reload() {
  if (m_showId.isEmpty()) {
    return;
  }
  m_loadTimer->stop();
  m_loader->cancel();
  m_seasons.clear();
  m_resolvedShow = {};
  m_airing = {};
  populateSeriesGraphHeatmap(m_graphView, {}, 1, m_watchedSeason, m_watchedEpisode,
                             m_watchedSeasons, m_watchedEpisodeFinished);
  m_graphView->hide();
  m_scrollArea->hide();
  m_showLabel->clear();
  m_showLabel->hide();
  m_statusLabel->setText(QStringLiteral("Loading SeriesGraph ratings…"));
  m_statusLabel->show();
  m_loadTimer->start();
}

void SeriesGraphPanel::showContextMenu(const QPoint &globalPos) {
  if (m_showId.isEmpty()) {
    return;
  }

  const qint64 overrideId = m_controller ? m_controller->cachedSeriesGraphOverride(m_showId) : 0;
  const qint64 currentId = overrideId > 0 ? overrideId : m_resolvedShow.id;

  CommonUi::ContextMenu::ContextMenuBuilder menu(this);
  menu.addAction(QStringLiteral("Reload ratings"), [this]() { reload(); });
  menu.addSeparator();
  menu.addAction(overrideId > 0 ? QStringLiteral("Change SeriesGraph ID…")
                                : QStringLiteral("Set SeriesGraph ID…"),
                 [this, currentId]() {
                   bool ok = false;
                   const QString entered = QInputDialog::getText(
                       this, QStringLiteral("SeriesGraph ID"),
                       QStringLiteral("SeriesGraph show ID for \"%1\":").arg(m_title),
                       QLineEdit::Normal, currentId > 0 ? QString::number(currentId) : QString(),
                       &ok);
                   if (!ok) {
                     return;
                   }
                   const qint64 showId = parseSeriesGraphShowId(entered);
                   if (showId <= 0) {
                     CommonUi::showWarning(this, QStringLiteral("SeriesGraph ID"),
                                           QStringLiteral("Enter a numeric SeriesGraph show ID or "
                                                          "a seriesgraph.com show URL."));
                     return;
                   }
                   if (!m_controller) {
                     return;
                   }
                   QPointer<SeriesGraphPanel> self(this);
                   m_controller->setSeriesGraphOverride(m_showId, showId, [self](bool saved) {
                     if (self && saved) {
                       self->reload();
                     }
                   });
                 });
  if (overrideId > 0) {
    menu.addAction(QStringLiteral("Clear SeriesGraph override"), [this]() {
      if (!m_controller) {
        return;
      }
      QPointer<SeriesGraphPanel> self(this);
      m_controller->clearSeriesGraphOverride(m_showId, [self](bool cleared) {
        if (self && cleared) {
          self->reload();
        }
      });
    });
  }
  menu.addSeparator();
  menu.addAction(QStringLiteral("Open on SeriesGraph"), [this, currentId]() {
    if (currentId > 0) {
      CommonUi::openUrlInBrowser(
          QStringLiteral("https://seriesgraph.com/show/%1").arg(currentId));
    } else {
      CommonUi::openUrlInBrowser(
          QStringLiteral("https://seriesgraph.com/search?query=%1")
              .arg(QString::fromUtf8(QUrl::toPercentEncoding(m_title))));
    }
  });
  menu.exec(globalPos);
}

void SeriesGraphPanel::onSeasonsReady(const QList<SeriesGraphSeason> &seasons,
                                     quint32) {
  m_seasons = seasons;
  populateSeriesGraphHeatmap(m_graphView, seasons, 1, m_watchedSeason, m_watchedEpisode,
                             m_watchedSeasons, m_watchedEpisodeFinished);
  m_graphView->show();
  m_scrollArea->show();
  m_statusLabel->clear();
  m_statusLabel->hide();
}
