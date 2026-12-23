#include "common-qt/persistent_menu.h"

#include <QAction>
#include <QKeyEvent>
#include <QMouseEvent>

namespace CommonUi {

PersistentMenu::PersistentMenu(QWidget *parent) : QMenu(parent) {}

PersistentMenu::PersistentMenu(const QString &title, QWidget *parent)
    : QMenu(title, parent) {}

QAction *PersistentMenu::addCheckableAction(const QString &text, bool checked) {
  QAction *action = addAction(text);
  action->setCheckable(true);
  action->setChecked(checked);
  return action;
}

bool PersistentMenu::isToggleAction(const QAction *action) {
  return action && action->isEnabled() && action->isCheckable() && !action->menu();
}

void PersistentMenu::mouseReleaseEvent(QMouseEvent *event) {
  // QMenu::mouseReleaseEvent both triggers the entry under the cursor and hides
  // the menu. Triggering it here and returning early toggles the check state
  // while leaving the menu open; everything else keeps Qt's behaviour.
  if (event->button() == Qt::LeftButton) {
    QAction *action = actionAt(event->position().toPoint());
    if (isToggleAction(action)) {
      action->activate(QAction::Trigger);
      event->accept();
      return;
    }
  }
  QMenu::mouseReleaseEvent(event);
}

void PersistentMenu::keyPressEvent(QKeyEvent *event) {
  // Space/Enter activate the highlighted entry from the keyboard; keep the same
  // in-place toggle there so keyboard users are not forced to reopen the menu.
  QAction *action = activeAction();
  if (isToggleAction(action) &&
      (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
       event->key() == Qt::Key_Space)) {
    action->activate(QAction::Trigger);
    event->accept();
    return;
  }
  QMenu::keyPressEvent(event);
}

}