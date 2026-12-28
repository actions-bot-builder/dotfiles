// Prompter JSON, context, patch-application, and repository-tab regressions.
#include "context_gatherer.h"
#include "dry_run.h"
#include "json_parser.h"
#include "patch_engine.h"
#include "schema_validator.h"
#include "main_window.h"
#include "main_window_internal.h"
#include "prompter_window.h"

#include <common-qt/json_store.h>
#include <common-qt/tab_widget.h>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QStatusBar>
#include <QTableWidget>
#include <QClipboard>
#include <QDir>
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {

bool writeFile(const QString &path, const QByteArray &content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
         file.write(content) == content.size();
}

QByteArray readFile(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QJsonObject schema() {
  const QByteArray json = R"({
    "type": "object",
    "required": ["summary", "operations"],
    "properties": {
      "summary": {"type": "string"},
      "context_requests": {"type": "array"},
      "operations": {
        "type": "array",
        "items": {
          "type": "object",
          "required": ["op"],
          "properties": {
            "op": {"type": "string", "enum": ["create", "update"]}
          }
        }
      }
    }
  })";
  return QJsonDocument::fromJson(json).object();
}

} // namespace

class PrompterTest : public QObject {
  Q_OBJECT

private slots:
  void parsesFencedJsonAndRepairsTrailingComma();
  void repairsRawControlCharacterInString();
  void reportsInvalidJsonWithLocation();
  void schemaRequiresSummaryAndOperations();
  void schemaRejectsUnknownOperation();
  void schemaPathUsesCustomXdgDataHome();
  void contextReadUsesCompactLineNumbers();
  void contextReadRejectsPathEscape();
  void contextReadRejectsSymlinkEscape();
  void contextSearchOmitsOptionNoise();
  void patchUpdateAppliesEdits();
  void patchPartialUpdateReturnsRetryPlan();
  void patchCreateRenameDelete();
  void patchRejectsSymlinkedTarget();
  void patchRejectsPathTraversal();
  void patchRejectsSymlinkedParentEscape();
  void patchPreservesFilePermissions();
  void unifiedDiffShowsPostApplyState();
  void dryRunSimulatesOrderedEdits();
  void dryRunRejectsMixedResponse();
  void repositoryChangesUpdateTheOpenTabAndPersistence();
  void contextRequestPayloadValidation();
  void clipboardContextRunsOnActiveTabAndSupportsClickAndDoubleClick();
  void autoDryRunSkipsContextRequests();
};

void PrompterTest::repositoryChangesUpdateTheOpenTabAndPersistence() {
  struct ClipboardEnvRestore {
    QByteArray value = qgetenv("PROMPTER_DISABLE_AUTO_CLIPBOARD");
    bool wasSet = qEnvironmentVariableIsSet("PROMPTER_DISABLE_AUTO_CLIPBOARD");
    ~ClipboardEnvRestore() {
      if (wasSet) {
        qputenv("PROMPTER_DISABLE_AUTO_CLIPBOARD", value);
      } else {
        qunsetenv("PROMPTER_DISABLE_AUTO_CLIPBOARD");
      }
    }
  } restoreClipboardEnv;
  qputenv("PROMPTER_DISABLE_AUTO_CLIPBOARD", "1");
  QTemporaryDir original;
  QTemporaryDir selected;
  QVERIFY(original.isValid());
  QVERIFY(selected.isValid());

  Prompter::PrompterWindow window(original.path());
  auto *tabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(tabs);
  QCOMPARE(tabs->count(), 1);
  auto *view = qobject_cast<Prompter::MainWindow *>(tabs->widget(0));
  QVERIFY(view);
  auto *repositoryEdit = view->findChild<QLineEdit *>(QStringLiteral("repositoryEdit"));
  QVERIFY(repositoryEdit);

  repositoryEdit->setText(selected.path());
  const QString canonical = QFileInfo(selected.path()).canonicalFilePath();
  QCOMPARE(view->property("repositoryPath").toString(), canonical);
  QCOMPARE(tabs->tabToolTip(0), QDir::toNativeSeparators(canonical));
  const QString storage = CommonUi::JsonStore::cachePath(
      QStringLiteral("prompter"), QStringLiteral("open_repositories.json"));
  QCOMPARE(CommonUi::JsonStore::readArray(storage).first().toString(), canonical);

  Prompter::PrompterWindow restoredWindow;
  auto *restoredTabs =
      restoredWindow.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(restoredTabs);
  QCOMPARE(restoredTabs->count(), 1);
  auto *restoredView = qobject_cast<Prompter::MainWindow *>(restoredTabs->widget(0));
  QVERIFY(restoredView);
  QCOMPARE(restoredView->repositoryPath(), canonical);
}

