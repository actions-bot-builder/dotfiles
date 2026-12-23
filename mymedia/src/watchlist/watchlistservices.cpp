#include "watchlist/watchlistservices.h"

#include "catalogue/cataloguecontroller.h"
#include "media/streamassignmentservice.h"
#include "watchlist/relatedpanelcontroller.h"
#include "watchlist/watchlistactioncontroller.h"
#include "watchlist/watchlistclient.h"

WatchlistServices::WatchlistServices(WatchlistClient *client, ImdbApi *imdbApi,
                                     QObject *parent,
                                     StreamAssignmentService *streamAssignments)
    : QObject(parent), m_client(client),
      m_catalogue(new CatalogueController(client, imdbApi, this)),
      m_streamAssignments(streamAssignments
                              ? streamAssignments
                              : new StreamAssignmentService(
                                    StreamAssignmentStore::defaultFilePath(), this)) {}

WatchlistActionController *WatchlistServices::createActionController(WatchlistModel *model,
                                                                     QObject *parent) {
  return new WatchlistActionController(model, m_client, parent);
}

RelatedPanelController *WatchlistServices::createRelatedPanelController(WatchlistModel *model,
                                                                        QObject *parent) {
  return new RelatedPanelController(m_client, model, m_catalogue, parent);
}
