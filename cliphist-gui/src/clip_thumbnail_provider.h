#pragma once

#include "clipentry.h"

#include <QPixmap>

/// What ClipListModel needs from the browser to paint a binary entry's
/// thumbnail. A narrow interface rather than the concrete ClipHistBrowser: the
/// model test can then supply a fake instead of linking a translation unit's
/// worth of the browser and stubbing its members out of line.
struct IClipDecoder {
  virtual ~IClipDecoder() = default;

  /// Cached thumbnail for `entryId`, or a null pixmap when not decoded yet.
  virtual QPixmap thumbnail(const QString &entryId) const = 0;
  /// What a row paints while its thumbnail is still being decoded.
  virtual QPixmap placeholderIcon() const = 0;
  /// Asks for `entry`'s bytes to be decoded in the background.
  virtual void requestDecode(const ClipEntry &entry) = 0;
};
