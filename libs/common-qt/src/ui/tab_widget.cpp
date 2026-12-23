#include "common-qt/tab_widget.h"

#include "common-qt/design_tokens.h"
#include "common-qt/icons.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>
#include <QEvent>
#include <QPaintEvent>
#include <QStyleOptionTab>

namespace CommonUi {
namespace {

constexpr qreal kPaneBorderRadius = DesignTokens::Tabs::PaneRadius;

/// Side padding of a tab, part of TabBar::tabSizeHint below. The style draws
/// the label centred in the tab, so these only have to guarantee it room.
constexpr int kTabPaddingLeft = DesignTokens::Tabs::PaddingLeft;
constexpr int kTabPaddingRight = DesignTokens::Tabs::PaddingRight;
constexpr int kCloseButtonSize = DesignTokens::Tabs::CloseButtonSize;
/// Breathing room between the close glyph and the tab's right border.
constexpr int kCloseButtonMargin = DesignTokens::Tabs::CloseButtonMargin;
/// What the close button reserves on the right side of the tab.
constexpr int kCloseButtonSlot = kCloseButtonSize + kCloseButtonMargin;
constexpr int kLabelSlack = DesignTokens::Spacing::Space8;
constexpr int kAddButtonSize = DesignTokens::Tabs::AddButtonSize;
constexpr int kAddButtonGap = DesignTokens::Tabs::AddButtonGap;

class TabPaneBorderOverlay final : public QWidget {
public:
  explicit TabPaneBorderOverlay(TabWidget *tabs) : QWidget(tabs), m_tabs(tabs) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_TranslucentBackground);
    setFocusPolicy(Qt::NoFocus);
    m_tabs->installEventFilter(this);
  }

  void syncStacking() {
    if (geometry() != m_tabs->rect()) {
      setGeometry(m_tabs->rect());
    }
    raise();
    if (TabBar *bar = m_tabs->tabBar()) {
      bar->raise();
    }
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    // The overlay tracks geometry here so painting never schedules its own repaint.
    if (watched == m_tabs && event->type() == QEvent::Resize) {
      syncStacking();
    }
    return QWidget::eventFilter(watched, event);
  }

