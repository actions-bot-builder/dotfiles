#include "common-qt/shortcut_help_dialog.h"

#include "common-qt/dialog_helpers.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>

#include <optional>

namespace CommonUi {

ShortcutHelpDialog::ShortcutHelpDialog(const QVector<Entry> &entries, QWidget *parent,
                                       const QString &title)
    : QDialog(parent) {
  auto *root = initDialog(this, title.isEmpty() ? QStringLiteral("Keyboard Shortcuts") : title,
                          520, 0);

  auto *scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);

  auto *content = new QWidget(scroll);
  auto *grid = new QGridLayout(content);
  grid->setContentsMargins(6, 6, 6, 6);
  grid->setHorizontalSpacing(14);
  grid->setVerticalSpacing(8);
  grid->setColumnStretch(1, 1);

  int row = 0;
  for (const Entry &entry : entries) {
    if (entry.second.trimmed().isEmpty()) {
      continue;
    }
    auto *keyLabel = new QLabel(content);
    keyLabel->setText(entry.first.toString(QKeySequence::NativeText));
    keyLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    // Keys are machine text: monospace and bold, in the body ink at the body
    // size.
    setTextStyle(keyLabel, {ColorRole::PrimaryText, FontScale::Inherit, true, true});
    grid->addWidget(keyLabel, row, 0);

    auto *description = new QLabel(entry.second, content);
    description->setWordWrap(true);
    setStyleVariant(description, StyleVariant::Status);
    grid->addWidget(description, row, 1);

    m_keyLabels.append(keyLabel);
    ++row;
  }
  grid->setRowStretch(row, 1);

  scroll->setWidget(content);
  root->addWidget(scroll, 1);

  auto *close = addDialogButtons(root, this, QStringLiteral("Close"), std::nullopt, false);
  connect(close, &QPushButton::clicked, this, &QDialog::accept);

  m_entryCount = row;
  resize(520, qMin(620, 90 + row * 30));
}

QLabel *ShortcutHelpDialog::keyLabelAt(int index) const {
  return index >= 0 && index < m_keyLabels.size() ? m_keyLabels.at(index) : nullptr;
}

}
