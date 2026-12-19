#include "common-qt/color_utils.h"

#include <common-qt/widgets.h>

namespace CommonUi::ColorUtils {

namespace {

/// Hex digits without the prefix, in the documented `#RGBA`/`#RRGGBBAA` order.
/// QColor reads eight digits as `#AARRGGBB`, so the alpha-last forms are
/// expanded here instead of being handed to it.
std::optional<QColor> colorFromHexDigits(const QString &digits) {
  if (digits.size() == 4) {
    QString expanded;
    expanded.reserve(8);
    for (const QChar digit : digits) {
      expanded += digit;
      expanded += digit;
    }
    QColor color(QLatin1Char('#') + expanded.left(6));
    if (!color.isValid()) {
      return std::nullopt;
    }
    color.setAlpha(expanded.right(2).toInt(nullptr, 16));
    return color;
  }

  if (digits.size() == 8) {
    QColor color(QLatin1Char('#') + digits.left(6));
    if (!color.isValid()) {
      return std::nullopt;
    }
    color.setAlpha(digits.right(2).toInt(nullptr, 16));
    return color;
  }

  QColor color(QLatin1Char('#') + digits);
  return color.isValid() ? std::optional<QColor>(color) : std::nullopt;
}

}
std::optional<QColor> parseHexColor(const QString &text) {
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty() || trimmed.length() > 60) {
    return std::nullopt;
  }

  static const QRegularExpression hashRegex(
      QStringLiteral(R"(^#([0-9a-fA-F]{3,4}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$)"));

  auto match = hashRegex.match(trimmed);
  if (match.hasMatch()) {
    if (auto color = colorFromHexDigits(match.captured(1))) {
      return color;
    }
  }

  static const QRegularExpression hexPrefixRegex(
      QStringLiteral(R"(^0x([0-9a-fA-F]{6}|[0-9a-fA-F]{8})$)"),
      QRegularExpression::CaseInsensitiveOption);
  match = hexPrefixRegex.match(trimmed);
  if (match.hasMatch()) {
    if (auto color = colorFromHexDigits(match.captured(1))) {
      return color;
    }
  }

  if (!trimmed.contains(QLatin1Char('\n'))) {
    static const QRegularExpression embedded(
        QStringLiteral(R"(#([0-9a-fA-F]{8}|[0-9a-fA-F]{6}|[0-9a-fA-F]{3,4})\b)"));
    match = embedded.match(trimmed);
    if (match.hasMatch()) {
      if (auto color = colorFromHexDigits(match.captured(1))) {
        return color;
      }
    }
  }

  return std::nullopt;
}

QString toHexString(const QColor &color) {
  if (!color.isValid()) {
    return {};
  }
  const QString hex = color.name(QColor::HexRgb).toUpper();
  if (color.alpha() == 255) {
    return hex;
  }
  return hex + QStringLiteral("%1").arg(color.alpha(), 2, 16, QLatin1Char('0')).toUpper();
}

QPixmap createColorSquare(const QColor &color, int size, qreal radius) {
  QPixmap pixmap(size, size);
  pixmap.fill(Qt::transparent);

  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);

  if (color.alpha() < 255) {
    const int check = 4;
    for (int x = 0; x < size; x += check) {
      for (int y = 0; y < size; y += check) {
        const bool alternate = ((x / check) + (y / check)) % 2 == 0;
        painter.fillRect(x, y, check, check, alternate ? QColor(50, 50, 50) : QColor(90, 90, 90));
      }
    }
  }

  const QRectF rect(1.0, 1.0, size - 2.0, size - 2.0);
  painter.setBrush(color);

  const QColor border =
      (color.lightness() < 45) ? QColor(90, 115, 130) : QColor(30, 45, 55);
  painter.setPen(QPen(border, 1.2));
  painter.drawRoundedRect(rect, radius, radius);

  painter.end();
  return pixmap;
}

QColor accessibleTextColor(const QColor &background) {
  const auto toLinear = [](int value) -> double {
    const double channel = value / 255.0;
    return (channel <= 0.04045) ? (channel / 12.92)
                                : std::pow((channel + 0.055) / 1.055, 2.4);
  };

  const double luminance = 0.2126 * toLinear(background.red()) +
                           0.7152 * toLinear(background.green()) +
                           0.0722 * toLinear(background.blue());
  return luminance > 0.179 ? QColor(Qt::black) : QColor(Qt::white);
}

QColor contrastTextColor(const QColor &background, const QColor &primary,
                         const QColor &onAccent) {
  const auto toLinear = [](int value) -> double {
    const double channel = value / 255.0;
    return (channel <= 0.04045) ? (channel / 12.92)
                                : std::pow((channel + 0.055) / 1.055, 2.4);
  };
  const auto luminance = [&toLinear](const QColor &color) {
    return 0.2126 * toLinear(color.red()) + 0.7152 * toLinear(color.green()) +
           0.0722 * toLinear(color.blue());
  };
  const double backgroundLuminance = luminance(background);
  const auto contrast = [backgroundLuminance, &luminance](const QColor &text) {
    const double textLuminance = luminance(text);
    const double high = std::max(backgroundLuminance, textLuminance);
    const double low = std::min(backgroundLuminance, textLuminance);
    return (high + 0.05) / (low + 0.05);
  };
  return contrast(onAccent) >= contrast(primary) ? onAccent : primary;
}

QColor lighten(const QColor &color, qreal amount) {
  const qreal clamped = std::clamp(amount, 0.0, 1.0);
  const auto channel = [clamped](int value) {
    return std::min(255, static_cast<int>(value + (255.0 - value) * clamped));
  };
  QColor result = color;
  result.setRed(channel(color.red()));
  result.setGreen(channel(color.green()));
  result.setBlue(channel(color.blue()));
  return result;
}

QColor darken(const QColor &color, qreal amount) {
  const qreal clamped = std::clamp(amount, 0.0, 1.0);
  const auto channel = [clamped](int value) {
    return std::max(0, static_cast<int>(value * (1.0 - clamped)));
  };
  QColor result = color;
  result.setRed(channel(color.red()));
  result.setGreen(channel(color.green()));
  result.setBlue(channel(color.blue()));
  return result;
}

}
