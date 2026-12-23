#include "common-qt/table_action_column.h"

#include <common-qt/small_button.h>
#include <common-qt/design_tokens.h>
#include <common-qt/theme.h>

#include <QHBoxLayout>
#include <QHeaderView>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTableWidget>

#include <algorithm>

namespace CommonUi {

namespace {

class ActionCellDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void updateEditorGeometry(QWidget *widget, const QStyleOptionViewItem &option,
                            const QModelIndex &) const override {
    // Qt measures the whole cell widget. Its own layout reserves the inset.
    widget->setGeometry(option.rect);
  }
};

}

void configureTableActionColumn(QTableView *table, int column) {
  table->setItemDelegateForColumn(column, new ActionCellDelegate(table));
  table->horizontalHeader()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
}

void setTableActionCell(QTableWidget *table, int row, int column,
                        const QList<TableCellAction> &actions, const QString &cellObjectName) {
  table->setCellWidget(row, column, buildTableActionCell(table, actions, cellObjectName));
  // Replacing only the widget updates the view, but the headers listen to the model.
  table->setItem(row, column, new QTableWidgetItem);
}

QWidget *buildTableActionCell(QWidget *parent, const QList<TableCellAction> &actions,
                              const QString &cellObjectName) {
  auto *cell = new QWidget(parent);
  if (!cellObjectName.isEmpty()) {
    cell->setObjectName(cellObjectName);
  }

  auto *layout = new QHBoxLayout(cell);
  // The buttons start at the column's leading edge; the trailing stretch takes
  // up the row's spare width so the actions never drift to the right.
  layout->setContentsMargins(scalePx(DesignTokens::Table::CellInsetHorizontal), 0,
                             scalePx(DesignTokens::Table::CellInsetHorizontal), 0);
  layout->setSpacing(scalePx(DesignTokens::Table::ActionButtonSpacing));

  for (const TableCellAction &spec : actions) {
    auto *button = spec.icon.isNull() ? new SmallButton(spec.text, cell)
                                      : new SmallButton(spec.icon, spec.text, cell);
    if (!spec.objectName.isEmpty()) {
      button->setObjectName(spec.objectName);
    }
    if (!spec.tooltip.isEmpty()) {
      button->setToolTip(spec.tooltip);
    }
    if (spec.variant) {
      setStyleVariant(button, *spec.variant);
    }
    // A dense action row inside a table row: a few pixels shorter than the
    // dense control height leaves air above and below, clear of the row rules.
    button->setFixedHeight(std::max(scalePx(DesignTokens::Table::ActionButtonMinHeight),
                                    smallControlHeight() - scalePx(DesignTokens::Table::ActionButtonInsetY)));
    button->setEnabled(spec.enabled);
    if (spec.enabled && spec.handler) {
      QObject::connect(button, &QPushButton::clicked, button, spec.handler);
    }
    layout->addWidget(button);
  }
  layout->addStretch(1);

  return cell;
}

}
