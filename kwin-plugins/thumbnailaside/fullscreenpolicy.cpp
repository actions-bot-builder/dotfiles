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

} // namespace KWin::PinnedThumbnail
