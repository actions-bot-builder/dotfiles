#pragma once

#include <QIcon>
#include <QPixmap>
#include <QtGlobal>

// Icon rendering helpers for track table rows.

namespace TrackIcons {

/// The playlist icon's square side in logical pixels. The "In Playlist" column
/// is sized off it, so the icon never sits in a gutter.
constexpr int kPlaylistIconLogicalSize = 16;

/// White playlist icon used by the membership column and its context-menu entry.
QIcon playlistIcon();

/// Spotify's green mark for the track context menu.
QIcon spotifyIcon();

/// `playlistIcon()` at `side` logical pixels for `dpr`, remembered because rows
/// repaint during hover and scrolling.
QPixmap playlistPixmap(int side, qreal dpr);

} // namespace TrackIcons
