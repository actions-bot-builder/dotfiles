#include "WatcherData.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <limits>

#include <unistd.h>

namespace {
constexpr auto busName = "org.dotfiles.Watchers";
constexpr auto objectPath = "/org/dotfiles/Watchers/Plasmoids";
constexpr auto interfaceName = "org.dotfiles.Watchers.Plasmoids";
constexpr qint64 staleAfterMs = 90000;
constexpr int requestRetentionMs = 120000;

bool hasUnsafePermissions(const QFileInfo &info) {
    const auto permissions = info.permissions();
    return permissions.testFlag(QFile::ReadGroup) || permissions.testFlag(QFile::WriteGroup)
        || permissions.testFlag(QFile::ExeGroup) || permissions.testFlag(QFile::ReadOther)
        || permissions.testFlag(QFile::WriteOther) || permissions.testFlag(QFile::ExeOther);
}

bool hasGroupOrOtherWritePermissions(const QFileInfo &info) {
    const auto permissions = info.permissions();
    return permissions.testFlag(QFile::WriteGroup) || permissions.testFlag(QFile::WriteOther);
}

bool validSource(const QString &source) {
    static const QRegularExpression expression(QStringLiteral("^[a-z0-9-]+$"));
    return expression.match(source).hasMatch();
}

QString defaultRuntimeDirectory() {
    return QDir::temp().filePath(QStringLiteral("watchers-%1").arg(::getuid()));
}
} // namespace

WatcherData::WatcherData(QObject *parent)
    : QObject(parent) {
    m_reloadTimer.setSingleShot(true);
    m_reloadTimer.setInterval(40);
    connect(&m_reloadTimer, &QTimer::timeout, this, &WatcherData::reload);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_reloadTimer.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_reloadTimer.start(); });
    connect(&m_freshnessTimer, &QTimer::timeout, this, &WatcherData::refreshFreshness);
    m_freshnessTimer.setSingleShot(true);
    QDBusConnection::sessionBus().connect(
        QString::fromLatin1(busName), QString::fromLatin1(objectPath),
        QString::fromLatin1(interfaceName), QStringLiteral("RequestCompleted"),
        this, SLOT(onRequestCompleted(QString,bool,QString)));
}

QString WatcherData::source() const { return m_source; }
void WatcherData::setSource(const QString &source) {
    if (m_source == source) return;
    if (!source.isEmpty() && !validSource(source)) {
        m_error = QStringLiteral("Invalid watcher data source name");
        emit stateChanged();
        return;
    }
    m_source = source;
    m_loaded = false;
    m_data.clear();
    m_error.clear();
    m_generation = 0;
    m_updatedAt = 0;
    emit sourceChanged();
    emit dataChanged();
    ensureWatches();
    reload();
}

QString WatcherData::runtimeDirectory() const { return m_runtimeDirectory; }
void WatcherData::setRuntimeDirectory(const QString &directory) {
    const QString normalized = directory.isEmpty() ? QString() : QDir::cleanPath(directory);
    if (m_runtimeDirectory == normalized) return;
    m_runtimeDirectory = normalized;
    m_loaded = false;
    m_data.clear();
    m_error.clear();
    m_generation = 0;
    m_updatedAt = 0;
    m_heartbeatAt = 0;
    m_available = false;
    m_stale = true;
    m_freshnessTimer.stop();
    emit runtimeDirectoryChanged();
    emit dataChanged();
    emit stateChanged();
    ensureWatches();
    reload();
}

bool WatcherData::requireHeartbeat() const { return m_requireHeartbeat; }
void WatcherData::setRequiresHeartbeat(bool required) {
    if (m_requireHeartbeat == required) return;
    m_requireHeartbeat = required;
    emit heartbeatRequirementChanged();
    ensureWatches();
    reload();
}

bool WatcherData::allowSharedDirectory() const { return m_allowSharedDirectory; }
void WatcherData::setAllowSharedDirectory(bool allow) {
    if (m_allowSharedDirectory == allow) return;
    m_allowSharedDirectory = allow;
    emit directoryPolicyChanged();
    ensureWatches();
    reload();
}

