#include "aggregategitdelegate.h"

#include <common-qt/design_tokens.h>
#include <common-qt/theme.h>
#include <common-qt/ui.h>

#include <QFontMetrics>
#include <QPainter>

CommonUi::StandardListItemOptions AggregateGitItemDelegate::extractOptions(
    const QStyleOptionViewItem &option, const QModelIndex &index) const {
  auto options = baseOptions(option, index);
  const auto kind = static_cast<AggregateGitModel::ItemKind>(
      index.data(AggregateGitModel::KindRole).toInt());

  options.height = index.data(CommonUi::HeightRole).toInt();
  options.titlePointSize = 10;
  options.subtitlePointSize = 9;
  options.subtitleOnSecondLine = false;
  options.titleBold = false;
  options.titleColor = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  options.subtitleColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);

  if (kind == AggregateGitModel::ItemKind::Repository ||
      kind == AggregateGitModel::ItemKind::Section ||
      kind == AggregateGitModel::ItemKind::Commit) {
    options.titleBold = true;
    options.height = qMax(options.height, 24);
    options.titlePointSize = 10;
    options.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
  }

  if (kind == AggregateGitModel::ItemKind::Error) {
    options.isError = true;
  } else if (kind == AggregateGitModel::ItemKind::File) {
    const QString status = index.data(AggregateGitModel::StatusRole).toString();
    if (status == QStringLiteral("D")) {
      options.trailingText = QStringLiteral("D");
      options.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::ErrorText);
      options.accent = CommonUi::themeColor(CommonUi::ColorRole::Error);
    } else if (status == QStringLiteral("A")) {
      options.trailingText = QStringLiteral("A");
      options.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::SuccessText);
      options.accent = CommonUi::themeColor(CommonUi::ColorRole::Success);
    } else if (status == QStringLiteral("R")) {
      options.trailingText = QStringLiteral("R");
      options.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::Violet);
      options.accent = CommonUi::themeColor(CommonUi::ColorRole::Violet);
    } else {
      options.trailingText = QStringLiteral("M");
      options.trailingColor = CommonUi::themeColor(CommonUi::ColorRole::Accent);
      options.accent = CommonUi::themeColor(CommonUi::ColorRole::Accent);
    }
  }

  return options;
}

void AggregateGitItemDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                                     const QModelIndex &index) const {
  StandardListItemDelegate::paint(painter, option, index);
  if (!index.data(AggregateGitModel::UnsavedRole).toBool()) {
    return;
  }

  const auto options = extractOptions(option, index);
  const QRect cell = option.rect.adjusted(
      CommonUi::scalePx(CommonUi::DesignTokens::List::CardInsetX),
      CommonUi::scalePx(CommonUi::DesignTokens::List::CardInsetY),
      -CommonUi::scalePx(CommonUi::DesignTokens::List::CardInsetX),
      -CommonUi::scalePx(CommonUi::DesignTokens::List::CardInsetY));
  const int right =
      cell.right() - CommonUi::scalePx(CommonUi::DesignTokens::List::PaddingHorizontal);
  QFont trailingFont = option.font;
  trailingFont.setPointSize(options.subtitlePointSize);
  const int trailingWidth = options.trailingText.isEmpty()
                                ? 0
                                : QFontMetrics(trailingFont).horizontalAdvance(options.trailingText);
  const int trailingLeft =
      qMax(right - trailingWidth,
           cell.left() + CommonUi::scalePx(CommonUi::DesignTokens::Spacing::Space4));
  const int diameter = qMax(6, CommonUi::scalePx(8));
  const int gap = trailingWidth > 0
                      ? CommonUi::scalePx(CommonUi::DesignTokens::Spacing::Space6)
                      : 0;
  const int left = qMax(cell.left() + CommonUi::scalePx(CommonUi::DesignTokens::Spacing::Space4),
                        trailingLeft - gap - diameter);
  const int top = cell.center().y() - diameter / 2;

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setPen(Qt::NoPen);
  painter->setBrush(CommonUi::themeColor(CommonUi::ColorRole::Error));
  painter->drawEllipse(QRectF(left, top, diameter, diameter));
  painter->restore();
}
