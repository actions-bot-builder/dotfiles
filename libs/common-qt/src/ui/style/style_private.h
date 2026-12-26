#pragma once

#include "theme_core.h"

#include <QByteArray>
#include <QColor>
#include <QFont>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QRectF>
#include <QString>
#include <QWidget>

#include <optional>

class QApplication;
class QCalendarWidget;
class QPainter;
class QStyleOption;
class QStyleOptionMenuItem;
class QTreeView;

namespace CommonUi {

class ProxyStyle;

namespace StylePrivate {

/// `commonUiFontScale` value meaning "keep the widget's own size".
inline constexpr int kInheritedFontScale = -1000;

/// Transient per-widget animation state. Held outside QObject's dynamic
/// property bag: paint reads it on every frame, and a property write per frame
/// would emit a DynamicPropertyChange storm across the whole application.
enum class Frame { Hover, Press, Check };

qreal frameValue(const QWidget *widget, Frame frame, qreal fallback = 0.0);
bool isAnimating(const QWidget *widget, Frame frame);
/// Progress of the check mark for the state being painted. A check state that
/// changed without a toggled signal (blocked signals, a model push) has no
/// animation running, so the frame is settled to that state before it is read.
qreal checkProgress(const QWidget *widget, bool checked);
void animateFrame(QWidget *widget, Frame frame, qreal target, int durationMs);
void forgetFrames(QWidget *widget);

/// True while focus was reached with the keyboard, so a focus ring appears for
/// Tab/arrow navigation but not for a mouse click.
bool keyboardFocusModality();
void setKeyboardFocusModality(bool keyboard);

/// Widgets this style paints itself, and the nearest one from a child (a combo
/// box's internal line edit, a spin box's editor) so hover and press land on
/// the control rather than its editor.
QWidget *styleControlFor(QObject *object);
bool isAnimatedControl(const QWidget *widget);

/// Contract properties: a change to any of these needs a repaint, and the
/// size-affecting ones also need a new geometry.
bool isContractProperty(const QByteArray &name);
bool isGeometryProperty(const QByteArray &name);
QString styleVariantName(StyleVariant variant);
std::optional<StyleVariant> styleVariantFromName(const QString &name);

/// Applies the text role/size a widget carries as properties (the replacement
/// for per-widget `color:`/`font-size:` stylesheet rules).
void applyTextStyle(QWidget *widget);

/// Re-applies the property-driven font and text styling after a theme change.
void refreshWidgetAppearance(QWidget *widget);

/// Installs the application-wide event filter (hover, press, focus modality,
/// contract properties, Shift+wheel, wheel value guard).
void installEventFilters(QApplication *application, ProxyStyle *style);

// Painting primitives.
struct PanelCorners {
  qreal topLeft;
  qreal topRight;
  qreal bottomRight;
  qreal bottomLeft;

  QPainterPath path(const QRectF &rect) const;
};

PanelCorners panelCorners(const QWidget *widget, qreal radius);

void roundedRect(QPainter *painter, const QRectF &rect, const QColor &fill, const QColor &stroke,
                 qreal radius, qreal strokeWidth = 1.0);
/// Per-corner radii, for a control that shares an edge with a neighbour.
void roundedRectCorners(QPainter *painter, const QRectF &rect, const QColor &fill,
                        const QColor &stroke, qreal topLeft, qreal topRight, qreal bottomRight,
                        qreal bottomLeft, qreal strokeWidth = 1.0);
void drawInsetShadow(QPainter *painter, const QRectF &rect, qreal radius,
                     bool shadeLeft = true, bool shadeRight = true, bool shadeTop = true,
                     qreal strength = 1.0, const PanelCorners *clipCorners = nullptr);
void drawRaisedRelief(QPainter *painter, const QRectF &rect, qreal topLeft, qreal topRight,
                      qreal bottomRight, qreal bottomLeft, qreal hover, qreal press,
                      bool enabled);
void drawEditorUnderline(QPainter *painter, const QRectF &rect, const QColor &colour,
                         qreal radius, qreal thickness = 2.0);
void drawFocusRing(QPainter *painter, const QRectF &rect, const QColor &colour, qreal radius);
void drawChevron(QPainter *painter, const QRectF &rect, const QColor &colour, bool up);
/// A chevron rotated by `degrees` around its centre: 0 points right, 90 down.
void drawRotatedChevron(QPainter *painter, const QRectF &rect, const QColor &colour,
                        qreal degrees);

/// Qt's private popup containers for combo boxes and date editors.
bool isComboPopupFrame(const QWidget *widget);
bool isCalendarPopup(const QWidget *widget);
const QCalendarWidget *calendarForDayView(const QWidget *widget);
bool isCalendarNavigationBar(const QWidget *widget);
bool isItemViewPopup(const QWidget *widget);
void drawPopoverPanel(QPainter *painter, const QRectF &rect, const QColor &border,
                      qreal radius, qreal borderWidth);
inline constexpr int kItemViewPopupBorderWidth = 2;

struct MenuItemColumns {
  explicit MenuItemColumns(const QStyleOptionMenuItem &item);

  int padding;
  int iconExtent;
  int shortcutGap;
  int check;
  int icon;
  int arrow;
};

/// The expander's rotation while a row opens or closes. A tree grows and
/// shrinks its rows on expand, so the animation is keyed by the row the view
/// reported rather than by the model index the paint pass never sees.
qreal branchChevronAngle(const QWidget *view, int rowTop, bool expanded);
void installBranchAnimation(QTreeView *view);
void drawCheckMark(QPainter *painter, const QRectF &rect, const QColor &colour, qreal progress);
void drawDash(QPainter *painter, const QRectF &rect, const QColor &colour);

using ThemeCore::mixColor;
/// The fill a button shows while the pointer is held: its own colour, darker.
using ThemeCore::pressedShade;

/// Resolved fill/ink for a built-in style variant.
using ThemeCore::VariantColors;

/// The fill an un-pressed button shows when no instance colour overrides it: a
/// borderless button is the flat control surface, everything else its variant's
/// own fill. The panel and the label ink both read the resting fill from here so
/// they cannot disagree about which colour is being held.
QColor restingButtonFill(const QWidget *widget, const VariantColors &variants);
QColor resolvedButtonFill(const QWidget *widget, bool enabled, bool checked,
                          qreal hover, qreal press);

VariantColors resolveVariant(std::optional<StyleVariant> variant, bool small);

/// Height of a regular control (or the dense one) at the current theme scale.
int controlHeight(const QStyleOption *option, const QWidget *widget, bool small);
bool smallControl(const QWidget *widget);
int buttonHorizontalPadding(const QWidget *widget, bool iconOnly, bool toolButton);
int controlRadius();
int smallRadius();

/// Text colour a variant's label is drawn with.
QColor variantInk(std::optional<StyleVariant> variant, bool small);
/// The foreground used by a themed button's label and monochrome icon, chosen
/// to contrast with the fill currently being painted.
QColor buttonInk(const QWidget *widget, bool enabled = true, bool checked = false,
                 qreal hover = 0.0, qreal press = 0.0);
/// Recolour a single-colour icon while leaving genuinely multi-colour artwork intact.
QPixmap recolorMonochromeIcon(const QPixmap &source, const QColor &ink);

}
}
