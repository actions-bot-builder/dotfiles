#include "piemenuwindow.h"
#include <common-qt/ui.h>

#include "debuglog.h"
#include "piemenuwindow_internal.h"


#include <common-qt/widgets.h>
#include <QWindow>
#include <algorithm>
#include <thread>

// Painting lives in piemenuwindowpaint.cpp; layout geometry helpers stay here.

QList<PieMenuWindow *> PieMenuWindow::s_instances;

double panelHeight(const std::vector<double> &heights, bool hasHeader) {
    double h = PANEL_PADDING;
    if (hasHeader) {
        h += PANEL_HEADER_HEIGHT + PANEL_HEADER_SPACING;
    }
    for (double bh : heights) {
        h += bh;
    }
    if (heights.size() > 1) {
        h += (heights.size() - 1) * PANEL_BUTTON_SPACING;
    }
    h += PANEL_PADDING;
    return std::max(h, 40.0);
}

/// Splits each row into the item's button and, when it has them, the No tests
/// and Peek segments on its right. `yekFlags` is parallel to `heights`.
ButtonRowRects buttonRects(const QRectF &panelRect, const std::vector<double> &heights,
                           bool hasHeader, const std::vector<bool> &yekFlags) {
    const double bx = panelRect.left() + PANEL_PADDING;
    double by = panelRect.top() + PANEL_PADDING;
    if (hasHeader) {
        by += PANEL_HEADER_HEIGHT + PANEL_HEADER_SPACING;
    }
    const double bw = panelRect.width() - 2.0 * PANEL_PADDING;
    ButtonRowRects rects;
    rects.buttons.reserve(heights.size());
    rects.noTests.reserve(heights.size());
    rects.peeks.reserve(heights.size());
    for (size_t i = 0; i < heights.size(); ++i) {
        const double bh = heights[i];
        const bool isYek = i < yekFlags.size() && yekFlags[i];
        if (!isYek) {
            rects.buttons.emplace_back(bx, by, bw, bh);
            rects.noTests.emplace_back();
            rects.peeks.emplace_back();
        } else {
            // Overlap the shared edges by one pixel so the segments meet on a
            // single border, like a CommonUi::ButtonGroup row.
            const double noTestsStart = bx + bw - PANEL_PEEK_WIDTH - PANEL_NO_TESTS_WIDTH;
            const double peekStart = bx + bw - PANEL_PEEK_WIDTH;
            rects.buttons.emplace_back(bx, by, bw - PANEL_PEEK_WIDTH - PANEL_NO_TESTS_WIDTH + PANEL_SEGMENT_OVERLAP, bh);
            rects.noTests.emplace_back(noTestsStart, by, PANEL_NO_TESTS_WIDTH + PANEL_SEGMENT_OVERLAP, bh);
            rects.peeks.emplace_back(peekStart, by, PANEL_PEEK_WIDTH, bh);
        }
        by += bh + PANEL_BUTTON_SPACING;
    }
    return rects;
}

std::vector<bool> yekFlags(const QList<MenuItem> &items) {
    std::vector<bool> flags;
    flags.reserve(static_cast<size_t>(items.size()));
    for (const MenuItem &item : items) {
        flags.push_back(!item.isPreview && isYekCommand(item.command));
    }
    return flags;
}

QRectF headerRect(const QRectF &panelRect) {
    return QRectF(panelRect.left() + PANEL_PADDING,
                  panelRect.top() + PANEL_PADDING,
                  panelRect.width() - 2.0 * PANEL_PADDING,
                  PANEL_HEADER_HEIGHT);
}


