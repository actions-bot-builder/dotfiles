#pragma once

#include "core/models.h"
#include "seriesgraph/seriesgraphloader.h"
#include "seriesgraph/seriesgraphmodel.h"

#include <common-qt/async_search_picker_dialog.h>
#include <common-qt/confirm_button.h>
#include <common-qt/heatmap_grid_widget.h>

#include <QComboBox>
#include <QDialog>
#include <QGraphicsBlurEffect>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QUrl>

// Dialog showing SeriesGraph season and rating data.

class WatchlistClient;

namespace CommonUi {
class NetworkImageCache;
}
class CatalogueController;

class SeriesGraphDialog : public QDialog {
  Q_OBJECT
public:
  /// `controller` resolves the graph through the daemon, including an ongoing
  /// anime's AniList episodes.
  explicit SeriesGraphDialog(const MediaItem &show, QWidget *parent = nullptr,
                             WatchlistClient *controller = nullptr,
                             SeriesGraphLoader *loader = nullptr,
                             CatalogueController *catalogue = nullptr);
  ~SeriesGraphDialog() override;

protected:
  bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
  void startSearch(const QString &title, bool useOverride = true);
  void onShowResolved(const SeriesGraphShow &show);
  void onSeasonsReady(const QList<SeriesGraphSeason> &seasons, quint32 startSeason);
  void onSeasonFilterChanged(int index);
  void onEpisodeSelected(const SeriesGraphEpisode &episode);
  void onEpisodeActivated(const SeriesGraphEpisode &episode);
  void toggleTranspose();
  void openOnSeriesGraphWeb();
  void onSearchResultActivated(const SeriesGraphSearchResult *result);
  void onDefaultSeriesGraphConfirmed();
  void showSearchPopover();
  void hideSearchPopover();
  void initSearchPopover();
  void searchSeriesGraph(const QString &query,
                         std::function<void(QList<SeriesGraphSearchResult>, QString)> done);
  void requestSearchThumbnail(const SeriesGraphSearchResult &result, const QString &key);
  void applySearchThumbnail(const QString &key, const QPixmap &pixmap);
  void loadSelectedSearchResult(const SeriesGraphSearchResult &result);
  void updateSearchPopoverPosition();

private:
  void setupUi();
  void updateSummaryHeader();
  void onAiringScheduleReady(const AniListAiringSchedule &schedule);
  void applySeasonFilter();
  void setSynopsisRevealed(bool revealed);

  MediaItem m_show;
  WatchlistClient *m_controller = nullptr;
  SeriesGraphLoader *m_loader = nullptr;
  SeriesGraphLoader *m_searchLoader = nullptr;
  QList<SeriesGraphSeason> m_seasons;
  AniListAiringSchedule m_airing;

  QLabel *m_titleLabel = nullptr;
  QLabel *m_matchWarningLabel = nullptr;
  QLabel *m_showSynopsisLabel = nullptr;
  QLabel *m_statusLabel = nullptr;
  QLineEdit *m_searchEdit = nullptr;
  QComboBox *m_seasonFilterCombo = nullptr;
  QPushButton *m_transposeBtn = nullptr;
  QPushButton *m_webBtn = nullptr;
  CommonUi::ConfirmButton *m_defaultSeriesGraphBtn = nullptr;

  QScrollArea *m_scrollArea = nullptr;
  CommonUi::HeatmapGridWidget *m_graphView = nullptr;

  QWidget *m_episodeDetailBox = nullptr;
  QLabel *m_episodeDetailTitle = nullptr;
  QPlainTextEdit *m_episodeDetailOverview = nullptr;
  QGraphicsBlurEffect *m_overviewBlur = nullptr;
  bool m_spoilerRevealed = false;
  QPushButton *m_openImdbEpisodeBtn = nullptr;
  SeriesGraphEpisode m_currentSelectedEpisode;

  CommonUi::AsyncSearchPickerWidget<SeriesGraphSearchResult> *m_searchPicker = nullptr;
  CommonUi::NetworkImageCache *m_posterCache = nullptr;
  QWidget *m_searchPopover = nullptr;
  QVBoxLayout *m_searchPopoverLayout = nullptr;
  QTimer m_searchDebounceTimer;
  bool m_searchPopoverVisible = false;
};
