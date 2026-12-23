#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QString>
#include <QVariantMap>

#include <memory>

namespace CommonUi {
class FileLock;
}

class NativeFileUtilities : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeFileUtilities)
    Q_PROPERTY(bool lockHeld READ lockHeld NOTIFY lockChanged)
    Q_PROPERTY(QString lockedPath READ lockedPath NOTIFY lockChanged)
    Q_PROPERTY(QString lastBackupPath READ lastBackupPath NOTIFY lastBackupPathChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)

public:
    explicit NativeFileUtilities(QObject *parent = nullptr);
    ~NativeFileUtilities() override;

    bool lockHeld() const;
    QString lockedPath() const;
    QString lastBackupPath() const;
    QString lastError() const;

    Q_INVOKABLE QVariantMap countTextLines(const QString &pathOrUrl,
                                           qint64 maxSizeBytes = 50LL * 1024 * 1024);
    Q_INVOKABLE QVariantMap directoryTotals(const QString &pathOrUrl,
                                             int maxDirectories = 1500);
    Q_INVOKABLE QString defaultBackupDirectory(const QString &appName) const;
    Q_INVOKABLE bool backupFile(const QString &pathOrUrl, const QString &appName,
                                int maxBackups = 10,
                                const QString &backupDirectoryOrUrl = QString());

    // Nonblocking is the QML default so a competing process cannot freeze the
    // scene. Pass true only when the caller can tolerate waiting for the lock.
    Q_INVOKABLE bool acquireLock(const QString &pathOrUrl, bool blocking = false);
    Q_INVOKABLE void releaseLock();

signals:
    void lockChanged();
    void lastBackupPathChanged();
    void lastErrorChanged();

private:
    void setLastError(const QString &error);
    void setLastBackupPath(const QString &path);

    std::unique_ptr<CommonUi::FileLock> m_lock;
    QString m_lockedPath;
    QString m_lastBackupPath;
    QString m_lastError;
};
