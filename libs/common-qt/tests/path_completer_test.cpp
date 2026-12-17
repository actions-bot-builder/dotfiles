#include <common-qt/path_completer.h>

#include <common-qt/widgets.h>
#include <QtTest>

namespace {

/// A path field with a next field, so Tab has somewhere to go when there is
/// nothing to complete.
struct PathField {
  QDialog dialog;
  QLineEdit *path = new QLineEdit(&dialog);
  QLineEdit *after = new QLineEdit(&dialog);
  CommonUi::PathCompleter completer;

  PathField() {
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(path);
    layout->addWidget(after);
    completer.attachTo(path);
  }

  void open(const QString &text) {
    path->setText(text);
    dialog.show();
    dialog.activateWindow();
    path->setFocus();
    QApplication::processEvents();
  }
};

} // namespace

class PathCompleterTest : public QObject {
  Q_OBJECT

private slots:
  void candidatesListDirectoriesHiddenEntriesAndFiles();
  void tabCompletesAndStaysInTheField();
  void tabMovesFocusWhenNothingCompletes();
};

void PathCompleterTest::candidatesListDirectoriesHiddenEntriesAndFiles() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  QDir dir(temp.path());
  QVERIFY(dir.mkdir(QStringLiteral("Movies")));
  QVERIFY(dir.mkdir(QStringLiteral(".mymedia")));
  QFile notes(dir.filePath(QStringLiteral("MoNotes.txt")));
  QVERIFY(notes.open(QIODevice::WriteOnly));
  notes.close();

  // Directories sort first and keep the trailing separator so the next level
  // can be completed from it.
  QCOMPARE(CommonUi::pathCompletionCandidates(dir.path() + QStringLiteral("/mo")),
           QStringList({dir.path() + QStringLiteral("/Movies/"),
                        dir.path() + QStringLiteral("/MoNotes.txt")}));
  QCOMPARE(CommonUi::pathCompletionCandidates(dir.path() + QStringLiteral("/.my")),
           QStringList({dir.path() + QStringLiteral("/.mymedia/")}));
  QCOMPARE(CommonUi::pathCompletionCandidates(dir.path() + QStringLiteral("/nope")),
           QStringList());
}

void PathCompleterTest::tabCompletesAndStaysInTheField() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  QVERIFY(QDir(temp.path()).mkdir(QStringLiteral("Videos")));

  PathField field;
  field.open(temp.path() + QStringLiteral("/Vi"));
  QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(field.path));

  QTest::keyClick(field.path, Qt::Key_Tab);

  QCOMPARE(field.path->text(), temp.path() + QStringLiteral("/Videos/"));
  QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(field.path));
}

void PathCompleterTest::tabMovesFocusWhenNothingCompletes() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());

  PathField field;
  const QString typed = temp.path() + QStringLiteral("/no-such-entry");
  field.open(typed);
  QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(field.path));

  QTest::keyClick(field.path, Qt::Key_Tab);

  QCOMPARE(field.path->text(), typed);
  QCOMPARE(QApplication::focusWidget(), static_cast<QWidget *>(field.after));
}

QTEST_MAIN(PathCompleterTest)
#include "path_completer_test.moc"
