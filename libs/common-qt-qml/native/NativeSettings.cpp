#include "NativeSettings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QLoggingCategory>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
Q_LOGGING_CATEGORY(logNativeSettings, "commonui.qml.settings")

constexpr int kNativeSettingsDataRevision = 1;

int storedDataRevision(const QJsonObject &root) {
    const QJsonValue value = root.value(QStringLiteral("data_revision"));
    if (value.isUndefined()) {
        return 0;
    }
    if (!value.isDouble()) {
        return std::numeric_limits<int>::max();
    }
    const double revision = value.toDouble();
    if (!std::isfinite(revision) || revision < 0 || std::floor(revision) != revision ||
        revision >= std::numeric_limits<int>::max()) {
        return std::numeric_limits<int>::max();
    }
    return static_cast<int>(revision);
}

bool writableRevision(const QJsonObject &root) {
    const int revision = storedDataRevision(root);
    if (revision > kNativeSettingsDataRevision) {
        qCWarning(logNativeSettings)
            << "Refusing to overwrite settings with newer data revision:" << revision;
        return false;
    }
    return true;
}

void stampDataRevision(QJsonObject *root) {
    root->insert(QStringLiteral("data_revision"), kNativeSettingsDataRevision);
}

QString cleanKey(const QString &key) {
    const QString result = key.trimmed();
    if (result.isEmpty() || result.size() > 256) {
        return {};
    }
    return result;
}

QString cleanAppName(const QString &appName) {
    const QString result = appName.trimmed();
    if (result.isEmpty() || result == QStringLiteral(".") || result == QStringLiteral("..") ||
        result.contains(QLatin1Char('/')) || result.contains(QLatin1Char('\\')) ||
        result.size() > 128) {
        return {};
    }
    return result;
}

int clampUiScalePercent(int percent) {
    return std::clamp(percent, 75, 300);
}

QJsonObject readStore(const QString &path, bool *ok) {
    *ok = true;
    QFile file(path);
    if (!file.exists()) {
        return {};
    }
    if (!file.open(QIODevice::ReadOnly)) {
        *ok = false;
        return {};
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        *ok = false;
        return {};
    }
    return document.object();
}

} // namespace

NativeSettings::NativeSettings(QObject *parent) : QObject(parent) {}

QVariantMap NativeSettings::loadState(const QString &key) const {
    const QString stableKey = cleanKey(key);
    if (stableKey.isEmpty()) {
        return {};
    }

    const QString path = stateFilePath();
    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(1000)) {
        qCWarning(logNativeSettings) << "Could not lock settings file for read:" << path;
        return {};
    }

    bool ok = false;
    const QJsonObject root = readStore(path, &ok);
    if (!ok) {
        qCWarning(logNativeSettings) << "Ignoring unreadable or malformed settings file:" << path;
        return {};
    }
    const QJsonValue value = root.value(stableKey);
    return value.isObject() ? value.toObject().toVariantMap() : QVariantMap{};
}

bool NativeSettings::saveState(const QString &key, const QVariantMap &state) {
    const QString stableKey = cleanKey(key);
    if (stableKey.isEmpty()) {
        return false;
    }

    const QString path = stateFilePath();
    const QFileInfo fileInfo(path);
    if (!QDir().mkpath(fileInfo.absolutePath())) {
        qCWarning(logNativeSettings) << "Could not create settings directory:" << fileInfo.absolutePath();
        return false;
    }

    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(1000)) {
        qCWarning(logNativeSettings) << "Could not lock settings file for write:" << path;
        return false;
    }

    bool ok = false;
    QJsonObject root = readStore(path, &ok);
    if (!ok) {
        qCWarning(logNativeSettings) << "Refusing to overwrite unreadable or malformed settings file:" << path;
        return false;
    }
    if (!writableRevision(root)) {
        return false;
    }
    QJsonObject storedState = root.value(stableKey).toObject();
    const QJsonObject updatedState = QJsonObject::fromVariantMap(state);
    for (auto it = updatedState.constBegin(); it != updatedState.constEnd(); ++it) {
        storedState.insert(it.key(), it.value());
    }
    root.insert(stableKey, storedState);
    stampDataRevision(&root);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qCWarning(logNativeSettings) << "Could not open settings file:" << path << file.errorString();
        return false;
    }
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size() ||
        !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
        !file.commit()) {
        qCWarning(logNativeSettings) << "Could not atomically save settings file:" << path << file.errorString();
        return false;
    }
    return true;
}

