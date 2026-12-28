#include "main_window.h"
#include <common-qt/prelude.h>
#include <common-qt/ui.h>
#include <common-qt/code.h>

#include "main_window_internal.h"

#include "patch_engine.h"
#include "schema_validator.h"

#include <common-qt/async_task.h>
#include <common-qt/widgets.h>
#include <dotfiles-qt/update_notice.h>
#include <QAbstractItemView>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QListWidget>
#include <QProcess>
#include <QStandardPaths>



namespace Prompter {
namespace {

constexpr int kDebounceMs = 500;
class SeverityHighlighter : public QSyntaxHighlighter {
public:
  explicit SeverityHighlighter(QTextDocument *document) : QSyntaxHighlighter(document) {}

protected:
  void highlightBlock(const QString &text) override {
    static const QRegularExpression marker(QStringLiteral("\\[ERROR\\]"));
    QTextCharFormat format;
    format.setForeground(CommonUi::themeColor(CommonUi::ColorRole::ErrorText));
    format.setFontWeight(QFont::Bold);
    auto it = marker.globalMatch(text);
    while (it.hasNext()) {
      const QRegularExpressionMatch match = it.next();
      setFormat(match.capturedStart(), match.capturedLength(), format);
    }
  }
};

} // namespace

QString schemaFilePath(const QString &applicationDirectory) {
  const QByteArray override = qgetenv("PROMPTER_SCHEMA");
  if (!override.isEmpty()) {
    return QString::fromLocal8Bit(override);
  }

  const QString appDirectory = applicationDirectory.isEmpty()
                                   ? QCoreApplication::applicationDirPath()
                                   : applicationDirectory;
  const QStringList candidates{
      QDir(appDirectory).absoluteFilePath(QStringLiteral("aistudio_schema.json")),
      QDir(appDirectory).absoluteFilePath(QStringLiteral("../prompter/aistudio_schema.json")),
      QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                             QStringLiteral("prompter/aistudio_schema.json")),
      QDir(appDirectory)
          .absoluteFilePath(QStringLiteral("../share/prompter/aistudio_schema.json")),
      QDir::current().absoluteFilePath(QStringLiteral("prompter/aistudio_schema.json")),
      QDir::current().absoluteFilePath(QStringLiteral("aistudio_schema.json")),
      QStringLiteral(PROMPTER_SOURCE_DIR "/aistudio_schema.json"),
  };
  for (const QString &candidate : candidates) {
    if (QFileInfo::exists(candidate)) {
      return candidate;
    }
  }
  return candidates.first();
}

