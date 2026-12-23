#pragma once

#include <common-qt/style_contract.h>

#include <QIcon>
#include <QList>
#include <QString>

#include <functional>
#include <optional>

class QTableView;
class QTableWidget;
class QWidget;

namespace CommonUi {

/// One button in a table's action column.
struct TableCellAction {
  QString text;
  QString objectName;
  QString tooltip;
  std::optional<StyleVariant> variant;
  QIcon icon;
  bool enabled = true;
  std::function<void()> handler;
};

/// Sizes an action column to its header and cell widgets using Qt's ResizeToContents.
/// Use after the column exists and before installing the cells.
void configureTableActionColumn(QTableView *table, int column);

/// Replaces a widget-table action cell and tells Qt to remeasure its contents.
void setTableActionCell(QTableWidget *table, int row, int column,
                        const QList<TableCellAction> &actions,
                        const QString &cellObjectName = QString());

/// Builds the transparent container a table puts in an action cell: one
/// SmallButton per action, in order from the leading edge, with a trailing
/// stretch absorbing the column's spare width. The buttons are a few pixels
/// shorter than the dense control height so their borders clear the row
/// separators. Object names survive, which keeps tests and screenshot tooling
/// able to find the row's controls.
QWidget *buildTableActionCell(QWidget *parent, const QList<TableCellAction> &actions,
                              const QString &cellObjectName = QString());

}
