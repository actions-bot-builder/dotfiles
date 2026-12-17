// Column indices and row helpers shared by the inline watch-order sources.
#pragma once

#include "watchlist/inlinewatchorderwidget.h"
#include "media/streamassignments.h"
#include "watchlist/watchordertable.h"

#include "core/models.h"
#include <common-qt/perf_timer.h>
#include <common-qt/widgets.h>
#include "core/styles.h"
#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistmodel.h"

#include <common-qt/browser_launcher.h>
#include <common-qt/combo_box_delegate.h>
#include <common-qt/context_menu.h>
#include <common-qt/icons.h>
#include <common-qt/item_editor_guard.h>
#include <common-qt/searchable_item_picker_dialog.h>
#include <common-qt/small_button.h>
#include <common-qt/table_action_column.h>
#include <common-qt/table_widget.h>

#include <QCursor>
#include <QEvent>
#include <QFileInfo>
#include <QTableWidgetItem>



using LinkWatchlistItemDialog = CommonUi::SearchableItemPickerDialog<MediaItem>;


namespace inlinewatchorder_detail {

inline constexpr int kTitleColumn = 0;
inline constexpr int kFormatColumn = 1;
inline constexpr int kEpisodesColumn = 2;
inline constexpr int kReleasedColumn = 3;
inline constexpr int kStatusColumn = 4;
inline constexpr int kActionsColumn = 5;
inline constexpr int kRowHeight = 26;

inline bool isReadingEntry(const WatchOrderStoredEntry &entry) {
  return entry.section == WatchOrderSection::Reading;
}

inline QString newBadgeText(const AniListAnimeNode &node) {
  if (node.format == QLatin1String("MANGA")) {
    return QStringLiteral("NEW MANGA");
  }
  if (node.format == QLatin1String("NOVEL")) {
    return QStringLiteral("NEW LIGHT NOVEL");
  }
  if (node.format == QLatin1String("ONE_SHOT")) {
    return QStringLiteral("NEW ONE-SHOT");
  }
  return QStringLiteral("NEW ANIME");
}

/// Assignment target this watch-order row maps to: a season of the title for a
/// main storyline series row, the title's own `movie` target on a movie item,
/// otherwise the row's AniList special/movie.
inline QString assignmentTargetKey(const WatchOrderStoredEntry &entry, const WatchOrderRecord &record,
                            bool isMovieItem) {
  if (isMovieItem && record.anilistId > 0 && entry.node.id == record.anilistId) {
    return QStringLiteral("movie");
  }
  if (entry.section == WatchOrderSection::Main) {
    const int season = WatchOrderTable::displaySeason(entry);
    if (season > 0) {
      return streamAssignmentSeasonKey(season);
    }
  }
  return entry.node.id > 0 ? streamAssignmentAniListKey(entry.node.id) : QString();
}


} // namespace inlinewatchorder_detail
