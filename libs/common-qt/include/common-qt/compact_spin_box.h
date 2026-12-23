#pragma once

#include <QDoubleSpinBox>
#include <QSpinBox>

namespace CommonUi {

/// A QSpinBox in the dense variant: the same value editor and arrow buttons,
/// measured at the SmallButton height so a row of numbers lines up with the
/// buttons beside it instead of setting the row's height.
class CompactSpinBox : public QSpinBox {
  Q_OBJECT
public:
  explicit CompactSpinBox(QWidget *parent = nullptr);
};

/// The decimal twin of CompactSpinBox, for values with a unit or a fraction.
class CompactDoubleSpinBox : public QDoubleSpinBox {
  Q_OBJECT
public:
  explicit CompactDoubleSpinBox(QWidget *parent = nullptr);
};

}
