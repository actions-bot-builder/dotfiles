// Primitive, control and complex-control painters for the shared Qt style.
#include "common-qt/proxy_style.h"

#include "common-qt/design_tokens.h"
#include "common-qt/splitter.h"
#include "common-qt/theme.h"
#include "style_private.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QCalendarWidget>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QFontMetrics>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPixmapCache>
#include <QScrollBar>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QStyleOptionFrame>
#include <QStyleOptionHeader>
#include <QStyleOptionMenuItem>
#include <QStyleOptionSlider>
#include <QStyleOptionSpinBox>
#include <QStyleOptionTab>
#include <QStyleOptionToolButton>
#include <QStyleOptionViewItem>
#include <QTabBar>
#include <QTableView>
#include <QTextEdit>
#include <QToolButton>

#include <algorithm>

namespace CommonUi {

using namespace StylePrivate;

namespace {

const auto colour = [](ColorRole role) { return themeColor(role); };

int radiusFor(const QWidget *widget) {
  return smallControl(widget) ? smallRadius() : controlRadius();
}

QFont fontFor(const QStyleOption *option, const QWidget *widget) {
  Q_UNUSED(option);
  return widget ? widget->font() : QApplication::font();
}

std::optional<StyleVariant> variantOf(const QWidget *widget) {
  return styleVariant(widget);
}

/// Where a button's icon and label sit. Centred unless the widget asks for a
/// leading edge: a row in the tag filter reads as a list entry, not a button.
Qt::Alignment buttonLabelAlignment(const QWidget *widget) {
  const QVariant value = widget ? widget->property(StyleProperties::TextAlign) : QVariant();
  if (!value.isValid()) {
    return Qt::AlignCenter;
  }
  return static_cast<Qt::Alignment>(value.toInt()) | Qt::AlignVCenter;
}

/// The tree's branch lines: a grey between the panel fill and the border, so
/// the skeleton of a tree shows on a surface panel instead of sinking into it.
QColor branchLineColour() {
  return mixColor(colour(ColorRole::BorderSubtle), colour(ColorRole::Border), 0.55);
}

/// A divider is a quiet rule between two values, not the outline of a control,
/// so it is the muted ink let down over the surface it separates. The border's
/// blue-grey belongs on field edges; a rule drawn in it separated two numbers
/// with what read as a second field boundary.
QColor dividerColour() {
  QColor ink = colour(ColorRole::DimText);
  ink.setAlphaF(0.6);
  return ink;
}

/// True while a combo box's list is open: the field keeps a lifted fill so the
/// control the popup belongs to is still readable under it.
bool comboPopupOpen(const QWidget *widget) {
  const auto *combo = qobject_cast<const QComboBox *>(widget);
  return combo && combo->view() && combo->view()->isVisible();
}

/// The combo box dropdown: the popover card's hairline around one flat surface.
/// Unlike a menu panel it carries no inset shade - that darkened the band the
/// rows sit on, which read as a second background colour around them.
void drawComboPopupPanel(QPainter *painter, const QRectF &rect) {
  const qreal radius = scalePx(DesignTokens::Popover::Radius);
  roundedRect(painter, rect, colour(ColorRole::ComboPopupBackground), Qt::transparent, radius);
  roundedRect(painter, rect, Qt::transparent, colour(ColorRole::Border), radius,
              scalePx(DesignTokens::Geometry::BorderWidth));
}

void drawCalendarCell(QPainter *painter, const QStyleOptionViewItem &item,
                      const QCalendarWidget &calendar, const QWidget *view) {
  const bool header = (item.index.row() == 0
                       && calendar.horizontalHeaderFormat() != QCalendarWidget::NoHorizontalHeader)
      || (item.index.column() == 0
          && calendar.verticalHeaderFormat() != QCalendarWidget::NoVerticalHeader);
  const bool enabled = item.state & QStyle::State_Enabled;
  const bool selected = !header && (item.state & QStyle::State_Selected);
  const QPalette::ColorGroup cellGroup = enabled
      ? ((item.state & QStyle::State_Active) ? QPalette::Active : QPalette::Inactive)
      : QPalette::Disabled;
  const QPalette &gridPalette = view->palette();
  const QPalette::ColorGroup gridGroup = view->isEnabled()
      ? (view->isActiveWindow() ? QPalette::Active : QPalette::Inactive)
      : QPalette::Disabled;
  const QColor background = item.backgroundBrush.color();
  const auto defaultRole = header ? QPalette::AlternateBase : QPalette::Base;

  painter->save();
  painter->setClipRect(item.rect, Qt::IntersectClip);
  // Qt's calendar model supplies palette backgrounds even for ordinary dates.
  // Only a custom date or header fill should cover the shared panel.
  if (item.backgroundBrush.style() != Qt::NoBrush
      && background != gridPalette.color(gridGroup, defaultRole)
      && background != gridPalette.color(gridGroup, QPalette::Window)) {
    painter->fillRect(item.rect, item.backgroundBrush);
  }
  if (selected || (!header && enabled && (item.state & QStyle::State_MouseOver))) {
    const int inset = scalePx(2);
    roundedRect(painter, QRectF(item.rect).adjusted(inset, inset, -inset, -inset),
                selected ? colour(ColorRole::Selection) : rowHoverColor(),
                Qt::transparent, smallRadius());
  }

  QColor ink = item.palette.color(cellGroup, QPalette::Text);
  if (selected) {
    ink = item.palette.color(cellGroup, QPalette::HighlightedText);
  } else if (!enabled) {
    ink = colour(ColorRole::DimText);
  } else if (ink == Qt::red || (header && ink == gridPalette.color(gridGroup, QPalette::Text))) {
    ink = colour(ColorRole::SecondaryText);
  }
  painter->setPen(ink);
  painter->setFont(item.font);
  // This is a centered label in a day cell, with no table gutter or elision.
  painter->drawText(item.rect, Qt::AlignCenter | Qt::TextSingleLine, item.text);
  painter->restore();
}

/// A pane-style tab: the bar that sits on top of a pane, so the selected tab
/// opens into the page below instead of floating with an underline. Its edge
/// stays deliberately dark and quiet against the page surface.
void drawPaneTabShape(QPainter *painter, const QStyleOptionTab *tab) {
  const bool selected = tab->state & QStyle::State_Selected;
  const bool hovered = tab->state & QStyle::State_MouseOver;
  const QRectF rect = QRectF(tab->rect.adjusted(0, 0, -tabBarGap(), 0));
  if (rect.width() <= 2 || rect.height() <= 2) {
    return;
  }
  const qreal radius = std::min<qreal>(scalePx(currentThemeConfig().cornerRadiusPx),
                                       rect.width() / 2.0);
  const QColor fill = selected ? colour(ThemeCore::TabsPaneSelectedBg)
                               : (hovered ? colour(ThemeCore::TabsPaneHoverBg)
                                          : colour(ThemeCore::TabsPaneIdleBg));
  const QColor stroke = colour(ColorRole::PaneTabBorder);

  // The body runs one row past the tab's own rect: the bar has to meet the
  // pane's top edge, or a sliver of window shows between them.
  const qreal bottom = rect.bottom() + 1.0;
  QPainterPath body;
  body.moveTo(rect.left(), bottom);
  body.lineTo(rect.left(), rect.top() + radius);
  body.quadTo(rect.left(), rect.top(), rect.left() + radius, rect.top());
  body.lineTo(rect.right() - radius, rect.top());
  body.quadTo(rect.right(), rect.top(), rect.right(), rect.top() + radius);
  body.lineTo(rect.right(), bottom);
  body.closeSubpath();
  painter->fillPath(body, fill);

  // Three sides only: the bottom stays open, so the tab reads as part of the
  // pane rather than as a box above it.
  QPainterPath edge;
  edge.moveTo(rect.left() + 0.5, bottom);
  edge.lineTo(rect.left() + 0.5, rect.top() + radius);
  edge.quadTo(rect.left() + 0.5, rect.top() + 0.5, rect.left() + radius, rect.top() + 0.5);
  edge.lineTo(rect.right() - radius - 0.5, rect.top() + 0.5);
  edge.quadTo(rect.right() - 0.5, rect.top() + 0.5, rect.right() - 0.5, rect.top() + radius);
  edge.lineTo(rect.right() - 0.5, bottom);
  painter->setPen(QPen(stroke, 1.0));
  painter->setBrush(Qt::NoBrush);
  painter->drawPath(edge);

  // REGRESSION GUARD: Paint a clear accent indicator on the active pane tab so
  // selected vs hovered tabs remain unambiguous across every tab bar.
  if (selected) {
    const qreal indicatorHeight =
        std::max(1, scalePx(ThemeCore::ContractTabsPaneIndicatorHeightPx));
    const qreal inset = std::max<qreal>(radius, scalePx(4));
    const QRectF indicator(rect.left() + inset, rect.top() + 0.5,
                           std::max<qreal>(0.0, rect.width() - 2.0 * inset),
                           indicatorHeight);
    if (indicator.width() > 0.0) {
      painter->fillRect(indicator, colour(ThemeCore::TabsPaneSelectedInk));
    }
  }
}

/// Rest, hover and focused fill for a text field. At rest the field is a shallow
/// well lifted off the panel, so it reads as somewhere to type without a border
/// around it; the pointer lifts it one more step, and focus takes it down to
/// @input-surface. The field being typed in is the darkest surface on screen -
/// that is what makes the caret and the accent underline stand out.
QColor editorFill(bool hovered, bool focused) {
  if (focused) {
    return colour(ThemeCore::InputFocus);
  }
  if (hovered) {
    return colour(ThemeCore::InputHover);
  }
  return colour(ThemeCore::InputRest);
}

bool isValidationError(const QWidget *widget) {
  return widget && widget->property(StyleProperties::Validation).toBool();
}

/// Colours an instance carries instead of a variant's: a tag chip's tint, a
/// colour swatch, an error toast. The widget states *which* colour (it is data:
/// the tag, the picked colour, the score) and the style stays the painter, so a
/// theme change still reaches every surface through the tokens around them.
///
/// An unset property means "use the variant", which is why these are read as a
/// QVariant first: a transparent `commonUiBorder` is a request for no hairline.
QColor instanceFill(const QWidget *widget) {
  return widget ? widget->property(StyleProperties::Fill).value<QColor>() : QColor();
}

QColor instanceBorder(const QWidget *widget) {
  return widget ? widget->property(StyleProperties::Border).value<QColor>() : QColor();
}

/// A negative `commonUiRadius` asks for a pill (and, on a square widget, a
/// disc): the score badge and the page indicator are circles.
qreal instanceRadius(const QWidget *widget, qreal fallback, const QRectF &rect) {
  const QVariant value = widget ? widget->property(StyleProperties::Radius) : QVariant();
  if (!value.isValid()) {
    return fallback;
  }
  const int radius = value.toInt();
  return radius < 0 ? std::min(rect.width(), rect.height()) / 2.0 : qreal(scalePx(radius));
}

/// A panel uses its surface fill and inset shading. A pane butted against a
/// splitter handle keeps a square edge on the touching side, so the two panes
/// read as one surface up to the handle.
void drawPanelBackground(QPainter *painter, const QRectF &rect, const QWidget *widget) {
  const bool square = qobject_cast<const QHeaderView *>(widget)
                      || qobject_cast<const QTableView *>(widget);
  const qreal radius = square ? 0
                              : instanceRadius(widget, scalePx(currentThemeConfig().cornerRadiusPx + 1), rect);
  QColor fill = instanceFill(widget);
  if (!fill.isValid()) {
    fill = colour(ColorRole::Surface);
  }
  const QColor border = instanceBorder(widget);
  const PanelCorners corners = panelCorners(widget, radius);
  // Panels separate from their surroundings through the fill and a soft inner
  // shade instead of a contrasting outline. An explicitly supplied border is
  // still used for data-coloured surfaces such as error toasts and badges.
  const bool hasBorder = border.isValid() && border.alpha() > 0;
  const QVariant width = widget ? widget->property(StyleProperties::BorderWidth) : QVariant();
  roundedRectCorners(painter, rect, fill, border, corners.topLeft, corners.topRight,
                     corners.bottomRight, corners.bottomLeft,
                     width.isValid() ? width.toReal() : 1.0);
  if (!hasBorder && !qobject_cast<const QAbstractItemView *>(widget)) {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setClipPath(corners.path(rect), Qt::IntersectClip);
    // Keep panel surfaces quieter than editor wells and other inset controls.
    drawInsetShadow(painter, rect, 0, true, true, true, 0.45);
    painter->restore();
  }
}

/// The editor panel shared by line edits, combo boxes, spin boxes and text
/// areas: a borderless rounded fill with a focus underline.
void drawEditorPanel(QPainter *painter, const QRectF &rect, const QStyleOption *option,
                     const QWidget *widget, qreal radius, bool active = false) {
  const bool enabled = option->state & QStyle::State_Enabled;
  const bool focused = option->state & QStyle::State_HasFocus;
  const qreal hover = enabled ? frameValue(widget, Frame::Hover, 0.0) : 0.0;
  const bool error = isValidationError(widget);

  // An open date popup takes focus away from its editor, so the active fill
  // keeps that field identifiable. Combo boxes keep their own fixed surface.
  const bool comboBox = qobject_cast<const QComboBox *>(widget);
  QColor fill = comboBox ? colour(ColorRole::ComboPopupSurface)
                         : editorFill(hover > 0.5, focused);
  QColor underline = error ? colour(ThemeCore::InputUnderlineError) : colour(ThemeCore::InputUnderlineRest);
  if (!enabled) {
    fill = colour(ThemeCore::InputDisabled);
    underline = Qt::transparent;
  } else if (error) {
    fill = tintedSurface(colour(ColorRole::Error), DesignTokens::Input::ErrorTintAmount);
  } else if (active && !comboBox) {
    fill = mixColor(fill, colour(ColorRole::Selection), 0.35);
  }

  roundedRect(painter, rect, fill, Qt::transparent, radius);
  if (focused) {
    drawEditorUnderline(painter, rect,
                        error ? colour(ThemeCore::InputUnderlineError) : colour(ThemeCore::InputUnderlineFocus),
                        ThemeCore::ContractInputUnderlineRadiusPx,
                        ThemeCore::ContractInputUnderlineThicknessFocusedPx);
  } else if (enabled) {
    drawEditorUnderline(painter, rect, underline, radius,
                        scalePx(ThemeCore::ContractInputUnderlineThicknessRestPx));
  }
}

void drawButtonPanel(QPainter *painter, const QRectF &rect, const QStyleOption *option,
                     const QWidget *widget) {
  const bool enabled = option->state & QStyle::State_Enabled;
  const bool checked = option->state & QStyle::State_On;
  const bool small = smallControl(widget);
  const VariantColors variants = resolveVariant(variantOf(widget), small);
  const QVariant segmentProperty =
      widget ? widget->property(StyleProperties::SegmentPosition) : QVariant();
  bool hasSegmentPosition = false;
  const SegmentPosition segment =
      static_cast<SegmentPosition>(segmentProperty.toInt(&hasSegmentPosition));
  const bool groupedSegment = hasSegmentPosition;
  const qreal hover = enabled ? frameValue(widget, Frame::Hover, 0.0) : 0.0;
  const qreal press = enabled
      ? std::max(frameValue(widget, Frame::Press, 0.0),
                 (option->state & QStyle::State_Sunken) ? 1.0 : 0.0)
      : 0.0;

  const QColor instance = instanceFill(widget);
  QColor fill = variants.fill;
  if (instance.isValid()) {
    // An instance colour is the whole fill: hover lifts it, a press deepens it.
    fill = mixColor(mixColor(instance, instance.lighter(115), hover),
                    pressedShade(instance), press);
  } else {
    const QColor toggle =
        widget ? widget->property(StyleProperties::SegmentToggleColor).value<QColor>() : QColor();
    const QColor selected = toggle.isValid() ? toggle : colour(ThemeCore::ButtonSelected);
    const QColor selectedHover =
        toggle.isValid() ? toggle.lighter(120) : colour(ThemeCore::ButtonSelectedHover);
    fill = ThemeCore::buttonFill(
        enabled, checked, restingButtonFill(widget, variants),
        groupedSegment ? colour(ThemeCore::ButtonSelected) : variants.hoverFill,
        colour(ThemeCore::ButtonDisabled), selected, selectedHover, hover, press);
  }

  qreal radius = instanceRadius(widget, radiusFor(widget), rect);
  const auto variant = variantOf(widget);
  if (variant == StyleVariant::Pill) {
    radius = rect.height() / 2.0;
  }

  // A segment shares its inner edges with its neighbours: only the outer ends
  // of the row are rounded.
  qreal topLeft = radius;
  qreal topRight = radius;
  qreal bottomRight = radius;
  qreal bottomLeft = radius;
  if (segment == SegmentPosition::First) {
    topRight = bottomRight = 0;
  } else if (segment == SegmentPosition::Middle) {
    topLeft = topRight = bottomRight = bottomLeft = 0;
  } else if (segment == SegmentPosition::Last) {
    topLeft = bottomLeft = 0;
  }

  const auto *toolButton = qobject_cast<const QToolButton *>(widget);
  const bool autoRaised = toolButton && toolButton->autoRaise() && !variant;
  if (autoRaised && !(option->state & (QStyle::State_MouseOver | QStyle::State_Sunken
                                       | QStyle::State_On))) {
    return;
  }

  const bool instanceStroke = instanceBorder(widget).isValid()
                              && instanceBorder(widget).alpha() > 0;
  if (instanceStroke) {
    roundedRectCorners(painter, rect, fill, instanceBorder(widget), topLeft, topRight, bottomRight,
                       bottomLeft);
  } else {
    roundedRectCorners(painter, rect, fill, Qt::transparent, topLeft, topRight, bottomRight,
                       bottomLeft);
  }
  if (variant == StyleVariant::Primary) {
    drawInsetShadow(painter, rect, radius);
  }
  // Inset-panel actions use a quiet fill at rest and rely on the hover fill,
  // without a raised edge or outline, to show their interactive state.
  if (!instanceStroke && !variants.transparent && variant != StyleVariant::PanelButton) {
    drawRaisedRelief(painter, rect, topLeft, topRight, bottomRight, bottomLeft, hover, press,
                     enabled);
  }
  if (variants.dashed && enabled) {
    drawDash(painter, rect, variants.border);
  }

  if (enabled && option->state & QStyle::State_HasFocus && keyboardFocusModality()) {
    drawFocusRing(painter, rect, colour(ColorRole::Accent), radius);
  }
}

void paintIcon(QPainter *painter, const QIcon &icon, const QRect &rect, const QColor &ink,
               QIcon::Mode mode) {
  if (icon.isNull() || rect.isEmpty()) {
    return;
  }
  const int extent = std::min(rect.height(), scalePx(DesignTokens::Button::IconSize));
  const QSize size(extent, extent);
  const qreal dpr = painter->device() ? painter->device()->devicePixelRatioF() : 1.0;
  const QPixmap source = icon.pixmap(size, dpr, mode);
  if (source.isNull()) {
    return;
  }
  // The button keeps its source artwork and the ink is applied here, so a
  // theme change, a variant change or a disabled state re-inks the glyph with
  // no setIcon() round-trip. Rendering a pixmap per paint pass is expensive,
  // so the result is cached by artwork and ink.
  const QString cacheKey = QStringLiteral("commonui-icon-%1-%2-%3")
                               .arg(source.cacheKey())
                               .arg(ink.rgba())
                               .arg(dpr);
  QPixmap rendered;
  if (!QPixmapCache::find(cacheKey, &rendered)) {
    rendered = recolorMonochromeIcon(source, ink);
    QPixmapCache::insert(cacheKey, rendered);
  }
  QRect target(QPoint(0, 0), rendered.deviceIndependentSize().toSize());
  target.moveCenter(rect.center());
  painter->drawPixmap(target.topLeft(), rendered);
}

/// The content a button paints into: the stylesheet's `padding: 4px 12px` on a
/// regular button and `1px 8px` on a dense one, with the caret's strip held
/// back on a button that opens a menu.
///
/// An icon-only button keeps the whole control: the text padding left a strip
/// narrower than the glyph, so the clip cut it in half (the tab bar's add
/// button and the path editor's Browse showed an empty box).
QRect buttonContents(const QStyleOption *option, const QWidget *widget, bool hasMenu,
                     bool iconOnly) {
  // Icon-only tool buttons need breathing room so the glyph does not sit on
  // the button edge and the pressed state has room to show a background
  // without clipping. Push buttons keep the original behaviour: the icon fills
  // the button.
  const bool isToolButton = qstyleoption_cast<const QStyleOptionToolButton *>(option) != nullptr;
  const int pad = buttonHorizontalPadding(widget, iconOnly, isToolButton);
  QRect content = option->rect.adjusted(pad, 0, -pad, 0);
  if (hasMenu) {
    content.adjust(0, 0, -scalePx(DesignTokens::Button::MenuIndicatorReserve), 0);
  }
  return content;
}

/// Draws a button's icon and label in `content`, centred as one group (or
/// left-aligned for a tool button that keeps its icon beside the text).
void drawButtonLabel(QPainter *painter, const QRect &content, const QFont &font,
                     const QColor &ink, const QString &text, const QIcon &icon,
                     Qt::Alignment alignment, QIcon::Mode iconMode,
                     const QSize &iconSize = QSize()) {
  if (content.isEmpty() || (text.isEmpty() && icon.isNull())) {
    return;
  }
  const QFontMetrics metrics(font);
  // The size the widget asked for, never larger than the row it sits in: a
  // forced 16px glyph in a 14px slot was clipped top and bottom.
  const int requested =
      iconSize.isValid() && !iconSize.isEmpty() ? std::min(iconSize.width(), iconSize.height())
                                                : scalePx(DesignTokens::Button::IconSize);
  const int extent = icon.isNull() ? 0 : std::min(requested, std::max(1, content.height()));
  // The stylesheet's icon-to-label gap was four pixels; six left short buttons
  // with the label running into the caret's strip.
  const int gap = (extent > 0 && !text.isEmpty()) ? scalePx(DesignTokens::Button::IconGap) : 0;
  const QString &label = text;
  const int textWidth = label.isEmpty() ? 0 : metrics.size(Qt::TextShowMnemonic, label).width();

  int left = content.left();
  if (alignment & Qt::AlignHCenter) {
    // A row that fits is centred as one group. A squeezed button is laid out
    // from its left padding instead: centring an oversized row would clip the
    // icon on its left half and lose the start of the label.
    const int group = extent + gap + textWidth;
    if (group <= content.width()) {
      left += (content.width() - group) / 2;
    }
  }
  painter->save();
  painter->setClipRect(content);
  if (extent > 0) {
    // A square, vertically centred slot: paintIcon centres the pixmap in the
    // rect it is given, so a full-height rect would work too, but the square
    // keeps the glyph's own box honest for the label offset below.
    const QRect iconRect(left, content.top() + (content.height() - extent) / 2, extent, extent);
    paintIcon(painter, icon, iconRect, ink, iconMode);
    left += extent + gap;
  }
  if (!label.isEmpty()) {
    painter->setPen(ink);
    painter->setFont(font);
    const int flags = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextShowMnemonic;
    // A label that fits is drawn whole; one that the layout squeezed is elided
    // at a glyph boundary instead of being cut through the middle of a word.
    const int available = std::max(0, content.right() - left + 1);
    QString visible = label;
    if (textWidth > available) {
      visible = metrics.elidedText(label, Qt::ElideRight, available, Qt::TextShowMnemonic);
    }
    painter->drawText(QRect(left, content.top(), available, content.height()), flags, visible);
  }
  painter->restore();
}

void drawIndicator(QPainter *painter, const QRectF &rect, bool checked, bool indeterminate,
                   bool hovered, qreal radius, const QWidget *widget) {
  QColor fill = colour(ThemeCore::ChoiceSurface);
  QColor border = colour(ThemeCore::ChoiceUncheckedBorder);
  if (hovered) {
    border = colour(ThemeCore::ChoiceCheckedBorder);
  }
  if (checked || indeterminate) {
    fill = colour(ThemeCore::ChoiceCheckedFill);
    border = colour(ThemeCore::ChoiceCheckedBorder);
  }
  roundedRect(painter, rect, fill, border, radius);
  if (indeterminate) {
    painter->save();
    painter->setPen(Qt::NoPen);
    painter->setBrush(colour(ColorRole::PrimaryText));
    const qreal dotRadius = std::max<qreal>(0.75, rect.width() / 14.0);
    const qreal dotOffset = rect.width() / 4.0;
    painter->drawEllipse(QPointF(rect.center().x() - dotOffset, rect.center().y()), dotRadius,
                         dotRadius);
    painter->drawEllipse(QPointF(rect.center().x(), rect.center().y()), dotRadius, dotRadius);
    painter->drawEllipse(QPointF(rect.center().x() + dotOffset, rect.center().y()), dotRadius,
                         dotRadius);
    painter->restore();
  } else if (checked) {
    // Check state is initialized during polish and toggled by the event filter.
    // The frame is read through checkProgress() because a checked state can also
    // arrive without a toggled signal (a QSignalBlocker around setChecked), and
    // that state must still paint its mark.
    const qreal progress = checkProgress(widget, true);
    drawCheckMark(painter, rect.adjusted(rect.width() * 0.16, rect.height() * 0.16,
                                         -rect.width() * 0.16, -rect.height() * 0.16),
                  colour(ColorRole::PrimaryText), progress);
  }
}

}

void ProxyStyle::drawPrimitive(PrimitiveElement element, const QStyleOption *option,
                               QPainter *painter, const QWidget *widget) const {
  if (!option || !painter) {
    return;
  }
  switch (element) {
  case PE_Widget: {
    if (!widget) {
      return;
    }
    const auto variant = variantOf(widget);
    if (qobject_cast<const QCalendarWidget *>(widget)) {
      drawPopoverPanel(painter, option->rect, colour(ColorRole::ArtworkBorder),
                       controlRadius(), scalePx(1));
    } else if (variant == StyleVariant::Divider) {
      painter->fillRect(option->rect, dividerColour());
    } else if (variant == StyleVariant::Card) {
      const bool highlighted = (option->state & State_Enabled)
          && (option->state & (State_MouseOver | State_HasFocus));
      roundedRect(painter, QRectF(option->rect),
                  colour(highlighted ? ColorRole::RaisedSurface : ColorRole::ElevatedSurface),
                  Qt::transparent, scalePx(currentThemeConfig().cornerRadiusPx + 1));
    } else if (variant == StyleVariant::Panel || instanceFill(widget).isValid()) {
      drawPanelBackground(painter, QRectF(option->rect), widget);
    }
    return;
  }
  case PE_PanelScrollAreaCorner:
    painter->fillRect(option->rect, colour(ColorRole::ScrollbarTrack));
    return;
  case PE_PanelLineEdit: {
    if (widget && (qobject_cast<const QComboBox *>(widget->parentWidget())
                   || qobject_cast<const QAbstractSpinBox *>(widget->parentWidget()))) {
      return;
    }
    drawEditorPanel(painter, option->rect, option, widget, radiusFor(widget));
    return;
  }
  case PE_FrameLineEdit:
    return;
  case PE_FrameGroupBox: {
    const auto *frame = qstyleoption_cast<const QStyleOptionFrame *>(option);
    if (frame && !(frame->features & QStyleOptionFrame::Flat)) {
      // Qt clips the frame around the title and optional checkbox.
      const int radius = controlRadius() + scalePx(2);
      roundedRectCorners(painter, frame->rect, Qt::transparent, colour(ColorRole::ArtworkBorder),
                         scalePx(2), radius, radius, radius, scalePx(1));
    } else {
      QProxyStyle::drawPrimitive(element, option, painter, widget);
    }
    return;
  }
  case PE_Frame: {
    if (qobject_cast<const QAbstractScrollArea *>(widget) || qobject_cast<const QTextEdit *>(widget)
        || qobject_cast<const QPlainTextEdit *>(widget)) {
      if (variantOf(widget) == StyleVariant::Flat) {
        return;
      }
      // Scroll areas, lists and text panes share the panel fill and inset shade.
      // The transparent viewport lets the panel show around its contents.
      const QRectF rect(widget ? widget->rect() : option->rect);
      if (isValidationError(widget)) {
        roundedRect(painter, rect.adjusted(0.5, 0.5, -0.5, -0.5),
                    tintedSurface(colour(ColorRole::Error), DesignTokens::Input::ErrorTintAmount),
                    Qt::transparent, scalePx(currentThemeConfig().cornerRadiusPx + 1));
        drawInsetShadow(painter, rect, scalePx(currentThemeConfig().cornerRadiusPx + 1));
      } else {
        drawPanelBackground(painter, rect, widget);
      }
      return;
    }
    // QFrame's platform style paints its default outline here. Panel fills and
    // scroll-area shades are handled above; every other frame stays transparent.
    return;
  }
  case PE_FrameFocusRect:
    return;
  case PE_PanelTipLabel: {
    // A popover surface like the menus, with a visible hairline: a tooltip that
    // only carried the window colour as its edge read as a plain dark box
    // against the window behind it.
    const QRectF rect(option->rect);
    roundedRect(painter, rect.adjusted(0, 0, -0.5, -0.5), colour(ColorRole::Surface),
                Qt::transparent, smallRadius());
    drawInsetShadow(painter, rect, smallRadius());
    roundedRect(painter, rect.adjusted(0.5, 0.5, -0.5, -0.5), Qt::transparent,
                colour(ColorRole::ArtworkBorder), smallRadius());
    return;
  }
  case PE_PanelMenu: {
    if (widget && isComboPopupFrame(widget->window())) {
      drawComboPopupPanel(painter, QRectF(option->rect));
      return;
    }
    const qreal radius = scalePx(4);
    roundedRect(painter, QRectF(option->rect), colour(ColorRole::Surface), Qt::transparent, radius);
    drawInsetShadow(painter, QRectF(option->rect), radius);
    roundedRect(painter, QRectF(option->rect), Qt::transparent,
                colour(ColorRole::ArtworkBorder), radius, scalePx(1));
    return;
  }
  case PE_PanelItemViewItem: {
    const auto *item = qstyleoption_cast<const QStyleOptionViewItem *>(option);
    if (!item) {
      return;
    }
    const bool selected = item->state & QStyle::State_Selected;
    const bool hovered = item->state & QStyle::State_MouseOver;
    const bool comboPopup = widget && isComboPopupFrame(widget->window());
    // A row's colour is data when the model marks the whole row (an added or
    // deleted file, a failed operation). The style paints the cell, so the
    // brush has to reach this point: honouring it is what lets an app colour a
    // row with setBackground() at all. It is one band across the row rather
    // than a rounded chip per cell, the way the alternate-row fill is, so the
    // cell edges do not cut it into segments.
    const bool rowBand = !selected && !hovered && !comboPopup
        && item->backgroundBrush.style() != Qt::NoBrush
        && item->backgroundBrush.color().alpha() > 0;
    if (rowBand) {
      painter->fillRect(item->rect, item->backgroundBrush);
    }

    QColor fill;
    if (selected) {
      fill = (item->state & QStyle::State_Active) ? colour(ThemeCore::ListRowSelected)
                                                  : colour(ColorRole::InactiveSelection);
    } else if (hovered) {
      // Use the neutral row-hover contract color directly so hover lifts by
      // tone instead of competing with selection in a second hue.
      const QColor hoverContract = colour(ThemeCore::TableRowHover);
      fill = hoverContract.alpha() < 255 ? rowHoverColor() : hoverContract;
    } else if (comboPopup) {
      fill = colour(ColorRole::ComboPopupBackground);
    } else {
      fill = Qt::transparent;
    }
    if (fill.alpha() > 0) {
      // A combo popup row is the popup surface itself, edge to edge: an inset
      // fill left the dark viewport showing through as an outline around every
      // row. Other views keep the inset that separates touching rows.
      const QRectF rowRect = comboPopup ? QRectF(item->rect)
                                        : QRectF(item->rect).adjusted(1, 1, -1, -1);
      roundedRect(painter, rowRect, fill, Qt::transparent, scalePx(3));
    }
    return;
  }
  case PE_IndicatorBranch: {
    // The tree's skeleton: solid hairlines in a readable grey, and a chevron
    // that turns as the row opens instead of the base style's dashed lines and
    // plus/minus boxes (which vanished into the panel fill). The lines stop
    // short of the expander so the glyph never sits on top of them.
    const QRect r = option->rect;
    const QColor lineColour = branchLineColour();
    const int centreX = r.center().x();
    const int centreY = r.center().y();
    const bool hasChildren = option->state & QStyle::State_Children;
    const bool sibling = option->state & QStyle::State_Sibling;
    const bool item = option->state & QStyle::State_Item;
    // Centred on the same pixel the lines meet at: QRectF(r) would sit half a
    // pixel down and right of QRect::center(), so the glyph drifted off its
    // junction.
    const qreal inset = scalePx(4);
    const qreal chevronWidth = std::max<qreal>(0.0, r.width() - 2 * inset);
    const qreal chevronHeight = std::max<qreal>(0.0, r.height() - 2 * inset);
    const QRectF chevron(centreX - chevronWidth / 2.0, centreY - chevronHeight / 2.0,
                         chevronWidth, chevronHeight);
    // The glyph reaches about 0.95 of its half-extent from the centre; a
    // couple of pixels more keeps the antialiased stroke clear of the lines.
    const int clearance = hasChildren
        ? qRound(std::min(chevron.width(), chevron.height()) * 0.5) + scalePx(2)
        : 0;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->setPen(QPen(lineColour, 1.0, Qt::SolidLine));
    if (sibling) {
      painter->drawLine(centreX, r.top(), centreX,
                        hasChildren ? centreY - clearance : r.bottom() + 1);
      if (hasChildren) {
        painter->drawLine(centreX, centreY + clearance, centreX, r.bottom() + 1);
      }
    } else {
      painter->drawLine(centreX, r.top(), centreX,
                        hasChildren ? centreY - clearance : centreY);
    }
    if (item) {
      painter->drawLine(hasChildren ? centreX + clearance : centreX, centreY, r.right() + 1,
                        centreY);
    }
    painter->restore();

    if (hasChildren) {
      const bool expanded = option->state & QStyle::State_Open;
      const qreal degrees = branchChevronAngle(widget, r.top(), expanded);
      drawRotatedChevron(painter, chevron,
                         (option->state & QStyle::State_Enabled)
                             ? colour(ColorRole::SecondaryText)
                             : colour(ColorRole::DimText),
                         degrees);
    }
    return;
  }
  case PE_IndicatorCheckBox: {
    const qreal radius = std::max(2, scalePx(ThemeCore::ContractChoiceCheckboxRadiusPx));
    const bool hovered = option->state & QStyle::State_MouseOver;
    drawIndicator(painter, QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5),
                  option->state & QStyle::State_On,
                  option->state & QStyle::State_NoChange, hovered, radius, widget);
    return;
  }
  case PE_IndicatorRadioButton: {
    const QRectF rect = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
    QColor fill = colour(ColorRole::Surface);
    QColor border = (option->state & QStyle::State_MouseOver) ? colour(ColorRole::Accent)
                                                              : colour(ColorRole::Border);
    if (option->state & QStyle::State_On) {
      fill = colour(ColorRole::Selection);
      border = colour(ColorRole::Accent);
    }
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(QPen(border, 1.0));
    painter->setBrush(fill);
    painter->drawEllipse(rect);
    if (option->state & QStyle::State_On) {
      painter->setPen(Qt::NoPen);
      painter->setBrush(colour(ColorRole::PrimaryText));
      const qreal diameter = rect.width() * 0.42;
      painter->drawEllipse(rect.center(), diameter / 2.0, diameter / 2.0);
    }
    painter->restore();
    return;
  }
  case PE_IndicatorHeaderArrow: {
    const auto *header = qstyleoption_cast<const QStyleOptionHeader *>(option);
    if (!header) {
      return;
    }
    const bool up = header->sortIndicator == QStyleOptionHeader::SortUp;
    QRect rect = header->rect;
    const bool iconOnly = !header->icon.isNull() && header->text.isEmpty();
    rect.setLeft(rect.right() - scalePx(iconOnly ? 10 : 18));
    drawChevron(painter, rect, colour(ColorRole::PrimaryText), up);
    return;
  }
  case PE_FrameTabBarBase:
  case PE_FrameTabWidget:
    return;
  default:
    QProxyStyle::drawPrimitive(element, option, painter, widget);
  }
}

