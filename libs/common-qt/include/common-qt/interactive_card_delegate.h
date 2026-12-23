#pragma once

#include <common-qt/card_action.h>

#include <QModelIndex>
#include <QPersistentModelIndex>
#include <QRect>
#include <QString>
#include <QStyledItemDelegate>
#include <QVector>

class QWidget;

namespace CommonUi {

/// Base for card-style delegates that paint their own buttons and hit targets.
/// Subclasses describe the action areas; hover tracking, cursor changes and
/// click dispatch through actionClicked() are handled here.
class InteractiveCardDelegate : public QStyledItemDelegate {
  Q_OBJECT
public:
  explicit InteractiveCardDelegate(QObject *parent = nullptr);

  /// Asked on every hover/click to locate the target under the pointer.
  /// Earlier entries win when areas overlap.
  virtual QVector<CardAction> actionAreas(const QStyleOptionViewItem &option,
                                          const QModelIndex &index) const = 0;

  QModelIndex hoveredIndex() const { return m_hoveredIndex; }
  int hoveredActionId() const { return m_hoveredAction; }

  /// Hook for hover side effects, e.g. popovers. `actionId` is -1 when the
  /// pointer left every area.
  virtual void hoveredActionChanged(const QModelIndex &index, int actionId,
                                    const QPoint &globalPosition,
                                    QWidget *viewport) {
    Q_UNUSED(index);
    Q_UNUSED(actionId);
    Q_UNUSED(globalPosition);
    Q_UNUSED(viewport);
  }

  /// Called when the pointer drags with the left button held.
  virtual void cardInteractionCancelled() {}

signals:
  void actionClicked(const QModelIndex &index, int actionId);

protected:
  bool editorEvent(QEvent *event, QAbstractItemModel *model,
                   const QStyleOptionViewItem &option,
                   const QModelIndex &index) override;

private:
  CardAction actionAt(const QStyleOptionViewItem &option,
                      const QModelIndex &index, const QPoint &position) const;

  QPersistentModelIndex m_hoveredIndex;
  int m_hoveredAction = -1;
};

}