#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

/// QML bridge for CommonUi::JsonStore and the persistence behavior used by
/// CommonUi::AppConfigBase. Operations are synchronous, matching JsonStore's
/// small-file API, and return a map containing `ok`, `path`, and where
/// applicable `value`, `error`, or revision details.
class NativeJsonStore : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeJsonStore)

public:
    explicit NativeJsonStore(QObject *parent = nullptr);

    Q_INVOKABLE QString configDir(const QString &appName) const;
    Q_INVOKABLE QString dataDir(const QString &appName) const;
    Q_INVOKABLE QString cacheDir(const QString &appName) const;
    Q_INVOKABLE QString configPath(const QString &appName, const QString &fileName) const;
    Q_INVOKABLE QString dataPath(const QString &appName, const QString &fileName) const;
    Q_INVOKABLE QString cachePath(const QString &appName, const QString &fileName) const;
    Q_INVOKABLE QString hostName() const;
    Q_INVOKABLE QString hostConfigPath(const QString &appName, const QString &fileName) const;

    /// Strict read, with a diagnostic for missing files, malformed JSON, and
    /// non-object roots. The result map has `{ok, path, value, error}`.
    Q_INVOKABLE QVariantMap readObjectResult(const QString &path);
    /// Silent read matching JsonStore::read(): returns an empty map on failure.
    Q_INVOKABLE QVariantMap readObject(const QString &path) const;
    Q_INVOKABLE QVariantMap writeObjectResult(const QString &path,
                                              const QVariantMap &value);

    /// Atomically merges `patch` into an object and removes the listed keys.
    /// Invalid existing files are preserved, as with JsonStore::update().
    Q_INVOKABLE QVariantMap updateObjectResult(const QString &path,
                                               const QVariantMap &patch,
                                               const QStringList &removeKeys = {});

    Q_INVOKABLE QVariantMap readArrayResult(const QString &path);
    Q_INVOKABLE QVariantList readArray(const QString &path) const;
    Q_INVOKABLE QVariantMap writeArrayResult(const QString &path,
                                             const QVariantList &value);

    /// Loads defaults overlaid by persisted values. `baseline` is the loaded
    /// mapped state to pass back to saveConfig(); an absent or empty document
    /// keeps an empty baseline so the first save writes all current fields.
    Q_INVOKABLE QVariantMap loadConfig(const QString &path,
                                       const QVariantMap &defaults = {});

    /// Saves only mapped keys changed since `baseline`, preserving keys this
    /// caller does not know. A newer persisted data_revision rejects the write
    /// atomically. Revision 0 opts out of both stamping and guarding, matching
    /// JsonStore::saveShared() and AppConfigBase.
    Q_INVOKABLE QVariantMap saveConfig(const QString &path,
                                       const QVariantMap &current,
                                       const QVariantMap &baseline,
                                       int revision = 0);

signals:
    void operationCompleted(const QVariantMap &result);
    void errorOccurred(const QString &path, const QString &message);
    void revisionConflict(const QString &path, int storedRevision,
                          int attemptedRevision);
    void configSaved(const QVariantMap &result);
};
