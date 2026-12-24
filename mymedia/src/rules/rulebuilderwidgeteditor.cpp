#include "rules/rulebuilderwidget.h"
#include "app/styles.h"
#include "watchlist/view/watchlistdelegate.h"
#include "watchlist/model/watchlistmodel.h"
#include <common-qt/ui.h>

#include <common-qt/widgets.h>
#include <QAbstractListModel>


#include "rules/rulebuilderwidgetinternal.h"

using namespace rulebuilder_detail;

void RuleBuilderWidget::loadRuleToEditor(int index) {
  if (index < 0 || index >= m_rules.size()) {
    return;
  }
  m_currentRuleIndex = index;
  const WatchlistRule &r = m_rules[index];

  m_ruleNameEdit->blockSignals(true);
  m_prioritySpin->blockSignals(true);
  m_badgeTextEdit->blockSignals(true);
  m_subtitleTmplEdit->blockSignals(true);

  m_ruleNameEdit->setText(r.name);
  m_prioritySpin->setValue(r.priority);
  m_badgeTextEdit->setText(r.badgeText);
  m_badgeColor = r.badgeColor;
  m_badgeColorBtn->setColor(m_badgeColor);

  m_stripeColor = r.stripeColor;
  m_stripeColorBtn->setColor(m_stripeColor);

  m_subtitleTmplEdit->setText(r.subtitleTemplate);

  m_ruleNameEdit->blockSignals(false);
  m_prioritySpin->blockSignals(false);
  m_badgeTextEdit->blockSignals(false);
  m_subtitleTmplEdit->blockSignals(false);

  m_conditionsTable->blockSignals(true);
  m_conditionsTable->setRowCount(0);
  for (int i = 0; i < r.conditions.size(); ++i) {
    const auto &c = r.conditions[i];
    m_conditionsTable->insertRow(i);

    // Field and Operator are plain cells; the delegate opens their dropdown.
    // A stored value the schema no longer lists stays visible as written.
    auto *fieldItem = new QTableWidgetItem(c.field);
    fieldItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
    m_conditionsTable->setItem(i, 0, fieldItem);

    auto *opItem = new QTableWidgetItem(c.op);
    opItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
    m_conditionsTable->setItem(i, 1, opItem);

    setConditionValueEditor(i, c.field, c.value);

    auto *delBtn = new QPushButton();
    delBtn->setIcon(CommonUi::Icons::trash());
    delBtn->setToolTip("Delete this condition");
    delBtn->setFixedSize(28, 28);
    delBtn->setCursor(Qt::PointingHandCursor);
    CommonUi::setStyleVariant(delBtn, CommonUi::StyleVariant::Danger);
    connect(delBtn, &QPushButton::clicked, this, [this, i]() { onDeleteCondition(i); });
    m_conditionsTable->setCellWidget(i, 3, delBtn);
    padConditionRowCell(delBtn);
  }
  m_conditionsTable->blockSignals(false);

  m_editorContainer->setEnabled(true);
  validateAndApplyCurrent();
  // Loading a rule is the baseline the next editor change is measured against.
  m_lastSnapshot = currentSnapshot();
}

