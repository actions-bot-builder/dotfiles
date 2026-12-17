#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPixmap>
#include <QPointer>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>
#include <QtGlobal>
#include <chrono>
#include <optional>
#include <vector>

class QLocalSocket;
class QScreen;

namespace CommonUi {
class AsyncVideoFrameExtractor;
class ConfirmButton;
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

/// Shared local-socket client connecting `pie_menu media` to `watchers daemon`.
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

/// Cursor-anchored overlay for recent browser and MPRIS media with per-card playback controls.
class MediaMenuWindow : public QWidget {
    Q_OBJECT
public:
    explicit MediaMenuWindow(QScreen *targetScreen = nullptr,
                             std::optional<QPointF> initialCursorPos = std::nullopt,
                             QWidget *parent = nullptr);
    ~MediaMenuWindow() override;

    static void closeAllWindows();
    bool isMenuHost() const { return m_isMenuHost; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    enum class HitKind {
        None,
        PauseAll,
        CardBody,
        Volume,
        VolumeSlider,
    };

    struct CardLayout {
        QString playerId;
        QRectF cardRect;
        QRectF thumbRect;
        QRectF seekRect;
        QRectF timeRect;
        QRectF volumeBtn;
        QRectF closeBtn;
    };

    struct Layout {
        QRectF panelRect;
        QRectF pauseAllBtn;
        QRectF listClipRect;
        std::vector<CardLayout> cards;
        double maxScroll = 0.0;
    };

    struct HitResult {
        HitKind kind = HitKind::None;
        int cardIndex = -1;
        QRectF hitRect;
    };

    static MediaHubClient &sharedClient();
    Layout computeLayout(const QRectF &screen) const;
    HitResult hitTest(const Layout &layout, const std::optional<QPointF> &pos) const;
    void updateCloseButtons(const Layout &layout);
    void closePlayer(const QString &playerId);
    void focusPlayer(const BrowserMediaPlayer &player);
    void clampScroll();
    void setupFonts();

    std::chrono::steady_clock::time_point m_startTime;
    QScreen *m_targetScreen = nullptr;
    std::optional<QPointF> m_cursorPos;
    std::optional<QPointF> m_lastHoverPos;
    QHash<QString, QPointer<CommonUi::ConfirmButton>> m_closeButtons;
    bool m_isMenuHost = false;
    bool m_isVolumeSliderDragging = false;
    QString m_volumeSliderPlayerId;

    int m_selectedIndex = 0;
    QString m_selectedPlayerId;
    double m_scrollOffset = 0.0;

    QString m_uiFontFamily;
    bool m_hasNerdFont = false;

    static QList<MediaMenuWindow *> s_instances;
};
