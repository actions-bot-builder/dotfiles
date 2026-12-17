#include "watchlist/watchlistwidget.h"
#include "catalogue/addshowdialog.h"
#include "core/openlibraryclient.h"
#include "library/kindleimportdialog.h"
#include "library/kindlelibrary.h"
#include "library/posterreviewdialog.h"
#include "watchlist/itemdetailswidget.h"

#include <common-qt/status_controller.h>

#include <QDialog>
#include <QPointer>

void WatchlistWidget::importKindleBook(const KindleBook &book) {
  MediaItem item = KindleLibrary::toMediaItem(book);
  const QString id = item.id;
  const MediaItem *existing = m_model ? m_model->showById(id) : nullptr;
  // The review dialog's ignore action is a permanent "never import this again":
  // honour it here too, so no other path can sneak the book back in.
  if (existing && existing->kindleIgnored) {
    return;
  }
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
  m_client->addItem(item);

  // A cover the user picked by hand outranks anything the catalogue suggests.
  if (item.posterStatus == QStringLiteral("manual")) {
    return;
  }

  // Always search, even for an existing id: a failed cover lookup is exactly
  // what a re-import fixes. Queued, not fired, so 120 books don't send 120
  // searches at once.
  const QString query = KindleLibrary::openLibraryQuery(book);
  QPointer<WatchlistWidget> guard(this);
  OpenLibraryClient *catalogue = openLibraryClient();
  if (!catalogue) {
    return;
  }
  qDebug().noquote()
      << QStringLiteral("[Kindle import] searching OpenLibrary for \"%1\" (%2)").arg(query, id);
  catalogue->enqueueSearch(query, [guard, id, book, item,
                                   query](bool ok, const QList<BookSearchResult> &results) {
    if (!guard) {
      return;
    }
    if (!ok) {
      // Unreachable catalogue says nothing about the match, so don't flag the
      // book; queueDrained() reports the real reason.
      qWarning().noquote() << QStringLiteral("[Kindle import] no cover search for \"%1\": %2")
                                  .arg(query, guard->m_openLibrary->lastError());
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
      qWarning().noquote() << QStringLiteral("[Kindle import] \"%1\": match %2 has no usable cover")
                                  .arg(query, match.id);
      guard->m_client->setItemPosterStatus(id, QStringLiteral("review"));
      return;
    }
    qDebug().noquote()
        << QStringLiteral("[Kindle import] \"%1\" -> %2 (%3)").arg(query, match.id, match.coverUrl);
    guard->m_client->setItemPosterStatus(id, QStringLiteral("auto"));
  });
}

OpenLibraryClient *WatchlistWidget::openLibraryClient() {
  if (m_openLibrary) {
    return m_openLibrary;
  }
  m_openLibrary = new OpenLibraryClient(m_client->bookSearcher(), this);
  connect(m_openLibrary, &OpenLibraryClient::queueDrained, this,
          [this](int failed, const QString &error) {
            if (failed <= 0 || !m_statusController) {
              return;
            }
            m_statusController->showWarning(
                failed == 1 ? QStringLiteral("1 Kindle cover could not be looked up: %1").arg(error)
                            : QStringLiteral("%1 Kindle covers could not be looked up: %2")
                                  .arg(failed)
                                  .arg(error));
          });
  return m_openLibrary;
}

void WatchlistWidget::setPosterForItem(const QString &id) {
  const MediaItem *item = m_model ? m_model->showById(id) : nullptr;
  if (!item) {
    return;
  }
  const QString title = item->title;
  AddShowDialog dialog(m_imdbApi, m_config.availableTags, this, m_client);
  dialog.setPurpose(QStringLiteral("Set poster"), QStringLiteral("Use this cover"));
  const QString format = item->isManga() ? QStringLiteral("MANGA")
                         : (item->isNovel() ? QStringLiteral("NOVEL") : QStringLiteral("BOOK"));
  dialog.setPredefinedQuery(KindleLibrary::openLibraryQuery(title, item->creator), QString(),
                            format);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }

  const MediaItem chosen = dialog.selectedItem();
  if (chosen.coverUrl.isEmpty()) {
    if (m_statusController) {
      m_statusController->showWarning(QStringLiteral("That result has no cover art."));
    }
    return;
  }
  if (!applyCoverToItem(id, chosen.coverUrl)) {
    return;
  }
  m_client->setItemPosterStatus(id, QStringLiteral("manual"));
  if (m_statusController) {
    m_statusController->showSuccess(QStringLiteral("Cover updated for %1.").arg(title));
  }
}

