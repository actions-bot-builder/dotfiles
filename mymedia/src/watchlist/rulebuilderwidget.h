#pragma once

#include "watchlist/watchlistrule.h"
#include <common-qt/template_completer.h>
#include <common-qt/undo_controller.h>

#include <QComboBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QUndoStack>
#include <QVBoxLayout>
#include <QVector>

// Rule builder widget and its rule change dialogs.

class RulePreviewModel;
class QListView;
class QTableWidgetItem;

namespace CommonUi {
class ColorSwatchButton;
class TableWidget;
}

class RuleBuilderWidget : public QWidget {
  Q_OBJECT
public:
  /// Complete undoable state: rule list plus the selection the user needs
  /// back when a change is undone.
  struct Snapshot {
    QList<WatchlistRule> rules;
    int currentRuleIndex = -1;
    bool operator==(const Snapshot &) const = default;
  };

  explicit RuleBuilderWidget(QWidget *parent = nullptr);

  [[nodiscard]] bool saveChanges();
  bool isValid() const { return m_lastValidationError.isEmpty(); }
  QString validationError() const { return m_lastValidationError; }

  /// What Apply & Save would change in watchlist_rules.json, as a line-based
  /// diff against the rules as they were when this editor opened (or was last
  /// saved). Empty when nothing would be written.
  QString pendingChangesDiff();

  bool canUndo() const { return m_undoStack.canUndo(); }
  bool canRedo() const { return m_undoStack.canRedo(); }

  QLineEdit *subtitleTemplateEdit() const { return m_subtitleTmplEdit; }
  QLineEdit *badgeTextEdit() const { return m_badgeTextEdit; }
  CommonUi::TemplateCompleter *subtitleCompleter() const { return m_subtitleCompleter; }
  CommonUi::TemplateCompleter *badgeCompleter() const { return m_badgeCompleter; }

  /// Application-data history; already registered under "rule-builder". An
  /// owning window registers it with its own CommonUi::UndoController instead
  /// of using the built-in buttons.
  QUndoStack *undoStack() { return &m_undoStack; }

signals:
  void validityChanged(bool isValid);

public slots:
  void undo();
  void redo();

public:
  void onAddRule();
  void onDeleteRule();
  /// Moves the rule at `from` so it lands at index `to`; no-op when either index
  /// is out of range or they are the same. This is what a precedence drag does.
  void moveRuleRow(int from, int to);
  void onAddCondition();
  void onDeleteCondition(int row);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
  void onRuleSelectionChanged();
  /// Applies the row order the precedence list got from a drag and drop.
  void syncRuleOrderFromList();
  /// A Field or Operator cell was committed by its dropdown editor.
  void onConditionItemChanged(QTableWidgetItem *item);

  void validateAndApplyCurrent();

private:

  void setupUi();
  void populateRulesList(int selectIndex = 0);
  void loadRuleToEditor(int index);
  void saveEditorToRule(int index);
  void setConditionValueEditor(int row, const QString &field, const QJsonValue &value);
  void updatePreview();
  void syncUndoButtons();
  void applySnapshot(const Snapshot &snapshot);
  Snapshot currentSnapshot();
  /// `before` is taken by value: callers pass m_lastSnapshot, which this
  /// replaces, and the command must keep the state it was measured against.
  void pushSnapshot(Snapshot before, Snapshot after, const QString &text);
  /// Records the editor's current state as one undo step when it differs from
  /// the last committed one. Every editor writes through this, so a condition
  /// change is as undoable as adding or deleting a rule.
  void commitEditorChange(const QString &text);

  QList<WatchlistRule> m_rules;
  QList<WatchlistRule> m_savedRules;
  /// The state the editor last committed (or loaded); the "before" of the next
  /// undo step.
  Snapshot m_lastSnapshot;
  int m_currentRuleIndex = -1;
  QString m_lastValidationError;

  CommonUi::UndoController m_undoController;
  QUndoStack m_undoStack;

  QListWidget *m_rulesList = nullptr;
  QPushButton *m_addRuleBtn = nullptr;
  QPushButton *m_deleteRuleBtn = nullptr;
  QPushButton *m_undoBtn = nullptr;
  QPushButton *m_redoBtn = nullptr;

  QWidget *m_editorContainer = nullptr;
  QLineEdit *m_ruleNameEdit = nullptr;
  QSpinBox *m_prioritySpin = nullptr;
  CommonUi::TableWidget *m_conditionsTable = nullptr;
  QPushButton *m_addConditionBtn = nullptr;

  QLineEdit *m_badgeTextEdit = nullptr;
  CommonUi::ColorSwatchButton *m_badgeColorBtn = nullptr;
  QColor m_badgeColor;

  CommonUi::ColorSwatchButton *m_stripeColorBtn = nullptr;
  QColor m_stripeColor;

  QLineEdit *m_subtitleTmplEdit = nullptr;
  CommonUi::TemplateCompleter *m_subtitleCompleter = nullptr;
  CommonUi::TemplateCompleter *m_badgeCompleter = nullptr;
  QLabel *m_statusErrorLabel = nullptr;
  QLabel *m_previewHeadingLabel = nullptr;
  QListView *m_previewView = nullptr;
  RulePreviewModel *m_previewModel = nullptr;
};

class RuleBuilderDialog : public QDialog {
  Q_OBJECT
public:
  explicit RuleBuilderDialog(QWidget *parent = nullptr);

private slots:
  void onSaveAndClose();

private:
  RuleBuilderWidget *m_builder = nullptr;
  QPushButton *m_saveBtn = nullptr;
};

/// Shows what Apply & Save is about to write, before it is written.
class RuleChangesDialog : public QDialog {
  Q_OBJECT
public:
  explicit RuleChangesDialog(const QString &diff, QWidget *parent = nullptr);
};