void PrompterTest::contextRequestPayloadValidation() {
  QJsonObject plan;
  const QString validWithEmptyOps = QStringLiteral(
      R"({"summary":"read notes","operations":[],"context_requests":[{"op":"read","path":"notes.txt"}]})");
  QVERIFY(Prompter::isValidContextRequestPayload(validWithEmptyOps, &plan));
  QCOMPARE(plan.value(QStringLiteral("context_requests")).toArray().size(), 1);

  const QString validWithoutOps = QStringLiteral(
      R"({"summary":"read notes","context_requests":[{"op":"read","path":"notes.txt"}]})");
  QVERIFY(Prompter::isValidContextRequestPayload(validWithoutOps));

  const QString validFenced = QStringLiteral("```json\n") + validWithEmptyOps +
                              QStringLiteral("\n```");
  QVERIFY(Prompter::isValidContextRequestPayload(validFenced));

  const QString withOps = QStringLiteral(
      R"({"summary":"patch","operations":[{"op":"delete","path":"notes.txt"}],"context_requests":[{"op":"read","path":"notes.txt"}]})");
  QVERIFY(!Prompter::isValidContextRequestPayload(withOps));

  const QString opsOnly = QStringLiteral(
      R"({"summary":"patch","operations":[{"op":"delete","path":"notes.txt"}],"context_requests":[]})");
  QVERIFY(!Prompter::isValidContextRequestPayload(opsOnly));

  const QString nonArrayOps = QStringLiteral(
      R"({"summary":"bad","operations":{},"context_requests":[{"op":"read","path":"notes.txt"}]})");
  QVERIFY(!Prompter::isValidContextRequestPayload(nonArrayOps));

  const QString gatheredOutput = QStringLiteral("#1\nnotes.txt:1-1\n1|") + validWithEmptyOps;
  QVERIFY(!Prompter::isValidContextRequestPayload(gatheredOutput));

  const QString badGit = QStringLiteral(
      R"({"summary":"bad git","operations":[],"context_requests":[{"op":"git","args":["push"]}]})");
  QVERIFY(!Prompter::isValidContextRequestPayload(badGit));
}

