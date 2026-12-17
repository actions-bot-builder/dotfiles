#include "mainwindow.h"

#include <common-qt/widgets.h>
#include <QSignalSpy>
#include <QtTest>

namespace {

const char *kConfig = R"(
(defsrc
  esc 1 2
)
(deflayer base
  caps 1 2
)
(deflayer nav
  esc 1 2
)
)";

} // namespace

class MainWindowTest : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void loadsEveryLayer();
    void copyShortcutIsNotBound();
    void failedReloadKeepsTheLoadedConfig();

private:
    QTemporaryDir *m_directory = nullptr;
    QString m_configPath;
};

void MainWindowTest::init() {
    m_directory = new QTemporaryDir();
    QVERIFY(m_directory->isValid());
    m_configPath = m_directory->filePath(QStringLiteral("kanata.kbd"));

    QFile file(m_configPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write(kConfig);
    file.close();
}

void MainWindowTest::cleanup() {
    delete m_directory;
    m_directory = nullptr;
}

void MainWindowTest::loadsEveryLayer() {
    MainWindow window(m_configPath);

    auto *layers = window.findChild<QComboBox *>();
    QVERIFY(layers);
    QCOMPARE(layers->count(), 2);
    QCOMPARE(layers->itemText(0), QStringLiteral("base"));
}

void MainWindowTest::copyShortcutIsNotBound() {
    MainWindow window(m_configPath);

    // Ctrl+C used to quit the viewer, which made the reflex "copy the key
    // label" gesture close the window.
    const QKeySequence copy(QKeySequence::Copy);
    for (QShortcut *shortcut : window.findChildren<QShortcut *>()) {
        QVERIFY2(shortcut->key() != copy, qPrintable(shortcut->key().toString()));
    }
}

void MainWindowTest::failedReloadKeepsTheLoadedConfig() {
    MainWindow window(m_configPath);

    auto *layers = window.findChild<QComboBox *>();
    QVERIFY(layers);
    QVERIFY(window.findChild<QStatusBar *>());

    // A deleted or half-written config must not blank the keyboard: the viewer
    // keeps the last good parse and says why the reload failed.
    QVERIFY(QFile::remove(m_configPath));
    QVERIFY(QMetaObject::invokeMethod(&window, "reloadConfig"));

    QCOMPARE(layers->count(), 2);
    QVERIFY(window.findChild<QStatusBar *>()->currentMessage().contains(
        QStringLiteral("Reload failed")));
}

QTEST_MAIN(MainWindowTest)
#include "mainwindow_test.moc"
