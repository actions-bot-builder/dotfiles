#include "common-qt/small_button.h"
#include "common-qt/theme.h"

namespace CommonUi {

SmallButton::SmallButton(QWidget *parent) : QPushButton(parent) {
  init();
}

SmallButton::SmallButton(const QString &text, QWidget *parent) : QPushButton(text, parent) {
  init();
}

SmallButton::SmallButton(const QIcon &icon, const QString &text, QWidget *parent)
    : QPushButton(icon, text, parent) {
  init();
}

void SmallButton::init() {
  setCursor(Qt::PointingHandCursor);
  setProperty(StyleProperties::SmallButton, true);
}

}
