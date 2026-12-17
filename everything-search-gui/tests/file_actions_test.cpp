// Exercises trash and clipboard actions with temporary files and mock helpers.
#include <common-qt/file_preview_pane.h>
#include <common-qt/shell_actions.h>

#include <common-qt/widgets.h>
#include <QStandardPaths>
#include <QtTest>

#include <memory>
#include <utility>

namespace {

class ScopedEnvironmentVariable {
public:
    explicit ScopedEnvironmentVariable(QByteArray name)
        : m_name(std::move(name)), m_wasSet(qEnvironmentVariableIsSet(m_name.constData())),
          m_previous(qgetenv(m_name.constData())) {
        qunsetenv(m_name.constData());
    }

    ~ScopedEnvironmentVariable() {
        if (m_wasSet) {
            qputenv(m_name.constData(), m_previous);
        } else {
            qunsetenv(m_name.constData());
        }
    }

    void set(const QByteArray &value) { qputenv(m_name.constData(), value); }

private:
    QByteArray m_name;
    bool m_wasSet = false;
    QByteArray m_previous;
};

/// QFile::moveToTrash uses the real per-filesystem trash location; Qt's test
/// mode redirects that lookup to ~/.qttest, which its implementation does not
/// support for this operation. The process sandbox still keeps HOME isolated.
class ScopedRealTrashLookup {
public:
    ScopedRealTrashLookup() { QStandardPaths::setTestModeEnabled(false); }
    ~ScopedRealTrashLookup() { QStandardPaths::setTestModeEnabled(true); }
};

} // namespace

class FileActionsTest : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void movesEveryPathToTheTrash();
    void reportsThePathsTheTrashRefused();
    void copyFallsBackToTheQtClipboardWhenWlCopyFails();
    void copyReportsAnUnreadableFile();

private:
    QString createFile(const QString &name);

    std::unique_ptr<QTemporaryDir> m_directory;
    std::unique_ptr<ScopedEnvironmentVariable> m_mockWlCopyFailure;
};

void FileActionsTest::init() {
    m_directory = std::make_unique<QTemporaryDir>();
    QVERIFY(m_directory->isValid());
    m_mockWlCopyFailure = std::make_unique<ScopedEnvironmentVariable>("ES_MOCK_WLCOPY_FAIL");
}

void FileActionsTest::cleanup() {
    m_directory.reset();
    m_mockWlCopyFailure.reset();
}

QString FileActionsTest::createFile(const QString &name) {
    const QString path = m_directory->filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return {};
    }
    file.write("payload\n");
    file.close();
    return path;
}

void FileActionsTest::movesEveryPathToTheTrash() {
    ScopedRealTrashLookup trashLookup;
    const QString first = createFile(QStringLiteral("one.txt"));
    const QString second = createFile(QStringLiteral("two.txt"));
    QVERIFY(!first.isEmpty() && !second.isEmpty());

    const CommonUi::ShellActions::TrashResult result =
        CommonUi::ShellActions::moveToTrash({first, second});

    QVERIFY2(result.allSucceeded(), qPrintable(result.failures.join(QStringLiteral("; "))));
    QCOMPARE(result.trashed.size(), 2);
    QVERIFY(!QFile::exists(first));
    QVERIFY(!QFile::exists(second));
}

void FileActionsTest::reportsThePathsTheTrashRefused() {
    ScopedRealTrashLookup trashLookup;
    // Trash goes through QFile::moveToTrash, so a path that no longer exists is
    // the failure a caller has to hear about; the other path still trashes.
    const QString missing = m_directory->filePath(QStringLiteral("gone-already.txt"));
    const QString trashed = createFile(QStringLiteral("free.txt"));
    QVERIFY(!trashed.isEmpty());
    QVERIFY(!QFile::exists(missing));

    const CommonUi::ShellActions::TrashResult result =
        CommonUi::ShellActions::moveToTrash({missing, trashed});

    QVERIFY(!result.allSucceeded());
    QCOMPARE(result.trashed, QStringList{trashed});
    QCOMPARE(result.failures.size(), 1);
    QVERIFY(result.failures.first().contains(missing));
    QVERIFY(result.failures.first().contains(QStringLiteral("does not exist")));
}

void FileActionsTest::copyFallsBackToTheQtClipboardWhenWlCopyFails() {
    const QString path = createFile(QStringLiteral("notes.txt"));
    QVERIFY(!path.isEmpty());
    m_mockWlCopyFailure->set("1");

    CommonUi::FilePreviewPane pane;
    pane.showFile(path);

    QPushButton *copyButton = pane.copyButton();
    QVERIFY(copyButton);
    copyButton->click();

    // wl-copy refused the payload, so the Qt clipboard carries it instead and
    // the button does not claim a failure.
    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("payload\n"));
    QCOMPARE(copyButton->text(), QStringLiteral("Copied!"));
}

void FileActionsTest::copyReportsAnUnreadableFile() {
    CommonUi::FilePreviewPane pane;
    pane.showFile(m_directory->filePath(QStringLiteral("missing.txt")));

    QPushButton *copyButton = pane.copyButton();
    QVERIFY(copyButton);
    copyButton->click();

    // Nothing was copied, so the button has to say so rather than flashing
    // "Copied!" while the clipboard keeps its previous content.
    QCOMPARE(copyButton->text(), QStringLiteral("Copy failed"));
    QVERIFY(!copyButton->toolTip().isEmpty());
}

QTEST_MAIN(FileActionsTest)
#include "file_actions_test.moc"
