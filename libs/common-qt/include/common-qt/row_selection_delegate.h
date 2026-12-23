#pragma once

#include <QColor>
#include <QStyledItemDelegate>

class QApplication;
class QTreeView;

namespace CommonUi {

/// Paints a highlighted tree row as one bar: rounded at the row's outer ends,
/// square where its columns meet.
///
/// The stylesheet styles every cell on its own, so a selected row in a
/// multi-column tree comes out as a chain of rounded pills with a notch at each
/// column seam. This delegate draws the row's background once across the whole
/// span and then lets the cell paint its text over it. The cells themselves must
/// not paint a background of their own, or the row shows two rectangles: the bar
/// plus a per-cell box on top of it (visible as eight corners, and as a second
/// rounded box inside the bar whenever the hover fill differs from the selection
/// fill).
class RowSelectionDelegate : public QStyledItemDelegate {
  Q_OBJECT

public:
  explicit RowSelectionDelegate(QObject *parent = nullptr);

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;

protected:
  void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override;
};

/// Paints a tree row's background as one rounded bar spanning the whole row,
/// indentation included. A delegate that paints its own cells calls this
/// instead of filling the cell, so the row never shows two rectangles.
void paintTreeRowBar(QPainter *painter, const QStyleOptionViewItem &option,
                     const QColor &color);

/// Paints `index`'s slice of the row bar as one rounded bar spanning its item
/// view (tree or table), clipped to the slice so later columns never cover text
/// painted in earlier ones. Delegates that draw their own cells call this.
void paintItemViewRowBar(QPainter *painter, const QStyleOptionViewItem &option,
                         const QModelIndex &index, const QColor &color);

/// Redraws a branch node's expand arrow over a row bar: a tree paints its
/// branches before the delegates, so a bar that spans the indentation would
/// otherwise hide it.
void paintTreeBranch(QPainter *painter, const QStyleOptionViewItem &option,
                     const QModelIndex &index);

/// Gives `view` the shared row-selection painting. A view that already has its
/// own delegate (media thumbnails, cards) keeps it: those draw their own rows,
/// and the stylesheet is not what they follow.
void installRowSelectionDelegate(QTreeView *view);

/// Installs the delegate on every QTreeView of `app`, including the ones built
/// before the call. Called by applyTheme(); a second call is a no-op.
void installRowSelection(QApplication *app);

}