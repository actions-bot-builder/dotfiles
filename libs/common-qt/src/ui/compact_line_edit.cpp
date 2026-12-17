#include "common-qt/compact_line_edit.h"

#include "common-qt/theme.h"

#include <QAction>
#include <QEvent>
#include <QMouseEvent>
#include <QStyle>

namespace CommonUi {

namespace {

/// The strip the field's visible actions occupy at the trailing edge. QLineEdit
/// lays each one out as icon size plus twice the icon margin, vertically
/// centred, which are the same two metrics read here.
QRect trailingActionRect(const QLineEdit *edit) {
  const QStyle *style = edit->style();
  const int icon = style->pixelMetric(QStyle::PM_LineEditIconSize, nullptr, edit);
  const int margin = style->pixelMetric(QStyle::PM_LineEditIconMargin, nullptr, edit);
  const int fieldSize = icon + 2 * margin;

  int actionCount = 0;
  for (const QAction *action : edit->actions()) {
    if (action->isVisible()) {
      ++actionCount;
    }
  }
  if (actionCount == 0) {
    return {};
  }
  return QRect(edit->width() - actionCount * fieldSize,
               (edit->height() - fieldSize) / 2, actionCount * fieldSize, fieldSize);
}

class ActionCursorFilter final : public QObject {
public:
  using QObject::QObject;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    auto *edit = qobject_cast<QLineEdit *>(watched);
    if (!edit) {
      return QObject::eventFilter(watched, event);
    }
    if (event->type() == QEvent::MouseMove) {
      const auto *mouse = static_cast<QMouseEvent *>(event);
      edit->setCursor(trailingActionRect(edit).contains(mouse->position().toPoint())
                          ? Qt::PointingHandCursor
                          : Qt::IBeamCursor);
    } else if (event->type() == QEvent::Leave) {
      edit->setCursor(Qt::IBeamCursor);
    }
    return QObject::eventFilter(watched, event);
  }
};

} // namespace

void installLineEditActionCursor(QLineEdit *edit) {
  if (!edit || edit->property(CommonUi::StyleProperties::ActionCursor).toBool()) {
    return;
  }
  edit->setProperty(CommonUi::StyleProperties::ActionCursor, true);
  // Without tracking the field only sees moves while a button is held down.
  edit->setMouseTracking(true);
  edit->installEventFilter(new ActionCursorFilter(edit));
}

CompactLineEdit::CompactLineEdit(QWidget *parent) : QLineEdit(parent) {
  setStyleVariant(this, StyleVariant::Compact);
  installLineEditActionCursor(this);
}

CompactLineEdit::CompactLineEdit(const QString &text, QWidget *parent) : QLineEdit(text, parent) {
  setStyleVariant(this, StyleVariant::Compact);
  installLineEditActionCursor(this);
}

}
