#include "../NativeChromiumBookmarks.h"
#include "../NativeGitRepository.h"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

class NativeRepositoryServicesTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void loadsChromiumBookmarksIntoQmlMaps();
    void missingOrMalformedBookmarksReturnEmptyList();
    void gitOperationsKeepArgumentsSeparateAndExposeResults();
    void asyncGitOperationFinishesOnTheObjectThread();

private:
    static bool runGit(const QString &directory, const QStringList &arguments,
                       QString *output = nullptr);

    QTemporaryDir m_gitConfigDirectory;
};

void NativeRepositoryServicesTest::initTestCase() {
    QVERIFY(m_gitConfigDirectory.isValid());
    const QString globalConfig = m_gitConfigDirectory.filePath(QStringLiteral("gitconfig"));
    QFile config(globalConfig);
    QVERIFY(config.open(QIODevice::WriteOnly));
    config.close();
    qputenv("GIT_CONFIG_GLOBAL", globalConfig.toUtf8());
    qputenv("GIT_CONFIG_NOSYSTEM", QByteArrayLiteral("1"));
}

bool NativeRepositoryServicesTest::runGit(const QString &directory,
                                           const QStringList &arguments,
                                           QString *output) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(QStringLiteral("git"), arguments);
    if (!process.waitForStarted(3000) || !process.waitForFinished(10000)) {
        return false;
    }
    if (output) {
        *output = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

void NativeRepositoryServicesTest::loadsChromiumBookmarksIntoQmlMaps() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QJsonObject url{
        {QStringLiteral("type"), QStringLiteral("url")},
        {QStringLiteral("name"), QStringLiteral("Example")},
        {QStringLiteral("url"), QStringLiteral("https://example.invalid")},
        {QStringLiteral("date_added"), QStringLiteral("17000000000000000")},
    };
    const QJsonObject folder{
        {QStringLiteral("type"), QStringLiteral("folder")},
        {QStringLiteral("name"), QStringLiteral("Reading")},
        {QStringLiteral("children"), QJsonArray{url}},
    };
    const QString filePath = directory.filePath(QStringLiteral("Bookmarks"));
    const QByteArray json = QJsonDocument(QJsonObject{
        {QStringLiteral("roots"),
         QJsonObject{{QStringLiteral("bookmark_bar"), folder}}},
    }).toJson();
    QFile file(filePath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(json), json.size());
    file.close();

    NativeChromiumBookmarks bookmarks;
    const QVariantList entries = bookmarks.load(filePath);
    QCOMPARE(entries.size(), 1);
    const QVariantMap entry = entries.first().toMap();
    QCOMPARE(entry.value(QStringLiteral("title")).toString(), QStringLiteral("Example"));
    QCOMPARE(entry.value(QStringLiteral("url")).toString(),
             QStringLiteral("https://example.invalid"));
    QCOMPARE(entry.value(QStringLiteral("folderPath")).toString(), QStringLiteral("Reading"));
    QCOMPARE(entry.value(QStringLiteral("titleLower")).toString(), QStringLiteral("example"));
    QCOMPARE(entry.value(QStringLiteral("folderLower")).toString(), QStringLiteral("reading"));
    QCOMPARE(entry.value(QStringLiteral("dateAdded")).toLongLong(), qint64(5355526400000LL));

    const QUrl fileUrl = QUrl::fromLocalFile(filePath);
    QCOMPARE(bookmarks.load(fileUrl.toString()).size(), 1);
}

void NativeRepositoryServicesTest::missingOrMalformedBookmarksReturnEmptyList() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    NativeChromiumBookmarks bookmarks;
    QCOMPARE(bookmarks.load(directory.filePath(QStringLiteral("missing.json"))).size(), 0);

    const QString malformedPath = directory.filePath(QStringLiteral("malformed.json"));
    QFile malformed(malformedPath);
    QVERIFY(malformed.open(QIODevice::WriteOnly));
    QCOMPARE(malformed.write("not json"), qint64(8));
    malformed.close();
    QCOMPARE(bookmarks.load(malformedPath).size(), 0);
}

