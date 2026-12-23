#pragma once

#include <common-qt/small_button.h>

namespace CommonUi {

/// A compressed (SmallButton) button that can be marked changed: its text and
/// icon re-ink accent red and a small accent-red disc is drawn in the
/// bottom-right corner, so a control that no longer sits at default stands
/// apart from one that does.
class BadgeButton : public SmallButton {
  Q_OBJECT
public:
  explicit BadgeButton(const QString &text, QWidget *parent = nullptr);

  void setChangesPending(bool pending);
  bool changesPending() const { return m_pending; }

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  bool m_pending = false;
};

} // namespace CommonUi
