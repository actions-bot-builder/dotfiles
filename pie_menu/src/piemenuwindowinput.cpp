#include "piemenuwindow.h"

#include "debuglog.h"

#include <common-qt/widgets.h>


void PieMenuWindow::mousePressEvent(QMouseEvent *event) {
    m_lastHoverPos = event->position();

    if (!m_isMenuHost) {
        closeAllWindows();
        return;
    }

    if (!m_cursorPos.has_value()) {
        m_cursorPos = event->position();
    }

    if (event->button() == Qt::RightButton) {
        const auto layout = computeLayout(rect());
        const HitResult hit = hitTest(layout, event->position());

        // The No tests and Peek segments are run actions of their own, not submenu anchors.
        if (hit.type == HitType::NoTestsButton || hit.type == HitType::PeekButton) {
            return;
        }

        if (hit.type == HitType::Button) {
            const MenuItem *item = nullptr;
            if (hit.level == -1) {
                if (hit.index < static_cast<size_t>(m_config.menu.size())) {
                    item = &m_config.menu[hit.index];
                }
            } else if (hit.level >= 0 && hit.level < static_cast<int>(m_submenuStack.size())) {
                if (hit.index < static_cast<size_t>(m_submenuStack[hit.level].items.size())) {
                    item = &m_submenuStack[hit.level].items[hit.index];
                }
            }

            if (item && !item->command.isEmpty() && !item->submenu.has_value() && !item->isPreview) {
                bool alreadyOpen = false;
                if (m_submenuStack.size() > static_cast<size_t>(hit.level + 1)) {
                    if (m_submenuStack[hit.level + 1].anchorIndex == hit.index &&
                        !m_submenuStack[hit.level + 1].items.isEmpty() &&
                        m_submenuStack[hit.level + 1].items[0].isPreview) {
                        alreadyOpen = true;
                    }
                }
                if (alreadyOpen) {
                    m_submenuStack.resize(hit.level + 1);
                } else {
                    MenuItem preview;
                    preview.label = item->command;
                    preview.isPreview = true;
                    QList<MenuItem> subItems{preview};

                    if (hit.level == -1) {
                        m_submenuStack = {SubmenuLevel{
                            subItems,
                            item->label,
                            hit.index
                        }};
                    } else {
                        const QString parentLabel = m_submenuStack[hit.level].label;
                        m_submenuStack.resize(hit.level + 1);
                        m_submenuStack.push_back(SubmenuLevel{
                            subItems,
                            QStringLiteral("%1 › %2").arg(parentLabel, item->label),
                            hit.index
                        });
                    }
                }
                update();
                return;
            }
        }

        if (!goBack()) {
            closeAllWindows();
        }
        return;
    }

    if (event->button() == Qt::LeftButton) {
        const auto layout = computeLayout(rect());
        const HitResult hit = hitTest(layout, m_lastHoverPos);

        switch (hit.type) {
        case HitType::SettingsButton: {
            const QString program = QCoreApplication::applicationFilePath();
            const bool started = QProcess::startDetached(program, {QStringLiteral("config")});
            qCDebug(lcPieMenu) << "settings button: launched" << program << "config, started ="
                               << started;
            closeAllWindows();
            return;
        }
        case HitType::DimBar: {
            m_isDraggingDim = true;
            for (const auto &bar : layout.bars) {
                if (bar.kind == BarData::Kind::WlDim) {
                    const QRectF trackRect = bar.rect.adjusted(3.0, 4.0, -3.0, -4.0);
                    const double frac = std::clamp((trackRect.bottom() - event->position().y()) / trackRect.height(),
                                                   0.0, 1.0);
                    const uint32_t newPct = std::clamp(static_cast<uint32_t>(std::round(frac * 100.0)), 10u, 100u);
                    if (m_dimBrightness != newPct) {
                        m_dimBrightness = newPct;
                        sharedMonitorManager().applyWlDim(newPct);
                    }
                    break;
                }
            }
            update();
            break;
        }
        case HitType::Bar: {
            m_isDraggingBar = true;
            m_draggedMonitorIdx = hit.index;
            if (hit.index < static_cast<size_t>(m_monitors.size())) {
                for (const auto &bar : layout.bars) {
                    if (bar.kind == BarData::Kind::Monitor && bar.monitorIndex == hit.index) {
                        const QRectF trackRect = bar.rect.adjusted(3.0, 4.0, -3.0, -4.0);
                        const double frac = std::clamp((trackRect.bottom() - event->position().y()) / trackRect.height(),
                                                       0.0, 1.0);
                        const uint32_t newPct = static_cast<uint32_t>(std::round(frac * 100.0));
                        if (m_monitors[hit.index].brightness != newPct) {
                            sharedMonitorManager().applyBrightness(m_monitors[hit.index], newPct);
                            m_ddcFlushTimer.start(30);
                        }
                        break;
                    }
                }
            }
            update();
            break;
        }
        case HitType::Header: {
            if (hit.level >= 0 && hit.level < static_cast<int>(m_submenuStack.size())) {
                m_submenuStack.resize(hit.level);
                update();
            }
            break;
        }
        case HitType::NoTestsButton: {
            const MenuItem *item = nullptr;
            if (hit.level == -1) {
                if (hit.index < static_cast<size_t>(m_config.menu.size())) {
                    item = &m_config.menu[hit.index];
                }
            } else if (hit.level >= 0 && hit.level < static_cast<int>(m_submenuStack.size())) {
                if (hit.index < static_cast<size_t>(m_submenuStack[hit.level].items.size())) {
                    item = &m_submenuStack[hit.level].items[hit.index];
                }
            }
            if (item && !item->isPreview && isYekCommand(item->command)) {
                executeItem(*item, YekMode::NoTests);
                closeAllWindows();
                return;
            }
            break;
        }
        case HitType::PeekButton: {
            const MenuItem *item = nullptr;
            if (hit.level == -1) {
                if (hit.index < static_cast<size_t>(m_config.menu.size())) {
                    item = &m_config.menu[hit.index];
                }
            } else if (hit.level >= 0 && hit.level < static_cast<int>(m_submenuStack.size())) {
                if (hit.index < static_cast<size_t>(m_submenuStack[hit.level].items.size())) {
                    item = &m_submenuStack[hit.level].items[hit.index];
                }
            }
            if (item && !item->isPreview && isYekCommand(item->command)) {
                executeItem(*item, YekMode::Peek);
                closeAllWindows();
                return;
            }
            break;
        }
        case HitType::Button: {
            const MenuItem *item = nullptr;
            if (hit.level == -1) {
                if (hit.index < static_cast<size_t>(m_config.menu.size())) {
                    item = &m_config.menu[hit.index];
                }
            } else if (hit.level >= 0 && hit.level < static_cast<int>(m_submenuStack.size())) {
                if (hit.index < static_cast<size_t>(m_submenuStack[hit.level].items.size())) {
                    item = &m_submenuStack[hit.level].items[hit.index];
                }
            }

            if (item) {
                if (item->isPreview) {
                    return;
                }

                if (item->command == QStringLiteral("__builtin_timer_open__") ||
                    item->command == QStringLiteral("__builtin_timer_stop__")) {
                    executeItem(*item);
                    closeAllWindows();
                    return;
                }

                if (item->submenu.has_value()) {
                    bool alreadyOpen = false;
                    if (m_submenuStack.size() > static_cast<size_t>(hit.level + 1)) {
                        if (m_submenuStack[hit.level + 1].anchorIndex == hit.index) {
                            alreadyOpen = true;
                        }
                    }
                    if (!alreadyOpen) {
                        if (hit.level == -1) {
                            m_submenuStack = {SubmenuLevel{
                                *item->submenu,
                                item->label,
                                hit.index
                            }};
                        } else {
                            const QString parentLabel = m_submenuStack[hit.level].label;
                            m_submenuStack.resize(hit.level + 1);
                            m_submenuStack.push_back(SubmenuLevel{
                                *item->submenu,
                                QStringLiteral("%1 › %2").arg(parentLabel, item->label),
                                hit.index
                            });
                        }
                        update();
                    }
                } else if (!item->command.isEmpty()) {
                    executeItem(*item);
                    closeAllWindows();
                    return;
                }
            }
            break;
        }
        case HitType::None: {
            bool isInsideAny = false;
            for (const auto &panel : layout.panels) {
                if (panel.rect.contains(event->position())) {
                    isInsideAny = true;
                    break;
                }
            }
            if (!isInsideAny) {
                for (const auto &bar : layout.bars) {
                    if (bar.rect.contains(event->position())) {
                        isInsideAny = true;
                        break;
                    }
                }
            }
            if (!isInsideAny && layout.settingsRect.isValid()) {
                if (layout.settingsRect.contains(event->position())) {
                    isInsideAny = true;
                }
            }
            if (!isInsideAny) {
                closeAllWindows();
                return;
            }
            break;
        }
        }
    }
}

