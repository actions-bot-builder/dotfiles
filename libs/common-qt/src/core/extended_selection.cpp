#include "common-qt/extended_selection.h"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QEvent>
#include <QItemSelection>
#include <QItemSelectionModel>
#include <QTimer>

namespace CommonUi {

ExtendedSelection::ExtendedSelection(QAbstractItemView *view,
                                     KeyResolver keyResolver, QObject *parent)
    : QObject(parent), m_view(view), m_keyResolver(std::move(keyResolver)) {
  if (!m_view) {
    return;
  }
  m_view->installEventFilter(this);
  refreshViewModels();
  syncFromView();
}

bool ExtendedSelection::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_view &&
      (event->type() == QEvent::ChildAdded || event->type() == QEvent::ChildRemoved)) {
    QTimer::singleShot(0, this, [this]() { refreshViewModels(); });
  }
  return QObject::eventFilter(watched, event);
}

void ExtendedSelection::refreshViewModels() {
  if (!m_view) {
    return;
  }
  QItemSelectionModel *selectionModel = m_view->selectionModel();
  QAbstractItemModel *model = m_view->model();
  if (m_selectionModel == selectionModel && m_model == model) {
    return;
  }

  if (m_selectionModel) {
    QObject::disconnect(m_selectionModel, nullptr, this, nullptr);
  }
  if (m_model) {
    QObject::disconnect(m_model, nullptr, this, nullptr);
  }
  m_selectionModel = selectionModel;
  m_model = model;
  m_restoring = false;

  if (m_selectionModel) {
    connect(m_selectionModel, &QItemSelectionModel::selectionChanged, this,
            [this] { syncFromView(); });
  }
  if (m_model) {
    connect(m_model, &QAbstractItemModel::modelAboutToBeReset, this,
            [this] { m_restoring = true; });
    connect(m_model, &QAbstractItemModel::modelReset, this, [this] {
      applySelection();
      m_restoring = false;
    });
  }
  applySelection();
}

void ExtendedSelection::setSelectedKeys(const QSet<QString> &keys) {
  if (m_keys == keys) {
    return;
  }

  m_keys = keys;
  applySelection();
  emit selectedKeysChanged(m_keys);
}

void ExtendedSelection::clear() { setSelectedKeys({}); }

void ExtendedSelection::applySelection() {
  if (!m_view || !m_view->model() || !m_view->selectionModel()) {
    return;
  }

  m_applying = true;

  const QAbstractItemModel *model = m_view->model();
  QItemSelection selection;
  QModelIndex firstMatch;

  for (int row = 0; row < model->rowCount(); ++row) {
    const QModelIndex index = model->index(row, 0);
    if (!m_keys.contains(m_keyResolver(index))) {
      continue;
    }
    selection.select(index, index);
    if (!firstMatch.isValid()) {
      firstMatch = index;
    }
  }

  QItemSelectionModel *selectionModel = m_view->selectionModel();
  if (firstMatch.isValid()) {
    m_view->setCurrentIndex(firstMatch);
    selectionModel->select(selection, QItemSelectionModel::ClearAndSelect);
  } else {
    selectionModel->clearSelection();
    m_view->setCurrentIndex(QModelIndex());
  }

  m_applying = false;
}

void ExtendedSelection::syncFromView() {
  if (m_applying || m_restoring || !m_view || !m_view->selectionModel()) {
    return;
  }

  QSet<QString> keys;
  const QModelIndexList selectedIndexes =
      m_view->selectionModel()->selectedIndexes();
  for (const QModelIndex &index : selectedIndexes) {
    keys.insert(m_keyResolver(index));
  }

  if (keys == m_keys) {
    return;
  }

  m_keys = keys;
  emit selectedKeysChanged(m_keys);
}

}
