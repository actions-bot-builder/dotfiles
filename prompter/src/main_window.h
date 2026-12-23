#pragma once

#include "context_gatherer.h"
#include "dry_run.h"
#include "json_parser.h"
#include "patch_engine.h"

#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <QPair>

// Prompter main window and repository tabs.

class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTimer;

namespace CommonUi {
class CodeTextEdit;
class TableWidget;
}

namespace Prompter {

class MainWindow : public QMainWindow {
  Q_OBJECT
public:
  explicit MainWindow(const QString &initialDirectory = QString(),
                      QWidget *parent = nullptr);
  QString repositoryPath() const;

signals:
  void repositoryPathChanged(const QString &repositoryPath);

private:
  void buildUi();
  bool parseCurrentEditor();
  QStringList loadSchemaErrors(const QJsonObject &plan) const;
  void populatePathTable();
  void pathCellChanged(int row, int column);
  void editorChanged();
  void setEditorText(const QString &text);
  void setReport(const QString &text);
  void setBusy(bool busy);
  void updateApplyButtonState();
  void startDryRun();
  void startApply();
  void startContextGather();
  void applyPreflightFinished(const QVector<Finding> &findings);
  void startPostApplyContext(const QString &repository, const QJsonObject &plan,
                             const QVector<OperationPlan> &applied,
                             const QJsonArray &failures, const QString &note = {});
  void appendReport(const QString &text);
  void saveSession();
  bool restoreSession();
  void browseRepository();
  void loadClipboard();
  void copyCorrectedJson();

  QString planFingerprint(const QJsonObject &plan, const QString &repository) const;
  QString sessionPath() const;

  QLineEdit *repositoryEdit_ = nullptr;
  QPushButton *browseButton_ = nullptr;
  QPushButton *loadClipboardButton_ = nullptr;
  QPushButton *repairButton_ = nullptr;
  QPushButton *applyButton_ = nullptr;
  QPushButton *copyButton_ = nullptr;
  CommonUi::CodeTextEdit *editor_ = nullptr;
  QPlainTextEdit *report_ = nullptr;
  CommonUi::TableWidget *pathTable_ = nullptr;
  QTimer *debounceTimer_ = nullptr;

  QString initialDirectory_;
  QJsonObject plan_;
  bool hasPlan_ = false;
  QStringList schemaErrors_;
  QHash<QPair<QString, int>, QStringList> failedRows_;
  bool loadingTable_ = false;
  bool updatingEditor_ = false;
  bool busy_ = false;
  QString lastAppliedFingerprint_;
  QJsonObject pendingApplyPlan_;
  QString pendingApplyRepository_;
  int dryRunGeneration_ = 0;
  QString dryRunFingerprint_;
};

} // namespace Prompter
