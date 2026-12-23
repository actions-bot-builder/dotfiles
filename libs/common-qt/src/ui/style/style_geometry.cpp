// Size hints and element geometry for the shared Qt style.
#include "common-qt/proxy_style.h"

#include "common-qt/design_tokens.h"
#include "common-qt/splitter.h"
#include "common-qt/theme.h"
#include "style_private.h"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QCalendarWidget>
#include <QComboBox>
#include <QFontMetrics>
#include <QLineEdit>
#include <QMenu>
#include <QListView>
#include <QScrollBar>
#include <QStyleOption>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QStyleOptionHeader>
#include <QStyleOptionMenuItem>
#include <QStyleOptionSlider>
#include <QStyleOptionSpinBox>
#include <QStyleOptionTab>
#include <QTableView>
#include <QToolButton>

#include <algorithm>

namespace CommonUi {

namespace {

bool isSmallControl(const QWidget *widget) {
  // SmallButton, the `compact` property and the Compact variant share one
  // dense metric step.
  return widget
      && (widget->property(StyleProperties::SmallButton).toBool()
          || widget->property(StyleProperties::Compact).toBool()
          || styleVariant(widget) == StyleVariant::Compact);
}

int scrollBarExtent() { return std::max(6, scalePx(DesignTokens::Scrollbar::Extent)); }

int tabPaneInset(const QStyleOption *option, const QWidget *widget) {
  const auto *tabs = qstyleoption_cast<const QStyleOptionTabWidgetFrame *>(option);
  if (!tabs || !widget) {
    return 0;
  }
  switch (tabs->shape) {
  case QTabBar::RoundedWest:
  case QTabBar::RoundedEast:
  case QTabBar::TriangularWest:
  case QTabBar::TriangularEast:
    return 0;
  default:
    return widget->property(StyleProperties::PaneHorizontalInset).toInt();
  }
}

int spinBoxPadding() { return scalePx(DesignTokens::Input::SpinboxPadding); }
int spinBoxArrowWidth() { return scalePx(DesignTokens::Input::SpinboxArrowWidth); }

QFont fontFor(const QStyleOption *option, const QWidget *widget) {
  Q_UNUSED(option);
  return widget ? widget->font() : QApplication::font();
}

int textHeight(const QStyleOption *option, const QWidget *widget) {
  QFont font = fontFor(option, widget);
  font.setPixelSize(themeFontPixelSize());
  return QFontMetrics(font).height();
}

}

Qt::Edges splitterContactEdges(const QWidget *widget) {
  if (!widget || widget->rect().isEmpty()) {
    return {};
  }

  // Use the actual handle positions, including for RTL, hidden panes and
  // nested splitters. Each ancestor's bounds must still expose the panel edge.
  Qt::Edges edges;
  QRect bounds = widget->rect();
  for (const QWidget *child = widget; !child->isWindow(); ) {
    const QWidget *parent = child->parentWidget();
    if (!parent) {
      break;
    }
    bounds = bounds.translated(child->pos()).intersected(parent->rect());
    if (bounds.isEmpty()) {
      break;
    }
    child = parent;

    const auto *splitter = qobject_cast<const QSplitter *>(parent);
    if (!splitter || !splitter->property(StyleProperties::GripSplitter).toBool()) {
      continue;
    }
    for (int i = 1; i < splitter->count(); ++i) {
      const QSplitterHandle *handle = splitter->handle(i);
      if (handle->isHidden() || handle->rect().isEmpty()) {
        continue;
      }
      QRect grip = handle->geometry();
      if (splitter->orientation() == Qt::Horizontal) {
        // Qt mirrors pane positions via the inclusive right edge. Its
        // horizontal RTL handles sit one pixel left of the reserved gap.
        if (splitter->isRightToLeft()) {
          grip.translate(1, 0);
        }
        if (grip.top() <= bounds.top() && grip.bottom() >= bounds.bottom()) {
          if (bounds.right() + 1 == grip.left()) {
            edges |= Qt::RightEdge;
          } else if (bounds.left() == grip.right() + 1) {
            edges |= Qt::LeftEdge;
          }
        }
      } else if (grip.left() <= bounds.left() && grip.right() >= bounds.right()) {
        if (bounds.bottom() + 1 == grip.top()) {
          edges |= Qt::BottomEdge;
        } else if (bounds.top() == grip.bottom() + 1) {
          edges |= Qt::TopEdge;
        }
      }
    }
  }
  return edges;
}

namespace StylePrivate {

int controlHeight(const QStyleOption *option, const QWidget *widget, bool small) {
  if (small) {
    return smallControlHeight();
  }
  return textHeight(option, widget) + scalePx(8) + scalePx(2);
}

bool smallControl(const QWidget *widget) { return isSmallControl(widget); }

int buttonHorizontalPadding(const QWidget *widget, bool iconOnly, bool toolButton) {
  if (iconOnly) {
    return toolButton ? scalePx(DesignTokens::Button::PaddingHorizontalToolIcon) : 0;
  }
  return scalePx(smallControl(widget) ? DesignTokens::Button::PaddingHorizontalCompact
                                      : DesignTokens::Button::PaddingHorizontal);
}

MenuItemColumns::MenuItemColumns(const QStyleOptionMenuItem &item)
    : padding(scalePx(3)),
      iconExtent(scalePx(14)),
      shortcutGap(scalePx(8)),
      check(item.menuHasCheckableItems ? scalePx(18) : 0),
      icon(item.maxIconWidth > 0 || !item.icon.isNull() ? scalePx(18) : 0),
      arrow(item.menuItemType == QStyleOptionMenuItem::SubMenu ? scalePx(18) : 0) {}

int controlRadius() { return scalePx(currentThemeConfig().cornerRadiusPx); }

int smallRadius() { return std::max(0, scalePx(currentThemeConfig().cornerRadiusPx - 1)); }

qreal pillRadius(const QRectF &rect) { return rect.height() / 2.0; }

}

QSize ProxyStyle::sizeFromContents(ContentsType type, const QStyleOption *option,
                                   const QSize &size, const QWidget *widget) const {
  const QSize base = QProxyStyle::sizeFromContents(type, option, size, widget);
  const bool small = isSmallControl(widget);
  const int height = StylePrivate::controlHeight(option, widget, small);
  const QFontMetrics metrics(fontFor(option, widget));

  switch (type) {
  case CT_TabWidget:
    return base + QSize(2 * tabPaneInset(option, widget), 0);
  case CT_PushButton: {
    const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option);
    if (!button) {
      return base;
    }
    // Button layouts use this hint as the preferred width. Measure the label
    // the same way as the painter so it fits at that width. Also include the
    // regular or dense control padding and the strip reserved for a menu
    // indicator.
    const int pad = scalePx(small ? DesignTokens::Button::PaddingHorizontalCompact
                                  : DesignTokens::Button::PaddingHorizontal);
    const QSize iconSize = button->iconSize.isValid() && !button->iconSize.isEmpty()
        ? button->iconSize
        : QSize(scalePx(DesignTokens::Button::IconSize),
                scalePx(DesignTokens::Button::IconSize));
    int width = metrics.size(Qt::TextShowMnemonic, button->text).width();
    if (!button->icon.isNull()) {
      width += iconSize.width() + (button->text.isEmpty() ? 0 : scalePx(6));
    }
    if (button->features & QStyleOptionButton::HasMenu) {
      width += scalePx(DesignTokens::Button::MenuIndicatorReserve);
    }
    width += 2 * pad;
    if (button->text.isEmpty()) {
      width = std::max(width, height);
    }
    return QSize(std::max(width, scalePx(DesignTokens::Button::MinWidth)), height);
  }
  case CT_ToolButton: {
    const auto *button = qstyleoption_cast<const QStyleOptionToolButton *>(option);
    if (!button) {
      return base;
    }
    // Measure only what the button paints. An icon-only button can retain
    // action text for accessibility or a tooltip; that hidden label should not
    // make the control as wide as its text.
    // Icon-only tool buttons use tighter padding to match the dense control
    // height used by compact actions such as path editor Browse/Add buttons.
    const bool iconOnly = button->toolButtonStyle == Qt::ToolButtonIconOnly
        || (button->text.isEmpty() && !button->icon.isNull());
    const int pad = StylePrivate::buttonHorizontalPadding(widget, iconOnly, true);
    const bool hasText = !button->text.isEmpty();
    const bool hasIcon = !button->icon.isNull();
    const int iconExtent = std::min(button->iconSize.width(), button->iconSize.height());
    const int textWidth = metrics.size(Qt::TextShowMnemonic, button->text).width();
    int width = 2 * pad;
    switch (button->toolButtonStyle) {
    case Qt::ToolButtonTextOnly:
      width += textWidth;
      break;
    case Qt::ToolButtonTextBesideIcon:
    case Qt::ToolButtonTextUnderIcon:
      width += textWidth;
      if (hasIcon) {
        width += iconExtent + (hasText ? scalePx(DesignTokens::Button::IconGap) : 0);
      }
      break;
    case Qt::ToolButtonIconOnly:
    default:
      if (hasIcon) {
        width += iconExtent;
      }
      break;
    }
    if (button->features & QStyleOptionToolButton::MenuButtonPopup
        || button->features & QStyleOptionToolButton::HasMenu) {
      width += scalePx(DesignTokens::Button::MenuIndicatorReserve);
    }
    if (!hasText && !hasIcon) {
      width = std::max(width, height);
    }
    const int labelHeight = button->toolButtonStyle == Qt::ToolButtonIconOnly
        ? 0 : metrics.height();
    return QSize(width, std::max(height, std::max(labelHeight, hasIcon ? iconExtent : 0)
                                            + scalePx(4)));
  }
  case CT_LineEdit:
    return QSize(base.width() + 2 * scalePx(8), height);
  case CT_ComboBox:
    return QSize(base.width() + scalePx(8), height);
  case CT_SpinBox: {
    // A spin box is measured by the number it shows plus the arrow buttons. A
    // hint taken from the base style left a dense one a few pixels of text, so
    // "Priority Tier" showed no number at all.
    const int text = metrics.horizontalAdvance(QStringLiteral("-000"));
    const int width = std::max(base.width(), text + 2 * spinBoxPadding() + spinBoxArrowWidth());
    return QSize(width, height);
  }
  case CT_CheckBox:
    return QSize(base.width(), pixelMetric(PM_IndicatorHeight, option, widget));
  case CT_RadioButton:
    // Radio buttons keep the compact square rather than the padded control height.
    return QSize(base.width(), scalePx(ThemeCore::ContractChoiceRadioSizePx));
  case CT_ItemViewItem: {
    if (StylePrivate::calendarForDayView(widget)) {
      return base;
    }
    // The cell's content inset is part of what a view item needs: a column
    // measured without it is shorter than the text, so a table sized to
    // contents elided a title that had just fit.
    //
    // A list gets a little air above and below each row. Popups (a combo box's
    // dropdown) get generous vertical padding so items are comfortably
    // clickable. Tables size their rows from the vertical header rather than
    // this hint.
    const bool popup = widget && widget->window()
        && widget->window()->windowFlags().testFlag(Qt::Popup);
    const bool isListView = widget && qobject_cast<const QListView *>(widget);
    int vertical = 0;
    if (isListView && !popup) {
      // Regular list view: small padding.
      vertical = 2 * scalePx(3);
    } else if (isListView && popup) {
      // Combo box dropdown: compact menu-like padding.
      vertical = 2 * scalePx(3);
    }
    return QSize(base.width() + 2 * scalePx(8), base.height() + vertical);
  }
  case CT_MenuItem: {
    const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option);
    if (!item) {
      return base;
    }
    if (item->menuItemType == QStyleOptionMenuItem::Separator) {
      return QSize(scalePx(12), scalePx(1) + 2 * scalePx(2));
    }
    const StylePrivate::MenuItemColumns columns(*item);
    const QString &text = item->text;
    const qsizetype tab = text.indexOf(QLatin1Char('\t'));
    const QString label = tab < 0 ? text : text.left(tab);
    const int labelWidth = item->fontMetrics.size(Qt::TextShowMnemonic, label).width();
    int trailing = columns.arrow;
    // QMenu adds the widest shortcut after measuring all rows. Custom callers
    // of CT_MenuItem do not have that second pass.
    if (tab >= 0) {
      trailing += columns.shortcutGap;
      const QString shortcut = text.mid(tab + 1);
      // The shortcut is painted in italics, which is a little wider than the
      // upright text QMenu reserved room for.
      QFont shortcutFont = item->font;
      shortcutFont.setItalic(true);
      const int shortcutAdvance = QFontMetrics(shortcutFont).horizontalAdvance(shortcut);
      const int qtReserved = qobject_cast<const QMenu *>(widget)
          ? widget->fontMetrics().horizontalAdvance(shortcut) : 0;
      trailing += std::max(0, shortcutAdvance - qtReserved);
    }
    const int width = 2 * columns.padding + columns.check + columns.icon + labelWidth + trailing;
    const bool hasGlyph = columns.icon > 0 || columns.check > 0 || columns.arrow > 0;
    const int contentHeight = std::max(item->fontMetrics.height(), hasGlyph ? columns.iconExtent : 0);
    return QSize(width, std::max(size.height(), contentHeight) + 2 * columns.padding);
  }
  case CT_TabBarTab:
    return QSize(base.width() + scalePx(6), std::max(base.height(), metrics.height() + scalePx(12)));
  case CT_HeaderSection: {
    const auto *header = qstyleoption_cast<const QStyleOptionHeader *>(option);
    // Account for the text inset inside Qt's label rectangle.
    const int inset = header && !header->text.isEmpty() ? pixelMetric(PM_HeaderMargin, option, widget) : 0;
    return QSize(base.width() + 2 * inset, std::max(base.height(), metrics.height() + scalePx(8)));
  }
  case CT_MenuBarItem:
    return QSize(base.width() + scalePx(8), std::max(base.height(), metrics.height() + scalePx(8)));
  default:
    return base;
  }
}

