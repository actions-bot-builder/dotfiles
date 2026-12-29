/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "fullscreenpolicy.h"

namespace KWin::PinnedThumbnail
{

bool hasForegroundFullscreen(const QVector<StackWindow> &stackingOrder)
{
    for (const StackWindow &window : stackingOrder) {
        if (window.eligible && window.onOutput && window.visible
            && window.fullscreen && window.active) {
            return true;
        }
    }

    for (const StackWindow &window : stackingOrder) {
        if (!window.eligible || !window.onOutput || !window.visible) {
            continue;
        }
        return window.fullscreen;
    }
    return false;
}

bool shouldPaintThumbnail(bool isWindowActive)
{
    return !isWindowActive;
}

bool hasPaintableThumbnail(const QVector<bool> &pinnedWindowActiveStates)
{
    for (bool active : pinnedWindowActiveStates) {
        if (!active) {
            return true;
        }
    }
    return false;
}

} // namespace KWin::PinnedThumbnail
