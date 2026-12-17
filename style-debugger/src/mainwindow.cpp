#include "mainwindow.h"
#include <common-qt/ui.h>
#include "tabs/common_components_tab.h"
#include "tabs/component_matrix_tab.h"
#include "tabs/dialogs_toasts_tab.h"
#include "tabs/editor_syntax_tab.h"
#include "tabs/ratings_meters_tab.h"
#include "tabs/standard_widgets_tab.h"
#include "tabs/theme_matrix_tab.h"
#include "tabs/views_delegates_tab.h"
#include "theme_editor_window.h"
#include "widget_debug_dialog.h"

#include <common-qt/browser_launcher.h>
#include <common-qt/window_chrome.h>
#ifdef STYLE_DEBUGGER_DOTFILES_BUILD
#include <dotfiles-qt/update_notice.h>
#endif

#include <common-qt/widgets.h>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent),
      m_issueLog(new CommonUi::IssueLog(this)),
      m_undoController(new CommonUi::UndoController(this)),
      m_undoStack(new QUndoStack(this)) {
  m_undoStack->setUndoLimit(50);
  m_undoController->registerStack(QStringLiteral("showcase"), m_undoStack);

  setupUi();
#ifdef STYLE_DEBUGGER_DOTFILES_BUILD
  DotfilesQt::UpdateNotice::attachTo(this, QStringLiteral("style-debugger"));
#endif

  if (QScreen *screen = QGuiApplication::screenAt(QCursor::pos())) {
    const QRect available = screen->availableGeometry();
    move(available.center() - rect().center());
  }

  CommonUi::EscapeHandler::install(
      this, {.onSingleEscape = nullptr,
             .onDoubleEscape = [this]() { close(); },
             .doubleEscapeTimeoutMs = 600});
}

MainWindow::~MainWindow() = default;

void MainWindow::setupUi() {
  setWindowTitle(QStringLiteral("Style Debugger"));
  resize(1440, 920);

  setupMenuBar();
  setupToolBar();
  setupStatusBar();

  auto *centralContainer = new QWidget(this);
  auto *rootLayout = new QVBoxLayout(centralContainer);
  rootLayout->setContentsMargins(8, 8, 8, 8);
  rootLayout->setSpacing(6);

  m_mainTabs = new CommonUi::TabWidget(centralContainer);
  m_mainTabs->setDocumentMode(true);

  m_standardWidgetsTab = new StandardWidgetsTab(this);
  connect(m_standardWidgetsTab, &StandardWidgetsTab::statusMessage, this,
          &MainWindow::onStatusMessage);
  m_mainTabs->addTab(m_standardWidgetsTab,
                     CommonUi::Icons::themeIcon({QStringLiteral("widgets")}),
                     QStringLiteral("Standard Widgets"));

  m_viewsDelegatesTab = new ViewsDelegatesTab(this);
  connect(m_viewsDelegatesTab, &ViewsDelegatesTab::statusMessage, this,
          &MainWindow::onStatusMessage);
  m_mainTabs->addTab(
      m_viewsDelegatesTab,
      CommonUi::Icons::themeIcon({QStringLiteral("view-list-details")},
                                 QStyle::SP_FileDialogListView),
      QStringLiteral("Views && Delegates"));

  m_commonComponentsTab = new CommonComponentsTab(this);
  connect(m_commonComponentsTab, &CommonComponentsTab::statusMessage, this,
          &MainWindow::onStatusMessage);
  m_mainTabs->addTab(m_commonComponentsTab,
                     CommonUi::Icons::themeIcon({QStringLiteral("applications-system")}),
                     QStringLiteral("Components"));

  m_componentMatrixTab = new ComponentMatrixTab(this);
  connect(m_componentMatrixTab, &ComponentMatrixTab::statusMessage, this,
          &MainWindow::onStatusMessage);
  m_mainTabs->addTab(
      m_componentMatrixTab,
      CommonUi::Icons::themeIcon({QStringLiteral("view-grid")}, QStyle::SP_FileDialogDetailedView),
      QStringLiteral("Component Matrix"));

  m_dialogsToastsTab = new DialogsToastsTab(m_issueLog, this);
  connect(m_dialogsToastsTab, &DialogsToastsTab::statusMessage, this,
          &MainWindow::onStatusMessage);
  m_mainTabs->addTab(
      m_dialogsToastsTab,
      CommonUi::Icons::themeIcon({QStringLiteral("dialog-information")},
                                 QStyle::SP_MessageBoxInformation),
      QStringLiteral("Dialogs && Toasts"));

  m_ratingsMetersTab = new RatingsMetersTab(this);
  m_mainTabs->addTab(m_ratingsMetersTab,
                     CommonUi::Icons::themeIcon({QStringLiteral("starred")}),
                     QStringLiteral("Score Badges && Meters"));

  m_themeMatrixTab = new ThemeMatrixTab(this);
  connect(m_themeMatrixTab, &ThemeMatrixTab::statusMessage, this,
          &MainWindow::onStatusMessage);
  m_mainTabs->addTab(m_themeMatrixTab,
                     CommonUi::Icons::themeIcon({QStringLiteral("color-management")}),
                     QStringLiteral("Theme && Contrast"));

  m_editorSyntaxTab = new EditorSyntaxTab(this);
  connect(m_editorSyntaxTab, &EditorSyntaxTab::statusMessage, this,
          &MainWindow::onStatusMessage);
  m_mainTabs->addTab(m_editorSyntaxTab,
                     CommonUi::Icons::themeIcon({QStringLiteral("accessories-text-editor")}),
                     QStringLiteral("Editor && Syntax"));

  rootLayout->addWidget(m_mainTabs, 1);
  setCentralWidget(centralContainer);

  m_statusController->setDefaultText(
      QStringLiteral("Ready"));
  m_statusController->revert();
}