QRect ProxyStyle::subElementRect(SubElement element, const QStyleOption *option,
                                 const QWidget *widget) const {
  const QRect rect = QProxyStyle::subElementRect(element, option, widget);
  if (!option) {
    return rect;
  }
  switch (element) {
  case SE_TabWidgetTabContents:
  case SE_TabWidgetTabBar:
  case SE_TabWidgetLeftCorner:
  case SE_TabWidgetRightCorner: {
    const int inset = tabPaneInset(option, widget);
    const auto *tabs = qstyleoption_cast<const QStyleOptionTabWidgetFrame *>(option);
    if (inset <= 0 || !tabs) {
      return rect;
    }

    if (element == SE_TabWidgetTabContents) {
      return QRect(option->rect.left() + inset, rect.top(),
                   qMax(0, option->rect.width() - 2 * inset), rect.height());
    }
    if (element == SE_TabWidgetTabBar) {
      // Reserve the added outer space so a scrolling tab bar ends before
      // the corner widgets even when they take most of the available width.
      QStyleOptionTabWidgetFrame frame = *tabs;
      if (frame.leftCornerWidgetSize.width() > 0) {
        frame.leftCornerWidgetSize.rwidth() += inset;
      }
      if (frame.rightCornerWidgetSize.width() > 0) {
        frame.rightCornerWidgetSize.rwidth() += inset;
      }
      return QProxyStyle::subElementRect(element, &frame, widget);
    }
    if (rect.isEmpty()) {
      return rect;
    }
    QRect corner = rect;
    const bool right = (element == SE_TabWidgetRightCorner) == (tabs->direction == Qt::LeftToRight);
    if (right) {
      corner.moveRight(option->rect.right() - inset);
    } else {
      corner.moveLeft(option->rect.left() + inset);
    }
    return corner;
  }
  case SE_LineEditContents: {
    // A spin box's or combo box's internal editor already receives the field
    // rect this style computed; insetting it a second time left a two-pixel
    // strip of text where the number should be.
    if (widget) {
      const QWidget *parent = widget->parentWidget();
      if (qobject_cast<const QAbstractSpinBox *>(parent)
          || qobject_cast<const QComboBox *>(parent)) {
        return option->rect;
      }
    }
    const int pad = widget && widget->property(StyleProperties::TightTextInset).toBool()
              ? scalePx(DesignTokens::Input::PaddingHorizontalTight)
              : (isSmallControl(widget) ? scalePx(DesignTokens::Input::PaddingHorizontalCompact)
                                        : scalePx(DesignTokens::Input::PaddingHorizontal));
    const int verticalPad = scalePx(DesignTokens::Input::PaddingVertical);
    return option->rect.adjusted(pad, verticalPad, -pad, -verticalPad);
  }
  case SE_PushButtonContents: {
    const int pad = scalePx(isSmallControl(widget)
                                ? DesignTokens::Button::PaddingHorizontalCompact
                                : DesignTokens::Button::PaddingHorizontal);
    QRect content = option->rect.adjusted(pad, 0, -pad, 0);
    if (const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option)) {
      if (button->features & QStyleOptionButton::HasMenu) {
        content.adjust(0, 0, -scalePx(DesignTokens::Button::MenuIndicatorReserve), 0);
      }
    }
    return content;
  }
  case SE_ItemViewItemText: {
    // A cell's text keeps the shared content inset instead of starting on the
    // cell border: without it a title read as clipped, and column widths had to
    // be padded by hand to stop the last glyph touching the edge. Base already
    // holds the decoration's space, so shifting it by the same inset as the
    // decoration keeps the gap between the icon and its label.
    const int pad = scalePx(DesignTokens::Table::CellInsetHorizontal);
    const QRect content = rect.adjusted(pad, 0, -pad, 0);
    return content.width() > 0 ? content : rect;
  }
  case SE_ItemViewItemDecoration: {
    // The icon starts at the same inset as the text that follows it.
    QRect decoration = rect;
    decoration.moveLeft(rect.left() + scalePx(DesignTokens::Table::CellInsetHorizontal));
    return decoration;
  }
  default:
    return rect;
  }
}