QVariantMap WatcherData::data() const { return m_data; }
bool WatcherData::loaded() const { return m_loaded; }
bool WatcherData::available() const { return m_available; }
bool WatcherData::stale() const { return m_stale; }
QString WatcherData::error() const { return m_error; }
qulonglong WatcherData::generation() const { return m_generation; }
qulonglong WatcherData::updatedAt() const { return m_updatedAt; }

QString WatcherData::directoryPath() const {
    return m_runtimeDirectory.isEmpty() ? defaultRuntimeDirectory() : m_runtimeDirectory;
}

QString WatcherData::sourcePath() const {
    return QDir(directoryPath()).filePath(m_source + QStringLiteral(".json"));
}

void WatcherData::ensureWatches() {
    const QString directory = directoryPath();
    const QString source = sourcePath();
    const QString status = QDir(directory).filePath(QStringLiteral("status.json"));
    const QString parent = QFileInfo(directory).absolutePath();
    const QStringList desired{directory, parent, source, status};
    for (const QString &path : m_watcher.files() + m_watcher.directories()) {
        if (!desired.contains(path)) m_watcher.removePath(path);
    }
    for (const QString &path : desired) {
        if (QFileInfo::exists(path) && !m_watcher.files().contains(path) && !m_watcher.directories().contains(path)) {
            m_watcher.addPath(path);
        }
    }
}

bool WatcherData::parseEnvelope(const QByteArray &bytes, QVariantMap *envelope, QString *error) const {
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        *error = QStringLiteral("Invalid watcher JSON: %1").arg(parseError.errorString());
        return false;
    }
    const QJsonObject object = document.object();
    if (object.value(QStringLiteral("schema_version")).toInt(-1) != 1) {
        *error = QStringLiteral("Unsupported watcher data schema version");
        return false;
    }
    const QString status = object.value(QStringLiteral("status")).toString();
    if (status != QStringLiteral("initializing") && status != QStringLiteral("ok")
        && status != QStringLiteral("degraded") && status != QStringLiteral("error")
        && status != QStringLiteral("disabled")) {
        *error = QStringLiteral("Malformed watcher envelope: unsupported status");
        return false;
    }
    if (!object.value(QStringLiteral("generation")).isDouble()
        || !object.value(QStringLiteral("updated_at_ms")).isDouble()
        || !object.value(QStringLiteral("data")).isObject()
        || (!object.value(QStringLiteral("error")).isNull()
            && !object.value(QStringLiteral("error")).isString())) {
        *error = QStringLiteral("Malformed watcher envelope: expected generation, timestamp and object data");
        return false;
    }
    *envelope = object.toVariantMap();
    return true;
}

