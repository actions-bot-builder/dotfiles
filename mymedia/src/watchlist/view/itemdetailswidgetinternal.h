#pragma once

#include "core/models.h"
#include "media/playback/playbackresolver.h"

#include <common-qt/icons.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>

#include <QIcon>
#include <QPushButton>
#include <QString>
#include <QStyle>

// Internal layout and helper utilities for item details.

namespace ItemDetails {

inline constexpr int kSaveDebounceMs = 3000;

inline constexpr int kPosterMinWidth = 211;
inline constexpr int kActionColumnWidth = 160;
inline constexpr int kFrameColumnWidth = 265;
inline constexpr int kPlaylistsPanelWidth = 180;
inline constexpr int kFramePreviewHeight = 160;

inline QString providerName(const MediaItem &item) { return item.providerDisplayName(); }

/// "S01E04" for the last played file, so an episode watched mid-season can be
/// named even though the season counter is still zero.
inline QString lastPlayedEpisodeTag(const MediaItem &item) {
  return seasonEpisodeCodeFromPath(item.lastPlayedPath());
}

inline QIcon markWatchedIcon(bool watched) {
  if (!watched) {
    return QIcon();
  }
  return CommonUi::Icons::themeIcon(
      {QStringLiteral("emblem-ok"), QStringLiteral("dialog-ok"), QStringLiteral("checkmark")},
      QStyle::SP_DialogApplyButton);
}

inline void setMarkWatchedIcon(QPushButton *button, bool watched) {
  button->setIcon(markWatchedIcon(watched));
  button->setIconSize(QSize(14, 14));
  CommonUi::recolorButtonIcon(button);
}

}