void PieMenuWindow::mouseMoveEvent(QMouseEvent *event) {
    m_lastHoverPos = event->position();
    if (!m_isMenuHost) {
        return;
    }
    if (!m_cursorPos.has_value()) {
        m_cursorPos = event->position();
    }

    const auto layout = computeLayout(rect());

    if (m_isDraggingDim && (event->buttons() & Qt::LeftButton)) {
        for (const auto &bar : layout.bars) {
            if (bar.kind == BarData::Kind::WlDim) {
                const QRectF trackRect = bar.rect.adjusted(3.0, 4.0, -3.0, -4.0);
                const double frac = std::clamp((trackRect.bottom() - event->position().y()) / trackRect.height(),
                                               0.0, 1.0);
                const uint32_t newPct = std::clamp(static_cast<uint32_t>(std::round(frac * 100.0)), 10u, 100u);
                if (m_dimBrightness != newPct) {
                    m_dimBrightness = newPct;
                    sharedMonitorManager().applyWlDim(newPct);
                }
                break;
            }
        }
    }

    if (m_isDraggingBar && (event->buttons() & Qt::LeftButton)) {
        if (m_draggedMonitorIdx < static_cast<size_t>(m_monitors.size())) {
            for (const auto &bar : layout.bars) {
                if (bar.kind == BarData::Kind::Monitor && bar.monitorIndex == m_draggedMonitorIdx) {
                    const QRectF trackRect = bar.rect.adjusted(3.0, 4.0, -3.0, -4.0);
                    const double frac = std::clamp((trackRect.bottom() - event->position().y()) / trackRect.height(),
                                                   0.0, 1.0);
                    const uint32_t newPct = static_cast<uint32_t>(std::round(frac * 100.0));
                    if (m_monitors[m_draggedMonitorIdx].brightness != newPct) {
                        sharedMonitorManager().applyBrightness(m_monitors[m_draggedMonitorIdx], newPct);
                        m_ddcFlushTimer.start(30);
                    }
                    break;
                }
            }
        }
    }

    const HitResult hit = hitTest(layout, m_lastHoverPos);

    bool isPreviewItem = false;

    if (hit.type == HitType::Button) {
        const MenuItem *hitItem = nullptr;
        if (hit.level == -1) {
            if (hit.index < static_cast<size_t>(m_config.menu.size())) {
                hitItem = &m_config.menu[hit.index];
            }
        } else if (hit.level >= 0 && hit.level < static_cast<int>(m_submenuStack.size())) {
            if (hit.index < static_cast<size_t>(m_submenuStack[hit.level].items.size())) {
                hitItem = &m_submenuStack[hit.level].items[hit.index];
            }
        }

        if (hitItem) {
            if (hitItem->isPreview) {
                isPreviewItem = true;
            } else if (hitItem->submenu.has_value()) {
                bool alreadyOpen = false;
                if (m_submenuStack.size() > static_cast<size_t>(hit.level + 1)) {
                    if (m_submenuStack[hit.level + 1].anchorIndex == hit.index) {
                        alreadyOpen = true;
                    }
                }
                if (!alreadyOpen) {
                    QList<MenuItem> subItems = *hitItem->submenu;
                    if (hit.level == -1) {
                        m_submenuStack = {SubmenuLevel{
                            subItems,
                            hitItem->label,
                            hit.index
                        }};
                    } else {
                        const QString parentLabel = m_submenuStack[hit.level].label;
                        m_submenuStack.resize(hit.level + 1);
                        m_submenuStack.push_back(SubmenuLevel{
                            subItems,
                            QStringLiteral("%1 › %2").arg(parentLabel, hitItem->label),
                            hit.index
                        });
                    }
                    update();
                }
            }
        }
    }

    int safeLevel = -1;
    if (hit.type == HitType::Header || hit.type == HitType::Button ||
        hit.type == HitType::NoTestsButton || hit.type == HitType::PeekButton) {
        safeLevel = hit.level;
    }
    if (hit.type == HitType::Button) {
        if (m_submenuStack.size() > static_cast<size_t>(hit.level + 1)) {
            if (m_submenuStack[hit.level + 1].anchorIndex == hit.index) {
                safeLevel = hit.level + 1;
            }
        }
    }

    if (safeLevel < static_cast<int>(m_submenuStack.size()) - 1) {
        if (!m_hoverTimer.isActive()) {
            m_hoverTimer.start(1000);
        }
    } else {
        m_hoverTimer.stop();
    }

    if (hit.type == HitType::Bar || hit.type == HitType::DimBar ||
        (hit.type == HitType::Button && !isPreviewItem) || hit.type == HitType::NoTestsButton ||
        hit.type == HitType::PeekButton || hit.type == HitType::Header ||
        hit.type == HitType::SettingsButton) {
        setCursor(Qt::PointingHandCursor);
    } else {
        setCursor(Qt::ArrowCursor);
    }

    update();
}

