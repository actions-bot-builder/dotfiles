#include "cover_thumbs.h"
#include "cover_art.h"
#include <common-qt/media_artwork.h>
#include <common-qt/theme.h>
#include <common-qt/prelude.h>
#include <common-qt/widgets.h>


#include "../metadata/tag_reader.h"

#include <common-qt/image_utils.h>
#include <common-qt/qt_queued_callable.h>

#include <QIcon>
#include <QPainter>
#include <QRunnable>

static void initializePlaylistIconsResource() {
  Q_INIT_RESOURCE(playlist_icons);
}

namespace CoverThumbs {
namespace {

/// A thumbnail costs its pixels, plus what the key it is filed under weighs. An
/// imageless entry -- "nothing to draw" -- costs only the key.
qint64 entryBytes(const QImage &image, const QString &key) {
  return static_cast<qint64>(image.sizeInBytes()) + key.size() * 2 + 64;
}

/// Fits an artist image into a transparent square of `sidePx`. The reader is
/// told the size first, so the full-resolution picture never exists in memory.
QImage imageFileThumbnail(const QString &path, int sidePx) {
  const QImage image = CommonUi::ImageUtils::readScaledToFit(path, QSize(sidePx, sidePx));
  if (image.isNull()) {
    return {};
  }

  const QImage fitted = image.scaled(QSize(sidePx, sidePx), Qt::KeepAspectRatio,
                                     Qt::SmoothTransformation);
  if (fitted.size() == QSize(sidePx, sidePx) && !image.hasAlphaChannel()) {
    return fitted.convertToFormat(QImage::Format_RGB16);
  }

  QImage square(sidePx, sidePx, QImage::Format_ARGB32_Premultiplied);
  square.fill(Qt::transparent);
  QPainter painter(&square);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
  const QRect target((sidePx - fitted.width()) / 2, (sidePx - fitted.height()) / 2,
                     fitted.width(), fitted.height());
  painter.drawImage(target, fitted);
  return square;
}

} // namespace

Cache::Cache(Loader loader, QObject *parent)
    : QObject(parent), m_loader(std::move(loader)) {
  m_pool = new QThreadPool(this);
  // Two reads at a time keeps a screenful arriving during a scroll without
  // spending a thread on rows the user has already passed.
  m_pool->setMaxThreadCount(kMaxInFlight);

  m_idleEviction = new QTimer(this);
  m_idleEviction->setSingleShot(true);
  m_idleEviction->setInterval(kIdleEvictionMs);
  connect(m_idleEviction, &QTimer::timeout, this, &Cache::evictScrolledOut);
}

Cache::~Cache() {
  // A read still running when the view closes has to finish before we do: its
  // answer comes back to this object.
  m_pool->clear();
  m_pool->waitForDone();
}

void Cache::setVisible(const QList<Item> &items) {
  m_wanted.clear();
  m_wantedOrder.clear();
  m_onScreen.clear();
  QStringList window;
  window.reserve(items.size());
  for (const Item &item : items) {
    if (item.key.isEmpty() || item.source.isEmpty() || m_wanted.contains(item.key)) {
      continue;
    }
    m_wanted.insert(item.key, item);
    m_wantedOrder.append(item.key);
    window.append(item.key);
    if (item.onScreen) {
      m_onScreen.insert(item.key);
    }
  }

  // A row that left the window is not worth keeping: nothing will ask for it
  // until it scrolls back.
  for (auto it = m_entries.begin(); it != m_entries.end();) {
    if (!m_wanted.contains(it.key())) {
      m_bytesUsed -= it.value().bytes;
      it = m_entries.erase(it);
    } else {
      ++it;
    }
  }

  // Repainting the rows already on screen is not a scroll: reads waiting in the
  // queue stay queued, and the idle eviction only arms once the view moves.
  if (window == m_window && m_onScreen == m_windowOnScreen) {
    return;
  }
  const bool scrolled = !m_window.isEmpty();
  m_window = std::move(window);
  m_windowOnScreen = m_onScreen;
  m_trimmed = false;

  m_queue.clear();
  for (const QString &key : std::as_const(m_wantedOrder)) {
    if (!m_entries.contains(key) && !m_loading.contains(key)) {
      m_queue.append(key);
    }
  }
  pump();
  // Only a view that moved has a margin worth dropping later; one that never
  // scrolled keeps what the first paint needed and runs no timer at all.
  if (scrolled) {
    m_idleEviction->start();
  }
}

QImage Cache::image(const QString &key) {
  if (key.isEmpty()) {
    return {};
  }
  const auto entry = m_entries.find(key);
  if (entry == m_entries.end()) {
    return {};
  }
  entry->lastUsed = ++m_clock;
  return entry->image;
}

bool Cache::hasImage(const QString &key) const {
  const auto entry = m_entries.constFind(key);
  return entry != m_entries.constEnd() && !entry->image.isNull();
}

bool Cache::isKnown(const QString &key) const { return m_entries.contains(key); }

bool Cache::isWanted(const QString &key) const {
  return m_wanted.contains(key) && (!m_trimmed || m_onScreen.contains(key));
}

void Cache::invalidate(const QString &key) {
  forget(key);
  m_queue.removeAll(key);
  // Dropping the key from the in-flight set is what makes a read of the old
  // picture come back as an answer this cache no longer recognises.
  m_loading.remove(key);
  if (isWanted(key)) {
    m_queue.prepend(key);
    pump();
  }
}

void Cache::clear() {
  m_entries.clear();
  m_bytesUsed = 0;
  m_wanted.clear();
  m_wantedOrder.clear();
  m_onScreen.clear();
  m_window.clear();
  m_windowOnScreen.clear();
  m_queue.clear();
  m_loading.clear();
  m_trimmed = false;
  m_idleEviction->stop();
}

void Cache::setSidePx(int sidePx) {
  sidePx = std::clamp(sidePx, 1, kThumbMaxPx);
  if (sidePx == m_sidePx) {
    return;
  }
  m_sidePx = sidePx;
  clear();
}

void Cache::setByteBudget(qint64 bytes) {
  m_byteBudget = std::max<qint64>(bytes, 0);
  evictToBudget();
}

void Cache::setIdleEvictionMs(int ms) { m_idleEviction->setInterval(std::max(0, ms)); }

void Cache::insertImage(const QString &key, QImage image) {
  if (!m_loading.remove(key)) {
    return; // invalidated or cleared while reading; nothing left to schedule.
  }

  if (!isWanted(key)) {
        // The row left the window while it was being read.
        pump();
        return;
    }
    Entry entry;
  if (!image.isNull()) {
    if (image.hasAlphaChannel()) {
      entry.image = image.format() == QImage::Format_ARGB32_Premultiplied
                        ? std::move(image)
                        : image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    } else {
      entry.image = image.format() == QImage::Format_RGB16 ? std::move(image)
                                                           : image.convertToFormat(QImage::Format_RGB16);
    }
  }
  entry.bytes = entryBytes(entry.image, key);
  entry.lastUsed = ++m_clock;

  forget(key);
  m_entries.insert(key, std::move(entry));
  m_bytesUsed += m_entries.value(key).bytes;

  evictToBudget();
  pump();

  if (hasImage(key) && isWanted(key)) {
    emit thumbnailReady(key);
  }
}

void Cache::evictToBudget() {
  while (m_bytesUsed > m_byteBudget && !m_entries.isEmpty()) {
    auto oldest = m_entries.begin();
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
      if (it.value().lastUsed < oldest.value().lastUsed) {
        oldest = it;
      }
    }
    forget(oldest.key());
  }
}