  void paintEvent(QPaintEvent *) override {
    if (!m_tabs->paneBorderVisible()) {
      return;
    }

    TabBar *bar = m_tabs->tabBar();
    const int top = bar ? bar->geometry().bottom() : 0;
    const QRect pane(0, top, width(), height() - top);
    if (pane.isEmpty()) {
      return;
    }

    const QRect activeTab = bar ? bar->tabRect(m_tabs->currentIndex()) : QRect();
    const bool tabAtLeftEdge = activeTab.isValid() &&
                               bar->mapTo(m_tabs, activeTab.topLeft()).x() <= 0;
    const QRectF frame = QRectF(pane).adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal radius = kPaneBorderRadius;
    const qreal controlOffset = radius * 0.5522847498;

    // This open path leaves the top edge to the tab bar, which paints after
    // the page contents and can keep its opening under the selected tab.
    QPainterPath border;
    border.moveTo(frame.right() - radius, frame.top());
    border.cubicTo(frame.right() - radius + controlOffset, frame.top(), frame.right(),
                   frame.top() + radius - controlOffset, frame.right(), frame.top() + radius);
    border.lineTo(frame.right(), frame.bottom() - radius);
    border.cubicTo(frame.right(), frame.bottom() - radius + controlOffset,
                   frame.right() - radius + controlOffset, frame.bottom(),
                   frame.right() - radius, frame.bottom());
    border.lineTo(frame.left() + radius, frame.bottom());
    border.cubicTo(frame.left() + radius - controlOffset, frame.bottom(), frame.left(),
                   frame.bottom() - radius + controlOffset, frame.left(),
                   frame.bottom() - radius);
    border.lineTo(frame.left(), tabAtLeftEdge ? frame.top() : frame.top() + radius);
    if (!tabAtLeftEdge) {
      border.cubicTo(frame.left(), frame.top() + radius - controlOffset,
                     frame.left() + radius - controlOffset, frame.top(),
                     frame.left() + radius, frame.top());
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(themeColor(ColorRole::PaneTabBorder), 1.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(border);
  }

private:
  TabWidget *m_tabs;
};

}
TabBar::TabBar(QWidget *parent) : QTabBar(parent) {
  // The pane tab skin lives in the style (`pane` tab variant): the bar above a
  // framed page, with the selected tab opening into it. Scoped to the bar, not
  // the TabWidget: the selected tab's border has to join the pane frame at
  // exact pixels, and a rule set on the page container would wrap every widget
  // inside the tab.
  setStyleVariant(this, StyleVariant::Pane);
  setDrawBase(false);
  setExpanding(false);
  setElideMode(Qt::ElideRight);
  setUsesScrollButtons(true);
  // The native style underlines a tab title while the bar has focus; tabs are
  // switched by clicking or Ctrl+Tab, so the bar does not need focus at all.
  setFocusPolicy(Qt::NoFocus);

  m_addButton = new QToolButton(this);
  m_addButton->setObjectName(QStringLiteral("tabAddButton"));
  const int addSize = scalePx(kAddButtonSize);
  m_addButton->setFixedSize(addSize, addSize);
  // A small box on the bar: the shared `muted` control is the surface fill and
  // hairline the `tabAddButton` rule used to spell out.
  setStyleVariant(m_addButton, StyleVariant::Muted);
  m_addButton->setIcon(Icons::plus());
  m_addButton->setIconSize(QSize(DesignTokens::Tabs::AddButtonIconSize,
                                 DesignTokens::Tabs::AddButtonIconSize));
  m_addButton->setToolTip(tr("Open another tab"));
  m_addButton->setCursor(Qt::PointingHandCursor);
  m_addButton->setFocusPolicy(Qt::NoFocus);
  m_addButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
  m_addButton->hide();
  connect(m_addButton, &QToolButton::clicked, this, &TabBar::addTabRequested);
}

QSize TabBar::tabSizeHint(int index) const {
  QSize size = QTabBar::tabSizeHint(index);
  // The label is drawn in what the stylesheet padding and the right-side button
  // leave over, while the style's size hint already spends part of that on the
  // same padding. A tab sized only by its contents therefore elides short names
  // ("repo-a" came out as "repo…"), so ask for the label plus the padding, the
  // close-button slot and a little slack.
  constexpr int kMaxVisibleChars = 21;
  const QString title = tabText(index);
  const QString visible = title.size() > kMaxVisibleChars ? title.left(kMaxVisibleChars) + QChar(0x2026) : title;
  const int required = fontMetrics().horizontalAdvance(visible) + kTabPaddingLeft +
                       kTabPaddingRight + (m_closeButtonsVisible ? kCloseButtonSlot : 0) +
                       kLabelSlack;
  // QTabBar's size hint uses the full title, even though initStyleOption()
  // elides it for painting. Keep the width tied to the same capped label so a
  // newly added tab for a long repository path cannot grow beyond 21 chars.
  size.setWidth(required);
  return size;
}

QSize TabBar::minimumTabSizeHint(int index) const {
  return tabSizeHint(index);
}

void TabBar::initStyleOption(QStyleOptionTab *option, int index) const {
  QTabBar::initStyleOption(option, index);
  constexpr int kMaxVisibleChars = 21;
  if (option->text.size() > kMaxVisibleChars) {
    option->text = option->text.left(kMaxVisibleChars) + QChar(0x2026);
  }
}

void TabBar::paintEvent(QPaintEvent *event) {
  QTabBar::paintEvent(event);

  const QRect activeTab = tabRect(currentIndex());
  const int tabGap = tabBarGap();
  QPainter painter(this);
  if (activeTab.isValid()) {
    // Open the selected tab into the pane: clear the rows below it to the pane
    // colour, so its bottom border does not cut across the opening.
    painter.fillRect(
        QRect(activeTab.left() + 1, activeTab.bottom() - 1, activeTab.width() - 2, 3),
        themeColor(ColorRole::WindowBackground));
  }

  if (!parentWidget() || !parentWidget()->property(CommonUi::StyleProperties::PaneBorderVisible).toBool()) {
    return;
  }

  const QColor border = themeColor(ColorRole::PaneTabBorder);
  const int bottom = height() - 1;
  const int radius = qRound(kPaneBorderRadius);
  const int rightEnd = width() - 1 - radius;
  if (activeTab.isValid()) {
    // Continue the selected tab's side borders to the pane frame.
    const int right = activeTab.right() - tabGap;
    const int firstRow = qMin(activeTab.bottom() - 1, bottom);
    if (activeTab.left() <= 0) {
      painter.fillRect(QRect(activeTab.left(), firstRow, 1, bottom - firstRow + 1), border);
    }
    painter.fillRect(QRect(right, firstRow, 1, bottom - firstRow + 1), border);
    painter.fillRect(QRect(right, bottom, tabGap + 1, 1), border);
  }

  // Redraw the pane's top edge after the tab style so inactive tabs cannot
  // leave their own bottom border stacked over it.
  const int leftStart = activeTab.isValid() && activeTab.left() <= 0 ? 0 : radius;
  const int openLeft = activeTab.isValid() ? activeTab.left() : leftStart;
  const int openRight = activeTab.isValid() ? activeTab.right() - tabGap : leftStart - 1;
  painter.fillRect(QRect(leftStart, bottom, qMax(0, openLeft - leftStart), 1), border);
  painter.fillRect(QRect(openRight + 1, bottom, qMax(0, rightEnd - openRight), 1), border);
}

void TabBar::tabInserted(int index) {
  QTabBar::tabInserted(index);
  if (m_closeButtonsVisible) {
    attachCloseButton(index);
  }
  layoutAddButton();
}

void TabBar::tabRemoved(int index) {
  QTabBar::tabRemoved(index);
  layoutAddButton();
}

void TabBar::tabLayoutChange() {
  QTabBar::tabLayoutChange();
  layoutAddButton();
}

void TabBar::resizeEvent(QResizeEvent *event) {
  QTabBar::resizeEvent(event);
  layoutAddButton();
}

void TabBar::setCloseButtonsVisible(bool visible) {
  if (m_closeButtonsVisible == visible) {
    return;
  }
  m_closeButtonsVisible = visible;
  for (int index = 0; index < count(); ++index) {
    if (visible) {
      attachCloseButton(index);
    } else {
      detachCloseButton(index);
    }
  }
  // The slot the button occupies is part of every tab's size hint.
  updateGeometry();
  update();
}

void TabBar::attachCloseButton(int index) {
  if (index < 0 || index >= count() || tabButton(index, QTabBar::RightSide)) {
    return;
  }

  auto *container = new QWidget;
  auto *layout = new QHBoxLayout(container);
  layout->setContentsMargins(0, 0, kCloseButtonMargin, 0);
  layout->setSpacing(0);

  auto *close = new QToolButton(container);
  close->setObjectName(QStringLiteral("tabCloseButton"));
  close->setIcon(Icons::themeIcon({QStringLiteral("window-close"), QStringLiteral("dialog-close")},
                                  QStyle::SP_DialogCloseButton));
  close->setIconSize(QSize(14, 14));
  close->setToolTip(tr("Close this tab"));
  close->setCursor(Qt::PointingHandCursor);
  // Keep the icon quiet on hover; closing a tab does not need a button fill.
  setStyleVariant(close, StyleVariant::Flat);
  close->setAutoRaise(true);
  close->setToolButtonStyle(Qt::ToolButtonIconOnly);
  close->setFocusPolicy(Qt::NoFocus);
  close->setFixedSize(kCloseButtonSize, kCloseButtonSize);
  setInstanceColors(close, QColor(), QColor(), themeColor(ColorRole::DimText));
  layout->addWidget(close);

  connect(close, &QToolButton::clicked, this, [this, container]() {
    const int tabIndex = indexOfCloseButton(container);
    if (tabIndex >= 0) {
      emit tabCloseRequested(tabIndex);
    }
  });

  setTabButton(index, QTabBar::RightSide, container);
}

void TabBar::detachCloseButton(int index) {
  if (index < 0 || index >= count() || !tabButton(index, QTabBar::RightSide)) {
    return;
  }
  // QTabBar owns tab buttons and deletes the widget it replaces.
  setTabButton(index, QTabBar::RightSide, nullptr);
}

int TabBar::indexOfCloseButton(const QWidget *button) const {
  for (int index = 0; index < count(); ++index) {
    if (tabButton(index, QTabBar::RightSide) == button) {
      return index;
    }
  }
  return -1;
}

void TabBar::setAddTabButtonVisible(bool visible) {
  if (!m_addButton) {
    return;
  }
  m_addButton->setVisible(visible);
  if (visible) {
    layoutAddButton();
  }
}

bool TabBar::addTabButtonVisible() const {
  return m_addButton && !m_addButton->isHidden();
}

QRect TabBar::addTabButtonRect() const {
  if (!m_addButton || m_addButton->isHidden()) {
    return {};
  }
  return m_addButton->geometry();
}

void TabBar::layoutAddButton() {
  if (!m_addButton) {
    return;
  }

  int left = kAddButtonGap;
  if (count() > 0) {
    const QRect last = tabRect(count() - 1);
    if (last.isValid()) {
      left = last.right() + kAddButtonGap;
    }
  }
  for (const auto *button : findChildren<QToolButton *>(QString(), Qt::FindDirectChildrenOnly)) {
    if (button != m_addButton && button->isVisible()) {
      left = qMin(left, button->geometry().left() - kAddButtonGap - m_addButton->width());
    }
  }
  left = qMax(0, left);
  const int top = (height() - m_addButton->height()) / 2;
  m_addButton->move(left, top);
}

TabWidget::TabWidget(QWidget *parent) : QTabWidget(parent) {
  setProperty(CommonUi::StyleProperties::TabWidget, true);
  setTabBar(new TabBar(this));
  // QTabWidget otherwise forwards focus to the bar, which brings back the
  // native style's focused-tab underline.
  setFocusProxy(nullptr);
  setProperty(CommonUi::StyleProperties::PaneBorderVisible, m_paneBorderVisible);
  setDocumentMode(true);

  auto *paneBorderOverlay = new TabPaneBorderOverlay(this);
  paneBorderOverlay->setObjectName(QStringLiteral("paneBorderOverlay"));
  paneBorderOverlay->syncStacking();
  connect(this, &QTabWidget::currentChanged, paneBorderOverlay, [paneBorderOverlay] {
    paneBorderOverlay->syncStacking();
    paneBorderOverlay->update();
  });

  connect(tabBar(), &TabBar::addTabRequested, this, &TabWidget::addTabRequested);
  // QTabWidget only relays the bar's close requests itself when it owns the
  // close buttons (setTabsClosable). Our bar owns them, so relay explicitly.
  connect(tabBar(), &QTabBar::tabCloseRequested, this, &QTabWidget::tabCloseRequested);
}

void TabWidget::setPaneHorizontalInset(int inset) {
  setProperty(StyleProperties::PaneHorizontalInset, qMax(0, inset));
}

TabBar *TabWidget::tabBar() const {
  return qobject_cast<TabBar *>(QTabWidget::tabBar());
}

void TabWidget::setDocumentMode(bool enabled) {
  QTabWidget::setDocumentMode(enabled);
  if (TabBar *bar = tabBar()) {
    bar->setDrawBase(false);
  }
}

void TabWidget::setCloseButtonsVisible(bool visible) {
  m_closeButtonsVisible = visible;
  if (TabBar *bar = tabBar()) {
    bar->setCloseButtonsVisible(visible);
  }
}

void TabWidget::setAddTabButtonVisible(bool visible) {
  m_addTabButtonVisible = visible;
  if (TabBar *bar = tabBar()) {
    bar->setAddTabButtonVisible(visible);
  }
}

QRect TabWidget::newTabButtonRect() const {
  TabBar *bar = tabBar();
  if (!bar) {
    return {};
  }
  const QRect local = bar->addTabButtonRect();
  if (!local.isValid()) {
    return {};
  }
  return QRect(bar->mapTo(this, local.topLeft()), local.size());
}

void TabWidget::paintEvent(QPaintEvent *event) {
  QTabWidget::paintEvent(event);

  // Starting the frame on the tab bar's bottom row puts the pane's top edge
  // on the selected tab's border pixel, so the two read as one outline.
  const int top = QTabWidget::tabBar() ? QTabWidget::tabBar()->geometry().bottom() : 0;
  const QRect pane(0, top, width(), height() - top);
  if (pane.isEmpty()) {
    return;
  }

  constexpr qreal kRadius = kPaneBorderRadius;
  QTabBar *bar = QTabWidget::tabBar();
  const QRect activeTab = bar ? bar->tabRect(currentIndex()) : QRect();
  const bool tabAtLeftEdge = activeTab.isValid() &&
                             bar->mapTo(this, activeTab.topLeft()).x() <= 0;

  const QRectF frame = QRectF(pane).adjusted(0.5, 0.5, -0.5, -0.5);
  const qreal controlOffset = kRadius * 0.5522847498;
  // The selected first tab supplies the square top-left join. Otherwise the
  // panel outline rounds that corner too.
  QPainterPath outline;
  if (tabAtLeftEdge) {
    outline.moveTo(frame.topLeft());
  } else {
    outline.moveTo(frame.left() + kRadius, frame.top());
  }
  outline.lineTo(frame.right() - kRadius, frame.top());
  outline.cubicTo(frame.right() - kRadius + controlOffset, frame.top(), frame.right(),
                  frame.top() + kRadius - controlOffset, frame.right(), frame.top() + kRadius);
  outline.lineTo(frame.right(), frame.bottom() - kRadius);
  outline.cubicTo(frame.right(), frame.bottom() - kRadius + controlOffset,
                  frame.right() - kRadius + controlOffset, frame.bottom(),
                  frame.right() - kRadius, frame.bottom());
  outline.lineTo(frame.left() + kRadius, frame.bottom());
  outline.cubicTo(frame.left() + kRadius - controlOffset, frame.bottom(), frame.left(),
                  frame.bottom() - kRadius + controlOffset, frame.left(),
                  frame.bottom() - kRadius);
  outline.lineTo(frame.left(), tabAtLeftEdge ? frame.top() : frame.top() + kRadius);
  if (!tabAtLeftEdge) {
    outline.cubicTo(frame.left(), frame.top() + kRadius - controlOffset,
                    frame.left() + kRadius - controlOffset, frame.top(),
                    frame.left() + kRadius, frame.top());
  }
  outline.closeSubpath();

  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.fillPath(outline, themeColor(ColorRole::WindowBackground));
}

void TabWidget::keyPressEvent(QKeyEvent *event) {
  // The bar never takes focus, so the widget itself keeps what QTabBar would
  // have done there: Left/Right walk the tabs and wrap at either end.
  const int tabCount = count();
  if (hasFocus() && tabCount > 1 &&
      (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right)) {
    const int step = event->key() == Qt::Key_Right ? 1 : -1;
    setCurrentIndex((currentIndex() + step + tabCount) % tabCount);
    event->accept();
    return;
  }
  QTabWidget::keyPressEvent(event);
}

void TabWidget::setPaneBorderVisible(bool visible) {
  if (m_paneBorderVisible == visible) {
    return;
  }
  m_paneBorderVisible = visible;
  setProperty(CommonUi::StyleProperties::PaneBorderVisible, visible);
  style()->unpolish(this);
  style()->polish(this);
  if (QWidget *overlay = findChild<QWidget *>(QStringLiteral("paneBorderOverlay"))) {
    overlay->update();
  }
  update();
}

}
