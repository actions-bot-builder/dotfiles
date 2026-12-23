#pragma once

#include <QRect>
#include <QString>

namespace CommonUi {

/// One clickable/hoverable region inside a delegate-painted item. Shared by
/// the card delegate and the standard list item delegate so the latter does
/// not have to include the whole card delegate machinery.
struct CardAction {
  /// Hit area in viewport coordinates (usually derived from option.rect).
  QRect rect;
  /// Identifier passed to actionClicked(). -1 means no action.
  int actionId = -1;
  QString tooltip;
  Qt::CursorShape cursor = Qt::PointingHandCursor;
};

}