bool isValidContextRequestPayload(const QString &text, QJsonObject *planOut) {
  QString trimmed = text;
  if (!trimmed.isEmpty() && trimmed.front() == QChar(0xFEFF)) {
    trimmed.remove(0, 1);
  }
  trimmed = trimmed.trimmed();
  if (trimmed.isEmpty()) {
    return false;
  }

  // Accept only raw JSON objects or fenced JSON blocks so arbitrary prose or
  // previously copied context results (#1\n...) are never re-triggered.
  if (trimmed.startsWith(QStringLiteral("```"))) {
    const qsizetype firstNewline = trimmed.indexOf(QLatin1Char('\n'));
    if (firstNewline < 0) {
      return false;
    }
    const QString fenceTag = trimmed.mid(3, firstNewline - 3).trimmed().toLower();
    if (!fenceTag.isEmpty() && fenceTag != QStringLiteral("json")) {
      return false;
    }
  } else if (!trimmed.startsWith(QLatin1Char('{'))) {
    return false;
  }

  const ParseOutcome outcome = parseJsonWithRepairs(trimmed);
  if (!outcome.ok()) {
    return false;
  }

  const QJsonObject plan = outcome.plan;
  // Never accept responses that contain operations or a non-array operations field.
  if (plan.contains(QStringLiteral("operations"))) {
    const QJsonValue operationsValue = plan.value(QStringLiteral("operations"));
    if (!operationsValue.isArray() || !operationsValue.toArray().isEmpty()) {
      return false;
    }
  }

  const QJsonValue requestsValue = plan.value(QStringLiteral("context_requests"));
  if (!requestsValue.isArray()) {
    return false;
  }
  const QJsonArray requests = requestsValue.toArray();
  if (requests.isEmpty() || requests.size() > 20) {
    return false;
  }
  for (const QJsonValue &item : requests) {
    if (!item.isObject()) {
      return false;
    }
    try {
      (void)normalizeContextRequest(item.toObject());
    } catch (const std::exception &) {
      return false;
    }
  }

  const QString schemaPath = schemaFilePath();
  if (QFileInfo::exists(schemaPath)) {
    QFile schemaFile(schemaPath);
    if (schemaFile.open(QIODevice::ReadOnly)) {
      QJsonParseError schemaError;
      const QJsonDocument schemaDoc =
          QJsonDocument::fromJson(schemaFile.readAll(), &schemaError);
      if (schemaError.error == QJsonParseError::NoError && schemaDoc.isObject()) {
        QJsonObject schemaPlan = plan;
        if (!schemaPlan.contains(QStringLiteral("operations"))) {
          schemaPlan.insert(QStringLiteral("operations"), QJsonArray());
        }
        if (!validateAgainstSchema(schemaPlan, schemaDoc.object()).isEmpty()) {
          return false;
        }
      }
    }
  }

  if (planOut) {
    *planOut = plan;
  }
  return true;
}

MainWindow::MainWindow(const QString &initialDirectory, QWidget *parent)
    : QMainWindow(parent) {
  setWindowTitle(QStringLiteral("LLM Patch Prompter"));
  resize(1280, 900);
  initialDirectory_ = initialDirectory;
  debounceTimer_ = new QTimer(this);
  debounceTimer_->setSingleShot(true);
  debounceTimer_->setInterval(kDebounceMs);
  connect(debounceTimer_, &QTimer::timeout, this, [this]() { startDryRun(true); });

  buildUi();
  // Closing takes a second Escape: the first one is too easy to hit while
  // editing or dismissing a dialog.
  CommonUi::EscapeHandler::Options escape;
  escape.onDoubleEscape = []() { QApplication::quit(); };
  escape.doubleEscapeTimeoutMs = 600;
  CommonUi::EscapeHandler::install(this, escape);

  const bool restored = restoreSession();
  if (!restored) {
    setReport(QStringLiteral("Paste an LLM JSON response: validation and the dry run start "
                             "0.5 s after every change."));
    // The prompt clipboard payloads begin with a JSON "space" field. Load
    // only that known payload shape; ordinary clipboard contents stay untouched.
    QProcess clipboard;
    if (!qEnvironmentVariableIsSet("PROMPTER_DISABLE_AUTO_CLIPBOARD")) {
      clipboard.start(QStringLiteral("wl-paste"), {QStringLiteral("--no-newline")});
    }
    if (clipboard.state() != QProcess::NotRunning && clipboard.waitForFinished(500) &&
        clipboard.exitCode() == 0) {
      const QString text = QString::fromUtf8(clipboard.readAllStandardOutput());
      static const QRegularExpression promptPrefix(
          QStringLiteral("^\\{\\s*\"space\"\\s*:"));
      if (promptPrefix.match(text).hasMatch()) {
        setEditorText(text);
        if (parseCurrentEditor()) {
          startDryRun(true);
        }
      }
    }
  }
  DotfilesQt::UpdateNotice::attachTo(this, QStringLiteral("prompter"));
}

