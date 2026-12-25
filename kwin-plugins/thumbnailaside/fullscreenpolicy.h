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

} // namespace KWin::PinnedThumbnail
