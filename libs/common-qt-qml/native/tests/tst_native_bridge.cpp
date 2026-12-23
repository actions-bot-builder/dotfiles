#include "../NativeClipboard.h"
#include "../NativeSettings.h"
#include "../NativeShell.h"
#include "../NativeWaveform.h"
#include "../NativePreviewReader.h"

#include <QBuffer>
#include <QClipboard>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QUrl>
#include <QtTest>

#include <cmath>

namespace {
class EnvironmentGuard final {
public:
    explicit EnvironmentGuard(const char *name)
        : m_name(name), m_wasSet(qEnvironmentVariableIsSet(name)), m_previous(qgetenv(name)) {}
    ~EnvironmentGuard() {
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

bool writeExecutable(const QString &path, const QByteArray &contents) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size()) {
        return false;
    }
    return file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                               QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                               QFileDevice::ExeGroup | QFileDevice::ReadOther |
                               QFileDevice::ExeOther);
}

QByteArray pcmFixture() {
    QByteArray bytes;
    QDataStream output(&bytes, QIODevice::WriteOnly);
    output.setByteOrder(QDataStream::LittleEndian);
    const qint16 samples[] = {16384, 16384, -16384, -16384, 0, 0, 32767, 32767};
    for (qint16 sample : samples) {
        output << sample;
    }
    return bytes;
}
} // namespace

class NativeBridgeTest final : public QObject {
    Q_OBJECT

private slots:
    void environmentVariableReadsOnlyTheRequestedValue() {
        constexpr char variableName[] = "COMMONUI_NATIVE_SHELL_ENV_TEST";
        constexpr char unsetVariableName[] = "COMMONUI_NATIVE_SHELL_ENV_UNSET";
        EnvironmentGuard environment(variableName);
        EnvironmentGuard unsetEnvironment(unsetVariableName);
        qputenv(variableName, QByteArray("expected-value"));
        qunsetenv(unsetVariableName);

        NativeShell shell;
        QCOMPARE(shell.environmentVariable(QString::fromLatin1(variableName)),
                 QStringLiteral("expected-value"));
        QCOMPARE(shell.environmentVariable(QString::fromLatin1(unsetVariableName)), QString());
    }

    void settingsAreAtomicAndKeyed() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        NativeSettings settings;
        settings.setFilePathForTesting(directory.filePath(QStringLiteral("settings.json")));

