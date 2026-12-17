#pragma once

#include "gitsnapshot.h"

#include <QDialog>
#include <QHash>
#include <QList>
#include <QString>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTreeWidget;

namespace CommonUi {
class ConfirmButton;
}

/// Manages shadow-index working-tree snapshots for one repository.
///
/// Snapshots can be created and deleted live inside the dialog; restoring leaves
/// the repository untouched until the caller accepts and calls
/// `GitSnapshot::restore()` with `selectedSnapshot()` and `selectedChanges()`.
class SnapshotDialog : public QDialog {
  Q_OBJECT
public:
  explicit SnapshotDialog(const QString &repoPath, QWidget *parent = nullptr);

  GitSnapshotInfo selectedSnapshot() const;
  QList<SnapshotDiffItem> selectedChanges() const;

private slots:
  void onCreateSnapshot();
  void onDeleteSnapshot();
  void onSnapshotSelectionChanged();
  void onFileSelectionChanged();
  void updateRestoreState();

private:
  void reloadSnapshots(const QString &selectRef = QString());
  void rebuildFileList();

  QString m_repoPath;
  QString m_currentTreeSha;
  QList<GitSnapshotInfo> m_snapshots;
  QList<SnapshotDiffItem> m_currentDiffs;
  QHash<QString, QString> m_previewCache;

  QLineEdit *m_labelEdit = nullptr;
  QPushButton *m_createBtn = nullptr;
  CommonUi::ConfirmButton *m_deleteBtn = nullptr;
  QTreeWidget *m_snapshotList = nullptr;
  QLabel *m_summary = nullptr;
  QTreeWidget *m_fileList = nullptr;
  QPlainTextEdit *m_preview = nullptr;
  QPushButton *m_restoreBtn = nullptr;
};