void RuleBuilderWidget::saveEditorToRule(int index) {
  if (index < 0 || index >= m_rules.size()) {
    return;
  }
  WatchlistRule &r = m_rules[index];
  r.name = m_ruleNameEdit->text().trimmed();
  r.priority = m_prioritySpin->value();
  r.badgeText = m_badgeTextEdit->text().trimmed();
  r.badgeColor = m_badgeColor;
  r.stripeColor = m_stripeColor;
  r.subtitleTemplate = m_subtitleTmplEdit->text().trimmed();

  r.conditions.clear();
  for (int i = 0; i < m_conditionsTable->rowCount(); ++i) {
    const QTableWidgetItem *fieldItem = m_conditionsTable->item(i, 0);
    const QTableWidgetItem *opItem = m_conditionsTable->item(i, 1);
    const QWidget *valueEditor = m_conditionsTable->cellWidget(i, 2);
    if (!fieldItem || !opItem || !valueEditor)
      continue;

    RuleCondition c;
    c.field = fieldItem->text();
    c.op = opItem->text();
    const QJsonValue rawValue = conditionValueFromWidget(valueEditor);

    // Parse according to the schema type, not the editor's shape: a tag named
    // "123" must stay a tag and a text field containing "true" must stay text.
    const RuleSchema::FieldSpec *fieldSpec = RuleSchema::field(c.field);
    const RuleSchema::FieldType type = fieldSpec ? fieldSpec->type : RuleSchema::FieldType::Text;
    switch (type) {
    case RuleSchema::FieldType::Boolean:
      c.value = conditionValueChecked(rawValue);
      break;
    case RuleSchema::FieldType::Integer:
      c.value = rawValue.isDouble() ? rawValue.toInt() : rawValue.toString().toInt();
      break;
    case RuleSchema::FieldType::Text:
    case RuleSchema::FieldType::Tags:
      c.value = rawValue.isBool() ? conditionValueText(rawValue) : rawValue.toString();
      break;
    }
    r.conditions.append(c);
  }
}

void RuleBuilderWidget::onConditionItemChanged(QTableWidgetItem *item) {
  if (!item) {
    return;
  }
  const int row = item->row();
  if (item->column() == 0) {
    // A new field may not support the stored operator or value editor.
    const QString field = item->text();
    if (QTableWidgetItem *opItem = m_conditionsTable->item(row, 1)) {
      const QStringList operators = RuleSchema::operatorNamesFor(field);
      const QString op = operators.contains(opItem->text()) ? opItem->text() : operators.value(0);
      if (opItem->text() != op) {
        const QSignalBlocker blocker(m_conditionsTable);
        opItem->setText(op);
      }
    }
    setConditionValueEditor(row, field,
                            conditionValueFromWidget(m_conditionsTable->cellWidget(row, 2)));
    validateAndApplyCurrent();
    commitEditorChange(QStringLiteral("Change condition field"));
    return;
  }
  if (item->column() == 1) {
    validateAndApplyCurrent();
    commitEditorChange(QStringLiteral("Change condition operator"));
  }
}

void RuleBuilderWidget::setConditionValueEditor(int row, const QString &field,
                                                const QJsonValue &value) {
  const RuleSchema::FieldSpec *spec = RuleSchema::field(field);
  if (spec && spec->type == RuleSchema::FieldType::Boolean) {
    auto *check = new QCheckBox(m_conditionsTable);
    check->setToolTip(QStringLiteral("Tick when the condition requires this to be true"));
    check->setChecked(conditionValueChecked(value));
    CommonUi::makeFlat(check);
    check->setContentsMargins(0, CommonUi::scalePx(2), 0, CommonUi::scalePx(2));
    connect(check, &QCheckBox::toggled, this, [this]() {
      validateAndApplyCurrent();
      commitEditorChange(QStringLiteral("Change condition value"));
    });
    m_conditionsTable->setCellWidget(row, 2, check);
    return;
  }

  auto *edit = new QLineEdit(m_conditionsTable);
  edit->setText(conditionValueText(value));
  connect(edit, &QLineEdit::textChanged, this, &RuleBuilderWidget::validateAndApplyCurrent);
  // One undo step per edit, not one per keystroke: the text is applied live for
  // validation and preview, and committed when the field is left.
  connect(edit, &QLineEdit::editingFinished, this,
          [this]() { commitEditorChange(QStringLiteral("Change condition value")); });
  m_conditionsTable->setCellWidget(row, 2, edit);
  padConditionRowCell(edit);
}

