#include <common-qt/item_editor_guard.h>

#include <common-qt/widgets.h>

#include <QPointer>
#include <QMouseEvent>
#include <QWindow>

namespace CommonUi {

namespace {

/// The cell editor the view is currently editing: a cell widget or delegate
/// editor that holds focus. Cell widgets can live in the view for its whole
/// life, so presence alone does not mean an edit is in progress.
QWidget *focusedEditor(QAbstractItemView *view) {
  QWidget *focus = QApplication::focusWidget();
  if (focus && (focus == view || view->isAncestorOf(focus))) {
    for (QWidget *candidate = focus; candidate && candidate != view;
         candidate = candidate->parentWidget()) {
      if (qobject_cast<QLineEdit *>(candidate) || qobject_cast<QComboBox *>(candidate)) {
        return candidate;
      }
    }
  }

  // An open combo popup is a separate window and may own focus instead of
  // the editor combo. Only inspect the view's combo boxes while a popup is
  // actually active; ordinary application clicks stay O(1).
  QWidget *activePopup = QApplication::activePopupWidget();
  if (!activePopup) {
    return nullptr;
  }
  for (QComboBox *combo : view->findChildren<QComboBox *>()) {
    if (combo->view() && combo->view()->window() == activePopup) {
      return combo;
    }
  }
  return nullptr;
}

/// A combo's popup is a separate top-level window whose view is not an
/// ancestor of the combo. The application filter can see either its child
/// widget or, on native platforms, the popup's QWindow before Qt routes the
/// press to that widget.
bool isInsideComboPopup(const QWidget *editor, QObject *watched,
                        const QMouseEvent *mouseEvent) {
  const auto *combo = qobject_cast<const QComboBox *>(editor);
  if (!combo || !combo->view() || !watched) {
    return false;
  }
  const QWidget *popup = combo->view()->window();
  const QWidget *view = combo->view();
  const QWidget *viewport = combo->view()->viewport();
  if (const auto *pressed = qobject_cast<const QWidget *>(watched)) {
    if (pressed == popup || pressed == view || pressed == viewport ||
        popup->isAncestorOf(pressed) || view->isAncestorOf(pressed) ||
        viewport->isAncestorOf(pressed)) {
      return true;
    }
  }
  if (auto *pressedWindow = qobject_cast<QWindow *>(watched);
      pressedWindow && pressedWindow == popup->windowHandle() && mouseEvent) {
    const QPoint popupPosition = popup->mapFromGlobal(mouseEvent->globalPosition().toPoint());
    return popup->rect().contains(popupPosition);
  }
  return false;
}

class OutsideClickFilter : public QObject {
public:
  explicit OutsideClickFilter(QAbstractItemView *view) : QObject(view), m_view(view) {
    setObjectName(QStringLiteral("commonUiOutsideClickFilter"));
    qApp->installEventFilter(this);
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (event->type() != QEvent::MouseButtonPress || !m_view) {
      return false;
    }
    // Only commit an editor that is actually being edited. Without this, every
    // click in the window pulls focus back into the view, so the click never
    // lands in the field the user aimed at.
    QWidget *editor = focusedEditor(m_view);
    if (!editor) {
      return false;
    }
    auto *pressed = qobject_cast<QWidget *>(watched);
    const auto *mouseEvent = static_cast<const QMouseEvent *>(event);
    if (pressed && (pressed == editor || editor->isAncestorOf(pressed) ||
                    pressed == m_view ||
                    m_view->viewport()->isAncestorOf(pressed))) {
      return false;
    }
    if (isInsideComboPopup(editor, watched, mouseEvent)) {
      return false;
    }
    if (auto *combo = qobject_cast<QComboBox *>(editor);
        combo && combo->view() && combo->view()->isVisible()) {
      combo->hidePopup();
      if (pressed && pressed->focusPolicy() != Qt::NoFocus) {
        // Popup windows grab the mouse, so returning focus to the view here
        // can consume the outside click. Focus its intended target directly;
        // the delegate then closes the editor as it loses focus.
        pressed->setFocus(Qt::MouseFocusReason);
        return false;
      }
    }
    m_view->setFocus(Qt::MouseFocusReason);
    return false;
  }

private:
  QPointer<QAbstractItemView> m_view;
};

}
void commitItemEditorOnOutsideClick(QAbstractItemView *view) {
  static const char kInstalledProperty[] = "_commonUiItemEditorGuardInstalled";
  if (view && !view->property(kInstalledProperty).toBool()) {
    view->setProperty(kInstalledProperty, true);
    new OutsideClickFilter(view);
  }
}

}
