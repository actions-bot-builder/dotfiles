// Paint helpers shared by the Qt style and custom widgets.
#include "style_private.h"

#include "common-qt/design_tokens.h"
#include "common-qt/splitter.h"
#include "common-qt/theme.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QCalendarWidget>
#include <QLinearGradient>
#include <QLineF>
#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>

namespace CommonUi {

void paintSplitterGrip(QPainter &painter, const QRect &rect, Qt::Orientation orientation) {
  painter.fillRect(rect, themeColor(ColorRole::Surface));

  const bool verticalDivider = orientation == Qt::Horizontal;
  const QPoint center = rect.center();
  const qreal centerX = center.x() + 0.5;
  const qreal centerY = center.y() + 0.5;

  constexpr qreal dotDiameter = 2.0;
  constexpr qreal dotSpacing = 3.0;
  constexpr qreal lineMargin = 5.0;
  constexpr qreal lineWidth = 1.0;
  const qreal gapHalfLength = dotSpacing + dotDiameter / 2.0 + lineMargin;

  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);

  // Keep the divider centered on the dots, but leave the dot cluster and
  // 5px of clearance on either side completely free of the line.
  painter.setPen(QPen(themeColor(ColorRole::Border), lineWidth, Qt::SolidLine, Qt::FlatCap));
  if (verticalDivider) {
    const qreal gapStart = centerY - gapHalfLength;
    const qreal gapEnd = centerY + gapHalfLength;
    if (gapStart > rect.top()) {
      painter.drawLine(QPointF(centerX, rect.top()), QPointF(centerX, gapStart));
    }
    if (gapEnd < rect.top() + rect.height()) {
      painter.drawLine(QPointF(centerX, gapEnd), QPointF(centerX, rect.top() + rect.height()));
    }
  } else {
    const qreal gapStart = centerX - gapHalfLength;
    const qreal gapEnd = centerX + gapHalfLength;
    if (gapStart > rect.left()) {
      painter.drawLine(QPointF(rect.left(), centerY), QPointF(gapStart, centerY));
    }
    if (gapEnd < rect.left() + rect.width()) {
      painter.drawLine(QPointF(gapEnd, centerY), QPointF(rect.left() + rect.width(), centerY));
    }
  }

  painter.setPen(Qt::NoPen);
  painter.setBrush(themeColor(ColorRole::AccentHover));
  for (int dot = -1; dot <= 1; ++dot) {
    const qreal offset = dot * dotSpacing;
    const QPointF dotCenter = verticalDivider
                                  ? QPointF(centerX, centerY + offset)
                                  : QPointF(centerX + offset, centerY);
    painter.drawEllipse(dotCenter, dotDiameter / 2.0, dotDiameter / 2.0);
  }

  painter.restore();
}

namespace StylePrivate {

QColor mixColor(const QColor &from, const QColor &to, qreal amount) {
  const qreal t = std::clamp(amount, 0.0, 1.0);
  return QColor(qRound(from.red() + t * (to.red() - from.red())),
                qRound(from.green() + t * (to.green() - from.green())),
                qRound(from.blue() + t * (to.blue() - from.blue())),
                qRound(from.alpha() + t * (to.alpha() - from.alpha())));
}

QColor pressedShade(const QColor &fill) {
  // Derived from the button's own fill, so a green button presses onto a deeper
  // green and a pastel accent keeps its hue instead of jumping to a palette
  // colour that belongs to no variant.
  return fill.isValid() ? fill.darker(115) : fill;
}

void roundedRect(QPainter *painter, const QRectF &rect, const QColor &fill, const QColor &stroke,
                 qreal radius, qreal strokeWidth) {
  if (!painter || rect.isEmpty()) {
    return;
  }
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setPen(Qt::NoPen);
  painter->setBrush(fill);
  painter->drawRoundedRect(rect, radius, radius);
  if (stroke.isValid() && stroke.alpha() > 0 && strokeWidth > 0) {
    // Inside the bounds: a centered pen would blend its outer half into the
    // parent surface and read as a soft halo at the corners.
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(stroke, strokeWidth));
    const qreal inset = strokeWidth / 2.0;
    painter->drawRoundedRect(rect.adjusted(inset, inset, -inset, -inset), radius, radius);
  }
  painter->restore();
}