void MainWindow::setupMenuBar() {
  QMenuBar *menuBar = this->menuBar();
  menuBar->setNativeMenuBar(false);

  QMenu *fileMenu = menuBar->addMenu(QStringLiteral("&File"));
  QAction *openBrowserAct = fileMenu->addAction(
      CommonUi::Icons::web(), QStringLiteral("Open Qt Desktop Services Docs"));
  connect(openBrowserAct, &QAction::triggered, this, []() {
    CommonUi::openUrlInBrowser(QStringLiteral("https://doc.qt.io/qt-6/qdesktopservices.html"));
  });

  QAction *revealAct = fileMenu->addAction(
      CommonUi::Icons::themeIcon({QStringLiteral("system-file-manager")}, QStyle::SP_DirIcon),
      QStringLiteral("Reveal Home in File Manager"));
  connect(revealAct, &QAction::triggered, this, []() {
    CommonUi::ShellActions::revealInFileManager(QDir::homePath());
  });

  fileMenu->addSeparator();
  QAction *inspectAct = fileMenu->addAction(
      CommonUi::Icons::themeIcon({QStringLiteral("edit-find")},
                                 QStyle::SP_FileDialogContentsView),
      QStringLiteral("Component Debug Tree..."));
  connect(inspectAct, &QAction::triggered, this, &MainWindow::openWidgetDebugDialog);

  fileMenu->addSeparator();
  QAction *quitAct = fileMenu->addAction(
      CommonUi::Icons::themeIcon({QStringLiteral("application-exit")},
                                 QStyle::SP_DialogCloseButton),
      QStringLiteral("Quit"));
  quitAct->setShortcut(QKeySequence(QStringLiteral("Ctrl+Q")));
  connect(quitAct, &QAction::triggered, this, &QWidget::close);

  QMenu *editMenu = menuBar->addMenu(QStringLiteral("&Edit"));
  editMenu->addAction(m_undoController->undoAction());
  editMenu->addAction(m_undoController->redoAction());

  QMenu *issuesMenu = menuBar->addMenu(QStringLiteral("&Issues"));
  QAction *addWarnAct = issuesMenu->addAction(
      CommonUi::issueSeverityIcon(CommonUi::IssueSeverity::Warning),
      QStringLiteral("Add warning"));
  connect(addWarnAct, &QAction::triggered, this, [this]() {
    addSampleIssue(CommonUi::IssueSeverity::Warning);
  });

  QAction *addErrAct = issuesMenu->addAction(
      CommonUi::issueSeverityIcon(CommonUi::IssueSeverity::Error),
      QStringLiteral("Add error"));
  connect(addErrAct, &QAction::triggered, this, [this]() {
    addSampleIssue(CommonUi::IssueSeverity::Error);
  });

  QAction *openIssuesAct = issuesMenu->addAction(QStringLiteral("View issues"));
  connect(openIssuesAct, &QAction::triggered, this, &MainWindow::openIssuesDialog);

  QAction *clearIssuesAct = issuesMenu->addAction(QStringLiteral("Clear Issues"));
  connect(clearIssuesAct, &QAction::triggered, m_issueLog, &CommonUi::IssueLog::clear);
}