void PrompterTest::clipboardContextRunsOnActiveTabAndSupportsClickAndDoubleClick() {
  struct ClipboardEnvRestore {
    QByteArray value = qgetenv("PROMPTER_DISABLE_AUTO_CLIPBOARD");
    bool wasSet = qEnvironmentVariableIsSet("PROMPTER_DISABLE_AUTO_CLIPBOARD");
    ~ClipboardEnvRestore() {
      if (wasSet) {
        qputenv("PROMPTER_DISABLE_AUTO_CLIPBOARD", value);
      } else {
        qunsetenv("PROMPTER_DISABLE_AUTO_CLIPBOARD");
      }
    }
  } restoreClipboardEnv;
  qputenv("PROMPTER_DISABLE_AUTO_CLIPBOARD", "1");

  QTemporaryDir repo;
  QVERIFY(repo.isValid());
  QVERIFY(writeFile(repo.filePath(QStringLiteral("sample.txt")), "hello\nworld\n"));

  Prompter::PrompterWindow window(repo.path());
  auto *tabs = window.findChild<CommonUi::TabWidget *>(QStringLiteral("repositoryTabs"));
  QVERIFY(tabs);
  auto *view = qobject_cast<Prompter::MainWindow *>(tabs->currentWidget());
  QVERIFY(view);
  auto *history = view->findChild<QListWidget *>(QStringLiteral("contextHistoryList"));
  QVERIFY(history);
  auto *table = view->findChild<QTableWidget *>();
  QVERIFY(table);

  const QString patchJson = QStringLiteral(
      R"({"summary":"must not run","operations":[{"op":"create","path":"created.txt","content":"x"}],"context_requests":[]})");
  window.processClipboardText(patchJson);
  QTest::qWait(100);
  QCOMPARE(history->count(), 0);
  QVERIFY(!QFileInfo::exists(repo.filePath(QStringLiteral("created.txt"))));

  const QString contextJson = QStringLiteral(
      R"({"summary":"Read sample","operations":[],"context_requests":[{"op":"read","path":"sample.txt","start":1,"end":2}]})");
  window.processClipboardText(contextJson);
  QTRY_COMPARE_WITH_TIMEOUT(history->count(), 1, 5000);

  QListWidgetItem *item = history->item(0);
  QVERIFY(item);
  QVERIFY(QRegularExpression(QStringLiteral("^\\d{2}:\\d{2}  Read sample$"))
              .match(item->text())
              .hasMatch());

  emit history->itemClicked(item);
  QCOMPARE(table->rowCount(), 1);
  QCOMPARE(table->item(0, 0)->text(), QStringLiteral("Context"));
  QCOMPARE(table->item(0, 1)->text(), QStringLiteral("read"));
  QCOMPARE(table->item(0, 2)->text(), QStringLiteral("sample.txt"));
  QVERIFY(table->item(0, 4)->text().contains(QStringLiteral("hello")));

  QApplication::clipboard()->clear();
  emit history->itemDoubleClicked(item);
  const QString copied = QApplication::clipboard()->text();
  QVERIFY(copied.contains(QStringLiteral("sample.txt:1-2")));
  QVERIFY(copied.contains(QStringLiteral("1|hello")));
  QVERIFY(copied.contains(QStringLiteral("2|world")));

  // Re-observing our own copied payload must not re-trigger context gathering.
  window.processClipboardText(copied);
  QTest::qWait(100);
  QCOMPARE(history->count(), 1);
}

void PrompterTest::autoDryRunSkipsContextRequests() {
  struct ClipboardEnvRestore {
    QByteArray value = qgetenv("PROMPTER_DISABLE_AUTO_CLIPBOARD");
    bool wasSet = qEnvironmentVariableIsSet("PROMPTER_DISABLE_AUTO_CLIPBOARD");
    ~ClipboardEnvRestore() {
      if (wasSet) {
        qputenv("PROMPTER_DISABLE_AUTO_CLIPBOARD", value);
      } else {
        qunsetenv("PROMPTER_DISABLE_AUTO_CLIPBOARD");
      }
    }
  } restoreClipboardEnv;
  qputenv("PROMPTER_DISABLE_AUTO_CLIPBOARD", "1");

  QTemporaryDir repo;
  QVERIFY(repo.isValid());
  Prompter::MainWindow window(repo.path());
  const auto textEdits = window.findChildren<QPlainTextEdit *>();
  QPlainTextEdit *editor = nullptr;
  QPlainTextEdit *report = nullptr;
  for (QPlainTextEdit *widget : textEdits) {
    if (widget->isReadOnly()) {
      report = widget;
    } else {
      editor = widget;
    }
  }
  QVERIFY(editor);
  QVERIFY(report);
  QVERIFY(editor != report);

  editor->setPlainText(QStringLiteral(
      R"({"summary":"read","operations":[],"context_requests":[{"op":"read","path":"missing.txt"}]})"));
  QTest::qWait(800);
  QVERIFY2(report->toPlainText().contains(QStringLiteral("JSON parsed")),
           qPrintable(QStringLiteral("status=%1\neditor=%2\nreport=%3")
                          .arg(window.statusBar()->currentMessage(),
                               editor->toPlainText(), report->toPlainText())));
  QVERIFY2(!report->toPlainText().contains(QStringLiteral("Dry run complete")),
           qPrintable(report->toPlainText()));
  QVERIFY2(!report->toPlainText().contains(QStringLiteral("Dry run in progress")),
           qPrintable(report->toPlainText()));

  editor->setPlainText(QStringLiteral(
      R"({"summary":"create","operations":[{"op":"create","path":"new.txt","content":"hi"}],"context_requests":[]})"));
  QTRY_VERIFY2_WITH_TIMEOUT(
      report->toPlainText().contains(QStringLiteral("Dry run complete")),
      qPrintable(QStringLiteral("status=%1\neditor=%2\nreport=%3")
                     .arg(window.statusBar()->currentMessage(),
                          editor->toPlainText(), report->toPlainText())),
      5000);
}