static QPainterPath surfacePath(const QRectF &bounds, qreal tl, qreal tr, qreal br, qreal bl) {
  // Clamped to half the shorter side: a radius past that (a theme radius on a
  // dense control, a pill on a squeezed widget) used to bend the arcs into
  // each other and the shape came out lopsided.
  const qreal maxCorner = std::min(bounds.width(), bounds.height()) / 2.0;
  const auto corner = [maxCorner](qreal value) {
    return std::clamp<qreal>(value, 0.0, maxCorner);
  };
  tl = corner(tl);
  tr = corner(tr);
  br = corner(br);
  bl = corner(bl);
  QPainterPath path;
  path.moveTo(bounds.left() + tl, bounds.top());
  path.lineTo(bounds.right() - tr, bounds.top());
  path.arcTo(QRectF(bounds.right() - 2 * tr, bounds.top(), 2 * tr, 2 * tr), 90, -90);
  path.lineTo(bounds.right(), bounds.bottom() - br);
  path.arcTo(QRectF(bounds.right() - 2 * br, bounds.bottom() - 2 * br, 2 * br, 2 * br), 0, -90);
  path.lineTo(bounds.left() + bl, bounds.bottom());
  path.arcTo(QRectF(bounds.left(), bounds.bottom() - 2 * bl, 2 * bl, 2 * bl), 270, -90);
  path.lineTo(bounds.left(), bounds.top() + tl);
  path.arcTo(QRectF(bounds.left(), bounds.top(), 2 * tl, 2 * tl), 180, -90);
  path.closeSubpath();
  return path;
}

QPainterPath PanelCorners::path(const QRectF &rect) const {
  return surfacePath(rect, topLeft, topRight, bottomRight, bottomLeft);
}

PanelCorners panelCorners(const QWidget *widget, qreal radius) {
  Qt::Edges edges = splitterContactEdges(widget);
  if (widget) {
    if (widget->property(StyleProperties::SplitterLeft).toBool()) {
      edges |= Qt::LeftEdge;
    }
    if (widget->property(StyleProperties::SplitterRight).toBool()) {
      edges |= Qt::RightEdge;
    }
    if (widget->property(StyleProperties::SplitterTop).toBool()) {
      edges |= Qt::TopEdge;
    }
    if (widget->property(StyleProperties::SplitterBottom).toBool()) {
      edges |= Qt::BottomEdge;
    }
  }
  return {
      edges & (Qt::LeftEdge | Qt::TopEdge) ? 0 : radius,
      edges & (Qt::RightEdge | Qt::TopEdge) ? 0 : radius,
      edges & (Qt::RightEdge | Qt::BottomEdge) ? 0 : radius,
      edges & (Qt::LeftEdge | Qt::BottomEdge) ? 0 : radius,
  };
}

void roundedRectCorners(QPainter *painter, const QRectF &rect, const QColor &fill,
                        const QColor &stroke, qreal topLeft, qreal topRight, qreal bottomRight,
                        qreal bottomLeft, qreal strokeWidth) {
  if (!painter || rect.isEmpty()) {
    return;
  }
  // The same shape at a given rect: a pill (radius = half the height) has to
  // come out as two clean semicircles, so both corners of an edge share one
  // arc centre line.
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setPen(Qt::NoPen);
  painter->setBrush(fill);
  painter->drawPath(surfacePath(rect, topLeft, topRight, bottomRight, bottomLeft));
  if (stroke.isValid() && stroke.alpha() > 0 && strokeWidth > 0) {
    // Inside the bounds, as roundedRect() does: a centered pen loses its outer
    // half at the widget edge, which leaves the rounded ends of a pill looking
    // chipped rather than round. The radii shrink with the rect so the stroke
    // stays concentric with the fill.
    const qreal inset = strokeWidth / 2.0;
    const QRectF inner = rect.adjusted(inset, inset, -inset, -inset);
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(stroke, strokeWidth));
    painter->drawPath(surfacePath(inner, topLeft - inset, topRight - inset, bottomRight - inset,
                              bottomLeft - inset));
  }
  painter->restore();
}

