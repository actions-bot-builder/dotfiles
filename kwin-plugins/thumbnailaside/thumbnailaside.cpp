/*
    KWin - the KDE window manager

    SPDX-FileCopyrightText: 2007 Lubos Lunak <l.lunak@kde.org>
    SPDX-FileCopyrightText: 2007 Christian Nitschkowski <christian.nitschkowski@kdemail.net>
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "thumbnailaside.h"

#include "core/output.h"
#include "core/renderviewport.h"
#include "effect/effecthandler.h"
#include "fullscreenpolicy.h"
#include "pinnedthumbnaildbus.h"
#include "thumbnailasideconfig.h"
#include "thumbnaillayout.h"
#include "windowpickermodel.h"

#include <common-qt/design_tokens.h>

#include <KGlobalAccel>
#include <KLocalizedString>
#include <KSharedConfig>

#include <QAction>
#include <QDBusConnection>
#include <QDBusError>
#include <QDebug>
#include <QKeySequence>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <utility>

namespace KWin
{

namespace
{
constexpr auto dbusObjectPath = "/Effects/PinnedThumbnails";
constexpr auto pickerQmlPath = "kwin/effects/thumbnailasidefork/qml/PickerOverlay.qml";
constexpr qreal screenMargin = CommonUi::DesignTokens::Spacing::Space16;

// The picker lists windows a user can recognize, not every managed surface:
// panels, desktops, notifications, and windows excluded from the task switcher
// are left out.
bool isPickerWindow(const EffectWindow *window)
{
    if (!window || window->isDeleted() || window->isSkipSwitcher()
        || window->isSpecialWindow()) {
        return false;
    }
    if (!window->isNormalWindow() && !window->isDialog()) {
        return false;
    }
    if (window->isMinimized()) {
        return true;
    }
    return window->isVisible() && window->isOnCurrentDesktop()
        && window->isOnCurrentActivity();
}
}

ThumbnailAsideForkEffect::ThumbnailAsideForkEffect()
{
    qDebug() << "Pinned Thumbnails v" THUMBNAILASIDEFORK_VERSION << ": Initializing Effect";

    ThumbnailAsideConfig::instance(KSharedConfig::openConfig(QStringLiteral("kwinrc")));

    QAction *toggleAction = new QAction(this);
    toggleAction->setObjectName(QStringLiteral("ToggleCurrentThumbnail"));
    toggleAction->setText(i18n("Toggle Pin for Current Window"));
    KGlobalAccel::self()->setDefaultShortcut(
        toggleAction,
        QList<QKeySequence>() << QKeySequence(Qt::META | Qt::CTRL | Qt::Key_R));
    KGlobalAccel::self()->setShortcut(
        toggleAction,
        QList<QKeySequence>() << QKeySequence(Qt::META | Qt::CTRL | Qt::Key_R));
    connect(toggleAction, &QAction::triggered, this,
            &ThumbnailAsideForkEffect::toggleCurrentThumbnail);

    QAction *pickerAction = new QAction(this);
    pickerAction->setObjectName(QStringLiteral("ShowPinPicker"));
    pickerAction->setText(i18n("Show Pin Picker"));
    KGlobalAccel::self()->setDefaultShortcut(
        pickerAction,
        QList<QKeySequence>() << QKeySequence(Qt::META | Qt::CTRL | Qt::Key_W));
    KGlobalAccel::self()->setShortcut(
        pickerAction,
        QList<QKeySequence>() << QKeySequence(Qt::META | Qt::CTRL | Qt::Key_W));
    connect(pickerAction, &QAction::triggered, this,
            &ThumbnailAsideForkEffect::showPicker);

    QAction *clearAction = new QAction(this);
    clearAction->setObjectName(QStringLiteral("RemoveAllThumbnails"));
    clearAction->setText(i18n("Clear Pinned Windows"));
    KGlobalAccel::self()->setDefaultShortcut(
        clearAction,
        QList<QKeySequence>() << QKeySequence(Qt::META | Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    KGlobalAccel::self()->setShortcut(
        clearAction,
        QList<QKeySequence>() << QKeySequence(Qt::META | Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    connect(clearAction, &QAction::triggered, this,
            &ThumbnailAsideForkEffect::removeAllThumbnails);

    connect(effects, &EffectsHandler::windowAdded, this,
            &ThumbnailAsideForkEffect::slotWindowAdded);
    connect(effects, &EffectsHandler::windowClosed, this,
            &ThumbnailAsideForkEffect::slotWindowClosed);
    connect(effects, &EffectsHandler::screenLockingChanged, this,
            &ThumbnailAsideForkEffect::repaintAll);
    connect(effects, &EffectsHandler::hasActiveFullScreenEffectChanged, this,
            &ThumbnailAsideForkEffect::repaintAll);
    connect(effects, &EffectsHandler::desktopChanged, this,
            &ThumbnailAsideForkEffect::repaintAll);
    connect(effects, &EffectsHandler::currentActivityChanged, this,
            &ThumbnailAsideForkEffect::repaintAll);
    connect(effects, &EffectsHandler::screenAdded, this,
            &ThumbnailAsideForkEffect::slotScreenAdded);
    connect(effects, &EffectsHandler::screenRemoved, this,
            &ThumbnailAsideForkEffect::slotScreenRemoved);
    connect(effects, &EffectsHandler::stackingOrderChanged, this,
            &ThumbnailAsideForkEffect::slotWindowStackingChanged);
    connect(effects, &EffectsHandler::windowActivated, this,
            &ThumbnailAsideForkEffect::slotWindowStackingChanged);

    m_pickerModel = new PinnedThumbnail::WindowPickerModel(this);

    m_dbus = new PinnedThumbnailDbus(this);
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.registerObject(QString::fromLatin1(dbusObjectPath), m_dbus,
                            QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals)) {
        qWarning() << "Pinned Thumbnails: Failed to register its D-Bus interface:" << bus.lastError();
    }

    for (LogicalOutput *screen : effects->screens()) {
        connectOutput(screen);
    }
    for (EffectWindow *window : effects->stackingOrder()) {
        slotWindowAdded(window);
    }

    reconfigure(ReconfigureAll);
    qDebug() << "Pinned Thumbnails: Initialization complete. Outputs:" << effects->screens().count();
}

ThumbnailAsideForkEffect::~ThumbnailAsideForkEffect()
{
    QDBusConnection::sessionBus().unregisterObject(QString::fromLatin1(dbusObjectPath));
}

void ThumbnailAsideForkEffect::reconfigure(ReconfigureFlags)
{
    ThumbnailAsideConfig::self()->read();
    maxwidth = qMax(1, ThumbnailAsideConfig::maxWidth());
    spacing = qMax(0, ThumbnailAsideConfig::spacing());
    opacity = qBound<qreal>(0, ThumbnailAsideConfig::opacity() / 100.0, 1);

    qDebug() << "Pinned Thumbnails: Reconfigured -> MaxWidth:" << maxwidth
             << "Spacing:" << spacing << "Opacity:" << opacity;
    arrange();
}

bool ThumbnailAsideForkEffect::paintScreen(const RenderTarget &renderTarget,
                                           const RenderViewport &viewport,
                                           int mask,
                                           const Region &deviceRegion,
                                           LogicalOutput *screen)
{
    if (!effects->paintScreen(renderTarget, viewport, mask, deviceRegion, screen)) {
        return false;
    }
    if (!canPaintOutput(screen)) {
        return true;
    }

    const EffectWindow *activeWindow = effects->activeWindow();

    for (const QUuid &id : std::as_const(m_order)) {
        const auto it = m_windows.constFind(id);
        if (it == m_windows.cend() || it->window.isNull()) {
            continue;
        }

        if (!PinnedThumbnail::shouldPaintThumbnail(it->window == activeWindow)) {
            continue;
        }

        const auto rectIt = it->outputRects.constFind(screen);
        if (rectIt == it->outputRects.cend()) {
            continue;
        }

        const Rect rect = rectIt.value();
        if (!deviceRegion.intersects(viewport.mapToDeviceCoordinatesAligned(rect))) {
            continue;
        }

        WindowPaintData data;
        data.multiplyOpacity(opacity);
        Rect region;
        setPositionTransformations(data, region, it->window, rect, Qt::KeepAspectRatio);
        if (!effects->drawWindow(renderTarget, viewport, it->window,
                                 PAINT_WINDOW_OPAQUE | PAINT_WINDOW_TRANSLUCENT | PAINT_WINDOW_TRANSFORMED,
                                 viewport.mapToDeviceCoordinatesAligned(region), data)) {
            return false;
        }
    }

    return true;
}

bool ThumbnailAsideForkEffect::blocksDirectScanout() const
{
    // Pinned windows are suppressed on fullscreen outputs, so this effect does
    // not need KWin to disable direct scanout globally.
    return false;
}

bool ThumbnailAsideForkEffect::isActive() const
{
    if (effects->isScreenLocked()) {
        return false;
    }

    // While the picker is open the QML views still need their paint pass to
    // render the picker itself. This effect is KWin's active full-screen effect
    // for that time, which already suppresses thumbnail painting below.
    if (isRunning()) {
        return true;
    }

    if (m_windows.isEmpty() || effects->hasActiveFullScreenEffect()) {
        return false;
    }

    const auto screens = effects->screens();
    const bool anyScreenEligible = std::any_of(screens.cbegin(), screens.cend(), [this](LogicalOutput *screen) {
        return !hasFullscreenWindowOn(screen);
    });
    if (!anyScreenEligible) {
        return false;
    }

    const EffectWindow *active = effects->activeWindow();
    QVector<bool> activeStates;
    activeStates.reserve(m_order.size());
    for (const QUuid &id : m_order) {
        const auto it = m_windows.constFind(id);
        if (it != m_windows.cend() && !it->window.isNull()) {
            activeStates.append(it->window == active);
        }
    }
    return PinnedThumbnail::hasPaintableThumbnail(activeStates);
}

QVariantMap ThumbnailAsideForkEffect::initialProperties(LogicalOutput *screen)
{
    QVariantMap properties = QuickSceneEffect::initialProperties(screen);
    properties.insert(QStringLiteral("controller"), QVariant::fromValue<QObject *>(this));
    return properties;
}

QAbstractItemModel *ThumbnailAsideForkEffect::windowModel() const
{
    return m_pickerModel;
}

void ThumbnailAsideForkEffect::showPicker()
{
    // Opening is idempotent: a repeated trigger (key repeat, or a shortcut
    // backend that fires on release) refreshes the list instead of closing the
    // picker, so the picker lives until the user dismisses it.
    if (isRunning()) {
        rebuildPickerModel();
        return;
    }

    if (source().isEmpty()) {
        const QString path = QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                                                    QString::fromLatin1(pickerQmlPath));
        if (path.isEmpty()) {
            qWarning() << "Pinned Thumbnails: Cannot find the picker QML at"
                       << QString::fromLatin1(pickerQmlPath);
            return;
        }
        setSource(QUrl::fromLocalFile(path));
    }

    rebuildPickerModel();
    setRunning(true);
}

void ThumbnailAsideForkEffect::closePicker()
{
    if (!isRunning()) {
        return;
    }

    // The picker calls this from its own QML input handlers, so destroy the
    // scene only after the event that asked for it has been delivered.
    QMetaObject::invokeMethod(this, [this] {
        setRunning(false);
    }, Qt::QueuedConnection);
}

void ThumbnailAsideForkEffect::togglePin(const QString &windowId)
{
    const QUuid id = QUuid::fromString(windowId);
    if (id.isNull() || !findWindow(id)) {
        return;
    }

    toggleWindow(id);
    // Keep the picker open: rows can be pinned or unpinned repeatedly in one
    // session, and pinned rows move to their own section at the top.
    if (m_pickerModel) {
        m_pickerModel->setPinned(id, isPinned(id));
    }
}

void ThumbnailAsideForkEffect::rebuildPickerModel()
{
    QVector<PinnedThumbnail::WindowEntry> entries;
    const auto windows = effects->stackingOrder();
    entries.reserve(windows.size());
    // Topmost window first.
    for (auto it = windows.crbegin(); it != windows.crend(); ++it) {
        EffectWindow *window = *it;
        if (!isPickerWindow(window)) {
            continue;
        }

        PinnedThumbnail::WindowEntry entry;
        entry.id = window->internalId();
        if (entry.id.isNull()) {
            continue;
        }
        entry.caption = window->caption();
        entry.icon = window->icon();
        entry.pinned = isPinned(entry.id);
        entry.minimized = window->isMinimized();
        entries.append(entry);
    }

    m_pickerModel->setEntries(std::move(entries));
}

bool ThumbnailAsideForkEffect::toggleWindow(const QUuid &windowId)
{
    if (windowId.isNull()) {
        return false;
    }

    if (m_windows.contains(windowId)) {
        unpinWindow(windowId);
        return false;
    }

    EffectWindow *window = findWindow(windowId);
    if (!window) {
        return false;
    }

    addWindow(window);
    return true;
}

bool ThumbnailAsideForkEffect::isPinned(const QUuid &windowId) const
{
    return m_windows.contains(windowId);
}

void ThumbnailAsideForkEffect::unpinWindow(const QUuid &windowId)
{
    auto it = m_windows.find(windowId);
    if (it == m_windows.end()) {
        return;
    }

    if (EffectWindow *window = it->window) {
        removeWindow(window);
        return;
    }

    for (const Rect &rect : it->outputRects) {
        effects->addRepaint(rect);
    }
    m_windows.erase(it);
    m_order.removeOne(windowId);
    for (auto reverseIt = m_idsByWindow.begin(); reverseIt != m_idsByWindow.end();) {
        if (reverseIt.value() == windowId) {
            reverseIt = m_idsByWindow.erase(reverseIt);
        } else {
            ++reverseIt;
        }
    }
    arrange();
    m_pickerModel->setPinned(windowId, false);
    if (m_dbus) {
        m_dbus->notifyPinnedChanged(windowId, false);
    }
}

QStringList ThumbnailAsideForkEffect::pinnedWindowIds() const
{
    QStringList ids;
    ids.reserve(m_order.size());
    for (const QUuid &id : m_order) {
        if (m_windows.contains(id)) {
            ids.append(id.toString(QUuid::WithoutBraces));
        }
    }
    return ids;
}

void ThumbnailAsideForkEffect::clear()
{
    if (m_windows.isEmpty()) {
        return;
    }

    const QVector<QUuid> removedIds = m_order;
    repaintAll();
    for (WindowData &data : m_windows) {
        for (const QMetaObject::Connection &connection : std::as_const(data.connections)) {
            disconnect(connection);
        }
    }
    m_windows.clear();
    m_idsByWindow.clear();
    m_order.clear();

    for (const QUuid &id : removedIds) {
        m_pickerModel->setPinned(id, false);
        if (m_dbus) {
            m_dbus->notifyPinnedChanged(id, false);
        }
    }
}

EffectWindow *ThumbnailAsideForkEffect::findWindow(const QUuid &windowId) const
{
    const auto windows = effects->stackingOrder();
    const auto it = std::find_if(windows.cbegin(), windows.cend(), [&windowId](EffectWindow *window) {
        return window && window->internalId() == windowId;
    });
    return it == windows.cend() ? nullptr : *it;
}

void ThumbnailAsideForkEffect::toggleCurrentThumbnail()
{
    EffectWindow *active = effects->activeWindow();
    if (active) {
        toggleWindow(active->internalId());
    }
}

void ThumbnailAsideForkEffect::removeAllThumbnails()
{
    clear();
}

void ThumbnailAsideForkEffect::slotWindowAdded(EffectWindow *window)
{
    if (!window) {
        return;
    }

    connect(window, &EffectWindow::windowFullScreenChanged, this,
            &ThumbnailAsideForkEffect::slotFullscreenStateChanged);
    connect(window, &EffectWindow::minimizedChanged, this,
            &ThumbnailAsideForkEffect::slotWindowStackingChanged);
    connect(window, &EffectWindow::windowHiddenChanged, this,
            &ThumbnailAsideForkEffect::slotWindowStackingChanged);
    connect(window, &EffectWindow::windowDesktopsChanged, this,
            &ThumbnailAsideForkEffect::slotWindowStackingChanged);
    connect(window, &EffectWindow::windowFrameGeometryChanged, this,
            &ThumbnailAsideForkEffect::slotWindowStackingChanged);
    updateFullscreenTracking(window);
    slotWindowStackingChanged();

    if (isRunning()) {
        rebuildPickerModel();
    }
}

void ThumbnailAsideForkEffect::slotWindowClosed(EffectWindow *window)
{
    if (!window) {
        return;
    }

    const bool wasFullscreen = m_fullscreenWindows.remove(window);
    disconnect(window, &EffectWindow::windowFullScreenChanged, this,
               &ThumbnailAsideForkEffect::slotFullscreenStateChanged);
    if (wasFullscreen) {
        repaintAll();
    } else {
        slotWindowStackingChanged();
    }

    if (m_idsByWindow.contains(window)) {
        removeWindow(window);
    }

    if (isRunning()) {
        rebuildPickerModel();
    }
}

void ThumbnailAsideForkEffect::slotWindowFrameGeometryChanged(EffectWindow *window,
                                                               const RectF &oldGeometry)
{
    if (window->size() != oldGeometry.size()) {
        arrange();
    } else {
        repaintWindow(window);
    }
}

void ThumbnailAsideForkEffect::slotWindowDamaged(EffectWindow *window)
{
    repaintWindow(window);
}

void ThumbnailAsideForkEffect::slotWindowMinimizedChanged(EffectWindow *window)
{
    repaintWindow(window);
}

void ThumbnailAsideForkEffect::slotFullscreenStateChanged(EffectWindow *window)
{
    updateFullscreenTracking(window);
}

void ThumbnailAsideForkEffect::slotWindowStackingChanged()
{
    if (!m_fullscreenWindows.isEmpty() || !m_windows.isEmpty()) {
        repaintAll();
    }
}

void ThumbnailAsideForkEffect::slotOutputGeometryChanged()
{
    repaintAll();
    arrange();
}

void ThumbnailAsideForkEffect::slotScreenAdded(LogicalOutput *screen)
{
    connectOutput(screen);
    arrange();
}

void ThumbnailAsideForkEffect::slotScreenRemoved(LogicalOutput *screen)
{
    for (const QMetaObject::Connection &connection : m_outputConnections.take(screen)) {
        disconnect(connection);
    }
    for (WindowData &data : m_windows) {
        data.outputRects.remove(screen);
    }
    arrange();
}

void ThumbnailAsideForkEffect::addWindow(EffectWindow *window)
{
    if (!window || m_idsByWindow.contains(window)) {
        return;
    }

    const QUuid id = window->internalId();
    if (id.isNull() || m_windows.contains(id)) {
        return;
    }

    WindowData data;
    data.window = window;
    data.connections.append(connect(window, &EffectWindow::windowFrameGeometryChanged, this,
                                    &ThumbnailAsideForkEffect::slotWindowFrameGeometryChanged));
    data.connections.append(connect(window, &EffectWindow::windowDamaged, this,
                                    &ThumbnailAsideForkEffect::slotWindowDamaged));
    data.connections.append(connect(window, &EffectWindow::minimizedChanged, this,
                                    &ThumbnailAsideForkEffect::slotWindowMinimizedChanged));

    m_windows.insert(id, data);
    m_idsByWindow.insert(window, id);
    m_order.append(id);
    arrange();
    m_pickerModel->setPinned(id, true);
    if (m_dbus) {
        m_dbus->notifyPinnedChanged(id, true);
    }
}

void ThumbnailAsideForkEffect::removeWindow(EffectWindow *window)
{
    const auto idIt = m_idsByWindow.find(window);
    if (idIt == m_idsByWindow.end()) {
        return;
    }

    const QUuid id = idIt.value();
    const auto dataIt = m_windows.find(id);
    if (dataIt != m_windows.end()) {
        for (const Rect &rect : dataIt->outputRects) {
            effects->addRepaint(rect);
        }
        for (const QMetaObject::Connection &connection : std::as_const(dataIt->connections)) {
            disconnect(connection);
        }
        m_windows.erase(dataIt);
    }

    m_idsByWindow.erase(idIt);
    m_order.removeOne(id);
    arrange();
    m_pickerModel->setPinned(id, false);
    if (m_dbus) {
        m_dbus->notifyPinnedChanged(id, false);
    }
}

void ThumbnailAsideForkEffect::connectOutput(LogicalOutput *screen)
{
    if (!screen || m_outputConnections.contains(screen)) {
        return;
    }

    QVector<QMetaObject::Connection> connections;
    connections.append(connect(screen, &LogicalOutput::geometryChanged, this,
                               &ThumbnailAsideForkEffect::slotOutputGeometryChanged));
    connections.append(connect(screen, &LogicalOutput::scaleChanged, this,
                               &ThumbnailAsideForkEffect::slotOutputGeometryChanged));
    m_outputConnections.insert(screen, connections);
}

void ThumbnailAsideForkEffect::updateFullscreenTracking(EffectWindow *window)
{
    if (!window) {
        return;
    }

    const bool shouldTrack = window->isFullScreen();
    const bool wasTracked = m_fullscreenWindows.contains(window);
    if (shouldTrack == wasTracked) {
        return;
    }

    if (shouldTrack) {
        m_fullscreenWindows.insert(window);
    } else {
        m_fullscreenWindows.remove(window);
    }
    repaintAll();
}

bool ThumbnailAsideForkEffect::hasFullscreenWindowOn(LogicalOutput *screen) const
{
    if (!screen) {
        return false;
    }

    const auto windows = effects->stackingOrder();
    const EffectWindow *active = effects->activeWindow();
    QVector<PinnedThumbnail::StackWindow> stack;
    stack.reserve(windows.size());
    for (auto it = windows.crbegin(); it != windows.crend(); ++it) {
        EffectWindow *window = *it;
        if (!window || window->isDeleted()) {
            continue;
        }

        const bool fullscreen = window->isFullScreen();
        PinnedThumbnail::StackWindow entry;
        entry.eligible = !window->isSpecialWindow()
            && (window->isNormalWindow() || window->isDialog())
            && (fullscreen || !window->isSkipSwitcher());
        entry.onOutput = window->screen() == screen;
        entry.visible = window->isVisible();
        entry.fullscreen = fullscreen;
        entry.active = window == active;
        stack.append(entry);
    }
    return PinnedThumbnail::hasForegroundFullscreen(stack);
}

bool ThumbnailAsideForkEffect::canPaintOutput(LogicalOutput *screen) const
{
    return !effects->isScreenLocked() && !effects->hasActiveFullScreenEffect()
        && !hasFullscreenWindowOn(screen);
}

void ThumbnailAsideForkEffect::repaintWindow(EffectWindow *window)
{
    const auto idIt = m_idsByWindow.constFind(window);
    if (idIt == m_idsByWindow.cend()) {
        return;
    }

    const auto dataIt = m_windows.constFind(idIt.value());
    if (dataIt == m_windows.cend()) {
        return;
    }
    for (const Rect &rect : dataIt->outputRects) {
        effects->addRepaint(rect);
    }
}

void ThumbnailAsideForkEffect::arrange()
{
    for (WindowData &data : m_windows) {
        data.outputRects.clear();
    }
    if (m_order.isEmpty()) {
        return;
    }

    QVector<QSizeF> sourceSizes;
    sourceSizes.reserve(m_order.size());
    for (const QUuid &id : std::as_const(m_order)) {
        const auto it = m_windows.constFind(id);
        if (it == m_windows.cend() || it->window.isNull()) {
            continue;
        }
        sourceSizes.append(it->window->size());
    }
    if (sourceSizes.size() != m_order.size()) {
        return;
    }

    const auto screens = effects->screens();
    for (LogicalOutput *screen : screens) {
        const QRectF availableArea = effects->clientArea(MaximizeArea, screen);
        const QVector<QRectF> rects = PinnedThumbnail::calculateLayout(
            sourceSizes, availableArea, maxwidth, spacing, screenMargin);

        for (qsizetype i = 0; i < rects.size(); ++i) {
            auto it = m_windows.find(m_order.at(i));
            if (it != m_windows.end()) {
                it->outputRects.insert(screen, Rect(rects.at(i).toAlignedRect()));
            }
        }
    }

    repaintAll();
}

void ThumbnailAsideForkEffect::repaintAll()
{
    for (const WindowData &data : std::as_const(m_windows)) {
        for (const Rect &rect : data.outputRects) {
            effects->addRepaint(rect);
        }
    }
}

} // namespace KWin

#include "moc_thumbnailaside.cpp"
