#include "NativeJsonStore.h"

#include <common-qt/json_store.h>

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>

namespace {

QVariantMap result(const QString &path, bool ok, const QString &error = {}) {
    return {{QStringLiteral("ok"), ok},
            {QStringLiteral("path"), path},
            {QStringLiteral("error"), error}};
}

QJsonObject toJsonObject(const QVariantMap &value) {
    return QJsonObject::fromVariantMap(value);
}

QVariantMap toVariantMap(const QJsonObject &value) {
    return value.toVariantMap();
}

QString storeFailure(const QString &path, const QString &operation) {
    QString readError;
    CommonUi::JsonStore::readObject(path, &readError);
    if (!readError.isEmpty()) {
        return readError;
    }
    return QStringLiteral("Cannot %1 JSON object at %2").arg(operation, path);
}

}

NativeJsonStore::NativeJsonStore(QObject *parent) : QObject(parent) {}

QString NativeJsonStore::configDir(const QString &appName) const {
    return CommonUi::JsonStore::configDir(appName);
}

QString NativeJsonStore::dataDir(const QString &appName) const {
    return CommonUi::JsonStore::dataDir(appName);
}

QString NativeJsonStore::cacheDir(const QString &appName) const {
    return CommonUi::JsonStore::cacheDir(appName);
}

QString NativeJsonStore::configPath(const QString &appName, const QString &fileName) const {
    return CommonUi::JsonStore::configPath(appName, fileName);
}

QString NativeJsonStore::dataPath(const QString &appName, const QString &fileName) const {
    return CommonUi::JsonStore::dataPath(appName, fileName);
}

QString NativeJsonStore::cachePath(const QString &appName, const QString &fileName) const {
    return CommonUi::JsonStore::cachePath(appName, fileName);
}

QString NativeJsonStore::hostName() const {
    return CommonUi::JsonStore::hostName();
}

QString NativeJsonStore::hostConfigPath(const QString &appName, const QString &fileName) const {
    return CommonUi::JsonStore::hostConfigPath(appName, fileName);
}

QVariantMap NativeJsonStore::readObjectResult(const QString &path) {
    QString error;
    const QJsonObject object = CommonUi::JsonStore::readObject(path, &error);
    QVariantMap response = result(path, error.isEmpty(), error);
    response.insert(QStringLiteral("value"), toVariantMap(object));
    emit operationCompleted(response);
    if (!error.isEmpty()) {
        emit errorOccurred(path, error);
    }
    return response;
}

QVariantMap NativeJsonStore::readObject(const QString &path) const {
    return toVariantMap(CommonUi::JsonStore::read(path));
}

QVariantMap NativeJsonStore::writeObjectResult(const QString &path,
                                               const QVariantMap &value) {
    QString error;
    const bool ok = CommonUi::JsonStore::write(path, toJsonObject(value), &error);
    QVariantMap response = result(path, ok, error);
    if (ok) {
        response.insert(QStringLiteral("value"), value);
    }
    emit operationCompleted(response);
    if (!ok) {
        emit errorOccurred(path, error);
    }
    return response;
}

QVariantMap NativeJsonStore::updateObjectResult(const QString &path,
                                                const QVariantMap &patch,
                                                const QStringList &removeKeys) {
    const QJsonObject jsonPatch = toJsonObject(patch);
    const bool ok = CommonUi::JsonStore::update(path, [&jsonPatch, &removeKeys](QJsonObject &root) {
        for (const QString &key : removeKeys) {
            root.remove(key);
        }
        for (auto it = jsonPatch.constBegin(); it != jsonPatch.constEnd(); ++it) {
            root.insert(it.key(), it.value());
        }
    });
    const QString error = ok ? QString() : storeFailure(path, QStringLiteral("update"));
    QVariantMap response = result(path, ok, error);
    if (ok) {
        response.insert(QStringLiteral("value"), readObject(path));
    }
    emit operationCompleted(response);
    if (!ok) {
        emit errorOccurred(path, error);
    }
    return response;
}

QVariantMap NativeJsonStore::readArrayResult(const QString &path) {
    QString error;
    QFile file(path);
    QVariantList value;
    if (!file.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("Cannot read %1: %2").arg(path, file.errorString());
    } else {
        const QByteArray bytes = file.readAll();
        if (file.error() != QFileDevice::NoError) {
            error = QStringLiteral("Cannot read %1: %2").arg(path, file.errorString());
        } else {
            QJsonParseError parseError;
            const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
            if (parseError.error != QJsonParseError::NoError) {
                error = QStringLiteral("Invalid JSON in %1: %2")
                            .arg(path, parseError.errorString());
            } else if (!document.isArray()) {
                error = QStringLiteral("Expected a JSON array in %1").arg(path);
            } else {
                value = document.array().toVariantList();
            }
        }
    }

    QVariantMap response = result(path, error.isEmpty(), error);
    response.insert(QStringLiteral("value"), value);
    emit operationCompleted(response);
    if (!error.isEmpty()) {
        emit errorOccurred(path, error);
    }
    return response;
}