void drawRaisedRelief(QPainter *painter, const QRectF &rect, qreal topLeft, qreal topRight,
                      qreal bottomRight, qreal bottomLeft, qreal hover, qreal press,
                      bool enabled) {
  if (!painter || rect.isEmpty()) {
    return;
  }
  const qreal depth = std::min<qreal>(scalePx(DesignTokens::Button::ReliefDepth), rect.height() / 2.0);
  if (depth <= 0) {
    return;
  }
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setClipPath(surfacePath(rect, topLeft, topRight, bottomRight, bottomLeft),
                       Qt::IntersectClip);
  QColor light(Qt::white);
  light.setAlphaF((enabled ? 0.16 + 0.04 * hover : 0.06) * (1.0 - press));
  QColor dark(Qt::black);
  dark.setAlphaF(enabled ? 0.20 : 0.07);
  QColor clearLight = light;
  QColor clearDark = dark;
  clearLight.setAlpha(0);
  clearDark.setAlpha(0);
  QLinearGradient top(0, rect.top(), 0, rect.top() + depth);
  top.setColorAt(0, press > 0.5 ? dark : light);
  top.setColorAt(1, press > 0.5 ? clearDark : clearLight);
  painter->fillRect(QRectF(rect.left(), rect.top(), rect.width(), depth), top);
  if (press < 0.5) {
    QLinearGradient bottom(0, rect.bottom() - depth, 0, rect.bottom());
    bottom.setColorAt(0, clearDark);
    bottom.setColorAt(1, dark);
    painter->fillRect(QRectF(rect.left(), rect.bottom() - depth, rect.width(), depth), bottom);
  }
  painter->restore();
}

void drawInsetShadow(QPainter *painter, const QRectF &rect, qreal radius, bool shadeLeft,
                     bool shadeRight, bool shadeTop, qreal strength) {
  if (!painter || rect.isEmpty()) {
    return;
  }
  strength = std::clamp(strength, 0.0, 1.0);
  if (strength == 0.0) {
    return;
  }

  const qreal depth = std::min<qreal>(scalePx(5), std::min(rect.width(), rect.height()) / 2.0);
  if (depth <= 0.0) {
    return;
  }

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  QPainterPath clip;
  clip.addRoundedRect(rect, radius, radius);
  painter->setClipPath(clip, Qt::IntersectClip);

  QColor shade(Qt::black);
  shade.setAlpha(qRound(52 * strength));
  QColor clearShade = shade;
  clearShade.setAlpha(0);
  QLinearGradient top(QPointF(0, rect.top()), QPointF(0, rect.top() + depth));
  top.setColorAt(0.0, shade);
  top.setColorAt(1.0, clearShade);
  if (shadeTop) {
    painter->fillRect(QRectF(rect.left(), rect.top(), rect.width(), depth), top);
  }

  shade.setAlpha(qRound(24 * strength));
  if (shadeLeft) {
    QLinearGradient left(QPointF(rect.left(), 0), QPointF(rect.left() + depth, 0));
    left.setColorAt(0.0, shade);
    left.setColorAt(1.0, clearShade);
    painter->fillRect(QRectF(rect.left(), rect.top() + depth, depth, rect.height() - depth), left);
  }
  if (shadeRight) {
    QLinearGradient right(QPointF(rect.right(), 0), QPointF(rect.right() - depth, 0));
    right.setColorAt(0.0, shade);
    right.setColorAt(1.0, clearShade);
    painter->fillRect(QRectF(rect.right() - depth, rect.top() + depth, depth,
                             rect.height() - depth), right);
  }
  const qreal lipDepth = std::min<qreal>(scalePx(10), rect.height() / 2.0);
  QColor lip(Qt::black);
  lip.setAlpha(qRound(65 * strength));
  QColor clearLip = lip;
  clearLip.setAlpha(0);
  QLinearGradient bottom(0, rect.bottom() - lipDepth, 0, rect.bottom());
  bottom.setColorAt(0, clearLip);
  bottom.setColorAt(1, lip);
  painter->fillRect(QRectF(rect.left(), rect.bottom() - lipDepth, rect.width(), lipDepth), bottom);
  painter->restore();
}

