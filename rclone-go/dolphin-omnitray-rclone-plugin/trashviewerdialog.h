// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef TRASHVIEWERDIALOG_H
#define TRASHVIEWERDIALOG_H

#include <QDialog>
#include <QPoint>
#include <QVector>

#include "rclonetrash.h"
#include "rootsconfig.h"

// Dialog for browsing and restoring trashed tracked files.

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

class TrashViewerDialog : public QDialog {
  Q_OBJECT

public:
  explicit TrashViewerDialog(const RootsConfig &config,
                             int initialRootIndex = -1,
                             QWidget *parent = nullptr);

private:
  void refresh();
  void applyFilter();
  void showContextMenu(const QPoint &position);
  void restoreSelected();
  void openWebClient();

  QComboBox *m_remoteCombo = nullptr;
  QPushButton *m_refreshButton = nullptr;
  QPushButton *m_webButton = nullptr;
  QLineEdit *m_searchEdit = nullptr;
  QLabel *m_statusLabel = nullptr;
  QTreeWidget *m_tree = nullptr;
  QVector<SyncRoot> m_roots;
  QVector<RcloneTrashItem> m_items;
  QString m_notice;
  QString m_operationNotice;
};

#endif // TRASHVIEWERDIALOG_H
