#pragma once

#include "watchorder/watchordermodels.h"

#include <QColor>
#include <QStringList>

#include <functional>

// Shared column definitions and cell helpers for watch-order tables.

class QTableWidgetItem;

namespace CommonUi {
class TableWidget;
}

namespace WatchOrderTable {

inline constexpr int kEntryIdRole = Qt::UserRole + 1;
/// " [S2]"-style tag the Title cell paints after the title, in light blue.
inline constexpr int kSeasonTagRole = Qt::UserRole + 2;

QColor seasonTagColor();

/// The season a row is displayed as, or 0 when the row is not a season of the
/// title (a movie, a special, the manga side).
int displaySeason(const WatchOrderStoredEntry &entry);

struct SharedColumns {
  int title = 0;
  int format = 1;
  int episodes = -1;
  int released = 2;
};

/// Installs the shared column behaviour: explicit cell editing for the Type and
/// Status columns, hover, copy, and the title/format click handlers.
void configure(CommonUi::TableWidget *table, int titleColumn, int formatColumn, int statusColumn,
               QObject *context, std::function<void(QTableWidgetItem *)> onFormatChanged);

void populateSharedCells(CommonUi::TableWidget *table, int row, const WatchOrderStoredEntry &entry,
                         const WatchOrderRecord &record, const SharedColumns &columns);

/// Item role holding the Status cell's action labels (see statusActions()).
/// A cell without them (a NEW badge, a reading row with no linked item) is not
/// editable.
inline constexpr int kStatusActionsRole = Qt::UserRole + 3;

/// Labels the Status cell's dropdown offers for a row. `allowWatchedActions` is
/// false for a season row already covered by the item's progress: its watched
/// status is locked, so only the ignore toggle stays possible.
QStringList statusActions(bool ignored, bool allowWatchedActions);

/// Status cell: paints the row's status and opens the same dropdown editor the
/// Type column uses. The chosen action is applied by the entry id in the title
/// cell, so a row rebuilt under the popup cannot receive the wrong one.
void configureStatusColumn(CommonUi::TableWidget *table, int statusColumn, int titleColumn,
                           std::function<void(quint64 id, bool watched)> applyWatched,
                           std::function<void(quint64 id, bool ignored)> applyIgnored);

}
