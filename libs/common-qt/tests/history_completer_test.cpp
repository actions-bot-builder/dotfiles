#include <common-qt/history_completer.h>

#include <common-qt/widgets.h>
#include <QtTest>

namespace {

/// A history-backed field inside a shown dialog.
struct HistoryField {
  QDialog dialog;
  QLineEdit *edit = new QLineEdit(&dialog);
  CommonUi::HistoryCompleter completer;

  HistoryField() {
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(edit);
    completer.attachTo(edit);
  }

  void open(const QString &text) {
    edit->setText(text);
    dialog.show();
    dialog.activateWindow();
    edit->setFocus();
    QApplication::processEvents();
  }
};

} // namespace

class HistoryCompleterTest : public QObject {
  Q_OBJECT

private slots:
  void setEntriesTrimsAndDedupesPreservingOrder();
  void attachToTakesOverTheField();
  void typingKeepsThePopupClosedUntilAsked();
  void toggleCompletionsOpensAndCloses();
  void typingFiltersBySubstring();
  void acceptingACompletionReplacesTheWholeField();
  void showCompletionsFiltersByTheCurrentText();
  void showCompletionsFallsBackToTheFullHistory();
};

void HistoryCompleterTest::setEntriesTrimsAndDedupesPreservingOrder() {
  CommonUi::HistoryCompleter completer;
  completer.setEntries({QStringLiteral(" gintama "), QStringLiteral("television"),
                        QStringLiteral("gintama"), QStringLiteral("   "),
                        QStringLiteral("bookmarks")});

  QCOMPARE(completer.entries(),
           QStringList({QStringLiteral("gintama"), QStringLiteral("television"),
                        QStringLiteral("bookmarks")}));
}

void HistoryCompleterTest::attachToTakesOverTheField() {
  HistoryField field;
  QCOMPARE(field.completer.widget(), static_cast<QWidget *>(field.edit));
  // Not QLineEdit-owned: Qt would open it on the first typed character.
  QVERIFY(!field.edit->completer());

  field.completer.setEntries({QStringLiteral("gintama")});
  field.open(QStringLiteral("gin"));

  // The pending completion is the stored entry, not the typed fragment.
  field.completer.setCompletionPrefix(field.edit->text());
  QVERIFY(field.completer.setCurrentRow(0));
  QCOMPARE(field.completer.currentCompletion(), QStringLiteral("gintama"));
}

void HistoryCompleterTest::typingKeepsThePopupClosedUntilAsked() {
  HistoryField field;
  field.completer.setEntries(
      {QStringLiteral("content:report"), QStringLiteral("gintama"), QStringLiteral("television")});
  field.open(QString());

  // Suggestions sit behind Ctrl+Space: typing alone must not cover results.
  QTest::keyClicks(field.edit, QStringLiteral("gin"));
  QVERIFY(!field.completer.completionsVisible());

  field.completer.toggleCompletions();
  QVERIFY(field.completer.completionsVisible());
  QCOMPARE(field.completer.completionPrefix(), QStringLiteral("gin"));
  QCOMPARE(field.completer.completionCount(), 1);

  // Once open it follows the typing and closes when nothing matches.
  QTest::keyClicks(field.edit, QStringLiteral("zzz"));
  QVERIFY(!field.completer.completionsVisible());
}

void HistoryCompleterTest::toggleCompletionsOpensAndCloses() {
  HistoryField field;
  field.completer.setEntries({QStringLiteral("gintama"), QStringLiteral("television")});
  field.open(QString());

  QTest::keyClick(field.edit, Qt::Key_Space, Qt::ControlModifier);
  QVERIFY(field.completer.completionsVisible());
  QCOMPARE(field.completer.completionCount(), 2);

  QTest::keyClick(field.edit, Qt::Key_Space, Qt::ControlModifier);
  QVERIFY(!field.completer.completionsVisible());
}

void HistoryCompleterTest::typingFiltersBySubstring() {
  HistoryField field;
  field.completer.setEntries(
      {QStringLiteral("content:report"), QStringLiteral("gintama"), QStringLiteral("television")});
  field.open(QString());

  field.completer.toggleCompletions();
  QTest::keyClicks(field.edit, QStringLiteral("INT"));
  QCOMPARE(field.completer.completionCount(), 1);
  QVERIFY(field.completer.setCurrentRow(0));
  QCOMPARE(field.completer.currentCompletion(), QStringLiteral("gintama"));
}

void HistoryCompleterTest::acceptingACompletionReplacesTheWholeField() {
  HistoryField field;
  field.completer.setEntries({QStringLiteral("gintama"), QStringLiteral("television")});
  field.open(QStringLiteral("gin"));

  field.completer.activated(QStringLiteral("gintama"));
  QCOMPARE(field.edit->text(), QStringLiteral("gintama"));
  QCOMPARE(field.edit->cursorPosition(), 7);
}

void HistoryCompleterTest::showCompletionsFiltersByTheCurrentText() {
  HistoryField field;
  field.completer.setEntries({QStringLiteral("television"), QStringLiteral("gintama")});
  field.open(QStringLiteral("tele"));

  field.completer.showCompletions();

  QCOMPARE(field.completer.completionCount(), 1);
  QCOMPARE(field.completer.completionPrefix(), QStringLiteral("tele"));
  QVERIFY(field.completer.setCurrentRow(0));
  QCOMPARE(field.completer.currentCompletion(), QStringLiteral("television"));
}

void HistoryCompleterTest::showCompletionsFallsBackToTheFullHistory() {
  HistoryField field;
  field.completer.setEntries({QStringLiteral("television"), QStringLiteral("gintama")});
  field.open(QStringLiteral("nothing matches"));

  field.completer.showCompletions();

  QCOMPARE(field.completer.completionPrefix(), QString());
  QCOMPARE(field.completer.completionCount(), 2);
}

QTEST_MAIN(HistoryCompleterTest)
#include "history_completer_test.moc"