void clampLayout(std::vector<PanelData> &panels, const QRectF &screen, double totalBarsW,
                 double extraBottom) {
    if (panels.empty() || screen.width() <= 1.0 || screen.height() <= 1.0) {
        return;
    }

    const double pad = WIDGET_PADDING;
    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();

    for (const auto &p : panels) {
        minX = std::min(minX, p.rect.left());
        minY = std::min(minY, p.rect.top());
        maxX = std::max(maxX, p.rect.right());
        maxY = std::max(maxY, p.rect.bottom());
    }

    if (totalBarsW > 0.0) {
        const double barsLeft = panels[0].rect.left() - PANEL_GAP - totalBarsW;
        minX = std::min(minX, barsLeft);
        const double barH = screen.height() * 0.20;
        const double by = std::clamp(panels[0].rect.top(),
                                     screen.top() + WIDGET_PADDING,
                                     std::max(screen.top() + WIDGET_PADDING, screen.bottom() - WIDGET_PADDING - barH));
        maxY = std::max(maxY, by + barH + extraBottom);
    } else {
        const double settingsLeft = panels[0].rect.left() - PANEL_GAP - BAR_WIDTH;
        minX = std::min(minX, settingsLeft);
        maxY = std::max(maxY, panels[0].rect.top() + BAR_WIDTH);
    }

    double offX = 0.0;
    double offY = 0.0;
    if (minX < screen.left() + pad) {
        offX = (screen.left() + pad) - minX;
    }
    if (minY < screen.top() + pad) {
        offY = (screen.top() + pad) - minY;
    }
    if (maxX + offX > screen.right() - pad) {
        offX -= (maxX + offX) - (screen.right() - pad);
    }
    if (maxY + offY > screen.bottom() - pad) {
        offY -= (maxY + offY) - (screen.bottom() - pad);
    }

    if (offX == 0.0 && offY == 0.0) {
        return;
    }

    const QPointF delta(offX, offY);
    for (auto &p : panels) {
        p.rect.translate(delta);
        for (auto &b : p.buttons) {
            b.translate(delta);
        }
        for (auto &b : p.noTestsButtons) {
            b.translate(delta);
        }
        for (auto &b : p.peekButtons) {
            b.translate(delta);
        }
        if (p.anchorRect.isValid()) {
            p.anchorRect.translate(delta);
        }
    }
}

PieMenuWindow::PieMenuWindow(QScreen *targetScreen, std::optional<QPointF> initialCursorPos,
                             QWidget *parent)
    : QWidget(parent),
      m_startTime(std::chrono::steady_clock::now()),
      m_targetScreen(targetScreen) {
    m_config = Config::loadConfig();

    setAttribute(Qt::WA_TranslucentBackground);
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    m_dimBrightness = MonitorManager::readWlDimBrightness();
    setupFonts();
    updateTimerMenu();

    s_instances.append(this);

    create();
    if (!m_targetScreen) {
        m_targetScreen = QGuiApplication::primaryScreen();
    }
    if (m_targetScreen && windowHandle()) {
        windowHandle()->setScreen(m_targetScreen);
        setGeometry(m_targetScreen->geometry().adjusted(0, 0, 0, -1));
    }

    if (initialCursorPos.has_value()) {
        m_cursorPos = initialCursorPos;
        m_isMenuHost = true;
    } else if (QGuiApplication::platformName() == QStringLiteral("xcb")) {
        const QPoint globalPos = QCursor::pos();
        if (m_targetScreen && m_targetScreen->geometry().contains(globalPos)) {
            m_cursorPos = globalPos - m_targetScreen->geometry().topLeft();
            m_isMenuHost = true;
        }
    }

    MonitorManager &mgr = sharedMonitorManager();
    connect(&mgr, &MonitorManager::brightnessQueried, this, &PieMenuWindow::onBrightnessQueried);

    connect(&m_hoverTimer, &QTimer::timeout, this, &PieMenuWindow::onHoverTimerExpired);
    m_hoverTimer.setSingleShot(true);

    connect(&m_ddcCheckTimer, &QTimer::timeout, this, &PieMenuWindow::onPeriodicDdcCheck);
    connect(&m_ddcFlushTimer, &QTimer::timeout, this, &PieMenuWindow::onDdcFlushTimer);
    m_ddcFlushTimer.setSingleShot(true);

    if (s_instances.size() == 1) {
        // The detection runs on the manager's pool and comes back as a signal,
        // so s_instances is only ever read on the GUI thread.
        connect(&mgr, &MonitorManager::monitorsDetected, this,
                &PieMenuWindow::onMonitorsDetected, Qt::UniqueConnection);
        mgr.detectMonitorsInBackground();
    }
}

void PieMenuWindow::onMonitorsDetected(const QList<MonitorInfo> &monitors) {
    for (auto *w : s_instances) {
        if (w) {
            w->applyDetectedMonitors(monitors);
        }
    }
}