void NativeRepositoryServicesTest::gitOperationsKeepArgumentsSeparateAndExposeResults() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString templates = directory.filePath(QStringLiteral("empty-templates"));
    QVERIFY(QDir().mkpath(templates));
    QVERIFY(runGit(directory.path(), {QStringLiteral("init"), QStringLiteral("--quiet"),
                                      QStringLiteral("--object-format=sha1"),
                                      QStringLiteral("--template"), templates}));
    QVERIFY(runGit(directory.path(), {QStringLiteral("config"), QStringLiteral("user.name"),
                                      QStringLiteral("CommonUi Test")}));
    QVERIFY(runGit(directory.path(), {QStringLiteral("config"), QStringLiteral("user.email"),
                                      QStringLiteral("commonui@example.invalid")}));

    const QString unusualName = QStringLiteral("-draft note.txt");
    const QByteArray fileContents("temporary repository fixture");
    QFile content(directory.filePath(unusualName));
    QVERIFY(content.open(QIODevice::WriteOnly));
    QCOMPARE(content.write(fileContents), fileContents.size());
    content.close();

    NativeGitRepository repository;
    repository.setWorkingDirectory(directory.path());
    QVERIFY(repository.isRepository());
    QVERIFY(!repository.hasRemote());

    const QVariantMap add = repository.add({unusualName});
    QVERIFY(add.value(QStringLiteral("succeeded")).toBool());
    const QString message = QStringLiteral("message; touch should-not-exist");
    const QVariantMap commit = repository.commit({unusualName}, message);
    QVERIFY(commit.value(QStringLiteral("succeeded")).toBool());
    QVERIFY(!QFileInfo::exists(directory.filePath(QStringLiteral("should-not-exist"))));

    const QVariantMap subject = repository.run(
        {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%s")});
    QVERIFY(subject.value(QStringLiteral("succeeded")).toBool());
    QCOMPARE(subject.value(QStringLiteral("output")).toString(), message);
    QCOMPARE(repository.headRevision().size(), 40);
    QVERIFY(repository.lastError().isEmpty());

    const QVariantMap missing = repository.run({QStringLiteral("show"),
                                                QStringLiteral("missing-ref")});
    QVERIFY(!missing.value(QStringLiteral("succeeded")).toBool());
    QVERIFY(!missing.value(QStringLiteral("error")).toString().isEmpty());
    QCOMPARE(repository.lastError(), missing.value(QStringLiteral("error")).toString());
}

void NativeRepositoryServicesTest::asyncGitOperationFinishesOnTheObjectThread() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString templates = directory.filePath(QStringLiteral("empty-templates"));
    QVERIFY(QDir().mkpath(templates));
    QVERIFY(runGit(directory.path(), {QStringLiteral("init"), QStringLiteral("--quiet"),
                                      QStringLiteral("--object-format=sha1"),
                                      QStringLiteral("--template"), templates}));

    NativeGitRepository repository;
    repository.setWorkingDirectory(directory.path());
    QSignalSpy finished(&repository, &NativeGitRepository::commandFinished);
    QVERIFY(finished.isValid());

    const int requestId = repository.runAsync(
        {QStringLiteral("rev-parse"), QStringLiteral("--is-inside-work-tree")}, 5000);
    QVERIFY(requestId > 0);
    QCOMPARE(repository.pendingRequests(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QCOMPARE(repository.pendingRequests(), 0);
    const QList<QVariant> arguments = finished.takeFirst();
    QCOMPARE(arguments.at(0).toInt(), requestId);
    const QVariantMap result = arguments.at(1).toMap();
    QVERIFY(result.value(QStringLiteral("succeeded")).toBool());
    QCOMPARE(result.value(QStringLiteral("output")).toString(), QStringLiteral("true"));
}

QTEST_GUILESS_MAIN(NativeRepositoryServicesTest)
#include "tst_native_repository_services.moc"
