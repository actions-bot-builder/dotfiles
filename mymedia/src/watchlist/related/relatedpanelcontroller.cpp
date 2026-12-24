#include "watchlist/related/relatedpanelcontroller.h"

#include "catalogue/cataloguecontroller.h"
#include "api/watchlistclient.h"
#include "watchlist/model/watchlistmodel.h"

#include <QAbstractItemModel>
#include <QPointer>

#include <algorithm>

namespace {

/// Premiere rows depend on titles, dates and visibility, not on notes or
/// playback badges. Editing a note must not reset the panel's list.
bool affectsPremieres(const QVector<int> &roles) {
  if (roles.isEmpty()) {
    return true;
  }
  constexpr int relevantRoles[] = {
      Qt::DisplayRole,
      WatchlistModel::TitleRole,
      WatchlistModel::TypeRole,
      WatchlistModel::IsDeletedRole,
      WatchlistModel::IsIgnoredRole,
      WatchlistModel::NextAirDateRole,
      WatchlistModel::PremiereStartedRole,
      WatchlistModel::PremiereSeasonRole,
      WatchlistModel::LatestSeasonRole,
  };
  return std::any_of(std::begin(relevantRoles), std::end(relevantRoles),
                     [&roles](int role) { return roles.contains(role); });
}

} // namespace

RelatedPanelController::RelatedPanelController(WatchlistClient *client,
                                               WatchlistModel *watchlistModel,
                                               CatalogueController *catalogue, QObject *parent)
    : QObject(parent), m_client(client), m_watchlistModel(watchlistModel),
      m_catalogue(catalogue), m_model(new RelatedItemsModel(this)) {
  if (m_watchlistModel) {
    connect(m_watchlistModel, &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex &, const QModelIndex &, const QVector<int> &roles) {
              if (affectsPremieres(roles)) {
                refreshPremiereItems();
              }
            });
    // Optimistic mutations and reloads reset the watchlist model without a
    // dataChanged signal; premiere visibility must follow those too.
    connect(m_watchlistModel, &QAbstractItemModel::modelReset, this,
            &RelatedPanelController::refreshPremiereItems);
  }
}

QString RelatedPanelController::relatedTabLabel() const {
  return QStringLiteral("Related (%1)").arg(m_model->relatedCount());
}

QString RelatedPanelController::premieresTabLabel() const {
  return QStringLiteral("Premieres (%1)").arg(m_model->premiereCount());
}

void RelatedPanelController::refreshRelatedItems() {
  if (!m_client) {
    return;
  }
  const QPointer<RelatedPanelController> guard(this);
  m_client->fetchRelatedItems([guard](bool success, const QList<RelatedItem> &items) {
    // An unreachable daemon is not an empty list: keep what is already shown.
    if (!guard || !success) {
      return;
    }
    guard->m_model->setItems(items);
  });
}

void RelatedPanelController::refreshPremiereItems() {
  if (!m_watchlistModel) {
    return;
  }
  const QList<MediaItem> &allShows = m_watchlistModel->allShowsRef();
  if (!m_watchlistModel->hasSessionDeletedItems()) {
    m_model->setPremieres(relatedPremiereEntries(allShows, CommonUi::Dates::today()));
    return;
  }
  QList<MediaItem> shows;
  shows.reserve(allShows.size());
  for (const MediaItem &item : allShows) {
    if (!m_watchlistModel->isSessionDeleted(item.id)) {
      shows.append(item);
    }
  }
  m_model->setPremieres(relatedPremiereEntries(shows, CommonUi::Dates::today()));
}

void RelatedPanelController::setMode(RelatedItemsModel::Mode mode) {
  m_model->setMode(mode);
}

void RelatedPanelController::hideRelatedItem(const QString &relatedId) {
  if (!m_client || relatedId.isEmpty()) {
    return;
  }
  // Drop the row immediately; the daemon filters the title from every later
  // answer. A refused hide puts the row back by reading the feed again.
  m_model->removeRelatedId(relatedId);
  const QPointer<RelatedPanelController> guard(this);
  m_client->hideRelatedItem(relatedId, [guard](bool success) {
    if (guard && !success) {
      guard->refreshRelatedItems();
    }
  });
}

void RelatedPanelController::requestThumbnails(const QList<QModelIndex> &visibleRows) {
  if (!m_catalogue) {
    return;
  }
  QList<QModelIndex> rows = visibleRows;
  if (rows.isEmpty()) {
    const int lastRow = std::min(m_model->rowCount() - 1, 39);
    for (int row = 0; row <= lastRow; ++row) {
      rows.append(m_model->index(row, 0));
    }
  }
  if (m_model->mode() == RelatedItemsModel::Premieres) {
    for (const QModelIndex &index : rows) {
      const QString showId = index.data(RelatedItemsModel::SourceIdRole).toString();
      if (showId.isEmpty()) {
        continue;
      }
      if (const MediaItem *show =
              m_watchlistModel ? m_watchlistModel->showById(showId) : nullptr) {
        m_catalogue->ensurePosterFor(*show);
      }
      m_catalogue->requestThumbnail(showId);
    }
    return;
  }
  for (const QModelIndex &index : rows) {
    // The daemon resolves both artwork URLs with the answer, so a row only
    // downloads its bytes: no poster lookup is issued from here.
    const QString sourceId = index.data(RelatedItemsModel::SourceIdRole).toString();
    const QString sourcePosterUrl =
        index.data(RelatedItemsModel::SourcePosterUrlRole).toString();
    if (!sourceId.isEmpty() && !sourcePosterUrl.isEmpty()) {
      m_catalogue->fetchPoster(sourceId, sourcePosterUrl);
    }
    const QString relatedId = index.data(RelatedItemsModel::RelatedIdRole).toString();
    const QString posterUrl = index.data(RelatedItemsModel::PosterUrlRole).toString();
    if (!relatedId.isEmpty() && !posterUrl.isEmpty()) {
      m_catalogue->fetchPoster(relatedId, posterUrl);
    }
    m_catalogue->requestThumbnail(sourceId);
    m_catalogue->requestThumbnail(relatedId);
  }
}

QString RelatedPanelController::targetIdAt(int row) const {
  if (!m_model || !m_watchlistModel) {
    return {};
  }
  if (m_model->mode() == RelatedItemsModel::Premieres) {
    const PremiereEntry *premiere = m_model->premiereAt(row);
    return premiere ? premiere->id : QString();
  }
  const RelatedItem *related = m_model->itemAt(row);
  if (!related) {
    return {};
  }
  // The left poster is the title the relation was found under. A click comes
  // back to that original title's details; adding the relation itself is the
  // menu's "Add to watchlist".
  const MediaItem *source = m_watchlistModel->showById(related->sourceId);
  if (source && !source->isDeleted && !m_watchlistModel->isSessionDeleted(source->id)) {
    return source->id;
  }
  return {};
}
