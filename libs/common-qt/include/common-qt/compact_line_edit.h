#pragma once

#include <QLineEdit>

namespace CommonUi {

/// Gives `edit` a pointing hand while the pointer is over one of its trailing
/// actions, and the text I-beam everywhere else.
///
/// `QLineEdit::addAction()` creates an action, not a widget, so nothing gives
/// the icon inside the field a cursor of its own. Call this on a plain
/// QLineEdit that gains actions; CompactLineEdit() already does.
void installLineEditActionCursor(QLineEdit *edit);

/// A QLineEdit in the dense variant: it keeps the standard editor height so it
/// lines up with the combo boxes and fields beside it, while its side padding
/// and trailing icons stay tight. Actions added to it (a bin, a clear button)
/// show the pointing hand automatically.
class CompactLineEdit : public QLineEdit {
  Q_OBJECT
public:
  explicit CompactLineEdit(QWidget *parent = nullptr);
  explicit CompactLineEdit(const QString &text, QWidget *parent = nullptr);
};

}
