#include <common-qt/undo_controller.h>

#include <common-qt/widgets.h>
#include <QSignalSpy>
#include <QtTest>

namespace {

/// Applies `value` to a counter so undo/redo order can be observed.
class SetValueCommand : public QUndoCommand {
public:
  SetValueCommand(int *target, int before, int after, const QString &text)
      : m_target(target), m_before(before), m_after(after) {
    setText(text);
  }

  void undo() override { *m_target = m_before; }
  void redo() override { *m_target = m_after; }

private:
  int *m_target;
  int m_before;
  int m_after;
};

} // namespace

class UndoControllerTest : public QObject {
  Q_OBJECT

private slots:
  void firstRegisteredStackBecomesActive();
  void switchingStacksRetargetsTheActions();
  void undoActionAppliesTheActiveStack();
  void actionTextFollowsTheNextCommand();
  void removingAStackDropsItsCommands();
  void destroyedStackIsRemovedSafely();
  void nativeEditorsOwnTheShortcut_data();
  void nativeEditorsOwnTheShortcut();
  void redoAcceptsBothConventionalSequences();
};

void UndoControllerTest::firstRegisteredStackBecomesActive() {
  CommonUi::UndoController controller;
  QUndoStack rules;
  QUndoStack notes;

  controller.registerStack(QStringLiteral("rules"), &rules);
  QCOMPARE(controller.activeStack(), &rules);

  controller.registerStack(QStringLiteral("notes"), &notes);
  QCOMPARE(controller.activeStack(), &rules);
  QCOMPARE(controller.contextIds(),
           QStringList({QStringLiteral("rules"), QStringLiteral("notes")}));
}

void UndoControllerTest::switchingStacksRetargetsTheActions() {
  CommonUi::UndoController controller;
  QUndoStack rules;
  QUndoStack notes;
  controller.registerStack(QStringLiteral("rules"), &rules);
  controller.registerStack(QStringLiteral("notes"), &notes);

  int value = 0;
  rules.push(new SetValueCommand(&value, 0, 1, QStringLiteral("Add rule")));
  QVERIFY(controller.undoAction()->isEnabled());
  QVERIFY(controller.redoAction()->isEnabled() == false);

  notes.push(new SetValueCommand(&value, 0, 2, QStringLiteral("Add note")));
  QSignalSpy spy(&controller, &CommonUi::UndoController::activeStackChanged);
  controller.setActiveStack(QStringLiteral("notes"));

  QCOMPARE(controller.activeStack(), &notes);
  QCOMPARE(spy.count(), 1);
  QVERIFY(controller.undoAction()->text().contains(QStringLiteral("Add note")));
}

void UndoControllerTest::undoActionAppliesTheActiveStack() {
  CommonUi::UndoController controller;
  QUndoStack stack;
  controller.registerStack(QStringLiteral("rules"), &stack);

  int value = 0;
  stack.push(new SetValueCommand(&value, 0, 7, QStringLiteral("Add rule")));
  QCOMPARE(value, 7);

  controller.undoAction()->trigger();
  QCOMPARE(value, 0);
  QVERIFY(controller.redoAction()->isEnabled());

  controller.redoAction()->trigger();
  QCOMPARE(value, 7);
}

void UndoControllerTest::actionTextFollowsTheNextCommand() {
  CommonUi::UndoController controller;
  QUndoStack stack;
  controller.registerStack(QStringLiteral("rules"), &stack);

  int value = 0;
  stack.push(new SetValueCommand(&value, 0, 1, QStringLiteral("Rename rule")));

  QVERIFY(controller.undoAction()->text().contains(QStringLiteral("Rename rule")));
  QVERIFY(controller.redoAction()->text().contains(QStringLiteral("Redo")));
}

void UndoControllerTest::removingAStackDropsItsCommands() {
  CommonUi::UndoController controller;
  QUndoStack rules;
  QUndoStack notes;
  controller.registerStack(QStringLiteral("rules"), &rules);
  controller.registerStack(QStringLiteral("notes"), &notes);

  int value = 0;
  rules.push(new SetValueCommand(&value, 0, 1, QStringLiteral("Add rule")));
  controller.setActiveStack(QStringLiteral("rules"));

  controller.removeStack(&rules);

  QCOMPARE(controller.contextIds(), QStringList({QStringLiteral("notes")}));
  QCOMPARE(controller.activeStack(), &notes);
  QVERIFY(controller.stack(QStringLiteral("rules")) == nullptr);
}

void UndoControllerTest::destroyedStackIsRemovedSafely() {
  CommonUi::UndoController controller;
  QUndoStack survivor;
  controller.registerStack(QStringLiteral("survivor"), &survivor);

  auto *doomed = new QUndoStack;
  controller.registerStack(QStringLiteral("doomed"), doomed);
  controller.setActiveStack(QStringLiteral("doomed"));

  delete doomed;

  QCOMPARE(controller.contextIds(), QStringList({QStringLiteral("survivor")}));
  QCOMPARE(controller.activeStack(), &survivor);
}

void UndoControllerTest::nativeEditorsOwnTheShortcut_data() {
  QTest::addColumn<bool>("nativeEditor");
  QTest::addColumn<QString>("kind");

  QTest::newRow("line edit") << true << "line";
  QTest::newRow("plain text edit") << true << "plain";
  QTest::newRow("rich text edit") << true << "rich";
  QTest::newRow("list view") << false << "list";
}

void UndoControllerTest::nativeEditorsOwnTheShortcut() {
  QFETCH(bool, nativeEditor);
  QFETCH(QString, kind);

  QWidget window;
  QWidget *editor = nullptr;
  if (kind == QLatin1String("line")) {
    editor = new QLineEdit(&window);
  } else if (kind == QLatin1String("plain")) {
    editor = new QPlainTextEdit(&window);
  } else if (kind == QLatin1String("rich")) {
    editor = new QTextEdit(&window);
  } else {
    editor = new QListWidget(&window);
  }

  CommonUi::UndoController controller;
  QUndoStack stack;
  controller.registerStack(QStringLiteral("rules"), &stack);

  // The contract is "the focused widget", so feed focus, don't grab it.
  controller.setFocusWidget(editor);

  if (nativeEditor) {
    QVERIFY(CommonUi::UndoController::ownsNativeUndoHistory(editor));
    QVERIFY(controller.undoAction()->shortcut().isEmpty());
    QVERIFY(controller.redoAction()->shortcut().isEmpty());
    // The menu entry still works; only the keyboard binding steps aside.
    QVERIFY(controller.undoAction()->text().contains(QStringLiteral("Undo")));
  } else {
    QVERIFY(!CommonUi::UndoController::ownsNativeUndoHistory(editor));
    QCOMPARE(controller.undoAction()->shortcut(), QKeySequence(QKeySequence::Undo));
    QVERIFY(!controller.redoAction()->shortcut().isEmpty());
  }

  controller.setFocusWidget(nullptr);
  QCOMPARE(controller.undoAction()->shortcut(), QKeySequence(QKeySequence::Undo));
}

void UndoControllerTest::redoAcceptsBothConventionalSequences() {
  CommonUi::UndoController controller;
  QUndoStack stack;
  controller.registerStack(QStringLiteral("rules"), &stack);

  const QList<QKeySequence> redo = controller.redoAction()->shortcuts();
  QVERIFY(redo.contains(QKeySequence(QKeySequence::Redo)));
  QVERIFY(redo.contains(QKeySequence(QStringLiteral("Ctrl+Shift+Z"))));
}

QTEST_MAIN(UndoControllerTest)
#include "undo_controller_test.moc"
