#include "commitfilesdialog.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QShortcut>
#include <QVBoxLayout>

CommitFilesDialog::CommitFilesDialog(const QStringList &paths, QWidget *parent)
  : QDialog(parent) {
  setObjectName(QStringLiteral("commitFilesDialog"));
  setWindowTitle(QStringLiteral("Files in this commit"));
  resize(560, 420);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(8);

  m_list = new QListWidget(this);
  m_list->setObjectName(QStringLiteral("commitFilesDialogList"));
  m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_list->setUniformItemSizes(true);
  m_list->addItems(paths);
  if (!paths.isEmpty()) {
    m_list->setCurrentRow(0);
  }
  layout->addWidget(m_list, 1);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);

  auto *copy = new QShortcut(QKeySequence::Copy, this);
  copy->setContext(Qt::WidgetWithChildrenShortcut);
  connect(copy, &QShortcut::activated, this, [this]() {
    const QString text = selectedPathsText();
    if (!text.isEmpty()) {
      QApplication::clipboard()->setText(text);
    }
  });
}

QString CommitFilesDialog::selectedPathsText() const {
  QStringList selected;
  // Row order, not selection order: a copied list reads the way the dialog
  // shows it, however the rows were picked.
  for (int row = 0; row < m_list->count(); ++row) {
    const QListWidgetItem *item = m_list->item(row);
    if (item->isSelected()) {
      selected.append(item->text());
    }
  }
  return selected.join(QLatin1Char('\n'));
}
