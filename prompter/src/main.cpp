// Prompter's GUI entry point and headless patch/context runner.
#include "context_gatherer.h"
#include "json_parser.h"
#include "main_window.h"
#include "main_window_internal.h"
#include "prompter_window.h"
#include "patch_engine.h"
#include "schema_validator.h"

#include <common-qt/prelude.h>
#include <common-qt/ui.h>

#include <QApplication>
#include <QTextStream>

namespace {

bool copyText(const QString &text) {
  return CommonUi::Clipboard::copyText(
      text, QString::fromLatin1(CommonUi::Clipboard::kTextPlainUtf8),
      CommonUi::Clipboard::CopyMode::Synchronous);
}

int runHeadless(const QString &directory, const QString &inputPath, bool partial,
                bool clipboard, int maxContextChars) {
  QTextStream out(stdout);
  QTextStream error(stderr);

  const QFileInfo inputInfo(inputPath);
  QFile input(inputInfo.isAbsolute() ? inputPath
                                     : QDir::current().absoluteFilePath(inputPath));
  if (!input.open(QIODevice::ReadOnly)) {
    error << "Error: input file '" << inputPath << "' not found.\n";
    return 1;
  }

  const Prompter::ParseOutcome outcome =
      Prompter::parseJsonWithRepairs(QString::fromUtf8(input.readAll()));
  if (!outcome.ok()) {
    error << "Error: input file is not valid JSON: " << outcome.error << "\n";
    return 1;
  }

  const QString schemaFile = Prompter::schemaFilePath();
  if (QFileInfo::exists(schemaFile)) {
    QFile schemaInput(schemaFile);
    QJsonParseError schemaError;
    QJsonDocument schemaDocument;
    QString schemaLoadError = schemaInput.errorString();
    if (schemaInput.open(QIODevice::ReadOnly)) {
      schemaLoadError.clear();
      schemaDocument = QJsonDocument::fromJson(schemaInput.readAll(), &schemaError);
      if (schemaError.error != QJsonParseError::NoError) {
        schemaLoadError = schemaError.errorString();
      }
    }
    if (!schemaLoadError.isEmpty()) {
      error << "Error: schema file '" << schemaFile
            << "' is not valid JSON: " << schemaLoadError << "\n";
      return 1;
    }
    const QStringList shapeErrors =
        Prompter::validateAgainstSchema(outcome.plan, schemaDocument.object());
    if (!shapeErrors.isEmpty()) {
      error << "Schema validation failed:\n";
      for (const QString &message : shapeErrors) {
        error << "  - " << message << "\n";
      }
      return 1;
    }
    out << "Schema check passed against '" << schemaFile << "'.\n";
  } else {
    out << "Schema file '" << schemaFile << "' not found; skipping schema validation.\n";
  }

  const QJsonObject plan = outcome.plan;
  const QJsonArray contextRequests =
      plan.value(QStringLiteral("context_requests")).toArray();
  const QJsonArray operations = plan.value(QStringLiteral("operations")).toArray();
  out << "\nSummary: " << plan.value(QStringLiteral("summary")).toString() << "\n";

  if (!contextRequests.isEmpty()) {
    if (!operations.isEmpty()) {
      error << "Refusing mixed response: context_requests is non-empty, so operations must "
               "be []. No files were changed.\n";
      return 2;
    }
    try {
      const Prompter::ContextResult result =
          Prompter::gatherContext(directory, contextRequests, maxContextChars);
      out << "--- Gathered repository context ---\n" << result.output;
      if (clipboard) {
        out << (copyText(result.output) ? "(Context copied to wl-clipboard.)\n"
                                        : "Warning: could not copy context to "
                                          "wl-clipboard.\n");
      }
      return result.errors.isEmpty() ? 0 : 1;
    } catch (const std::exception &failure) {
      error << "Context gathering failed: " << failure.what() << "\n";
      return 1;
    }
  }

  if (operations.isEmpty()) {
    out << "No operations or context_requests found in plan.\n";
    return 0;
  }

  if (!partial) {
    const QStringList semanticErrors = Prompter::semanticValidate(plan);
    if (!semanticErrors.isEmpty()) {
      error << "Semantic validation failed:\n";
      for (const QString &message : semanticErrors) {
        error << "  - " << message << "\n";
      }
      return 1;
    }
  }

  out << "Applying " << operations.size() << " operation(s) to '" << directory << "'...\n\n";
  Prompter::ApplyResult applied;
  try {
    applied = Prompter::applyOperations(operations, directory, partial);
  } catch (const std::exception &failure) {
    error << "Patch failed: " << failure.what() << "\n";
    return 1;
  }

  out << "--- Applied ---\n";
  for (const Prompter::OperationPlan &entry : applied.applied) {
    if (entry.kind == QStringLiteral("create")) {
      out << " + created  " << entry.operation.value(QStringLiteral("path")).toString()
          << "\n";
    } else if (entry.kind == QStringLiteral("update")) {
      out << " ~ updated  " << entry.operation.value(QStringLiteral("path")).toString()
          << " (" << entry.appliedEdits << "/" << entry.totalEdits << " edit(s))\n";
    } else if (entry.kind == QStringLiteral("delete")) {
      out << " - deleted  " << entry.operation.value(QStringLiteral("path")).toString()
          << "\n";
    } else if (entry.kind == QStringLiteral("rename")) {
      out << " > renamed  " << entry.operation.value(QStringLiteral("from")).toString()
          << " -> " << entry.operation.value(QStringLiteral("to")).toString() << "\n";
    }
  }
  if (applied.applied.isEmpty()) {
    out << "No operations applied.\n";
  }
  if (applied.failures.isEmpty()) {
    return 0;
  }

  out << "\n" << applied.failures.size() << " operation(s) could not be fully applied:\n";
  for (const QJsonValue &value : applied.failures) {
    const QJsonObject failure = value.toObject();
    out << "  ! " << failure.value(QStringLiteral("op")).toString() << " "
        << failure.value(QStringLiteral("path")).toString() << ": "
        << failure.value(QStringLiteral("error")).toString() << "\n";
  }

  const QJsonObject retryPlan{
      {QStringLiteral("instructions"), Prompter::retryInstructions()},
      {QStringLiteral("summary"), plan.value(QStringLiteral("summary"))},
      {QStringLiteral("operations"), applied.failures},
      {QStringLiteral("context_requests"), QJsonArray()},
  };
  const QString retryJson = Prompter::prettyJson(retryPlan);
  out << "\n--- Partial retry plan ---\n" << retryJson;
  if (clipboard && copyText(retryJson)) {
    out << "\n(Partial retry plan copied to clipboard.)\n";
  }
  return 1;
}

} // namespace

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  QCoreApplication::setApplicationName(QStringLiteral("prompter"));
  QCoreApplication::setApplicationVersion(QStringLiteral("1.0"));

  QCommandLineParser parser;
  parser.setApplicationDescription(
      QStringLiteral("Edit, validate, and apply structured LLM repository patches."));
  parser.addHelpOption();
  parser.addVersionOption();
  const QCommandLineOption inputOption(
      {QStringLiteral("i"), QStringLiteral("input")},
      QStringLiteral("Run headless with this LLM JSON input file."),
      QStringLiteral("file"));
  const QCommandLineOption noPartialOption(
      QStringLiteral("no-partial"),
      QStringLiteral("Fail fast instead of applying successful edits from a partially "
                     "failing plan."));
  const QCommandLineOption noClipboardOption(
      QStringLiteral("no-clipboard"), QStringLiteral("Do not copy output to wl-clipboard."));
  const QCommandLineOption maxContextOption(
      QStringLiteral("max-context-chars"),
      QStringLiteral("Maximum combined context output size (default: 120000)."),
      QStringLiteral("chars"), QStringLiteral("120000"));
  parser.addOption(inputOption);
  parser.addOption(noPartialOption);
  parser.addOption(noClipboardOption);
  parser.addOption(maxContextOption);
  parser.addPositionalArgument(
      QStringLiteral("directory"),
      QStringLiteral("Repository/base directory (default: current working directory)."));
  parser.process(app);

  if (parser.isSet(inputOption)) {
    const QString directory =
        parser.positionalArguments().isEmpty() ? QDir::currentPath()
                                               : parser.positionalArguments().first();
    return runHeadless(directory, parser.value(inputOption),
                       !parser.isSet(noPartialOption), !parser.isSet(noClipboardOption),
                       parser.value(maxContextOption).toInt());
  }

  const QString initialDirectory = parser.positionalArguments().isEmpty()
                                       ? QString()
                                       : parser.positionalArguments().first();

  CommonUi::AppOptions options;
  options.appId = QStringLiteral("prompter");
  options.iconName = QStringLiteral("ai");
  options.socketId = QStringLiteral("prompter-singleton");
  options.desktopFileName = QStringLiteral("llm-prompter");
  options.makeWindow = [initialDirectory]() -> QWidget * {
    return new Prompter::PrompterWindow(initialDirectory);
  };
  return CommonUi::runSingleInstanceApp(app, options);
}
