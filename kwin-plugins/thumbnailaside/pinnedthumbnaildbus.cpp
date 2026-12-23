/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "pinnedthumbnaildbus.h"

#include "thumbnailaside.h"

namespace KWin
{

PinnedThumbnailDbus::PinnedThumbnailDbus(ThumbnailAsideForkEffect *effect)
    : QObject(effect)
    , m_effect(effect)
{
}

void PinnedThumbnailDbus::notifyPinnedChanged(const QUuid &windowId, bool pinned)
{
    Q_EMIT pinnedChanged(windowId.toString(QUuid::WithoutBraces), pinned);
}

bool PinnedThumbnailDbus::toggleWindow(const QString &windowId)
{
    const QUuid id = QUuid::fromString(windowId);
    return !id.isNull() && m_effect->toggleWindow(id);
}

bool PinnedThumbnailDbus::isPinned(const QString &windowId) const
{
    const QUuid id = QUuid::fromString(windowId);
    return !id.isNull() && m_effect->isPinned(id);
}

void PinnedThumbnailDbus::unpinWindow(const QString &windowId)
{
    const QUuid id = QUuid::fromString(windowId);
    if (!id.isNull()) {
        m_effect->unpinWindow(id);
    }
}

QStringList PinnedThumbnailDbus::pinnedWindowIds() const
{
    return m_effect->pinnedWindowIds();
}

void PinnedThumbnailDbus::clear()
{
    m_effect->clear();
}

} // namespace KWin
