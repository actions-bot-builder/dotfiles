#include "library/bookmarkimportdialog.h"
#include <common-qt/ui.h>
#include <common-qt/media.h>
#include "core/models.h"
#include "watchlist/watchlistclient.h"
#include "core/styles.h"
#include <common-qt/browser_launcher.h>

#include <common-qt/widgets.h>

void BookmarkImportDialog::updatePosterDisplay(const QPixmap &pm) {
  if (pm.isNull()) {
    m_posterPanel->clearPoster();
    return;
  }
  m_posterPanel->setPoster(pm);
}

void BookmarkImportDialog::fetchCandidatePreview(const QString &imdbId) {
  if (imdbId.isEmpty()) {
    if (m_synopsisEdit)
      m_synopsisEdit->clear();
    return;
  }

  if (m_synopsisCache.contains(imdbId)) {
    if (m_synopsisEdit) {
      m_synopsisEdit->setPlainText(m_synopsisCache.value(imdbId));
    }
    return;
  }

  if (m_synopsisEdit) {
    m_synopsisEdit->setPlainText("[Loading synopsis…]");
  }

  if (m_pendingSynopsisIds.contains(imdbId)) {
    return;
  }
  m_pendingSynopsisIds.insert(imdbId);

  QPointer<BookmarkImportDialog> guard(this);
  const auto finish = [guard, imdbId](const QString &synopsis) {
    if (!guard) {
      return;
    }
    guard->m_pendingSynopsisIds.remove(imdbId);
    guard->m_synopsisCache.insert(imdbId, synopsis);
    guard->updateSynopsisDisplay(imdbId, synopsis);
  };

  if (!m_client) {
    finish(QStringLiteral("No synopsis available."));
    return;
  }

  const bool isMovie = m_movieCheck ? m_movieCheck->isChecked() : false;
  m_client->fetchMetadataPreview(
      imdbId, isMovie, [guard, imdbId, finish](bool success, const MetadataPreview &preview) {
        if (!guard) {
          return;
        }
        if (!success) {
          finish(QStringLiteral("No synopsis available."));
          return;
        }
        finish(preview.synopsis.isEmpty() ? QStringLiteral("No synopsis available.")
                                          : preview.synopsis);
        if (!preview.posterUrl.isEmpty()) {
          guard->m_api->fetchSearchPoster(imdbId, preview.posterUrl);
        }
        if (!preview.genres.isEmpty() && !guard->m_appliedTagIds.contains(imdbId)) {
          guard->applyFetchedTags(imdbId, preview.genres);
        }
      });
}

void BookmarkImportDialog::updateSynopsisDisplay(const QString &imdbId, const QString &synopsis) {
  const int row = m_listWidget->currentRow();
  if (row >= 0 && row < m_candidates.size() && m_candidates[row].id == imdbId) {
    if (m_synopsisEdit) {
      m_synopsisEdit->setPlainText(synopsis);
    }
  }
}

void BookmarkImportDialog::applyFetchedTags(const QString &imdbId, const QStringList &tags) {
  const int row = m_listWidget->currentRow();
  if (row < 0 || row >= m_candidates.size() || m_candidates[row].id != imdbId) {
    return;
  }
  m_appliedTagIds.insert(imdbId);

  const QStringList merged = normalizeTags(m_candidates[row].tags + tags);
  if (merged == m_candidates[row].tags) {
    return;
  }
  m_candidates[row].tags = merged;
  m_selectedTags = merged;

  const QSignalBlocker blocker(m_tagsEditor);
  m_tagsEditor->setTags(merged);

  const QStringList suggestions = sortTagList(normalizeTags(m_availableTags + merged));
  if (suggestions != m_availableTags) {
    m_availableTags = suggestions;
    m_tagsEditor->setSuggestions(m_availableTags);
  }
}

void BookmarkImportDialog::onPosterLoaded(const QString &imdbId, const QPixmap &pixmap) {
  const int row = m_listWidget->currentRow();
  if (row >= 0 && row < m_candidates.size() && m_candidates[row].id == imdbId) {
    updatePosterDisplay(pixmap);
  }
}