RuleBuilderWidget::Snapshot RuleBuilderWidget::currentSnapshot() {
  if (m_currentRuleIndex >= 0 && m_currentRuleIndex < m_rules.size()) {
    saveEditorToRule(m_currentRuleIndex);
  }
  return {m_rules, m_currentRuleIndex};
}

void RuleBuilderWidget::onAddRule() {
  const Snapshot before = currentSnapshot();
  WatchlistRule r;
  r.id = QString("rule_%1").arg(QDateTime::currentMSecsSinceEpoch());
  r.name = "Custom Rule";
  r.priority = 3;
  r.subtitleTemplate = "Watched S{watched} • S{latest} Aired";
  m_rules.append(r);
  pushSnapshot(before, {m_rules, static_cast<int>(m_rules.size()) - 1}, QStringLiteral("Add rule"));
}

void RuleBuilderWidget::onDeleteRule() {
  if (m_currentRuleIndex >= 0 && m_currentRuleIndex < m_rules.size()) {
    const Snapshot before = currentSnapshot();
    m_rules.removeAt(m_currentRuleIndex);
    pushSnapshot(before, {m_rules, std::max(0, m_currentRuleIndex - 1)},
                 QStringLiteral("Delete rule"));
  }
}

void RuleBuilderWidget::moveRuleRow(int from, int to) {
  if (from < 0 || from >= m_rules.size() || to < 0 || to >= m_rules.size() || from == to) {
    return;
  }
  const Snapshot before = currentSnapshot();
  m_rules.move(from, to);
  pushSnapshot(before, {m_rules, to}, QStringLiteral("Reorder rules"));
}

bool RuleBuilderWidget::eventFilter(QObject *watched, QEvent *event) {
  if (m_rulesList && watched == m_rulesList->viewport() && event->type() == QEvent::Drop) {
    QTimer::singleShot(0, this, &RuleBuilderWidget::syncRuleOrderFromList);
  }
  return QWidget::eventFilter(watched, event);
}

void RuleBuilderWidget::syncRuleOrderFromList() {
  if (!m_rulesList || m_rulesList->count() != m_rules.size()) {
    return;
  }

  // Capture the editor first: the snapshot carries the pending text into the
  // rules the drag then reorders, instead of applying a stale copy.
  const Snapshot before = currentSnapshot();
  const QString selectedId =
      before.currentRuleIndex >= 0 && before.currentRuleIndex < before.rules.size()
          ? before.rules.at(before.currentRuleIndex).id
          : QString();

  QList<WatchlistRule> reordered;
  reordered.reserve(before.rules.size());
  for (int row = 0; row < m_rulesList->count(); ++row) {
    const QString id = m_rulesList->item(row)->data(Qt::UserRole).toString();
    const auto it = std::find_if(before.rules.cbegin(), before.rules.cend(),
                                 [&id](const WatchlistRule &rule) { return rule.id == id; });
    if (it == before.rules.cend()) {
      // An item the rule list no longer knows: put the view back on the model.
      populateRulesList(before.currentRuleIndex);
      return;
    }
    reordered.append(*it);
  }

  bool changed = false;
  for (int i = 0; i < reordered.size(); ++i) {
    if (!(reordered.at(i) == before.rules.at(i))) {
      changed = true;
      break;
    }
  }
  if (!changed) {
    return;
  }

  int selectIndex = 0;
  for (int i = 0; i < reordered.size(); ++i) {
    if (reordered.at(i).id == selectedId) {
      selectIndex = i;
      break;
    }
  }
  pushSnapshot(before, {reordered, selectIndex}, QStringLiteral("Reorder rules"));
}

