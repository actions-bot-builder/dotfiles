#pragma once

#include "core/config.h"
#include "library/kindlelibrary.h"

#include <QList>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>

class CatalogueController;
class WatchlistClient;
class WatchlistModel;
struct MediaItem;

/// Coordinates Kindle imports and cover review for the watchlist library:
/// merging device state with existing items, queued OpenLibrary cover lookups,
/// poster status updates and review-item ignore decisions. Dialogs and menus
/// call this controller instead of reaching into the catalogue or client
/// facets directly.
class KindleController : public QObject {
  Q_OBJECT
public:
  KindleController(WatchlistModel *model, CatalogueController *catalogue,
                   WatchlistClient *client, const Config &config,
                   QObject *parent = nullptr);

  void setConfig(const Config &config);
  KindleLibrary::Connection connection() const { return m_connection; }
  KindleLibrary *kindleLibrary() { return &m_kindleLibrary; }

  QSet<QString> existingIds() const;
  QSet<QString> ignoredIds() const;

  void importBook(const KindleBook &book);
  void setKindleIgnored(const QString &id, bool ignored);
  void ignorePosterReviewItem(const QString &id);

  QStringList posterReviewIds() const;
  int posterReviewCount() const;
  QList<QPair<QString, QString>> posterReviewEntries() const;

  /// Applies a cover URL to an existing item (or the fallback during a create).
  bool applyCoverToItem(const QString &id, const QString &coverUrl,
                        const MediaItem *fallback = nullptr);
  /// Applies a hand-picked cover and marks its poster status as manual.
  bool applyManualCover(const QString &id, const QString &coverUrl);

  /// Device fields replace reading state, while local library fields survive a
  /// re-import. Exposed for the Kindle import regression tests.
  static MediaItem mergedBookItem(const KindleBook &book, const MediaItem *existing);

signals:
  void warningRequested(const QString &message);
  void successRequested(const QString &message);
  void coverReviewChanged();

private:
  WatchlistModel *m_model = nullptr;
  CatalogueController *m_catalogue = nullptr;
  WatchlistClient *m_client = nullptr;
  KindleLibrary m_kindleLibrary;
  KindleLibrary::Connection m_connection;
};
