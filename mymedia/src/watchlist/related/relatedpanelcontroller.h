#pragma once

#include "watchlist/related/relateditemsmodel.h"

#include <QObject>
#include <QString>

class CatalogueController;
class RelatedItemsDelegate;
class WatchlistClient;
class WatchlistModel;
class QModelIndex;
class QListView;

/// Owns the Related/Premieres panel view model and its application workflow:
/// refreshing the daemon feed, projecting premiere rows from the watchlist,
/// requesting thumbnail/poster bytes, hiding related rows, and resolving the
/// title a row click should open. The widget only binds views and buttons.
class RelatedPanelController : public QObject {
  Q_OBJECT
public:
  RelatedPanelController(WatchlistClient *client, WatchlistModel *watchlistModel,
                         CatalogueController *catalogue, QObject *parent = nullptr);

  RelatedItemsModel *itemsModel() const { return m_model; }
  QString relatedTabLabel() const;
  QString premieresTabLabel() const;

  void refreshRelatedItems();
  void refreshPremiereItems();
  void setMode(RelatedItemsModel::Mode mode);
  void hideRelatedItem(const QString &relatedId);

  /// Requests poster/thumbnail bytes for the visible rows, or the first forty
  /// when the view is not laid out yet.
  void requestThumbnails(const QList<QModelIndex> &visibleRows);
  /// The tracked title id a click on `row` should reveal, if any.
  QString targetIdAt(int row) const;

private:
  WatchlistClient *m_client = nullptr;
  WatchlistModel *m_watchlistModel = nullptr;
  CatalogueController *m_catalogue = nullptr;
  RelatedItemsModel *m_model = nullptr;
};
