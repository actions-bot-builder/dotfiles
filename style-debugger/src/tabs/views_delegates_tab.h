#pragma once

#include <QWidget>

// Tab showcasing item views and delegates.

class QListView;
class QModelIndex;
class QStandardItemModel;

class ViewsDelegatesTab : public QWidget {
  Q_OBJECT
public:
  explicit ViewsDelegatesTab(QWidget *parent = nullptr);

signals:
  void statusMessage(const QString &message, bool isError = false);

private slots:
  void onInteractiveAction(const QModelIndex &index, int actionId);

private:
  void setupUi();

  QListView *m_listView1 = nullptr;
  QListView *m_listView2 = nullptr;
  QStandardItemModel *m_model1 = nullptr;
  QStandardItemModel *m_model2 = nullptr;
};