void drawEditorUnderline(QPainter *painter, const QRectF &rect, const QColor &colour,
                         qreal radius, qreal thickness) {
  if (!painter || rect.isEmpty() || colour.alpha() == 0 || thickness <= 0.0) {
    return;
  }
  const qreal t = std::min(thickness, rect.height());
  const qreal r = std::clamp(std::min<qreal>(radius, DesignTokens::Input::UnderlineRadius), 0.0,
                             std::min(rect.width(), rect.height()) / 2.0);

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  QPainterPath clip;
  clip.addRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), r, r);
  painter->setClipPath(clip, Qt::IntersectClip);
  const qreal baseline = rect.bottom() - 1.0;
  QPainterPath underline;
  if (r > 0.0) {
    underline.moveTo(rect.left() + 0.5, baseline - r);
    underline.arcTo(QRectF(rect.left() + 0.5, baseline - 2.0 * r, 2.0 * r, 2.0 * r), 180.0,
                    90.0);
    underline.lineTo(rect.right() - 0.5 - r, baseline);
    underline.arcTo(QRectF(rect.right() - 0.5 - 2.0 * r, baseline - 2.0 * r, 2.0 * r,
                           2.0 * r),
                    270.0, 90.0);
  } else {
    underline.moveTo(rect.left() + 0.5, baseline);
    underline.lineTo(rect.right() - 0.5, baseline);
  }
  painter->setPen(QPen(colour, t, Qt::SolidLine, Qt::FlatCap));
  painter->drawPath(underline);
  painter->restore();
}

void drawFocusRing(QPainter *painter, const QRectF &rect, const QColor &colour, qreal radius) {
  if (!painter || rect.isEmpty()) {
    return;
  }
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setBrush(Qt::NoBrush);
  painter->setPen(QPen(colour, DesignTokens::Button::FocusRingWidth));
  const qreal inset = 1.5;
  painter->drawRoundedRect(rect.adjusted(inset, inset, -inset, -inset),
                           std::max<qreal>(0.0, radius - inset),
                           std::max<qreal>(0.0, radius - inset));
  painter->restore();
}

