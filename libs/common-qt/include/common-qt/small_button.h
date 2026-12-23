#pragma once

#include <QPushButton>

namespace CommonUi {

class SmallButton : public QPushButton {
  Q_OBJECT
public:
  explicit SmallButton(QWidget *parent = nullptr);
  explicit SmallButton(const QString &text, QWidget *parent = nullptr);
  SmallButton(const QIcon &icon, const QString &text, QWidget *parent = nullptr);

private:
  void init();
};

}