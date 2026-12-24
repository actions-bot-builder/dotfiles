#include "rules/rulebuilderwidget.h"
#include <common-qt/ui.h>
#include "app/styles.h"
#include "watchlist/view/watchlistdelegate.h"
#include "watchlist/model/watchlistmodel.h"

#include <common-qt/widgets.h>
#include <QAbstractListModel>


#include "rules/rulebuilderwidgetinternal.h"

#include <common-qt/combo_box_delegate.h>

using namespace rulebuilder_detail;

RuleBuilderWidget::RuleBuilderWidget(QWidget *parent) : QWidget(parent) {
  m_undoStack.setUndoLimit(100);
  m_undoController.registerStack(QStringLiteral("rule-builder"), &m_undoStack);

  m_rules = RuleEngine::instance().rules();
  m_savedRules = m_rules;
  setupUi();
  populateRulesList(0);
}

void RuleBuilderWidget::setupUi() {
  auto *rootLayout = new QHBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(8);

  auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal, this);

  auto *leftPane = new QWidget(this);
  auto *leftLayout = new QVBoxLayout(leftPane);
  leftLayout->setContentsMargins(0, 0, 0, 0);
  leftLayout->setSpacing(6);

  auto *rulesHeader = new QLabel("Evaluation Precedence (Top to Bottom):", leftPane);
  CommonUi::setStyleVariant(rulesHeader, CommonUi::StyleVariant::Section);
  leftLayout->addWidget(rulesHeader);

  m_rulesList = new QListWidget(leftPane);
  CommonUi::setStyleVariant(m_rulesList, CommonUi::StyleVariant::Panel);
  connect(m_rulesList, &QListWidget::currentRowChanged, this,
          &RuleBuilderWidget::onRuleSelectionChanged);
  m_rulesList->setDragDropMode(QAbstractItemView::InternalMove);
  m_rulesList->setDefaultDropAction(Qt::MoveAction);
  m_rulesList->setDragEnabled(true);
  m_rulesList->setAcceptDrops(true);
  m_rulesList->setDropIndicatorShown(true);
  m_rulesList->viewport()->installEventFilter(this);
  leftLayout->addWidget(m_rulesList, 1);

  auto *listBtnRow = new QHBoxLayout();
  listBtnRow->setSpacing(4);

  m_addRuleBtn = new CommonUi::SmallButton("+ Add", leftPane);
  connect(m_addRuleBtn, &QPushButton::clicked, this, &RuleBuilderWidget::onAddRule);
  listBtnRow->addWidget(m_addRuleBtn);

  m_deleteRuleBtn = new CommonUi::SmallButton("- Del", leftPane);
  connect(m_deleteRuleBtn, &QPushButton::clicked, this, &RuleBuilderWidget::onDeleteRule);
  listBtnRow->addWidget(m_deleteRuleBtn);

  m_undoBtn = new CommonUi::SmallButton("↶ Undo", leftPane);
  m_undoBtn->setToolTip("Undo last change (Ctrl+Z)");
  m_undoBtn->setEnabled(false);
  connect(m_undoBtn, &QPushButton::clicked, m_undoController.undoAction(), &QAction::trigger);
  listBtnRow->addWidget(m_undoBtn);

  m_redoBtn = new CommonUi::SmallButton("↷ Redo", leftPane);
  m_redoBtn->setToolTip("Redo undone change (Ctrl+Y / Ctrl+Shift+Z)");
  m_redoBtn->setEnabled(false);
  connect(m_redoBtn, &QPushButton::clicked, m_undoController.redoAction(), &QAction::trigger);
  listBtnRow->addWidget(m_redoBtn);

  leftLayout->addLayout(listBtnRow);
  splitter->addWidget(leftPane);

  addAction(m_undoController.undoAction());
  addAction(m_undoController.redoAction());
  connect(m_undoController.undoAction(), &QAction::changed, this,
          &RuleBuilderWidget::syncUndoButtons);
  connect(m_undoController.redoAction(), &QAction::changed, this,
          &RuleBuilderWidget::syncUndoButtons);

  m_editorContainer = new QWidget(this);
  auto *editLayout = new QVBoxLayout(m_editorContainer);
  editLayout->setContentsMargins(6, 0, 0, 0);
  editLayout->setSpacing(6);

  auto *nameRow = new QHBoxLayout();
  nameRow->addWidget(new QLabel("Rule Name:", m_editorContainer));
  m_ruleNameEdit = new QLineEdit(m_editorContainer);
  connect(m_ruleNameEdit, &QLineEdit::textChanged, this,
          &RuleBuilderWidget::validateAndApplyCurrent);
  connect(m_ruleNameEdit, &QLineEdit::editingFinished, this,
          [this]() { commitEditorChange(QStringLiteral("Change rule name")); });
  nameRow->addWidget(m_ruleNameEdit, 1);

  nameRow->addWidget(new QLabel("Priority Tier:", m_editorContainer));
  m_prioritySpin = new QSpinBox(m_editorContainer);
  // Negative tiers are supported by RuleEngine and by shipped/user rules (they
  // sort above tier 0); clamping them to 0 here rewrote such a rule the moment
  // it was opened.
  m_prioritySpin->setRange(-999, 999);
  m_prioritySpin->setObjectName(QStringLiteral("ruleBuilderPriority"));
  m_prioritySpin->setToolTip("Lower priority numbers sort first (0 is highest)");
  connect(m_prioritySpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this]() {
    validateAndApplyCurrent();
    commitEditorChange(QStringLiteral("Change priority"));
  });
  nameRow->addWidget(m_prioritySpin);
  editLayout->addLayout(nameRow);

  auto *condHeader = new QLabel("Conditions (All must match):", m_editorContainer);
  CommonUi::setStyleVariant(condHeader, CommonUi::StyleVariant::Section);
  editLayout->addWidget(condHeader);

  m_conditionsTable = new CommonUi::TableWidget(0, 4, m_editorContainer);
  m_conditionsTable->setProperty(CommonUi::StyleProperties::NeutralItemHighlight, true);
  CommonUi::applyTableStyle(m_conditionsTable);
  m_conditionsTable->setHorizontalHeaderLabels({"Field", "Operator", "Value", ""});
  m_conditionsTable->setResizableColumns(/*flexColumn=*/2);
  m_conditionsTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
  m_conditionsTable->setColumnWidth(0, 230);
  m_conditionsTable->setColumnWidth(1, 130);
  m_conditionsTable->setColumnWidth(3, 36);
  m_conditionsTable->setWordWrap(false);

  // Field and Operator are dropdown cells painted by the same delegate the
  // watch order table uses: the closed cell is plain text on the row, and a
  // click opens the combo. A field keeps its description in the dropdown.
  auto *fieldDelegate = new CommonUi::ComboBoxDelegate(sortedFieldNames(), m_conditionsTable);
  fieldDelegate->setValueRole(Qt::DisplayRole);
  fieldDelegate->setEditorDecorator([](QComboBox *combo) {
    combo->view()->setItemDelegate(new CommonUi::StandardListItemDelegate(combo));
    for (int i = 0; i < combo->count(); ++i) {
      const RuleSchema::FieldSpec *spec = RuleSchema::field(combo->itemText(i));
      if (!spec) {
        continue;
      }
      const QModelIndex index = combo->model()->index(i, combo->modelColumn());
      combo->model()->setData(index, spec->description, CommonUi::SubtitleRole);
      combo->model()->setData(index, true, CommonUi::SubtitleOnSecondLineRole);
      combo->model()->setData(index, 46, CommonUi::HeightRole);
    }
  });
  m_conditionsTable->setItemDelegateForColumn(0, fieldDelegate);

  auto *operatorDelegate = new CommonUi::ComboBoxDelegate(
      [this](const QModelIndex &index) {
        const QTableWidgetItem *fieldItem = m_conditionsTable->item(index.row(), 0);
        return RuleSchema::operatorNamesFor(fieldItem ? fieldItem->text() : QString());
      },
      m_conditionsTable);
  operatorDelegate->setValueRole(Qt::DisplayRole);
  m_conditionsTable->setItemDelegateForColumn(1, operatorDelegate);

  CommonUi::openCellEditorOnClick(m_conditionsTable, {0, 1});
  connect(m_conditionsTable, &QTableWidget::itemChanged, this,
          &RuleBuilderWidget::onConditionItemChanged);

  editLayout->addWidget(m_conditionsTable, 1);

  m_addConditionBtn = new QPushButton("+ Add Condition", m_editorContainer);
  connect(m_addConditionBtn, &QPushButton::clicked, this, &RuleBuilderWidget::onAddCondition);
  editLayout->addWidget(m_addConditionBtn);

  auto *presHeader = new QLabel("Visual Presentation:", m_editorContainer);
  CommonUi::setStyleVariant(presHeader, CommonUi::StyleVariant::Section);
  editLayout->addWidget(presHeader);

  auto *badgeRow = new QHBoxLayout();
  badgeRow->addWidget(new QLabel("Badge Text:", m_editorContainer));
  m_badgeTextEdit = new QLineEdit(m_editorContainer);
  m_badgeTextEdit->setObjectName(QStringLiteral("ruleBadgeTextEdit"));
  m_badgeTextEdit->setPlaceholderText("e.g. NEW SEASON or Premiere: {next_air}");
  connect(m_badgeTextEdit, &QLineEdit::textChanged, this,
          &RuleBuilderWidget::validateAndApplyCurrent);
  connect(m_badgeTextEdit, &QLineEdit::editingFinished, this,
          [this]() { commitEditorChange(QStringLiteral("Change badge text")); });
  badgeRow->addWidget(m_badgeTextEdit, 1);

  m_badgeColorBtn = new CommonUi::ColorSwatchButton("Badge Color", m_editorContainer);
  m_badgeColorBtn->setPickerTitle(QStringLiteral("Select Badge Color"));
  connect(m_badgeColorBtn, &CommonUi::ColorSwatchButton::colorChanged, this,
          [this](const QColor &color) {
            m_badgeColor = color;
            validateAndApplyCurrent();
            commitEditorChange(QStringLiteral("Change badge colour"));
          });
  badgeRow->addWidget(m_badgeColorBtn);

  m_stripeColorBtn = new CommonUi::ColorSwatchButton("Stripe Color", m_editorContainer);
  m_stripeColorBtn->setPickerTitle(QStringLiteral("Select Stripe Accent Color"));
  connect(m_stripeColorBtn, &CommonUi::ColorSwatchButton::colorChanged, this,
          [this](const QColor &color) {
            m_stripeColor = color;
            validateAndApplyCurrent();
            commitEditorChange(QStringLiteral("Change stripe colour"));
          });
  badgeRow->addWidget(m_stripeColorBtn);
  editLayout->addLayout(badgeRow);

  auto *subRow = new QHBoxLayout();
  subRow->addWidget(new QLabel("Subtitle Template:", m_editorContainer));
  m_subtitleTmplEdit = new QLineEdit(m_editorContainer);
  m_subtitleTmplEdit->setObjectName(QStringLiteral("ruleSubtitleTmplEdit"));
  m_subtitleTmplEdit->setPlaceholderText("e.g. Watched S{watched} • S{latest} Aired");
  connect(m_subtitleTmplEdit, &QLineEdit::textChanged, this,
          &RuleBuilderWidget::validateAndApplyCurrent);
  connect(m_subtitleTmplEdit, &QLineEdit::editingFinished, this,
          [this]() { commitEditorChange(QStringLiteral("Change subtitle template")); });
  subRow->addWidget(m_subtitleTmplEdit, 1);
  editLayout->addLayout(subRow);

  // Same registry validateRule() checks, so the hint cannot advertise a token
  // the engine does not expand.
  const QString placeholderHint =
      QStringLiteral("Placeholders: %1")
          .arg(RuleSchema::placeholderTokens().join(QStringLiteral(", ")));
  m_badgeTextEdit->setToolTip(placeholderHint + QStringLiteral(" (Ctrl+Space to complete)"));
  m_subtitleTmplEdit->setToolTip(placeholderHint + QStringLiteral(" (Ctrl+Space to complete)"));

  QList<CommonUi::TemplateCompleter::Variable> tmplVars;
  tmplVars.reserve(RuleSchema::placeholders().size());
  for (const auto &spec : RuleSchema::placeholders()) {
    tmplVars.append(CommonUi::TemplateCompleter::Variable(spec.token, spec.description));
  }

  m_badgeCompleter = new CommonUi::TemplateCompleter(tmplVars, this);
  m_badgeCompleter->attachTo(m_badgeTextEdit);

  m_subtitleCompleter = new CommonUi::TemplateCompleter(tmplVars, this);
  m_subtitleCompleter->attachTo(m_subtitleTmplEdit);

  m_statusErrorLabel = new QLabel(m_editorContainer);
  CommonUi::setStyleVariant(m_statusErrorLabel, CommonUi::StyleVariant::Error);
  editLayout->addWidget(m_statusErrorLabel);

  m_previewHeadingLabel = new QLabel("Sample Preview:", m_editorContainer);
  CommonUi::setStyleVariant(m_previewHeadingLabel, CommonUi::StyleVariant::Section);
  editLayout->addWidget(m_previewHeadingLabel);

  m_previewModel = new RulePreviewModel(this);
  m_previewView = new QListView(m_editorContainer);
  m_previewView->setObjectName(QStringLiteral("ruleBuilderPreviewCard"));
  m_previewView->setModel(m_previewModel);
  m_previewView->setItemDelegate(new WatchlistDelegate(nullptr, m_previewView));
  m_previewView->setFrameShape(QFrame::NoFrame);
  m_previewView->setSelectionMode(QAbstractItemView::NoSelection);
  m_previewView->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_previewView->setDragEnabled(false);
  m_previewView->setAcceptDrops(false);
  m_previewView->setUniformItemSizes(true);
  m_previewView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_previewView->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_previewView->setFixedHeight(52);
  CommonUi::makeFlat(m_previewView);

  auto *previewFrame = new QFrame(m_editorContainer);
  previewFrame->setObjectName(QStringLiteral("ruleBuilderPreviewFrame"));
  CommonUi::setStyleVariant(previewFrame, CommonUi::StyleVariant::Panel);
  auto *previewLayout = new QVBoxLayout(previewFrame);
  previewLayout->setContentsMargins(8, 6, 8, 6);
  previewLayout->addWidget(m_previewView);
  editLayout->addWidget(previewFrame);

  splitter->addWidget(m_editorContainer);
  splitter->setSizes({382, 794});
  rootLayout->addWidget(splitter);
}