void WatcherData::reload() {
    ensureWatches();
    const QFileInfo directoryInfo(directoryPath());
    const bool unsafeDirectory = directoryInfo.isSymLink()
        || (m_allowSharedDirectory ? hasGroupOrOtherWritePermissions(directoryInfo)
                                   : hasUnsafePermissions(directoryInfo));
    if (!directoryInfo.exists() || !directoryInfo.isDir()
        || directoryInfo.ownerId() != static_cast<uint>(::getuid())
        || unsafeDirectory) {
        m_heartbeatAt = 0;
        m_freshnessTimer.stop();
        m_available = false;
        m_stale = true;
        m_error = QStringLiteral("Watcher data directory is missing, unsafe or has invalid permissions");
        emit stateChanged();
        return;
    }

    m_heartbeatAt = 0;
    if (m_requireHeartbeat) {
        const QString statusPath = QDir(directoryPath()).filePath(QStringLiteral("status.json"));
        const QFileInfo statusInfo(statusPath);
        if (statusInfo.isSymLink() || (statusInfo.exists()
            && (!statusInfo.isFile() || statusInfo.ownerId() != static_cast<uint>(::getuid())
                || hasUnsafePermissions(statusInfo)))) {
            refreshFreshness();
            m_error = QStringLiteral("Watcher status path is unsafe or has invalid permissions");
            emit stateChanged();
            return;
        }
        QFile statusFile(statusPath);
        if (statusFile.open(QIODevice::ReadOnly)) {
            QVariantMap statusEnvelope;
            QString statusError;
            if (parseEnvelope(statusFile.readAll(), &statusEnvelope, &statusError)) {
                m_heartbeatAt = statusEnvelope.value(QStringLiteral("updated_at_ms")).toULongLong();
            }
        }
        refreshFreshness();
    } else {
        m_freshnessTimer.stop();
        m_available = false;
        m_stale = true;
    }

    if (!validSource(m_source)) {
        m_error = m_source.isEmpty() ? QStringLiteral("No watcher data source selected") : QStringLiteral("Invalid watcher data source name");
        emit stateChanged();
        return;
    }

    const QFileInfo sourceInfo(sourcePath());
    if (sourceInfo.isSymLink() || (sourceInfo.exists()
        && (!sourceInfo.isFile() || sourceInfo.ownerId() != static_cast<uint>(::getuid())
            || hasUnsafePermissions(sourceInfo)))) {
        m_error = QStringLiteral("Watcher export path is unsafe or has invalid permissions");
        emit stateChanged();
        return;
    }
    QFile file(sourcePath());
    if (!file.open(QIODevice::ReadOnly)) {
        m_error = QFileInfo::exists(sourcePath())
            ? QStringLiteral("Could not read watcher data: %1").arg(file.errorString())
            : QStringLiteral("Watcher data file is missing: %1").arg(QFileInfo(sourcePath()).fileName());
        emit stateChanged();
        return;
    }
    QVariantMap envelope;
    QString parseError;
    if (!parseEnvelope(file.readAll(), &envelope, &parseError)) {
        m_error = parseError;
        emit stateChanged();
        return;
    }

    const QVariantMap nextData = envelope.value(QStringLiteral("data")).toMap();
    const qulonglong nextGeneration = envelope.value(QStringLiteral("generation")).toULongLong();
    const qulonglong nextUpdated = envelope.value(QStringLiteral("last_success_at_ms")).toULongLong();
    const QString status = envelope.value(QStringLiteral("status")).toString();
    const QString dataError = envelope.value(QStringLiteral("error")).toString();
    if (status == QStringLiteral("initializing")) {
        m_loaded = false;
        m_generation = nextGeneration;
        m_updatedAt = 0;
        if (!m_requireHeartbeat) {
            m_available = false;
            m_stale = true;
            m_error.clear();
        } else if (!m_stale) {
            m_error.clear();
        }
        ensureWatches();
        emit stateChanged();
        return;
    }
    if (!m_requireHeartbeat) {
        m_available = true;
        m_stale = false;
    }
    if (!m_loaded || m_data != nextData) {
        m_data = nextData;
        emit dataChanged();
    }
    m_loaded = true;
    m_generation = nextGeneration;
    m_updatedAt = nextUpdated;
    if (status == QStringLiteral("error") || status == QStringLiteral("degraded")) {
        m_error = dataError.isEmpty() ? QStringLiteral("Watcher reported a collection error") : dataError;
    } else if (!m_stale) {
        m_error.clear();
    }
    ensureWatches();
    emit stateChanged();
}

void WatcherData::refreshFreshness() {
    const qulonglong now = static_cast<qulonglong>(QDateTime::currentMSecsSinceEpoch());
    const bool nextStale = m_heartbeatAt == 0 || now > m_heartbeatAt + staleAfterMs;
    const bool nextAvailable = !nextStale;
    if (nextStale) {
        m_freshnessTimer.stop();
    } else {
        const auto remaining = static_cast<int>(std::min<qulonglong>(
            m_heartbeatAt + staleAfterMs - now, static_cast<qulonglong>(std::numeric_limits<int>::max())));
        m_freshnessTimer.start(std::max(1, remaining));
    }
    if (m_stale != nextStale || m_available != nextAvailable) {
        m_stale = nextStale;
        m_available = nextAvailable;
        if (m_stale) m_error = QStringLiteral("Watchers service is unavailable or stale");
        else if (m_error == QStringLiteral("Watchers service is unavailable or stale")) m_error.clear();
        emit stateChanged();
    }
}

void WatcherData::request(const QString &method, const QVariantList &arguments, const QString &token) {
    submitMethod(method, arguments, token, true);
}