void PieMenuWindow::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
}

MonitorManager &PieMenuWindow::sharedMonitorManager() {
    static MonitorManager s_manager;
    return s_manager;
}

void PieMenuWindow::applyDetectedMonitors(const QList<MonitorInfo> &monitors) {
    m_monitors = monitors;
    if (!m_ddcCheckTimer.isActive()) {
        m_ddcCheckTimer.start(2000);
    }
    update();
}

PieMenuWindow::~PieMenuWindow() { s_instances.removeAll(this); }

void PieMenuWindow::closeAllWindows() {
    sharedMonitorManager().flushWlDim();
    const auto instances = s_instances;
    for (auto *w : instances) {
        if (w) {
            w->close();
        }
    }
    QCoreApplication::quit();
}

void PieMenuWindow::changeEvent(QEvent *event) {
    if (event->type() == QEvent::ActivationChange) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - m_startTime).count();
        if (elapsed > 200) {
            bool anyActive = false;
            for (auto *w : s_instances) {
                if (w && w->isActiveWindow()) {
                    anyActive = true;
                    break;
                }
            }
            if (!anyActive) {
                closeAllWindows();
                return;
            }
        }
    }
    QWidget::changeEvent(event);
}

void PieMenuWindow::updateTimerMenu() {
    bool hasTimer = false;
    size_t timerIdx = 0;
    for (size_t i = 0; i < static_cast<size_t>(m_config.menu.size()); ++i) {
        if (m_config.menu[i].label == QStringLiteral("Timers") ||
            m_config.menu[i].label.startsWith(QStringLiteral("Set timer"))) {
            hasTimer = true;
            timerIdx = i;
            break;
        }
    }

    MenuItem timerItem;
    timerItem.label = QStringLiteral("Set timer..");
    timerItem.icon = QStringLiteral("timer");
    timerItem.command = QStringLiteral("__builtin_timer_open__");
    timerItem.submenu.reset();

    if (hasTimer) {
        m_config.menu[timerIdx] = timerItem;
    } else {
        m_config.menu.append(timerItem);
    }
}

void PieMenuWindow::setupFonts() {
    static bool s_initialized = false;
    static bool s_hasNerdFont = false;
    static QString s_monoFontFamily;

    if (!s_initialized) {
        s_initialized = true;

        const QStringList nerdFamiliesToCheck = {
            QStringLiteral("JetBrainsMono Nerd Font"),
            QStringLiteral("JetBrainsMono Nerd Font Mono"),
            QStringLiteral("Symbols Nerd Font"),
            QStringLiteral("Symbols Nerd Font Mono"),
            QStringLiteral("FiraCode Nerd Font"),
            QStringLiteral("Hack Nerd Font"),
            QStringLiteral("UbuntuMono Nerd Font")
        };
        for (const QString &fam : nerdFamiliesToCheck) {
            if (QFontDatabase::hasFamily(fam)) {
                s_hasNerdFont = true;
                break;
            }
        }

        if (QFontDatabase::hasFamily(QStringLiteral("Atkinson Hyperlegible Next"))) {
            s_monoFontFamily = QStringLiteral("Atkinson Hyperlegible Next");
        } else if (QFontDatabase::hasFamily(QStringLiteral("Ubuntu Mono"))) {
            s_monoFontFamily = QStringLiteral("Ubuntu Mono");
        } else if (QFontDatabase::hasFamily(QStringLiteral("UbuntuMono"))) {
            s_monoFontFamily = QStringLiteral("UbuntuMono");
        } else {
            s_monoFontFamily = QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
        }

        if (!s_hasNerdFont) {
            const QStringList families = QFontDatabase::families();
            for (const QString &fam : families) {
                const QString lower = fam.toLower();
                if (lower.contains(QStringLiteral("nerd")) || lower.contains(QStringLiteral("symbols"))) {
                    s_hasNerdFont = true;
                    break;
                }
            }
        }

        if (!s_hasNerdFont) {
            const QStringList nerdCandidatePaths = {
                QStringLiteral("/usr/share/fonts/TTF/SymbolsNerdFont-Regular.ttf"),
                QStringLiteral("/usr/share/fonts/TTF/SymbolsNerdFontMono-Regular.ttf"),
                QStringLiteral("/usr/share/fonts/TTF/JetBrainsMonoNerdFont-Regular.ttf"),
                QStringLiteral("/usr/share/fonts/TTF/JetBrainsMonoNerdFontMono-Regular.ttf"),
                QStringLiteral("/usr/share/fonts/TTF/FiraCodeNerdFont-Regular.ttf"),
                QStringLiteral("/usr/share/fonts/TTF/HackNerdFont-Regular.ttf"),
                QStringLiteral("/usr/share/fonts/noto/NotoColorEmoji.ttf"),
            };

            for (const QString &path : nerdCandidatePaths) {
                if (QFile::exists(path)) {
                    if (QFontDatabase::addApplicationFont(path) >= 0) {
                        s_hasNerdFont = true;
                        break;
                    }
                }
            }
        }

        if (!s_hasNerdFont) {
            const QString localDir = QDir::homePath() + QStringLiteral("/.local/share/fonts");
            const QDir fontDir(localDir);
            const QStringList entries = fontDir.entryList(QDir::Files | QDir::NoDotAndDotDot);
            for (const QString &name : entries) {
                const QString lower = name.toLower();
                const bool isFont = lower.endsWith(QStringLiteral(".ttf")) || lower.endsWith(QStringLiteral(".otf"));
                if (!isFont) {
                    continue;
                }
                const QString fullPath = fontDir.filePath(name);
                if (name.contains(QStringLiteral("Nerd")) || name.contains(QStringLiteral("Symbols"))) {
                    if (QFontDatabase::addApplicationFont(fullPath) >= 0) {
                        s_hasNerdFont = true;
                        break;
                    }
                }
            }
        }
    }

    m_hasNerdFont = s_hasNerdFont;
    m_monoFontFamily = s_monoFontFamily;

    QFont baseFont(m_monoFontFamily);
    if (m_monoFontFamily == QStringLiteral("Atkinson Hyperlegible Next")) {
        baseFont.setStyleHint(QFont::SansSerif);
    } else {
        baseFont.setStyleHint(QFont::Monospace);
    }
    setFont(baseFont);
}

