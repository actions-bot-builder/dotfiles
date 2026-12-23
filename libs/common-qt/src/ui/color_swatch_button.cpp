#include "common-qt/color_swatch_button.h"

#include "common-qt/color_picker.h"
#include "common-qt/color_utils.h"
#include "common-qt/theme.h"

namespace CommonUi {

ColorSwatchButton::ColorSwatchButton(QWidget *parent) : QPushButton(parent) {
  setCursor(Qt::PointingHandCursor);
  connect(this, &QPushButton::clicked, this, &ColorSwatchButton::pickColor);
  refresh();
}

ColorSwatchButton::ColorSwatchButton(const QString &text, QWidget *parent)
    : QPushButton(text, parent), m_label(text) {
  setCursor(Qt::PointingHandCursor);
  connect(this, &QPushButton::clicked, this, &ColorSwatchButton::pickColor);
  refresh();
}

void ColorSwatchButton::setColor(const QColor &color) {
  if (color == m_color) {
    return;
  }
  m_color = color;
  refresh();
}

void ColorSwatchButton::setShowColorText(bool show) {
  if (m_showColorText == show) {
    return;
  }
  m_showColorText = show;
  refresh();
}

void ColorSwatchButton::pickColor() {
  const QColor initial = m_color.isValid() ? m_color : QColor(Qt::white);
  const QColor chosen =
      ColorPicker::pick(initial, this, {.title = m_pickerTitle, .showAlpha = m_showAlpha});
  if (!chosen.isValid() || chosen == m_color) {
    return;
  }
  m_color = chosen;
  refresh();
  emit colorChanged(chosen);
}

void ColorSwatchButton::refresh() {
  if (!m_color.isValid()) {
    setText(m_showColorText ? QString() : m_label);
    // No colour to show: back to the empty-swatch variant, with no instance
    // fill left over from the previous pick.
    setInstanceColors(this, QColor());
    setStyleVariant(this, StyleVariant::ColorPickerEmpty);
    return;
  }

  clearStyleVariant(this);
  setText(m_showColorText ? ColorUtils::toHexString(m_color) : m_label);
  // The picked colour is data, so it fills the button through the instance
  // contract: the style still owns the hairline, radius and hover lift, and the
  // label is inked for contrast against the swatch.
  setInstanceColors(this, m_color, themeColor(ColorRole::Border), contrastTextColor(m_color));
}

}