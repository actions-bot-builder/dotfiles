#include <common-qt/undo_controller.h>

#include <common-qt/widgets.h>
#include <QUndoGroup>

namespace CommonUi {

namespace {

QList<QKeySequence> undoSequences() {
  return {QKeySequence(QKeySequence::Undo)};
}

QList<QKeySequence> redoSequences() {
  // QKeySequence::Redo is Ctrl+Y on X11; Ctrl+Shift+Z is what most editors in
  // this environment accept as well, so both are advertised.
  return {QKeySequence(QKeySequence::Redo), QKeySequence(QStringLiteral("Ctrl+Shift+Z"))};
}

}
UndoController::UndoController(QObject *parent)
    : QObject(parent), m_group(new QUndoGroup(this)),
      m_undoAction(m_group->createUndoAction(this, tr("&Undo"))),
      m_redoAction(m_group->createRedoAction(this, tr("&Redo"))) {
  m_undoAction->setShortcutContext(Qt::WindowShortcut);
  m_redoAction->setShortcutContext(Qt::WindowShortcut);

  qRegisterMetaType<QUndoStack *>("QUndoStack*");

  connect(m_group, &QUndoGroup::activeStackChanged, this,
          [this](QUndoStack *stack) { emit activeStackChanged(stack); });

  if (auto *app = qobject_cast<QApplication *>(QCoreApplication::instance())) {
    connect(app, &QApplication::focusChanged, this,
            [this](QWidget *, QWidget *now) { setFocusWidget(now); });
    m_focusWidget = app->focusWidget();
  }
  applyShortcuts(ownsNativeUndoHistory(m_focusWidget));
}

UndoController::~UndoController() = default;

void UndoController::registerStack(const QString &contextId, QUndoStack *stack) {
  if (contextId.isEmpty() || !stack) {
    return;
  }

  if (QUndoStack *previous = m_stacks.value(contextId).data()) {
    removeStack(previous);
  }

  m_stacks.insert(contextId, stack);
  if (!m_order.contains(contextId)) {
    m_order.append(contextId);
  }

  connect(stack, &QObject::destroyed, this, [this, contextId, stack]() {
    m_stacks.remove(contextId);
    m_order.removeAll(contextId);
    m_group->removeStack(stack);
    activateFirstAvailable();
  });

  m_group->addStack(stack);
  if (!m_group->activeStack()) {
    m_group->setActiveStack(stack);
  }
}

void UndoController::removeStack(QUndoStack *stack) {
  if (!stack) {
    return;
  }

  QString contextId;
  for (auto it = m_stacks.constBegin(); it != m_stacks.constEnd(); ++it) {
    if (it.value().data() == stack) {
      contextId = it.key();
      break;
    }
  }
  if (contextId.isEmpty()) {
    return;
  }

  m_stacks.remove(contextId);
  m_order.removeAll(contextId);

  disconnect(stack, &QObject::destroyed, this, nullptr);
  m_group->removeStack(stack);

  activateFirstAvailable();
}

QStringList UndoController::contextIds() const {
  return m_order;
}

QUndoStack *UndoController::stack(const QString &contextId) const {
  return m_stacks.value(contextId).data();
}

QUndoStack *UndoController::activeStack() const {
  return m_group->activeStack();
}

void UndoController::setActiveStack(QUndoStack *stack) {
  if (!stack) {
    m_group->setActiveStack(nullptr);
    return;
  }

  for (auto it = m_stacks.constBegin(); it != m_stacks.constEnd(); ++it) {
    if (it.value().data() == stack) {
      m_group->setActiveStack(stack);
      return;
    }
  }
}

void UndoController::setActiveStack(const QString &contextId) {
  setActiveStack(stack(contextId));
}

QAction *UndoController::undoAction() const {
  return m_undoAction;
}

QAction *UndoController::redoAction() const {
  return m_redoAction;
}

bool UndoController::ownsNativeUndoHistory(const QWidget *widget) {
  if (!widget) {
    return false;
  }
  return qobject_cast<const QLineEdit *>(widget) != nullptr ||
         qobject_cast<const QTextEdit *>(widget) != nullptr ||
         qobject_cast<const QPlainTextEdit *>(widget) != nullptr;
}

void UndoController::setFocusWidget(QWidget *focusWidget) {
  if (m_focusWidget == focusWidget) {
    return;
  }
  m_focusWidget = focusWidget;
  applyShortcuts(ownsNativeUndoHistory(focusWidget));
}

void UndoController::applyShortcuts(bool nativeEditorHasFocus) {
  if (nativeEditorHasFocus) {
    m_undoAction->setShortcut(QKeySequence());
    m_redoAction->setShortcut(QKeySequence());
  } else {
    m_undoAction->setShortcuts(undoSequences());
    m_redoAction->setShortcuts(redoSequences());
  }
}

void UndoController::activateFirstAvailable() {
  if (m_group->activeStack()) {
    return;
  }
  for (const QString &contextId : m_order) {
    if (QUndoStack *candidate = m_stacks.value(contextId).data()) {
      m_group->setActiveStack(candidate);
      return;
    }
  }
}

}