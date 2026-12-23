#include "common-qt/standard_list_item_delegate.h"
#include "common-qt/design_tokens.h"
#include "common-qt/icons.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>

namespace CommonUi {

StandardListItemDelegate::StandardListItemDelegate(QObject *parent) : QStyledItemDelegate(parent) {}

CardAction StandardListItemDelegate::actionAt(const QStyleOptionViewItem &option,
                                              const QModelIndex &index,
                                              const QPoint &position) const {
  for (const CardAction &area : actionAreas(option, index)) {
    if (area.actionId >= 0 && area.rect.contains(position)) {
      return area;
    }
  }
  return {};
}

bool StandardListItemDelegate::editorEvent(QEvent *event, QAbstractItemModel *model,
                                           const QStyleOptionViewItem &option,
                                           const QModelIndex &index) {
  QWidget *viewport = option.widget ? const_cast<QWidget *>(option.widget) : nullptr;
  if (auto *view = qobject_cast<QAbstractItemView *>(viewport)) {
    viewport = view->viewport();
  }

  if (event->type() == QEvent::MouseMove) {
    auto *mouseEvent = static_cast<QMouseEvent *>(event);
    const CardAction area = actionAt(option, index, mouseEvent->pos());
    if (viewport) {
      viewport->setCursor(area.actionId >= 0 ? area.cursor : Qt::ArrowCursor);
    }
    if (area.actionId != m_hoveredAction || m_hoveredIndex != index) {
      m_hoveredAction = area.actionId;
      m_hoveredIndex = index;
      if (viewport) {
        viewport->update(option.rect);
      }
    }
    return false;
  }

  if (event->type() == QEvent::MouseButtonRelease) {
    auto *mouseEvent = static_cast<QMouseEvent *>(event);
    if (mouseEvent->button() == Qt::LeftButton) {
      const CardAction area = actionAt(option, index, mouseEvent->pos());
      if (area.actionId >= 0) {
        emit actionClicked(index, area.actionId);
        return true;
      }
    }
  }

  return QStyledItemDelegate::editorEvent(event, model, option, index);
}

QWidget *StandardListItemDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem &option,
                                                const QModelIndex &index) const {
  Q_UNUSED(parent);
  Q_UNUSED(option);
  Q_UNUSED(index);
  return nullptr;
}

StandardListItemOptions StandardListItemDelegate::baseOptions(const QStyleOptionViewItem &option,
                                                              const QModelIndex &index,
                                                              int titleRole,
                                                              int subtitleRole) const {
  StandardListItemOptions options;
  options.title = index.data(titleRole).toString();
  options.subtitle = index.data(subtitleRole).toString();
  options.isSelected = option.state & QStyle::State_Selected;
  options.isHovered = option.state & QStyle::State_MouseOver;

  const auto readString = [&index](int role, QString &target) {
    const QVariant value = index.data(role);
    if (value.isValid())
      target = value.toString();
  };
  const auto readBool = [&index](int role, bool &target) {
    const QVariant value = index.data(role);
    if (value.isValid())
      target = value.toBool();
  };
  const auto readInt = [&index](int role, int &target) {
    const QVariant value = index.data(role);
    if (value.isValid())
      target = value.toInt();
  };
  const auto readColor = [&index](int role, QColor &target) {
    const QVariant value = index.data(role);
    if (value.isValid())
      target = value.value<QColor>();
  };

  readString(SubtitleRole, options.subtitle);
  readString(TrailingTextRole, options.trailingText);
  readString(HeaderTrailingTextRole, options.headerTrailingText);
  readString(PlaceholderTextRole, options.placeholderText);
  readInt(HeightRole, options.height);
  readInt(TitlePointSizeRole, options.titlePointSize);
  readInt(SubtitlePointSizeRole, options.subtitlePointSize);
  readInt(IndentRole, options.indent);
  readBool(SubtitleOnSecondLineRole, options.subtitleOnSecondLine);
  readBool(TitleBoldRole, options.titleBold);
  readBool(PinnedRole, options.isPinned);
  readBool(ErrorRole, options.isError);
  readBool(SubtitleElideMiddleRole, options.subtitleElideMiddle);
  readBool(BorderDashedRole, options.borderDashed);
  readColor(BackgroundRole, options.background);
  readColor(BorderRole, options.border);
  readColor(AccentRole, options.accent);
  readColor(TitleColorRole, options.titleColor);
  readColor(SubtitleColorRole, options.subtitleColor);
  readColor(TrailingColorRole, options.trailingColor);

  const QVariant thumbnail = index.data(ThumbnailRole);
  if (thumbnail.isValid())
    options.thumbnail = thumbnail.value<QPixmap>();
  const QVariant thumbnailSize = index.data(ThumbnailSizeRole);
  if (thumbnailSize.isValid())
    options.thumbnailSize = thumbnailSize.toSize();
  const QVariant icon = index.data(LeadingIconRole);
  if (icon.isValid())
    options.leadingIcon = icon.value<QIcon>();
  const QVariant swatch = index.data(SwatchRole);
  if (swatch.isValid())
    options.swatch = swatch.value<QColor>();

  if (m_highlighter) {
    options.titleHighlightTerms = m_highlighter->termsForField(SearchField::Title);
    options.subtitleHighlightTerms = m_highlighter->termsForField(SearchField::Subtitle);
    options.headerTrailingHighlightTerms =
        m_highlighter->termsForField(SearchField::HeaderTrailing);
    options.trailingHighlightTerms = m_highlighter->termsForField(SearchField::Trailing);
  }
  return options;
}

