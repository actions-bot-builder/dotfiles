/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#pragma once

#include <QVector>

// Fullscreen-content detection for pinned thumbnail overlays.

namespace KWin::PinnedThumbnail
{

struct StackWindow {
    bool eligible = false;
    bool onOutput = false;
    bool visible = false;
    bool fullscreen = false;
    bool active = false;
};

// Returns true when a fullscreen window is actually presenting content in the
// foreground on the output instead of merely existing behind normal windows.
// stackingOrder is ordered topmost first.
bool hasForegroundFullscreen(const QVector<StackWindow> &stackingOrder);

// Returns true when a pinned thumbnail should be painted for a window.
// A window that is currently focused/active is suppressed on every desktop.
bool shouldPaintThumbnail(bool isWindowActive);

// Returns true if at least one pinned window can be painted (i.e. is not focused).
bool hasPaintableThumbnail(const QVector<bool> &pinnedWindowActiveStates);

} // namespace KWin::PinnedThumbnail
