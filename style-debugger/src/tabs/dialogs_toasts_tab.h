#pragma once

#include <common-qt/hover_popover.h>
#include <common-qt/issue_log.h>

#include <QPointer>
#include <QWidget>

// Tab showcasing dialogs and toast notifications.

class QVBoxLayout;
class QShowEvent;

class DialogsToastsTab : public QWidget {
  Q_OBJECT
public:
  explicit DialogsToastsTab(CommonUi::IssueLog *issueLog, QWidget *parent = nullptr);

signals:
  void statusMessage(const QString &message, bool isError = false);

private slots:
  void showWarningToast();
  void showErrorToast();
  void showToastStack();
  void openIssuesDialog();
  void openSampleErrorDetailsDialog();
  void openSamplePreviewDialog();
  void showInteractiveHoverPopover();
  void openTagPopupBox();
  void openSelectionPopupBox();
  void openThemedDialog();
  void triggerDesktopNotification();
  void showSampleContextMenu(const QPoint &pos);

private:
  void setupUi();
  void showEvent(QShowEvent *event) override;

  CommonUi::IssueLog *m_issueLog = nullptr;
  QPointer<CommonUi::HoverPopover> m_hoverPopover;
  bool m_hasShownToastStack = false;
};