void MainWindow::buildUi() {
  auto *central = new QWidget(this);
  auto *rootLayout = new QVBoxLayout(central);

  auto *repositoryRow = new QHBoxLayout();
  auto *repositoryLabel = new QLabel(QStringLiteral("Repository"));
  CommonUi::setStyleVariant(repositoryLabel, CommonUi::StyleVariant::Section);
  repositoryRow->addWidget(repositoryLabel);
  repositoryEdit_ = new QLineEdit(initialDirectory_.isEmpty() ? QDir::currentPath()
                                                              : initialDirectory_);
  repositoryEdit_->setObjectName(QStringLiteral("repositoryEdit"));
  repositoryEdit_->setClearButtonEnabled(true);
  repositoryRow->addWidget(repositoryEdit_, 1);
  browseButton_ = new QPushButton(QStringLiteral("Browse…"));
  connect(browseButton_, &QPushButton::clicked, this, &MainWindow::browseRepository);
  repositoryRow->addWidget(browseButton_);
  rootLayout->addLayout(repositoryRow);

  auto *buttons = new QHBoxLayout();
  loadClipboardButton_ = new QPushButton(QStringLiteral("Load Clipboard"));
  connect(loadClipboardButton_, &QPushButton::clicked, this, &MainWindow::loadClipboard);
  buttons->addWidget(loadClipboardButton_);

  repairButton_ = new QPushButton(QStringLiteral("Repair / Format"));
  repairButton_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")));
  connect(repairButton_, &QPushButton::clicked, this, [this]() { startDryRun(false); });
  buttons->addWidget(repairButton_);

  applyButton_ = new QPushButton(QStringLiteral("Apply Patch"));
  applyButton_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Return")));
  applyButton_->setToolTip(
      QStringLiteral("Run a fresh dry run, confirm the operations, and apply them. For a "
                     "context-request response, gather the requested context and copy it "
                     "with wl-copy instead."));
  connect(applyButton_, &QPushButton::clicked, this, &MainWindow::startApply);
  applyButton_->setEnabled(false);
  connect(repositoryEdit_, &QLineEdit::textChanged, this,
          &MainWindow::updateApplyButtonState);
  connect(repositoryEdit_, &QLineEdit::textChanged, this, [this](const QString &path) {
    emit repositoryPathChanged(path.trimmed());
  });
  buttons->addWidget(applyButton_);

  buttons->addStretch(1);
  copyButton_ = new QPushButton(QStringLiteral("Copy Corrected JSON"));
  copyButton_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+C")));
  connect(copyButton_, &QPushButton::clicked, this, &MainWindow::copyCorrectedJson);
  buttons->addWidget(copyButton_);
  rootLayout->addLayout(buttons);

  auto *columns = new CommonUi::GripSplitter(Qt::Horizontal);

  auto *editorContainer = new QWidget();
  auto *editorLayout = new QVBoxLayout(editorContainer);
  editorLayout->setContentsMargins(0, 0, 0, 0);
  auto *editorLabel = new QLabel(QStringLiteral("LLM response JSON — paste here"));
  CommonUi::setStyleVariant(editorLabel, CommonUi::StyleVariant::Section);
  editorLayout->addWidget(editorLabel);
  editor_ = new CommonUi::CodeTextEdit();
  editor_->setLineWrapMode(QPlainTextEdit::NoWrap);
  editor_->setTabStopDistance(4 * editor_->fontMetrics().horizontalAdvance(QLatin1Char(' ')));
  editor_->setPlaceholderText(QStringLiteral("Paste the complete JSON response here…"));
  new CommonUi::SyntaxHighlighter(editor_->document(), QStringLiteral("JSON"));
  connect(editor_, &QPlainTextEdit::textChanged, this, &MainWindow::editorChanged);
  connect(editor_, &QPlainTextEdit::textChanged, this, &MainWindow::saveSession);
  editorLayout->addWidget(editor_);
  columns->addWidget(editorContainer);

  auto *reportContainer = new QWidget();
  auto *reportLayout = new QVBoxLayout(reportContainer);
  reportLayout->setContentsMargins(0, 0, 0, 0);
  auto *reportLabel =
      new QLabel(QStringLiteral("Validation and dry run (updates automatically)"));
  CommonUi::setStyleVariant(reportLabel, CommonUi::StyleVariant::Section);
  reportLayout->addWidget(reportLabel);
  report_ = new QPlainTextEdit();
  report_->setReadOnly(true);
  report_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  report_->setMaximumBlockCount(4000);
  new SeverityHighlighter(report_->document());
  reportLayout->addWidget(report_);
  columns->addWidget(reportContainer);

  auto *historyContainer = new QWidget();
  auto *historyLayout = new QVBoxLayout(historyContainer);
  historyLayout->setContentsMargins(0, 0, 0, 0);
  auto *historyLabel = new QLabel(QStringLiteral("Context requests"));
  CommonUi::setStyleVariant(historyLabel, CommonUi::StyleVariant::Section);
  historyLayout->addWidget(historyLabel);
  contextHistoryList_ = new QListWidget();
  contextHistoryList_->setObjectName(QStringLiteral("contextHistoryList"));
  contextHistoryList_->setUniformItemSizes(true);
  contextHistoryList_->setSelectionMode(QAbstractItemView::SingleSelection);
  connect(contextHistoryList_, &QListWidget::itemClicked, this,
          &MainWindow::contextHistoryItemClicked);
  connect(contextHistoryList_, &QListWidget::itemDoubleClicked, this,
          &MainWindow::contextHistoryItemDoubleClicked);
  historyLayout->addWidget(contextHistoryList_);
  columns->addWidget(historyContainer);

  columns->setStretchFactor(0, 3);
  columns->setStretchFactor(1, 2);
  columns->setStretchFactor(2, 2);
  columns->setSizes({580, 400, 260});

  auto *content = new CommonUi::GripSplitter(Qt::Vertical);
  content->addWidget(columns);

  auto *tableContainer = new QWidget();
  auto *tableLayout = new QVBoxLayout(tableContainer);
  tableLayout->setContentsMargins(0, 0, 0, 0);
  auto *tableLabel = new QLabel(
      QStringLiteral("Editable paths — change a cell to update the JSON. Failed dry-run "
                     "operations are listed first."));
  CommonUi::setStyleVariant(tableLabel, CommonUi::StyleVariant::Hint);
  tableLayout->addWidget(tableLabel);
  pathTable_ = new CommonUi::TableWidget(0, 5);
  pathTable_->setHorizontalHeaderLabels(
      {QStringLiteral("Section"), QStringLiteral("Operation"), QStringLiteral("Path / From"),
       QStringLiteral("To"), QStringLiteral("Status")});
  // No `::item` rule on purpose: Qt's stylesheet takes over item painting then,
  // which would swallow the red row backgrounds.
  pathTable_->verticalHeader()->setDefaultSectionSize(20);
  pathTable_->setColumnWidth(0, 90);
  pathTable_->setColumnWidth(1, 90);
  pathTable_->setColumnWidth(3, 240);
  pathTable_->setColumnWidth(4, 260);
  pathTable_->setResizableColumns(2);
  pathTable_->setMinimumHeight(260);
  connect(pathTable_, &QTableWidget::cellChanged, this, &MainWindow::pathCellChanged);
  tableLayout->addWidget(pathTable_);
  content->addWidget(tableContainer);

  content->setStretchFactor(0, 1);
  content->setStretchFactor(1, 2);
  content->setSizes({360, 560});
  rootLayout->addWidget(content, 1);
  setCentralWidget(central);
  statusBar()->showMessage(QStringLiteral("Ready"));
}

