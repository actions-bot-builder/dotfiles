#pragma once

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include <functional>

class QAbstractItemView;
class QAbstractItemModel;
class QEvent;
class QItemSelectionModel;
class QModelIndex;

namespace CommonUi {

/// Keeps a QAbstractItemView's extended selection in sync with stable string keys.
class ExtendedSelection : public QObject {
  Q_OBJECT
public:
  using KeyResolver = std::function<QString(const QModelIndex &)>;

  ExtendedSelection(QAbstractItemView *view, KeyResolver keyResolver,
                    QObject *parent = nullptr);

  QSet<QString> selectedKeys() const { return m_keys; }

  /// Replaces selection with rows matching `keys`.
  void setSelectedKeys(const QSet<QString> &keys);
  void clear();

signals:
  void selectedKeysChanged(const QSet<QString> &keys);

private:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void refreshViewModels();
  void applySelection();
  void syncFromView();

  QPointer<QAbstractItemView> m_view;
  QPointer<QItemSelectionModel> m_selectionModel;
  QPointer<QAbstractItemModel> m_model;
  KeyResolver m_keyResolver;
  QSet<QString> m_keys;
  bool m_applying = false;
  bool m_restoring = false;
};

}