bool WatchlistWidget::applyCoverToItem(const QString &id, const QString &coverUrl,
                                       const MediaItem *fallback) {
  const QString cover = coverUrl.trimmed();
  const MediaItem *item = m_model ? m_model->showById(id) : nullptr;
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
  m_imdbApi->fetchPoster(id, cover, false);
  return true;
}

void WatchlistWidget::setCollectionNamePrompt(std::function<QString()> prompt) {
  m_collectionNamePrompt = std::move(prompt);
}

QStringList WatchlistWidget::posterReviewIds() const {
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

int WatchlistWidget::posterReviewCount() const {
  return posterReviewIds().size();
}

void WatchlistWidget::refreshReviewPostersButton() {
  if (!m_reviewPostersBtn) {
    return;
  }
  const int count = posterReviewCount();
  m_reviewPostersBtn->setVisible(count > 0);
  m_reviewPostersBtn->setText(count == 1 ? QStringLiteral("Review 1 book import")
                                         : QStringLiteral("Review %1 book imports").arg(count));
}

void WatchlistWidget::openPosterReview() {
  QList<QPair<QString, QString>> entries;
  for (const QString &id : posterReviewIds()) {
    const MediaItem *item = m_model ? m_model->showById(id) : nullptr;
    entries.append({id, item ? item->title : id});
  }
  PosterReviewDialog dialog(
      entries,
      [this](const QString &id) {
        m_client->setItemKindleIgnored(id, true);
        m_client->setItemPosterStatus(id, QString());
      },
      this);
  connect(&dialog, &PosterReviewDialog::searchRequested, this, &WatchlistWidget::setPosterForItem);
  dialog.exec();
  refreshReviewPostersButton();
}

void WatchlistWidget::assignCollection(const QStringList &ids, const QString &name) {
  for (const QString &id : ids) {
    m_client->setItemCollection(id, name);
  }
  if (m_statusController) {
    m_statusController->showSuccess(
        name.isEmpty()
            ? QStringLiteral("Removed %1 title(s) from their collection.").arg(ids.size())
            : QStringLiteral("Filed %1 title(s) under \"%2\".").arg(ids.size()).arg(name));
  }
}

void WatchlistWidget::openKindleImportDialog() {
  if (m_detailsWidget) {
    m_detailsWidget->flushPendingSaves();
  }

  KindleLibrary::Connection connection;
  connection.host = m_config.kindleHost;
  connection.port = m_config.kindlePort;
  connection.user = m_config.kindleUser;
  connection.documentsDir = m_config.kindleDocumentsDir;

  QPointer<WatchlistWidget> guard(this);
  // Owned by this call: parenting it to the widget kept one KindleLibrary (and
  // its last read result) alive per dialog the user ever opened.
  KindleLibrary library;
  QSet<QString> ignoredIds;
  for (const MediaItem &item : m_model->allShowsRef()) {
    if (item.kindleIgnored) {
      ignoredIds.insert(item.id);
    }
  }
  KindleImportDialog dialog(
      connection, &library, m_model->allImdbIds(), ignoredIds,
      [this](const QString &id, bool ignored) { m_client->setItemKindleIgnored(id, ignored); }, this);
  connect(&dialog, &KindleImportDialog::importRequested, this, [guard](const KindleBook &book) {
    if (guard) {
      guard->importKindleBook(book);
    }
  });
  dialog.exec();
  // The imports arrive asynchronously; refresh so their new progress shows.
  m_client->fetchShows();

  const QStringList review = posterReviewIds();
  if (!review.isEmpty() && m_statusController) {
    m_statusController->showWarning(
        QStringLiteral("%1 imported book(s) have an uncertain OpenLibrary cover; open "
                       "\"Review book imports\" to pick a cover or ignore them.")
            .arg(review.size()));
  }
}
