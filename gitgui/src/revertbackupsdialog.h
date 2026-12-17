#pragma once

#include "gitpatchbackup.h"

#include <QDialog>
#include <QList>
#include <QStringList>

class DiffView;
class QLabel;
class QPushButton;
class QTreeWidget;

/// Lists the stored diff backups of the open repositories. Several entries can
/// be ticked; their combined patch is previewed and applied on accept.
class RevertBackupsDialog : public QDialog {
  Q_OBJECT
public:
  explicit RevertBackupsDialog(const QStringList &repositoryRoots,
                               QWidget *parent = nullptr);

  int rowCount() const;
  bool rowChecked(int row) const;
  void setRowChecked(int row, bool checked);
  PatchBackupEntry entryAt(int row) const;
  QList<PatchBackupEntry> selectedEntries() const;
  QString combinedPatchText() const;

private slots:
  void updatePreview();
  void updateApplyState();

private:
  QList<PatchBackupEntry> m_entries;
  QString m_loadError;
  QTreeWidget *m_list = nullptr;
  DiffView *m_preview = nullptr;
  QLabel *m_summary = nullptr;
  QPushButton *m_applyBtn = nullptr;
};
