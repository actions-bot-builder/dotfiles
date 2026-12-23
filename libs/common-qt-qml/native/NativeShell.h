#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include "NativeClipboard.h"

#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

class NativeShell final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeShell)
    QML_SINGLETON

public:
    explicit NativeShell(QObject *parent = nullptr);

    Q_INVOKABLE QString environmentVariable(const QString &name) const;
    Q_INVOKABLE QStringList completePath(const QString &prefix) const;
    Q_INVOKABLE QVariantMap validatePath(const QString &path, const QString &kind = QStringLiteral("file")) const;
    Q_INVOKABLE QVariantList listDirectory(const QString &path) const;

    Q_INVOKABLE bool openFile(const QString &path) const;
    Q_INVOKABLE bool openWithDialog(const QString &path) const;
    Q_INVOKABLE QVariantList openWithApplications(const QString &path) const;
    Q_INVOKABLE bool openWithApplication(const QString &path, const QString &desktopId) const;
    Q_INVOKABLE void openUrlInBrowser(const QString &url,
                                      const QString &preferredBrowser = QString()) const;
    Q_INVOKABLE void revealInFileManager(const QString &path) const;
    Q_INVOKABLE bool openFolderInFileManager(const QString &path) const;
    Q_INVOKABLE bool openTerminal(const QString &workingDirectory = QString(), const QString &command = QString()) const;
    Q_INVOKABLE bool runDetachedShellCommand(const QString &command,
                                             const QString &workingDirectory = QString()) const;
    Q_INVOKABLE bool copyShellQuoted(const QStringList &paths);
    Q_INVOKABLE bool copyFilePaths(const QStringList &paths);
    Q_INVOKABLE QVariantMap moveToTrash(const QStringList &paths) const;

    using ProcessStarter = std::function<bool(const QString &, const QStringList &, const QString &)>;
    void setApplicationsDirectoriesForTesting(const QStringList &directories);
    void setProcessStarterForTesting(ProcessStarter starter);

private:
    QStringList applicationsDirectories() const;
    NativeClipboard m_clipboard;
    QStringList m_applicationsDirectoriesForTesting;
    ProcessStarter m_processStarterForTesting;
};
