#include "common-qt/inset_panel.h"

#include "common-qt/design_tokens.h"
#include "common-qt/theme.h"

#include <QHBoxLayout>
#include <QSizePolicy>

#include <algorithm>

namespace CommonUi {

InsetPanel::InsetPanel(QWidget *parent) : QFrame(parent) {
  setStyleVariant(this, StyleVariant::Panel);

  m_contentLayout = new QHBoxLayout(this);
  const int horizontalInset = scalePx(DesignTokens::Card::FooterPaddingX);
  const int verticalInset = scalePx(DesignTokens::Card::FooterPaddingY);
  m_contentLayout->setContentsMargins(horizontalInset, verticalInset, horizontalInset,
                                      verticalInset);
  m_contentLayout->setSpacing(scalePx(DesignTokens::Card::FooterSpacing));

  // Keep the text-and-slider panels and panels with a compact action on one
  // common row height, even when one happens to contain a SmallButton.
  const int panelHeight = std::max(smallControlHeight(),
                                   themeFontPixelSize() + 2 * verticalInset);
  setFixedHeight(panelHeight);
}

QFrame *InsetPanel::addDivider() {
  auto *divider = new QFrame(this);
  setStyleVariant(divider, StyleVariant::Divider);
  divider->setFixedWidth(scalePx(1));
  divider->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
  m_contentLayout->addWidget(divider);
  return divider;
}

} // namespace CommonUi