void ProxyStyle::drawControl(ControlElement element, const QStyleOption *option,
                             QPainter *painter, const QWidget *widget) const {
  if (!option || !painter) {
    return;
  }
  switch (element) {
  case CE_ItemViewItem: {
    const auto *item = qstyleoption_cast<const QStyleOptionViewItem *>(option);
    if (const auto *calendar = calendarForDayView(widget); calendar && item) {
      drawCalendarCell(painter, *item, *calendar, widget);
    } else {
      QProxyStyle::drawControl(element, option, painter, widget);
    }
    return;
  }
  case CE_ShapedFrame: {
    if (isItemViewPopup(widget)) {
      drawPopoverPanel(painter, widget->rect(), colour(ColorRole::Border),
                       scalePx(DesignTokens::Popover::Radius), kItemViewPopupBorderWidth);
      return;
    }
    // QAbstractScrollArea owns its frame, so draw its surface and inset shade
    // here instead of letting the platform style add a dark outline. A flat
    // scroll area is a scrollbar-only child of a bigger surface (the text in a
    // popover): it must not paint a panel of its own over that surface.
    if (qobject_cast<const QAbstractScrollArea *>(widget)) {
      if (variantOf(widget) == StyleVariant::Flat) {
        return;
      }
      drawPanelBackground(painter, widget ? QRectF(widget->rect()) : QRectF(option->rect), widget);
      return;
    }
    // A frame or label that carries its own colours (a tag chip, a toast, a
    // score disc) is painted as a panel in them. Labels draw their frame before
    // their text, so the fill really sits behind the label's own ink.
    if (widget && instanceFill(widget).isValid()) {
      const QRectF frame(option->rect);
      drawPanelBackground(painter, frame, widget);
      return;
    }
    if (variantOf(widget) == StyleVariant::Panel) {
      // PE_Widget already painted this panel and its inset shade.
      return;
    }
    // The combo box popup is a raised styled panel, with the same hairline as
    // the hover popover. The popup window stays translucent so the corners
    // outside the arc are not a square of window background.
    if (isComboPopupFrame(widget)) {
      drawComboPopupPanel(painter, QRectF(option->rect));
      return;
    }
    // Other shaped frames are transparent; the platform default is a black
    // outline that fights the shared borderless panels.
    return;
  }
  case CE_PushButtonBevel:
    drawButtonPanel(painter, QRectF(option->rect), option, widget);
    return;
  case CE_PushButton: {
    // QPushButton paints the whole control through this one element, so the
    // panel and the label both belong here: drawing only the panel left every
    // button in the suite blank.
    drawButtonPanel(painter, QRectF(option->rect), option, widget);
    if (const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option)) {
      QStyleOptionButton label = *button;
      label.rect = buttonContents(button, widget,
                                  button->features & QStyleOptionButton::HasMenu,
                                  button->text.isEmpty() && !button->icon.isNull());
      drawControl(CE_PushButtonLabel, &label, painter, widget);
    }
    return;
  }
  case CE_PushButtonLabel: {
    const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option);
    if (!button) {
      return;
    }
    const bool enabled = option->state & QStyle::State_Enabled;
    const QColor ink = buttonInk(widget, enabled, option->state & QStyle::State_Sunken);
    drawButtonLabel(painter, option->rect, fontFor(option, widget), ink, button->text,
                    button->icon, buttonLabelAlignment(widget),
                    enabled ? QIcon::Normal : QIcon::Disabled, button->iconSize);
    return;
  }
  case CE_ToolButtonLabel: {
    const auto *button = qstyleoption_cast<const QStyleOptionToolButton *>(option);
    if (!button) {
      return;
    }
    const bool enabled = option->state & QStyle::State_Enabled;
    if (widget && isCalendarNavigationBar(widget->parentWidget())) {
      const bool previous = widget->objectName() == QLatin1String("qt_calendar_prevmonth");
      if (previous || widget->objectName() == QLatin1String("qt_calendar_nextmonth")) {
        const bool left = previous == (button->direction == Qt::LeftToRight);
        const int extent = scalePx(10);
        QRectF glyph(0, 0, extent, extent);
        glyph.moveCenter(QRectF(button->rect).center());
        drawRotatedChevron(painter, glyph,
                           colour(enabled ? ColorRole::AccentText : ColorRole::DimText),
                           left ? 180 : 0);
        return;
      }
    }
    if (button->features & QStyleOptionToolButton::Arrow) {
      QProxyStyle::drawControl(element, option, painter, widget);
      return;
    }
    const QColor ink = buttonInk(widget, enabled, option->state & QStyle::State_Sunken);
    const bool hasMenu = button->features & QStyleOptionToolButton::MenuButtonPopup
        || button->features & QStyleOptionToolButton::HasMenu;
    const bool iconOnly = button->toolButtonStyle == Qt::ToolButtonIconOnly
        || (button->text.isEmpty() && !button->icon.isNull());
    QRect content = buttonContents(option, widget, hasMenu, iconOnly);
    const QIcon::Mode mode = enabled ? QIcon::Normal : QIcon::Disabled;
    if (button->toolButtonStyle == Qt::ToolButtonTextOnly) {
      drawButtonLabel(painter, content, fontFor(option, widget), ink, button->text, QIcon(),
                      Qt::AlignCenter, mode, button->iconSize);
    } else if (button->toolButtonStyle == Qt::ToolButtonIconOnly) {
      drawButtonLabel(painter, content, fontFor(option, widget), ink, QString(), button->icon,
                      Qt::AlignCenter, mode, button->iconSize);
    } else if (button->toolButtonStyle == Qt::ToolButtonTextBesideIcon) {
      drawButtonLabel(painter, content, fontFor(option, widget), ink, button->text,
                      button->icon, Qt::AlignLeft, mode, button->iconSize);
    } else {
      drawButtonLabel(painter, content, fontFor(option, widget), ink, button->text,
                      button->icon, Qt::AlignCenter, mode, button->iconSize);
    }
    if (hasMenu) {
      const QRect arrow(option->rect.right() - scalePx(12) + 1, option->rect.top(),
                        scalePx(10), option->rect.height());
      drawChevron(painter, arrow, colour(enabled ? ColorRole::AccentText : ColorRole::DimText),
                  false);
    }
    return;
  }
  case CE_CheckBox:
  case CE_RadioButton: {
    // QCheckBox/QRadioButton paint the whole control through this element, so
    // both the indicator (at its own box, not the widget's) and the label
    // belong here: drawing the indicator over the full rect left every box a
    // huge square with no text beside it.
    const bool isRadio = element == CE_RadioButton;
    const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option);
    if (!button) {
      return;
    }
    QStyleOptionButton indicator = *button;
    indicator.rect =
        subElementRect(isRadio ? SE_RadioButtonIndicator : SE_CheckBoxIndicator, option, widget);
    drawPrimitive(isRadio ? PE_IndicatorRadioButton : PE_IndicatorCheckBox, &indicator, painter,
                  widget);
    drawControl(isRadio ? CE_RadioButtonLabel : CE_CheckBoxLabel, option, painter, widget);
    return;
  }
  case CE_CheckBoxLabel:
  case CE_RadioButtonLabel: {
    const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option);
    if (!button || button->text.isEmpty()) {
      return;
    }
    const QRect indicator =
        subElementRect(element == CE_CheckBoxLabel ? SE_CheckBoxIndicator : SE_RadioButtonIndicator,
                       option, widget);
    const int labelSpacing = scalePx(element == CE_CheckBoxLabel
                                         ? ThemeCore::ContractChoiceCheckboxLabelSpacingPx
                                         : ThemeCore::ContractChoiceRadioLabelSpacingPx);
    QRect textRect = option->rect;
    textRect.setLeft(indicator.right() + 1 + labelSpacing);
    const bool enabled = option->state & QStyle::State_Enabled;
    // Check boxes use a 6px gap; radio buttons keep 8px. Both sit one step
    // below the UI text.
    QFont font = fontFor(option, widget);
    font.setPixelSize(std::max(9, themeFontPixelSize() - scalePx(1)));
    const QFontMetrics metrics(font);
    painter->save();
    painter->setPen(enabled ? colour(ColorRole::PrimaryText) : colour(ColorRole::DimText));
    painter->setFont(font);
    painter->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextShowMnemonic,
                      metrics.elidedText(button->text, Qt::ElideRight, textRect.width()));
    painter->restore();
    return;
  }
  case CE_ComboBoxLabel: {
    const auto *combo = qstyleoption_cast<const QStyleOptionComboBox *>(option);
    if (!combo) {
      return;
    }
    const QRect field = subControlRect(CC_ComboBox, combo, SC_ComboBoxEditField, widget);
    if (combo->editable) {
      return;
    }
    painter->save();
    painter->setPen((combo->state & QStyle::State_Enabled) ? colour(ColorRole::PrimaryText)
                                                          : colour(ColorRole::DimText));
    painter->setFont(fontFor(option, widget));
    int left = field.left();
    if (!combo->currentIcon.isNull()) {
      const int extent = scalePx(DesignTokens::Button::IconSize);
      paintIcon(painter, combo->currentIcon, QRect(left, field.top(), extent, field.height()),
                colour(ColorRole::PrimaryText), QIcon::Normal);
      left += extent + scalePx(6);
    }
    painter->drawText(QRect(left, field.top(), field.right() - left + 1, field.height()),
                      Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, combo->currentText);
    painter->restore();
    return;
  }
  case CE_HeaderSection: {
    const auto *header = qstyleoption_cast<const QStyleOptionHeader *>(option);
    if (!header) {
      return;
    }
    painter->save();
    painter->fillRect(option->rect, colour(ColorRole::ElevatedSurface));
    if (header->orientation == Qt::Horizontal) {
      const qreal depth = std::min<qreal>(scalePx(2), option->rect.height() / 2.0);
      QColor light(Qt::white);
      light.setAlphaF(0.16);
      QColor clear = light;
      clear.setAlpha(0);
      QLinearGradient highlight(0, option->rect.top(), 0, option->rect.top() + depth);
      highlight.setColorAt(0, light);
      highlight.setColorAt(1, clear);
      painter->fillRect(QRectF(option->rect.left(), option->rect.top(), option->rect.width(), depth),
                        highlight);
    }
    if (header->position == QStyleOptionHeader::Beginning
        || header->position == QStyleOptionHeader::Middle) {
      const bool rtl = option->direction == Qt::RightToLeft;
      const int x = rtl ? option->rect.left() : option->rect.right();
      painter->fillRect(QRect(x, option->rect.top(), scalePx(1), option->rect.height()),
                        colour(ColorRole::ArtworkBorder));
    }
    painter->restore();
    return;
  }
  case CE_HeaderLabel: {
    const auto *header = qstyleoption_cast<const QStyleOptionHeader *>(option);
    if (!header) {
      return;
    }
    painter->save();
    if (!header->icon.isNull() && header->text.isEmpty()) {
      const int availableWidth = option->rect.width();
      const int iconSide = std::min(scalePx(DesignTokens::Button::IconSize),
                                    std::max(0, availableWidth - scalePx(2)));
      if (iconSide > 0) {
        const int left = option->rect.left() + (availableWidth - iconSide) / 2;
        const QRect iconRect(left, option->rect.center().y() - iconSide / 2, iconSide,
                             iconSide);
        const QIcon::Mode mode = (header->state & QStyle::State_Enabled) ? QIcon::Normal
                                                                         : QIcon::Disabled;
        paintIcon(painter, header->icon, iconRect, colour(ColorRole::PrimaryText), mode);
      }
    } else {
      // Qt reserves the sort arrow before supplying the label rectangle. The
      // extra inset aligns its text with the table rows (see CT_HeaderSection).
      const int inset = pixelMetric(PM_HeaderMargin, option, widget);
      QRect rect = option->rect.adjusted(inset, 0, -inset, 0);
      if (!header->icon.isNull()) {
        const int extent = scalePx(DesignTokens::Button::IconSize);
        const QRect iconRect(rect.left(), rect.center().y() - extent / 2, extent, extent);
        const QIcon::Mode mode = (header->state & QStyle::State_Enabled) ? QIcon::Normal
                                                                         : QIcon::Disabled;
        paintIcon(painter, header->icon, iconRect, colour(ColorRole::PrimaryText), mode);
        rect.setLeft(rect.left() + extent + inset);
      }
      if (!header->text.isEmpty()) {
        painter->setPen(colour(ColorRole::PrimaryText));
        painter->setFont(fontFor(option, widget));
        painter->drawText(rect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                          header->text);
      }
    }
    painter->restore();
    return;
  }
  case CE_TabBarTabShape: {
    const auto *tab = qstyleoption_cast<const QStyleOptionTab *>(option);
    if (!tab) {
      return;
    }
    if (variantOf(widget) == StyleVariant::Pane) {
      drawPaneTabShape(painter, tab);
      return;
    }
    const bool selected = tab->state & QStyle::State_Selected;
    const bool hovered = tab->state & QStyle::State_MouseOver;
    QColor fill = Qt::transparent;
    if (selected) {
      fill = colour(ColorRole::FocusedSurface);
    } else if (hovered) {
      fill = colour(ColorRole::ElevatedSurface);
    }
    const qreal radius = scalePx(currentThemeConfig().cornerRadiusPx);
    roundedRect(painter, QRectF(option->rect).adjusted(1, 1, -1, selected ? 0 : -2), fill,
                Qt::transparent, radius);
    if (selected) {
      QRect underline = option->rect;
      underline.setTop(underline.bottom() - scalePx(1));
      underline.adjust(scalePx(4), 0, -scalePx(4), 0);
      painter->fillRect(underline, colour(ColorRole::Border));
    }
    return;
  }
  case CE_TabBarTabLabel: {
    const auto *tab = qstyleoption_cast<const QStyleOptionTab *>(option);
    if (!tab) {
      return;
    }
    if (variantOf(widget) == StyleVariant::Pane) {
      // The sheet's tab label: one step down from the body size, bold, muted
      // until it is hovered and accent while selected. Centred in the tab, less
      // the gap its right-hand neighbour starts after, and elided rather than
      // spilling into that neighbour.
      const bool selected = tab->state & QStyle::State_Selected;
      const bool hovered = tab->state & QStyle::State_MouseOver;
      const QRect rect = tab->rect.adjusted(0, 0, -tabBarGap(), 0);
      painter->save();
      painter->setPen(selected ? colour(ColorRole::Accent)
                               : (hovered ? colour(ColorRole::PrimaryText)
                                         : mixColor(colour(ColorRole::SecondaryText),
                                                    colour(ColorRole::DimText), 0.35)));
      painter->setFont(fontFor(option, widget));
      const QFontMetrics metrics(painter->font());
      painter->drawText(rect, Qt::AlignCenter | Qt::TextShowMnemonic,
                        metrics.elidedText(tab->text, Qt::ElideRight, rect.width()));
      painter->restore();
      return;
    }
    painter->save();
    painter->setPen((tab->state & QStyle::State_Selected) ? colour(ColorRole::PrimaryText)
                                                         : mixColor(colour(ColorRole::SecondaryText),
                                                                    colour(ColorRole::DimText),
                                                                    0.35));
    painter->setFont(fontFor(option, widget));
    QRect rect = tab->rect;
    if (!tab->icon.isNull()) {
      const int extent = scalePx(DesignTokens::Button::IconSize);
      paintIcon(painter, tab->icon,
                QRect(rect.left() + scalePx(8), rect.top(), extent, rect.height()),
                colour(ColorRole::PrimaryText), QIcon::Normal);
      rect.setLeft(rect.left() + extent + scalePx(10));
    }
    painter->drawText(rect, Qt::AlignCenter | Qt::TextShowMnemonic, tab->text);
    painter->restore();
    return;
  }
  case CE_MenuScroller: {
    const QRect arrow(QPoint(0, 0), QSize(scalePx(12), scalePx(12)));
    drawChevron(painter, arrow.translated(option->rect.center() - arrow.center()),
                colour(ColorRole::PrimaryText), !(option->state & QStyle::State_DownArrow));
    return;
  }
  case CE_MenuItem: {
    const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
    if (!item) {
      return;
    }
    const MenuItemColumns columns(*item);
    if (item->menuItemType == QStyleOptionMenuItem::Separator) {
      painter->fillRect(QRect(item->rect.left() + columns.padding, item->rect.center().y(),
                              std::max(0, item->rect.width() - 2 * columns.padding), 1),
                        colour(ColorRole::Border));
      return;
    }
    const bool enabled = item->state & QStyle::State_Enabled;
    const bool selected = item->state & QStyle::State_Selected;
    if (selected) {
      roundedRect(painter, QRectF(item->rect), colour(ColorRole::Selection), Qt::transparent,
                  scalePx(3));
    }
    const QColor ink = enabled ? colour(ColorRole::PrimaryText) : colour(ColorRole::DimText);
    const auto visual = [item](const QRect &rect) {
      return QStyle::visualRect(item->direction, item->rect, rect);
    };
    painter->save();
    painter->setClipRect(item->rect, Qt::IntersectClip);
    painter->setFont(item->font);
    QRect content = item->rect.adjusted(columns.padding, 0, -columns.padding, 0);
    const int extent = columns.iconExtent;
    const int glyphTop = content.top() + (content.height() - extent) / 2;
    if (item->checked) {
      const QRect mark(content.left(), glyphTop, extent, extent);
      drawCheckMark(painter, visual(mark), enabled ? colour(ColorRole::SuccessText) : ink, 1.0);
    }
    content.setLeft(content.left() + columns.check);
    if (!item->icon.isNull()) {
      const QRect icon(content.left(), glyphTop, extent, extent);
      paintIcon(painter, item->icon, visual(icon), ink, enabled ? QIcon::Normal : QIcon::Disabled);
    }
    content.setLeft(content.left() + columns.icon);
    if (columns.arrow > 0) {
      const QRect arrow(content.right() - extent + 1, glyphTop, extent, extent);
      drawRotatedChevron(painter, visual(arrow), ink,
                         item->direction == Qt::RightToLeft ? 180.0 : 0.0);
      content.adjust(0, 0, -columns.arrow, 0);
    }

    const qsizetype tab = item->text.indexOf(QLatin1Char('\t'));
    if (tab >= 0) {
      const QString shortcut = item->text.mid(tab + 1);
      // The key gesture reads as a hint about the label, not as part of it, so
      // it is set in italics; that also keeps it distinct from a label that
      // happens to end in a similar string.
      QFont shortcutFont = item->font;
      shortcutFont.setItalic(true);
      const QFontMetrics shortcutMetrics(shortcutFont);
      const int shortcutAdvance = shortcutMetrics.horizontalAdvance(shortcut);
      const int shortcutWidth = std::clamp(
          std::max(item->reservedShortcutWidth, shortcutAdvance),
          0, std::max(0, content.width()));
      const QRect shortcutRect(content.right() - shortcutWidth + 1, content.top(),
                               shortcutWidth, content.height());
      painter->save();
      painter->setFont(shortcutFont);
      painter->setPen(enabled ? colour(ColorRole::SecondaryText) : colour(ColorRole::DimText));
      painter->drawText(visual(shortcutRect), (item->direction == Qt::RightToLeft ? Qt::AlignLeft : Qt::AlignRight)
                             | Qt::AlignAbsolute | Qt::AlignVCenter,
                        shortcutWidth >= shortcutAdvance ? shortcut
                            : shortcutMetrics.elidedText(shortcut, Qt::ElideRight, shortcutWidth));
      painter->restore();
      content.adjust(0, 0, -shortcutWidth - columns.shortcutGap, 0);
    }
    const QString label = tab < 0 ? item->text : item->text.left(tab);
    if (!content.isEmpty()) {
      painter->setPen(ink);
      const int labelWidth = item->fontMetrics.size(Qt::TextShowMnemonic, label).width();
      painter->drawText(visual(content),
                        (item->direction == Qt::RightToLeft ? Qt::AlignRight : Qt::AlignLeft)
                            | Qt::AlignAbsolute | Qt::AlignVCenter | Qt::TextSingleLine | Qt::TextShowMnemonic,
                        content.width() >= labelWidth ? label
                            : item->fontMetrics.elidedText(label, Qt::ElideRight, content.width(),
                                                           Qt::TextShowMnemonic));
    }
    painter->restore();
    return;
  }
  case CE_MenuBarEmptyArea:
    return;
  case CE_MenuBarItem: {
    const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
    if (!item) {
      return;
    }
    const bool enabled = item->state & QStyle::State_Enabled;
    const bool open = item->state & QStyle::State_Sunken;
    if (enabled && (open || (item->state & QStyle::State_Selected))) {
      roundedRect(painter, QRectF(item->rect).adjusted(scalePx(2), scalePx(2), -scalePx(2),
                                                       -scalePx(2)),
                  open ? colour(ColorRole::Selection) : rowHoverColor(), Qt::transparent,
                  smallRadius());
    }
    painter->save();
    painter->setPen(colour(enabled ? ColorRole::PrimaryText : ColorRole::DimText));
    painter->setFont(fontFor(option, widget));
    painter->drawText(item->rect, Qt::AlignCenter | Qt::TextShowMnemonic, item->text);
    painter->restore();
    return;
  }
  case CE_ScrollBarSlider: {
    const auto *slider = qstyleoption_cast<const QStyleOptionSlider *>(option);
    if (!slider) {
      return;
    }
    // The handle is the stylesheet's: `background: @border; margin: 1px;
    // border-radius: @radius-xs;` and a lighter accent under the pointer. The
    // pill-inside-a-pill this replaced read as a floating dot on a broken rail.
    const bool hovered =
        slider->state & QStyle::State_MouseOver || slider->state & QStyle::State_Sunken;
    const QColor fill = hovered ? colour(ColorRole::AccentHover) : colour(ColorRole::Border);
    const int inset = DesignTokens::Scrollbar::HandleInset;
    const QRectF rect = QRectF(slider->rect).adjusted(inset, inset, -inset, -inset);
    const qreal radius = std::min<qreal>(scalePx(std::max(0, currentThemeConfig().cornerRadiusPx - 2)),
                                         std::min(rect.width(), rect.height()) / 2.0);
    roundedRect(painter, rect, fill, Qt::transparent, radius);
    return;
  }
  case CE_ScrollBarAddLine:
  case CE_ScrollBarSubLine:
  case CE_ScrollBarAddPage:
  case CE_ScrollBarSubPage:
    return;
  case CE_Splitter: {
    const Qt::Orientation orientation =
        option->state & QStyle::State_Horizontal ? Qt::Horizontal : Qt::Vertical;
    paintSplitterGrip(*painter, option->rect, orientation);
    return;
  }
  default:
    QProxyStyle::drawControl(element, option, painter, widget);
  }
}

