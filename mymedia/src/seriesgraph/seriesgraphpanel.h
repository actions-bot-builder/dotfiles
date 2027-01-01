#pragma once

#include "seriesgraph/seriesgraphdialog.h"

#include <common-qt/heatmap_grid_widget.h>

#include <QWidget>

struct MediaItem;
class QLabel;
class QScrollArea;
class QTimer;
class QResizeEvent;
class WatchlistClient;
namespace CommonUi { class SmallButton; }

/// The SeriesGraph episode heatmap as a panel of the watchlist's details pane:
/// the same table the full dialog shows, without its season filter, legend or
/// episode synopsis box. Shown for series that have no watch order table.
class SeriesGraphPanel : public QWidget {
  Q_OBJECT
public:
  explicit SeriesGraphPanel(QWidget *parent = nullptr, SeriesGraphLoader *loader = nullptr);

  void setController(WatchlistClient *controller);

  /// Loads the ratings for `show` unless that title is already on screen. A
  /// null item clears the panel; its owner hides it.
  void setShow(const MediaItem *show);
  /// Clears any loaded graph and shows why fetching is skipped.
  void setBlockedMessage(const QString &message);
  void resumeLoading();

  /// How long a selection must settle before the ratings are fetched. Three
  /// hundred milliseconds in the app; tests that only wait for the fetch
  /// shorten it.
  void setLoadDelay(int msec);

  /// Outlines the episode last watched for this show in the error colour;
  /// `{0, 0}` clears the marker. `finished` controls whether that episode is
  /// also slashed as verified watched.
  void setWatchedEpisode(int seasonNumber, int episodeNumber, bool finished = false);
  void setDialogButton(CommonUi::SmallButton *button);

protected:
  void resizeEvent(QResizeEvent *event) override;

private:
  void onStatusChanged(const QString &status);
  void onShowResolved(const SeriesGraphShow &show);
  void onSeasonsReady(const QList<SeriesGraphSeason> &seasons, quint32 startSeason);
  void onAiringScheduleReady(const AniListAiringSchedule &schedule);
  void updateShowLabel();
  void showContextMenu(const QPoint &globalPos);
  void reload();
  WatchlistClient *m_controller = nullptr;
  SeriesGraphLoader *m_loader = nullptr;
  CommonUi::HeatmapGridWidget *m_graphView = nullptr;
  QScrollArea *m_scrollArea = nullptr;
  QLabel *m_showLabel = nullptr;
  QLabel *m_statusLabel = nullptr;
  /// Holds the fetch until the selection settles, so arrowing through the list
  /// requests one show, not one per row.
  QTimer *m_loadTimer = nullptr;
  QString m_showId;
  QString m_title;
  QString m_imdbId;
  quint32 m_watchedSeasons = 0;
  QList<SeriesGraphSeason> m_seasons;
  int m_watchedSeason = 0;
  int m_watchedEpisode = 0;
  bool m_watchedEpisodeFinished = false;
  SeriesGraphShow m_resolvedShow;
  AniListAiringSchedule m_airing;
  CommonUi::SmallButton *m_dialogButton = nullptr;
};
