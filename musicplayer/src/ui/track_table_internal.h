#pragma once

#include "cover_thumbs.h"
#include "../models/track_model.h"

#include <QModelIndex>
#include <QPoint>
#include <QRect>
#include <QSize>

/// A glyph centred in its cell, at the size the column was made for. Positioning
/// from the remaining space avoids QRect::center() biasing even-sized glyphs one
/// pixel left and up in even-sized cells.
inline QRect centeredSquare(const QRect &cell, int side) {
  return QRect(QPoint(cell.left() + (cell.width() - side) / 2,
                      cell.top() + (cell.height() - side) / 2),
               QSize(side, side));
}

/// One entry per song, however it is reached: the name a cover is filed under is
/// the resolved path, the file opened is the one the library found.
inline CoverThumbs::Row coverRowFor(const QModelIndex &index, const QRect &cell,
                                    bool onScreen) {
  const QString filePath = index.data(TrackModel::FilePathRole).toString();
  const QString canonical = index.data(TrackModel::CanonicalPathRole).toString();
  return {canonical.isEmpty() ? filePath : canonical,
          filePath.isEmpty() ? canonical : filePath, cell, onScreen};
}