void ProxyStyle::drawComplexControl(ComplexControl control, const QStyleOptionComplex *option,
                                    QPainter *painter, const QWidget *widget) const {
  if (!option || !painter) {
    return;
  }
  switch (control) {
  case CC_ComboBox: {
    const auto *combo = qstyleoption_cast<const QStyleOptionComboBox *>(option);
    if (!combo) {
      return;
    }
    const bool datePopupOpen = qobject_cast<const QDateTimeEdit *>(widget)
        && (option->state & QStyle::State_Sunken);
    drawEditorPanel(painter, QRectF(option->rect), option, widget, radiusFor(widget),
                    datePopupOpen || comboPopupOpen(widget));
    const QRect arrow = subControlRect(CC_ComboBox, combo, SC_ComboBoxArrow, widget);
    drawChevron(painter, arrow.adjusted(scalePx(6), scalePx(4), -scalePx(6), -scalePx(4)),
                (option->state & QStyle::State_Enabled) ? colour(ColorRole::AccentText)
                                                        : colour(ColorRole::DimText),
                false);
    return;
  }
  case CC_SpinBox: {
    const auto *spin = qstyleoption_cast<const QStyleOptionSpinBox *>(option);
    if (!spin) {
      return;
    }
    drawEditorPanel(painter, QRectF(option->rect), option, widget, radiusFor(widget));
    const QColor ink = (option->state & QStyle::State_Enabled) ? colour(ColorRole::Accent)
                                                                : colour(ColorRole::DimText);
    const QRect up = subControlRect(CC_SpinBox, spin, SC_SpinBoxUp, widget);
    const QRect down = subControlRect(CC_SpinBox, spin, SC_SpinBoxDown, widget);
    const bool upEnabled = spin->stepEnabled & QAbstractSpinBox::StepUpEnabled;
    const bool downEnabled = spin->stepEnabled & QAbstractSpinBox::StepDownEnabled;
    drawChevron(painter, up.adjusted(scalePx(5), scalePx(4), -scalePx(5), -scalePx(2)),
                upEnabled ? ink : colour(ColorRole::DimText), true);
    drawChevron(painter, down.adjusted(scalePx(5), scalePx(2), -scalePx(5), -scalePx(4)),
                downEnabled ? ink : colour(ColorRole::DimText), false);
    return;
  }
  case CC_Slider: {
    const auto *slider = qstyleoption_cast<const QStyleOptionSlider *>(option);
    if (!slider) {
      return;
    }
    const bool enabled = option->state & QStyle::State_Enabled;
    const bool horizontal = slider->orientation == Qt::Horizontal;
    const QRectF handle = subControlRect(CC_Slider, slider, SC_SliderHandle, widget);
    const QRectF groove = subControlRect(CC_Slider, slider, SC_SliderGroove, widget);
    const qreal knobRadius = handle.width() / 2.0;
    const qreal hovered = enabled ? frameValue(widget, Frame::Hover, 0.0) : 0.0;
    const QPointF centre = handle.center();

    // Only the painted rail stops at the end positions of the handle's centre.
    const QRectF track = horizontal ? groove.adjusted(knobRadius, 0, -knobRadius, 0)
                                    : groove.adjusted(0, knobRadius, 0, -knobRadius);
    const qreal railRadius = (horizontal ? track.height() : track.width()) / 2.0;
    const QColor railColour = colour(ThemeCore::SliderRail);
    const QColor fillColour = enabled ? colour(ThemeCore::SliderFill) : colour(ThemeCore::SliderDisabled);
    roundedRect(painter, track, railColour, Qt::transparent, railRadius);
    QRectF filled = track;
    if (horizontal) {
      if (slider->upsideDown) {
        filled.setLeft(centre.x());
      } else {
        filled.setRight(centre.x());
      }
    } else if (slider->upsideDown) {
      filled.setTop(centre.y());
    } else {
      filled.setBottom(centre.y());
    }
    roundedRect(painter, filled, fillColour, Qt::transparent, railRadius);

    const qreal radius = knobRadius + hovered * scalePx(1);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(QPen(colour(ThemeCore::SliderHandleBorder), DesignTokens::Slider::HandleBorderWidth));
    painter->setBrush(fillColour);
    painter->drawEllipse(centre, radius, radius);
    painter->restore();
    return;
  }
  case CC_ScrollBar: {
    const auto *slider = qstyleoption_cast<const QStyleOptionSlider *>(option);
    if (!slider) {
      return;
    }
    // The rail is the edge of the panel it sits in, not a pill of its own: it
    // fills the whole strip and borrows that panel's outline, so a rounded pane
    // stays rounded and a splitter pane stays square. Only the handle is a
    // rounded shape.
    const QWidget *host = widget ? widget->parentWidget() : nullptr;
    const bool hostPaintsPanel =
        host && qobject_cast<const QAbstractScrollArea *>(host) &&
        variantOf(host) != StyleVariant::Flat;
    painter->save();
    if (hostPaintsPanel) {
      const QRectF hostRect(QPointF(widget->mapFrom(host, QPoint(0, 0))), QSizeF(host->size()));
      const bool squareHost = qobject_cast<const QHeaderView *>(host) ||
                              qobject_cast<const QTableView *>(host);
      const qreal radius = squareHost
                               ? 0.0
                               : instanceRadius(host,
                                                scalePx(currentThemeConfig().cornerRadiusPx + 1),
                                                hostRect);
      painter->setClipPath(panelCorners(host, radius).path(hostRect), Qt::IntersectClip);
    }
    painter->fillRect(option->rect, colour(ColorRole::ScrollbarTrack));
    painter->restore();
    const QRect sliderRect = subControlRect(CC_ScrollBar, slider, SC_ScrollBarSlider, widget);
    if (sliderRect.isEmpty()) {
      return;
    }
    QStyleOptionSlider piece = *slider;
    piece.rect = sliderRect;
    drawControl(CE_ScrollBarSlider, &piece, painter, widget);
    return;
  }
  case CC_ToolButton: {
    const auto *button = qstyleoption_cast<const QStyleOptionToolButton *>(option);
    if (!button) {
      return;
    }
    drawButtonPanel(painter, QRectF(option->rect), option, widget);
    drawControl(CE_ToolButtonLabel, button, painter, widget);
    return;
  }
  default:
    QProxyStyle::drawComplexControl(control, option, painter, widget);
  }
}

}
