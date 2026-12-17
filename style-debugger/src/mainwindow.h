#pragma once

#include <common-qt/issue_log.h>
#include <common-qt/status_controller.h>
#include <common-qt/tab_widget.h>
#include <common-qt/undo_controller.h>

#include <QLabel>
#include <QMainWindow>
#include <QPointer>
#include <QToolButton>
#include <QUndoStack>

class StandardWidgetsTab;
class ViewsDelegatesTab;
class CommonComponentsTab;
class DialogsToastsTab;
class ThemeMatrixTab;
class ThemeEditorWindow;
class EditorSyntaxTab;
class RatingsMetersTab;
class ComponentMatrixTab;

class MainWindow : public QMainWindow {
  Q_OBJECT
public:
  explicit MainWindow(QWidget *parent = nullptr);
  ~MainWindow() override;

private slots:
  void openThemeEditor();
  void openWidgetDebugDialog();
  void openIssuesDialog();
  void onStatusMessage(const QString &message, bool isError = false);
  void addSampleIssue(CommonUi::IssueSeverity severity);

private:
  void setupUi();
  void setupMenuBar();
  void setupToolBar();
  void setupStatusBar();

  CommonUi::TabWidget *m_mainTabs = nullptr;
  CommonUi::StatusController *m_statusController = nullptr;
  QLabel *m_statusLabel = nullptr;
  QToolButton *m_issueToolButton = nullptr;
  CommonUi::IssueLog *m_issueLog = nullptr;

  CommonUi::UndoController *m_undoController = nullptr;
  QUndoStack *m_undoStack = nullptr;
  QPointer<ThemeEditorWindow> m_themeEditor;

  StandardWidgetsTab *m_standardWidgetsTab = nullptr;
  ViewsDelegatesTab *m_viewsDelegatesTab = nullptr;
  CommonComponentsTab *m_commonComponentsTab = nullptr;
  DialogsToastsTab *m_dialogsToastsTab = nullptr;
  ThemeMatrixTab *m_themeMatrixTab = nullptr;
  RatingsMetersTab *m_ratingsMetersTab = nullptr;
  EditorSyntaxTab *m_editorSyntaxTab = nullptr;
  ComponentMatrixTab *m_componentMatrixTab = nullptr;
};
