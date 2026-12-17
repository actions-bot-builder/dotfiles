#include "volume_popover.h"

#include <common-qt/theme.h>

#include <QHBoxLayout>

VolumePopover::VolumePopover(QWidget *parent) : CommonUi::PopoverCard(parent) {
  setAttribute(Qt::WA_DeleteOnClose);
  setFixedWidth(180);
  setFixedHeight(48);

  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(10, 8, 10, 8);
  layout->setSpacing(8);

  m_slider = new QSlider(Qt::Horizontal, this);
  m_slider->setRange(0, 100);
  m_slider->setValue(100);
  m_slider->setCursor(Qt::PointingHandCursor);
  connect(m_slider, &QSlider::valueChanged, this, [this](int val) {
    m_label->setText(QString::number(val) + "%");
    emit volumeChanged(val);
  });
  layout->addWidget(m_slider, 1);

  m_label = new QLabel("100%", this);
  m_label->setFixedWidth(36);
  CommonUi::setTextStyle(m_label,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xs, true});
  layout->addWidget(m_label);
}

void VolumePopover::setVolume(int volume) {
  m_slider->setValue(volume);
}

int VolumePopover::volume() const {
  return m_slider->value();
}