QStringList MainWindow::loadSchemaErrors(const QJsonObject &plan) const {
  const QString path = schemaFilePath();
  if (!QFileInfo::exists(path)) {
    return {QStringLiteral("Schema file not found: %1").arg(path)};
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {QStringLiteral("Could not load %1: %2").arg(path, file.errorString())};
  }
  QJsonParseError error;
  const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
  if (error.error != QJsonParseError::NoError) {
    return {QStringLiteral("Could not load %1: %2").arg(path, error.errorString())};
  }
  return validateAgainstSchema(plan, document.object());
}

QString MainWindow::repositoryPath() const {
  return repositoryEdit_ ? repositoryEdit_->text().trimmed() : QString();
}

void MainWindow::setEditorText(const QString &text) {
  updatingEditor_ = true;
  editor_->setPlainText(text);
  updatingEditor_ = false;
}

void MainWindow::setReport(const QString &text) {
  report_->setPlainText(text);
}

void MainWindow::appendReport(const QString &text) {
  report_->appendPlainText(QStringLiteral("\n\n") + text);
}

void MainWindow::saveSession() {
  QSaveFile file(sessionPath());
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return;
  }
  file.write(editor_->toPlainText().toUtf8());
  file.commit();
}

bool MainWindow::restoreSession() {
  QFile file(sessionPath());
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  const QString text = QString::fromUtf8(file.readAll());
  if (text.trimmed().isEmpty()) {
    return false;
  }
  setEditorText(text);
  parseCurrentEditor();
  statusBar()->showMessage(QStringLiteral("Restored the last response from %1")
                               .arg(sessionPath()));
  return true;
}

