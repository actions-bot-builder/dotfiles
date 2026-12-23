#include <common-qt/dialog_helpers.h>

#include "dialog_message_p.h"

#include <QDialog>
#include <QHBoxLayout>
#include <QPushButton>
#include <QStyle>

namespace CommonUi {

void showMessage(QWidget *parent, const QString &title, const QString &text,
                 MessageSeverity severity) {
  QDialog dialog(parent);
  const QStyle::StandardPixmap icon =
      severity == MessageSeverity::Error
          ? QStyle::SP_MessageBoxCritical
          : (severity == MessageSeverity::Warning ? QStyle::SP_MessageBoxWarning
                                                  : QStyle::SP_MessageBoxInformation);
  auto *layout = DialogPrivate::initMessageDialog(&dialog, title, icon, text);
  auto *row = DialogPrivate::addActionRow(layout);
  auto *ok = DialogPrivate::addActionButton(&dialog, row, QStringLiteral("OK"),
                                             QStringLiteral("messageDialogOkButton"),
                                             StyleVariant::Success, true);
  QObject::connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
  dialog.exec();
}

bool askConfirmation(QWidget *parent, const QString &title, const QString &text,
                     const QString &confirmLabel, bool destructive) {
  QDialog dialog(parent);
  auto *layout = DialogPrivate::initMessageDialog(
      &dialog, title,
      destructive ? QStyle::SP_MessageBoxWarning : QStyle::SP_MessageBoxQuestion, text);
  auto *row = DialogPrivate::addActionRow(layout);
  auto *no = DialogPrivate::addActionButton(&dialog, row, QStringLiteral("No"),
                                             QStringLiteral("confirmationNoButton"),
                                             std::nullopt, destructive);
  auto *confirm = DialogPrivate::addActionButton(
      &dialog, row, confirmLabel, QStringLiteral("confirmationConfirmButton"),
      destructive ? std::optional<StyleVariant>(StyleVariant::Danger) : std::nullopt,
      !destructive);
  QObject::connect(no, &QPushButton::clicked, &dialog, &QDialog::reject);
  QObject::connect(confirm, &QPushButton::clicked, &dialog, &QDialog::accept);
  return dialog.exec() == QDialog::Accepted;
}

QVBoxLayout *initDialog(QDialog *dialog, const QString &title, int width, int height) {
  dialog->setWindowTitle(title);
  if (width > 0 && height > 0) {
    dialog->resize(width, height);
  }

  auto *layout = new QVBoxLayout(dialog);
  layout->setContentsMargins(14, 14, 14, 14);
  layout->setSpacing(10);
  return layout;
}

QPushButton *addDialogButtons(QVBoxLayout *layout, QWidget *parent,
                              const QString &primaryText,
                              std::optional<StyleVariant> primaryVariant,
                              bool addCancel) {
  auto *row = new QHBoxLayout();
  row->addStretch(1);

  auto *dialog = qobject_cast<QDialog *>(parent);
  if (addCancel) {
    auto *cancel = new QPushButton(QStringLiteral("Cancel"), parent);
    cancel->setCursor(Qt::PointingHandCursor);
    if (dialog) {
      QObject::connect(cancel, &QPushButton::clicked, dialog, &QDialog::reject);
    }
    row->addWidget(cancel);
  }

  auto *primary = new QPushButton(primaryText, parent);
  primary->setCursor(Qt::PointingHandCursor);
  primary->setDefault(true);
  if (primaryVariant) {
    setStyleVariant(primary, *primaryVariant);
  }
  row->addWidget(primary);

  layout->addLayout(row);
  return primary;
}

}
