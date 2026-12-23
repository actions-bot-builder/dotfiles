#include "NativeGitRepository.h"

#include <QFutureWatcher>

#include <QtConcurrent/QtConcurrentRun>

NativeGitRepository::NativeGitRepository(QObject *parent)
    : QObject(parent) {}

QString NativeGitRepository::workingDirectory() const {
    return m_workingDirectory;
}

void NativeGitRepository::setWorkingDirectory(const QString &directory) {
    if (m_workingDirectory == directory) {
        return;
    }
    m_workingDirectory = directory;
    emit workingDirectoryChanged();
}

QString NativeGitRepository::lastError() const {
    return m_lastError;
}

int NativeGitRepository::pendingRequests() const {
    return m_pendingIds.size();
}

QVariantMap NativeGitRepository::run(const QStringList &arguments, int timeoutMs) {
    return execute(arguments, timeoutMs);
}

bool NativeGitRepository::isRepository() const {
    return CommonUi::GitRepository(m_workingDirectory).isRepository();
}

bool NativeGitRepository::hasRemote(const QString &remote) const {
    return CommonUi::GitRepository(m_workingDirectory).hasRemote(remote);
}

QString NativeGitRepository::headRevision() {
    QString error;
    const QString revision = CommonUi::GitRepository(m_workingDirectory).headRevision(&error);
    setLastError(error);
    return revision;
}

QVariantMap NativeGitRepository::pullRebase(int timeoutMs) {
    const auto result = CommonUi::GitRepository(m_workingDirectory).pullRebase(timeoutMs);
    QVariantMap map = resultMap(result);
    setLastError(result.error);
    return map;
}

QVariantMap NativeGitRepository::push(int timeoutMs) {
    const auto result = CommonUi::GitRepository(m_workingDirectory).push(timeoutMs);
    QVariantMap map = resultMap(result);
    setLastError(result.error);
    return map;
}

QVariantMap NativeGitRepository::add(const QStringList &relativePaths) {
    const auto result = CommonUi::GitRepository(m_workingDirectory).add(relativePaths);
    QVariantMap map = resultMap(result);
    setLastError(result.error);
    return map;
}

QVariantMap NativeGitRepository::commit(const QStringList &relativePaths,
                                        const QString &message) {
    const auto result = CommonUi::GitRepository(m_workingDirectory).commit(relativePaths, message);
    QVariantMap map = resultMap(result);
    setLastError(result.error);
    return map;
}

int NativeGitRepository::runAsync(const QStringList &arguments, int timeoutMs) {
    return executeAsync(arguments, timeoutMs);
}

int NativeGitRepository::pullRebaseAsync(int timeoutMs) {
    return executeAsync({QStringLiteral("pull"), QStringLiteral("--rebase"),
                         QStringLiteral("--autostash")}, timeoutMs);
}

int NativeGitRepository::pushAsync(int timeoutMs) {
    return executeAsync({QStringLiteral("push")}, timeoutMs);
}

int NativeGitRepository::addAsync(const QStringList &relativePaths) {
    QStringList arguments{QStringLiteral("add"), QStringLiteral("--")};
    arguments.append(relativePaths);
    return executeAsync(arguments, 60000);
}

int NativeGitRepository::commitAsync(const QStringList &relativePaths,
                                     const QString &message) {
    QStringList arguments{QStringLiteral("commit"), QStringLiteral("-m"), message,
                          QStringLiteral("--")};
    arguments.append(relativePaths);
    return executeAsync(arguments, 60000);
}

QVariantMap NativeGitRepository::resultMap(const CommonUi::GitResult &result) {
    return {
        {QStringLiteral("started"), result.started},
        {QStringLiteral("exitCode"), result.exitCode},
        {QStringLiteral("output"), result.output},
        {QStringLiteral("error"), result.error},
        {QStringLiteral("succeeded"), result.succeeded()},
    };
}

void NativeGitRepository::setLastError(const QString &error) {
    if (m_lastError == error) {
        return;
    }
    m_lastError = error;
    emit lastErrorChanged();
}

QVariantMap NativeGitRepository::execute(const QStringList &arguments, int timeoutMs) {
    const auto result = CommonUi::GitRepository(m_workingDirectory).run(arguments, timeoutMs);
    QVariantMap map = resultMap(result);
    setLastError(result.error);
    return map;
}

int NativeGitRepository::executeAsync(const QStringList &arguments, int timeoutMs) {
    const int requestId = m_nextRequestId++;
    m_pendingIds.insert(requestId);
    emit pendingRequestsChanged();

    const QString directory = m_workingDirectory;
    auto *watcher = new QFutureWatcher<QVariantMap>(this);
    connect(watcher, &QFutureWatcher<QVariantMap>::finished, this,
            [this, watcher, requestId]() {
        const QVariantMap map = watcher->result();
        watcher->deleteLater();
        m_pendingIds.remove(requestId);
        setLastError(map.value(QStringLiteral("error")).toString());
        emit commandFinished(requestId, map);
        emit pendingRequestsChanged();
    });
    watcher->setFuture(QtConcurrent::run([directory, arguments, timeoutMs]() {
        const auto result = CommonUi::GitRepository(directory).run(arguments, timeoutMs);
        return NativeGitRepository::resultMap(result);
    }));
    return requestId;
}
