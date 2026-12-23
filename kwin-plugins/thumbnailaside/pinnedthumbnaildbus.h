/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#pragma once

#include <QObject>
#include <QStringList>
#include <QUuid>

// D-Bus interface exposing pinned thumbnail state to Plasma.

namespace KWin
{

class ThumbnailAsideForkEffect;

class PinnedThumbnailDbus final : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.kwin.PinnedThumbnails")

public:
    explicit PinnedThumbnailDbus(ThumbnailAsideForkEffect *effect);

    void notifyPinnedChanged(const QUuid &windowId, bool pinned);

public Q_SLOTS:
    bool toggleWindow(const QString &windowId);
    bool isPinned(const QString &windowId) const;
    void unpinWindow(const QString &windowId);
    QStringList pinnedWindowIds() const;
    void clear();

Q_SIGNALS:
    void pinnedChanged(const QString &windowId, bool pinned);

private:
    ThumbnailAsideForkEffect *m_effect;
};

} // namespace KWin