QRect ProxyStyle::subControlRect(ComplexControl control, const QStyleOptionComplex *option,
                                 SubControl subControl, const QWidget *widget) const {
  const QRect base = QProxyStyle::subControlRect(control, option, subControl, widget);
  if (!option) {
    return base;
  }
  const QRect rect = option->rect;
  if (control == CC_ComboBox) {
    // The arrow's strip: the chevron plus the air on either side of it.
    const int arrow = spinBoxArrowWidth() + 2 * scalePx(4);
    switch (subControl) {
    case SC_ComboBoxArrow:
      return QRect(rect.right() - arrow + 1, rect.top(), arrow, rect.height());
    case SC_ComboBoxEditField:
      return QRect(rect.left() + spinBoxPadding(), rect.top() + scalePx(3),
                   std::max(0, rect.width() - spinBoxPadding() - arrow),
                   rect.height() - 2 * scalePx(3));
    default:
      break;
    }
  } else if (control == CC_Slider) {
    const auto *slider = qstyleoption_cast<const QStyleOptionSlider *>(option);
    if (!slider) {
      return base;
    }
    const bool horizontal = slider->orientation == Qt::Horizontal;
    switch (subControl) {
    case SC_SliderHandle: {
      const int radius = std::max(scalePx(DesignTokens::Slider::HandleRadius), 5);
      const int diameter = 2 * radius;
      const int length = horizontal ? rect.width() : rect.height();
      const int travel = std::max(0, length - diameter);
      const int offset = sliderPositionFromValue(slider->minimum, slider->maximum,
                                                  slider->sliderPosition, travel,
                                                  slider->upsideDown);
      const QPoint topLeft = horizontal
          ? QPoint(rect.left() + offset, rect.center().y() - radius)
          : QPoint(rect.center().x() - radius, rect.top() + offset);
      return QRect(topLeft, QSize(diameter, diameter));
    }
    case SC_SliderGroove: {
      // Qt subtracts the handle size from the groove to map a drag to a value.
      const int thickness = std::max(scalePx(DesignTokens::Slider::GrooveThickness), 3);
      return horizontal
          ? QRect(rect.left(), rect.center().y() - thickness / 2, rect.width(), thickness)
          : QRect(rect.center().x() - thickness / 2, rect.top(), thickness, rect.height());
    }
    default:
      break;
    }
  } else if (control == CC_ScrollBar) {
    const auto *bar = qstyleoption_cast<const QStyleOptionSlider *>(option);
    switch (subControl) {
    case SC_ScrollBarSubLine:
    case SC_ScrollBarAddLine:
      // No arrow buttons: the stylesheet removed them, and the track is the
      // full length of the bar.
      return QRect();
    case SC_ScrollBarGroove:
      return rect;
    default:
      break;
    }
    if (!bar) {
      return base;
    }
    const bool horizontal = bar->orientation == Qt::Horizontal;
    const int length = horizontal ? rect.width() : rect.height();
    const int thumb = std::max(scalePx(DesignTokens::Scrollbar::HandleMinLength), 0);
    const int range = std::max(1, bar->maximum - bar->minimum);
    const int page = std::max(1, bar->pageStep);
    int sliderLength = std::min(length, std::max(thumb, qRound(qreal(length) * page / (range + page))));
    const int travel = std::max(0, length - sliderLength);
    const int offset = std::clamp(
        qRound(qreal(travel) * (bar->sliderPosition - bar->minimum) / qreal(range)), 0, travel);
    const QRect slider = horizontal
        ? QRect(rect.left() + offset, rect.top(), sliderLength, rect.height())
        : QRect(rect.left(), rect.top() + offset, rect.width(), sliderLength);
    switch (subControl) {
    case SC_ScrollBarSlider:
      return slider;
    case SC_ScrollBarSubPage:
      return horizontal ? QRect(rect.left(), rect.top(), offset, rect.height())
                        : QRect(rect.left(), rect.top(), rect.width(), offset);
    case SC_ScrollBarAddPage:
      return horizontal
          ? QRect(slider.right() + 1, rect.top(), rect.right() - slider.right(), rect.height())
          : QRect(rect.left(), slider.bottom() + 1, rect.width(), rect.bottom() - slider.bottom());
    default:
      return base;
    }
  } else if (control == CC_SpinBox) {
    const int width = spinBoxArrowWidth();
    const int half = rect.height() / 2;
    switch (subControl) {
    case SC_SpinBoxUp:
      return QRect(rect.right() - width + 1, rect.top(), width, half);
    case SC_SpinBoxDown:
      return QRect(rect.right() - width + 1, rect.top() + half, width, rect.height() - half);
    case SC_SpinBoxEditField:
      return QRect(rect.left() + spinBoxPadding(), rect.top() + scalePx(3),
                   std::max(0, rect.width() - spinBoxPadding() - spinBoxArrowWidth()),
                   rect.height() - 2 * scalePx(3));
    default:
      break;
    }
  }
  return base;
}

