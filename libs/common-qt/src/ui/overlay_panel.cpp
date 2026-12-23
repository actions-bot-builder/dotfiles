#include <common-qt/overlay_panel.h>

#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QHideEvent>
#include <QPainter>

#include "style/style_private.h"

namespace CommonUi {

namespace {
constexpr int kMinPanelWidth = 560;
constexpr int kMinPanelHeight = 400;
constexpr int kMaxPanelWidth = 1100;
constexpr int kMaxPanelHeight = 820;
}
OverlayPanel::OverlayPanel(QWidget *parentWindow) : QWidget(parentWindow), m_parentWindow(parentWindow) {
  setAttribute(Qt::WA_StyledBackground, false);
  // Painted into the host's own surface, above its siblings by raise(): a
  // native child gets a QWindow of its own, and the frameless translucent host
  // keeps that surface's damage and pointer routing after the overlay is
  // hidden, leaving the frame's shadow broken and the window unresponsive.
  setFocusPolicy(Qt::StrongFocus);

  m_panel = new QWidget(this);
  m_panel->setObjectName(QStringLiteral("overlayPanelBody"));
  m_panel->setAttribute(Qt::WA_NoMousePropagation, true);
  m_panel->installEventFilter(this);

  m_panelLayout = new QVBoxLayout(m_panel);
  m_panelLayout->setContentsMargins(10, 8, 10, 8);
  m_panelLayout->setSpacing(6);

  auto *headerRow = new QHBoxLayout();
  headerRow->setSpacing(8);
  m_header = new QLabel(m_panel);
  m_header->setObjectName(QStringLiteral("overlayPanelHeader"));
  setTextStyle(m_header, TextStyles::SectionWide);
  headerRow->addWidget(m_header, 1);

  auto *closeButton = new QPushButton(m_panel);
  closeButton->setObjectName(QStringLiteral("overlayPanelClose"));
  closeButton->setIcon(QIcon::fromTheme(QStringLiteral("window-close")));
  closeButton->setFlat(true);
  closeButton->setToolTip(QStringLiteral("Close"));
  closeButton->setCursor(Qt::PointingHandCursor);
  connect(closeButton, &QPushButton::clicked, this, &QWidget::hide);
  headerRow->addWidget(closeButton, 0, Qt::AlignTop);
  m_panelLayout->addLayout(headerRow);

  if (m_parentWindow) {
    m_parentWindow->installEventFilter(this);
  }
  hide();
}

void OverlayPanel::setHeaderText(const QString &text) { m_header->setText(text); }

void OverlayPanel::showOver(QWidget *content, const QString &headerText) {
  if (content && content != m_content) {
    m_content = content;
    m_panelLayout->addWidget(content, 1);
  }
  showOver(headerText);
}

void OverlayPanel::showOver(const QString &headerText) {
  if (!m_parentWindow) {
    return;
  }
  if (!headerText.isEmpty()) {
    m_header->setText(headerText);
  }

  // Cover the whole host window, but never end up smaller than the panel: a
  // host that has not been laid out yet would otherwise clip it away.
  QRect hostRect = m_parentWindow->rect();
  hostRect.setSize(hostRect.size().expandedTo(QSize(kMinPanelWidth, kMinPanelHeight)));
  setGeometry(hostRect);
  layoutPanel();
  show();
  raise();
  setFocus(Qt::OtherFocusReason);
}

bool OverlayPanel::closePopup() {
  if (!isVisible()) {
    return false;
  }
  hide();
  return true;
}

void OverlayPanel::layoutPanel() {
  if (!m_panel) {
    return;
  }
  const int panelWidth = qBound(kMinPanelWidth, static_cast<int>(width() * 0.7), kMaxPanelWidth);
  const int panelHeight =
      qBound(kMinPanelHeight, static_cast<int>(height() * 0.78), kMaxPanelHeight);
  m_panel->setGeometry((width() - panelWidth) / 2, (height() - panelHeight) / 2, panelWidth,
                       panelHeight);
  m_panel->raise();
}

void OverlayPanel::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.fillRect(rect(), QColor(0, 0, 0, 170));
}

void OverlayPanel::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Escape) {
    hide();
    return;
  }
  QWidget::keyPressEvent(event);
}

void OverlayPanel::mousePressEvent(QMouseEvent *event) {
  // Any press on the dimmed area dismisses the overlay; the panel swallows its
  // own clicks before they reach this handler.
  event->accept();
  hide();
}

void OverlayPanel::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  layoutPanel();
}

void OverlayPanel::hideEvent(QHideEvent *event) {
  QWidget::hideEvent(event);
  emit closed();
}

bool OverlayPanel::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_panel && event->type() == QEvent::Paint) {
    QPainter painter(m_panel);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF body = QRectF(m_panel->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal radius = scalePx(currentThemeConfig().cornerRadiusPx + 1);
    painter.setPen(Qt::NoPen);
    painter.setBrush(themeColor(ColorRole::Surface));
    painter.drawRoundedRect(body, radius, radius);
    StylePrivate::drawInsetShadow(&painter, body, radius);
    return true;
  }
  if (watched == m_parentWindow) {
    if (event->type() == QEvent::Resize) {
      setGeometry(m_parentWindow->rect());
      layoutPanel();
    } else if (event->type() == QEvent::Hide) {
      hide();
    }
  }
  return QWidget::eventFilter(watched, event);
}

}
