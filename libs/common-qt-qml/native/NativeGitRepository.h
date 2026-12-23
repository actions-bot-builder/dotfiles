#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVariantMap>

#include <common-qt/git_repository.h>

class NativeGitRepository : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeGitRepository)
    Q_PROPERTY(QString workingDirectory READ workingDirectory WRITE setWorkingDirectory NOTIFY workingDirectoryChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(int pendingRequests READ pendingRequests NOTIFY pendingRequestsChanged)

public:
    explicit NativeGitRepository(QObject *parent = nullptr);
    ~NativeGitRepository() override = default;

    QString workingDirectory() const;
    void setWorkingDirectory(const QString &directory);
    QString lastError() const;
    int pendingRequests() const;

    Q_INVOKABLE QVariantMap run(const QStringList &arguments, int timeoutMs = 60000);
    Q_INVOKABLE bool isRepository() const;
    Q_INVOKABLE bool hasRemote(const QString &remote = QStringLiteral("origin")) const;
    Q_INVOKABLE QString headRevision();
    Q_INVOKABLE QVariantMap pullRebase(int timeoutMs = 60000);
    Q_INVOKABLE QVariantMap push(int timeoutMs = 60000);
    Q_INVOKABLE QVariantMap add(const QStringList &relativePaths);
    Q_INVOKABLE QVariantMap commit(const QStringList &relativePaths, const QString &message);

    // Git calls can block while waiting on hooks or the network. The async
    // entry points keep long operations off the QML engine's GUI thread.
    Q_INVOKABLE int runAsync(const QStringList &arguments, int timeoutMs = 60000);
    Q_INVOKABLE int pullRebaseAsync(int timeoutMs = 60000);
    Q_INVOKABLE int pushAsync(int timeoutMs = 60000);
    Q_INVOKABLE int addAsync(const QStringList &relativePaths);
    Q_INVOKABLE int commitAsync(const QStringList &relativePaths, const QString &message);

signals:
    void workingDirectoryChanged();
    void lastErrorChanged();
    void pendingRequestsChanged();
    void commandFinished(int requestId, const QVariantMap &result);

private:
    static QVariantMap resultMap(const CommonUi::GitResult &result);
    void setLastError(const QString &error);
    QVariantMap execute(const QStringList &arguments, int timeoutMs);
    int executeAsync(const QStringList &arguments, int timeoutMs);

    QString m_workingDirectory;
    QString m_lastError;
    QSet<int> m_pendingIds;
    int m_nextRequestId = 1;
};
