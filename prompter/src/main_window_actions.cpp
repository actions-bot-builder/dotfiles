#include "main_window.h"

#include "main_window_internal.h"

#include <common-qt/async_task.h>
#include <common-qt/prelude.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>
#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDateTime>
#include <QGuiApplication>
#include <QJsonArray>
#include <QListWidget>
#include <QListWidgetItem>


namespace Prompter {

void MainWindow::startDryRun(bool automatic) {
  debounceTimer_->stop();
  if (busy_) {
    debounceTimer_->start();
    return;
  }
  if (!parseCurrentEditor() || !hasPlan_) {
    return;
  }
  if (automatic) {
    const QJsonValue operationsValue = plan_.value(QStringLiteral("operations"));
    const bool hasOperations =
        operationsValue.isArray() && !operationsValue.toArray().isEmpty();
    if (!hasOperations) {
      const QJsonValue requestsValue = plan_.value(QStringLiteral("context_requests"));
      const bool hasRequests =
          requestsValue.isArray() && !requestsValue.toArray().isEmpty();
      if (hasRequests) {
        statusBar()->showMessage(
            schemaErrors_.isEmpty()
                ? QStringLiteral("Context request parsed; schema valid (auto dry run skipped).")
                : QStringLiteral("Context request parsed; %1 schema issue(s) (auto dry run skipped).")
                      .arg(schemaErrors_.size()));
      }
      return;
    }
  }
  const QString repository = repositoryEdit_->text().trimmed();
  if (repository.isEmpty() || !QFileInfo(repository).isDir()) {
    CommonUi::showWarning(this, QStringLiteral("Repository not found"),
                         QStringLiteral("Choose an existing repository directory."));
    return;
  }

  ++dryRunGeneration_;
  const int generation = dryRunGeneration_;
  dryRunFingerprint_ = planFingerprint(plan_, repository);
  const QJsonObject planCopy = plan_;
  const QStringList errorsCopy = schemaErrors_;
  setBusy(true);
  statusBar()->showMessage(QStringLiteral("Dry run in progress…"));
  setReport(QStringLiteral("Checking paths, file contents, and ripgrep requests…"));

  CommonUi::AsyncTask<QVector<Finding>>::run(
      this,
      [planCopy, repository, errorsCopy](const auto &) {
        return runDryRun(planCopy, repository, errorsCopy);
      },
      [this, generation, repository](QVector<Finding> findings) {
        setBusy(false);
        const QString currentFingerprint =
            hasPlan_ ? planFingerprint(plan_, repositoryEdit_->text().trimmed()) : QString();
        if (generation != dryRunGeneration_ || currentFingerprint != dryRunFingerprint_) {
          return;
        }
        if (findings.isEmpty()) {
          findings.append({QStringLiteral("OK"), QStringLiteral("dry run"),
                           QStringLiteral("no issues found.")});
        }

        failedRows_.clear();
        contextRowStatus_.clear();
        contextRowTooltips_.clear();
        for (const Finding &finding : findings) {
          if (finding.severity != QStringLiteral("ERROR")) {
            continue;
          }
          static const QRegularExpression pattern(
              QStringLiteral("^(operations|context_requests)\\[(\\d+)\\]"));
          const QRegularExpressionMatch match = pattern.match(finding.location);
          if (!match.hasMatch()) {
            continue;
          }
          const QString section = match.captured(1);
          const int index = match.captured(2).toInt();
          failedRows_[{section, index}].append(
              QStringLiteral("%1: %2").arg(finding.location, finding.message));
        }
        populatePathTable();

        int errorCount = 0;
        int warningCount = 0;
        int okCount = 0;
        for (const Finding &finding : findings) {
          if (finding.severity == QStringLiteral("ERROR")) {
            ++errorCount;
          } else if (finding.severity == QStringLiteral("WARNING")) {
            ++warningCount;
          } else {
            ++okCount;
          }
        }
        QStringList lines{
            QStringLiteral("Dry run complete: %1 error(s), %2 warning(s), %3 passed check(s).")
                .arg(errorCount)
                .arg(warningCount)
                .arg(okCount),
            QString()};
        if (!failedRows_.isEmpty()) {
          lines.append(QStringLiteral(
                           "%1 failing operation(s) are listed first in the paths table.")
                           .arg(failedRows_.size()));
          lines.append(QString());
        }
        lines.append(joinFindings(findings));
        setReport(lines.join(QLatin1Char('\n')));
        statusBar()->showMessage(
            QStringLiteral("Dry run: %1 error(s), %2 warning(s).")
                .arg(errorCount)
                .arg(warningCount));
        updateApplyButtonState();
      },
      [this](const QString &error) {
        setBusy(false);
        setReport(QStringLiteral("Dry run failed.\n%1").arg(error));
        statusBar()->showMessage(QStringLiteral("Dry run failed; see the report."));
      });
}

void MainWindow::startApply() {
  debounceTimer_->stop();
  if (!parseCurrentEditor() || !hasPlan_) {
    return;
  }

  const bool hasRequests = !plan_.value(QStringLiteral("context_requests")).toArray().isEmpty();
  const bool hasOperations = !plan_.value(QStringLiteral("operations")).toArray().isEmpty();
  if (hasRequests && hasOperations) {
    CommonUi::showWarning(
        this, QStringLiteral("Mixed response"),
        QStringLiteral("context_requests and operations must not both be non-empty. No files "
                       "were changed and no context was gathered."));
    return;
  }
  if (!schemaErrors_.isEmpty()) {
    CommonUi::showWarning(
        this, QStringLiteral("Schema validation failed"),
        QStringLiteral("Fix the schema errors shown in the report before applying this "
                       "response."));
    return;
  }
  if (hasRequests) {
    startContextGather();
    return;
  }
  if (!hasOperations) {
    CommonUi::showInformation(this, QStringLiteral("Nothing to apply"),
                             QStringLiteral("The response contains no patch operations."));
    return;
  }

  const QStringList semanticErrors = semanticValidate(plan_);
  if (!semanticErrors.isEmpty()) {
    setReport(QStringLiteral("Patch validation failed:\n") +
              semanticErrors.join(QLatin1Char('\n')));
    CommonUi::showWarning(this, QStringLiteral("Invalid patch operations"),
                         QStringLiteral("Fix the operation errors before applying."));
    return;
  }

  const QString repository = repositoryEdit_->text().trimmed();
  if (repository.isEmpty() || !QFileInfo(repository).isDir()) {
    CommonUi::showWarning(this, QStringLiteral("Repository not found"),
                         QStringLiteral("Choose an existing repository directory."));
    return;
  }

  pendingApplyPlan_ = plan_;
  pendingApplyRepository_ = repository;
  setBusy(true);
  statusBar()->showMessage(QStringLiteral("Running pre-apply dry run…"));
  setReport(QStringLiteral("Checking all patch targets and edits before applying…"));

  const QJsonObject planCopy = pendingApplyPlan_;
  const QStringList errorsCopy = schemaErrors_;
  CommonUi::AsyncTask<QVector<Finding>>::run(
      this,
      [planCopy, repository, errorsCopy](const auto &) {
        return runDryRun(planCopy, repository, errorsCopy);
      },
      [this](QVector<Finding> findings) { applyPreflightFinished(findings); },
      [this](const QString &error) {
        pendingApplyPlan_ = QJsonObject();
        pendingApplyRepository_.clear();
        setBusy(false);
        setReport(QStringLiteral("Pre-apply dry run failed.\n%1").arg(error));
        statusBar()->showMessage(QStringLiteral("Patch not applied; preflight failed."));
      });
}

void MainWindow::applyPreflightFinished(const QVector<Finding> &findings) {
  const QJsonObject plan = pendingApplyPlan_;
  const QString repository = pendingApplyRepository_;
  pendingApplyPlan_ = QJsonObject();
  pendingApplyRepository_.clear();
  setBusy(false);
  if (!hasPlan_ || repository.isEmpty()) {
    statusBar()->showMessage(QStringLiteral("Apply cancelled: pending patch data was "
                                            "unavailable."));
    return;
  }

  QVector<Finding> errors;
  QVector<Finding> warnings;
  for (const Finding &finding : findings) {
    if (finding.severity == QStringLiteral("ERROR")) {
      errors.append(finding);
    } else if (finding.severity == QStringLiteral("WARNING")) {
      warnings.append(finding);
    }
  }
  QStringList reportLines{
      QStringLiteral("Pre-apply dry run: %1 error(s), %2 warning(s).")
          .arg(errors.size())
          .arg(warnings.size()),
      QString(),
      joinFindings(findings)};
  setReport(reportLines.join(QLatin1Char('\n')));

  if (!errors.isEmpty()) {
    statusBar()->showMessage(
        QStringLiteral("Patch not applied: preflight found %1 error(s).").arg(errors.size()));
    CommonUi::showWarning(
        this, QStringLiteral("Patch not applied"),
        QStringLiteral("The dry run found %1 error(s). No files were changed.\n\nSee the "
                       "report for details.")
            .arg(errors.size()));
    return;
  }

  const QJsonArray operations = plan.value(QStringLiteral("operations")).toArray();
  QStringList destructive;
  for (const QJsonValue &value : operations) {
    const QJsonObject operation = value.toObject();
    if (operation.value(QStringLiteral("op")).toString() == QStringLiteral("delete")) {
      destructive.append(
          QStringLiteral("Delete: %1").arg(operation.value(QStringLiteral("path")).toString()));
    } else if (operation.value(QStringLiteral("op")).toString() ==
               QStringLiteral("rename")) {
      destructive.append(QStringLiteral("Rename: %1 → %2")
                             .arg(operation.value(QStringLiteral("from")).toString(),
                                  operation.value(QStringLiteral("to")).toString()));
    }
  }

  QStringList confirmationLines{
      QStringLiteral("Apply %1 operation(s) to:\n%2")
          .arg(operations.size())
          .arg(canonicalRepository(repository)),
      QString(),
      QStringLiteral("The patch will be applied directly. No input.txt file will be read or "
                     "written.")};
  if (!destructive.isEmpty()) {
    confirmationLines.append(QString());
    confirmationLines.append(QStringLiteral("Operations requiring particular attention:"));
    confirmationLines.append(destructive);
  }
  if (!warnings.isEmpty()) {
    confirmationLines.append(QString());
    confirmationLines.append(
        QStringLiteral("Dry run warnings (%1):").arg(warnings.size()));
    confirmationLines.append(joinFindings(warnings, 8));
    if (warnings.size() > 8) {
      confirmationLines.append(
          QStringLiteral("… and %1 more warning(s).").arg(warnings.size() - 8));
    }
  }

  QMessageBox confirmation(this);
  confirmation.setIcon(destructive.isEmpty() && warnings.isEmpty()
                           ? QMessageBox::Question
                           : QMessageBox::Warning);
  confirmation.setWindowTitle(QStringLiteral("Confirm patch application"));
  confirmation.setText(confirmationLines.join(QLatin1Char('\n')));
  confirmation.setStandardButtons(QMessageBox::Yes | QMessageBox::Cancel);
  confirmation.setDefaultButton(QMessageBox::Cancel);
  if (confirmation.exec() != QMessageBox::Yes) {
    statusBar()->showMessage(
        QStringLiteral("Patch application cancelled; no files were changed."));
    return;
  }

  ApplyResult applied;
  try {
    applied = applyOperations(operations, repository, false);
  } catch (const std::exception &error) {
    const QString message = QString::fromUtf8(error.what());
    setReport(QStringLiteral("Patch application failed.\n%1\n\nThe patch applier validates "
                             "all operations before starting, but an I/O failure during "
                             "application can still leave earlier operations applied.")
                  .arg(message));
    statusBar()->showMessage(QStringLiteral("Patch application failed; see the report."));
    CommonUi::showError(this, QStringLiteral("Patch application failed"), message);
    startPostApplyContext(repository, plan, {}, {},
                          QStringLiteral("APPLY ERROR: %1").arg(message));
    return;
  }

  QStringList appliedLines;
  for (const OperationPlan &entry : applied.applied) {
    const QString path = entry.operation.value(QStringLiteral("path")).toString();
    if (entry.kind == QStringLiteral("create")) {
      appliedLines.append(QStringLiteral("CREATED  %1").arg(path));
    } else if (entry.kind == QStringLiteral("update")) {
      appliedLines.append(QStringLiteral("UPDATED  %1 (%2 edit(s))")
                              .arg(path)
                              .arg(entry.appliedEdits));
    } else if (entry.kind == QStringLiteral("delete")) {
      appliedLines.append(QStringLiteral("DELETED  %1").arg(path));
    } else if (entry.kind == QStringLiteral("rename")) {
      appliedLines.append(QStringLiteral("RENAMED  %1 → %2")
                              .arg(entry.operation.value(QStringLiteral("from")).toString(),
                                   entry.operation.value(QStringLiteral("to")).toString()));
    }
  }
  for (const QJsonValue &failure : applied.failures) {
    const QJsonObject object = failure.toObject();
    appliedLines.append(QStringLiteral("FAILED   %1: %2")
                            .arg(object.value(QStringLiteral("path"))
                                     .toString(object.value(QStringLiteral("from")).toString()),
                                 object.value(QStringLiteral("error")).toString()));
  }

  lastAppliedFingerprint_ = planFingerprint(plan, repository);
  QStringList resultLines{
      QStringLiteral("Patch application finished: %1 operation(s) applied, %2 failure(s).")
          .arg(applied.applied.size())
          .arg(applied.failures.size()),
      QString()};
  resultLines.append(appliedLines);
  if (!warnings.isEmpty()) {
    resultLines.append(QString());
    resultLines.append(QStringLiteral("Preflight warnings:"));
    resultLines.append(joinFindings(warnings));
  }
  setReport(resultLines.join(QLatin1Char('\n')));
  statusBar()->showMessage(QStringLiteral("Applied %1 operation(s); %2 failure(s).")
                               .arg(applied.applied.size())
                               .arg(applied.failures.size()));
  if (!applied.failures.isEmpty()) {
    CommonUi::showWarning(
        this, QStringLiteral("Patch partially applied"),
        QStringLiteral("%1 operation(s) applied; %2 operation(s) failed. See the report.")
            .arg(applied.applied.size())
            .arg(applied.failures.size()));
  }
  updateApplyButtonState();
  startPostApplyContext(repository, plan, applied.applied, applied.failures);
}

void MainWindow::startContextGather() {
  debounceTimer_->stop();
  if (!hasPlan_) {
    return;
  }
  const QString repository = repositoryEdit_->text().trimmed();
  if (repository.isEmpty() || !QFileInfo(repository).isDir()) {
    CommonUi::showWarning(this, QStringLiteral("Repository not found"),
                         QStringLiteral("Choose an existing repository directory."));
    return;
  }
  const QJsonArray requests = plan_.value(QStringLiteral("context_requests")).toArray();
  if (requests.isEmpty()) {
    CommonUi::showInformation(this, QStringLiteral("Nothing to gather"),
                             QStringLiteral("The response contains no context requests."));
    return;
  }

  setBusy(true);
  statusBar()->showMessage(QStringLiteral("Gathering repository context…"));
  setReport(QStringLiteral("Running the requested read-only context operations…"));

  CommonUi::AsyncTask<ContextResult>::run(
      this,
      [repository, requests](const auto &) { return gatherContext(repository, requests); },
      [this](ContextResult result) {
        setBusy(false);
        QStringList lines{
            QStringLiteral("Context gathered: %1 characters, %2 failed request(s).")
                .arg(result.output.size())
                .arg(result.errors.size()),
            QString()};
        if (!result.errors.isEmpty()) {
          lines.append(QStringLiteral("Failed requests:"));
          lines.append(result.errors);
          lines.append(QString());
        }

        if (CommonUi::Clipboard::copyText(
                result.output, QString::fromLatin1(CommonUi::Clipboard::kTextPlainUtf8),
                CommonUi::Clipboard::CopyMode::Synchronous)) {
          lines.append(QStringLiteral("Copied %1 characters of repository context with "
                                      "wl-copy.")
                           .arg(result.output.size()));
          lines.append(QStringLiteral("Paste the clipboard into your next LLM message."));
        } else {
          lines.append(QStringLiteral("wl-copy was unavailable or failed; the gathered "
                                      "context was not copied."));
        }
        setReport(lines.join(QLatin1Char('\n')));
        statusBar()->showMessage(
            QStringLiteral("Context: %1 failed request(s), %2 characters.")
                .arg(result.errors.size())
                .arg(result.output.size()));
        if (!result.errors.isEmpty()) {
          CommonUi::showWarning(
              this, QStringLiteral("Context gathered with errors"),
              QStringLiteral("%1 context request(s) failed. See the report.")
                  .arg(result.errors.size()));
        }
      },
      [this](const QString &error) {
        setBusy(false);
        setReport(QStringLiteral("Context gathering failed.\n%1\n\nNothing was copied.")
                      .arg(error));
        statusBar()->showMessage(QStringLiteral("Context gathering failed; see the report."));
        CommonUi::showError(this, QStringLiteral("Context gathering failed"), error);
      });
}

void MainWindow::startPostApplyContext(const QString &repository, const QJsonObject &plan,
                                       const QVector<OperationPlan> &applied,
                                       const QJsonArray &failures, const QString &note) {
  QJsonArray requests{
      QJsonObject{{QStringLiteral("op"), QStringLiteral("git")},
                  {QStringLiteral("args"), QJsonArray{QStringLiteral("status")}}},
      QJsonObject{{QStringLiteral("op"), QStringLiteral("git")},
                  {QStringLiteral("args"), QJsonArray{QStringLiteral("diff")}}},
  };

  QStringList touched;
  auto collect = [&touched](const QJsonObject &operation) {
    for (const QString &key :
         {QStringLiteral("path"), QStringLiteral("from"), QStringLiteral("to")}) {
      const QString path = operation.value(key).toString();
      if (!path.isEmpty() && !touched.contains(path)) {
        touched.append(path);
      }
    }
  };
  for (const OperationPlan &entry : applied) {
    collect(entry.operation);
  }
  for (const QJsonValue &value : failures) {
    collect(value.toObject());
  }
  for (const QString &path : touched) {
    if (requests.size() >= 15) {
      break;
    }
    if (QFileInfo(QDir(repository).absoluteFilePath(path)).isFile()) {
      requests.append(QJsonObject{{QStringLiteral("op"), QStringLiteral("read")},
                                  {QStringLiteral("path"), path},
                                  {QStringLiteral("start"), 1},
                                  {QStringLiteral("end"), 200}});
    }
  }

  QString prefix = note;
  if (!failures.isEmpty()) {
    const QJsonObject retryPlan{
        {QStringLiteral("instructions"), retryInstructions()},
        {QStringLiteral("summary"), plan.value(QStringLiteral("summary"))},
        {QStringLiteral("operations"), failures},
        {QStringLiteral("context_requests"), QJsonArray()},
    };
    const QString retry = prettyJson(retryPlan);
    prefix = prefix.isEmpty() ? retry : prefix + QStringLiteral("\n\n") + retry;
  }

  setBusy(true);
  statusBar()->showMessage(QStringLiteral("Gathering post-apply repository context…"));
  CommonUi::AsyncTask<ContextResult>::run(
      this,
      [repository, requests](const auto &) {
        return gatherContext(repository, requests, 120000);
      },
      [this, prefix](ContextResult result) {
        setBusy(false);
        const QString payload =
            prefix.isEmpty() ? result.output
                             : prefix + QStringLiteral("\n\n") + result.output;
        QStringList lines{
            QStringLiteral("Post-apply context: %1 characters, %2 failed request(s).")
                .arg(result.output.size())
                .arg(result.errors.size())};
        if (!result.errors.isEmpty()) {
          lines.append(QStringLiteral("Failed requests:"));
          lines.append(result.errors);
        }
        if (CommonUi::Clipboard::copyText(
                payload, QString::fromLatin1(CommonUi::Clipboard::kTextPlainUtf8),
                CommonUi::Clipboard::CopyMode::Synchronous)) {
          lines.append(QStringLiteral("Copied the post-apply context with wl-copy."));
          if (!prefix.isEmpty()) {
            lines.append(QStringLiteral("The copy starts with the retry/error information."));
          }
        } else {
          lines.append(
              QStringLiteral("wl-copy was unavailable or failed; the context was not copied."));
        }
        appendReport(lines.join(QLatin1Char('\n')));
        statusBar()->showMessage(
            result.errors.isEmpty()
                ? QStringLiteral("Post-apply context copied (%1 characters).")
                      .arg(result.output.size())
                : QStringLiteral("Post-apply context gathered with errors; see the report."));
      },
      [this](const QString &error) {
        setBusy(false);
        statusBar()->showMessage(
            QStringLiteral("Post-apply context failed: %1").arg(error));
      });
}

const MainWindow::ContextHistoryEntry *
MainWindow::findContextHistoryEntry(int id) const {
  for (const ContextHistoryEntry &entry : contextHistory_) {
    if (entry.id == id) {
      return &entry;
    }
  }
  return nullptr;
}

void MainWindow::runAutoContextRequest(const QJsonObject &plan,
                                       const QString &repository) {
  if (plan.contains(QStringLiteral("operations"))) {
    const QJsonValue operationsValue = plan.value(QStringLiteral("operations"));
    if (!operationsValue.isArray() || !operationsValue.toArray().isEmpty()) {
      return;
    }
  }
  const QJsonArray requests = plan.value(QStringLiteral("context_requests")).toArray();
  if (requests.isEmpty()) {
    return;
  }
  const QString trimmedRepo = repository.trimmed();
  if (trimmedRepo.isEmpty() || !QFileInfo(trimmedRepo).isDir()) {
    statusBar()->showMessage(
        QStringLiteral("Auto context request skipped: repository directory not found."));
    return;
  }

  const QString canonicalRepo = canonicalRepository(trimmedRepo);
  const QDateTime timestamp = QDateTime::currentDateTime();
  statusBar()->showMessage(
      QStringLiteral("Auto-gathering context (%1 request(s))…").arg(requests.size()));

  CommonUi::AsyncTask<ContextResult>::run(
      this,
      [canonicalRepo, requests](const auto &) {
        return gatherContext(canonicalRepo, requests);
      },
      [this, timestamp, canonicalRepo, plan, requests](ContextResult result) {
        constexpr int kMaxContextHistory = 50;
        ContextHistoryEntry entry;
        entry.id = nextContextHistoryId_++;
        entry.timestamp = timestamp;
        entry.repository = canonicalRepo;
        entry.plan = plan;
        entry.result = result;
        contextHistory_.prepend(entry);
        while (contextHistory_.size() > kMaxContextHistory) {
          contextHistory_.removeLast();
        }

        QString summary = plan.value(QStringLiteral("summary")).toString().trimmed();
        if (summary.isEmpty()) {
          summary = QStringLiteral("%1 context request(s)").arg(requests.size());
        }
        QString label = QStringLiteral("%1  %2").arg(
            timestamp.toString(QStringLiteral("HH:mm")), summary);
        if (!result.errors.isEmpty()) {
          label += QStringLiteral(" (%1 err)").arg(result.errors.size());
        }

        auto *item = new QListWidgetItem(label);
        item->setData(Qt::UserRole, entry.id);
        QString tooltip = QStringLiteral("%1 — %2\n%3 request(s), %4 char(s), %5 error(s)")
                              .arg(timestamp.toString(QStringLiteral("HH:mm:ss")),
                                   canonicalRepo)
                              .arg(requests.size())
                              .arg(result.output.size())
                              .arg(result.errors.size());
        if (!result.errors.isEmpty()) {
          tooltip += QStringLiteral("\n\n") + result.errors.join(QLatin1Char('\n'));
          item->setForeground(failedRowInk());
        }
        item->setToolTip(tooltip);
        contextHistoryList_->insertItem(0, item);
        while (contextHistoryList_->count() > kMaxContextHistory) {
          delete contextHistoryList_->takeItem(contextHistoryList_->count() - 1);
        }

        statusBar()->showMessage(
            QStringLiteral("Context ready (%1): %2 char(s), %3 error(s). Click to view, "
                           "double-click to copy.")
                .arg(timestamp.toString(QStringLiteral("HH:mm")))
                .arg(result.output.size())
                .arg(result.errors.size()));
      },
      [this](const QString &error) {
        statusBar()->showMessage(
            QStringLiteral("Auto context request failed: %1").arg(error));
      });
}

void MainWindow::contextHistoryItemClicked(QListWidgetItem *item) {
  if (!item) {
    return;
  }
  const ContextHistoryEntry *entry =
      findContextHistoryEntry(item->data(Qt::UserRole).toInt());
  if (!entry) {
    return;
  }

  debounceTimer_->stop();
  plan_ = entry->plan;
  hasPlan_ = true;
  schemaErrors_ = loadSchemaErrors(plan_);
  setEditorText(prettyJson(plan_));

  failedRows_.clear();
  contextRowStatus_.clear();
  contextRowTooltips_.clear();
  const QJsonArray requests = plan_.value(QStringLiteral("context_requests")).toArray();
  for (qsizetype i = 0; i < requests.size(); ++i) {
    if (i >= entry->result.entries.size()) {
      break;
    }
    const QString entryText = entry->result.entries.at(i);
    if (entryText.startsWith(QStringLiteral("ERROR: "))) {
      failedRows_[{QStringLiteral("context_requests"), static_cast<int>(i)}].append(
          entryText.mid(7));
    } else if (!entryText.isEmpty()) {
      QString preview = entryText.trimmed();
      preview.replace(QLatin1Char('\n'), QStringLiteral(" · "));
      if (preview.size() > 200) {
        preview = preview.left(200) + QChar(0x2026);
      }
      contextRowStatus_.insert(static_cast<int>(i), preview);
      contextRowTooltips_.insert(static_cast<int>(i), entryText);
    }
  }

  populatePathTable();
  updateApplyButtonState();
  const QString header =
      QStringLiteral("Context gathered at %1 (%2) — %3 char(s), %4 error(s).\n\n")
          .arg(entry->timestamp.toString(QStringLiteral("HH:mm:ss")),
               entry->repository)
          .arg(entry->result.output.size())
          .arg(entry->result.errors.size());
  setReport(header + entry->result.output);
  statusBar()->showMessage(
      QStringLiteral("Loaded context result from %1 (%2 char(s)).")
          .arg(entry->timestamp.toString(QStringLiteral("HH:mm")))
          .arg(entry->result.output.size()));
}

void MainWindow::contextHistoryItemDoubleClicked(QListWidgetItem *item) {
  if (!item) {
    return;
  }
  const ContextHistoryEntry *entry =
      findContextHistoryEntry(item->data(Qt::UserRole).toInt());
  if (!entry) {
    return;
  }

  const QString payload = entry->result.output;
  emit clipboardPayloadWritten(
      QCryptographicHash::hash(payload.toUtf8(), QCryptographicHash::Sha256));

  bool copied = false;
  if (qEnvironmentVariableIsSet("PROMPTER_DISABLE_AUTO_CLIPBOARD") ||
      QGuiApplication::platformName() == QStringLiteral("offscreen")) {
    QApplication::clipboard()->setText(payload);
    copied = true;
  } else {
    copied = CommonUi::Clipboard::copyText(
        payload, QString::fromLatin1(CommonUi::Clipboard::kTextPlainUtf8),
        CommonUi::Clipboard::CopyMode::Synchronous);
    if (!copied) {
      QApplication::clipboard()->setText(payload);
      copied = (QApplication::clipboard()->text() == payload);
    }
  }

  statusBar()->showMessage(
      copied ? QStringLiteral("Copied context result from %1 (%2 char(s)) to clipboard.")
                   .arg(entry->timestamp.toString(QStringLiteral("HH:mm")))
                   .arg(payload.size())
             : QStringLiteral("Could not copy context result to clipboard."));
}

} // namespace Prompter
