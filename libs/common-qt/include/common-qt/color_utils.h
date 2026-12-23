#pragma once

#include <QColor>
#include <QPixmap>
#include <QString>

#include <optional>

namespace CommonUi {

namespace ColorUtils {

/// Hexadecimal colour from clipboard-like text: `#RGB`, `#RGBA`, `#RRGGBB`,
/// `#RRGGBBAA`, `0xRRGGBB`, or a hex token embedded in a short line of text.
/// Nothing when no valid colour is present.
std::optional<QColor> parseHexColor(const QString &text);

/// Inverse of parseHexColor() for pasted-style hex: `#RRGGBB` when the colour
/// is opaque, `#RRGGBBAA` when it is not, so transparency survives a copy.
QString toHexString(const QColor &color);

/// A rounded swatch for a colour indicator. Semi-transparent colours are drawn
/// over a small checkerboard so their alpha is visible.
QPixmap createColorSquare(const QColor &color, int size = 22, qreal radius = 4.0);

/// Black or white, whichever has the higher WCAG contrast on `background`.
QColor accessibleTextColor(const QColor &background);

/// Ratio of the lighter to darker relative luminance with the contrast offset.
double colorContrastRatio(const QColor &first, const QColor &second);

/// Chooses the supplied ink with the higher WCAG contrast on `background`.
QColor contrastTextColor(const QColor &background, const QColor &primary,
                         const QColor &onAccent);

/// Moves each channel towards white/black by `amount` (0..1), keeping alpha.
QColor lighten(const QColor &color, qreal amount);
QColor darken(const QColor &color, qreal amount);

}
}
