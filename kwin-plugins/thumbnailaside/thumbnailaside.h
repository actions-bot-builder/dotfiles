/*
    KWin - the KDE window manager

    SPDX-FileCopyrightText: 2007 Lubos Lunak <l.lunak@kde.org>
    SPDX-FileCopyrightText: 2007 Christian Nitschkowski <christian.nitschkowski@kdemail.net>
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#pragma once

#define THUMBNAILASIDEFORK_VERSION "0.7.1"

#include "effect/quickeffect.h"

#include <QHash>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QUuid>
#include <QVariantMap>
#include <QVector>

// KWin Thumbnail Aside effect and pinned window model.

class QAbstractItemModel;

namespace KWin
{

class LogicalOutput;
class PinnedThumbnailDbus;

namespace PinnedThumbnail
{
class WindowPickerModel;
}

class ThumbnailAsideForkEffect : public QuickSceneEffect
{
    Q_OBJECT
    Q_PROPERTY(int maxWidth READ configuredMaxWidth)
    Q_PROPERTY(int spacing READ configuredSpacing)
    Q_PROPERTY(qreal opacity READ configuredOpacity)
    Q_PROPERTY(QAbstractItemModel *windowModel READ windowModel CONSTANT)

public:
    ThumbnailAsideForkEffect();
    ~ThumbnailAsideForkEffect() override;

    void reconfigure(ReconfigureFlags) override;
    QVariantMap initialProperties(LogicalOutput *screen) override;
    bool paintScreen(const RenderTarget &renderTarget,
                     const RenderViewport &viewport,
                     int mask,
                     const Region &deviceRegion,
                     LogicalOutput *screen) override;
    bool blocksDirectScanout() const override;
    bool isActive() const override;

    bool toggleWindow(const QUuid &windowId);
    bool isPinned(const QUuid &windowId) const;
    void unpinWindow(const QUuid &windowId);
    QStringList pinnedWindowIds() const;
    void clear();

    QAbstractItemModel *windowModel() const;

    int configuredMaxWidth() const { return maxwidth; }
    int configuredSpacing() const { return spacing; }
    qreal configuredOpacity() const { return opacity; }

    Q_INVOKABLE void togglePin(const QString &windowId);
    Q_INVOKABLE void closePicker();

public Q_SLOTS:
    void showPicker();

private Q_SLOTS:
    void toggleCurrentThumbnail();
    void removeAllThumbnails();
    void slotWindowAdded(KWin::EffectWindow *window);
    void slotWindowClosed(KWin::EffectWindow *window);
    void slotWindowFrameGeometryChanged(KWin::EffectWindow *window, const RectF &oldGeometry);
    void slotWindowDamaged(KWin::EffectWindow *window);
    void slotWindowMinimizedChanged(KWin::EffectWindow *window);
    void slotFullscreenStateChanged(KWin::EffectWindow *window);
    void slotFullscreenGeometryChanged(KWin::EffectWindow *window, const RectF &oldGeometry);
    void slotFullscreenMinimizedChanged(KWin::EffectWindow *window);
    void slotFullscreenVisibilityChanged(KWin::EffectWindow *window);
    void slotOutputGeometryChanged();
    void slotScreenAdded(KWin::LogicalOutput *screen);
    void slotScreenRemoved(KWin::LogicalOutput *screen);
    void repaintAll();

private:
    struct WindowData {
        QPointer<EffectWindow> window;
        QHash<LogicalOutput *, Rect> outputRects;
        QVector<QMetaObject::Connection> connections;
    };

    EffectWindow *findWindow(const QUuid &windowId) const;
    void addWindow(EffectWindow *window);
    void removeWindow(EffectWindow *window);
    void connectOutput(LogicalOutput *screen);
    void updateFullscreenTracking(EffectWindow *window);
    void stopFullscreenTracking(EffectWindow *window);
    bool hasFullscreenWindowOn(LogicalOutput *screen) const;
    bool canPaintOutput(LogicalOutput *screen) const;
    void repaintWindow(EffectWindow *window);
    void arrange();
    void rebuildPickerModel();

    QHash<QUuid, WindowData> m_windows;
    QHash<EffectWindow *, QUuid> m_idsByWindow;
    QVector<QUuid> m_order;
    QHash<LogicalOutput *, QVector<QMetaObject::Connection>> m_outputConnections;
    QHash<EffectWindow *, QVector<QMetaObject::Connection>> m_fullscreenConnections;
    QSet<EffectWindow *> m_fullscreenWindows;
    PinnedThumbnail::WindowPickerModel *m_pickerModel = nullptr;
    PinnedThumbnailDbus *m_dbus = nullptr;
    int maxwidth = 240;
    int spacing = 8;
    qreal opacity = 0.5;
};

} // namespace KWin
