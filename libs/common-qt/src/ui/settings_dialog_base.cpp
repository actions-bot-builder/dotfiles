#include <common-qt/settings_dialog_base.h>

#include <common-qt/form_field.h>
#include <common-qt/path_input_row.h>
#include <common-qt/splitter.h>
#include <common-qt/tab_widget.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>

namespace CommonUi {

SettingsDialogBase::SettingsDialogBase(const QString &title, QWidget *parent)
    : QDialog(parent) {
  setWindowTitle(title);
  m_rootLayout = new QVBoxLayout(this);
  m_rootLayout->setContentsMargins(14, 14, 14, 14);
  m_rootLayout->setSpacing(10);

  m_tabs = new TabWidget(this);
  m_rootLayout->addWidget(m_tabs, 1);

  m_footerLayout = new QHBoxLayout();
  m_footerLayout->addStretch(1);

  m_cancelButton = new QPushButton(QStringLiteral("Cancel"), this);
  m_cancelButton->setCursor(Qt::PointingHandCursor);
  connect(m_cancelButton, &QPushButton::clicked, this,
          [this]() { QDialog::reject(); });
  m_footerLayout->addWidget(m_cancelButton);

  m_saveButton = new QPushButton(QStringLiteral("Save"), this);
  m_saveButton->setCursor(Qt::PointingHandCursor);
  setStyleVariant(m_saveButton, StyleVariant::Success);
  connect(m_saveButton, &QPushButton::clicked, this, [this]() {
    saveNow();
    if (!m_saved) {
      return;
    }
    finishAccept();
  });
  m_footerLayout->addWidget(m_saveButton);

  m_rootLayout->addLayout(m_footerLayout);
}

QVBoxLayout *SettingsDialogBase::addTab(const QString &name, const QIcon &icon) {
  auto *page = new QWidget(this);
  auto *layout = new QVBoxLayout(page);
  layout->setContentsMargins(10, 10, 10, 10);
  layout->setSpacing(8);
  m_tabs->addTab(page, icon, name);
  return layout;
}

QLabel *SettingsDialogBase::addSectionHeader(QVBoxLayout *tab, const QString &text) {
  auto *label = new QLabel(text, this);
  setStyleVariant(label, StyleVariant::Section);
  tab->addWidget(label);
  return label;
}

QLabel *SettingsDialogBase::addHintLabel(QVBoxLayout *tab, const QString &text) {
  auto *label = new QLabel(text, this);
  label->setWordWrap(true);
  setStyleVariant(label, StyleVariant::Hint);
  tab->addWidget(label);
  return label;
}

FormField *SettingsDialogBase::addField(QVBoxLayout *tab, const QString &label,
                                        QWidget *content, const QString &hint) {
  auto *field = new FormField(label, content, this);
  field->setHintText(hint);
  tab->addWidget(field);
  return field;
}

QCheckBox *SettingsDialogBase::addCheckBox(QVBoxLayout *tab, const QString &text, bool checked,
                                           const QString &hint) {
  if (hint.isEmpty()) {
    auto *checkBox = new QCheckBox(text, this);
    checkBox->setChecked(checked);
    tab->addWidget(checkBox);
    return checkBox;
  }

  auto *group = new QWidget(this);
  auto *groupLayout = new QVBoxLayout(group);
  groupLayout->setContentsMargins(0, 0, 0, 0);
  groupLayout->setSpacing(qMax(0, tab->spacing() - 5));

  auto *checkBox = new QCheckBox(text, group);
  checkBox->setChecked(checked);
  groupLayout->addWidget(checkBox);
  addHintLabel(groupLayout, hint);
  tab->addWidget(group);
  return checkBox;
}

QLineEdit *SettingsDialogBase::addLineEdit(QVBoxLayout *tab, const QString &label,
                                           const QString &value, const QString &placeholder,
                                           const QString &hint) {
  auto *edit = new QLineEdit(value, this);
  if (!placeholder.isEmpty()) {
    edit->setPlaceholderText(placeholder);
  }
  addField(tab, label, edit, hint);
  return edit;
}

QComboBox *SettingsDialogBase::addComboBox(QVBoxLayout *tab, const QString &label,
                                           const QStringList &options, int currentIndex,
                                           const QString &hint) {
  auto *comboBox = new QComboBox(this);
  comboBox->addItems(options);
  if (currentIndex >= 0 && currentIndex < comboBox->count()) {
    comboBox->setCurrentIndex(currentIndex);
  }
  addField(tab, label, comboBox, hint);
  return comboBox;
}

QPlainTextEdit *SettingsDialogBase::addTextEdit(QVBoxLayout *tab, const QString &label,
                                                const QString &text, int minimumHeight,
                                                const QString &hint) {
  auto *edit = new QPlainTextEdit(text, this);
  edit->setMinimumHeight(qMax(0, minimumHeight));
  addField(tab, label, edit, hint);
  return edit;
}

PathInputRow *SettingsDialogBase::addPathRow(QVBoxLayout *tab, const QString &label,
                                             const QString &browseDialogTitle,
                                             const QString &fileFilter, const QString &hint) {
  auto *row = browseDialogTitle.isEmpty() ? new PathInputRow(this)
                                          : new PathInputRow(browseDialogTitle, this);
  if (!fileFilter.isEmpty()) {
    row->setFileFilter(fileFilter);
  }
  addField(tab, label, row, hint);
  return row;
}

GripSplitter *SettingsDialogBase::addFieldSplitter(QVBoxLayout *tab, int stretch) {
  auto *splitter = new GripSplitter(Qt::Vertical, this);
  splitter->setChildrenCollapsible(false);
  tab->addWidget(splitter, stretch);
  return splitter;
}

void SettingsDialogBase::setFooterLabels(const QString &saveLabel,
                                         const QString &cancelLabel) {
  m_saveButton->setText(saveLabel);
  m_cancelButton->setText(cancelLabel);
  m_cancelButton->setVisible(!cancelLabel.isEmpty());
}

void SettingsDialogBase::addFooterWidget(QWidget *widget) {
  m_footerLayout->insertWidget(m_footerLayout->count() - 1, widget);
}

void SettingsDialogBase::addSaveHandler(std::function<void()> handler) {
  if (handler) {
    m_saveHandlers.push_back(std::move(handler));
  }
}

void SettingsDialogBase::setSaveGuard(SaveGuard guard) { m_saveGuard = std::move(guard); }

void SettingsDialogBase::markSaveFailed() { m_saveFailed = true; }

bool SettingsDialogBase::saveNow() {
  if (m_saved) {
    return true;
  }
  if (m_saveGuard && !m_saveGuard()) {
    return false;
  }
  m_saved = true;
  m_saveFailed = false;
  for (const auto &handler : m_saveHandlers) {
    handler();
  }
  if (m_saveFailed) {
    // Nothing was fully committed: let the user retry instead of closing with
    // edits that never reached disk.
    m_saved = false;
    return false;
  }
  emit settingsSaved();
  return true;
}

void SettingsDialogBase::finishAccept() {
  QDialog::accept();
}

void SettingsDialogBase::reject() {
  if (!m_saveOnReject) {
    QDialog::reject();
    return;
  }
  if (!saveNow()) {
    return;
  }
  // Auto-saving dialogs close on Escape without losing edits.
  QDialog::accept();
}

void SettingsDialogBase::closeEvent(QCloseEvent *event) {
  if (m_saveOnClose && !saveNow()) {
    event->ignore();
    return;
  }
  QDialog::closeEvent(event);
}

}