void drawChevron(QPainter *painter, const QRectF &rect, const QColor &colour, bool up) {
  if (!painter || rect.isEmpty()) {
    return;
  }
  const qreal half = std::min(rect.width(), rect.height()) / 2.0;
  const qreal width = half * 0.9;
  const qreal height = width * 0.6;
  const QPointF centre = rect.center();
  QPainterPath path;
  if (up) {
    path.moveTo(centre.x() - width, centre.y() + height / 2.0);
    path.lineTo(centre.x(), centre.y() - height / 2.0);
    path.lineTo(centre.x() + width, centre.y() + height / 2.0);
  } else {
    path.moveTo(centre.x() - width, centre.y() - height / 2.0);
    path.lineTo(centre.x(), centre.y() + height / 2.0);
    path.lineTo(centre.x() + width, centre.y() - height / 2.0);
  }
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setBrush(Qt::NoBrush);
  painter->setPen(QPen(colour, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  painter->drawPath(path);
  painter->restore();
}

void drawRotatedChevron(QPainter *painter, const QRectF &rect, const QColor &colour,
                        qreal degrees) {
  if (!painter || rect.isEmpty()) {
    return;
  }
  const qreal half = std::min(rect.width(), rect.height()) / 2.0;
  const qreal width = half * 0.95;
  const qreal height = width * 0.60;
  const QPointF centre = rect.center();
  // Drawn pointing right, then turned: an expander starts closed (to the
  // right of its label) and finishes pointing down at the open row.
  QPainterPath path;
  path.moveTo(centre.x() - height / 2.0, centre.y() - width);
  path.lineTo(centre.x() + height / 2.0, centre.y());
  path.lineTo(centre.x() - height / 2.0, centre.y() + width);

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setBrush(Qt::NoBrush);
  painter->setPen(QPen(colour, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  painter->translate(centre);
  painter->rotate(degrees);
  painter->translate(-centre);
  painter->drawPath(path);
  painter->restore();
}

void drawCheckMark(QPainter *painter, const QRectF &rect, const QColor &colour, qreal progress) {
  if (!painter || rect.isEmpty()) {
    return;
  }
  const auto point = [&rect](qreal x, qreal y) {
    return QPointF(rect.left() + rect.width() * x, rect.top() + rect.height() * y);
  };
  QPainterPath path;
  path.moveTo(point(0.22, 0.52));
  path.lineTo(point(0.43, 0.73));
  path.lineTo(point(0.78, 0.30));

  // Trim the stroke so the mark draws itself in on check, like the WinUI
  // accept animation.
  const qreal t = std::clamp(progress, 0.0, 1.0);
  const QPointF start = path.elementAt(0);
  const QPointF middle = path.elementAt(1);
  const QPointF end = path.elementAt(2);
  const qreal first = QLineF(start, middle).length();
  const qreal second = QLineF(middle, end).length();
  const qreal visible = t * (first + second);
  QPainterPath trimmed;
  trimmed.moveTo(start);
  if (visible <= first) {
    trimmed.lineTo(start + (middle - start) * (visible / first));
  } else {
    trimmed.lineTo(middle);
    trimmed.lineTo(middle + (end - middle) * ((visible - first) / second));
  }

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setBrush(Qt::NoBrush);
  painter->setPen(QPen(colour, std::max<qreal>(1.4, rect.width() / 11.0), Qt::SolidLine,
                       Qt::RoundCap, Qt::RoundJoin));
  painter->drawPath(trimmed);
  painter->restore();
}

void drawDash(QPainter *painter, const QRectF &rect, const QColor &colour) {
  if (!painter || rect.isEmpty()) {
    return;
  }
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setBrush(Qt::NoBrush);
  QPen pen(colour, 1.0, Qt::CustomDashLine);
  pen.setDashPattern({3.0, 2.0});
  painter->setPen(pen);
  painter->drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 3.0, 3.0);
  painter->restore();
}

void drawPopoverPanel(QPainter *painter, const QRectF &rect, const QColor &border,
                      qreal radius, qreal borderWidth) {
  const QRectF surface = rect.adjusted(0.5, 0.5, -0.5, -0.5);
  roundedRect(painter, surface, themeColor(ColorRole::Surface), Qt::transparent, radius);
  drawInsetShadow(painter, surface, radius);
  roundedRect(painter, rect, Qt::transparent, border,
              std::max<qreal>(0, radius - borderWidth / 2), borderWidth);
}

bool isItemViewPopup(const QWidget *widget) {
  return qobject_cast<const QAbstractItemView *>(widget) && widget->windowType() == Qt::Popup;
}

bool isComboPopupFrame(const QWidget *widget) {
  return widget && widget->windowFlags().testFlag(Qt::Popup)
      && qstrcmp(widget->metaObject()->className(), "QComboBoxPrivateContainer") == 0;
}

bool isCalendarPopup(const QWidget *widget) {
  return widget && widget->windowType() == Qt::Popup && widget->inherits("QCalendarPopup");
}

const QCalendarWidget *calendarForDayView(const QWidget *widget) {
  if (widget && widget->objectName() == QLatin1String("qt_calendar_calendarview")
      && qobject_cast<const QAbstractItemView *>(widget)) {
    return qobject_cast<const QCalendarWidget *>(widget->parentWidget());
  }
  return nullptr;
}

bool isCalendarNavigationBar(const QWidget *widget) {
  return widget && widget->objectName() == QLatin1String("qt_calendar_navigationbar")
      && qobject_cast<const QCalendarWidget *>(widget->parentWidget());
}

namespace {

VariantColors baseVariant(bool small) {
  const auto colour = [](ColorRole role) { return themeColor(role); };
  VariantColors result;
  result.fill = colour(ColorRole::ButtonSurface);
  result.hoverFill = colour(ColorRole::SelectionHover);
  result.border = colour(ColorRole::Border);
  result.ink = colour(ColorRole::PrimaryText);
  if (small) {
    result.fill = colour(ColorRole::ButtonSurface);
    result.hoverFill = colour(ColorRole::FocusedSurface);
    result.border = colour(ColorRole::Border);
    result.ink = colour(ColorRole::PrimaryText);
  }
  return result;
}

}

VariantColors resolveVariant(std::optional<StyleVariant> variant, bool small) {
  VariantColors result = baseVariant(small);
  const auto colour = [](ColorRole role) { return themeColor(role); };
  const auto set = [&result](const QColor &fill, const QColor &hover, const QColor &ink) {
    result.fill = fill;
    result.hoverFill = hover;
    result.ink = ink;
  };

  if (!variant) {
    return result;
  }

  switch (*variant) {
  case StyleVariant::Success: {
    const QColor fill = colour(ColorRole::Success);
    set(fill, colour(ColorRole::SuccessText), contrastTextColor(fill));
    break;
  }
  case StyleVariant::Danger: {
    const QColor fill = colour(ColorRole::Error);
    set(fill, colour(ColorRole::ErrorText), contrastTextColor(fill));
    break;
  }
  case StyleVariant::Error:
    result.fill = tintedSurface(colour(ColorRole::Error), 0.22);
    result.hoverFill = tintedSurface(colour(ColorRole::Error), 0.34);
    result.border = colour(ColorRole::ErrorText);
    result.ink = colour(ColorRole::ErrorText);
    break;
  case StyleVariant::Primary: {
    const QColor fill = colour(ColorRole::Accent);
    set(fill, colour(ColorRole::AccentHover), contrastTextColor(fill));
    break;
  }
  case StyleVariant::Accent:
    result.fill = colour(ColorRole::FocusedSurface);
    result.hoverFill = colour(ColorRole::Selection);
    result.border = colour(ColorRole::Accent);
    result.ink = colour(ColorRole::PrimaryText);
    break;
  case StyleVariant::Muted:
    result.fill = colour(ColorRole::RaisedSurface);
    result.hoverFill = colour(ColorRole::InactiveSelection);
    result.border = colour(ColorRole::Border);
    result.ink = colour(ColorRole::SecondaryText);
    break;
  case StyleVariant::PanelButton:
    result.fill = mixColor(colour(ColorRole::Surface), colour(ColorRole::RaisedSurface), 0.12);
    result.hoverFill =
        mixColor(colour(ColorRole::Surface), colour(ColorRole::ElevatedSurface), 0.5);
    result.border = Qt::transparent;
    result.ink = colour(ColorRole::SecondaryText);
    break;
  case StyleVariant::Gold:
  case StyleVariant::Warning: {
    const QColor fill = colour(ColorRole::Warning);
    result.fill = fill;
    result.hoverFill = colour(ColorRole::WarningText);
    result.border = colour(ColorRole::WarningBorder);
    result.ink = contrastTextColor(fill);
    break;
  }
  case StyleVariant::DarkGreen: {
    const QColor fill = colour(ColorRole::Success);
    result.fill = fill;
    result.hoverFill = colour(ColorRole::SuccessText);
    result.ink = contrastTextColor(fill);
    break;
  }
  case StyleVariant::Purple:
    result.fill = colour(ColorRole::VioletDeep);
    result.hoverFill = colour(ColorRole::Violet);
    result.ink = colour(ColorRole::PrimaryText);
    break;
  case StyleVariant::Blue:
    result.fill = colour(ColorRole::Selection);
    result.hoverFill = colour(ColorRole::SelectionHover);
    result.border = colour(ColorRole::AccentHover);
    result.ink = colour(ColorRole::PrimaryText);
    break;
  case StyleVariant::Pill:
    result.fill = colour(ColorRole::RaisedSurface);
    result.hoverFill = colour(ColorRole::Selection);
    result.border = colour(ColorRole::Border);
    result.ink = colour(ColorRole::AccentText);
    break;
  case StyleVariant::ColorPickerEmpty:
    result.fill = colour(ColorRole::FocusedSurface);
    result.hoverFill = colour(ColorRole::Selection);
    result.border = colour(ColorRole::Border);
    result.ink = colour(ColorRole::SecondaryText);
    result.dashed = true;
    break;
  case StyleVariant::DashedAdd:
    result.fill = colour(ColorRole::RaisedSurface);
    result.hoverFill = colour(ColorRole::FocusedSurface);
    result.border = Qt::transparent;
    result.ink = colour(ColorRole::AccentText);
    break;
  case StyleVariant::Flat:
    result.fill = Qt::transparent;
    result.hoverFill = Qt::transparent;
    result.border = Qt::transparent;
    result.transparent = true;
    break;
  default:
    break;
  }
  return result;
}

QColor variantInk(std::optional<StyleVariant> variant, bool small) {
  return resolveVariant(variant, small).ink;
}

QColor restingButtonFill(const QWidget *widget, const VariantColors &variants) {
  const bool borderless = widget && widget->property(StyleProperties::Borderless).toBool();
  return borderless ? themeColor(ColorRole::ButtonSurface) : variants.fill;
}

QColor buttonInk(const QWidget *widget, bool enabled, bool pressed) {
  if (widget) {
    const QColor instanceInk = widget->property(StyleProperties::Ink).value<QColor>();
    if (instanceInk.isValid()) {
      return instanceInk;
    }
  }
  if (!enabled) {
    return themeColor(ColorRole::DimText);
  }
  const auto *button = qobject_cast<const QAbstractButton *>(widget);
  if (button && button->isCheckable() && button->isChecked()) {
    const QColor instanceFill = widget->property(StyleProperties::Fill).value<QColor>();
    const QColor toggle = widget->property(StyleProperties::SegmentToggleColor).value<QColor>();
    const QColor activeFill = instanceFill.isValid()
        ? instanceFill
        : (toggle.isValid() ? toggle : themeColor(ColorRole::Selection));
    return contrastTextColor(activeFill);
  }
  if (pressed) {
    // The held button darkens its own fill; the label has to follow that shade
    // rather than the ink chosen for the resting one (dark on a pastel accent
    // would vanish on the deeper press colour).
    const QColor instanceFill =
        widget ? widget->property(StyleProperties::Fill).value<QColor>() : QColor();
    const VariantColors variants = resolveVariant(styleVariant(widget), smallControl(widget));
    const QColor resting =
        instanceFill.isValid() ? instanceFill : restingButtonFill(widget, variants);
    return contrastTextColor(pressedShade(resting));
  }
  return variantInk(styleVariant(widget), smallControl(widget));
}

namespace {

bool isMonochromeIcon(const QImage &image) {
  int iconHue = -1;
  QColor neutralColor;
  bool hasChromaticPixels = false;
  bool hasNeutralPixels = false;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      const QColor pixel = image.pixelColor(x, y);
      if (pixel.alpha() < 24) {
        continue;
      }

      if (pixel.saturation() < 40) {
        // Photos often have little or no saturation. Keep grayscale detail
        // intact instead of treating every gray pixel as transparent padding
        // around a single-colour glyph.
        if (hasNeutralPixels &&
            (qAbs(pixel.red() - neutralColor.red()) > 24 ||
             qAbs(pixel.green() - neutralColor.green()) > 24 ||
             qAbs(pixel.blue() - neutralColor.blue()) > 24)) {
          return false;
        }
        if (!hasNeutralPixels) {
          neutralColor = pixel;
          hasNeutralPixels = true;
        }
        continue;
      }

      hasChromaticPixels = true;
      if (iconHue < 0) {
        iconHue = pixel.hue();
        continue;
      }
      const int hueDistance = qAbs(iconHue - pixel.hue());
      if (qMin(hueDistance, 360 - hueDistance) > 12) {
        return false;
      }
    }
  }
  // A coloured photo or mark that also has black or gray details is not a
  // monochrome glyph, even when all of its saturated pixels share one hue.
  return !(hasChromaticPixels && hasNeutralPixels);
}

} // namespace

QPixmap recolorMonochromeIcon(const QPixmap &source, const QColor &ink) {
  if (source.isNull() || !ink.isValid() || !isMonochromeIcon(source.toImage())) {
    return source;
  }
  QPixmap tinted(source.size());
  tinted.setDevicePixelRatio(source.devicePixelRatio());
  tinted.fill(Qt::transparent);
  QPainter painter(&tinted);
  painter.drawPixmap(0, 0, source);
  painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
  painter.fillRect(tinted.rect(), ink);
  return tinted;
}

}
}

namespace CommonUi {
void paintInsetSurface(QPainter *painter, const QRectF &rect, const QColor &fill, qreal radius) {
  StylePrivate::roundedRect(painter, rect, fill, Qt::transparent, radius);
  StylePrivate::drawInsetShadow(painter, rect, radius);
}
}
