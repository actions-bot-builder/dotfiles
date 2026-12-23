#pragma once

#include "config.h"
#include "monitormanager.h"

#include <QEnterEvent>
#include <QPointF>
#include <QRectF>
#include <QTimer>
#include <QWidget>
#include <chrono>
#include <optional>
#include <vector>

// Pie menu overlay window and submenu state.

namespace CommonUi {
}

struct SubmenuLevel {
    QList<MenuItem> items;
    QString label;
    size_t anchorIndex = 0;
};

struct PanelData {
    QList<MenuItem> items;
    QString label;
    int level = -1;
    bool hasHeader = false;
    QRectF rect;
    std::vector<QRectF> buttons;
    std::vector<QRectF> noTestsButtons;
    /// The "Peek" segment of a yek command, in the same container as its main
    /// button. Empty rect for every other item.
    std::vector<QRectF> peekButtons;
    QRectF anchorRect;
};

struct BarData {
    enum class Kind {
        Monitor,
        WlDim
    };
    Kind kind = Kind::Monitor;
    size_t monitorIndex = 0;
    QRectF rect;
};

class PieMenuWindow : public QWidget {
    Q_OBJECT
public:
    PieMenuWindow(QScreen *targetScreen = nullptr,
                  std::optional<QPointF> initialCursorPos = std::nullopt, QWidget *parent = nullptr);
    ~PieMenuWindow() override;

    /// Closes every open menu and quits: a second launch toggles the pie menu
    /// off instead of stacking another copy on top.
    static void closeAllWindows();
    bool isMenuHost() const { return m_isMenuHost; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void changeEvent(QEvent *event) override;

private slots:
    void onPeriodicDdcCheck();
    void onDdcFlushTimer();
    void onBrightnessQueried(uint32_t bus, uint32_t value);
    void onMonitorsDetected(const QList<MonitorInfo> &monitors);
    void onHoverTimerExpired();

private:
    enum class HitType {
        None,
        Header,
        Button,
        NoTestsButton,
        PeekButton,
        Bar,
        DimBar,
        SettingsButton
    };

    struct HitResult {
        HitType type = HitType::None;
        int level = -1;
        size_t index = 0;
        bool operator==(const HitResult &other) const {
            return type == other.type && level == other.level && index == other.index;
        }
    };

    static MonitorManager &sharedMonitorManager();
    void applyDetectedMonitors(const QList<MonitorInfo> &monitors);
    void setupFonts();
    void updateTimerMenu();
    bool goBack();
    enum class YekMode {
        Normal,
        NoTests,
        Peek
    };
    void executeItem(const MenuItem &item, YekMode mode = YekMode::Normal);
    struct LayoutResult {
        std::vector<PanelData> panels;
        std::vector<BarData> bars;
        QRectF settingsRect;
    };
    LayoutResult computeLayout(const QRectF &screen) const;
    HitResult hitTest(const LayoutResult &layout,
                      const std::optional<QPointF> &pos) const;
    bool isActiveBranch(int level, size_t idx) const;

    Config m_config;
    std::optional<QPointF> m_cursorPos;
    std::vector<SubmenuLevel> m_submenuStack;
    std::chrono::steady_clock::time_point m_startTime;

    bool m_hasNerdFont = false;
    QString m_monoFontFamily;
    QScreen *m_targetScreen = nullptr;

    QList<MonitorInfo> m_monitors;

    QTimer m_ddcCheckTimer;
    QTimer m_ddcFlushTimer;
    QTimer m_hoverTimer;

    uint32_t m_dimBrightness = 100;
    bool m_isDraggingBar = false;
    bool m_isDraggingDim = false;
    size_t m_draggedMonitorIdx = 0;
    std::optional<QPointF> m_lastHoverPos;

    bool m_isMenuHost = false;
    static QList<PieMenuWindow *> s_instances;
};