void PieMenuWindow::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (QGuiApplication::platformName() == QStringLiteral("xcb") && !m_cursorPos.has_value()) {
        const QPoint local = mapFromGlobal(QCursor::pos());
        if (rect().contains(local)) {
            m_cursorPos = local;
            m_isMenuHost = true;
        }
    }
}

void PieMenuWindow::enterEvent(QEnterEvent *event) {
    QWidget::enterEvent(event);
    m_lastHoverPos = event->position();

    bool otherIsHost = false;
    for (auto *w : s_instances) {
        if (w != this && w->m_isMenuHost) {
            otherIsHost = true;
            break;
        }
    }

    if (!otherIsHost && !m_cursorPos.has_value()) {
        m_isMenuHost = true;
        m_cursorPos = event->position();
        for (auto *w : s_instances) {
            if (w != this) {
                w->m_isMenuHost = false;
                w->m_hoverTimer.stop();
                w->m_submenuStack.clear();
                w->m_cursorPos = std::nullopt;
                w->update();
            }
        }
        activateWindow();
        raise();
        update();
    }
}

void PieMenuWindow::onPeriodicDdcCheck() {
    if (const auto desired = MonitorManager::loadDdcCacheOpt()) {
        if (sharedMonitorManager().reconcileDdcMonitors(m_monitors, *desired)) {
            update();
        }
    }
}

void PieMenuWindow::onDdcFlushTimer() {
    sharedMonitorManager().flushPending(m_monitors);
    for (const auto &mon : m_monitors) {
        if (mon.pendingBrightness.has_value()) {
            m_ddcFlushTimer.start(30);
            break;
        }
    }
}

void PieMenuWindow::onBrightnessQueried(uint32_t bus, uint32_t value) {
    for (auto &mon : m_monitors) {
        if (mon.monitorType == MonitorType::Ddc && mon.ddcBus == bus) {
            mon.brightness = value;
            update();
            break;
        }
    }
}

bool PieMenuWindow::goBack() {
    if (!m_submenuStack.empty()) {
        m_submenuStack.pop_back();
        update();
        return true;
    }
    return false;
}