void PrompterTest::parsesFencedJsonAndRepairsTrailingComma() {
  const Prompter::ParseOutcome outcome = Prompter::parseJsonWithRepairs(
      QStringLiteral("```json\n{\"summary\":\"x\",\"operations\":[],"
                     "\"context_requests\":[],}\n```"));
  QVERIFY2(outcome.ok(), qPrintable(outcome.error));
  QCOMPARE(outcome.plan.value(QStringLiteral("summary")).toString(), QStringLiteral("x"));
  QVERIFY(!outcome.repairs.isEmpty());
}

void PrompterTest::repairsRawControlCharacterInString() {
  const QString raw = QStringLiteral("{\"summary\":\"line1\nline2\",\"operations\":[]}");
  const Prompter::ParseOutcome outcome = Prompter::parseJsonWithRepairs(raw);
  QVERIFY2(outcome.ok(), qPrintable(outcome.error));
  QCOMPARE(outcome.plan.value(QStringLiteral("summary")).toString(),
           QStringLiteral("line1\nline2"));
}

void PrompterTest::reportsInvalidJsonWithLocation() {
  const Prompter::ParseOutcome outcome =
      Prompter::parseJsonWithRepairs(QStringLiteral("{\n  \"summary\": ,\n}"));
  QVERIFY(!outcome.ok());
  QVERIFY(outcome.errorLine > 0);
  QVERIFY(outcome.errorColumn > 0);
}

void PrompterTest::schemaRequiresSummaryAndOperations() {
  const QJsonObject plan{{QStringLiteral("operations"), QJsonArray()}};
  const QStringList errors = Prompter::validateAgainstSchema(plan, schema());
  QCOMPARE(errors.size(), 1);
  QVERIFY(errors.first().contains(QStringLiteral("summary")));
}

void PrompterTest::schemaRejectsUnknownOperation() {
  const QJsonObject plan{
      {QStringLiteral("summary"), QStringLiteral("x")},
      {QStringLiteral("operations"),
       QJsonArray{QJsonObject{{QStringLiteral("op"), QStringLiteral("explode")}}}}};
  const QStringList errors = Prompter::validateAgainstSchema(plan, schema());
  QVERIFY(!errors.isEmpty());
  QVERIFY(errors.first().contains(QStringLiteral("allowed values")));
}

void PrompterTest::schemaPathUsesCustomXdgDataHome() {
  struct EnvironmentRestore {
    QByteArray dataHome = qgetenv("XDG_DATA_HOME");
    bool hadDataHome = qEnvironmentVariableIsSet("XDG_DATA_HOME");
    QByteArray schemaOverride = qgetenv("PROMPTER_SCHEMA");
    bool hadSchemaOverride = qEnvironmentVariableIsSet("PROMPTER_SCHEMA");
    bool testMode = QStandardPaths::isTestModeEnabled();

    ~EnvironmentRestore() {
      if (hadDataHome) {
        qputenv("XDG_DATA_HOME", dataHome);
      } else {
        qunsetenv("XDG_DATA_HOME");
      }
      if (hadSchemaOverride) {
        qputenv("PROMPTER_SCHEMA", schemaOverride);
      } else {
        qunsetenv("PROMPTER_SCHEMA");
      }
      QStandardPaths::setTestModeEnabled(testMode);
    }
  } restoreEnvironment;

  QTemporaryDir dataHome;
  QVERIFY(dataHome.isValid());
  const QString expected =
      dataHome.filePath(QStringLiteral("prompter/aistudio_schema.json"));
  QVERIFY(writeFile(expected, "{}"));
  QStandardPaths::setTestModeEnabled(false);
  qputenv("XDG_DATA_HOME", dataHome.path().toUtf8());
  qunsetenv("PROMPTER_SCHEMA");

  QCOMPARE(QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                                  QStringLiteral("prompter/aistudio_schema.json")),
           expected);
  QVERIFY(!qEnvironmentVariableIsSet("PROMPTER_SCHEMA"));
  QCOMPARE(Prompter::schemaFilePath(
               dataHome.filePath(QStringLiteral("isolated-bin"))),
           expected);
}

