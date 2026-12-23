#pragma once

#include "piemenuwindow.h"

#include <QColor>
#include <QPainterPath>
#include <QRectF>
#include <vector>

// Internal button-row geometry helpers for the pie menu window.

inline constexpr double PANEL_WIDTH = 250.0;
inline constexpr double PANEL_GAP = 14.0;
inline constexpr double PANEL_BUTTON_HEIGHT = 36.0;
inline constexpr double PANEL_BUTTON_SPACING = 0.0;
inline constexpr double PANEL_HEADER_SPACING = 4.0;
inline constexpr double PANEL_PADDING = 10.0;
inline constexpr double PANEL_HEADER_HEIGHT = 28.0;
inline constexpr double PANEL_BUTTON_RADIUS = 6.0;
/// Extra width a yek item's "Peek" segment adds to its container, so the main
/// button keeps its full label width.
inline constexpr double PANEL_PEEK_WIDTH = 58.0;
/// Extra width a yek item's "No tests" segment adds to its container.
inline constexpr double PANEL_NO_TESTS_WIDTH = 74.0;
/// The segments share a 1px edge, exactly like CommonUi::ButtonGroup.
inline constexpr double PANEL_SEGMENT_OVERLAP = 1.0;
inline constexpr double WIDGET_PADDING = 12.0;

inline constexpr double BAR_WIDTH = 36.0;
inline constexpr double BAR_SPACING = 8.0;

inline const QColor PANEL_BG(22, 26, 40, 250);
inline const QColor SHADOW_COLOR(0, 0, 0, 90);
inline const QColor BORDER_COLOR(110, 123, 158, 178);

inline const QColor BUTTON_NORMAL_BG(40, 44, 61, 245);
inline const QColor BUTTON_HOVER_BG(78, 120, 211);
inline const QColor BUTTON_ACTIVE_BG(50, 72, 120, 245);

inline const QColor BUTTON_HOVER_BORDER(180, 208, 255);
inline const QColor BUTTON_ACTIVE_BORDER(137, 180, 250);

inline const QColor TEXT_COLOR(237, 240, 255);
inline const QColor MUTED_TEXT_COLOR(181, 191, 216);
inline const QColor ACCENT_COLOR(137, 180, 250);
inline const QColor HEADER_HOVER_BG(78, 120, 211, 90);

inline const QColor BRIGHTNESS_FILL_COLOR(235, 175, 60);
inline const QColor BRIGHTNESS_HOVER_COLOR(250, 195, 80);
inline const QColor DIM_FILL_COLOR(115, 185, 250);
inline const QColor DIM_HOVER_COLOR(145, 205, 255);
inline const QColor MONITOR_ICON_COLOR(24, 58, 145);

/// Painting helpers, implemented in piemenuwindowpaint.cpp.
QColor adjustHoverColor(const QColor &c);
QColor adjustActiveColor(const QColor &c);
const char *iconSymbol(const QString &iconName, bool nerdFontAvailable);
/// Rounded rectangle with an independent radius per corner, so a segmented
/// button can be round on the outside of the block and square where it meets
/// its neighbour.
QPainterPath roundedButtonPath(const QRectF &rect, double topLeft, double topRight,
                               double bottomRight, double bottomLeft);

/// Layout geometry, implemented in piemenuwindow.cpp.
double panelHeight(const std::vector<double> &heights, bool hasHeader);

struct ButtonRowRects {
    std::vector<QRectF> buttons;
    std::vector<QRectF> noTests;
    std::vector<QRectF> peeks;
};

/// Splits each row into the item's button and, when it has them, the No tests
/// and Peek segments on its right. `yekFlags` is parallel to `heights`.
ButtonRowRects buttonRects(const QRectF &panelRect, const std::vector<double> &heights,
                           bool hasHeader, const std::vector<bool> &yekFlags);

std::vector<bool> yekFlags(const QList<MenuItem> &items);

QRectF headerRect(const QRectF &panelRect);

void clampLayout(std::vector<PanelData> &panels, const QRectF &screen, double totalBarsW,
                 double extraBottom = 0.0);