void MainWindow::editorChanged() {
  if (updatingEditor_) {
    return;
  }
  failedRows_.clear();
  contextRowStatus_.clear();
  contextRowTooltips_.clear();
  applyButton_->setEnabled(false);
  statusBar()->showMessage(QStringLiteral("JSON edited — auto-validating in 0.5s…"));
  debounceTimer_->start();
}

bool MainWindow::parseCurrentEditor() {
  const ParseOutcome outcome = parseJsonWithRepairs(editor_->toPlainText());
  if (!outcome.ok()) {
    hasPlan_ = false;
    plan_ = QJsonObject();
    schemaErrors_.clear();
    contextRowStatus_.clear();
    contextRowTooltips_.clear();
    pathTable_->setRowCount(0);
    applyButton_->setEnabled(false);

    QString detail = outcome.error;
    if (outcome.errorLine > 0 && outcome.errorColumn > 0) {
      detail += QStringLiteral("\n\nLocation: line %1, column %2.")
                    .arg(outcome.errorLine)
                    .arg(outcome.errorColumn);
      const QStringList lines = outcome.normalizedText.split(QLatin1Char('\n'));
      if (outcome.errorLine - 1 < lines.size()) {
        detail += QStringLiteral("\n\n%1\n%2^")
                      .arg(lines.at(outcome.errorLine - 1),
                           QString(outcome.errorColumn - 1, QLatin1Char(' ')));
      }
    }
    setReport(detail);
    statusBar()->showMessage(QStringLiteral("JSON is invalid; see the reported line and "
                                            "column."));
    return false;
  }

  plan_ = outcome.plan;
  hasPlan_ = true;
  schemaErrors_ = loadSchemaErrors(plan_);
  if (editor_->toPlainText() != outcome.normalizedText) {
    setEditorText(outcome.normalizedText);
  }
  populatePathTable();
  updateApplyButtonState();

  QStringList reportLines;
  if (outcome.repairs.isEmpty()) {
    reportLines.append(
        QStringLiteral("JSON parsed successfully; no syntax repairs were necessary."));
  } else {
    reportLines.append(QStringLiteral("JSON repairs / normalization:"));
    for (const QString &repair : outcome.repairs) {
      reportLines.append(QStringLiteral("  • %1").arg(repair));
    }
  }
  if (schemaErrors_.isEmpty()) {
    reportLines.append(
        QStringLiteral("\nSchema validation passed against prompter/aistudio_schema.json."));
  } else {
    reportLines.append(QStringLiteral("\nSchema findings:"));
    for (const QString &error : schemaErrors_) {
      reportLines.append(QStringLiteral("  • %1").arg(error));
    }
  }
  setReport(reportLines.join(QLatin1Char('\n')));
  statusBar()->showMessage(
      schemaErrors_.isEmpty()
          ? QStringLiteral("JSON parsed; schema valid")
          : QStringLiteral("JSON parsed; %1 schema issue(s)").arg(schemaErrors_.size()));
  return true;
}

