// Widget polish and event handling for the shared Qt style.
#include "style_private.h"

#include "common-qt/design_tokens.h"
#include "common-qt/proxy_style.h"
#include "common-qt/theme.h"

#include "style_internal.h"

#include <QAbstractButton>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QCalendarWidget>
#include <QComboBox>
#include <QAbstractItemView>
#include <QCoreApplication>
#include <QEvent>
#include <QPointer>
#include <QFont>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleOptionButton>
#include <QTabBar>
#include <QTableView>
#include <QToolBar>
#include <QTextDocument>
#include <QTextEdit>
#include <QTreeView>
#include <QToolButton>
#include <QWheelEvent>

#include <algorithm>

namespace CommonUi {
namespace StylePrivate {

namespace {

constexpr int kHoverDurationMs = DesignTokens::Motion::DurationHoverMs;
constexpr int kPressDurationMs = DesignTokens::Motion::DurationPressMs;

struct TextStyleSpec {
  ColorRole role;
  int sizeDelta;
  bool bold;
  bool italic;
};

bool lookupLabelVariant(StyleVariant variant, TextStyleSpec *spec) {
  if (variant == StyleVariant::Section || variant == StyleVariant::Header) {
    *spec = {ColorRole::Accent, -2, true, false};
  } else if (variant == StyleVariant::Muted) {
    *spec = {ColorRole::SecondaryText, -3, false, false};
  } else if (variant == StyleVariant::Title) {
    *spec = {ColorRole::Warning, 1, true, false};
  } else if (variant == StyleVariant::TitleLarge) {
    *spec = {ColorRole::Warning, 2, true, false};
  } else if (variant == StyleVariant::CardTitle) {
    *spec = {ColorRole::PrimaryText, -2, true, false};
  } else if (variant == StyleVariant::Status) {
    *spec = {ColorRole::PrimaryText, -3, false, false};
  } else if (variant == StyleVariant::StatusSuccess) {
    *spec = {ColorRole::SuccessText, -2, true, false};
  } else if (variant == StyleVariant::Hint) {
    *spec = {ColorRole::SecondaryText, -2, false, true};
  } else if (variant == StyleVariant::Empty) {
    *spec = {ColorRole::SecondaryText, -2, false, false};
  } else if (variant == StyleVariant::Error) {
    *spec = {ColorRole::ErrorText, -3, true, false};
  } else {
    return false;
  }
  return true;
}

bool readTextSpec(const QWidget *widget, TextStyleSpec *spec) {
  const QVariant role = widget->property(StyleProperties::TextRole);
  if (!role.isValid()) {
    return false;
  }
  spec->role = static_cast<ColorRole>(role.toInt());
  spec->sizeDelta = widget->property(StyleProperties::FontScale).toInt();
  spec->bold = widget->property(StyleProperties::Bold).toBool();
  spec->italic = widget->property(StyleProperties::Italic).toBool();
  return true;
}

int fontPixelSizeForDelta(int delta) {
  if (delta == kInheritedFontScale) {
    return 0;
  }
  // Same steps as the @font-* tokens in metricTokens(). TitleLarge uses the
  // QML-only +2 step, which has no stylesheet token of its own.
  for (const ThemeCore::ThemeFontStep &step : ThemeCore::fontSteps) {
    if (step.delta == delta) {
      return themeFontPixelSize() + scalePx(step.delta);
    }
  }
  if (delta == 2) {
    return themeFontPixelSize() + scalePx(delta);
  }
  return themeFontPixelSize();
}

void applyDefaultMenuFont(QWidget *menu) {
  const int previousSize = menu->property(StyleProperties::DefaultMenuFontPx).toInt();
  // Respect per-menu fonts and leave the family inherited from the app.
  if (menu->testAttribute(Qt::WA_SetFont) && menu->font().pixelSize() != previousSize) {
    return;
  }
  const int size = fontPixelSizeForDelta(-2);
  if (size != previousSize) {
    QFont font;
    font.setPixelSize(size);
    menu->setProperty(StyleProperties::DefaultMenuFontPx, size);
    menu->setFont(font);
  }
}

/// Every widget whose value a wheel notch would change. Scroll bars are
/// excluded on purpose: they are the one control the wheel drives.
QWidget *wheelValueControl(QObject *watched) {
  for (QObject *current = watched; current; current = current->parent()) {
    auto *widget = qobject_cast<QWidget *>(current);
    if (!widget) {
      continue;
    }
    if (qobject_cast<QScrollBar *>(widget)) {
      return nullptr;
    }
    if (qobject_cast<QComboBox *>(widget) || qobject_cast<QAbstractSpinBox *>(widget)
        || qobject_cast<QTabBar *>(widget) || qobject_cast<QAbstractSlider *>(widget)) {
      return widget;
    }
  }
  return nullptr;
}

QAbstractScrollArea *enclosingScrollArea(QWidget *widget) {
  for (QWidget *current = widget ? widget->parentWidget() : nullptr; current;
       current = current->parentWidget()) {
    if (auto *area = qobject_cast<QAbstractScrollArea *>(current)) {
      return area;
    }
  }
  return nullptr;
}

// The viewport and table headers paint after their parent panel. This overlay
// restores the panel's edge above those children, without intercepting input.
class ItemViewEdgeOverlay final : public QWidget {
public:
  explicit ItemViewEdgeOverlay(QAbstractItemView *view) : QWidget(view), m_view(view) {
    setObjectName(QStringLiteral("commonUiItemViewEdges"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::NoFocus);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    const QRectF bounds(rect());
    const bool tableHeader = qobject_cast<QHeaderView *>(m_view);
    const QVariant customRadius = m_view->property(StyleProperties::Radius);
    const qreal radius = tableHeader ? 0 : customRadius.isValid()
        ? (customRadius.toInt() < 0 ? std::min(bounds.width(), bounds.height()) / 2
                                    : scalePx(customRadius.toInt()))
        : (qobject_cast<QTableView *>(m_view) ? scalePx(2)
                                              : scalePx(currentThemeConfig().cornerRadiusPx + 1));
    const QPainterPath shape = panelCorners(m_view, radius).path(bounds);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath outside;
    outside.addRect(bounds);
    outside = outside.subtracted(shape);
    const QWidget *parent = m_view->parentWidget();
    QColor background = parent ? parent->palette().color(parent->backgroundRole())
                               : themeColor(ColorRole::WindowBackground);
    if (parent) {
      const QColor fill = parent->property(StyleProperties::Fill).value<QColor>();
      if (fill.isValid()) {
        background = fill;
      } else if (styleVariant(parent) == StyleVariant::Panel) {
        background = themeColor(ColorRole::Surface);
      }
    }
    painter.fillPath(outside, background);
    painter.setClipPath(shape, Qt::IntersectClip);
    if (tableHeader) {
      drawInsetShadow(&painter, bounds, 0, false, false, true);
    } else {
      drawInsetShadow(&painter, bounds, 0, true, true, !qobject_cast<QTableView *>(m_view));
    }
  }

private:
  QAbstractItemView *m_view;
};

/// Lists, tables and text panes get their panel from the style's frame; the
/// viewport is the opaque child that otherwise paints a square over it. Qt
/// fills the viewport because it turns autoFillBackground on, so the panel's
/// rounded fill and its corner arcs only show once that fill is off - which is
/// what the stylesheet's `background` rule on the view (never on its viewport)
/// did. A missing panel (flat panes, popup lists) keeps the fill: there is
/// nothing behind it to show through.
void makeViewportTransparent(QWidget *widget) {
  auto *area = qobject_cast<QAbstractScrollArea *>(widget);
  if (!area || !area->viewport()) {
    return;
  }
  QWidget *viewport = area->viewport();
  if (calendarForDayView(widget)) {
    viewport->setAutoFillBackground(false);
    return;
  }
  const auto variant = styleVariant(widget);
  const bool popup =
      widget->window() && widget->window()->windowFlags().testFlag(Qt::Popup);
  // A list nested in a popup frame (a combo box's dropdown) has that frame's
  // panel behind it. The frame paints a rounded surface with a hairline, so the
  // viewport must stay see-through or its square corners cover the arcs.
  const bool popupInsideFrame = popup && widget->window() != widget;
  if (popupInsideFrame) {
    if (viewport->autoFillBackground()) {
      viewport->setAutoFillBackground(false);
    }
    if (!viewport->mask().isEmpty()) {
      viewport->clearMask();
    }
    return;
  }
  // A popover paints its whole surface behind translucent corners, so a scroll
  // area inside one never fills its viewport: the card's fill has to show
  // through, or the text sits on a lighter rectangle than the panel.
  const QWidget *window = widget->window();
  const bool onPopoverSurface = window && window != widget
      && window->testAttribute(Qt::WA_TranslucentBackground);
  const bool panel = variant != StyleVariant::Flat && !popup && !onPopoverSurface
      && (area->frameShape() != QFrame::NoFrame || variant == StyleVariant::Panel);
  if (auto *view = qobject_cast<QAbstractItemView *>(area);
      view && !qobject_cast<QTableView *>(view) && !qobject_cast<QHeaderView *>(view)) {
    QWidget *edges = area->findChild<QWidget *>(QStringLiteral("commonUiItemViewEdges"),
                                               Qt::FindDirectChildrenOnly);
    if (panel && !edges) {
      edges = new ItemViewEdgeOverlay(view);
    }
    if (edges) {
      edges->setGeometry(area->rect());
      edges->setVisible(panel);
      if (panel) {
        edges->raise();
        edges->update();
      }
    }
  }
  // A flat scroll/list placed on a Panel surface lets the panel's fill and
  // inset shade show through instead of painting an opaque viewport over it.
  const QWidget *surfaceParent = widget->parentWidget();
  const bool onPanelSurface = surfaceParent
      && styleVariant(surfaceParent) == StyleVariant::Panel;
  // A panel fills its own frame, so the viewport must not; a pane with no
  // panel keeps the fill because there is nothing behind it to show through.
  const bool fillViewport = !panel && !onPopoverSurface && !isItemViewPopup(area)
      && !onPanelSurface;
  if (viewport->autoFillBackground() != fillViewport) {
    viewport->setAutoFillBackground(fillViewport);
  }
  // An older mask would clip the item painting to a stale rectangle.
  if (!viewport->mask().isEmpty()) {
    viewport->clearMask();
  }
}

/// Buttons are bold at the UI size (dense ones one step smaller).
void applyThemedFonts(QWidget *widget) {
  if (!widget) {
    return;
  }
  if (auto *bar = qobject_cast<QTabBar *>(widget)) {
    // A pane tab is a title on the pane: bold, one step under the body size,
    // the same step the label painter draws and the size hint measures with.
    if (styleVariant(widget) == StyleVariant::Pane) {
      QFont font = bar->font();
      font.setBold(true);
      font.setPixelSize(std::max(9, themeFontPixelSize() - scalePx(1)));
      if (font != bar->font()) {
        bar->setFont(font);
      }
    }
    return;
  }
  if (auto *button = qobject_cast<QPushButton *>(widget)) {
    QFont font = button->font();
    QFont desired = font;
    desired.setBold(true);
    desired.setPixelSize(smallControl(widget)
                             ? std::max(9, themeFontPixelSize() - scalePx(2))
                             : themeFontPixelSize());
    if (desired != font) {
      button->setFont(desired);
    }
  }
}

void applyComboPopupPalette(QAbstractItemView *view) {
  if (!view || !view->window() || !isComboPopupFrame(view->window())) {
    return;
  }

  const QColor surface = themeColor(ColorRole::ComboPopupBackground);
  const auto setSurface = [surface](QPalette *palette) {
    for (const QPalette::ColorGroup group :
         {QPalette::Active, QPalette::Inactive, QPalette::Disabled}) {
      palette->setColor(group, QPalette::Window, surface);
      palette->setColor(group, QPalette::Base, surface);
      palette->setColor(group, QPalette::AlternateBase, surface);
      palette->setColor(group, QPalette::Button, surface);
    }
  };

  QWidget *popup = view->window();
  QPalette popupPalette = popup->palette();
  setSurface(&popupPalette);
  popup->setPalette(popupPalette);

  QPalette viewPalette = view->palette();
  setSurface(&viewPalette);
  view->setPalette(viewPalette);
  if (QWidget *viewport = view->viewport()) {
    QPalette viewportPalette = viewport->palette();
    setSurface(&viewportPalette);
    viewport->setPalette(viewportPalette);
  }
}

void polishContainerBackground(QWidget *widget) {
  const auto variant = styleVariant(widget);
  if (variant == StyleVariant::Panel || variant == StyleVariant::Divider
      || variant == StyleVariant::Card) {
    widget->setAttribute(Qt::WA_StyledBackground, true);
  }
  if (variant == StyleVariant::Card) {
    widget->setAttribute(Qt::WA_Hover, true);
  }
}

void polishStyleWidget(QWidget *widget) {
  if (!widget) {
    return;
  }
  if (isAnimatedControl(widget)) {
    widget->setAttribute(Qt::WA_Hover, true);
  }
  if (auto *view = qobject_cast<QAbstractItemView *>(widget)) {
    // Delegates paint hover and choose the action cursor from pointer moves
    // (StandardListItemDelegate, InteractiveCardDelegate). Tracking belongs to
    // the shared style so every app gets it, not only the views that remember
    // to opt in.
    view->setMouseTracking(true);
    view->viewport()->setMouseTracking(true);
    applyComboPopupPalette(view);
    if (isItemViewPopup(widget)) {
      view->viewport()->setAttribute(Qt::WA_Hover, true);
    }
  }
  if (qobject_cast<QCalendarWidget *>(widget)) {
    widget->setAutoFillBackground(false);
    widget->setAttribute(Qt::WA_StyledBackground);
    const int padding = scalePx(DesignTokens::Spacing::Space8);
    widget->setContentsMargins(padding, padding, padding, padding);
  } else if (isCalendarNavigationBar(widget)) {
    widget->setAutoFillBackground(false);
  } else if (calendarForDayView(widget)) {
    static_cast<QAbstractItemView *>(widget)->viewport()->setAttribute(Qt::WA_Hover);
  }
  if (widget->inherits("KFilePlacesView")) {
    // KDE's Places delegate reads Highlight directly for its disk meter.
    QPalette palette = widget->palette();
    palette.setColor(QPalette::Highlight, themeColor(ColorRole::DiskUsage));
    widget->setPalette(palette);
  }
  polishContainerBackground(widget);
  if (qobject_cast<QLabel *>(widget)
      && widget->property(StyleProperties::Fill).value<QColor>().isValid()) {
    // A label draws no background of its own, so an instance-coloured label (a
    // tag badge, a score disc, a page indicator) asks for the panel as its
    // widget background: the style paints it before the label draws its ink.
    widget->setAttribute(Qt::WA_StyledBackground, true);
  }
  makeViewportTransparent(widget);
  // The theme's text-pane margin is applied while polishing, but a document
  // edit is not what polishing means: setting it emits the document's
  // contentsChanged, which a host sees as textChanged and may act on widgets
  // its constructor has not built yet. Blocking the document's signals keeps a
  // polish invisible to the app.
  if (auto *plainEdit = qobject_cast<QPlainTextEdit *>(widget)) {
    if (QTextDocument *document = plainEdit->document()) {
      if (document->documentMargin() == 4.0) {
        const QSignalBlocker blocker(document);
        document->setDocumentMargin(scalePx(DesignTokens::Spacing::Space8));
      }
    }
  }
  if (auto *textEdit = qobject_cast<QTextEdit *>(widget)) {
    if (QTextDocument *document = textEdit->document()) {
      if (document->documentMargin() == 4.0) {
        const QSignalBlocker blocker(document);
        document->setDocumentMargin(scalePx(DesignTokens::Spacing::Space8));
      }
    }
    // A text pane's panel comes from the frame as well; its viewport is the
    // widget itself, so only the frame's fill has to show.
    textEdit->setAttribute(Qt::WA_StyledBackground, false);
  }
  if (auto *tree = qobject_cast<QTreeView *>(widget)) {
    installBranchAnimation(tree);
  }
  applyThemedFonts(widget);
  // Qt gives value controls WheelFocus, which lets a wheel notch over them
  // edit the value instead of scrolling the page.
  if (QWidget *control = wheelValueControl(widget)) {
    if (control == widget && control->focusPolicy() == Qt::WheelFocus &&
        !control->property(CommonUi::StyleProperties::AllowWheel).toBool()) {
      control->setFocusPolicy(Qt::StrongFocus);
    }
  }
  if (smallControl(widget) && !qobject_cast<QPushButton *>(widget)
      && !qobject_cast<QMenu *>(widget)) {
    QFont font = widget->font();
    font.setPixelSize(std::max(9, themeFontPixelSize() - scalePx(2)));
    // Dense text fields keep the regular weight: a bold search box read as a
    // disabled-looking heading rather than a field the user types in.
    const bool editor = qobject_cast<QLineEdit *>(widget) || qobject_cast<QComboBox *>(widget)
        || qobject_cast<QAbstractSpinBox *>(widget) || qobject_cast<QTextEdit *>(widget)
        || qobject_cast<QPlainTextEdit *>(widget);
    if (!editor) {
      font.setBold(true);
    }
    widget->setFont(font);
  }
  if (auto *button = qobject_cast<QAbstractButton *>(widget)) {
    if (button->isCheckable() && !button->property(CommonUi::StyleProperties::CheckAnimated).toBool()) {
      button->setProperty(CommonUi::StyleProperties::CheckAnimated, true);
      const QPointer<QAbstractButton> guarded(button);
      QObject::connect(button, &QAbstractButton::toggled, button, [guarded](bool checked) {
        if (guarded) {
          animateFrame(guarded, Frame::Check, checked ? 1.0 : 0.0, kPressDurationMs);
        }
      });
      animateFrame(button, Frame::Check, button->isChecked() ? 1.0 : 0.0, 0);
    }
  }
  applyTextStyle(widget);
}

// KDE paints this particular button itself, including the platform check icon.
// Keep its edit-mode behavior and paint the checked state with shared controls.
bool paintCheckedUrlNavigatorToggle(QObject *watched, const QPaintEvent *event) {
  if (!watched->inherits("KDEPrivate::KUrlNavigatorToggleButton")) {
    return false;
  }
  auto *button = qobject_cast<QPushButton *>(watched);
  if (!button || !button->isChecked() || !qobject_cast<ProxyStyle *>(button->style())) {
    return false;
  }

  QStyleOptionButton option;
  option.initFrom(button);
  QPainter painter(button);
  painter.setClipRegion(event->region());
  if (button->underMouse() || button->hasFocus() || button->isDown()) {
    if (button->isDown()) {
      option.state |= QStyle::State_Sunken;
    }
    button->style()->drawControl(QStyle::CE_PushButtonBevel, &option, &painter, button);
  }

  const int extent = std::min({scalePx(18), option.rect.width(), option.rect.height()});
  const QRect glyph = QStyle::alignedRect(option.direction, Qt::AlignCenter,
                                         QSize(extent, extent), option.rect);
  const ColorRole ink = button->isEnabled() ? ColorRole::AccentText : ColorRole::DimText;
  drawCheckMark(&painter, glyph, themeColor(ink), 1.0);
  return true;
}

class StyleEventFilter final : public QObject {
public:
  explicit StyleEventFilter(QApplication *application) : QObject(application) {}

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    switch (event->type()) {
    case QEvent::Paint:
      if (paintCheckedUrlNavigatorToggle(watched, static_cast<QPaintEvent *>(event))) {
        return true;
      }
      break;
    case QEvent::Polish:
      polishWidget(qobject_cast<QWidget *>(watched));
      break;
    case QEvent::StyleChange:
      applyTextStyle(qobject_cast<QWidget *>(watched));
      break;
    case QEvent::Enter:
      setHover(watched, 1.0);
      break;
    case QEvent::Leave:
    case QEvent::UngrabMouse:
      setHover(watched, 0.0);
      break;
    case QEvent::MouseButtonPress:
      setKeyboardFocusModality(false);
      setPress(watched, 1.0);
      break;
    case QEvent::MouseButtonRelease:
      setPress(watched, 0.0);
      break;
    case QEvent::FocusIn:
    case QEvent::FocusOut:
      if (auto *widget = qobject_cast<QWidget *>(watched)) {
        widget->update();
      }
      break;
    case QEvent::Show:
    case QEvent::Hide:
      // A combo box paints its field lighter while its list is open, and the
      // popup window's visibility is the only signal for that state.
      if (auto *popup = qobject_cast<QWidget *>(watched)) {
        if (popup->windowFlags().testFlag(Qt::Popup)) {
          if (event->type() == QEvent::Show && isComboPopupFrame(popup)) {
            if (auto *view = popup->findChild<QAbstractItemView *>()) {
              applyComboPopupPalette(view);
              view->setMouseTracking(true);
              if (view->viewport()) {
                view->viewport()->setAttribute(Qt::WA_Hover, true);
                view->viewport()->setMouseTracking(true);
              }
            }
          }
          for (QWidget *parent = popup->parentWidget(); parent; parent = parent->parentWidget()) {
            if (auto *combo = qobject_cast<QComboBox *>(parent)) {
              combo->update();
              break;
            }
          }
        }
      }
      break;
    case QEvent::Resize:
      // Setting a view's frame or variant after it was polished changes whether
      // a panel is behind the viewport.
      if (auto *widget = qobject_cast<QWidget *>(watched)) {
        if (qobject_cast<QAbstractScrollArea *>(widget)) {
          makeViewportTransparent(widget);
        }
      }
      break;
    case QEvent::KeyPress:
      if (isFocusKey(static_cast<QKeyEvent *>(event))) {
        setKeyboardFocusModality(true);
        if (QWidget *focus = QApplication::focusWidget()) {
          focus->update();
        }
      }
      break;
    case QEvent::DynamicPropertyChange: {
      auto *propertyEvent = static_cast<QDynamicPropertyChangeEvent *>(event);
      if (!isContractProperty(propertyEvent->propertyName())) {
        break;
      }
      auto *widget = qobject_cast<QWidget *>(watched);
      if (!widget) {
        break;
      }
      applyTextStyle(widget);
      if (propertyEvent->propertyName() == StyleProperties::Variant) {
        // A view that becomes a panel after it was polished needs its viewport
        // cleared so the new panel shows through it.
        polishContainerBackground(widget);
        makeViewportTransparent(widget);
        // Dense buttons and pane tabs take their type from the variant, and a
        // widget that becomes one after it was polished has the old font.
        applyThemedFonts(widget);
      }
      if (auto *edges = widget->findChild<QWidget *>(QStringLiteral("commonUiItemViewEdges"),
                                                    Qt::FindDirectChildrenOnly)) {
        edges->update();
      }
      widget->update();
      if (isGeometryProperty(propertyEvent->propertyName())) {
        // A property that changes a control's metrics has to invalidate the
        // hints Qt cached from the style (QPushButton keeps one), or a widget
        // measured before the change keeps its old height until something else
        // re-styles it. StyleChange is what resets those caches.
        QEvent styleChange(QEvent::StyleChange);
        QCoreApplication::sendEvent(widget, &styleChange);
        widget->updateGeometry();
      }
      break;
    }
    case QEvent::Wheel:
      return handleWheel(watched, static_cast<QWheelEvent *>(event));
    default:
      break;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  static bool isFocusKey(const QKeyEvent *key) {
    switch (key->key()) {
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_Left:
    case Qt::Key_Right:
      return true;
    default:
      return false;
    }
  }

  static void setHover(QObject *watched, qreal target) {
    if (QWidget *control = styleControlFor(watched)) {
      animateFrame(control, Frame::Hover, target, kHoverDurationMs);
    }
  }

  static void setPress(QObject *watched, qreal target) {
    QWidget *control = styleControlFor(watched);
    if (!control) {
      return;
    }
    // A button that opens a menu hands the press to the popup and never sees
    // the release, so a press animation would stay at 1.0 and leave the button
    // painted with the pressed fill until the window lost focus.
    if (target > 0.0) {
      QMenu *menu = nullptr;
      if (const auto *push = qobject_cast<const QPushButton *>(control)) {
        menu = push->menu();
      } else if (const auto *tool = qobject_cast<const QToolButton *>(control)) {
        menu = tool->menu();
      }
      if (menu) {
        return;
      }
    }
    animateFrame(control, Frame::Press, target, kPressDurationMs);
  }

  static void polishWidget(QWidget *widget) { polishStyleWidget(widget); }

  static bool handleWheel(QObject *watched, QWheelEvent *wheel) {
    if (!wheel) {
      return false;
    }

    if ((wheel->modifiers() & Qt::ShiftModifier) && wheel->angleDelta().x() == 0
        && wheel->pixelDelta().x() == 0) {
      QAbstractScrollArea *area = nullptr;
      for (QObject *current = watched; current; current = current->parent()) {
        if (auto *candidate = qobject_cast<QAbstractScrollArea *>(current)) {
          area = candidate;
          break;
        }
      }
      if (area && area->horizontalScrollBar()) {
        constexpr int kPixelsPerNotch = 60;
        int delta = wheel->pixelDelta().y();
        if (delta == 0) {
          delta = qRound(wheel->angleDelta().y() / 120.0 * kPixelsPerNotch);
        }
        QScrollBar *bar = area->horizontalScrollBar();
        if (delta != 0) {
          bar->setValue(bar->value() - delta);
        }
        // A shifted wheel must never scroll the list vertically, even when it
        // has no columns to walk.
        return true;
      }
    }

    QWidget *control = wheelValueControl(watched);
    if (!control || control->property(CommonUi::StyleProperties::AllowWheel).toBool()) {
      return false;
    }
    // An open popup is a list the user opened and may scroll with the wheel.
    if (auto *combo = qobject_cast<QComboBox *>(control)) {
      if (combo->view() && combo->view()->isVisible()) {
        return false;
      }
    }
    if (QAbstractScrollArea *area = enclosingScrollArea(control)) {
      QApplication::sendEvent(area->viewport(), wheel);
    }
    return true;
  }
};

}

void applyTextStyle(QWidget *widget) {
  if (!widget) {
    return;
  }
  TextStyleSpec spec{};
  const auto variant = styleVariant(widget);
  const bool hasTextStyle = readTextSpec(widget, &spec)
      || (qobject_cast<QLabel *>(widget) && variant && lookupLabelVariant(*variant, &spec));
  if (!hasTextStyle && qobject_cast<QMenu *>(widget)) {
    applyDefaultMenuFont(widget);
  }
  // An instance ink (a tag's own colour on its chip, the contrast ink of a score
  // disc) is not a role, so it is set explicitly and wins over one.
  const QColor instanceInk = widget->property(StyleProperties::Ink).value<QColor>();
  if (!hasTextStyle && !instanceInk.isValid()) {
    // Variant names are shared with buttons, so only labels may take the text
    // mapping: a `muted` or `error` button paints its own fill and ink.
    return;
  }

  QPalette palette = widget->palette();
  const QColor ink = instanceInk.isValid() ? instanceInk : themeColor(spec.role);
  palette.setColor(QPalette::WindowText, ink);
  palette.setColor(QPalette::Text, ink);
  widget->setPalette(palette);

  if (!hasTextStyle) {
    return;
  }
  QFont font = widget->font();
  const int pixelSize = fontPixelSizeForDelta(spec.sizeDelta);
  if (pixelSize > 0) {
    font.setPixelSize(pixelSize);
  }
  font.setBold(spec.bold);
  font.setItalic(spec.italic);
  if (widget->property(StyleProperties::Mono).toBool()) {
    // Ask the theme for the same family the code editor uses; a bare
    // "monospace" alias could resolve to a different font than the tokens say.
    font.setFamily(codeFontFamily());
    font.setStyleHint(QFont::Monospace);
  }
  widget->setFont(font);
}

void refreshWidgetAppearance(QWidget *widget) {
  if (!widget) {
    return;
  }
  // applyTheme() used to repeat this whole sequence for every widget. Keeping
  // one path means a theme reload driven by the style alone (a PySide6 process
  // that never calls applyTheme()) repaints exactly like a C++ app.
  if (const auto variant = styleVariant(widget)) {
    // Clear first: setStyleVariant() is a no-op when the value is unchanged.
    clearStyleVariant(widget);
    setStyleVariant(widget, *variant);
  }
  polishStyleWidget(widget);
  // A snippet keeps the token source it was expanded from, so the new palette
  // has to be expanded into it again instead of leaving the old colours in the
  // widget's own stylesheet.
  const QString customQss = widget->property(StyleProperties::ThemeQss).toString();
  if (!customQss.isEmpty()) {
    widget->setStyleSheet(themedQss(customQss));
  } else if (const QString *source = themedStylesheetSource(widget->styleSheet())) {
    widget->setStyleSheet(themedQss(*source));
  }
  if (widget->property(StyleProperties::TableStyle).toBool()) {
    if (auto *table = qobject_cast<QTableView *>(widget)) {
      applyTableStyle(table, widget->property(StyleProperties::TableFontPointSize).toDouble());
    }
  }
}

void installEventFilters(QApplication *application, ProxyStyle *style) {
  Q_UNUSED(style);
  if (!application) {
    return;
  }
  if (application->property(StyleProperties::StyleEventFilterInstalled).toBool()) {
    return;
  }
  application->setProperty(StyleProperties::StyleEventFilterInstalled, true);
  application->installEventFilter(new StyleEventFilter(application));
  // Widgets built before the filter existed are already past their Polish.
  for (QWidget *widget : QApplication::allWidgets()) {
    if (isAnimatedControl(widget)) {
      widget->setAttribute(Qt::WA_Hover, true);
    }
    if (QWidget *control = wheelValueControl(widget)) {
      if (control == widget && control->focusPolicy() == Qt::WheelFocus &&
          !control->property(CommonUi::StyleProperties::AllowWheel).toBool()) {
        control->setFocusPolicy(Qt::StrongFocus);
      }
    }
    applyTextStyle(widget);
  }
}

}
}
