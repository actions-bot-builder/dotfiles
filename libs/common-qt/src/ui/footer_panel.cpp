#include "common-qt/footer_panel.h"

#include "common-qt/design_tokens.h"
#include "common-qt/theme.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLayout>
#include <QObject>
#include <QSizePolicy>
#include <QTimer>
#include <QWidget>

#include <algorithm>

namespace CommonUi {
namespace {

bool hasVisibleWidget(const QLayout *layout, const QWidget *visibleTo) {
  if (!layout) {
    return false;
  }
  for (int i = 0; i < layout->count(); ++i) {
    QLayoutItem *item = layout->itemAt(i);
    if (QWidget *widget = item->widget(); widget && widget->isVisibleTo(visibleTo)) {
      return true;
    }
    if (hasVisibleWidget(item->layout(), visibleTo)) {
      return true;
    }
  }
  return false;
}

void installVisibilityEventFilters(QLayout *layout, QObject *filter) {
  if (!layout) {
    return;
  }
  for (int i = 0; i < layout->count(); ++i) {
    QLayoutItem *item = layout->itemAt(i);
    if (QWidget *widget = item->widget()) {
      widget->installEventFilter(filter);
    }
    installVisibilityEventFilters(item->layout(), filter);
  }
}

class FooterPanelVisibilityController final : public QObject {
public:
  explicit FooterPanelVisibilityController(FooterPanel *panel) : QObject(panel), m_panel(panel) {
    m_panel->installEventFilter(this);
    updateVisibility();
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    const QEvent::Type type = event->type();
    const bool panelLayoutChanged =
        watched == m_panel && (type == QEvent::ChildAdded || type == QEvent::ChildRemoved ||
                               type == QEvent::LayoutRequest || type == QEvent::Show ||
                               type == QEvent::Hide || type == QEvent::ParentChange);
    const bool contentVisibilityChanged =
        watched != m_panel && (type == QEvent::Show || type == QEvent::Hide ||
                               type == QEvent::ParentChange);
    if (panelLayoutChanged || contentVisibilityChanged) {
      scheduleVisibilityUpdate();
    }
    return QObject::eventFilter(watched, event);
  }

private:
  void scheduleVisibilityUpdate() {
    if (m_visibilityUpdateQueued) {
      return;
    }
    m_visibilityUpdateQueued = true;
    QTimer::singleShot(0, this, [this]() {
      m_visibilityUpdateQueued = false;
      updateVisibility();
    });
  }

  void updateVisibility() {
    installVisibilityEventFilters(m_panel->leftLayout(), this);
    installVisibilityEventFilters(m_panel->rightLayout(), this);
    const bool hasContent = hasVisibleWidget(m_panel->leftLayout(), m_panel) ||
                            hasVisibleWidget(m_panel->rightLayout(), m_panel);
    if (m_panel->isHidden() != !hasContent) {
      m_panel->setVisible(hasContent);
    }
  }

  FooterPanel *m_panel = nullptr;
  bool m_visibilityUpdateQueued = false;
};

} // namespace

FooterPanel::FooterPanel(QWidget *parent) : QFrame(parent) {
  setStyleVariant(this, StyleVariant::Panel);

  auto *layout = new QHBoxLayout(this);
  const int horizontalInset = scalePx(DesignTokens::Card::FooterPaddingX);
  const int verticalInset = scalePx(DesignTokens::Card::FooterPaddingY);
  layout->setContentsMargins(horizontalInset, verticalInset, horizontalInset,
                             verticalInset);
  layout->setSpacing(0);

  m_leftLayout = new QHBoxLayout();
  m_leftLayout->setContentsMargins(0, 0, 0, 0);
  m_leftLayout->setSpacing(scalePx(DesignTokens::Card::FooterSpacing));

  m_rightLayout = new QHBoxLayout();
  m_rightLayout->setContentsMargins(0, 0, 0, 0);
  m_rightLayout->setSpacing(scalePx(DesignTokens::Card::FooterSpacing));

  layout->addLayout(m_leftLayout);
  layout->addStretch(1);
  layout->addLayout(m_rightLayout);

  const int panelHeight =
      std::max(smallControlHeight(), themeFontPixelSize() + 2 * verticalInset);
  setFixedHeight(panelHeight);
  new FooterPanelVisibilityController(this);
}

QFrame *FooterPanel::addLeftDivider() { return addDivider(m_leftLayout); }

QFrame *FooterPanel::addRightDivider() { return addDivider(m_rightLayout); }

QFrame *FooterPanel::addDivider(QHBoxLayout *layout) {
  if (!layout) {
    return nullptr;
  }
  auto *divider = new QFrame(this);
  setStyleVariant(divider, StyleVariant::Divider);
  divider->setFixedWidth(scalePx(1));
  divider->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
  layout->addWidget(divider);
  return divider;
}

} // namespace CommonUi