QString MainWindow::planFingerprint(const QJsonObject &plan,
                                    const QString &repository) const {
  return prettyJson(plan) + QStringLiteral("\n") + canonicalRepository(repository.trimmed());
}

QString MainWindow::sessionPath() const {
  const QString sessionRoot =
      QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
          .filePath(QStringLiteral("prompter"));
  QDir().mkpath(sessionRoot);
  const QString repository = repositoryEdit_ && !repositoryEdit_->text().trimmed().isEmpty()
                                 ? repositoryEdit_->text().trimmed()
                                 : (initialDirectory_.isEmpty() ? QDir::currentPath()
                                                                : initialDirectory_);
  const QByteArray repoHash =
      QCryptographicHash::hash(canonicalRepository(repository).toUtf8(),
                               QCryptographicHash::Sha256);
  return QDir(sessionRoot).filePath(
      QStringLiteral("%1.json").arg(QString::fromLatin1(repoHash.toHex().left(16))));
}

void MainWindow::updateApplyButtonState() {
  if (!applyButton_) {
    return;
  }
  if (busy_ || !hasPlan_ || !schemaErrors_.isEmpty()) {
    applyButton_->setEnabled(false);
    return;
  }
  const QJsonValue requestsValue = plan_.value(QStringLiteral("context_requests"));
  const QJsonValue operationsValue = plan_.value(QStringLiteral("operations"));
  if (!requestsValue.isArray() || !operationsValue.isArray()) {
    applyButton_->setEnabled(false);
    return;
  }
  const bool hasRequests = !requestsValue.toArray().isEmpty();
  const bool hasOperations = !operationsValue.toArray().isEmpty();
  if (hasRequests && hasOperations) {
    applyButton_->setEnabled(false);
    return;
  }
  if (!hasRequests && !hasOperations) {
    applyButton_->setEnabled(false);
    return;
  }
  if (!semanticValidate(plan_).isEmpty()) {
    applyButton_->setEnabled(false);
    return;
  }
  if (hasOperations && !lastAppliedFingerprint_.isEmpty() &&
      planFingerprint(plan_, repositoryEdit_->text().trimmed()) ==
          lastAppliedFingerprint_) {
    applyButton_->setEnabled(false);
    return;
  }
  applyButton_->setEnabled(true);
}

void MainWindow::setBusy(bool busy) {
  busy_ = busy;
  const QList<QWidget *> widgets{repositoryEdit_, browseButton_, loadClipboardButton_,
                                 repairButton_, applyButton_, copyButton_, editor_,
                                 pathTable_};
  for (QWidget *widget : widgets) {
    widget->setEnabled(!busy);
  }
  if (!busy) {
    updateApplyButtonState();
  }
}

void MainWindow::browseRepository() {
  const QString selected = QFileDialog::getExistingDirectory(
      this, QStringLiteral("Choose repository root"),
      repositoryEdit_->text().isEmpty() ? QDir::currentPath() : repositoryEdit_->text());
  if (!selected.isEmpty()) {
    repositoryEdit_->setText(selected);
  }
}

void MainWindow::loadClipboard() {
  const QString text = QApplication::clipboard()->text();
  if (text.isEmpty()) {
    CommonUi::showInformation(this, QStringLiteral("Clipboard is empty"),
                             QStringLiteral("There is no text in the clipboard."));
    return;
  }
  setEditorText(text);
  if (parseCurrentEditor()) {
    startDryRun(true);
  }
}

void MainWindow::copyCorrectedJson() {
  if (!parseCurrentEditor() || !hasPlan_) {
    return;
  }
  const QString text = prettyJson(plan_);
  CommonUi::Clipboard::copyText(text,
                                QString::fromLatin1(CommonUi::Clipboard::kTextPlainUtf8),
                                CommonUi::Clipboard::CopyMode::Synchronous);
  QApplication::clipboard()->setText(text);
  setEditorText(text);
  statusBar()->showMessage(QStringLiteral("Corrected JSON copied to the clipboard."));
}

} // namespace Prompter
