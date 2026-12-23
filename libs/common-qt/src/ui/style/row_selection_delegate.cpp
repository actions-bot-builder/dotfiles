#include <common-qt/row_selection_delegate.h>

#include <common-qt/theme.h>

// This file is compiled into the style objects, which the standalone plugin
// links without the widget library, so it names only what it uses.
#include <QAbstractItemView>
#include <QApplication>
#include <QEvent>
#include <QHeaderView>
#include <QModelIndex>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTableView>
#include <QTreeView>

namespace CommonUi {
namespace {

/// Matches the QTreeView::item radius in the shared stylesheet, so a rounded
/// row end looks the same as the rounded items around it.
constexpr qreal kRowRadius = 3.0;

/// Horizontal span of `index`'s row, in viewport coordinates: the whole row, so
/// the bar covers the tree's indentation and the space right of the last column
/// as well as the cells.
///
/// Column 0's item rect starts after the branch/indent area, so a span built
/// from the cells alone leaves a bare strip beside every node and every indented
/// leaf -- a second rectangle next to the highlighted one.
const QHeaderView *viewHeader(const QAbstractItemView *view) {
  if (!view) {
    return nullptr;
  }
  if (const auto *tree = qobject_cast<const QTreeView *>(view)) {
    return tree->header();
  }
  if (const auto *table = qobject_cast<const QTableView *>(view)) {
    return table->horizontalHeader();
  }
  return nullptr;
}

bool isFirstVisibleColumn(const QHeaderView *header, int column) {
  if (!header) {
    return column == 0;
  }
  const int visual = header->visualIndex(column);
  if (visual < 0) {
    return column == 0;
  }
  for (int v = 0; v < visual; ++v) {
    if (!header->isSectionHidden(header->logicalIndex(v))) {
      return false;
    }
  }
  return true;
}

bool isLastVisibleColumn(const QHeaderView *header, int column) {
  if (!header) {
    return true;
  }
  const int visual = header->visualIndex(column);
  if (visual < 0) {
    return true;
  }
  for (int v = visual + 1; v < header->count(); ++v) {
    if (!header->isSectionHidden(header->logicalIndex(v))) {
      return false;
    }
  }
  return true;
}

/// Portion of the row bar owned by `index`'s column. Restricting the fill to
/// each column's own slice keeps later columns from painting the bar over
/// earlier columns' text, while the first column still owns the indentation and
/// the last column still owns any trailing viewport width.
QRect rowSliceRect(const QStyleOptionViewItem &option, const QModelIndex &index) {
  const auto *view = qobject_cast<const QAbstractItemView *>(option.widget);
  if (!view || !view->viewport()) {
    return option.rect;
  }
  const QHeaderView *header = viewHeader(view);
  if (!header) {
    return option.rect;
  }

  const int left = isFirstVisibleColumn(header, index.column())
                       ? qMin(0, option.rect.left())
                       : option.rect.left();
  const int right = isLastVisibleColumn(header, index.column())
                        ? qMax(view->viewport()->rect().right(), option.rect.right())
                        : option.rect.right();
  return QRect(left, option.rect.top(), qMax(0, right - left + 1), option.rect.height());
}

QRect rowSpan(const QStyleOptionViewItem &option) {
  const auto *view = qobject_cast<const QAbstractItemView *>(option.widget);
  if (!view || !view->model() || !view->viewport()) {
    return option.rect;
  }

  QRect row = option.rect;
  row.setLeft(0);
  row.setRight(view->viewport()->rect().right());
  return row;
}

}
RowSelectionDelegate::RowSelectionDelegate(QObject *parent) : QStyledItemDelegate(parent) {}

namespace {

/// A tree paints its branches before the item delegates run, so a bar that
/// covers the indentation would hide the expand arrow of the row it highlights.
/// Drawing the branch again on top keeps the arrow while the row stays one
/// rectangle: the cell immediately left of column 0's item rect is the one that
/// holds it.
void redrawBranch(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) {
  const auto *view = qobject_cast<const QTreeView *>(option.widget);
  if (!view || index.column() != 0 || !view->model()->hasChildren(index)) {
    return;
  }

  const int indentation = view->indentation();
  const QRect cell(option.rect.left() - indentation, option.rect.top(), indentation,
                   option.rect.height());
  if (indentation <= 0 || cell.left() < 0) {
    return;
  }

  QStyleOptionViewItem branch;
  branch.initFrom(view);
  branch.rect = cell;
  branch.state = QStyle::State_Enabled | QStyle::State_Item;
  if (view->isExpanded(index)) {
    branch.state |= QStyle::State_Open;
  }
  branch.state |= QStyle::State_Children;
  painter->save();
  painter->setClipRect(cell);
  view->style()->drawPrimitive(QStyle::PE_IndicatorBranch, &branch, painter, view);
  painter->restore();
}

}
void paintTreeRowBar(QPainter *painter, const QStyleOptionViewItem &option, const QColor &color) {
  const QRect span = rowSpan(option);
  if (!span.isValid()) {
    return;
  }
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setPen(Qt::NoPen);
  painter->setBrush(color);
  painter->drawRoundedRect(span, kRowRadius, kRowRadius);
  painter->restore();
}

void paintItemViewRowBar(QPainter *painter, const QStyleOptionViewItem &option,
                         const QModelIndex &index, const QColor &color) {
  if (!painter) {
    return;
  }
  const QRect span = rowSpan(option);
  if (!span.isValid()) {
    return;
  }
  painter->save();
  painter->setClipRect(rowSliceRect(option, index), Qt::IntersectClip);
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setPen(Qt::NoPen);
  painter->setBrush(color);
  painter->drawRoundedRect(span, kRowRadius, kRowRadius);
  painter->restore();
}

void paintTreeBranch(QPainter *painter, const QStyleOptionViewItem &option,
                     const QModelIndex &index) {
  redrawBranch(painter, option, index);
}

void RowSelectionDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                                 const QModelIndex &index) const {
  const bool selected = option.state & QStyle::State_Selected;
  const bool hovered = option.state & QStyle::State_MouseOver;

  if (selected || hovered) {
    // Hover shares the row bar with the selection: on a selected row the
    // stylesheet's hover fill would otherwise sit inside the bar as a second
    // rounded rectangle with its own four corners. The shared painter clips to
    // this column's slice so painting column N never covers text drawn in
    // columns 0..N-1.
    paintItemViewRowBar(painter, option, index,
                        themeColor(selected ? ColorRole::Selection : ColorRole::ElevatedSurface));
  }

  QStyledItemDelegate::paint(painter, option, index);
  if (selected || hovered) {
    paintTreeBranch(painter, option, index);
  }
}