void RuleBuilderWidget::syncUndoButtons() {
  QAction *undo = m_undoController.undoAction();
  QAction *redo = m_undoController.redoAction();
  if (m_undoBtn) {
    m_undoBtn->setEnabled(undo->isEnabled());
    m_undoBtn->setToolTip(undo->isEnabled() ? undo->text()
                                            : QStringLiteral("Undo last change (Ctrl+Z)"));
  }
  if (m_redoBtn) {
    m_redoBtn->setEnabled(redo->isEnabled());
    m_redoBtn->setToolTip(redo->isEnabled()
                              ? redo->text()
                              : QStringLiteral("Redo undone change (Ctrl+Y / Ctrl+Shift+Z)"));
  }
}

void RuleBuilderWidget::applySnapshot(const Snapshot &snapshot) {
  m_rules = snapshot.rules;
  populateRulesList(snapshot.currentRuleIndex);
}

void RuleBuilderWidget::pushSnapshot(Snapshot before, Snapshot after, const QString &text) {
  // A transition that changes nothing must not create an undo step.
  if (before == after) {
    return;
  }
  // The pushed state is what the next editor change is measured against.
  m_lastSnapshot = after;
  const QPointer<RuleBuilderWidget> guard(this);
  m_undoStack.push(new CommonUi::SnapshotUndoCommand<Snapshot>(
      std::move(before), std::move(after),
      [guard](const Snapshot &snapshot) {
        if (guard) {
          guard->applySnapshot(snapshot);
        }
      },
      text, {}, /*applyOnFirstRedo=*/true));
}