void RuleBuilderWidget::onAddCondition() {
  if (m_currentRuleIndex < 0 || m_currentRuleIndex >= m_rules.size())
    return;
  const Snapshot before = currentSnapshot();
  QString field = RuleSchema::fieldNames().value(0);
  for (const auto &spec : RuleSchema::fields()) {
    if (RuleSchema::operatorNamesFor(spec.name).contains(QStringLiteral("greater_than"))) {
      field = spec.name;
      break;
    }
  }
  const QStringList operators = RuleSchema::operatorNamesFor(field);
  const QString op = operators.contains(QStringLiteral("greater_than"))
                         ? QStringLiteral("greater_than")
                         : operators.value(0);
  m_rules[m_currentRuleIndex].conditions.append({field, op, 0});
  pushSnapshot(before, {m_rules, m_currentRuleIndex}, QStringLiteral("Add condition"));
}

void RuleBuilderWidget::onDeleteCondition(int row) {
  if (m_currentRuleIndex < 0 || m_currentRuleIndex >= m_rules.size())
    return;
  const Snapshot before = currentSnapshot();
  if (row >= 0 && row < m_rules[m_currentRuleIndex].conditions.size()) {
    m_rules[m_currentRuleIndex].conditions.removeAt(row);
  }
  pushSnapshot(before, {m_rules, m_currentRuleIndex}, QStringLiteral("Delete condition"));
}

void RuleBuilderWidget::validateAndApplyCurrent() {
  if (m_currentRuleIndex >= 0 && m_currentRuleIndex < m_rules.size()) {
    saveEditorToRule(m_currentRuleIndex);
    const QString err = RuleEngine::validateRule(
        m_rules[m_currentRuleIndex], m_currentRuleIndex == m_rules.size() - 1);
    m_lastValidationError = err;
    if (!err.isEmpty()) {
      m_statusErrorLabel->setText("Warning: " + err);
      emit validityChanged(false);
    } else {
      m_statusErrorLabel->clear();
      emit validityChanged(true);
      auto *item = m_rulesList->item(m_currentRuleIndex);
      if (item) {
        item->setText(QString("%1. %2 (Pri %3)")
                          .arg(m_currentRuleIndex + 1)
                          .arg(m_rules[m_currentRuleIndex].name)
                          .arg(m_rules[m_currentRuleIndex].priority));
      }
    }
  }
  updatePreview();
}

void RuleBuilderWidget::updatePreview() {
  if (m_currentRuleIndex < 0 || m_currentRuleIndex >= m_rules.size()) {
    m_previewModel->clear();
    return;
  }
  MediaItem sample;
  sample.title = "Sample Title";
  sample.progress = 1;
  sample.totalUnits = 2;
  // Relative to today so a rule previewing "days until release" always matches.
  sample.nextReleaseDate = CommonUi::Dates::today().addDays(14).toString(Qt::ISODate);

  m_previewModel->setSample(sample, m_rules[m_currentRuleIndex]);
}

bool RuleBuilderWidget::saveChanges() {
  if (m_currentRuleIndex >= 0 && m_currentRuleIndex < m_rules.size()) {
    saveEditorToRule(m_currentRuleIndex);
  }
  // Position-aware, like load(): a mid-list unconditional rule is refused instead
  // of being written and then dropped on the next launch.
  for (int index = 0; index < m_rules.size(); ++index) {
    const QString err = RuleEngine::validateRule(m_rules.at(index), index == m_rules.size() - 1);
    if (!err.isEmpty()) {
      m_lastValidationError = err;
      return false;
    }
  }
  m_lastValidationError.clear();
  const bool saved = RuleEngine::instance().saveRules(m_rules);
  if (saved) {
    m_undoStack.setClean();
    m_savedRules = m_rules;
    m_lastSnapshot = currentSnapshot();
  } else {
    // Without this the dialog reports a save failure with an empty message.
    m_lastValidationError =
        QStringLiteral("Could not safely save %1: it changed, contains data this build cannot edit, or was written by a newer build.")
            .arg(RuleEngine::defaultRulesFilePath());
  }
  return saved;
}

QString RuleBuilderWidget::pendingChangesDiff() {
  return rulesDiff(m_savedRules, currentSnapshot().rules);
}
