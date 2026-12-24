#include "bookmarks/import/bookmarkimportdialog.h"
#include "catalogue/cataloguecontroller.h"
#include <common-qt/ui.h>
#include <common-qt/media.h>
#include "core/models.h"
#include "bookmarks/import/bookmarkimportcontroller.h"
#include "app/styles.h"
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
  if (!m_controller) {
    return;
  }

  if (m_controller->hasCachedSynopsis(imdbId)) {
    if (m_synopsisEdit) {
      m_synopsisEdit->setPlainText(m_controller->cachedSynopsis(imdbId));
    }
    return;
  }

  if (m_synopsisEdit) {
    m_synopsisEdit->setPlainText("[Loading synopsis…]");
  }
  const bool isMovie = m_movieCheck ? m_movieCheck->isChecked() : false;
  m_controller->fetchCandidatePreview(imdbId, isMovie);
}

void BookmarkImportDialog::onSynopsisReady(const QString &imdbId, const QString &synopsis) {
  const int row = m_listWidget ? m_listWidget->currentRow() : -1;
  if (!m_controller || row < 0 || row >= m_controller->candidateCount() ||
      m_controller->candidateAt(row)->id != imdbId) {
    return;
  }
  if (m_synopsisEdit) {
    m_synopsisEdit->setPlainText(synopsis);
  }
}

void BookmarkImportDialog::onCandidateTagsUpdated(const QString &imdbId, const QStringList &tags) {
  const int row = m_listWidget ? m_listWidget->currentRow() : -1;
  if (!m_controller || row < 0 || row >= m_controller->candidateCount() ||
      m_controller->candidateAt(row)->id != imdbId) {
    return;
  }
  m_selectedTags = tags;
  {
    const QSignalBlocker blocker(m_tagsEditor);
    m_tagsEditor->setTags(tags);
  }
  const QStringList suggestions = sortTagList(normalizeTags(m_availableTags + tags));
  if (suggestions != m_availableTags) {
    m_availableTags = suggestions;
    m_tagsEditor->setSuggestions(m_availableTags);
  }
}

void BookmarkImportDialog::onPosterLoaded(const QString &imdbId, const QPixmap &pixmap) {
  const int row = m_listWidget->currentRow();
  if (m_controller && row >= 0 && row < m_controller->candidateCount() &&
      m_controller->candidateAt(row)->id == imdbId) {
    updatePosterDisplay(pixmap);
  }
}