        QVERIFY(settings.loadState(QStringLiteral("table")).isEmpty());
        QVERIFY(settings.saveState(QStringLiteral("table"),
                                   {{QStringLiteral("widths"), QVariantList{120, 240}},
                                    {QStringLiteral("hidden"), QVariantList{1}}}));
        QVERIFY(settings.saveState(QStringLiteral("splitter"),
                                   {{QStringLiteral("ratio"), 0.35}}));
        QCOMPARE(settings.loadState(QStringLiteral("table")).value(QStringLiteral("widths")).toList(),
                 QVariantList({120, 240}));
        QCOMPARE(settings.loadState(QStringLiteral("table")).value(QStringLiteral("hidden")).toList(),
                 QVariantList({1}));
        QCOMPARE(settings.loadState(QStringLiteral("splitter")).value(QStringLiteral("ratio")).toDouble(),
                 0.35);
        QFile persistedFile(directory.filePath(QStringLiteral("settings.json")));
        QVERIFY(persistedFile.open(QIODevice::ReadOnly));
        const QJsonDocument persisted = QJsonDocument::fromJson(persistedFile.readAll());
        QVERIFY(persisted.isObject());
        QCOMPARE(persisted.object().value(QStringLiteral("data_revision")).toInt(), 1);
        QVERIFY(settings.clearState(QStringLiteral("table")));
        QVERIFY(settings.loadState(QStringLiteral("table")).isEmpty());
        QCOMPARE(settings.loadState(QStringLiteral("splitter")).value(QStringLiteral("ratio")).toDouble(),
                 0.35);
        QVERIFY(settings.clearState(QStringLiteral("table")));
        QVERIFY(!settings.clearState(QString()));
        QVERIFY(!settings.saveState(QString(), {{QStringLiteral("invalid"), true}}));
    }

    void uiScaleSettingsUsePerAppJsonAndClampValues() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        NativeSettings settings;
        settings.setConfigRootForTesting(directory.path());

        QCOMPARE(settings.uiScaleConfigPath(QStringLiteral("style-debugger")),
                 directory.filePath(QStringLiteral("style-debugger/ui.json")));
        QVERIFY(settings.uiScaleConfigPath(QStringLiteral("../escape")).isEmpty());
        QCOMPARE(settings.loadUiScalePercent(QStringLiteral("style-debugger")), 100);
        QVERIFY(settings.saveUiScalePercent(QStringLiteral("style-debugger"), 125));
        QCOMPARE(settings.loadUiScalePercent(QStringLiteral("style-debugger")), 125);
        QVERIFY(settings.saveUiScalePercent(QStringLiteral("style-debugger"), 400));
        QCOMPARE(settings.loadUiScalePercent(QStringLiteral("style-debugger")), 300);

        QFile file(directory.filePath(QStringLiteral("style-debugger/ui.json")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        QVERIFY(document.isObject());
        QCOMPARE(document.object().value(QStringLiteral("ui_scale")).toInt(), 300);

        QVERIFY(!settings.saveUiScalePercent(QStringLiteral("../escape"), 150));
        QCOMPARE(settings.loadUiScalePercent(QStringLiteral("../escape")), 100);
    }

    void futureSettingsRevisionIsReadableButNeverOverwritten() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString statePath = directory.filePath(QStringLiteral("settings.json"));
        const QByteArray futureState =
            R"({"data_revision":2,"table":{"width":240},"future":{"keep":true}})";
        QFile stateFile(statePath);
        QVERIFY(stateFile.open(QIODevice::WriteOnly));
        QCOMPARE(stateFile.write(futureState), qint64(futureState.size()));
        stateFile.close();

        NativeSettings settings;
        settings.setFilePathForTesting(statePath);
        QCOMPARE(settings.loadState(QStringLiteral("table")).value(QStringLiteral("width")).toInt(),
                 240);
        QVERIFY(!settings.saveState(QStringLiteral("table"), {{QStringLiteral("width"), 300}}));
        QVERIFY(!settings.clearState(QStringLiteral("table")));
        QVERIFY(stateFile.open(QIODevice::ReadOnly));
        QCOMPARE(stateFile.readAll(), futureState);
        stateFile.close();

        const QString scalePath = directory.filePath(QStringLiteral("style-debugger/ui.json"));
        QVERIFY(QDir().mkpath(QFileInfo(scalePath).absolutePath()));
        const QByteArray futureScale =
            R"({"data_revision":2,"ui_scale":125,"future_scale":"keep"})";
        QFile scaleFile(scalePath);
        QVERIFY(scaleFile.open(QIODevice::WriteOnly));
        QCOMPARE(scaleFile.write(futureScale), qint64(futureScale.size()));
        scaleFile.close();
        settings.setConfigRootForTesting(directory.path());

        QCOMPARE(settings.loadUiScalePercent(QStringLiteral("style-debugger")), 125);
        QVERIFY(!settings.saveUiScalePercent(QStringLiteral("style-debugger"), 150));
        QVERIFY(scaleFile.open(QIODevice::ReadOnly));
        QCOMPARE(scaleFile.readAll(), futureScale);
    }

    void futureNestedSettingsFieldsSurviveKnownFieldUpdates() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("settings.json"));
        const QByteArray original =
            R"({"data_revision":1,"table":{"width":240,"future_nested":{"keep":true}},"future_top":{"keep":true}})";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(original), qint64(original.size()));
        file.close();

        NativeSettings settings;
        settings.setFilePathForTesting(path);
        QVERIFY(settings.saveState(QStringLiteral("table"),
                                   {{QStringLiteral("width"), 300}}));

        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonDocument updated = QJsonDocument::fromJson(file.readAll());
        QVERIFY(updated.isObject());
        const QJsonObject root = updated.object();
        QCOMPARE(root.value(QStringLiteral("table")).toObject()
                     .value(QStringLiteral("width")).toInt(),
                 300);
        QVERIFY(root.value(QStringLiteral("table")).toObject()
                    .value(QStringLiteral("future_nested")).toObject()
                    .value(QStringLiteral("keep")).toBool());
        QVERIFY(root.value(QStringLiteral("future_top")).toObject()
                    .value(QStringLiteral("keep")).toBool());
    }

    void corruptSettingsRevisionIsNeverOverwritten() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("settings.json"));
        const QByteArray corrupt = R"({"data_revision":1.5,"table":{"width":240}})";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(corrupt), qint64(corrupt.size()));
        file.close();

        NativeSettings settings;
        settings.setFilePathForTesting(path);
        QCOMPARE(settings.loadState(QStringLiteral("table")).value(QStringLiteral("width")).toInt(),
                 240);
        QVERIFY(!settings.saveState(QStringLiteral("table"), {{QStringLiteral("width"), 300}}));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), corrupt);
    }

    void malformedSettingsAreNotOverwritten() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("settings.json"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("{broken"), qint64(7));
        file.close();

        NativeSettings settings;
        settings.setFilePathForTesting(path);
        QVERIFY(settings.loadState(QStringLiteral("table")).isEmpty());
        QVERIFY(!settings.saveState(QStringLiteral("table"), {{QStringLiteral("width"), 100}}));
        QVERIFY(!settings.clearState(QStringLiteral("table")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("{broken"));
    }

    void pathCompletionAndValidationUseFilesystemEntries() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(QDir().mkpath(directory.filePath(QStringLiteral("Alpha"))));
        QFile file(directory.filePath(QStringLiteral("alpha.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("data");
        file.close();
        QFile hidden(directory.filePath(QStringLiteral(".alpha-hidden")));
        QVERIFY(hidden.open(QIODevice::WriteOnly));
        hidden.close();

        NativeShell shell;
        const QString prefix = QDir::toNativeSeparators(directory.filePath(QStringLiteral("a")));
        const QStringList completions = shell.completePath(prefix);
        QVERIFY(completions.contains(QDir::toNativeSeparators(directory.filePath(QStringLiteral("alpha.txt")))));
        QVERIFY(completions.contains(QDir::toNativeSeparators(directory.filePath(QStringLiteral("Alpha"))) + QDir::separator()));
        QVERIFY(shell.completePath(QDir::toNativeSeparators(directory.filePath(QStringLiteral("."))))
                    .contains(QDir::toNativeSeparators(directory.filePath(QStringLiteral(".alpha-hidden")))));

        const QVariantMap fileResult = shell.validatePath(file.fileName(), QStringLiteral("file"));
        QVERIFY(fileResult.value(QStringLiteral("valid")).toBool());
        QVERIFY(fileResult.value(QStringLiteral("isFile")).toBool());
        QCOMPARE(fileResult.value(QStringLiteral("error")).toString(), QString());

        const QVariantMap directoryResult = shell.validatePath(directory.path(), QStringLiteral("directory"));
        QVERIFY(directoryResult.value(QStringLiteral("valid")).toBool());
        QVERIFY(directoryResult.value(QStringLiteral("isDirectory")).toBool());
        QVERIFY(!shell.validatePath(directory.path(), QStringLiteral("file")).value(QStringLiteral("valid")).toBool());
        QVERIFY(shell.validatePath(file.fileName(), QStringLiteral("either")).value(QStringLiteral("valid")).toBool());
        QVERIFY(!shell.validatePath(directory.filePath(QStringLiteral("missing")), QStringLiteral("either"))
                     .value(QStringLiteral("valid")).toBool());
    }

    void directoryListingIncludesHiddenEntriesAndKinds() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(QDir().mkpath(directory.filePath(QStringLiteral("folder"))));
        const QString symlinkPath = directory.filePath(QStringLiteral("folder-link"));
        QVERIFY(QFile::link(directory.filePath(QStringLiteral("folder")), symlinkPath));
        QFile file(directory.filePath(QStringLiteral(".hidden")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();

        NativeShell shell;
        const QVariantList entries = shell.listDirectory(directory.path());
        QCOMPARE(entries.size(), 3);

        QVariantMap folderEntry;
        QVariantMap hiddenEntry;
        QVariantMap symlinkEntry;
        for (const QVariant &entryValue : entries) {
            const QVariantMap entry = entryValue.toMap();
            const QString name = entry.value(QStringLiteral("name")).toString();
            if (name == QLatin1String("folder"))
                folderEntry = entry;
            else if (name == QLatin1String(".hidden"))
                hiddenEntry = entry;
            else if (name == QLatin1String("folder-link"))
                symlinkEntry = entry;
        }

        QVERIFY(!folderEntry.isEmpty());
        QVERIFY(folderEntry.value(QStringLiteral("isDirectory")).toBool());
        QVERIFY(!folderEntry.value(QStringLiteral("isSymbolicLink")).toBool());
        QVERIFY(!hiddenEntry.isEmpty());
        QVERIFY(hiddenEntry.value(QStringLiteral("isFile")).toBool());
        QVERIFY(!symlinkEntry.isEmpty());
        QVERIFY(symlinkEntry.value(QStringLiteral("isDirectory")).toBool());
        QVERIFY(!symlinkEntry.value(QStringLiteral("isFile")).toBool());
        QVERIFY(symlinkEntry.value(QStringLiteral("isSymbolicLink")).toBool());
        QVERIFY(shell.listDirectory(symlinkPath).isEmpty());
    }

    void openWithDiscoveryFiltersMimeAndInvalidDesktopEntries() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString applications = directory.filePath(QStringLiteral("applications"));
        QVERIFY(QDir().mkpath(applications));

        const QString textPath = directory.filePath(QStringLiteral("notes.txt"));
        QFile textFile(textPath);
        QVERIFY(textFile.open(QIODevice::WriteOnly));
        QCOMPARE(textFile.write("notes"), qint64(5));
        textFile.close();

        const auto writeDesktopEntry = [&applications](const QString &fileName,
                                                       const QString &contents) {
            QFile file(QDir(applications).filePath(fileName));
            if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                return false;
            }
            return file.write(contents.toUtf8()) == contents.toUtf8().size();
        };
        QVERIFY(writeDesktopEntry(QStringLiteral("viewer.desktop"),
                                  QStringLiteral("[Desktop Entry]\n"
                                                 "Type=Application\n"
                                                 "Name=Fixture Viewer\n"
                                                 "Icon=utilities-terminal\n"
                                                 "Exec=/usr/bin/true %f\n"
                                                 "MimeType=text/plain;\n")));
        QVERIFY(writeDesktopEntry(QStringLiteral("hidden.desktop"),
                                  QStringLiteral("[Desktop Entry]\n"
                                                 "Type=Application\n"
                                                 "Name=Hidden Viewer\n"
                                                 "Exec=/usr/bin/true %f\n"
                                                 "MimeType=text/plain;\n"
                                                 "NoDisplay=true\n")));
        QVERIFY(writeDesktopEntry(QStringLiteral("image-only.desktop"),
                                  QStringLiteral("[Desktop Entry]\n"
                                                 "Type=Application\n"
                                                 "Name=Image Viewer\n"
                                                 "Exec=/usr/bin/true %f\n"
                                                 "MimeType=image/png;\n")));

        NativeShell shell;
        shell.setApplicationsDirectoriesForTesting({applications});
        const QVariantList result = shell.openWithApplications(textPath);
        QCOMPARE(result.size(), 1);
        const QVariantMap application = result.constFirst().toMap();
        QCOMPARE(application.value(QStringLiteral("desktopId")).toString(),
                 QStringLiteral("viewer.desktop"));
        QCOMPARE(application.value(QStringLiteral("name")).toString(),
                 QStringLiteral("Fixture Viewer"));
        QCOMPARE(application.value(QStringLiteral("icon")).toString(),
                 QStringLiteral("utilities-terminal"));
        QVERIFY(shell.openWithApplications(directory.filePath(QStringLiteral("missing.txt"))).isEmpty());
    }

    void openWithLaunchExpandsDesktopFieldsWithoutStartingAProcess() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString applications = directory.filePath(QStringLiteral("applications"));
        QVERIFY(QDir().mkpath(applications));

        const QString textPath = directory.filePath(QStringLiteral("notes.txt"));
        QFile textFile(textPath);
        QVERIFY(textFile.open(QIODevice::WriteOnly));
        QCOMPARE(textFile.write("notes"), qint64(5));
        textFile.close();

        const QString desktopPath = QDir(applications).filePath(QStringLiteral("viewer.desktop"));
        QFile desktopFile(desktopPath);
        QVERIFY(desktopFile.open(QIODevice::WriteOnly | QIODevice::Text));
        const QByteArray desktopEntry = QByteArrayLiteral(
            "[Desktop Entry]\n"
            "Type=Application\n"
            "Name=Fixture Viewer\n"
            "Icon=fixture-icon\n"
            "Exec=/usr/bin/true --path=%f --url %u --name %c --desktop %k %i %%\n"
            "MimeType=text/plain;\n");
        QCOMPARE(desktopFile.write(desktopEntry), qint64(desktopEntry.size()));
        desktopFile.close();

        NativeShell shell;
        shell.setApplicationsDirectoriesForTesting({applications});
        QString startedProgram;
        QStringList startedArguments;
        QString startedWorkingDirectory;
        int startCount = 0;
        shell.setProcessStarterForTesting(
            [&startedProgram, &startedArguments, &startedWorkingDirectory, &startCount](
                const QString &program, const QStringList &arguments,
                const QString &workingDirectory) {
                ++startCount;
                startedProgram = program;
                startedArguments = arguments;
                startedWorkingDirectory = workingDirectory;
                return true;
            });

        QVERIFY(shell.openWithApplication(textPath, QStringLiteral("viewer.desktop")));
        QCOMPARE(startCount, 1);
        QCOMPARE(startedProgram, QStringLiteral("/usr/bin/true"));
        QCOMPARE(startedArguments,
                 QStringList({QStringLiteral("--path=") + QFileInfo(textPath).absoluteFilePath(),
                              QStringLiteral("--url"), QUrl::fromLocalFile(textPath).toString(),
                              QStringLiteral("--name"), QStringLiteral("Fixture Viewer"),
                              QStringLiteral("--desktop"), desktopPath,
                              QStringLiteral("--icon"), QStringLiteral("fixture-icon"),
                              QStringLiteral("%")}));
        QCOMPARE(startedWorkingDirectory, QFileInfo(textPath).absolutePath());

        QVERIFY(!shell.openWithApplication(textPath, QStringLiteral("../viewer.desktop")));
        QCOMPARE(startCount, 1);
    }

    void openWithRejectsUnsupportedExecFieldCodes() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString applications = directory.filePath(QStringLiteral("applications"));
        QVERIFY(QDir().mkpath(applications));

        const QString textPath = directory.filePath(QStringLiteral("notes.txt"));
        QFile textFile(textPath);
        QVERIFY(textFile.open(QIODevice::WriteOnly));
        QCOMPARE(textFile.write("notes"), qint64(5));
        textFile.close();

        QFile desktopFile(QDir(applications).filePath(QStringLiteral("invalid.desktop")));
        QVERIFY(desktopFile.open(QIODevice::WriteOnly | QIODevice::Text));
        const QByteArray desktopEntry = QByteArrayLiteral(
            "[Desktop Entry]\nType=Application\nName=Invalid\n"
            "Exec=/usr/bin/true %z\nMimeType=text/plain;\n");
        QCOMPARE(desktopFile.write(desktopEntry), qint64(desktopEntry.size()));
        desktopFile.close();

        NativeShell shell;
        shell.setApplicationsDirectoriesForTesting({applications});
        int startCount = 0;
        shell.setProcessStarterForTesting([&startCount](const QString &, const QStringList &,
                                                       const QString &) {
            ++startCount;
            return true;
        });
        QVERIFY(!shell.openWithApplication(textPath, QStringLiteral("invalid.desktop")));
        QCOMPARE(startCount, 0);
    }

    void clipboardWritesToTheQtFallback() {
        NativeClipboard clipboard;
        QVERIFY(clipboard.copyText(QStringLiteral("QML native clipboard test")));
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("QML native clipboard test"));
    }

    void clipboardBytesRespectOffscreenSuppression() {
        EnvironmentGuard forceGuard("COMMON_UI_FORCE_CLIPBOARD_HELPER");
        EnvironmentGuard noHelperGuard("COMMON_UI_NO_CLIPBOARD_HELPER");
        qunsetenv("COMMON_UI_FORCE_CLIPBOARD_HELPER");
        qunsetenv("COMMON_UI_NO_CLIPBOARD_HELPER");

        QClipboard *systemClipboard = QGuiApplication::clipboard();
        systemClipboard->setText(QStringLiteral("clipboard sentinel"));
        NativeClipboard clipboard;
        QVERIFY(!clipboard.copyBytes(QByteArray::fromHex("0001ff00414280"),
                                     QStringLiteral("application/octet-stream")));
        QCOMPARE(systemClipboard->text(), QStringLiteral("clipboard sentinel"));
    }

    void clipboardBytesPreserveBinaryAndNormalizeTextPayloads() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString binDirectory = directory.filePath(QStringLiteral("bin"));
        QVERIFY(QDir().mkpath(binDirectory));
        const QString argsPath = directory.filePath(QStringLiteral("wl-copy-args"));
        const QString payloadPath = directory.filePath(QStringLiteral("wl-copy-payload"));
        const QString fakeWlCopy = binDirectory + QStringLiteral("/wl-copy");
        QVERIFY(writeExecutable(fakeWlCopy,
                                "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$MOCK_WL_COPY_ARGS\"\n"
                                "cat > \"$MOCK_WL_COPY_PAYLOAD\"\n"));

        EnvironmentGuard pathGuard("PATH");
        EnvironmentGuard forceGuard("COMMON_UI_FORCE_CLIPBOARD_HELPER");
        EnvironmentGuard noHelperGuard("COMMON_UI_NO_CLIPBOARD_HELPER");
        EnvironmentGuard argsGuard("MOCK_WL_COPY_ARGS");
        EnvironmentGuard payloadGuard("MOCK_WL_COPY_PAYLOAD");
        qputenv("PATH", binDirectory.toLocal8Bit() + ':' + qgetenv("PATH"));
        qputenv("COMMON_UI_FORCE_CLIPBOARD_HELPER", "1");
        qunsetenv("COMMON_UI_NO_CLIPBOARD_HELPER");
        qputenv("MOCK_WL_COPY_ARGS", argsPath.toLocal8Bit());
        qputenv("MOCK_WL_COPY_PAYLOAD", payloadPath.toLocal8Bit());

        NativeClipboard clipboard;
        const QByteArray binary = QByteArray::fromHex("0001ff00414280");
        QVERIFY(clipboard.copyBytes(binary, QStringLiteral("application/octet-stream")));

        QFile argsFile(argsPath);
        QVERIFY(argsFile.open(QIODevice::ReadOnly));
        QCOMPARE(argsFile.readAll(), QByteArray("--type\napplication/octet-stream\n"));
        QFile payloadFile(payloadPath);
        QVERIFY(payloadFile.open(QIODevice::ReadOnly));
        QCOMPARE(payloadFile.readAll(), binary);
        argsFile.close();
        payloadFile.close();

        const QByteArray utf16WithoutBom = QByteArray::fromHex("66006f006f00");
        const QString textMime = QStringLiteral("TeXt/plain;charset=utf-8");
        QVERIFY(clipboard.copyBytes(utf16WithoutBom, textMime));

        QVERIFY(argsFile.open(QIODevice::ReadOnly));
        QCOMPARE(argsFile.readAll(), QByteArray("--type\nTeXt/plain;charset=utf-8\n"));
        QVERIFY(payloadFile.open(QIODevice::ReadOnly));
        QCOMPARE(payloadFile.readAll(), QByteArray("foo"));
    }

    void previewTextReadsAreBoundedAndClassifyBinaryAndTransportStreams() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());

        const QString textPath = directory.filePath(QStringLiteral("sample.cpp"));
        QFile textFile(textPath);
        QVERIFY(textFile.open(QIODevice::WriteOnly));
        QCOMPARE(textFile.write("alpha\r\nbeta"), qint64(11));
        textFile.close();

        NativePreviewReader reader;
        const QVariantMap bounded = reader.readTextFile(textPath, 5);
        QCOMPARE(bounded.value(QStringLiteral("kind")).toString(), QStringLiteral("text"));
        QCOMPARE(bounded.value(QStringLiteral("text")).toString(), QStringLiteral("alpha"));

        const QVariantMap zeroLength = reader.readTextFile(QUrl::fromLocalFile(textPath).toString(), 0);
        QCOMPARE(zeroLength.value(QStringLiteral("kind")).toString(), QStringLiteral("text"));
        QCOMPARE(zeroLength.value(QStringLiteral("text")).toString(), QString());

        const QString utf16Path = directory.filePath(QStringLiteral("utf16.txt"));
        QFile utf16File(utf16Path);
        QVERIFY(utf16File.open(QIODevice::WriteOnly));
        const QByteArray utf16 = QByteArray::fromHex("fffe68006900");
        QCOMPARE(utf16File.write(utf16), qint64(utf16.size()));
        utf16File.close();
        const QVariantMap decoded = reader.readTextFile(utf16Path, 64);
        QCOMPARE(decoded.value(QStringLiteral("kind")).toString(), QStringLiteral("text"));
        QCOMPARE(decoded.value(QStringLiteral("text")).toString(), QStringLiteral("hi"));

        const QString binaryPath = directory.filePath(QStringLiteral("data.bin"));
        QFile binaryFile(binaryPath);
        QVERIFY(binaryFile.open(QIODevice::WriteOnly));
        QCOMPARE(binaryFile.write(QByteArray::fromHex("0001ff00414280")), qint64(7));
        binaryFile.close();
        const QVariantMap binary = reader.readTextFile(binaryPath, 64);
        QCOMPARE(binary.value(QStringLiteral("kind")).toString(), QStringLiteral("binary"));

        const QString transportPath = directory.filePath(QStringLiteral("stream.ts"));
        QFile transportFile(transportPath);
        QVERIFY(transportFile.open(QIODevice::WriteOnly));
        QCOMPARE(transportFile.write(QByteArray::fromHex("0001ff00414280")), qint64(7));
        transportFile.close();
        const QVariantMap transport = reader.readTextFile(transportPath, 64);
        QCOMPARE(transport.value(QStringLiteral("kind")).toString(), QStringLiteral("video"));

        QVERIFY(!reader.readTextFile(directory.filePath(QStringLiteral("missing.txt")), 64)
                     .value(QStringLiteral("message")).toString().isEmpty());
    }

    void videoFrameRequestsReturnImageUrlsAndRejectStaleOrCancelledResults() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString binDirectory = directory.filePath(QStringLiteral("bin"));
        QVERIFY(QDir().mkpath(binDirectory));

        QImage frame(3, 2, QImage::Format_ARGB32);
        frame.fill(QColor(220, 40, 30));
        QByteArray pngBytes;
        QBuffer pngBuffer(&pngBytes);
        QVERIFY(pngBuffer.open(QIODevice::WriteOnly));
        QVERIFY(frame.save(&pngBuffer, "PNG"));
        const QString pngPath = directory.filePath(QStringLiteral("frame.png"));
        QFile pngFile(pngPath);
        QVERIFY(pngFile.open(QIODevice::WriteOnly));
        QCOMPARE(pngFile.write(pngBytes), qint64(pngBytes.size()));
        pngFile.close();

        const QString fakeFfmpeg = binDirectory + QStringLiteral("/ffmpeg");
        QVERIFY(writeExecutable(fakeFfmpeg,
                                "#!/bin/sh\nsleep 0.3\ncat \"$MOCK_PREVIEW_PNG\"\n"));
        EnvironmentGuard pathGuard("PATH");
        EnvironmentGuard pngGuard("MOCK_PREVIEW_PNG");
        qputenv("PATH", binDirectory.toLocal8Bit() + ':' + qgetenv("PATH"));
        qputenv("MOCK_PREVIEW_PNG", pngPath.toLocal8Bit());

        const QString firstPath = directory.filePath(QStringLiteral("first clip.mp4"));
        const QString secondPath = directory.filePath(QStringLiteral("second clip.mp4"));
        QFile firstFile(firstPath);
        QVERIFY(firstFile.open(QIODevice::WriteOnly));
        firstFile.close();
        QFile secondFile(secondPath);
        QVERIFY(secondFile.open(QIODevice::WriteOnly));
        secondFile.close();

        NativePreviewReader reader;
        QSignalSpy ready(&reader, &NativePreviewReader::videoFrameReady);
        QVERIFY(ready.isValid());
        const QString staleId = reader.requestVideoFrame(firstPath, 5.0, 64);
        QVERIFY(!staleId.isEmpty());
        const QString activeId = reader.requestVideoFrame(secondPath, 5.0, 64);
        QVERIFY(!activeId.isEmpty());
        QVERIFY(activeId != staleId);

        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 5000);
        QCOMPARE(ready.first().at(0).toString(), activeId);
        QCOMPARE(ready.first().at(1).toString(), secondPath);
        const QVariantMap result = ready.first().at(3).toMap();
        const QString imageSource = result.value(QStringLiteral("imageSource")).toString();
        QVERIFY(imageSource.startsWith(QStringLiteral("data:image/png;base64,")));
        QVERIFY(result.value(QStringLiteral("error")).toString().isEmpty());
        QImage decodedFrame;
        QVERIFY(decodedFrame.loadFromData(QByteArray::fromBase64(imageSource.mid(22).toLatin1()), "PNG"));
        QCOMPARE(decodedFrame.size(), frame.size());
        QTest::qWait(350);
        QCOMPARE(ready.count(), 1);

        ready.clear();
        const QString cancelledId = reader.requestVideoFrame(firstPath, 5.0, 64);
        QVERIFY(!cancelledId.isEmpty());
        reader.cancelVideoFrame(cancelledId);
        QTest::qWait(400);
        QCOMPARE(ready.count(), 0);
    }

    void shellActionsAreSuppressedAndPathCopyPreservesShellQuoting() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString filePath = directory.filePath(QStringLiteral("item.txt"));
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("item"), qint64(4));
        file.close();

        NativeShell shell;
        QVERIFY(!shell.openFile(filePath));
        // The QML plugin has no QWidget chooser; the caller handles the false
        // result by forwarding to its host-side Quick dialog.
        QVERIFY(!shell.openWithDialog(filePath));
        QVERIFY(!shell.runDetachedShellCommand(QStringLiteral("true"), directory.path()));
        QVERIFY(!shell.runDetachedShellCommand(QString(), directory.path()));

        const QStringList paths{QStringLiteral("/tmp/a b"), QStringLiteral("/tmp/it's")};
        QVERIFY(shell.copyFilePaths(paths));
        QCOMPARE(QGuiApplication::clipboard()->text(), paths.join(QLatin1Char('\n')));

        QVERIFY(shell.copyShellQuoted({QStringLiteral("/tmp/a b's")}));
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("'/tmp/a b'\\''s'"));
    }

    void waveformDecodeIsAsyncAndCachesPeaks() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString binDirectory = directory.filePath(QStringLiteral("bin"));
        QVERIFY(QDir().mkpath(binDirectory));
        const QString fixturePath = directory.filePath(QStringLiteral("pcm.bin"));
        QFile fixture(fixturePath);
        QVERIFY(fixture.open(QIODevice::WriteOnly));
        QCOMPARE(fixture.write(pcmFixture()), qint64(pcmFixture().size()));
        fixture.close();
        const QString inputPath = directory.filePath(QStringLiteral("track.flac"));
        QFile input(inputPath);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("fixture");
        input.close();
        const QString countPath = directory.filePath(QStringLiteral("decode-count"));
        const QString fakeFfmpeg = binDirectory + QStringLiteral("/ffmpeg");
        const QByteArray script = QStringLiteral("#!/bin/sh\nprintf x >> '%1'\ncat '%2'\n")
                                      .arg(countPath, fixturePath).toUtf8();
        QVERIFY(writeExecutable(fakeFfmpeg, script));

        EnvironmentGuard pathGuard("PATH");
        qputenv("PATH", (binDirectory.toLocal8Bit() + ':' + qgetenv("PATH")));

        NativeWaveform waveform;
        waveform.setCacheDirectoryForTesting(directory.filePath(QStringLiteral("cache")));
        QSignalSpy ready(&waveform, &NativeWaveform::peaksReady);
        QVERIFY(ready.isValid());
        const QString firstId = waveform.requestPeaks(QUrl::fromLocalFile(inputPath).toString(), 4);
        QVERIFY(!firstId.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 5000);
        QCOMPARE(ready.first().at(0).toString(), firstId);
        QCOMPARE(ready.first().at(1).toString(), QUrl::fromLocalFile(inputPath).toString());
        const QVariantList peaks = ready.first().at(2).toList();
        const QVariantList rms = ready.first().at(3).toList();
        QCOMPARE(peaks.size(), 4);
        QCOMPARE(rms.size(), 4);
        QVERIFY(std::abs(peaks.at(0).toDouble() - 0.85) < 0.01);
        QVERIFY(std::abs(peaks.at(1).toDouble() - 0.85) < 0.01);
        QVERIFY(std::abs(peaks.at(2).toDouble() - 0.04) < 0.001);
        QCOMPARE(peaks.at(3).toDouble(), 1.0);
        QVERIFY(std::abs(rms.at(0).toDouble() - 0.5) < 0.001);
        QVERIFY(std::abs(rms.at(1).toDouble() - 0.5) < 0.001);
        QCOMPARE(rms.at(2).toDouble(), 0.0);
        QVERIFY(std::abs(rms.at(3).toDouble() - 32767.0 / 32768.0) < 0.001);
        QCOMPARE(ready.first().at(4).toString(), QString());

        const QString secondId = waveform.requestPeaks(inputPath, 4);
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, 5000);
        QCOMPARE(ready.last().at(0).toString(), secondId);
        QFile decodeCount(countPath);
        QVERIFY(decodeCount.open(QIODevice::ReadOnly));
        QCOMPARE(decodeCount.readAll().size(), 1);
    }

    void waveformRequestCanBeCancelled() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString binDirectory = directory.filePath(QStringLiteral("bin"));
        QVERIFY(QDir().mkpath(binDirectory));
        const QString inputPath = directory.filePath(QStringLiteral("track.flac"));
        QFile input(inputPath);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write("fixture");
        input.close();
        const QString fakeFfmpeg = binDirectory + QStringLiteral("/ffmpeg");
        QVERIFY(writeExecutable(fakeFfmpeg, "#!/bin/sh\nsleep 2\nprintf '\\001\\000'\n"));

        EnvironmentGuard pathGuard("PATH");
        qputenv("PATH", (binDirectory.toLocal8Bit() + ':' + qgetenv("PATH")));
        NativeWaveform waveform;
        waveform.setCacheDirectoryForTesting(directory.filePath(QStringLiteral("cache")));
        QSignalSpy ready(&waveform, &NativeWaveform::peaksReady);
        const QString requestId = waveform.requestPeaks(inputPath, 3);
        waveform.cancel(requestId);
        QTest::qWait(300);
        QCOMPARE(ready.count(), 0);
    }

    void nativeServicesAreRegisteredAsQmlSingletons() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(QDir().mkpath(directory.filePath(QStringLiteral("child"))));
        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(WATCHERS_NATIVE_QML_IMPORT_PATH));
        engine.rootContext()->setContextProperty(QStringLiteral("testDirectory"), directory.path());
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQml
            import QtQuick
            import Watchers.Native 1.0
            QtObject {
                property bool directoryValid: NativeShell.validatePath(testDirectory, "directory").valid
                property var entries: NativeShell.listDirectory(testDirectory)
                property bool clipboardAvailable: typeof NativeClipboard.copyText === "function"
                    && typeof NativeClipboard.copyBytes === "function"
                property bool shellActionsAvailable: typeof NativeShell.openFile === "function"
                    && typeof NativeShell.openWithDialog === "function"
                    && typeof NativeShell.runDetachedShellCommand === "function"
                    && typeof NativeShell.copyShellQuoted === "function"
                    && typeof NativeShell.copyFilePaths === "function"
                property bool settingsAvailable: typeof NativeSettings.loadState === "function"
                property bool waveformAvailable: typeof NativeWaveform.requestPeaks === "function"
            }
        )", QUrl(QStringLiteral("inline:bridge-test.qml")));
        QTRY_VERIFY_WITH_TIMEOUT(component.status() != QQmlComponent::Loading, 5000);
        QVERIFY2(component.status() == QQmlComponent::Ready, qPrintable(component.errorString()));
        QObject *object = component.create();
        QVERIFY2(object, qPrintable(component.errorString()));
        QVERIFY(object->property("directoryValid").toBool());
        QCOMPARE(object->property("entries").toList().size(), 1);
        QVERIFY(object->property("clipboardAvailable").toBool());
        QVERIFY(object->property("shellActionsAvailable").toBool());
        QVERIFY(object->property("settingsAvailable").toBool());
        QVERIFY(object->property("waveformAvailable").toBool());
        delete object;

        QQmlComponent previewComponent(&engine);
        previewComponent.setData(R"(
            import Watchers.Native 1.0
            NativePreviewReader { }
        )", QUrl(QStringLiteral("inline:native-preview-reader.qml")));
        QTRY_VERIFY_WITH_TIMEOUT(previewComponent.status() != QQmlComponent::Loading, 5000);
        QVERIFY2(previewComponent.status() == QQmlComponent::Ready,
                 qPrintable(previewComponent.errorString()));
        QObject *previewReader = previewComponent.create();
        QVERIFY2(previewReader, qPrintable(previewComponent.errorString()));
        QVERIFY(previewReader->metaObject()->indexOfMethod("readTextFile(QString,int)") >= 0);
        QVERIFY(previewReader->metaObject()->indexOfMethod("requestVideoFrame(QString,double,int)") >= 0);
        QVERIFY(previewReader->metaObject()->indexOfMethod("cancelVideoFrame(QString)") >= 0);
        delete previewReader;
    }
};

QTEST_MAIN(NativeBridgeTest)
#include "tst_native_bridge.moc"
