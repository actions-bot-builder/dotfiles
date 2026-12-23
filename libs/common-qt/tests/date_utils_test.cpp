#include <common-qt/date_utils.h>

#include <QDateTime>
#include <QtTest>

class DateUtilsTest : public QObject {
  Q_OBJECT

private slots:
  void day_data();
  void day();
  void instant_data();
  void instant();
  void dayMonthYear_data();
  void dayMonthYear();
  void todayIsTheUtcDay();
};

void DateUtilsTest::day_data() {
  QTest::addColumn<QString>("text");
  QTest::addColumn<QDate>("expected");

  QTest::newRow("date") << QStringLiteral("2024-03-05") << QDate(2024, 3, 5);
  QTest::newRow("timestamp") << QStringLiteral("2024-03-05T23:30:00Z") << QDate(2024, 3, 5);
  QTest::newRow("milliseconds") << QStringLiteral("2024-03-05T00:00:00.250Z") << QDate(2024, 3, 5);
  QTest::newRow("padded") << QStringLiteral("  2024-03-05  ") << QDate(2024, 3, 5);
  QTest::newRow("empty") << QString() << QDate();
  QTest::newRow("blank") << QStringLiteral("   ") << QDate();
  QTest::newRow("tba") << QStringLiteral("TBA") << QDate();
  QTest::newRow("prose") << QStringLiteral("next tuesday") << QDate();
}

void DateUtilsTest::day() {
  QFETCH(QString, text);
  QFETCH(QDate, expected);
  QCOMPARE(CommonUi::Dates::day(text), expected);
}

void DateUtilsTest::instant_data() {
  QTest::addColumn<QString>("text");
  QTest::addColumn<bool>("valid");
  QTest::addColumn<QDate>("date");
  QTest::addColumn<QTime>("time");

  QTest::newRow("seconds")
      << QStringLiteral("2024-03-05T23:30:00Z") << true << QDate(2024, 3, 5) << QTime(23, 30, 0);
  QTest::newRow("milliseconds") << QStringLiteral("2024-03-05T23:30:00.250Z") << true
                                 << QDate(2024, 3, 5) << QTime(23, 30, 0, 250);
  QTest::newRow("empty") << QString() << false << QDate() << QTime();
  QTest::newRow("tba") << QStringLiteral("TBA") << false << QDate() << QTime();
}

void DateUtilsTest::instant() {
  QFETCH(QString, text);
  QFETCH(bool, valid);
  QFETCH(QDate, date);
  QFETCH(QTime, time);

  const QDateTime parsed = CommonUi::Dates::instant(text);
  QCOMPARE(parsed.isValid(), valid);
  if (valid) {
    QCOMPARE(parsed.toUTC().date(), date);
    QCOMPARE(parsed.toUTC().time(), time);
  }
}

void DateUtilsTest::dayMonthYear_data() {
  QTest::addColumn<QString>("text");
  QTest::addColumn<QString>("expected");

  QTest::newRow("date") << QStringLiteral("2024-03-05") << QStringLiteral("05/03/2024");
  QTest::newRow("timestamp")
      << QStringLiteral("2024-03-05T23:30:00Z") << QStringLiteral("05/03/2024");
  // A value that is not a date is shown as it came in, not as an empty cell.
  QTest::newRow("tba") << QStringLiteral("TBA") << QStringLiteral("TBA");
  QTest::newRow("empty") << QString() << QString();
}

void DateUtilsTest::dayMonthYear() {
  QFETCH(QString, text);
  QFETCH(QString, expected);
  QCOMPARE(CommonUi::Dates::dayMonthYear(text), expected);
}

void DateUtilsTest::todayIsTheUtcDay() {
  // A local clock near midnight must not move the provider's day.
  QCOMPARE(CommonUi::Dates::today(), QDateTime::currentDateTimeUtc().date());
}

QTEST_MAIN(DateUtilsTest)
#include "date_utils_test.moc"
