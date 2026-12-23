#include "library/kindlecontroller.h"

#include "catalogue/cataloguecontroller.h"
#include "core/models.h"
#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistmodel.h"

#include <common-qt/prelude.h>

#include <QPointer>

#include <utility>

namespace {

KindleLibrary::Connection connectionFromConfig(const Config &config) {
  KindleLibrary::Connection connection;
  connection.host = config.kindleHost;
  connection.port = config.kindlePort;
  connection.user = config.kindleUser;
  connection.documentsDir = config.kindleDocumentsDir;
  return connection;
}

} // namespace

KindleController::KindleController(WatchlistModel *model, CatalogueController *catalogue,
                                   WatchlistClient *client, const Config &config,
                                   QObject *parent)
    : QObject(parent), m_model(model), m_catalogue(catalogue), m_client(client),
      m_connection(connectionFromConfig(config)) {
  if (m_catalogue) {
    connect(m_catalogue, &CatalogueController::bookSearchQueueDrained, this,
            [this](int failed, const QString &error) {
              if (failed <= 0) {
                return;
              }
              emit warningRequested(
                  failed == 1
                      ? QStringLiteral("1 Kindle cover could not be looked up: %1").arg(error)
                      : QStringLiteral("%1 Kindle covers could not be looked up: %2")
                            .arg(failed)
                            .arg(error));
            });
  }
}

void KindleController::setConfig(const Config &config) {
  m_connection = connectionFromConfig(config);
}

QSet<QString> KindleController::existingIds() const {
  return m_model ? m_model->allImdbIds() : QSet<QString>();
}

QSet<QString> KindleController::ignoredIds() const {
  QSet<QString> ignored;
  if (!m_model) {
    return ignored;
  }
  for (const MediaItem &item : m_model->allShowsRef()) {
    if (item.kindleIgnored) {
      ignored.insert(item.id);
    }
  }
  return ignored;
}

MediaItem KindleController::mergedBookItem(const KindleBook &book, const MediaItem *existing) {
  MediaItem item = KindleLibrary::toMediaItem(book);
  // Re-import keeps the fields the device knows nothing about -- notes, tags,
  // flags, cover, dates -- and takes only the reading state from KOReader.
  if (existing) {
    MediaItem merged = *existing;
    merged.title = item.title;
    merged.type = item.type;
    merged.unitName = item.unitName;
    if (!item.creator.isEmpty()) {
      merged.creator = item.creator;
    }
    if (item.totalUnits.has_value()) {
      merged.totalUnits = item.totalUnits;
    }
    if (item.progress.has_value()) {
      merged.progress = item.progress;
    }
    // A finished book only carries a completion date while KOReader still has
    // its sidecar; keep the stored date when the device no longer reports one.
    if (item.completedAt.isValid()) {
      merged.completedAt = item.completedAt;
    }
    item = merged;
  }
  // The create carries the reading date: a separate patch could arrive before
  // the item exists on the daemon.
  if (!book.lastRead.isEmpty()) {
    item.lastRead = book.lastRead;
  }
  return item;
}

