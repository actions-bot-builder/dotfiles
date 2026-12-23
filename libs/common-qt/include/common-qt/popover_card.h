#pragma once

#include <QFrame>

#include "common-qt/theme.h"

namespace CommonUi {

/// Corner radius shared by every popover card in the suite.
inline constexpr qreal kPopoverCornerRadius = 6.0;

/// Paints the shared shaded popover surface on `widget`. A valid `borderColor`
/// overrides the default theme border.
/// For popovers that cannot inherit PopoverCard (a ToolTip hover card, an
/// in-window overlay) but should look the same.
void paintPopoverFrame(QWidget *widget, const QColor &borderColor,
                       qreal radius = kPopoverCornerRadius, qreal borderWidth = 1.0);

/// The standard frameless popover card: translucent rounded surface with inset
/// shading and screen-bound positioning. Subclasses add their own layout and
/// content; the surface is painted behind them.
class PopoverCard : public QFrame {
  Q_OBJECT
public:
  explicit PopoverCard(QWidget *parent = nullptr);

  /// Adds an explicit outline in the given colour role, for an attention card.
  void setBorderColor(ColorRole role);

  /// Shows just below `anchor`, flipped above it when there is no room, kept
  /// on the anchor's screen.
  void showBelow(QWidget *anchor);

  /// Shows at `globalPos`, clamped to that screen's available geometry.
  void showAt(const QPoint &globalPos);

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  ColorRole m_borderRole = ColorRole::Border;
};

}