void Cache::evictScrolledOut() {
  // The view has stood still: the preload margin was only there to make the next
  // scroll cheap, and no scroll is coming. Keeping it would cost RAM for nothing.
  m_trimmed = true;
  for (auto it = m_entries.begin(); it != m_entries.end();) {
    if (!m_onScreen.contains(it.key())) {
      m_bytesUsed -= it.value().bytes;
      it = m_entries.erase(it);
    } else {
      ++it;
    }
  }
    QList<QString> pending;
    for (const QString &key : std::as_const(m_queue)) {
        if (isWanted(key)) {
            pending.append(key);
        }
    }
    m_queue = std::move(pending);
    pump();
}

void Cache::forget(const QString &key) {
  const auto entry = m_entries.find(key);
  if (entry == m_entries.end()) {
    return;
  }
  m_bytesUsed -= entry->bytes;
  m_entries.erase(entry);
}

void Cache::pump() {
  while (m_loading.size() < kMaxInFlight && !m_queue.isEmpty()) {
    const QString key = m_queue.takeFirst();
    if (!isWanted(key) || m_entries.contains(key) || m_loading.contains(key)) {
      continue;
    }
    m_loading.insert(key);
    auto load = [this, key, source = m_wanted.value(key).source, sidePx = m_sidePx]() {
      QImage thumb = m_loader(key, source, sidePx);
      QMetaObject::invokeMethod(
          this, CommonUi::detail::QtQueuedCallable{[this, key, thumb = std::move(thumb)]() mutable {
            insertImage(key, std::move(thumb));
          }},
          Qt::QueuedConnection);
    };
    m_pool->start(QRunnable::create(CommonUi::detail::QtQueuedCallable{std::move(load)}));
  }
}

