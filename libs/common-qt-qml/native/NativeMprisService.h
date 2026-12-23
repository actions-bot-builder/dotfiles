#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QVariantMap>

/// A QML-facing MPRIS2 service. QML hosts publish playback state and connect
/// request signals to their playback engine; the native bridge owns the
/// session-bus registration and protocol adaptors.
class NativeMprisService : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeMprisService)
    Q_PROPERTY(QString appId READ appId NOTIFY identityChanged)
    Q_PROPERTY(QString identity READ identity NOTIFY identityChanged)
    Q_PROPERTY(QString serviceName READ serviceName NOTIFY registrationChanged)
    Q_PROPERTY(QString objectPath READ objectPath CONSTANT)
    Q_PROPERTY(QObject *window READ window WRITE setWindow NOTIFY windowChanged)
    Q_PROPERTY(bool registered READ isRegistered NOTIFY registrationChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(QString playbackStatus READ playbackStatus WRITE setPlaybackStatus
                   NOTIFY playbackStatusChanged)
    Q_PROPERTY(QString loopStatus READ loopStatus WRITE setLoopStatus NOTIFY loopStatusChanged)
    Q_PROPERTY(double volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(qlonglong positionUs READ positionUs WRITE setPositionUs NOTIFY positionChanged)
    Q_PROPERTY(QVariantMap metadata READ metadata NOTIFY metadataChanged)

public:
    explicit NativeMprisService(QObject *parent = nullptr);
    ~NativeMprisService() override;

    QString appId() const;
    QString identity() const;
    QString serviceName() const;
    QString objectPath() const;
    bool isRegistered() const;
    QString lastError() const;
    QString playbackStatus() const;
    QString loopStatus() const;
    double volume() const;
    qlonglong positionUs() const;
    QVariantMap metadata() const;
    QObject *window() const;
    void setWindow(QObject *window);

    Q_INVOKABLE bool registerService(const QString &appId, const QString &identity);
    Q_INVOKABLE void unregisterService();
    Q_INVOKABLE void setTrackMetadata(const QVariantMap &track);

    void setPlaybackStatus(const QString &status);
    void setLoopStatus(const QString &status);
    void setVolume(double volume);
    void setPositionUs(qlonglong positionUs);

signals:
    void identityChanged();
    void registrationChanged();
    void lastErrorChanged();
    void playbackStatusChanged();
    void loopStatusChanged();
    void volumeChanged();
    void positionChanged();
    void metadataChanged();
    void windowChanged();

    void playRequested();
    void pauseRequested();
    void playPauseRequested();
    void stopRequested();
    void nextRequested();
    void previousRequested();
    void seekRequested(qlonglong offsetUs);
    void setPositionRequested(qlonglong positionUs);
    void volumeChangeRequested(double volume);
    void loopStatusChangeRequested(const QString &loopStatus);
    void raiseRequested();
    void quitRequested();

private:
    friend class NativeMprisRootAdaptor;
    friend class NativeMprisPlayerAdaptor;

    void setLastError(const QString &error);
    void raiseWindow();
    void notifyPropertiesChanged(const QVariantMap &changedProperties);
    void createAdaptors();

    QString m_appId;
    QString m_identity;
    QString m_serviceName;
    QString m_lastError;
    QString m_playbackStatus = QStringLiteral("Stopped");
    QString m_loopStatus = QStringLiteral("None");
    double m_volume = 1.0;
    qlonglong m_positionUs = 0;
    QVariantMap m_metadata;
    QPointer<QObject> m_window;
    bool m_registered = false;
    bool m_adaptorsCreated = false;
};