void WatcherData::refresh() { reload(); }

void WatcherData::renewSubscription(const QString &consumerId) {
    submitMethod(QStringLiteral("RenewSubscription"), {consumerId}, QString(), false);
}

void WatcherData::unsubscribePss(const QString &consumerId) {
    submitMethod(QStringLiteral("UnsubscribePss"), {consumerId}, QString(), false);
}

void WatcherData::copyText(const QString &text) {
    if (auto *clipboard = QGuiApplication::clipboard()) clipboard->setText(text);
}

void WatcherData::submitMethod(
    const QString &method, const QVariantList &arguments, const QString &token, bool tracked) {
    static const QStringList allowed{
        QStringLiteral("RefreshDiskUsage"), QStringLiteral("RefreshSmart"),
        QStringLiteral("RefreshDevices"), QStringLiteral("RequestPssSnapshot"),
        QStringLiteral("SubscribePss"), QStringLiteral("RenewSubscription"),
        QStringLiteral("UnsubscribePss"), QStringLiteral("MountDevice"),
        QStringLiteral("UnmountDevice"), QStringLiteral("GetStatus")};
    if (!allowed.contains(method)) {
        if (tracked) finishRequest(token, false, QStringLiteral("Unsupported watcher action"));
        return;
    }
    QDBusMessage message = QDBusMessage::createMethodCall(
        QString::fromLatin1(busName), QString::fromLatin1(objectPath),
        QString::fromLatin1(interfaceName), method);
    for (const QVariant &argument : arguments) message << argument;
    if (tracked) ++m_pendingTrackedReplies;
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message, 5000), this);
    watcher->setProperty("watcherToken", token);
    watcher->setProperty("watcherTracked", tracked);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *call) {
        const QString requestToken = call->property("watcherToken").toString();
        const bool trackedRequest = call->property("watcherTracked").toBool();
        if (!trackedRequest) {
            call->deleteLater();
            return;
        }
        --m_pendingTrackedReplies;
        QDBusPendingReply<QString> reply = *call;
        if (reply.isError()) {
            if (m_pendingTrackedReplies == 0) m_earlyCompletions.clear();
            call->deleteLater();
            finishRequest(requestToken, false, reply.error().message());
            return;
        }
        const QString requestId = reply.value();
        if (requestId.isEmpty()) {
            if (m_pendingTrackedReplies == 0) m_earlyCompletions.clear();
            call->deleteLater();
            finishRequest(requestToken, false, QStringLiteral("Watcher did not return a request id"));
            return;
        }
        const auto early = m_earlyCompletions.constFind(requestId);
        if (early != m_earlyCompletions.cend()) {
            const auto completion = early.value();
            m_earlyCompletions.remove(requestId);
            if (m_pendingTrackedReplies == 0) m_earlyCompletions.clear();
            call->deleteLater();
            finishRequest(requestToken, completion.first, completion.second);
            return;
        }
        if (m_pendingTrackedReplies == 0) m_earlyCompletions.clear();
        m_requestTokens.insert(requestId, requestToken);
        QTimer::singleShot(requestRetentionMs, this, [this, requestId, requestToken] {
            const auto pending = m_requestTokens.constFind(requestId);
            if (pending == m_requestTokens.cend() || pending.value() != requestToken) return;
            m_requestTokens.remove(requestId);
            finishRequest(requestToken, false, QStringLiteral("Watcher request timed out"));
        });
        call->deleteLater();
    });
}

void WatcherData::onRequestCompleted(const QString &requestId, bool success, const QString &error) {
    const auto pending = m_requestTokens.constFind(requestId);
    if (pending == m_requestTokens.cend()) {
        // Completion signals are broadcast to every WatcherData instance.
        // Only retain unmatched completions while a tracked method reply is pending.
        if (m_pendingTrackedReplies > 0) {
            m_earlyCompletions.insert(requestId, qMakePair(success, error));
        }
        return;
    }
    const auto token = pending.value();
    m_requestTokens.remove(requestId);
    finishRequest(token, success, error);
}

void WatcherData::finishRequest(const QString &token, bool success, const QString &error) {
    emit requestCompleted(token, success, error);
}
