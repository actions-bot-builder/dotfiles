#pragma once

#include <QAction>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

class QUndoGroup;
class QUndoStack;
class QWidget;

namespace CommonUi {

/// Coordinates the application-data undo stacks of one window.
class UndoController : public QObject {
  Q_OBJECT

public:
  explicit UndoController(QObject *parent = nullptr);
  ~UndoController() override;

  /// Registers `stack` under a stable context id ("rules", "notes").
  /// Re-registering replaces the previous stack; the first becomes active.
  void registerStack(const QString &contextId, QUndoStack *stack);
  void removeStack(QUndoStack *stack);

  QStringList contextIds() const;
  QUndoStack *stack(const QString &contextId) const;

  QUndoStack *activeStack() const;
  void setActiveStack(QUndoStack *stack);
  void setActiveStack(const QString &contextId);

  /// Controller-owned actions; text/state follow the active stack.
  QAction *undoAction() const;
  QAction *redoAction() const;

  /// True for widgets with native undo/redo (QLineEdit, QTextEdit, QPlainTextEdit).
  static bool ownsNativeUndoHistory(const QWidget *widget);

  /// Focus widget for shortcut suppression; wired to QApplication::focusChanged.
  void setFocusWidget(QWidget *focusWidget);

signals:
  void activeStackChanged(QUndoStack *stack);

private:
  void activateFirstAvailable();
  void applyShortcuts(bool nativeEditorHasFocus);

  QUndoGroup *m_group;
  QAction *m_undoAction;
  QAction *m_redoAction;
  QHash<QString, QPointer<QUndoStack>> m_stacks;
  QStringList m_order;
  QPointer<QWidget> m_focusWidget;
};

}