void PrompterTest::contextReadUsesCompactLineNumbers() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  QVERIFY(writeFile(directory.filePath(QStringLiteral("notes.txt")),
                    "alpha\nbeta\ngamma\n"));
  const QJsonArray requests{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("read")},
                  {QStringLiteral("path"), QStringLiteral("notes.txt")},
                  {QStringLiteral("start"), 2},
                  {QStringLiteral("end"), 3}}};
  const Prompter::ContextResult result =
      Prompter::gatherContext(directory.path(), requests);
  QVERIFY2(result.errors.isEmpty(), qPrintable(result.errors.join(QLatin1Char('\n'))));
  QVERIFY(result.output.contains(QStringLiteral("notes.txt:2-3")));
  QVERIFY(result.output.contains(QStringLiteral("2|beta")));
  QVERIFY(result.output.contains(QStringLiteral("3|gamma")));
  QVERIFY(!result.output.contains(QStringLiteral("000002")));
  QVERIFY(!result.output.contains(QStringLiteral("ACTION")));
}

void PrompterTest::contextReadRejectsPathEscape() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QJsonArray requests{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("read")},
                  {QStringLiteral("path"), QStringLiteral("../outside.txt")}}};
  const Prompter::ContextResult result =
      Prompter::gatherContext(directory.path(), requests);
  QCOMPARE(result.errors.size(), 1);
  QVERIFY(result.output.contains(QStringLiteral("ERROR")));
}

void PrompterTest::contextReadRejectsSymlinkEscape() {
  QTemporaryDir repository;
  QTemporaryDir outside;
  QVERIFY(repository.isValid());
  QVERIFY(outside.isValid());
  const QString secret = outside.filePath(QStringLiteral("secret.txt"));
  QVERIFY(writeFile(secret, "secret\n"));
  QVERIFY(QFile::link(secret, repository.filePath(QStringLiteral("notes.txt"))));
  const QJsonArray requests{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("read")},
                  {QStringLiteral("path"), QStringLiteral("notes.txt")}}};
  const Prompter::ContextResult result =
      Prompter::gatherContext(repository.path(), requests);
  QCOMPARE(result.errors.size(), 1);
  QVERIFY(result.output.contains(QStringLiteral("escapes")));
}

void PrompterTest::contextSearchOmitsOptionNoise() {
  if (QStandardPaths::findExecutable(QStringLiteral("rg")).isEmpty()) {
    QSKIP("ripgrep is not installed");
  }
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  QVERIFY(writeFile(directory.filePath(QStringLiteral("code.cpp")),
                    "int needle = 1;\nint other = 2;\n"));
  const QJsonArray requests{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("rg")},
                  {QStringLiteral("pattern"), QStringLiteral("needle")},
                  {QStringLiteral("path"), QStringLiteral(".")}}};
  const Prompter::ContextResult result =
      Prompter::gatherContext(directory.path(), requests);
  QVERIFY2(result.errors.isEmpty(), qPrintable(result.errors.join(QLatin1Char('\n'))));
  QVERIFY(result.output.contains(QStringLiteral("needle")));
  QVERIFY(!result.output.contains(QStringLiteral("OPTIONS")));
  QVERIFY(!result.output.contains(QStringLiteral("case_sensitive")));
}

void PrompterTest::patchUpdateAppliesEdits() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("main.txt"));
  QVERIFY(writeFile(path, "one\ntwo\n"));
  const QJsonArray operations{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("update")},
                  {QStringLiteral("path"), QStringLiteral("main.txt")},
                  {QStringLiteral("edits"),
                   QJsonArray{
                       QJsonObject{{QStringLiteral("find"), QStringLiteral("one")},
                                   {QStringLiteral("replace"), QStringLiteral("ONE")}},
                       QJsonObject{{QStringLiteral("find"), QStringLiteral("two")},
                                   {QStringLiteral("replace"), QStringLiteral("TWO")}}}}}};
  const Prompter::ApplyResult result =
      Prompter::applyOperations(operations, directory.path(), true);
  QVERIFY(result.failures.isEmpty());
  QCOMPARE(result.applied.size(), 1);
  QCOMPARE(QString::fromUtf8(readFile(path)), QStringLiteral("ONE\nTWO\n"));
}

