#pragma once

#include <QObject>

class CatalogueController;
class ImdbApi;
class RelatedPanelController;
class StreamAssignmentService;
class WatchlistActionController;
class WatchlistClient;
class WatchlistModel;

/// Composition-owned bundle of application services used by the watchlist
/// view. The composition root creates it around its WatchlistClient; views and
/// dialogs receive the client and controllers through this bundle.
class WatchlistServices : public QObject {
  Q_OBJECT
public:
  explicit WatchlistServices(WatchlistClient *client, ImdbApi *imdbApi = nullptr,
                             QObject *parent = nullptr,
                             StreamAssignmentService *streamAssignments = nullptr);

  WatchlistClient *client() const { return m_client; }
  CatalogueController *catalogue() const { return m_catalogue; }
  StreamAssignmentService *streamAssignments() const { return m_streamAssignments; }

  WatchlistActionController *createActionController(WatchlistModel *model, QObject *parent);
  RelatedPanelController *createRelatedPanelController(WatchlistModel *model, QObject *parent);

private:
  WatchlistClient *m_client = nullptr;
  CatalogueController *m_catalogue = nullptr;
  StreamAssignmentService *m_streamAssignments = nullptr;
};