QVariantList NativeJsonStore::readArray(const QString &path) const {
    return CommonUi::JsonStore::readArray(path).toVariantList();
}

QVariantMap NativeJsonStore::writeArrayResult(const QString &path,
                                              const QVariantList &value) {
    const bool ok = CommonUi::JsonStore::writeArray(path, QJsonArray::fromVariantList(value));
    const QString error = ok ? QString() : QStringLiteral("Cannot write JSON array to %1").arg(path);
    QVariantMap response = result(path, ok, error);
    if (ok) {
        response.insert(QStringLiteral("value"), value);
    }
    emit operationCompleted(response);
    if (!ok) {
        emit errorOccurred(path, error);
    }
    return response;
}

QVariantMap NativeJsonStore::loadConfig(const QString &path,
                                        const QVariantMap &defaults) {
    const QFileInfo fileInfo(path);
    const bool exists = fileInfo.exists() || fileInfo.isSymLink();
    QString error;
    const QJsonObject stored = CommonUi::JsonStore::readObject(path, &error);
    const bool ok = error.isEmpty();

    QJsonObject merged = toJsonObject(defaults);
    for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
        merged.insert(it.key(), it.value());
    }

    QJsonObject baseline;
    // AppConfigBase keeps no baseline for a missing or empty document. A
    // nonempty loaded document captures the merged mapped state as its baseline.
    if (!stored.isEmpty()) {
        baseline = merged;
    }

    QVariantMap response = result(path, ok, error);
    response.insert(QStringLiteral("exists"), exists);
    response.insert(QStringLiteral("value"), toVariantMap(merged));
    response.insert(QStringLiteral("baseline"), toVariantMap(baseline));
    response.insert(QStringLiteral("storedRevision"), CommonUi::JsonStore::dataRevision(stored));
    emit operationCompleted(response);
    if (!ok) {
        emit errorOccurred(path, error);
    }
    return response;
}

QVariantMap NativeJsonStore::saveConfig(const QString &path,
                                        const QVariantMap &current,
                                        const QVariantMap &baseline,
                                        int revision) {
    const QJsonObject currentObject = toJsonObject(current);
    const QJsonObject baselineObject = toJsonObject(baseline);
    const bool documentExists = QFileInfo::exists(path);
    QJsonObject changed;
    for (auto it = currentObject.constBegin(); it != currentObject.constEnd(); ++it) {
        if (!documentExists || baselineObject.value(it.key()) != it.value()) {
            changed.insert(it.key(), it.value());
        }
    }

    bool conflict = false;
    int storedRevision = 0;
    const bool ok = CommonUi::JsonStore::updateIf(
        path, [&changed, revision, &conflict, &storedRevision](QJsonObject &root) {
            storedRevision = CommonUi::JsonStore::dataRevision(root);
            if (revision > 0 && storedRevision > revision) {
                conflict = true;
                return false;
            }
            for (auto it = changed.constBegin(); it != changed.constEnd(); ++it) {
                root.insert(it.key(), it.value());
            }
            if (revision > 0) {
                root.insert(QLatin1String(CommonUi::JsonStore::kDataRevisionKey), revision);
            }
            return true;
        });

    QString error;
    if (!ok && !conflict) {
        error = storeFailure(path, QStringLiteral("save"));
    }
    QVariantMap response = result(path, ok, error);
    response.insert(QStringLiteral("conflict"), conflict);
    response.insert(QStringLiteral("revision"), revision);
    response.insert(QStringLiteral("storedRevision"), storedRevision);
    response.insert(QStringLiteral("patch"), toVariantMap(changed));
    if (ok) {
        response.insert(QStringLiteral("value"), readObject(path));
    } else if (conflict) {
        response.insert(QStringLiteral("error"),
                        QStringLiteral("Stored data revision %1 is newer than revision %2")
                            .arg(storedRevision)
                            .arg(revision));
    }

    emit operationCompleted(response);
    emit configSaved(response);
    if (conflict) {
        emit revisionConflict(path, storedRevision, revision);
    } else if (!ok) {
        emit errorOccurred(path, error);
    }
    return response;
}