void PieMenuWindow::onHoverTimerExpired() {
    const auto layout = computeLayout(rect());
    const HitResult hit = hitTest(layout, m_lastHoverPos);

    int safeLevel = -1;
    if (hit.type == HitType::Header || hit.type == HitType::Button ||
        hit.type == HitType::NoTestsButton || hit.type == HitType::PeekButton) {
        safeLevel = hit.level;
    }
    if (hit.type == HitType::Button) {
        if (m_submenuStack.size() > static_cast<size_t>(hit.level + 1)) {
            if (m_submenuStack[hit.level + 1].anchorIndex == hit.index) {
                safeLevel = hit.level + 1;
            }
        }
    }

    if (safeLevel < static_cast<int>(m_submenuStack.size()) - 1) {
        m_submenuStack.resize(std::max(0, safeLevel + 1));
        update();
    }
}

void PieMenuWindow::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        m_isDraggingBar = false;
        if (m_isDraggingDim) {
            m_isDraggingDim = false;
            sharedMonitorManager().flushWlDim();
        }
    }
}

void PieMenuWindow::wheelEvent(QWheelEvent *event) {
    if (!m_isMenuHost || !m_cursorPos.has_value()) {
        return;
    }
    const auto layout = computeLayout(rect());
    const HitResult hit = hitTest(layout, event->position());

    if (hit.type == HitType::DimBar) {
        const int delta = event->angleDelta().y();
        if (delta != 0) {
            const int step = delta > 0 ? 5 : -5;
            const int cur = static_cast<int>(m_dimBrightness);
            const uint32_t newPct = static_cast<uint32_t>(std::clamp(cur + step, 10, 100));
            if (m_dimBrightness != newPct) {
                m_dimBrightness = newPct;
                sharedMonitorManager().applyWlDim(newPct);
                update();
            }
        }
    } else if (hit.type == HitType::Bar && hit.index < static_cast<size_t>(m_monitors.size())) {
        const int delta = event->angleDelta().y();
        if (delta != 0) {
            const int step = delta > 0 ? 5 : -5;
            const int cur = static_cast<int>(m_monitors[hit.index].brightness);
            const uint32_t newPct = std::clamp(cur + step, 0, 100);
            sharedMonitorManager().applyBrightness(m_monitors[hit.index], newPct);
            m_ddcFlushTimer.start(30);
            update();
        }
    }
}

void PieMenuWindow::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        closeAllWindows();
        return;
    }
    if (event->key() == Qt::Key_Backspace) {
        if (!goBack()) {
            closeAllWindows();
        }
        return;
    }
    QWidget::keyPressEvent(event);
}