Store::Store(QObject *parent)
    : Cache([](const QString &, const QString &filePath, int sidePx) {
        return TagReader::albumArtThumbnail(filePath, sidePx);
      },
      parent) {
  initializePlaylistIconsResource();
}

void Store::draw(QPainter *painter, const QRect &cell, const QString &key, bool grayscale) {
  if (!painter || key.isEmpty()) {
    return;
  }

  const qreal dpr = painter->device() ? painter->device()->devicePixelRatioF() : 1.0;
  setSidePx(std::max(1, qRound(kThumbLogicalSize * dpr)));
  const QImage cover = image(key);
  if (!cover.isNull()) {
    drawRoundedImage(painter, cell, cover, kThumbCornerRadius, grayscale, QColor());
  } else {
    // Draw the CD placeholder on the elevated frame, inside the rounded border.
    const QColor nocoverColor = CommonUi::themeColor(CommonUi::ColorRole::DimText);
    const QPixmap placeholder =
        CoverArt::nocoverPixmap(cell.width(), dpr, nocoverColor);
    QPainterPath rounded;
    rounded.addRoundedRect(QRectF(cell), kThumbCornerRadius, kThumbCornerRadius);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter->setClipPath(rounded, Qt::IntersectClip);
    painter->fillPath(rounded,
                      CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface));
    if (!placeholder.isNull()) {
      painter->drawPixmap(cell, placeholder);
    }
    painter->restore();

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::ArtworkBorder), 1));
    painter->drawRoundedRect(QRectF(cell).adjusted(0.5, 0.5, -0.5, -0.5),
                             kThumbCornerRadius - 0.5, kThumbCornerRadius - 0.5);
    painter->restore();
  }
}

void Store::setVisibleRows(const QList<Row> &rows) {
  m_cells.clear();
  QList<Item> items;
  items.reserve(rows.size());
  for (const Row &row : rows) {
    if (!row.key.isEmpty() && row.cell.isValid()) {
      m_cells.insert(row.key, row.cell);
    }
    items.append({row.key, row.filePath, row.onScreen});
  }
  setVisible(items);
}

void Store::invalidate(const QString &filePath) {
  if (filePath.isEmpty()) {
    return;
  }
  const QString canonical = QFileInfo(filePath).canonicalFilePath();
  Cache::invalidate(filePath);
  if (!canonical.isEmpty() && canonical != filePath) {
    Cache::invalidate(canonical);
  }
}

ArtistStore::ArtistStore(QObject *parent)
    : Cache([](const QString &, const QString &filePath, int sidePx) {
        return imageFileThumbnail(filePath, sidePx);
      },
      parent) {}

void drawRoundedImage(QPainter *painter, const QRect &cell, const QImage &image,
                      qreal cornerRadius, bool grayscale, const QColor &fallbackFill) {
  const bool circular = cornerRadius >= std::min(cell.width(), cell.height()) / 2.0;
  CommonUi::MediaArtwork::drawRoundedImage(
      painter, cell, image, cornerRadius, grayscale, fallbackFill,
      CommonUi::themeColor(CommonUi::ColorRole::ArtworkBorder), circular ? 2.0 : 1.0);
}

} // namespace CoverThumbs
