#include "common-qt/compact_line_edit.h"

#include "common-qt/theme.h"

#include <QAction>
#include <QChildEvent>
#include <QEvent>
#include <QMouseEvent>
#include <QStyle>
#include <QTimer>
#include <QToolButton>

namespace CommonUi {

namespace {

bool isLineEditClearButton(const QToolButton *button) {
  const auto isClearAction = [](const QAction *action) {
    return action && action->objectName() == QLatin1String("_q_qlineeditclearaction");
  };
  if (isClearAction(button->defaultAction())) {
    return true;
  }
  for (const QAction *action : button->actions()) {
    if (isClearAction(action)) {
      return true;
    }
  }
  return false;
}

void keepClearButtonCursor(QToolButton *button) {
  if (button->cursor().shape() != Qt::PointingHandCursor) {
    button->setCursor(Qt::PointingHandCursor);
  }
}

void installButtonCursor(QToolButton *button, QObject *filter);
void installClearButtonCursor(QLineEdit *edit, QObject *filter);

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
    if (auto *button = qobject_cast<QToolButton *>(watched)) {
      if (isLineEditClearButton(button)) {
        switch (event->type()) {
        case QEvent::ActionAdded:
        case QEvent::ActionChanged:
        case QEvent::CursorChange:
        case QEvent::EnabledChange:
        case QEvent::Enter:
        case QEvent::HoverEnter:
        case QEvent::MouseMove:
        case QEvent::Polish:
        case QEvent::Show:
        case QEvent::StyleChange:
          keepClearButtonCursor(button);
          break;
        default:
          break;
        }
      }
      return QObject::eventFilter(watched, event);
    }
    auto *edit = qobject_cast<QLineEdit *>(watched);
    if (!edit) {
      return QObject::eventFilter(watched, event);
    }
    if (event->type() == QEvent::ChildAdded) {
      auto *added = static_cast<QChildEvent *>(event)->child();
      if (auto *button = qobject_cast<QToolButton *>(added)) {
        installButtonCursor(button, this);
      } else {
        // The tool button is still under construction when ChildAdded fires,
        // so it only reports its QWidget base class; rescan after construction.
        QTimer::singleShot(0, edit, [edit, filter = this] {
          installClearButtonCursor(edit, filter);
        });
      }
    } else if (event->type() == QEvent::Show || event->type() == QEvent::Polish
               || event->type() == QEvent::LayoutRequest) {
      installClearButtonCursor(edit, this);
    } else if (event->type() == QEvent::MouseMove) {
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

void installButtonCursor(QToolButton *button, QObject *filter) {
  if (!button->property(CommonUi::StyleProperties::ActionCursor).toBool()) {
    button->setProperty(CommonUi::StyleProperties::ActionCursor, true);
    // The clear button is constructed before its private action is attached,
    // so watch its events and let ActionAdded/CursorChange/hover identify and
    // maintain the clear button's cursor.
    button->installEventFilter(filter);
  }
  if (isLineEditClearButton(button)) {
    keepClearButtonCursor(button);
  }
}

void installClearButtonCursor(QLineEdit *edit, QObject *filter) {
  for (QToolButton *button : edit->findChildren<QToolButton *>(Qt::FindDirectChildrenOnly)) {
    installButtonCursor(button, filter);
  }
}

} // namespace

void installLineEditActionCursor(QLineEdit *edit) {
  if (!edit || edit->property(CommonUi::StyleProperties::ActionCursor).toBool()) {
    return;
  }
  edit->setProperty(CommonUi::StyleProperties::ActionCursor, true);
  // Without tracking the field only sees moves while a button is held down.
  edit->setMouseTracking(true);
  auto *filter = new ActionCursorFilter(edit);
  edit->installEventFilter(filter);
  installClearButtonCursor(edit, filter);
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
