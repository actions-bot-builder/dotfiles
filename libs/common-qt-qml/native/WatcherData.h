#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

class WatcherData : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(WatcherData)
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(QString runtimeDirectory READ runtimeDirectory WRITE setRuntimeDirectory NOTIFY runtimeDirectoryChanged)
    Q_PROPERTY(bool requireHeartbeat READ requireHeartbeat WRITE setRequiresHeartbeat NOTIFY heartbeatRequirementChanged)
    Q_PROPERTY(bool allowSharedDirectory READ allowSharedDirectory WRITE setAllowSharedDirectory NOTIFY directoryPolicyChanged)
    Q_PROPERTY(QVariantMap data READ data NOTIFY dataChanged)
    Q_PROPERTY(bool loaded READ loaded NOTIFY stateChanged)
    Q_PROPERTY(bool available READ available NOTIFY stateChanged)
    Q_PROPERTY(bool stale READ stale NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(qulonglong generation READ generation NOTIFY stateChanged)
    Q_PROPERTY(qulonglong updatedAt READ updatedAt NOTIFY stateChanged)

public:
    explicit WatcherData(QObject *parent = nullptr);

    QString source() const;
    void setSource(const QString &source);
    QString runtimeDirectory() const;
    void setRuntimeDirectory(const QString &directory);
    bool requireHeartbeat() const;
    void setRequiresHeartbeat(bool required);
    bool allowSharedDirectory() const;
    void setAllowSharedDirectory(bool allow);
    QVariantMap data() const;
    bool loaded() const;
    bool available() const;
    bool stale() const;
    QString error() const;
    qulonglong generation() const;
    qulonglong updatedAt() const;

    Q_INVOKABLE void request(const QString &method, const QVariantList &arguments, const QString &token);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void renewSubscription(const QString &consumerId);
    Q_INVOKABLE void unsubscribePss(const QString &consumerId);
    Q_INVOKABLE void copyText(const QString &text);

signals:
    void sourceChanged();
    void runtimeDirectoryChanged();
    void heartbeatRequirementChanged();
    void directoryPolicyChanged();
    void dataChanged();
    void stateChanged();
    void requestCompleted(const QString &token, bool success, const QString &error);

private slots:
    void reload();
    void refreshFreshness();
    void onRequestCompleted(const QString &requestId, bool success, const QString &error);

private:
    QString directoryPath() const;
    QString sourcePath() const;
    bool parseEnvelope(const QByteArray &bytes, QVariantMap *envelope, QString *error) const;
    void ensureWatches();
    void submitMethod(const QString &method, const QVariantList &arguments, const QString &token, bool tracked);
    void finishRequest(const QString &token, bool success, const QString &error);

    QString m_source;
    QString m_runtimeDirectory;
    bool m_requireHeartbeat = true;
    bool m_allowSharedDirectory = false;
    QVariantMap m_data;
    QString m_error;
    qulonglong m_generation = 0;
    qulonglong m_updatedAt = 0;
    qulonglong m_heartbeatAt = 0;
    bool m_loaded = false;
    bool m_available = false;
    bool m_stale = true;
    QFileSystemWatcher m_watcher;
    QTimer m_reloadTimer;
    QTimer m_freshnessTimer;
    int m_pendingTrackedReplies = 0;
    QHash<QString, QString> m_requestTokens;
    QHash<QString, QPair<bool, QString>> m_earlyCompletions;
};
