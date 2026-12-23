#pragma once

#include "common-qt/issue_log.h"

#include <QDialog>

class QListWidget;
class QPlainTextEdit;

namespace CommonUi {

/// Displays tracked issues with diagnostic details, Copy All, and Dismiss actions.
class IssuesDialog : public QDialog {
  Q_OBJECT
public:
  explicit IssuesDialog(IssueLog *log, QWidget *parent = nullptr);

private:
  void rebuildList();
  void updateDetail();
  void copyAll();
  void dismiss();

  IssueLog *m_log = nullptr;
  QListWidget *m_list = nullptr;
  QPlainTextEdit *m_detail = nullptr;
};

}