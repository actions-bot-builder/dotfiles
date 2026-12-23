// CommonUI prompts for edits that would be lost or replaced by an action.
#include <common-qt/unsaved_changes.h>

#include "dialog_message_p.h"

#include <QDialog>
#include <QHBoxLayout>
#include <QPushButton>
#include <QStyle>

namespace CommonUi {

UnsavedChangesChoice promptUnsavedChanges(QWidget *parent, const QString &description,
                                          const QString &saveLabel) {
  QDialog dialog(parent);
  auto *layout = DialogPrivate::initMessageDialog(
      &dialog, QStringLiteral("Unsaved changes"), QStyle::SP_MessageBoxWarning, description,
      QStringLiteral("Closing without saving discards these changes permanently."));
  auto *row = DialogPrivate::addActionRow(layout);
  auto *save = DialogPrivate::addActionButton(&dialog, row, saveLabel,
                                               QStringLiteral("unsavedSaveButton"),
                                               StyleVariant::Success, true);
  auto *discard = DialogPrivate::addActionButton(
      &dialog, row, QStringLiteral("Discard changes"), QStringLiteral("unsavedDiscardButton"),
      StyleVariant::Danger);
  auto *cancel = DialogPrivate::addActionButton(
      &dialog, row, QStringLiteral("Cancel"), QStringLiteral("unsavedCancelButton"));

  UnsavedChangesChoice choice = UnsavedChangesChoice::Cancel;
  QObject::connect(save, &QPushButton::clicked, &dialog, [&]() {
    choice = UnsavedChangesChoice::Save;
    dialog.accept();
  });
  QObject::connect(discard, &QPushButton::clicked, &dialog, [&]() {
    choice = UnsavedChangesChoice::Discard;
    dialog.accept();
  });
  QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
  dialog.exec();
  return choice;
}

bool confirmDestructiveAction(QWidget *parent, const QString &title, const QString &description,
                              const QString &confirmLabel, const QString &informativeText) {
  QDialog dialog(parent);
  auto *layout = DialogPrivate::initMessageDialog(
      &dialog, title, QStyle::SP_MessageBoxWarning, description, informativeText);
  auto *row = DialogPrivate::addActionRow(layout);
  auto *cancel = DialogPrivate::addActionButton(
      &dialog, row, QStringLiteral("Cancel"), QStringLiteral("confirmActionCancelButton"),
      std::nullopt, true);
  auto *confirm = DialogPrivate::addActionButton(
      &dialog, row, confirmLabel, QStringLiteral("confirmActionButton"), StyleVariant::Danger);
  QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
  QObject::connect(confirm, &QPushButton::clicked, &dialog, &QDialog::accept);
  return dialog.exec() == QDialog::Accepted;
}

}
