#pragma once

#include "badge_button.h"

namespace CommonUi {

/// Equalizer toggle. Draws the equalizer glyph and, through BadgeButton,
/// re-inks it accent red with a badge while the EQ, pitch or tempo differ from
/// default, so the open/flat state can be told apart from a changed one at a
/// glance.
class EqualizerButton : public BadgeButton {
  Q_OBJECT
public:
  explicit EqualizerButton(QWidget *parent = nullptr);
};

} // namespace CommonUi
