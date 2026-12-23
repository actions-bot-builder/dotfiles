#include <common-qt/selection_keeper.h>

#include <common-qt/widgets.h>
#include <QItemSelectionModel>
#include <QModelIndex>
#include <QPersistentModelIndex>
#include <QEvent>
#include <QTimer>

namespace CommonUi {

SelectionKeeper::SelectionKeeper(QAbstractItemView *view, KeyResolver keyOf, QObject *parent)
    : QObject(parent), m_view(view), m_keyOf(std::move(keyOf)) {
  if (!m_view) {
    return;
  }
  m_view->installEventFilter(this);
  connect(m_view, &QAbstractItemView::activated, this, [this](const QModelIndex &index) {
    onCurrentChanged(index);
  });
  refreshSelectionModel();
}

bool SelectionKeeper::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_view &&
      (event->type() == QEvent::ChildAdded || event->type() == QEvent::ChildRemoved)) {
    QTimer::singleShot(0, this, [this]() { refreshSelectionModel(); });
  }
  return QObject::eventFilter(watched, event);
}

void SelectionKeeper::refreshSelectionModel() {
  if (!m_view) {
    return;
  }
  QItemSelectionModel *selectionModel = m_view->selectionModel();
  if (m_selectionModel == selectionModel) {
    return;
  }
  if (m_selectionModel) {
    QObject::disconnect(m_selectionModel, nullptr, this, nullptr);
  }
  m_selectionModel = selectionModel;
  if (m_selectionModel) {
    connect(m_selectionModel, &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex &current, const QModelIndex &) { onCurrentChanged(current); });
  }
}

void SelectionKeeper::onCurrentChanged(const QModelIndex &current) {
  if (m_restoring || !current.isValid() || !m_keyOf) {
    return;
  }
  const QString key = m_keyOf(current);
  if (key.isEmpty() || key == m_key) {
    return;
  }
  m_key = key;
  emit keyChanged(m_key);
}

void SelectionKeeper::setKey(const QString &key) {
  if (key == m_key) {
    return;
  }
  m_key = key;
  emit keyChanged(m_key);
}

bool SelectionKeeper::restore() {
  if (!m_view || !m_view->model() || m_key.isEmpty() || !m_keyOf) {
    return false;
  }
  QAbstractItemModel *model = m_view->model();
  for (int row = 0; row < model->rowCount(); ++row) {
    const QModelIndex index = model->index(row, 0);
    if (m_keyOf(index) != m_key) {
      continue;
    }
    m_restoring = true;
    m_view->setCurrentIndex(index);
    m_restoring = false;
    // restore() is commonly called from modelReset, where a proxy model is
    // still finalising its mapping; scrolling then crashes. The selection is
    // set above, so the scroll can wait for the model to settle.
    const QPersistentModelIndex target(index);
    const QPointer<QAbstractItemView> view = m_view;
    QTimer::singleShot(0, this, [view, target]() {
      if (view && target.isValid()) {
        view->scrollTo(target);
      }
    });
    return true;
  }
  return false;
}

ExpandedStateKeeper::ExpandedStateKeeper(QTreeView *view, KeyResolver keyOf, QObject *parent)
    : QObject(parent), m_view(view), m_keyOf(std::move(keyOf)) {}

void ExpandedStateKeeper::visit(const QModelIndex &parent, QStringList &keys) const {
  if (!m_view || !m_view->model() || !m_keyOf) {
    return;
  }
  QAbstractItemModel *model = m_view->model();
  const int count = model->rowCount(parent);
  for (int row = 0; row < count; ++row) {
    const QModelIndex index = model->index(row, 0, parent);
    if (m_view->isExpanded(index)) {
      const QString key = m_keyOf(index);
      if (!key.isEmpty()) {
        keys.append(key);
      }
      visit(index, keys);
    }
  }
}

QStringList ExpandedStateKeeper::expandedKeys() const {
  QStringList keys;
  visit(QModelIndex(), keys);
  return keys;
}

void ExpandedStateKeeper::snapshot() {
  m_keys.clear();
  const QStringList keys = expandedKeys();
  for (const QString &key : keys) {
    m_keys.insert(key);
  }
}

void ExpandedStateKeeper::restore(const QStringList &keys) {
  if (!m_view || !m_view->model() || !m_keyOf) {
    return;
  }
  QSet<QString> wanted(keys.cbegin(), keys.cend());
  QAbstractItemModel *model = m_view->model();
  std::function<void(const QModelIndex &)> expand = [&](const QModelIndex &parent) {
    const int count = model->rowCount(parent);
    for (int row = 0; row < count; ++row) {
      const QModelIndex index = model->index(row, 0, parent);
      const QString key = m_keyOf(index);
      if (wanted.contains(key)) {
        m_view->setExpanded(index, true);
        expand(index);
      }
    }
  };
  expand(QModelIndex());
}

}