void RowSelectionDelegate::initStyleOption(QStyleOptionViewItem *option,
                                           const QModelIndex &index) const {
  QStyledItemDelegate::initStyleOption(option, index);
  // The base implementation re-reads State_Selected from the selection model,
  // and the view leaves its hover state in, so every cell would paint the
  // stylesheet's own rounded background over the bar drawn in paint(). The
  // selected text colour is the normal one, so dropping these states only drops
  // the duplicated background.
  option->state &= ~(QStyle::State_Selected | QStyle::State_MouseOver);
}

namespace {

class RowSelectionFilter : public QObject {
public:
  explicit RowSelectionFilter(QObject *parent) : QObject(parent) {}

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (event->type() == QEvent::Polish) {
      if (auto *view = qobject_cast<QTreeView *>(watched)) {
        installRowSelectionDelegate(view);
      }
    }
    return QObject::eventFilter(watched, event);
  }
};

}
void installRowSelectionDelegate(QTreeView *view) {
  if (!view || view->property(StyleProperties::RowSelectionDelegateInstalled).toBool()) {
    return;
  }
  const QStyledItemDelegate *current = qobject_cast<QStyledItemDelegate *>(view->itemDelegate());
  // Exact type, not a subclass: an app delegate draws its own rows.
  if (!current || current->metaObject() != &QStyledItemDelegate::staticMetaObject) {
    return;
  }
  view->setProperty(StyleProperties::RowSelectionDelegateInstalled, true);
  view->setItemDelegate(new RowSelectionDelegate(view));
}

void installRowSelection(QApplication *app) {
  if (!app || app->property(StyleProperties::RowSelectionDelegateInstalled).toBool()) {
    return;
  }
  app->setProperty(StyleProperties::RowSelectionDelegateInstalled, true);
  app->installEventFilter(new RowSelectionFilter(app));
  // Views built before applyTheme() already saw their Polish event.
  for (QWidget *widget : QApplication::allWidgets()) {
    if (auto *view = qobject_cast<QTreeView *>(widget)) {
      installRowSelectionDelegate(view);
    }
  }
}

}
