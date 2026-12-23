#include "common-qt/search_list_controller.h"

#include "common-qt/inline_completer.h"
#include "common-qt/search_line_edit.h"

#include <common-qt/widgets.h>
#include <QItemSelection>
#include <QItemSelectionModel>
#include <QModelIndex>
#include <QTableView>

namespace CommonUi {

namespace {

QString flushedText(const QKeyEvent *event) {
  const QString text = event->text();
  if (text.size() != 1 || !text.at(0).isPrint() || text.at(0) == QLatin1Char(' ')) {
    return {};
  }
  if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
    return {};
  }
  return text;
}

}
SearchListController::SearchListController(QLineEdit *search,
                                           QAbstractItemView *view,
                                           QObject *parent)
    : QObject(parent), m_view(view) {
  if (search) {
    addSearchSource(search);
  }
  if (m_view) {
    m_view->installEventFilter(this);
    if (m_view->viewport()) {
      m_view->viewport()->installEventFilter(this);
    }
  }
}

void SearchListController::addSearchSource(QLineEdit *search) {
  if (!search || searchSource(search)) {
    return;
  }
  m_searchSources.append(search);
  search->installEventFilter(this);
  if (!m_search) {
    m_search = search;
  }
  if (!m_activeSearch) {
    m_activeSearch = search;
  }
}

QLineEdit *SearchListController::searchSource(QObject *watched) const {
  for (const auto &source : m_searchSources) {
    if (source && source == watched) {
      return source.data();
    }
  }
  return nullptr;
}

QLineEdit *SearchListController::activeSearch() const {
  if (m_activeSearch) {
    return m_activeSearch.data();
  }
  if (!m_searchSources.isEmpty() && m_searchSources.first()) {
    return m_searchSources.first().data();
  }
  return m_search.data();
}

void SearchListController::setOptions(const Options &options) {
  m_options = options;
}

bool SearchListController::isViewObject(QObject *watched) const {
  return m_view && (watched == m_view || watched == m_view->viewport());
}

int SearchListController::rowCount() const {
  if (!m_view || !m_view->model()) {
    return 0;
  }
  return m_view->model()->rowCount(QModelIndex());
}

bool SearchListController::isRowHidden(int row) const {
  if (auto *list = qobject_cast<QListView *>(m_view.data())) {
    return list->isRowHidden(row);
  }
  if (auto *tree = qobject_cast<QTreeView *>(m_view.data())) {
    return tree->isRowHidden(row, QModelIndex());
  }
  if (auto *table = qobject_cast<QTableView *>(m_view.data())) {
    return table->isRowHidden(row);
  }
  return false;
}

int SearchListController::nextVisibleRow(int fromRow, int step) const {
  const int count = rowCount();
  for (int row = fromRow + step; row >= 0 && row < count; row += step) {
    if (!isRowHidden(row)) {
      return row;
    }
  }
  return -1;
}

QModelIndex SearchListController::firstVisibleIndex() const {
  const int row = nextVisibleRow(-1, 1);
  if (row < 0 || !m_view || !m_view->model()) {
    return {};
  }
  return m_view->model()->index(row, 0);
}

QModelIndex SearchListController::currentOrFirstIndex() const {
  if (!m_view || !m_view->model()) {
    return {};
  }
  const QModelIndex current = m_view->currentIndex();
  if (current.isValid()) {
    return current;
  }
  return firstVisibleIndex();
}

void SearchListController::focusList() {
  if (!m_view) {
    return;
  }
  if (m_options.selectFirstRowWhenFocusingList) {
    if (!m_view->currentIndex().isValid()) {
      const QModelIndex first = firstVisibleIndex();
      if (first.isValid()) {
        selectRow(first.row(), false);
      }
    }
  }
  m_view->setFocus();
}

void SearchListController::focusSearch() {
  QLineEdit *target = activeSearch();
  if (!target) {
    return;
  }
  target->setFocus();
  emit searchFocused();
}

void SearchListController::selectRow(int row, bool extendSelection) {
  if (!m_view || !m_view->model()) {
    return;
  }

  const QModelIndex index = m_view->model()->index(row, 0);
  if (!index.isValid()) {
    return;
  }

  m_view->setCurrentIndex(index);
  m_view->scrollTo(index, QAbstractItemView::EnsureVisible);

  QItemSelectionModel *selection = m_view->selectionModel();
  if (!selection) {
    return;
  }

  const bool extend =
      extendSelection && m_options.extendSelectionWithShift && m_anchorRow >= 0 &&
      m_anchorRow != row;
  if (extend) {
    const int start = qMin(m_anchorRow, row);
    const int end = qMax(m_anchorRow, row);
    const QItemSelection range(m_view->model()->index(start, 0),
                               m_view->model()->index(end, 0));
    selection->select(range, QItemSelectionModel::ClearAndSelect |
                                 QItemSelectionModel::Rows);
    return;
  }

  m_anchorRow = row;
  selection->select(index, QItemSelectionModel::ClearAndSelect |
                               QItemSelectionModel::Rows);
}

