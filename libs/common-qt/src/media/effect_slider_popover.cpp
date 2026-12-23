#include "common-qt/effect_slider_popover.h"

#include "common-qt/theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QSlider>

namespace CommonUi {

namespace {

QString percentageText(int value, bool signedValue) {
  if (signedValue && value > 0) {
    return QStringLiteral("+%1%").arg(value);
  }
  return QStringLiteral("%1%").arg(value);
}

} // namespace

EffectSliderPopover::EffectSliderPopover(int minimum, int maximum, bool signedValue,
                                         QWidget *parent)
    : PopoverCard(parent), m_signedValue(signedValue) {
  setAttribute(Qt::WA_DeleteOnClose);
  setFixedWidth(180);
  setFixedHeight(48);

  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(10, 8, 10, 8);
  layout->setSpacing(8);

  m_slider = new QSlider(Qt::Horizontal, this);
  m_slider->setRange(minimum, maximum);
  m_slider->setValue(minimum);
  m_slider->setCursor(Qt::PointingHandCursor);
  connect(m_slider, &QSlider::valueChanged, this, [this](int value) {
    m_label->setText(percentageText(value, m_signedValue));
    emit valueChanged(value);
  });
  layout->addWidget(m_slider, 1);

  m_label = new QLabel(percentageText(minimum, m_signedValue), this);
  m_label->setFixedWidth(40);
  setTextStyle(m_label, {ColorRole::PrimaryText, FontScale::Xs, true});
  layout->addWidget(m_label);
}

void EffectSliderPopover::setValue(int value) { m_slider->setValue(value); }

void EffectSliderPopover::setValueLabelWidth(int width) { m_label->setFixedWidth(width); }

int EffectSliderPopover::value() const { return m_slider->value(); }

} // namespace CommonUi
