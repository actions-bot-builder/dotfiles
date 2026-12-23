#include "NativeTheme.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

class NativeThemeTest final : public QObject {
    Q_OBJECT

private slots:
    void loadsSharedThemeValuesAndKeepsLastValidSnapshot();
};

void NativeThemeTest::loadsSharedThemeValuesAndKeepsLastValidSnapshot() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QString path = directory.filePath(QStringLiteral("theme.json"));
    NativeTheme theme;
    theme.setFilePathForTesting(path);
    QVERIFY(theme.reloadForTesting());
    QSignalSpy changed(&theme, &NativeTheme::themeChanged);
    QVERIFY(changed.isValid());

    QJsonObject colors{
        {QStringLiteral("surface"), QStringLiteral("#123456")},
        {QStringLiteral("danger"), QStringLiteral("not-a-color")},
        {QStringLiteral("future-token"), QStringLiteral("#abcdef")},
        {QStringLiteral("not a token"), QStringLiteral("#ffffff")},
    };
    QJsonObject scoreColors{
        {QStringLiteral("9"), QStringLiteral("#990000")},
        {QStringLiteral("7.5"), QStringLiteral("#750000")},
        {QStringLiteral("invalid"), QStringLiteral("#ffffff")},
        {QStringLiteral("8"), QStringLiteral("invalid")},
    };
    QJsonObject document{
        {QStringLiteral("colors"), colors},
        {QStringLiteral("score_colors"), scoreColors},
        {QStringLiteral("base_font_px"), 30},
        {QStringLiteral("hint_indent_px"), -5},
        {QStringLiteral("corner_radius_px"), 4.5},
        {QStringLiteral("control_height_px"), 12},
        {QStringLiteral("table_row_height_px"), 42},
        {QStringLiteral("code_font_px"), 80},
        {QStringLiteral("future_field"), QStringLiteral("preserved by its owner")},
    };
    QSaveFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray bytes = QJsonDocument(document).toJson(QJsonDocument::Compact);
    QCOMPARE(file.write(bytes), bytes.size());
    QVERIFY(file.commit());

    QTRY_COMPARE_WITH_TIMEOUT(theme.colors().value(QStringLiteral("surface")).toString(),
                              QStringLiteral("#123456"), 2000);
    QVERIFY(!theme.colors().contains(QStringLiteral("future-token")));
    QVERIFY(!theme.colors().contains(QStringLiteral("not a token")));
    QVERIFY(!theme.colors().contains(QStringLiteral("danger")));

    const QVariantList stops = theme.scoreColors();
    QCOMPARE(stops.size(), 2);
    QCOMPARE(stops.at(0).toMap().value(QStringLiteral("threshold")).toDouble(), 7.5);
    QCOMPARE(stops.at(0).toMap().value(QStringLiteral("color")).toString(),
             QStringLiteral("#750000"));
    QCOMPARE(stops.at(1).toMap().value(QStringLiteral("threshold")).toDouble(), 9.0);

    const QVariantMap metrics = theme.metrics();
    QCOMPARE(metrics.value(QStringLiteral("base_font_px")).toInt(), 24);
    QCOMPARE(metrics.value(QStringLiteral("hint_indent_px")).toInt(), 0);
    QVERIFY(!metrics.contains(QStringLiteral("corner_radius_px")));
    QCOMPARE(metrics.value(QStringLiteral("control_height_px")).toInt(), 16);
    QCOMPARE(metrics.value(QStringLiteral("table_row_height_px")).toInt(), 42);
    QCOMPARE(metrics.value(QStringLiteral("code_font_px")).toInt(), 32);
    QCOMPARE(changed.count(), 1);

    QFile malformed(path);
    QVERIFY(malformed.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(malformed.write("{"), 1);
    malformed.close();
    QVERIFY(!theme.reloadForTesting());
    QCOMPARE(theme.colors().value(QStringLiteral("surface")).toString(),
             QStringLiteral("#123456"));
    QCOMPARE(changed.count(), 1);

    QVERIFY(QFile::remove(path));
    QVERIFY(theme.reloadForTesting());
    QVERIFY(theme.colors().isEmpty());
    QVERIFY(theme.scoreColors().isEmpty());
    QVERIFY(theme.metrics().isEmpty());
    QCOMPARE(changed.count(), 2);
}

QTEST_MAIN(NativeThemeTest)
#include "tst_native_theme.moc"