int ProxyStyle::pixelMetric(PixelMetric metric, const QStyleOption *option,
                            const QWidget *widget) const {
  switch (metric) {
  case PM_ScrollBarExtent:
    return scrollBarExtent();
  case PM_ScrollBarSliderMin:
    // `QScrollBar::handle { min-height: 25px; min-width: 25px; }`.
    return scalePx(DesignTokens::Scrollbar::HandleMinLength);
  case PM_ScrollView_ScrollBarOverlap:
    // No overlay: the bar keeps its own column, so a header never runs under it.
    return 0;
  case PM_IndicatorWidth:
  case PM_IndicatorHeight:
    return scalePx(ThemeCore::ContractChoiceCheckboxSizePx);
  case PM_ExclusiveIndicatorWidth:
  case PM_ExclusiveIndicatorHeight:
    return scalePx(ThemeCore::ContractChoiceRadioSizePx);
  case PM_CheckBoxLabelSpacing:
    return scalePx(ThemeCore::ContractChoiceCheckboxLabelSpacingPx);
  case PM_RadioButtonLabelSpacing:
    // Radio buttons keep their existing label gap.
    return scalePx(ThemeCore::ContractChoiceRadioLabelSpacingPx);
  case PM_ButtonMargin:
    return scalePx(4);
  case PM_ButtonShiftHorizontal:
  case PM_ButtonShiftVertical:
  case PM_ButtonDefaultIndicator:
    return 0;
  case PM_MenuButtonIndicator:
    return scalePx(14);
  case PM_MenuHMargin:
  case PM_MenuVMargin:
    return scalePx(3);
  case PM_MenuPanelWidth:
  case PM_MenuBarPanelWidth:
  case PM_MenuTearoffHeight:
    return 0;
  case PM_MenuBarItemSpacing:
    return scalePx(4);
  case PM_SubMenuOverlap:
    return 0;
  case PM_HeaderMargin:
    return scalePx(DesignTokens::Table::HeaderPaddingVertical);
  case PM_HeaderMarkSize:
    return scalePx(8);
  case PM_HeaderGripMargin:
    return scalePx(4);
  case PM_ToolBarItemMargin:
    // Qt's default packs a toolbar's glyph buttons edge to edge. Give each
    // item air instead, and let the bar grow to hold it.
    return scalePx(DesignTokens::Button::PaddingHorizontalToolIcon);
  case PM_ToolBarFrameWidth:
  case PM_ToolBarHandleExtent:
  case PM_ToolBarExtensionExtent:
    return 0;
  case PM_TabBarTabHSpace:
    return scalePx(ThemeCore::ContractTabsPaddingLeftPx);
  case PM_TabBarTabVSpace:
    return scalePx(6);
  case PM_TabBarBaseHeight:
    return 0;
  case PM_TabBarTabOverlap:
    return 0;
  case PM_SplitterWidth:
    // GripSplitter sets its handle width from the same card token, so the
    // style and the widget cannot disagree about how wide the handle is.
    return scalePx(DesignTokens::Card::SplitterHandleWidth);
  case PM_ToolTipLabelFrameWidth:
    return 1;
  case PM_LineEditIconSize:
    // Icons inside a compressed field take its whole height, the way a dense
    // editor's trailing chip fills the row it sits in.
    return isSmallControl(widget) ? smallControlHeight() : scalePx(16);
  case PM_LineEditIconMargin:
    // The slot is exactly the icon: a dense field has no height to spare for
    // air beside a full-height glyph, and the standard margin would clip it.
    return isSmallControl(widget) ? 0 : scalePx(4);
  case PM_ComboBoxFrameWidth:
  case PM_SpinBoxFrameWidth:
    return 0;
  case PM_FocusFrameHMargin:
    // Qt uses this metric to reserve space around the widest calendar label.
    return scalePx(qobject_cast<const QCalendarWidget *>(widget) ? 6 : 2);
  case PM_FocusFrameVMargin:
    return scalePx(2);
  case PM_DefaultFrameWidth:
    if (StylePrivate::isComboPopupFrame(widget)) {
      // Inset the dropdown's view so selected rows cannot paint into the arcs.
      return scalePx(3);
    }
    return StylePrivate::isItemViewPopup(widget) ? StylePrivate::kItemViewPopupBorderWidth
                                                  : scalePx(1);
  case PM_SmallIconSize:
    return scalePx(16);
  default:
    return QProxyStyle::pixelMetric(metric, option, widget);
  }
}

int ProxyStyle::styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                          QStyleHintReturn *returnData) const {
  switch (hint) {
  case SH_UnderlineShortcut:
    return 1;
  case SH_ScrollBar_LeftClickAbsolutePosition:
    return 1;
  case SH_Slider_AbsoluteSetButtons:
    // A press anywhere on the track moves the handle to the pointer and keeps
    // dragging from there. The default (middle button) left a left click either
    // paging by 10% or doing nothing at all, because the groove only answers a
    // click on its 4 px strip.
    return Qt::LeftButton;
  case SH_ScrollBar_ContextMenu:
    return 0;
  case SH_Menu_Scrollable:
  case SH_Menu_MouseTracking:
  case SH_MenuBar_MouseTracking:
    // QMenuBar reads this once in its constructor to switch mouse tracking on.
    // Without it the bar only tracks the pointer while a button is held, so an
    // open File menu stayed put when the pointer moved on to Edit.
    return 1;
  case SH_Table_GridLineColor:
    if (StylePrivate::calendarForDayView(widget)) {
      return static_cast<int>(themeColor(ColorRole::BorderSubtle).rgb());
    }
    break;
  default:
    break;
  }
  return QProxyStyle::styleHint(hint, option, widget, returnData);
}

}
