#include "common-qt/panel.h"

#include "common-qt/theme.h"

#include <QVBoxLayout>

namespace CommonUi {

Panel::Panel(QWidget *parent) : QFrame(parent) {
  setStyleVariant(this, StyleVariant::Panel);
  m_contentLayout = new QVBoxLayout(this);
  m_contentLayout->setContentsMargins(0, 0, 0, 0);
  m_contentLayout->setSpacing(0);
}

} // namespace CommonUi