void PrompterTest::patchPartialUpdateReturnsRetryPlan() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("main.txt"));
  QVERIFY(writeFile(path, "one\ntwo\n"));
  const QJsonArray operations{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("update")},
                  {QStringLiteral("path"), QStringLiteral("main.txt")},
                  {QStringLiteral("edits"),
                   QJsonArray{
                       QJsonObject{{QStringLiteral("find"), QStringLiteral("one")},
                                   {QStringLiteral("replace"), QStringLiteral("ONE")}},
                       QJsonObject{{QStringLiteral("find"), QStringLiteral("missing")},
                                   {QStringLiteral("replace"), QStringLiteral("x")}}}}}};
  const Prompter::ApplyResult result =
      Prompter::applyOperations(operations, directory.path(), true);
  QCOMPARE(result.applied.size(), 1);
  QCOMPARE(result.failures.size(), 1);
  const QJsonObject retry = result.failures.first().toObject();
  QVERIFY(retry.value(QStringLiteral("applied_edits")).isArray());
  QVERIFY(!retry.value(QStringLiteral("current_diff")).toString().isEmpty());
  QVERIFY(QString::fromUtf8(readFile(path)).contains(QStringLiteral("ONE")));
}

void PrompterTest::patchCreateRenameDelete() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QJsonArray create{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("create")},
                  {QStringLiteral("path"), QStringLiteral("new.txt")},
                  {QStringLiteral("content"), QStringLiteral("hello")}}};
  Prompter::applyOperations(create, directory.path(), false);
  QCOMPARE(QString::fromUtf8(readFile(directory.filePath(QStringLiteral("new.txt")))),
           QStringLiteral("hello"));

  const QJsonArray rename{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("rename")},
                  {QStringLiteral("from"), QStringLiteral("new.txt")},
                  {QStringLiteral("to"), QStringLiteral("moved.txt")}}};
  Prompter::applyOperations(rename, directory.path(), false);
  QVERIFY(QFileInfo::exists(directory.filePath(QStringLiteral("moved.txt"))));

  const QJsonArray remove{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("delete")},
                  {QStringLiteral("path"), QStringLiteral("moved.txt")}}};
  Prompter::applyOperations(remove, directory.path(), false);
  QVERIFY(!QFileInfo::exists(directory.filePath(QStringLiteral("moved.txt"))));
}

void PrompterTest::patchRejectsSymlinkedTarget() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString target = directory.filePath(QStringLiteral("target.txt"));
  QVERIFY(writeFile(target, "content"));
  const QString link = directory.filePath(QStringLiteral("link.txt"));
  QVERIFY(QFile::link(target, link));
  const QJsonArray operations{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("update")},
                  {QStringLiteral("path"), QStringLiteral("link.txt")},
                  {QStringLiteral("edits"),
                   QJsonArray{QJsonObject{
                       {QStringLiteral("find"), QStringLiteral("content")},
                       {QStringLiteral("replace"), QStringLiteral("changed")}}}}}};
  const Prompter::ApplyResult result =
      Prompter::applyOperations(operations, directory.path(), true);
  QCOMPARE(result.applied.size(), 0);
  QCOMPARE(result.failures.size(), 1);
}

