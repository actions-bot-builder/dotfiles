#include <common-qt/panel_focus_controller.h>

#include <common-qt/inline_completer.h>
#include <common-qt/widgets.h>
#include <QItemSelectionModel>

namespace CommonUi {

PanelFocusController::PanelFocusController(QObject *parent) : QObject(parent) {}

void PanelFocusController::addSearchSource(QLineEdit *source) {
  if (!source) {
    return;
  }
  m_search = source;
  // The first source is the default type target; a later source must override
  // it rather than silently keep the first.
  m_typeTarget = source;
  source->installEventFilter(this);
}

void PanelFocusController::addPanel(QAbstractItemView *view, bool activateOnEnter) {
  if (!view) {
    return;
  }
  m_panels.append({view, activateOnEnter});
  view->installEventFilter(this);
  if (view->viewport()) {
    view->viewport()->installEventFilter(this);
  }
}

void PanelFocusController::setTypeTarget(QLineEdit *target) {
  m_typeTarget = target ? target : m_search;
}

QLineEdit *PanelFocusController::typeTarget() const { return m_typeTarget; }

void PanelFocusController::setTabCyclesPanels(bool enabled) { m_tabCyclesPanels = enabled; }

void PanelFocusController::setDownEntersFirstPanel(bool enabled) {
  m_downEntersFirstPanel = enabled;
}

QAbstractItemView *PanelFocusController::focusedPanel() const {
  const int index = panelIndexOf(QApplication::focusWidget());
  return index >= 0 ? m_panels[index].view : nullptr;
}

int PanelFocusController::panelIndexOf(QWidget *widget) const {
  if (!widget) {
    return -1;
  }
  for (int i = 0; i < m_panels.size(); ++i) {
    QAbstractItemView *view = m_panels[i].view;
    if (view == widget || view->isAncestorOf(widget)) {
      return i;
    }
  }
  return -1;
}

bool PanelFocusController::isSearchWidget(QWidget *widget) const {
  return m_search && widget && (widget == m_search || m_search->isAncestorOf(widget));
}

QWidget *PanelFocusController::focusTargetFor(const Panel &panel) const {
  return panel.view;
}

void PanelFocusController::selectCurrentOrFirst(const Panel &panel) const {
  QAbstractItemView *view = panel.view;
  QItemSelectionModel *selection = view->selectionModel();
  if (!selection) {
    return;
  }
  QModelIndex current = view->currentIndex();
  if (!current.isValid() && view->model() && view->model()->rowCount() > 0) {
    current = view->model()->index(0, 0);
    view->setCurrentIndex(current);
  }
  if (current.isValid()) {
    selection->select(current, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  }
}

bool PanelFocusController::focusPanel(int index) {
  if (index < 0 || index >= m_panels.size()) {
    return false;
  }
  const Panel &panel = m_panels[index];
  focusTargetFor(panel)->setFocus(Qt::OtherFocusReason);
  selectCurrentOrFirst(panel);
  if (panel.view->viewport()) {
    panel.view->viewport()->update();
  }
  return true;
}

bool PanelFocusController::focusNext(int delta) {
  const int panelCount = m_panels.size();
  if (panelCount == 0) {
    return false;
  }
  const int currentPanel = panelIndexOf(QApplication::focusWidget());
  if (!m_search) {
    // Without a search field the panels are the whole ring; walking from
    // outside the panels enters at the first or last stop depending on
    // direction.
    if (currentPanel < 0) {
      return focusPanel(delta >= 0 ? 0 : panelCount - 1);
    }
    int nextPanel = (currentPanel + delta) % panelCount;
    if (nextPanel < 0) {
      nextPanel += panelCount;
    }
    return focusPanel(nextPanel);
  }
  // The search field is stop 0 and the panels follow, so Tab walks the whole
  // ring including the field.
  const int stops = panelCount + 1;
  const int currentStop = currentPanel >= 0 ? currentPanel + 1 : 0;
  int nextStop = (currentStop + delta) % stops;
  if (nextStop < 0) {
    nextStop += stops;
  }
  if (nextStop == 0) {
    m_search->setFocus(Qt::OtherFocusReason);
    m_search->selectAll();
    return true;
  }
  return focusPanel(nextStop - 1);
}

bool PanelFocusController::handleKey(QWidget *focused, QKeyEvent *event) {
  if (event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab) {
    if (event->key() == Qt::Key_Tab && event->modifiers() == Qt::NoModifier &&
        InlineCompleter::hasActiveSuggestion(focused)) {
      return false;
    }
    if (!m_tabCyclesPanels) {
      return false;
    }
    return focusNext(event->key() == Qt::Key_Backtab ? -1 : 1);
  }

  const int panelIndex = panelIndexOf(focused);
  if (panelIndex >= 0) {
    const Panel panel = m_panels[panelIndex];
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
      if (!panel.activateOnEnter) {
        return false;
      }
      emit panelActivated(panel.view);
      return true;
    }
    // Any printable key starts a new query instead of reaching the view's own
    // keyboard search, which would only select inside this panel.
    const Qt::KeyboardModifiers blocked =
        Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier;
    if (m_typeTarget && event->key() != Qt::Key_Space && !event->text().isEmpty() &&
        event->text().at(0).isPrint() && !(event->modifiers() & blocked)) {
      m_typeTarget->setFocus(Qt::OtherFocusReason);
      m_typeTarget->setText(m_typeTarget->text() + event->text());
      m_typeTarget->setCursorPosition(m_typeTarget->text().size());
      return true;
    }
    return false;
  }

  if (isSearchWidget(focused)) {
    if (m_downEntersFirstPanel && event->key() == Qt::Key_Down) {
      return focusPanel(0);
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
      emit searchSubmitted();
      return true;
    }
  }
  return false;
}

bool PanelFocusController::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() != QEvent::KeyPress) {
    return QObject::eventFilter(watched, event);
  }
  auto *widget = qobject_cast<QWidget *>(watched);
  if (!widget) {
    return QObject::eventFilter(watched, event);
  }
  return handleKey(widget, static_cast<QKeyEvent *>(event));
}

}