void KindleController::importBook(const KindleBook &book) {
  if (!m_model || !m_client) {
    return;
  }
  const QString id = KindleLibrary::toMediaItem(book).id;
  const MediaItem *existing = m_model->showById(id);
  // The review dialog's ignore action is a permanent "never import this again":
  // honour it here too, so no other path can sneak the book back in.
  if (existing && existing->kindleIgnored) {
    return;
  }
  const MediaItem item = mergedBookItem(book, existing);
  m_client->addItem(item);

  // A cover the user picked by hand outranks anything the catalogue suggests.
  if (item.posterStatus == QStringLiteral("manual")) {
    return;
  }

  // Always search, even for an existing id: a failed cover lookup is exactly
  // what a re-import fixes. Queued, not fired, so 120 books don't send 120
  // searches at once.
  const QString query = KindleLibrary::openLibraryQuery(book);
  if (!m_catalogue || !m_catalogue->hasClient()) {
    return;
  }
  QPointer<KindleController> guard(this);
  qDebug().noquote()
      << QStringLiteral("[Kindle import] searching OpenLibrary for \"%1\" (%2)").arg(query, id);
  m_catalogue->enqueueBookSearch(
      query, [guard, id, book, item,
              query](bool ok, const QList<BookSearchResult> &results) {
        if (!guard) {
          return;
        }
        if (!ok) {
          // Unreachable catalogue says nothing about the match, so don't flag
          // the book; bookSearchQueueDrained reports the real reason.
          qWarning().noquote()
              << QStringLiteral("[Kindle import] no cover search for \"%1\": %2")
                     .arg(query, guard->m_catalogue->lastBookError());
          return;
        }
        const int index = KindleLibrary::bestOpenLibraryMatch(book, results);
        if (index < 0) {
          qDebug().noquote() << QStringLiteral(
                                    "[Kindle import] \"%1\": %2 result(s), none confident enough")
                                    .arg(query)
                                    .arg(results.size());
          const MediaItem *current = guard->m_model ? guard->m_model->showById(id) : nullptr;
          const bool hasCover = current ? !current->coverUrl.isEmpty() : !item.coverUrl.isEmpty();
          if (!hasCover) {
            guard->m_client->setItemPosterStatus(id, QStringLiteral("review"));
          }
          return;
        }
        const BookSearchResult &match = results.at(index);
        if (match.coverUrl.isEmpty() || !guard->applyCoverToItem(id, match.coverUrl, &item)) {
          qWarning().noquote()
              << QStringLiteral("[Kindle import] \"%1\": match %2 has no usable cover")
                     .arg(query, match.id);
          guard->m_client->setItemPosterStatus(id, QStringLiteral("review"));
          return;
        }
        qDebug().noquote()
            << QStringLiteral("[Kindle import] \"%1\" -> %2 (%3)")
                   .arg(query, match.id, match.coverUrl);
        guard->m_client->setItemPosterStatus(id, QStringLiteral("auto"));
      });
}

void KindleController::setKindleIgnored(const QString &id, bool ignored) {
  if (m_client) {
    m_client->setItemKindleIgnored(id, ignored);
  }
}

void KindleController::ignorePosterReviewItem(const QString &id) {
  if (!m_client) {
    return;
  }
  m_client->setItemKindleIgnored(id, true);
  m_client->setItemPosterStatus(id, QString());
  emit coverReviewChanged();
}

QStringList KindleController::posterReviewIds() const {
  QStringList ids;
  if (!m_model) {
    return ids;
  }
  for (const MediaItem &item : m_model->allShowsRef()) {
    if (item.posterStatus == QStringLiteral("review")) {
      ids.append(item.id);
    }
  }
  return ids;
}

int KindleController::posterReviewCount() const {
  return posterReviewIds().size();
}

QList<QPair<QString, QString>> KindleController::posterReviewEntries() const {
  QList<QPair<QString, QString>> entries;
  for (const QString &id : posterReviewIds()) {
    const MediaItem *item = m_model ? m_model->showById(id) : nullptr;
    entries.append({id, item ? item->title : id});
  }
  return entries;
}

bool KindleController::applyCoverToItem(const QString &id, const QString &coverUrl,
                                        const MediaItem *fallback) {
  if (!m_model || !m_client || !m_catalogue) {
    return false;
  }
  const QString cover = coverUrl.trimmed();
  const MediaItem *item = m_model->showById(id);
  if (!item) {
    item = fallback;
  }
  if (!item || item->id.trimmed().isEmpty() || cover.isEmpty()) {
    return false;
  }
  MediaItem updated = *item;
  updated.coverUrl = cover;
  // The daemon stores cover_url; the cache write only makes it show at once.
  m_client->addItem(updated);
  m_catalogue->fetchPoster(id, cover, false);
  return true;
}

bool KindleController::applyManualCover(const QString &id, const QString &coverUrl) {
  if (!m_model || !m_client) {
    return false;
  }
  const MediaItem *item = m_model->showById(id);
  if (!item) {
    return false;
  }
  const QString title = item->title;
  if (!applyCoverToItem(id, coverUrl)) {
    return false;
  }
  m_client->setItemPosterStatus(id, QStringLiteral("manual"));
  emit successRequested(QStringLiteral("Cover updated for %1.").arg(title));
  return true;
}
