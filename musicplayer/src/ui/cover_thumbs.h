#pragma once

#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QPixmap>
#include <QRect>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

// Asynchronous album thumbnail cache and display cells.

class QPainter;
class QThreadPool;
class QTimer;

namespace CoverThumbs {

constexpr int kThumbLogicalSize = 25;
constexpr int kThumbCellLogicalSize = kThumbLogicalSize - 2;
constexpr int kThumbCornerRadius = 3;
constexpr int kColumnWidth = kThumbLogicalSize + 6;

/// Ceiling for decoded thumbnails, in device pixels. The table draws a 23 point
/// square (26 device pixels at the 110% scale this UI is used at), so a larger
/// decode is only ever scaled back down.
constexpr int kThumbMaxPx = 32;

/// Draws `image` (or `fallbackFill` when null) inside `cell` clipped to
/// `cornerRadius`. Reused for both
/// rounded-square album art and circular artist avatars.
void drawRoundedImage(QPainter *painter, const QRect &cell, const QImage &image,
                      qreal cornerRadius, bool grayscale = false,
                      const QColor &fallbackFill = QColor());

/// Secondary byte ceiling for the visible-window cache. Normally the store only
/// holds the active viewport window plus its preload margin, so actual memory
/// stays well under this cap.
constexpr qint64 kDefaultByteBudget = 1 * 1024 * 1024;

/// How long the view has to stand still before the rows that scrolled past are
/// dropped. Long enough that a pause mid-scroll does not throw work away.
constexpr int kIdleEvictionMs = 3000;

/// A row the cache should hold a picture for.
struct Item {
  QString key;
  QString source;
  /// False for the preload margin: kept while scrolling, dropped once the view
  /// stands still.
  bool onScreen = true;
};

/// Decoded thumbnails for the rows a view is showing.
///
/// A picture is read only for a key in the active window, on a worker thread;
/// answers for keys that left the window are dropped on arrival. Memory is
/// bounded twice: entries outside the window go immediately, and the preload
/// margin goes once the view has not moved for `kIdleEvictionMs`. A view that
/// never scrolls never starts that timer.
class Cache : public QObject {
  Q_OBJECT

public:
  /// Decodes `source` into a `sidePx`-square thumbnail, off the GUI thread.
  using Loader = std::function<QImage(const QString &key, const QString &source, int sidePx)>;

  explicit Cache(Loader loader, QObject *parent = nullptr);
  ~Cache() override;

  /// The rows to keep, ordered by decode priority.
  void setVisible(const QList<Item> &items);

  /// The cached picture for `key`, marking it most recently used; null when it
  /// has not arrived yet or cannot be decoded.
  QImage image(const QString &key);

  bool hasImage(const QString &key) const;
  /// Whether the key has been read at all, picture or none.
  bool isKnown(const QString &key) const;

  /// Forgets a key, so a rewritten source is read again.
  void invalidate(const QString &key);
  void clear();

  /// Size the pictures are decoded at, in device pixels. Changing it drops the
  /// cache, since every entry was made for the old size.
  void setSidePx(int sidePx);
  int sidePx() const { return m_sidePx; }

  void setByteBudget(qint64 bytes);
  qint64 byteBudget() const { return m_byteBudget; }
  qint64 bytesUsed() const { return m_bytesUsed; }
  int entryCount() const { return m_entries.size(); }

  void setIdleEvictionMs(int ms);

signals:
  /// A picture became available; the row that asked for it can redraw.
  void thumbnailReady(const QString &key);

private:
  /// An empty `image` is the remembered answer "there is nothing to draw".
  struct Entry {
    QImage image;
    qint64 bytes = 0;
    quint64 lastUsed = 0;
  };

  void pump();
  void insertImage(const QString &key, QImage image);
  void evictToBudget();
  void evictScrolledOut();
  void forget(const QString &key);
  /// Whether the active window still wants `key`, preload margin included until
  /// the idle eviction has run.
  bool isWanted(const QString &key) const;

  Loader m_loader;
  QHash<QString, Entry> m_entries;

  QHash<QString, Item> m_wanted;
  QStringList m_wantedOrder;
  QSet<QString> m_onScreen;
  /// Keys of the last window, in order, so a repaint is told apart from a scroll.
  QStringList m_window;
  QSet<QString> m_windowOnScreen;
  QList<QString> m_queue;
  QSet<QString> m_loading;
  bool m_trimmed = false;

  QThreadPool *m_pool = nullptr;
  QTimer *m_idleEviction = nullptr;

  int m_sidePx = kThumbLogicalSize;
  qint64 m_byteBudget = kDefaultByteBudget;
  qint64 m_bytesUsed = 0;
  quint64 m_clock = 0;

  static constexpr int kMaxInFlight = 2;
};

/// A row of the track table: the name its cover is filed under, the file to
/// open, and the cell the picture belongs in.
struct Row {
  QString key;
  QString filePath;
  QRect cell;
  bool onScreen = true;
};

/// Album art for the rows on screen, decoded from each song's tag.
class Store : public Cache {
  Q_OBJECT

public:
  explicit Store(QObject *parent = nullptr);

  /// Draws this row's cover if the cache has one. Drawing nothing is the answer
  /// both when the file has no art and when its cover has not arrived yet.
  ///
  /// `key` names the song stably -- the same file reached under two paths is one
  /// entry, not two.
  void draw(QPainter *painter, const QRect &cell, const QString &key, bool grayscale = false);

  void setVisibleRows(const QList<Row> &rows);

  /// Forgets the cover under either spelling a file may be keyed by, so a
  /// rewritten embedded picture is read again.
  void invalidate(const QString &filePath);

  /// The cell `key` last asked for a cover in, for the view to repaint.
  QRect lastCellFor(const QString &key) const { return m_cells.value(key); }

  bool hasCover(const QString &key) const { return hasImage(key); }

private:
  QHash<QString, QRect> m_cells;
};

/// Artist avatars for the rows on screen, decoded from the cached JPEG files.
class ArtistStore : public Cache {
  Q_OBJECT

public:
  explicit ArtistStore(QObject *parent = nullptr);
};

} // namespace CoverThumbs