StandardListItemOptions StandardListItemDelegate::extractOptions(const QStyleOptionViewItem &option,
                                                                 const QModelIndex &index) const {
  return baseOptions(option, index);
}

QSize StandardListItemDelegate::sizeHint(const QStyleOptionViewItem &option,
                                         const QModelIndex &index) const {
  const auto options = extractOptions(option, index);
  return QSize(200, options.height);
}

void StandardListItemDelegate::paintSubtitle(QPainter *painter, const QRect &rect,
                                             const QFont &font,
                                             const StandardListItemOptions &options,
                                             const QModelIndex &) const {
  const QColor color =
      options.subtitleColor.isValid() ? options.subtitleColor : themeColor(ColorRole::Accent);
  painter->setFont(font);
  painter->setPen(color);
  const QFontMetrics metrics(font);
  const auto mode = options.subtitleElideMiddle ? Qt::ElideMiddle : Qt::ElideRight;
  Text::drawHighlightedText(painter, rect, Qt::AlignLeft | Qt::AlignVCenter,
                            metrics.elidedText(options.subtitle, mode, rect.width()),
                            options.subtitleHighlightTerms, color);
}

void StandardListItemDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                                     const QModelIndex &index) const {
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);

  const StandardListItemOptions options = extractOptions(option, index);
  const bool selected = options.isSelected || (option.state & QStyle::State_Selected);
  const bool hovered = options.isHovered || (option.state & QStyle::State_MouseOver);
  const QRect cell = option.rect.adjusted(DesignTokens::List::CardInsetX,
                                          DesignTokens::List::CardInsetY,
                                          -DesignTokens::List::CardInsetX,
                                          -DesignTokens::List::CardInsetY);

  const QColor background =
      options.background.isValid()
          ? options.background
          : (selected ? themeColor(ColorRole::Selection)
                      : (hovered ? themeColor(ColorRole::ElevatedSurface) : themeColor(ColorRole::Surface)));
  painter->setBrush(background);
  painter->setPen(Qt::NoPen);
  painter->drawRoundedRect(cell, DesignTokens::List::CardRadius, DesignTokens::List::CardRadius);
  if (options.border.isValid() && options.border.alpha() > 0) {
    painter->setBrush(Qt::NoBrush);
    QPen pen(options.border);
    if (options.borderDashed) {
      pen.setStyle(Qt::DashLine);
    }
    painter->setPen(pen);
    painter->drawRoundedRect(cell.adjusted(0, 0, -1, -1),
                             DesignTokens::List::CardRadius,
                             DesignTokens::List::CardRadius);
  }

  if (options.accent.isValid()) {
    painter->setBrush(options.accent);
    painter->setPen(Qt::NoPen);
    painter->drawRoundedRect(QRect(cell.left(), cell.top() + 3, 3, cell.height() - 6), 1.5, 1.5);
  }

  const auto drawArtworkOutline = [&](const QRect &rect) {
    if (!options.artworkOutline || rect.isEmpty()) {
      return;
    }
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(themeColor(ColorRole::ArtworkBorder), 1));
    painter->drawRoundedRect(QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5),
                             DesignTokens::List::ArtworkRadius,
                             DesignTokens::List::ArtworkRadius);
  };

  int left = cell.left() + DesignTokens::List::PaddingHorizontal + options.indent;
  if (options.thumbnailSize.isValid() && !options.thumbnailSize.isEmpty()) {
    const QSize size = options.thumbnailSize;
    const QRect imageRect(left, cell.top() + (cell.height() - size.height()) / 2, size.width(),
                          size.height());
    if (!options.thumbnail.isNull()) {
      painter->drawPixmap(
          imageRect, options.thumbnail.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation));
      painter->setBrush(Qt::NoBrush);
    } else if (!options.placeholderText.isEmpty()) {
      painter->setBrush(themeColor(ColorRole::ElevatedSurface));
      painter->setPen(Qt::NoPen);
      painter->drawRoundedRect(imageRect, 3, 3);
      QFont placeholderFont = option.font;
      placeholderFont.setPixelSize(std::max(9, themeFontPixelSize() - scalePx(6)));
      painter->setFont(placeholderFont);
      painter->setPen(options.isError ? themeColor(ColorRole::Warning)
                                      : themeColor(ColorRole::SecondaryText));
      painter->drawText(imageRect, Qt::AlignCenter, options.placeholderText);
    }
    drawArtworkOutline(imageRect);
    left = imageRect.right() + DesignTokens::List::PaddingHorizontal;
  } else if (options.leadingIcon.isNull() == false) {
    const int iconSide = scalePx(DesignTokens::List::LeadingIconSize);
    const QRect iconRect(left, cell.center().y() - iconSide / 2, iconSide, iconSide);
    options.leadingIcon.paint(painter, iconRect);
    left = iconRect.right() + scalePx(DesignTokens::Spacing::Space6);
  } else if (options.swatch.isValid()) {
    const int side = DesignTokens::List::SwatchSize;
    const QRect swatchRect(left, cell.center().y() - side / 2, side, side);
    painter->setPen(Qt::NoPen);
    painter->setBrush(options.swatch);
    painter->drawRoundedRect(swatchRect, DesignTokens::List::ArtworkRadius,
                             DesignTokens::List::ArtworkRadius);
    drawArtworkOutline(swatchRect);
    left = swatchRect.right() + DesignTokens::List::PaddingHorizontal;
  }

  int right = cell.right() - DesignTokens::List::PaddingHorizontal;
  if (options.isPinned) {
    painter->setBrush(themeColor(ColorRole::Warning));
    painter->setPen(Qt::NoPen);
    painter->drawRoundedRect(QRect(cell.left(), cell.top() + 3, 3, cell.height() - 6), 1.5, 1.5);
    constexpr int kPinSize = DesignTokens::List::PinSize;
    const QRect pinRect(right - kPinSize, cell.center().y() - kPinSize / 2, kPinSize, kPinSize);
    painter->save();
    Icons::pin().paint(painter, pinRect, Qt::AlignCenter);
    painter->restore();
    right -= kPinSize + scalePx(DesignTokens::Spacing::Space6);
  }

  if (!options.trailingText.isEmpty()) {
    QFont trailingFont = option.font;
    trailingFont.setPointSize(options.subtitlePointSize);
    const QFontMetrics trailingMetrics(trailingFont);
    // The badge is a compact fact (a count, a size, a timestamp) and is only
    // ever a few characters wide, so it keeps its natural width instead of being
    // elided: eliding it hides the leading digits and turns "2239L" into
    // "...39L", which is worse than nothing. The title and subtitle give way.
    const int width = trailingMetrics.horizontalAdvance(options.trailingText);
    const int trailingLeft = qMax(right - width, cell.left() + scalePx(DesignTokens::Spacing::Space4));
    const QRect trailingRect(trailingLeft, cell.top(), width, cell.height());
    painter->setFont(trailingFont);
    const QColor trailingColor = options.trailingColor.isValid()
                                     ? options.trailingColor
                                     : themeColor(ColorRole::SecondaryText);
    Text::drawHighlightedText(painter, trailingRect, Qt::AlignRight | Qt::AlignVCenter,
                              options.trailingText, options.trailingHighlightTerms,
                              trailingColor);
    right = trailingRect.left() - scalePx(DesignTokens::Spacing::Space8);
  }

  QFont titleFont = option.font;
  titleFont.setPointSize(options.titlePointSize);
  titleFont.setBold(options.titleBold);
  const QFontMetrics titleMetrics(titleFont);
  QFont subtitleFont = option.font;
  subtitleFont.setPointSize(options.subtitlePointSize);

  const QColor titleColor = options.titleColor.isValid()
                                ? options.titleColor
                                : (options.isError ? themeColor(ColorRole::ErrorText)
                                                   : themeColor(ColorRole::PrimaryText));
  if (options.subtitleOnSecondLine) {
    QRect titleRect(left, cell.top(), qMax(0, right - left), cell.height() / 2);
    if (!options.headerTrailingText.isEmpty()) {
      QFont headerFont = option.font;
      headerFont.setPointSize(options.subtitlePointSize);
      const QFontMetrics headerMetrics(headerFont);
      const int headerWidth = qMin(headerMetrics.horizontalAdvance(options.headerTrailingText),
                                   qMax(0, titleRect.width() / 2));
      QRect headerRect(titleRect.right() - headerWidth, titleRect.top(), headerWidth,
                       titleRect.height());
      titleRect.setRight(headerRect.left() - scalePx(DesignTokens::Spacing::Space6));
      painter->setFont(headerFont);
      const QColor headerColor = options.trailingColor.isValid()
                                     ? options.trailingColor
                                     : themeColor(ColorRole::SecondaryText);
      Text::drawHighlightedText(
          painter, headerRect, Qt::AlignRight | Qt::AlignVCenter,
          headerMetrics.elidedText(options.headerTrailingText, Qt::ElideLeft, headerWidth),
          options.headerTrailingHighlightTerms, headerColor);
    }
    painter->setFont(titleFont);
    Text::drawHighlightedText(painter, titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                              titleMetrics.elidedText(options.title, Qt::ElideRight,
                                                      titleRect.width()),
                              options.titleHighlightTerms, titleColor);
    const QRect subtitleRect(left, cell.top() + cell.height() / 2, qMax(0, right - left),
                             cell.height() - cell.height() / 2);
    paintSubtitle(painter, subtitleRect, subtitleFont, options, index);
  } else {
    const int titleWidth =
        qMin(titleMetrics.horizontalAdvance(options.title), qMax(0, right - left));
    const QRect titleRect(left, cell.top(), qMax(0, right - left), cell.height());
    painter->setFont(titleFont);
    Text::drawHighlightedText(painter, titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                              titleMetrics.elidedText(options.title, Qt::ElideRight,
                                                      titleRect.width()),
                              options.titleHighlightTerms, titleColor);
    if (!options.subtitle.isEmpty()
        && right - left > titleWidth + scalePx(DesignTokens::Spacing::Space8)) {
      const int subtitleLeft = left + titleWidth + scalePx(DesignTokens::Spacing::Space8);
      const QRect subtitleRect(subtitleLeft, cell.top(), qMax(0, right - subtitleLeft),
                               cell.height());
      paintSubtitle(painter, subtitleRect, subtitleFont, options, index);
    }
  }

  painter->restore();
}

}