bool NativeSettings::clearState(const QString &key) {
    const QString stableKey = cleanKey(key);
    if (stableKey.isEmpty()) {
        return false;
    }

    const QString path = stateFilePath();
    const QFileInfo fileInfo(path);
    if (!QDir().mkpath(fileInfo.absolutePath())) {
        qCWarning(logNativeSettings) << "Could not create settings directory for clear:" << fileInfo.absolutePath();
        return false;
    }

    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(1000)) {
        qCWarning(logNativeSettings) << "Could not lock settings file for clear:" << path;
        return false;
    }

    bool ok = false;
    QJsonObject root = readStore(path, &ok);
    if (!ok) {
        qCWarning(logNativeSettings) << "Refusing to overwrite unreadable or malformed settings file:" << path;
        return false;
    }
    if (!root.contains(stableKey)) {
        return true;
    }
    if (!writableRevision(root)) {
        return false;
    }
    root.remove(stableKey);
    stampDataRevision(&root);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qCWarning(logNativeSettings) << "Could not open settings file for clear:" << path << file.errorString();
        return false;
    }
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size() ||
        !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
        !file.commit()) {
        qCWarning(logNativeSettings) << "Could not atomically clear settings key:" << path << file.errorString();
        return false;
    }
    return true;
}

int NativeSettings::loadUiScalePercent(const QString &appName) const {
    const QString path = uiScaleConfigPath(appName);
    if (path.isEmpty()) {
        return 100;
    }

    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(1000)) {
        qCWarning(logNativeSettings) << "Could not lock UI scale settings for read:" << path;
        return 100;
    }

    bool ok = false;
    const QJsonObject root = readStore(path, &ok);
    if (!ok) {
        qCWarning(logNativeSettings) << "Ignoring unreadable or malformed UI scale settings:" << path;
        return 100;
    }
    return clampUiScalePercent(root.value(QStringLiteral("ui_scale")).toInt(100));
}

bool NativeSettings::saveUiScalePercent(const QString &appName, int percent) {
    const QString path = uiScaleConfigPath(appName);
    if (path.isEmpty()) {
        return false;
    }

    const QFileInfo fileInfo(path);
    if (!QDir().mkpath(fileInfo.absolutePath())) {
        qCWarning(logNativeSettings) << "Could not create UI scale settings directory:"
                                     << fileInfo.absolutePath();
        return false;
    }

    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(1000)) {
        qCWarning(logNativeSettings) << "Could not lock UI scale settings for write:" << path;
        return false;
    }

    bool ok = false;
    QJsonObject root = readStore(path, &ok);
    if (!ok) {
        qCWarning(logNativeSettings) << "Refusing to overwrite unreadable UI scale settings:" << path;
        return false;
    }
    if (!writableRevision(root)) {
        return false;
    }
    root.insert(QStringLiteral("ui_scale"), clampUiScalePercent(percent));
    stampDataRevision(&root);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qCWarning(logNativeSettings) << "Could not open UI scale settings:" << path << file.errorString();
        return false;
    }
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size() ||
        !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
        !file.commit()) {
        qCWarning(logNativeSettings) << "Could not atomically save UI scale settings:" << path
                                     << file.errorString();
        return false;
    }
    return true;
}

void NativeSettings::setFilePathForTesting(const QString &path) {
    m_testFilePath = path;
}

void NativeSettings::setConfigRootForTesting(const QString &path) {
    m_testConfigRoot = path;
}

QString NativeSettings::stateFilePath() const {
    if (!m_testFilePath.isEmpty()) {
        return m_testFilePath;
    }
    QString configDirectory = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    if (configDirectory.isEmpty()) {
        configDirectory = QDir::home().filePath(QStringLiteral(".config"));
    }
    return QDir(configDirectory).filePath(QStringLiteral("commonui/qml-state.json"));
}

QString NativeSettings::uiScaleConfigPath(const QString &appName) const {
    const QString safeAppName = cleanAppName(appName);
    if (safeAppName.isEmpty()) {
        return {};
    }

    QString configRoot = m_testConfigRoot;
    if (configRoot.isEmpty()) {
        configRoot = qEnvironmentVariable("XDG_CONFIG_HOME");
    }
    if (configRoot.isEmpty()) {
        configRoot = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    }
    if (configRoot.isEmpty()) {
        configRoot = QDir::home().filePath(QStringLiteral(".config"));
    }
    return QDir(configRoot).filePath(safeAppName + QStringLiteral("/ui.json"));
}
