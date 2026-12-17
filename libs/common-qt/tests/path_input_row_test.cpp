#include <common-qt/path_input_row.h>

#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QtTest>

class PathInputRowTest : public QObject {
  Q_OBJECT

private slots:
  void setPathDoesNotEmit();
  void editsEmitTrimmedPath();
  void browseDialogDefaultsToFolderMode();
};

void PathInputRowTest::setPathDoesNotEmit() {
  CommonUi::PathInputRow row;
  QSignalSpy spy(&row, &CommonUi::PathInputRow::pathChanged);

  row.setPath(QStringLiteral("~/Music"));
  QCOMPARE(row.path(), QStringLiteral("~/Music"));
  QCOMPARE(spy.count(), 0);
}

void PathInputRowTest::editsEmitTrimmedPath() {
  CommonUi::PathInputRow row;
  QSignalSpy spy(&row, &CommonUi::PathInputRow::pathChanged);

  row.lineEdit()->setText(QStringLiteral("  /tmp/media  "));
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.takeFirst().at(0).toString(), QStringLiteral("/tmp/media"));
  QCOMPARE(row.path(), QStringLiteral("/tmp/media"));
}

void PathInputRowTest::browseDialogDefaultsToFolderMode() {
  CommonUi::PathInputRow row;
  QVERIFY(row.fileFilter().isEmpty());
  QVERIFY(row.browseButton());
  QVERIFY(!row.browseButton()->text().isEmpty());
}

QTEST_MAIN(PathInputRowTest)
#include "path_input_row_test.moc"
