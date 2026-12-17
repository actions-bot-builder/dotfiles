#include "common-qt/compact_spin_box.h"

#include "common-qt/theme.h"

namespace CommonUi {

CompactSpinBox::CompactSpinBox(QWidget *parent) : QSpinBox(parent) {
  setStyleVariant(this, StyleVariant::Compact);
}

CompactDoubleSpinBox::CompactDoubleSpinBox(QWidget *parent) : QDoubleSpinBox(parent) {
  setStyleVariant(this, StyleVariant::Compact);
}

}