void PrompterTest::patchRejectsPathTraversal() {
  QTemporaryDir parent;
  QVERIFY(parent.isValid());
  const QString base = parent.filePath(QStringLiteral("repo"));
  QVERIFY(QDir().mkpath(base));
  QVERIFY(writeFile(QDir(base).filePath(QStringLiteral("inside.txt")), "inside\n"));
  const QString outside = parent.filePath(QStringLiteral("outside.txt"));
  QVERIFY(writeFile(outside, "outside\n"));
  const QString escapedCreate = parent.filePath(QStringLiteral("new-outside.txt"));
  const QString escapedRename = parent.filePath(QStringLiteral("moved-outside.txt"));

  const QJsonArray operations{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("create")},
                  {QStringLiteral("path"), QStringLiteral("../new-outside.txt")},
                  {QStringLiteral("content"), QStringLiteral("escaped")}},
      QJsonObject{{QStringLiteral("op"), QStringLiteral("update")},
                  {QStringLiteral("path"), QStringLiteral("../outside.txt")},
                  {QStringLiteral("edits"),
                   QJsonArray{QJsonObject{
                       {QStringLiteral("find"), QStringLiteral("outside")},
                       {QStringLiteral("replace"), QStringLiteral("changed")}}}}},
      QJsonObject{{QStringLiteral("op"), QStringLiteral("delete")},
                  {QStringLiteral("path"), QStringLiteral("../outside.txt")}},
      QJsonObject{{QStringLiteral("op"), QStringLiteral("rename")},
                  {QStringLiteral("from"), QStringLiteral("../outside.txt")},
                  {QStringLiteral("to"), QStringLiteral("moved.txt")}},
      QJsonObject{{QStringLiteral("op"), QStringLiteral("rename")},
                  {QStringLiteral("from"), QStringLiteral("inside.txt")},
                  {QStringLiteral("to"), QStringLiteral("../moved-outside.txt")}}};
  const Prompter::ApplyResult result =
      Prompter::applyOperations(operations, base, true);
  QCOMPARE(result.applied.size(), 0);
  QCOMPARE(result.failures.size(), operations.size());
  QVERIFY(!QFileInfo::exists(escapedCreate));
  QVERIFY(!QFileInfo::exists(escapedRename));
  QVERIFY(QFileInfo::exists(QDir(base).filePath(QStringLiteral("inside.txt"))));
  QCOMPARE(QString::fromUtf8(readFile(outside)), QStringLiteral("outside\n"));

  bool threw = false;
  try {
    Prompter::applyOperations(
        QJsonArray{QJsonObject{
            {QStringLiteral("op"), QStringLiteral("create")},
            {QStringLiteral("path"), QStringLiteral("../new-outside.txt")},
            {QStringLiteral("content"), QStringLiteral("escaped")}}},
        base, false);
  } catch (const Prompter::PatchError &) {
    threw = true;
  }
  QVERIFY(threw);
  QVERIFY(!QFileInfo::exists(escapedCreate));
}

void PrompterTest::patchRejectsSymlinkedParentEscape() {
  QTemporaryDir parent;
  QVERIFY(parent.isValid());
  const QString base = parent.filePath(QStringLiteral("repo"));
  const QString outsideDir = parent.filePath(QStringLiteral("outside"));
  QVERIFY(QDir().mkpath(base));
  QVERIFY(QDir().mkpath(outsideDir));
  QVERIFY(writeFile(QDir(base).filePath(QStringLiteral("local.txt")), "local\n"));
  const QString victim = QDir(outsideDir).filePath(QStringLiteral("victim.txt"));
  QVERIFY(writeFile(victim, "victim\n"));
  QVERIFY(QFile::link(outsideDir, QDir(base).filePath(QStringLiteral("link"))));

  const QJsonArray operations{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("create")},
                  {QStringLiteral("path"), QStringLiteral("link/new.txt")},
                  {QStringLiteral("content"), QStringLiteral("escaped")}},
      QJsonObject{{QStringLiteral("op"), QStringLiteral("update")},
                  {QStringLiteral("path"), QStringLiteral("link/victim.txt")},
                  {QStringLiteral("edits"),
                   QJsonArray{QJsonObject{
                       {QStringLiteral("find"), QStringLiteral("victim")},
                       {QStringLiteral("replace"), QStringLiteral("changed")}}}}},
      QJsonObject{{QStringLiteral("op"), QStringLiteral("delete")},
                  {QStringLiteral("path"), QStringLiteral("link/victim.txt")}},
      QJsonObject{{QStringLiteral("op"), QStringLiteral("rename")},
                  {QStringLiteral("from"), QStringLiteral("local.txt")},
                  {QStringLiteral("to"), QStringLiteral("link/moved.txt")}},
      QJsonObject{{QStringLiteral("op"), QStringLiteral("rename")},
                  {QStringLiteral("from"), QStringLiteral("link/victim.txt")},
                  {QStringLiteral("to"), QStringLiteral("moved.txt")}}};
  const Prompter::ApplyResult result =
      Prompter::applyOperations(operations, base, true);
  QCOMPARE(result.applied.size(), 0);
  QCOMPARE(result.failures.size(), operations.size());
  QVERIFY(!QFileInfo::exists(QDir(outsideDir).filePath(QStringLiteral("new.txt"))));
  QVERIFY(!QFileInfo::exists(QDir(outsideDir).filePath(QStringLiteral("moved.txt"))));
  QVERIFY(QFileInfo::exists(QDir(base).filePath(QStringLiteral("local.txt"))));
  QVERIFY(!QFileInfo::exists(QDir(base).filePath(QStringLiteral("moved.txt"))));
  QCOMPARE(QString::fromUtf8(readFile(victim)), QStringLiteral("victim\n"));
}

