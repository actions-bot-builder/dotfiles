#pragma once

// Shared layout and actions for CommonUI message and confirmation dialogs.

#include <common-qt/dialog_helpers.h>
#include <common-qt/theme.h>

#include <QDialog>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QSize>
#include <QStyle>
#include <QString>
#include <QVBoxLayout>

#include <optional>

namespace CommonUi::DialogPrivate {

inline QVBoxLayout *initMessageDialog(QDialog *dialog, const QString &title,
                                     QStyle::StandardPixmap iconType,
                                     const QString &text,
                                     const QString &informativeText = QString()) {
  auto *layout = CommonUi::initDialog(dialog, title, 0, 0);
  auto *content = new QHBoxLayout;
  content->setSpacing(12);

  auto *icon = new QLabel(dialog);
  icon->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
  const QIcon messageIcon = dialog->style()->standardIcon(iconType, nullptr, dialog);
  if (!messageIcon.isNull()) {
    icon->setPixmap(messageIcon.pixmap(QSize(32, 32)));
  }
  icon->setFixedSize(32, 32);
  content->addWidget(icon, 0, Qt::AlignTop);

  auto *textColumn = new QVBoxLayout;
  textColumn->setSpacing(6);

  auto *message = new QLabel(text, dialog);
  message->setObjectName(QStringLiteral("messageDialogText"));
  setTextStyle(message, TextStyles::Body);
  message->setTextFormat(Qt::PlainText);
  message->setWordWrap(true);
  message->setTextInteractionFlags(Qt::TextSelectableByMouse);
  message->setMinimumWidth(280);
  message->setMaximumWidth(540);
  textColumn->addWidget(message);

  if (!informativeText.isEmpty()) {
    auto *information = new QLabel(informativeText, dialog);
    information->setTextFormat(Qt::PlainText);
    information->setWordWrap(true);
    information->setTextInteractionFlags(Qt::TextSelectableByMouse);
    information->setMaximumWidth(540);
    setStyleVariant(information, StyleVariant::Hint);
    textColumn->addWidget(information);
  }

  content->addLayout(textColumn, 1);
  layout->addLayout(content);
  // Keep the content from being clipped while allowing the user to resize a
  // long message. SetFixedSize pins the dialog to its initial sizeHint; with a
  // wrapped label that can leave later lines outside the visible client area.
  layout->setSizeConstraint(QLayout::SetMinimumSize);
  return layout;
}

inline QPushButton *addActionButton(QDialog *dialog, QHBoxLayout *row,
                                    const QString &label, const QString &objectName,
                                    std::optional<StyleVariant> variant = std::nullopt,
                                    bool isDefault = false) {
  auto *button = new QPushButton(label, dialog);
  button->setObjectName(objectName);
  button->setCursor(Qt::PointingHandCursor);
  button->setDefault(isDefault);
  if (variant) {
    setStyleVariant(button, *variant);
  }
  row->addWidget(button);
  return button;
}

inline QHBoxLayout *addActionRow(QVBoxLayout *layout) {
  auto *row = new QHBoxLayout;
  row->addStretch(1);
  layout->addSpacing(2);
  layout->addLayout(row);
  return row;
}

} // namespace CommonUi::DialogPrivate
