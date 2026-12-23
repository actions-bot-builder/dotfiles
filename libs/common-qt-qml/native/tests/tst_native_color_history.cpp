#include "../NativeColorHistory.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QTemporaryDir>
#include <QtTest>

namespace {
class ScopedEnvironment final {
public:
    ScopedEnvironment(const char *name, const QByteArray &value, bool setValue = true)
        : m_name(name), m_wasSet(qEnvironmentVariableIsSet(name)), m_previous(qgetenv(name)) {
        if (setValue) {
            qputenv(m_name.constData(), value);
        } else {
            qunsetenv(m_name.constData());
        }
    }

    ~ScopedEnvironment() {
        if (m_wasSet) {
            qputenv(m_name.constData(), m_previous);
        } else {
            qunsetenv(m_name.constData());
        }
    }

private:
    QByteArray m_name;
    bool m_wasSet;
    QByteArray m_previous;
};

QByteArray readFile(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

bool writeFile(const QString &path, const QByteArray &contents) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(contents) == contents.size();
}
} // namespace

class NativeColorHistoryTest final : public QObject {
    Q_OBJECT

private slots:
    void usesXdgCachePathAndCommonJsonShape();
    void fallsBackToHomeCachePath();
    void remembersNewestFirstWithoutDuplicates();
    void preservesAlphaAndTreatsDifferentAlphaAsDistinct();
    void capsHistoryAtDialogCustomColorCount();
    void malformedJsonIsNotOverwritten();
    void malformedColorsFieldIsNotOverwritten();
};

void NativeColorHistoryTest::usesXdgCachePathAndCommonJsonShape() {
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    ScopedEnvironment xdgCache("XDG_CACHE_HOME", QFile::encodeName(cache.path()));

    NativeColorHistory history;
    const QString expectedPath = cache.filePath(QStringLiteral("common-qt/custom-colors.json"));
    QCOMPARE(history.storePath(), expectedPath);
    QVERIFY(history.customColors().isEmpty());
    QVERIFY(history.rememberCustomColor(QColor(0x11, 0x22, 0x33, 0x80)));

    const QJsonDocument document = QJsonDocument::fromJson(readFile(expectedPath));
    QVERIFY(document.isObject());
    const QJsonArray colors = document.object().value(QStringLiteral("colors")).toArray();
    QCOMPARE(colors.size(), 1);
    QCOMPARE(colors.first().toString(), QStringLiteral("#11223380"));
    QCOMPARE(history.customColors(), QStringList{QStringLiteral("#11223380")});
}

void NativeColorHistoryTest::fallsBackToHomeCachePath() {
    QTemporaryDir home;
    QVERIFY(home.isValid());
    ScopedEnvironment xdgCache("XDG_CACHE_HOME", {}, false);
    ScopedEnvironment homeDirectory("HOME", QFile::encodeName(home.path()));

    NativeColorHistory history;
    const QString expectedPath = home.filePath(QStringLiteral(".cache/common-qt/custom-colors.json"));
    QCOMPARE(history.storePath(), expectedPath);
    QVERIFY(history.rememberCustomColor(QColor(QStringLiteral("#abcdef"))));
    QVERIFY(QFile::exists(expectedPath));
}

void NativeColorHistoryTest::remembersNewestFirstWithoutDuplicates() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    NativeColorHistory history;
    history.setFilePathForTesting(directory.filePath(QStringLiteral("custom-colors.json")));

    QVERIFY(history.rememberCustomColor(QColor(QStringLiteral("#112233"))));
    QVERIFY(history.rememberCustomColor(QColor(QStringLiteral("#445566"))));
    QVERIFY(history.rememberCustomColor(QColor(QStringLiteral("#112233"))));

    QCOMPARE(history.customColors(),
             QStringList({QStringLiteral("#112233"), QStringLiteral("#445566")}));
}

void NativeColorHistoryTest::preservesAlphaAndTreatsDifferentAlphaAsDistinct() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    NativeColorHistory history;
    history.setFilePathForTesting(directory.filePath(QStringLiteral("custom-colors.json")));

    QVERIFY(history.rememberCustomColor(QColor(0x11, 0x22, 0x33, 0x80)));
    QVERIFY(history.rememberCustomColor(QColor(0x11, 0x22, 0x33, 0x40)));

    QCOMPARE(history.customColors(),
             QStringList({QStringLiteral("#11223340"), QStringLiteral("#11223380")}));
}

void NativeColorHistoryTest::capsHistoryAtDialogCustomColorCount() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    NativeColorHistory history;
    history.setFilePathForTesting(directory.filePath(QStringLiteral("custom-colors.json")));

    constexpr int expectedCustomColorCount = 16;
    for (int i = 0; i < expectedCustomColorCount + 3; ++i) {
        QVERIFY(history.rememberCustomColor(QColor(i, i, i)));
    }

    const QStringList colors = history.customColors();
    QCOMPARE(colors.size(), expectedCustomColorCount);
    QCOMPARE(colors.first(), QColor(expectedCustomColorCount + 2,
                                    expectedCustomColorCount + 2,
                                    expectedCustomColorCount + 2).name().toUpper());
}

void NativeColorHistoryTest::malformedJsonIsNotOverwritten() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("custom-colors.json"));
    const QByteArray malformed = QByteArrayLiteral("{broken");
    QVERIFY(writeFile(path, malformed));

    NativeColorHistory history;
    history.setFilePathForTesting(path);
    QVERIFY(history.customColors().isEmpty());
    QVERIFY(!history.rememberCustomColor(QColor(QStringLiteral("#112233"))));
    QCOMPARE(readFile(path), malformed);
}

void NativeColorHistoryTest::malformedColorsFieldIsNotOverwritten() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("custom-colors.json"));
    const QByteArray malformed = QByteArrayLiteral("{\"colors\":\"not-an-array\"}");
    QVERIFY(writeFile(path, malformed));

    NativeColorHistory history;
    history.setFilePathForTesting(path);
    QVERIFY(history.customColors().isEmpty());
    QVERIFY(!history.rememberCustomColor(QColor(QStringLiteral("#112233"))));
    QCOMPARE(readFile(path), malformed);
}

QTEST_MAIN(NativeColorHistoryTest)
#include "tst_native_color_history.moc"