void SearchListController::moveSelection(int step, bool extendSelection) {
  if (!m_view) {
    return;
  }

  const int count = rowCount();
  if (count <= 0) {
    return;
  }

  const QModelIndex current = m_view->currentIndex();
  int target = -1;
  if (!current.isValid()) {
    target = nextVisibleRow(-1, 1);
  } else {
    target = nextVisibleRow(current.row(), step);
    if (target < 0) {
      // Clamp rather than wrap: a stray Down past the end would jump to the top.
      target = current.row();
    }
  }

  if (target >= 0) {
    selectRow(target, extendSelection);
  }
}

void SearchListController::flushPendingSearch() {
  auto *search = qobject_cast<SearchLineEdit *>(activeSearch());
  if (!search) {
    return;
  }
  if (search->flushFilter()) {
    emit searchFlushed();
  }
}

bool SearchListController::eventFilter(QObject *watched, QEvent *event) {
  // Resolve the source only for the two events this filter acts on. Every
  // widget drains events while it is being destroyed, and searchSource()
  // compares QPointer<QLineEdit>s, which downcasts an object whose vptr is
  // already QWidget's by then.
  if (event->type() != QEvent::FocusIn && event->type() != QEvent::KeyPress) {
    return QObject::eventFilter(watched, event);
  }

  QLineEdit *source = searchSource(watched);
  if (source && event->type() == QEvent::FocusIn) {
    m_activeSearch = source;
  }

  if (event->type() != QEvent::KeyPress) {
    return QObject::eventFilter(watched, event);
  }

  auto *keyEvent = static_cast<QKeyEvent *>(event);
  const int key = keyEvent->key();
  // Ctrl/Alt/Meta+Enter is an application action (open containing folder, …), not activation.
  const bool plainKey =
      !(keyEvent->modifiers() & (Qt::ControlModifier | Qt::AltModifier |
                                 Qt::MetaModifier));
  const bool enterKey =
      (key == Qt::Key_Return || key == Qt::Key_Enter) && plainKey;

  if (source) {
    m_activeSearch = source;
    if (m_options.tabFromSearchToList &&
        (key == Qt::Key_Tab || key == Qt::Key_Backtab)) {
      if (key == Qt::Key_Tab && keyEvent->modifiers() == Qt::NoModifier &&
          InlineCompleter::hasActiveSuggestion(source)) {
        return false;
      }
      focusList();
      return true;
    }

    if (m_options.searchNavigationMovesSelection &&
        (key == Qt::Key_Down || key == Qt::Key_Up)) {
      const bool extend = keyEvent->modifiers().testFlag(Qt::ShiftModifier);
      moveSelection(key == Qt::Key_Down ? 1 : -1, extend);
      if (m_options.focusListOnSearchNavigation) {
        focusList();
      }
      return true;
    }

    if (m_options.activateOnEnterInSearch && enterKey) {
      if (m_options.flushSearchBeforeActivate) {
        flushPendingSearch();
      }
      const QModelIndex index = currentOrFirstIndex();
      if (index.isValid()) {
        emit activated(index);
      }
      return true;
    }

    return QObject::eventFilter(watched, event);
  }

  if (!isViewObject(watched)) {
    return QObject::eventFilter(watched, event);
  }

  if (m_options.tabFromListToSearch &&
      (key == Qt::Key_Tab || key == Qt::Key_Backtab) && activeSearch()) {
    focusSearch();
    return true;
  }

  if (m_options.listUpToSearch && key == Qt::Key_Up && m_view &&
      activeSearch()) {
    const QModelIndex current = m_view->currentIndex();
    const QModelIndex first = firstVisibleIndex();
    if (current.isValid() && first.isValid() && current.row() == first.row()) {
      focusSearch();
      return true;
    }
  }

  if (m_options.activateOnEnterInList && enterKey) {
    if (m_options.flushSearchBeforeActivate) {
      flushPendingSearch();
    }
    const QModelIndex index = currentOrFirstIndex();
    if (index.isValid()) {
      emit activated(index);
    }
    return true;
  }

  if (m_options.typeToSearch) {
    QLineEdit *target = activeSearch();
    const QString text = flushedText(keyEvent);
    if (target && !text.isEmpty()) {
      target->setFocus();
      target->setText(target->text() + text);
      target->setCursorPosition(target->text().size());
      return true;
    }
  }

  return QObject::eventFilter(watched, event);
}

}