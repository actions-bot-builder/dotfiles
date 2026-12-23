#include "common-qt/badge_button.h"

#include <common-qt/style_contract.h>
#include <common-qt/design_tokens.h>
#include <common-qt/theme.h>

#include <QPainter>

namespace CommonUi {

BadgeButton::BadgeButton(const QString &text, QWidget *parent) : SmallButton(text, parent) {}

void BadgeButton::setChangesPending(bool pending) {
  if (m_pending == pending) {
    return;
  }
  m_pending = pending;
  // The shared style re-inks the label and a one-colour glyph from this
  // property, so the source assets stay untouched and a theme change still
  // repaints the button.
  setProperty(StyleProperties::Ink,
              pending ? QVariant(themeColor(ColorRole::Error)) : QVariant());
  update();
}

void BadgeButton::paintEvent(QPaintEvent *event) {
  SmallButton::paintEvent(event);
  if (!m_pending) {
    return;
  }

  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(Qt::NoPen);
  painter.setBrush(themeColor(ColorRole::Error));

  const int inset = scalePx(DesignTokens::Button::ChangeIndicatorInset);
  const int diameter = scalePx(DesignTokens::Button::ChangeIndicatorSize);
  painter.drawEllipse(QRect(width() - inset - diameter, height() - inset - diameter, diameter,
                            diameter));
}

} // namespace CommonUi
