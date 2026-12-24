#include "rules/rulebuilderwidget.h"
#include "app/styles.h"
#include "watchlist/view/watchlistdelegate.h"
#include "watchlist/model/watchlistmodel.h"
#include <common-qt/ui.h>

#include <common-qt/widgets.h>
#include <QAbstractListModel>


#include "rules/rulebuilderwidgetinternal.h"

using namespace rulebuilder_detail;

RuleBuilderDialog::RuleBuilderDialog(QWidget *parent) : QDialog(parent) {
  setWindowTitle("Configure Watchlist Ordering Rules");
  resize(1056, 560);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(8);

  m_builder = new RuleBuilderWidget(this);
  connect(m_builder, &RuleBuilderWidget::validityChanged, this, [this](bool valid) {
    if (m_saveBtn)
      m_saveBtn->setEnabled(valid);
  });
  layout->addWidget(m_builder, 1);

  auto *btnRow = new QHBoxLayout();
  btnRow->addStretch(1);

  auto *cancelBtn = new QPushButton("Cancel", this);
  connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
  btnRow->addWidget(cancelBtn);

  m_saveBtn = new QPushButton("Apply && Save", this);
  m_saveBtn->setObjectName(QStringLiteral("ruleBuilderSaveButton"));
  CommonUi::setStyleVariant(m_saveBtn, CommonUi::StyleVariant::Success);
  connect(m_saveBtn, &QPushButton::clicked, this, &RuleBuilderDialog::onSaveAndClose);
  btnRow->addWidget(m_saveBtn);

  layout->addLayout(btnRow);
}

RuleChangesDialog::RuleChangesDialog(const QString &diff, QWidget *parent) : QDialog(parent) {
  setObjectName(QStringLiteral("ruleChangesDialog"));
  setWindowTitle("Review Rule Changes");
  resize(760, 520);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(8);

  auto *heading = new QLabel("These changes will be written to watchlist_rules.json:", this);
  CommonUi::setStyleVariant(heading, CommonUi::StyleVariant::Section);
  layout->addWidget(heading);

  auto *diffView = new QPlainTextEdit(this);
  diffView->setObjectName(QStringLiteral("ruleChangesDiff"));
  diffView->setReadOnly(true);
  diffView->setPlainText(diff);
  CommonUi::applyCodeFont(diffView->document());
  new RuleDiffHighlighter(diffView->document());
  layout->addWidget(diffView, 1);

  auto *btnRow = new QHBoxLayout();
  btnRow->addStretch(1);

  auto *cancelBtn = new QPushButton("Cancel", this);
  connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
  btnRow->addWidget(cancelBtn);

  auto *saveBtn = new QPushButton("Save Changes", this);
  saveBtn->setObjectName(QStringLiteral("ruleChangesSaveButton"));
  CommonUi::setStyleVariant(saveBtn, CommonUi::StyleVariant::Success);
  connect(saveBtn, &QPushButton::clicked, this, &QDialog::accept);
  btnRow->addWidget(saveBtn);

  layout->addLayout(btnRow);
}

void RuleBuilderDialog::onSaveAndClose() {
  if (!m_builder->isValid()) {
    CommonUi::showWarning(this, QStringLiteral("Validation Error"), m_builder->validationError());
    return;
  }

  const QString diff = m_builder->pendingChangesDiff();
  if (diff.isEmpty()) {
    if (m_builder->saveChanges()) {
      accept();
    } else {
      CommonUi::showWarning(this, QStringLiteral("Validation Error"), m_builder->validationError());
    }
    return;
  }

  RuleChangesDialog review(diff, this);
  if (review.exec() != QDialog::Accepted) {
    return;
  }
  if (m_builder->saveChanges()) {
    accept();
  } else {
    CommonUi::showWarning(this, QStringLiteral("Validation Error"), m_builder->validationError());
  }
}
