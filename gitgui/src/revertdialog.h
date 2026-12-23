#pragma once

#include "gitrevert.h"

#include <QDialog>
#include <QList>
#include <QString>

class DiffView;
class QLabel;
class QPushButton;
class QTreeWidget;

/// Picks which of the selected changes to undo, showing for every file the
/// patch the revert would apply.
///
/// The dialog only chooses: nothing touches the repository until the caller
/// reads selectedItems() after accept(), so a cancelled dialog is always a no-op.
class RevertDialog : public QDialog {
  Q_OBJECT
public:
  RevertDialog(const QString &repoPath, const QList<GitItem> &items,
               QWidget *parent = nullptr);

  /// Every file the selection implies, including the ones that cannot be
  /// reverted, so the caller can report them instead of silently dropping them.
  const QList<RevertPlanItem> &plan() const { return m_plan; }

  /// The entries the user ticked, in plan order.
  QList<RevertPlanItem> selectedItems() const;

  /// Row-level accessors for callers and tests that drive the dialog without a
  /// mouse: the checkbox state is the only thing that decides what applies.
  int rowCount() const;
  bool rowChecked(int row) const;
  void setRowChecked(int row, bool checked);
  int rowForPath(const QString &filePath) const;
  QString previewForRow(int row) const;

private slots:
  void rebuildPreview();
  void updateConfirmState();

private:
  QList<RevertPlanItem> m_plan;
  QTreeWidget *m_list = nullptr;
  DiffView *m_preview = nullptr;
  QLabel *m_summary = nullptr;
  QPushButton *m_confirmBtn = nullptr;
};
