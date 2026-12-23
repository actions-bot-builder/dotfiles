#include "track_table.h"

#include "track_table_internal.h"
#include "track_table_popovers.h"

#include "cover_art.h"
#include "cover_thumbs.h"
#include "track_icons.h"

#include <common-qt/ui.h>
#include <common-qt/widgets.h>


#include "../models/track_model.h"

bool TrackTable::isPlaylistPopoverVisible() const {
  return m_playlistPopover && m_playlistPopover->isVisible();
}

QStringList TrackTable::playlistPopoverPlaylists() const {
  return m_playlistPopover ? m_playlistPopover->playlists() : QStringList();
}

void TrackTable::startPlaylistHover(int row, const QString &filePath, const QString &canonicalPath,
                                    const QPoint &globalPos) {
  if (row == m_pendingPlaylistRow &&
      ((m_playlistHover && m_playlistHover->isPending()) || isPlaylistPopoverVisible())) {
    return;
  }
  cancelPlaylistHover();
  m_pendingPlaylistRow = row;
  m_pendingPlaylistFilePath = filePath;
  m_pendingPlaylistCanonicalPath = canonicalPath;
  if (!m_playlistHover) {
    m_playlistHover = new CommonUi::HoverActionController(this);
    m_playlistHover->setDelayMs(150);
    m_playlistHover->setCallback([this](const QPoint &pos) { onPlaylistHoverTimeout(pos); });
  }
  m_playlistHover->start(globalPos);
}

void TrackTable::cancelPlaylistHover() {
  if (m_playlistHover) {
    m_playlistHover->cancel();
  }
  m_pendingPlaylistRow = -1;
  m_pendingPlaylistFilePath.clear();
  m_pendingPlaylistCanonicalPath.clear();
  if (m_playlistPopover) {
    m_playlistPopover->hide();
  }
}

void TrackTable::startArtistHover(const ArtistCircleTarget &target, const QPoint &globalPos) {
  if (QApplication::activePopupWidget()) {
    // A hint over an open popover (artist links, a menu) closes it on some
    // platforms.
    cancelArtistHover();
    return;
  }
  if (m_pendingArtistTarget && m_pendingArtistTarget->rect == target.rect &&
      m_pendingArtistTarget->authorName == target.authorName &&
      ((m_artistHover && m_artistHover->isPending()) || isArtistHintVisible())) {
    return;
  }
  cancelArtistHover();
  m_pendingArtistTarget = target;
  if (!m_artistHover) {
    m_artistHover = new CommonUi::HoverActionController(this);
    // Long enough that moving across a row does not flash a hint per avatar.
    m_artistHover->setDelayMs(400);
    m_artistHover->setCallback([this](const QPoint &pos) { showArtistHint(pos); });
    m_artistHover->setCancelHandler([this] {
      m_artistHoverStore->setVisible({});
      if (m_artistHint) {
        m_artistHint->hide();
      }
    });
  }
  m_artistHover->start(globalPos);
}

void TrackTable::cancelArtistHover() {
  if (m_artistHover) {
    m_artistHover->cancel();
  }
  m_artistHoverStore->setVisible({});
  m_pendingArtistTarget.reset();
  if (m_artistHint) {
    m_artistHint->hide();
  }
}

bool TrackTable::isArtistHintVisible() const {
  return m_artistHint && m_artistHint->isVisible();
}

void TrackTable::showArtistHint(const QPoint &globalPos) {
  if (!m_pendingArtistTarget || QApplication::activePopupWidget()) {
    return;
  }
  const ArtistCircleTarget target = *m_pendingArtistTarget;
  const QString hint =
      target.isAddButton
          ? QStringLiteral("Link Spotify artist (%1)")
                .arg(target.missingAuthors.join(QStringLiteral(", ")))
          : QStringLiteral("%1\nClick to open on Spotify · Right-click to change")
                .arg(target.authorName);
  if (!m_artistHint) {
    m_artistHint = new ArtistHintPopover(this);
  }
  QImage preview;
  if (!target.avatarKey.isEmpty() && m_artistPreviewPathLookup) {
    const QString path = m_artistPreviewPathLookup(target.authorName);
    if (!path.isEmpty()) {
      m_artistHoverStore->setVisible({{target.avatarKey, path, true}});
      preview = m_artistHoverStore->image(target.avatarKey);
    } else {
      m_artistHoverStore->setVisible({});
    }
  } else {
    m_artistHoverStore->setVisible({});
  }
  m_artistHint->showHint(hint, preview, globalPos);
}

void TrackTable::onPlaylistHoverTimeout(const QPoint &globalPos) {
  if (m_pendingPlaylistRow < 0 || !m_playlistLookup) {
    return;
  }
  const QStringList playlists =
      m_playlistLookup(m_pendingPlaylistFilePath, m_pendingPlaylistCanonicalPath);
  if (playlists.isEmpty()) {
    cancelPlaylistHover();
    return;
  }
  if (!m_playlistPopover) {
    m_playlistPopover = new PlaylistPopover(this);
  }
  m_playlistPopover->showPlaylists(playlists, globalPos);
}

void TrackTable::setCoverPreviewHelper(CoverPreviewHelper *helper) {
  if (m_ownsCoverPreview) {
    delete m_coverPreview;
    m_ownsCoverPreview = false;
  }
  m_coverPreview = helper;
}

CoverPreviewHelper *TrackTable::coverPreviewHelper() {
  if (!m_coverPreview) {
    m_coverPreview = new CoverPreviewHelper(window() ? window() : this);
    m_ownsCoverPreview = true;
  }
  return m_coverPreview;
}

bool TrackTable::isCoverPopoverVisible() const {
  return m_coverPreview && m_coverPreview->isVisible();
}