void PieMenuWindow::executeItem(const MenuItem &item, YekMode mode) {
    qCDebug(lcPieMenu) << "execute item" << item.label << "command" << item.command;
    if (item.command == QStringLiteral("__builtin_timer_open__")) {
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {QStringLiteral("timer")});
        return;
    }
    if (item.command == QStringLiteral("__builtin_timer_stop__")) {
        QProcess::startDetached(QCoreApplication::applicationFilePath(),
                                {QStringLiteral("timer"), QStringLiteral("--stop")});
        return;
    }
    if (item.command.isEmpty()) {
        return;
    }
    const QString expanded = Config::expandVars(item.command, m_config.variables);
    QString toRun = expanded;
    if (mode == YekMode::Peek) {
        toRun = peekCommand(expanded);
    } else if (mode == YekMode::NoTests) {
        toRun = noTestsCommand(expanded);
    }
    CommonUi::ShellActions::runDetachedShellCommand(toRun);
}

bool PieMenuWindow::isActiveBranch(int level, size_t idx) const {
    if (level == -1) {
        return !m_submenuStack.empty() && m_submenuStack[0].anchorIndex == idx;
    }
    const size_t next = static_cast<size_t>(level + 1);
    if (next < m_submenuStack.size()) {
        return m_submenuStack[next].anchorIndex == idx;
    }
    return false;
}

PieMenuWindow::LayoutResult
PieMenuWindow::computeLayout(const QRectF &screen) const {
    std::vector<PanelData> panels;
    std::vector<BarData> bars;
    QRectF settingsRect;

    if (!m_cursorPos.has_value()) {
        return LayoutResult{panels, bars, settingsRect};
    }

    const size_t rootN = static_cast<size_t>(m_config.menu.size());
    std::vector<double> rootHeights(rootN, PANEL_BUTTON_HEIGHT);
    const std::vector<bool> rootYek = yekFlags(m_config.menu);
    const bool rootHasYek = std::any_of(rootYek.begin(), rootYek.end(),
                                        [](bool v) { return v; });
    const double rootW = PANEL_WIDTH + (rootHasYek ? (PANEL_PEEK_WIDTH + PANEL_NO_TESTS_WIDTH) : 0.0);
    const double rootH = panelHeight(rootHeights, false);
    const QRectF rootRect(m_cursorPos->x(), m_cursorPos->y(), rootW, rootH);

    PanelData rootPanel;
    rootPanel.items = m_config.menu;
    rootPanel.label = QString();
    rootPanel.level = -1;
    rootPanel.hasHeader = false;
    rootPanel.rect = rootRect;
    const ButtonRowRects rootRects = buttonRects(rootRect, rootHeights, false, rootYek);
    rootPanel.buttons = rootRects.buttons;
    rootPanel.noTestsButtons = rootRects.noTests;
    rootPanel.peekButtons = rootRects.peeks;
    panels.push_back(std::move(rootPanel));

    for (size_t idx = 0; idx < m_submenuStack.size(); ++idx) {
        const SubmenuLevel &levelData = m_submenuStack[idx];
        const size_t n = static_cast<size_t>(levelData.items.size());

        std::vector<double> heights(n, PANEL_BUTTON_HEIGHT);
        const std::vector<bool> rowYek = yekFlags(levelData.items);
        const bool hasYek = std::any_of(rowYek.begin(), rowYek.end(),
                                        [](bool v) { return v; });
        double currentPanelWidth = PANEL_WIDTH + (hasYek ? (PANEL_PEEK_WIDTH + PANEL_NO_TESTS_WIDTH) : 0.0);

        for (size_t i = 0; i < n; ++i) {
            if (levelData.items[i].isPreview) {
                QFont previewFont(m_monoFontFamily);
                previewFont.setPointSizeF(8.5);
                previewFont.setBold(false);
                QFontMetricsF fm(previewFont);

                const double maxTextWidth = 600.0 - 32.0;
                const QRectF bounds = fm.boundingRect(QRectF(0, 0, maxTextWidth, 10000.0),
                                                      Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
                                                      levelData.items[i].label);

                currentPanelWidth = std::clamp(bounds.width() + 32.0, PANEL_WIDTH, 600.0);
                heights[i] = std::max(PANEL_BUTTON_HEIGHT, bounds.height() + 16.0);
            }
        }

        const double h = panelHeight(heights, true);
        const PanelData &prev = panels.back();
        const size_t anchorIdx = levelData.anchorIndex;
        const QRectF anchorRect = prev.buttons[anchorIdx];

        const double px = prev.rect.right() + PANEL_GAP;
        const double py = anchorRect.top() - (PANEL_PADDING + PANEL_HEADER_HEIGHT + PANEL_HEADER_SPACING);
        const QRectF rect(px, py, currentPanelWidth, h);

        PanelData pData;
        pData.items = levelData.items;
        pData.label = levelData.label;
        pData.level = static_cast<int>(idx);
        pData.hasHeader = true;
        pData.rect = rect;
        const ButtonRowRects rowRects = buttonRects(rect, heights, true, rowYek);
        pData.buttons = rowRects.buttons;
        pData.noTestsButtons = rowRects.noTests;
        pData.peekButtons = rowRects.peeks;
        pData.anchorRect = anchorRect;
        panels.push_back(std::move(pData));
    }

    const size_t numM = static_cast<size_t>(m_monitors.size());
    const size_t numBars = numM + 1;
    const double totalBarsW = numBars * BAR_WIDTH + std::max(0.0, static_cast<double>(numBars - 1) * BAR_SPACING);

    clampLayout(panels, screen, totalBarsW, 10.0 + BAR_WIDTH);

    if (!panels.empty()) {
        const PanelData &firstPanel = panels[0];
        const double barH = screen.height() * 0.20;
        const double by = std::clamp(firstPanel.rect.top(),
                                     screen.top() + WIDGET_PADDING,
                                     std::max(screen.top() + WIDGET_PADDING, screen.bottom() - WIDGET_PADDING - barH));
        const double barsStartX = firstPanel.rect.left() - PANEL_GAP - totalBarsW;

        for (size_t i = 0; i < numM; ++i) {
            const double bx = barsStartX + i * (BAR_WIDTH + BAR_SPACING);
            bars.push_back(BarData{
                BarData::Kind::Monitor,
                i,
                QRectF(bx, by, BAR_WIDTH, barH)
            });
        }
        const double dimBx = barsStartX + numM * (BAR_WIDTH + BAR_SPACING);
        bars.push_back(BarData{
            BarData::Kind::WlDim,
            0,
            QRectF(dimBx, by, BAR_WIDTH, barH)
        });
        settingsRect = QRectF(bars[0].rect.left(), bars[0].rect.bottom() + 10.0, BAR_WIDTH, BAR_WIDTH);
    }

    return LayoutResult{panels, bars, settingsRect};
}

