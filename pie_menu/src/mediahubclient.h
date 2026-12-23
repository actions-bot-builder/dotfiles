#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QtGlobal>
#include <optional>

class QLocalSocket;

namespace CommonUi {
class AsyncVideoFrameExtractor;
}

struct BrowserMediaPlayer {
    QString id;
    qint64 tabId = -1;
    qint64 frameId = 0;
    qint64 windowId = -1;
    QString site;
    QString title;
    QString artist;
    QString url;
    bool playing = false;
    bool paused = true;
    bool muted = false;
    bool live = false;
    bool canSeek = false;
    double position = 0.0;
    double duration = 0.0;
    qint64 lastPlayedAtMs = 0;
    double volume = 1.0;
    double playbackRate = 1.0;
    int width = 0;
    int height = 0;
    QString frameDataUrl;
    QString artworkUrl;
    QString mprisService;
    QString mprisTrackId;
    bool isMpris = false;
    bool isMpv = false;
    bool canRaise = false;
    bool canGoNext = false;
    bool canGoPrevious = false;
    bool isKdeConnect = false;
};

/// Shared local-socket client connecting `pie_menu media` and the Plasma widget
/// to `watchers daemon` and MPRIS players.
class MediaHubClient : public QObject {
    Q_OBJECT
public:
    explicit MediaHubClient(QObject *parent = nullptr);
    ~MediaHubClient() override;

    bool isDaemonConnected() const { return m_daemonConnected; }
    bool isBridgeConnected() const { return m_bridgeConnected; }
    const QList<BrowserMediaPlayer> &players() const { return m_players; }
    QPixmap previewFor(const BrowserMediaPlayer &player);

    void sendCommand(const QString &playerId, const QString &action,
                     std::optional<double> value = std::nullopt);

signals:
    void stateUpdated();

private slots:
    void tryConnect();
    void onReadyRead();
    void onDisconnected();
    void refreshMprisPlayers();
    void onMprisPropertiesChanged(const QString &interfaceName,
                                  const QVariantMap &changedProperties,
                                  const QStringList &invalidatedProperties);

private:
    static QString socketPath();
    void handleMessage(const QByteArray &line);
    void watchMprisService(const QString &service);
    void rebuildPlayers();
    void refreshMpvPreviews();
    void sendBrowserCommand(const QString &playerId, const QString &action,
                            std::optional<double> value);
    void sendMprisCommand(const BrowserMediaPlayer &player, const QString &action,
                          std::optional<double> value);
    void requestArtworkIfNeeded(const BrowserMediaPlayer &player);

    QLocalSocket *m_socket = nullptr;
    QTimer m_reconnectTimer;
    QTimer m_expiryTimer;
    QTimer m_mprisRefreshTimer;
    QByteArray m_readBuffer;
    bool m_daemonConnected = false;
    bool m_bridgeConnected = false;
    quint64 m_mprisRefreshSerial = 0;
    QSet<QString> m_mprisSignalServices;
    QList<BrowserMediaPlayer> m_browserPlayers;
    QList<BrowserMediaPlayer> m_mprisPlayers;
    QList<BrowserMediaPlayer> m_players;
    QSet<QString> m_playersDiscoveredPlaying;
    QHash<QString, double> m_mprisPreMuteVolume;

    struct MpvPreview {
        CommonUi::AsyncVideoFrameExtractor *extractor = nullptr;
        QString url;
        QPixmap frame;
        QElapsedTimer requestedAt;
        double position = 0.0;
        bool pending = false;
        bool failed = false;
    };
    QHash<QString, MpvPreview> m_mpvPreviews;
    QHash<QString, QPixmap> m_frameCache;
    QHash<QString, QString> m_frameKeyByPlayer;
    QNetworkAccessManager m_nam;
    QSet<QString> m_artworkInFlight;
    QHash<QString, QPixmap> m_artworkCache;
};
