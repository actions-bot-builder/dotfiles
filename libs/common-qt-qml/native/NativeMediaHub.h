#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include "mediahubclient.h"

#include <QAbstractListModel>
#include <QHash>
#include <QImage>
#include <QList>
#include <QString>
#include <QVariantMap>

/// QML list-model adapter over pie_menu's exact MediaHubClient, keeping row
/// identity stable across MPRIS ticks so active drags, thumbnails, and
/// ConfirmButton arming state survive updates.
class NativeMediaHub : public QAbstractListModel {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeMediaHub)
    Q_PROPERTY(bool daemonConnected READ daemonConnected NOTIFY connectionChanged)
    Q_PROPERTY(bool bridgeConnected READ bridgeConnected NOTIFY connectionChanged)
    Q_PROPERTY(bool streaming READ streaming WRITE setStreaming NOTIFY streamingChanged)
    Q_PROPERTY(bool updatesEnabled READ updatesEnabled WRITE setUpdatesEnabled NOTIFY updatesEnabledChanged)
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(bool anyPlaying READ anyPlaying NOTIFY playbackSummaryChanged)
    Q_PROPERTY(int playingCount READ playingCount NOTIFY playbackSummaryChanged)

public:
    enum Roles {
        PlayerIdRole = Qt::UserRole + 1,
        TabIdRole,
        SiteRole,
        TitleRole,
        ArtistRole,
        UrlRole,
        PlayingRole,
        PausedRole,
        MutedRole,
        LiveRole,
        CanSeekRole,
        PositionRole,
        DurationRole,
        VolumeRole,
        PlaybackRateRole,
        IsMprisRole,
        IsMpvRole,
        CanRaiseRole,
        CanGoNextRole,
        CanGoPreviousRole,
        IsKdeConnectRole,
        MediaWidthRole,
        MediaHeightRole,
    };
    Q_ENUM(Roles)

    explicit NativeMediaHub(QObject *parent = nullptr);
    ~NativeMediaHub() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool daemonConnected() const { return m_daemonConnected; }
    bool bridgeConnected() const { return m_bridgeConnected; }
    bool streaming() const { return m_streaming; }
    void setStreaming(bool streaming);
    bool updatesEnabled() const { return m_updatesEnabled; }
    void setUpdatesEnabled(bool enabled);
    bool anyPlaying() const { return m_anyPlaying; }
    int playingCount() const { return m_playingCount; }

    Q_INVOKABLE QVariantMap playerAt(int index) const;
    /// Decoded preview frame (browser video capture, extracted mpv frame, or
    /// artwork fallback). Returns a null QImage until a preview is available.
    Q_INVOKABLE QImage previewImage(const QString &playerId);
    Q_INVOKABLE void sendCommand(const QString &playerId, const QString &action);
    Q_INVOKABLE void sendCommandWithValue(const QString &playerId, const QString &action,
                                          double value);
    Q_INVOKABLE void pauseAll();
    Q_INVOKABLE void closePlayer(const QString &playerId);
    Q_INVOKABLE void focusPlayer(const QString &playerId);

signals:
    void connectionChanged();
    void streamingChanged();
    void updatesEnabledChanged();
    void countChanged();
    void playbackSummaryChanged();
    void previewChanged(const QString &playerId);

private:
    void syncFromClient();
    static QVariantMap toRowMap(const BrowserMediaPlayer &player);
    static int roleForKey(const QString &key);

    MediaHubClient m_client;
    QList<QVariantMap> m_rows;
    QHash<QString, qint64> m_previewKeys;
    bool m_daemonConnected = false;
    bool m_bridgeConnected = false;
    bool m_streaming = false;
    bool m_updatesEnabled = true;
    bool m_pendingSync = false;
    bool m_anyPlaying = false;
    int m_playingCount = 0;
    int m_reportedCount = 0;
};