PieMenuWindow::HitResult
PieMenuWindow::hitTest(const LayoutResult &layout,
                       const std::optional<QPointF> &pos) const {
    if (!pos.has_value()) {
        return HitResult{HitType::None, -1, 0};
    }
    const QPointF p = *pos;

    if (layout.settingsRect.isValid() && layout.settingsRect.contains(p)) {
        return HitResult{HitType::SettingsButton, -1, 0};
    }

    for (const auto &bar : layout.bars) {
        if (bar.rect.contains(p)) {
            if (bar.kind == BarData::Kind::WlDim) {
                return HitResult{HitType::DimBar, -1, 0};
            }
            return HitResult{HitType::Bar, -1, bar.monitorIndex};
        }
    }

    for (auto it = layout.panels.rbegin(); it != layout.panels.rend(); ++it) {
        if (it->hasHeader) {
            const QRectF hRect = headerRect(it->rect);
            if (hRect.contains(p)) {
                return HitResult{HitType::Header, it->level, 0};
            }
        }
        for (size_t idx = 0; idx < it->buttons.size(); ++idx) {
            if (idx < it->noTestsButtons.size() && it->noTestsButtons[idx].contains(p)) {
                return HitResult{HitType::NoTestsButton, it->level, idx};
            }
            if (idx < it->peekButtons.size() && it->peekButtons[idx].contains(p)) {
                return HitResult{HitType::PeekButton, it->level, idx};
            }
            if (it->buttons[idx].contains(p)) {
                return HitResult{HitType::Button, it->level, idx};
            }
        }
    }

    return HitResult{HitType::None, -1, 0};
}