void PrompterTest::patchPreservesFilePermissions() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("script.sh"));
  QVERIFY(writeFile(path, "#!/bin/sh\necho old\n"));
  QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner |
                                          QFile::ExeOwner));
  const QJsonObject edit{{
      QStringLiteral("find"), QStringLiteral("old")},
      {QStringLiteral("replace"), QStringLiteral("new")}};
  const QJsonArray operations{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("update")},
                  {QStringLiteral("path"), QStringLiteral("script.sh")},
                  {QStringLiteral("edits"), QJsonArray{edit}}}};
  Prompter::applyOperations(operations, directory.path(), false);
  QVERIFY(QFile::permissions(path).testFlag(QFile::ExeOwner));
}

void PrompterTest::unifiedDiffShowsPostApplyState() {
  const QString diff = Prompter::makeUnifiedDiff(
      QStringLiteral("a\nb\nc\n"), QStringLiteral("a\nB\nc\n"), QStringLiteral("f.txt"));
  QVERIFY(diff.contains(QStringLiteral("--- a/f.txt")));
  QVERIFY(diff.contains(QStringLiteral("-b")));
  QVERIFY(diff.contains(QStringLiteral("+B")));
}

void PrompterTest::dryRunSimulatesOrderedEdits() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  QVERIFY(writeFile(directory.filePath(QStringLiteral("main.txt")), "one\ntwo\n"));
  const QJsonObject plan{
      {QStringLiteral("summary"), QStringLiteral("x")},
      {QStringLiteral("context_requests"), QJsonArray()},
      {QStringLiteral("operations"),
       QJsonArray{QJsonObject{
           {QStringLiteral("op"), QStringLiteral("update")},
           {QStringLiteral("path"), QStringLiteral("main.txt")},
           {QStringLiteral("edits"),
            QJsonArray{
                QJsonObject{{QStringLiteral("find"), QStringLiteral("one")},
                            {QStringLiteral("replace"), QStringLiteral("ONE")}},
                QJsonObject{{QStringLiteral("find"), QStringLiteral("ONE")},
                            {QStringLiteral("replace"), QStringLiteral("FIRST")}}}}}}}};
  const QVector<Prompter::Finding> findings =
      Prompter::runDryRun(plan, directory.path());
  for (const Prompter::Finding &finding : findings) {
    QVERIFY2(finding.severity != QStringLiteral("ERROR"), qPrintable(finding.render()));
  }
}

void PrompterTest::dryRunRejectsMixedResponse() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QJsonObject plan{
      {QStringLiteral("summary"), QStringLiteral("x")},
      {QStringLiteral("context_requests"),
       QJsonArray{QJsonObject{{QStringLiteral("op"), QStringLiteral("ls")}}}},
      {QStringLiteral("operations"), QJsonArray{QJsonObject{{QStringLiteral("op"),
                                                             QStringLiteral("delete")}}}}};
  const QVector<Prompter::Finding> findings =
      Prompter::runDryRun(plan, directory.path());
  bool found = false;
  for (const Prompter::Finding &finding : findings) {
    if (finding.location == QStringLiteral("response") &&
        finding.severity == QStringLiteral("ERROR")) {
      found = true;
    }
  }
  QVERIFY(found);
}

QTEST_MAIN(PrompterTest)
#include "prompter_test.moc"