void MainWindow::setupToolBar() {
  QToolBar *toolBar = addToolBar(QStringLiteral("Main Toolbar"));
  toolBar->setIconSize(QSize(18, 18));
  toolBar->setMovable(false);
  toolBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);

  toolBar->addAction(m_undoController->undoAction());
  toolBar->addAction(m_undoController->redoAction());
  auto *themeEditorButton = new CommonUi::SmallButton(QStringLiteral("Theme editor"), toolBar);
  themeEditorButton->setIcon(
      CommonUi::Icons::themeIcon({QStringLiteral("preferences-desktop-theme")}));
  connect(themeEditorButton, &QPushButton::clicked, this, &MainWindow::openThemeEditor);
  toolBar->addWidget(themeEditorButton);
}

void MainWindow::setupStatusBar() {
  QStatusBar *statusBar = this->statusBar();

  m_statusLabel = new QLabel(statusBar);
  m_statusController = new CommonUi::StatusController(
      m_statusLabel, CommonUi::TextStyles::Caption, this);
  // The sheet's `padding: 0 @space-4` was the label's own inset.
  m_statusLabel->setContentsMargins(CommonUi::scalePx(4), 0, CommonUi::scalePx(4), 0);
  statusBar->addWidget(m_statusLabel, 1);

  m_issueToolButton = new QToolButton(statusBar);
  m_issueToolButton->setAutoRaise(true);
  m_issueToolButton->setCursor(Qt::PointingHandCursor);
  m_issueToolButton->setIconSize(QSize(14, 14));
  m_issueToolButton->setToolTip(QStringLiteral("Application Issues"));
  m_issueToolButton->hide();
  connect(m_issueToolButton, &QToolButton::clicked, this, &MainWindow::openIssuesDialog);
  statusBar->addPermanentWidget(m_issueToolButton);

  connect(m_issueLog, &CommonUi::IssueLog::changed, this, [this]() {
    if (m_issueLog->isEmpty()) {
      m_issueToolButton->hide();
    } else {
      m_issueToolButton->setIcon(
          CommonUi::issueSeverityIcon(m_issueLog->highestSeverity()));
      m_issueToolButton->setText(
          QStringLiteral(" Issues (%1) ").arg(m_issueLog->totalCount()));
      m_issueToolButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
      m_issueToolButton->show();
    }
  });
}

void MainWindow::openThemeEditor() {
  // A modeless top-level window: the main window stays focusable and usable
  // while the theme is edited, and the preview covers both windows.
  if (!m_themeEditor) {
    m_themeEditor = new ThemeEditorWindow(this);
    m_themeEditor->resize(680, 860);
    connect(m_themeEditor, &ThemeEditorWindow::statusMessage, this,
            &MainWindow::onStatusMessage);
  }
  m_themeEditor->show();
  m_themeEditor->raise();
  m_themeEditor->activateWindow();
}

void MainWindow::openWidgetDebugDialog() {
  auto *dialog = new WidgetDebugDialog(this);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->show();
}

void MainWindow::openIssuesDialog() {
  auto *dialog = new CommonUi::IssuesDialog(m_issueLog, this);
  dialog->exec();
}

void MainWindow::onStatusMessage(const QString &message, bool isError) {
  if (isError) {
    m_statusController->showError(message, 4000);
  } else {
    m_statusController->showSuccess(message, 3000);
  }
}

void MainWindow::addSampleIssue(CommonUi::IssueSeverity severity) {
  static int counter = 1;
  const bool isErr = severity == CommonUi::IssueSeverity::Error;
  const QString key = QStringLiteral("issue_%1").arg(counter++);
  const QString summary = isErr ? QStringLiteral("Metadata unavailable")
                                : QStringLiteral("Some artwork is missing");
  const QString detail = isErr ? QStringLiteral("The catalog could not be reached. Try again.")
                               : QStringLiteral("Artwork could not be found for three items.");

  m_issueLog->add(key, severity, summary, detail);
  m_statusController->showWarning(QStringLiteral("Issue added"));
}
