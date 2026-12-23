/// Shared message, confirmation, and button-row helpers for Qt dialogs.
#pragma once

#include <common-qt/style_contract.h>

#include <QString>

#include <optional>

class QDialog;
class QPushButton;
class QVBoxLayout;
class QWidget;

namespace CommonUi {

enum class MessageSeverity { Information, Warning, Error };

/// Themed modal message dialog. Text is plain, not HTML: paths and error strings
/// stay readable and cannot be reinterpreted as markup.
void showMessage(QWidget *parent, const QString &title, const QString &text,
                 MessageSeverity severity = MessageSeverity::Information);

inline void showInformation(QWidget *parent, const QString &title, const QString &text) {
  showMessage(parent, title, text, MessageSeverity::Information);
}
inline void showWarning(QWidget *parent, const QString &title, const QString &text) {
  showMessage(parent, title, text, MessageSeverity::Warning);
}
inline void showError(QWidget *parent, const QString &title, const QString &text) {
  showMessage(parent, title, text, MessageSeverity::Error);
}

/// Yes/No confirmation; `destructive` defaults the answer to No.
bool askConfirmation(QWidget *parent, const QString &title, const QString &text,
                     const QString &confirmLabel = QStringLiteral("Yes"),
                     bool destructive = false);

/// Sets the title, shared stylesheet, margins and spacing, and returns the
/// dialog's root layout. Pass a non-positive width or height to keep the
/// dialog's own size.
QVBoxLayout *initDialog(QDialog *dialog, const QString &title, int width = 600,
                        int height = 450);

/// Appends a right-aligned primary button (and an optional Cancel beside it)
/// and returns the primary button. Cancel calls QDialog::reject().
QPushButton *addDialogButtons(QVBoxLayout *layout, QWidget *parent,
                              const QString &primaryText = QStringLiteral("OK"),
                              std::optional<StyleVariant> primaryVariant = StyleVariant::Success,
                              bool addCancel = true);

}