void RuleBuilderWidget::commitEditorChange(const QString &text) {
  pushSnapshot(m_lastSnapshot, currentSnapshot(), text);
}

void RuleBuilderWidget::undo() {
  m_undoStack.undo();
}

void RuleBuilderWidget::redo() {
  m_undoStack.redo();
}

void RuleBuilderWidget::populateRulesList(int selectIndex) {
  m_rulesList->blockSignals(true);
  m_rulesList->clear();
  for (int i = 0; i < m_rules.size(); ++i) {
    const auto &r = m_rules[i];
    auto *item = new QListWidgetItem(
        QString("%1. %2 (Pri %3)").arg(i + 1).arg(r.name).arg(r.priority), m_rulesList);
    item->setData(Qt::UserRole, r.id);
  }
  m_rulesList->blockSignals(false);

  if (m_rulesList->count() > 0) {
    const int idx = qBound(0, selectIndex, m_rulesList->count() - 1);
    m_rulesList->setCurrentRow(idx);
    loadRuleToEditor(idx);
  } else {
    m_editorContainer->setEnabled(false);
  }
}

void RuleBuilderWidget::onRuleSelectionChanged() {
  const int row = m_rulesList->currentRow();
  if (row >= 0 && row < m_rules.size()) {
    loadRuleToEditor(row);
  }
}
