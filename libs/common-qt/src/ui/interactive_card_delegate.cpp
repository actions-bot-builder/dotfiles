#include "common-qt/interactive_card_delegate.h"

#include <common-qt/widgets.h>

namespace CommonUi {

InteractiveCardDelegate::InteractiveCardDelegate(QObject *parent)
    : QStyledItemDelegate(parent) {}

CardAction InteractiveCardDelegate::actionAt(
    const QStyleOptionViewItem &option, const QModelIndex &index,
    const QPoint &position) const {
  for (const CardAction &area : actionAreas(option, index)) {
    if (area.actionId >= 0 && area.rect.contains(position)) {
      return area;
    }
  }
  return {};
}

bool InteractiveCardDelegate::editorEvent(QEvent *event,
                                          QAbstractItemModel *model,
                                          const QStyleOptionViewItem &option,
                                          const QModelIndex &index) {
  QWidget *viewport =
      option.widget ? const_cast<QWidget *>(option.widget) : nullptr;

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
      hoveredActionChanged(index, area.actionId,
                           mouseEvent->globalPosition().toPoint(), viewport);
    }

    if (mouseEvent->buttons() & Qt::LeftButton) {
      cardInteractionCancelled();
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

}