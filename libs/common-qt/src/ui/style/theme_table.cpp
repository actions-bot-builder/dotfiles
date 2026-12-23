#include <common-qt/theme.h>

#include <common-qt/text_utils.h>
#include <common-qt/widgets.h>

#include <QApplication>
#include <QFrame>
#include <QHeaderView>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTableView>

namespace CommonUi {

void applyTableStyle(QTableView *view, qreal fontPointSize) {
  if (!view) {
    return;
  }
  view->setProperty(CommonUi::StyleProperties::TableStyle, true);
  view->setProperty(CommonUi::StyleProperties::TableFontPointSize, fontPointSize);
  view->setTextElideMode(Qt::ElideRight);
  // A table row is one line cut with an ellipsis. QAbstractItemView wraps by
  // default, and a wrapped cell hides the tail the ellipsis was computed for.
  view->setWordWrap(false);

  if (!view->property(CommonUi::StyleProperties::TableElideDelegate).toBool() &&
      view->itemDelegate()->metaObject() == &QStyledItemDelegate::staticMetaObject) {
    class TableElideDelegate final : public QStyledItemDelegate {
    public:
      using QStyledItemDelegate::QStyledItemDelegate;

      void paint(QPainter *painter, const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override {
        // Qt also initializes the option when measuring contents. Elide only
        // the text we paint, using the final cell rectangle.
        QStyleOptionViewItem styled(option);
        initStyleOption(&styled, index);
        QStyle *style = styled.widget ? styled.widget->style() : QApplication::style();
        if (!styled.text.isEmpty() && styled.textElideMode == Qt::ElideRight) {
          const QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &styled,
                                                       styled.widget);
          styled.text = Text::elideRight(styled.text, styled.font, textRect.width());
          // The text already ends at the last fitting character.
          styled.textElideMode = Qt::ElideNone;
        }
        style->drawControl(QStyle::CE_ItemViewItem, &styled, painter, styled.widget);
      }
    };

    view->setItemDelegate(new TableElideDelegate(view));
    view->setProperty(CommonUi::StyleProperties::TableElideDelegate, true);
  }

  // The style renders every table at 0.5 pt below the UI size so a dense grid
  // stays readable.
  if (fontPointSize <= 0.0) {
    constexpr qreal kPointsPerPixel = 72.0 / 96.0;
    fontPointSize = themeFontPixelSize() * kPointsPerPixel - 1.0;
  }

  view->setShowGrid(false);
  if (!styleVariant(view)) {
    setStyleVariant(view, StyleVariant::Panel);
  }
  // The platform style paints QTableView frames with an opaque dark line even
  // under ProxyStyle. Keep the outer edge transparent; row/header painters
  // provide the table's visual separation.
  view->setFrameShape(QFrame::NoFrame);

  QFont headerFont = view->horizontalHeader()->font();
  headerFont.setPointSizeF(fontPointSize);
  view->horizontalHeader()->setFont(headerFont);
  view->horizontalHeader()->setFixedHeight(
      qMax(scalePx(18), QFontMetrics(headerFont).height() + 4));

  // A theme row height overrides the font-derived one; 0 restores whatever the
  // view used before the theme overrode it, so clearing the setting in the
  // editor is also live.
  const ThemeConfig themeConfig = currentThemeConfig();
  if (auto *rows = view->verticalHeader()) {
    if (themeConfig.tableRowHeightPx > 0) {
      if (!rows->property(StyleProperties::OriginalSectionSize).isValid()) {
        rows->setProperty(StyleProperties::OriginalSectionSize, rows->defaultSectionSize());
      }
      rows->setDefaultSectionSize(scalePx(themeConfig.tableRowHeightPx));
    } else if (rows->property(StyleProperties::OriginalSectionSize).isValid()) {
      rows->setDefaultSectionSize(rows->property(StyleProperties::OriginalSectionSize).toInt());
      rows->setProperty(StyleProperties::OriginalSectionSize, QVariant());
    }
  }
}

} // namespace CommonUi
