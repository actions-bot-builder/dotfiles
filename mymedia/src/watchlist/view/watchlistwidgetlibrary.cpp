#include "watchlist/view/watchlistwidget.h"
#include "catalogue/addshowdialog.h"
#include "catalogue/cataloguecontroller.h"
#include "kindle/kindlecontroller.h"
#include "kindle/kindleimportdialog.h"
#include "kindle/kindlelibrary.h"
#include "kindle/posterreviewdialog.h"
#include "watchlist/view/itemdetailswidget.h"
#include "api/watchlistclient.h"

#include <common-qt/status_controller.h>

#include <QDialog>
#include <QPointer>

void WatchlistWidget::importKindleBook(const KindleBook &book) {
  if (m_kindleController) {
    m_kindleController->importBook(book);
  }
}

void WatchlistWidget::setPosterForItem(const QString &id) {
  const MediaItem *item = m_model ? m_model->showById(id) : nullptr;
  if (!item || !m_kindleController) {
    return;
  }
  const QString title = item->title;
  AddShowDialog dialog(m_catalogue, m_config.availableTags, this);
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
  m_kindleController->applyManualCover(id, chosen.coverUrl);
}

bool WatchlistWidget::applyCoverToItem(const QString &id, const QString &coverUrl,
                                       const MediaItem *fallback) {
  return m_kindleController && m_kindleController->applyCoverToItem(id, coverUrl, fallback);
}

void WatchlistWidget::setCollectionNamePrompt(std::function<QString()> prompt) {
  m_collectionNamePrompt = std::move(prompt);
}

QStringList WatchlistWidget::posterReviewIds() const {
  return m_kindleController ? m_kindleController->posterReviewIds() : QStringList();
}

int WatchlistWidget::posterReviewCount() const {
  return m_kindleController ? m_kindleController->posterReviewCount() : 0;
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
  if (!m_kindleController) {
    return;
  }
  PosterReviewDialog dialog(
      m_kindleController->posterReviewEntries(),
      [this](const QString &id) {
        if (m_kindleController) {
          m_kindleController->ignorePosterReviewItem(id);
        }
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
  if (!m_kindleController) {
    return;
  }

  QPointer<WatchlistWidget> guard(this);
  KindleImportDialog dialog(
      m_kindleController->connection(), m_kindleController->kindleLibrary(),
      m_kindleController->existingIds(), m_kindleController->ignoredIds(),
      [this](const QString &id, bool ignored) {
        if (m_kindleController) {
          m_kindleController->setKindleIgnored(id, ignored);
        }
      },
      this);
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
