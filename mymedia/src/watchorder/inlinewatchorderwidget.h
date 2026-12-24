#pragma once

#include "watchorder/watchordermodels.h"

#include <common-qt/empty_state.h>

#include <QHash>
#include <QSet>
#include <QVector>
#include <QWidget>

class WatchlistClient;
class StreamAssignmentService;
class WatchlistModel;
struct MediaItem;

class QCheckBox;
class QHBoxLayout;
class QLabel;
class QMenu;

namespace CommonUi {
class SmallButton;
class TableWidget;
}
/// Inline AniList watch order table shared with the full watch order dialog.
class InlineWatchOrderWidget : public QWidget {
  Q_OBJECT
public:
  explicit InlineWatchOrderWidget(WatchlistModel *model,
                                  StreamAssignmentService *streamAssignments = nullptr,
                                  QWidget *parent = nullptr);

  /// Shows the watch order for anime and manga items; hides the table otherwise.
  void setItem(const MediaItem *item);

  /// Binds the shared client that owns record lookups, mutations and the
  /// AniList airing answers for ongoing season rows.
  void setController(WatchlistClient *controller);

  /// The details panel's "Force new season tracking" checkbox belongs in this
  /// row, in front of the title's own tracking checkbox.
  void setTrackNextSeasonsCheck(QCheckBox *check);

  /// Tracks the side named by this row's checkbox: the manga/novel side on
  /// anime rows, the anime side on manga rows.
  void setTrackedSides(bool trackAnime, bool trackManga);

  /// True while the owner's SeriesGraph panel is shown in place of the table.
  bool showsRatings() const { return m_showsRatings; }

  QMenu *createTableContextMenu(quint64 id);

signals:
  void trackedSideToggled(bool track);

  /// The row's view toggle changed; the owner swaps the table and graph panel.
  void ratingsToggled(bool showRatings);

  /// A related title that is not in the watchlist was asked to be added: the
  /// owner opens the add dialog with `title` searched in `format`'s tab.
  void addShowRequested(const QString &title, const QString &format);

  void viewRequested(const QString &watchlistId);

  void playStreamAssignmentRequested(const QString &targetKey);

private slots:
  void showTableContextMenu(const QPoint &pos);
  void promptLinkEntry(quint64 id);
  void unlinkEntry(quint64 id);
  void resetEntryLink(quint64 id);
  /// Pins which season the entry stands for; the choice is an override, so an
  /// AniList refresh keeps it.
  void promptSeasonEntry(quint64 id);
  void resetEntrySeason(quint64 id);

private:
  void reload();
  /// Cache key of this item's record: its own, or the franchise owner's.
  QString cachedRecordKey() const;
  void render();
  /// Rebuilds only when the watch order or another table input changes; routine
  /// selection and enrichment updates do not recreate the table.
  void renderIfNeeded();
  /// Everything the rows are built from: the item, its flags, the watch order
  /// store stamp, the linked watchlist titles, the model's structure and the
  /// airing answers received.
  QString renderKey() const;
  /// Progress, completion and title of the watchlist items the built rows link
  /// to. A background sync that changes nothing leaves it identical, while a
  /// watched season or a renamed title still invalidates the table.
  QString linkedShowsFingerprint() const;
  /// Tracks title changes that affect row actions/status, independent of the
  /// model revision (which can change on a no-op refresh).
  QString showsStructureFingerprint() const;
  void populateRow(int row, const WatchOrderStoredEntry &entry, const QList<MediaItem> &watchlist);
  /// Repaints the rows of one AniList entry after its airing answer arrived,
  /// instead of rebuilding every row of the franchise.
  void refreshAiringRow(quint64 nodeId);
  /// Fetches the airing schedule of every ongoing (RELEASING) row once per
  /// session; the reply refreshes that row with its next episode.
  void ensureAiringSchedules(const QList<WatchOrderStoredEntry> &entries);
  QString episodeCellText(const AniListAnimeNode &node) const;
  QString nextEpisodeSuffix(const AniListAnimeNode &node) const;
  void setShowsRatings(bool showRatings);
  void persistEntryMutation(quint64 id, const QString &field, const QString &value, bool clear = false);
  void setEntryWatched(quint64 id, bool watched);
  /// Excludes row `id` from the watch order (or restores it). The choice is an
  /// override, so it survives an AniList refresh.
  void setEntryIgnored(quint64 id, bool ignored);
  QString trackCheckLabel() const;

  WatchlistModel *m_model = nullptr;
  WatchlistClient *m_controller = nullptr;
  StreamAssignmentService *m_streamAssignments = nullptr;
  QHash<quint64, AniListAiringSchedule> m_airing;
  QSet<quint64> m_airingRequested;
  QString m_itemId;
  QString m_title;
  bool m_isAnime = false;
  bool m_isManga = false;
  bool m_isMovie = false;
  bool m_trackAnime = false;
  bool m_trackManga = false;
  bool m_rendering = false;
  bool m_loaded = false;
  bool m_showsRatings = true;
  WatchOrderRecord m_record;
  QString m_renderKey;
  quint64 m_airingVersion = 0;
  /// AniList entry id of each built row, for the per-row airing refresh.
  QVector<quint64> m_rowEntryIds;
  /// Watchlist id each built row links to (empty when it is not in the list).
  QStringList m_rowLinkedIds;
  CommonUi::TableWidget *m_table = nullptr;
  QHBoxLayout *m_headerRow = nullptr;
  CommonUi::EmptyState *m_emptyState = nullptr;
  QCheckBox *m_trackSideCheck = nullptr;
  CommonUi::SmallButton *m_ratingsToggle = nullptr;
  QSet<QString> m_assignedTargets;
};
