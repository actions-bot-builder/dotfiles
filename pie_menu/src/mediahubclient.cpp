#include "mediahubclient.h"

#include <QDateTime>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include <algorithm>
#include <unistd.h>

namespace {

Q_LOGGING_CATEGORY(lcMediaHub, "pie_menu", QtWarningMsg)

constexpr qint64 kPlayerVisibleWindowMs = 30 * 60 * 1000;

bool hasRecentPlayback(const BrowserMediaPlayer &player) {
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    return player.lastPlayedAtMs > 0 && player.lastPlayedAtMs <= nowMs &&
           nowMs - player.lastPlayedAtMs <= kPlayerVisibleWindowMs;
}

QByteArray decodeDataUrlPayload(const QString &dataUrl) {
    const int comma = dataUrl.indexOf(QLatin1Char(','));
    if (comma < 0) {
        return {};
    }
    return QByteArray::fromBase64(dataUrl.mid(comma + 1).toLatin1());
}

BrowserMediaPlayer parsePlayerJson(const QJsonObject &obj) {
    BrowserMediaPlayer p;
    p.id = obj.value(QStringLiteral("id")).toString();
    p.tabId = obj.value(QStringLiteral("tab_id")).toInteger(-1);
    p.frameId = obj.value(QStringLiteral("frame_id")).toInteger(0);
    p.windowId = obj.value(QStringLiteral("window_id")).toInteger(-1);
    p.site = obj.value(QStringLiteral("site")).toString();
    p.title = obj.value(QStringLiteral("title")).toString();
    p.artist = obj.value(QStringLiteral("artist")).toString();
    p.url = obj.value(QStringLiteral("url")).toString();
    p.playing = obj.value(QStringLiteral("playing")).toBool();
    p.paused = obj.value(QStringLiteral("paused")).toBool();
    p.muted = obj.value(QStringLiteral("muted")).toBool();
    p.live = obj.value(QStringLiteral("live")).toBool();
    p.canSeek = obj.value(QStringLiteral("can_seek")).toBool();
    p.position = obj.value(QStringLiteral("position")).toDouble(0.0);
    p.duration = obj.value(QStringLiteral("duration")).toDouble(0.0);
    p.lastPlayedAtMs = obj.value(QStringLiteral("last_played_at_ms")).toInteger(0);
    p.volume = obj.value(QStringLiteral("volume")).toDouble(1.0);
    p.playbackRate = obj.value(QStringLiteral("playback_rate")).toDouble(1.0);
    p.width = obj.value(QStringLiteral("width")).toInt(0);
    p.height = obj.value(QStringLiteral("height")).toInt(0);
    p.frameDataUrl = obj.value(QStringLiteral("frame_data_url")).toString();
    p.artworkUrl = obj.value(QStringLiteral("artwork_url")).toString();
    return p;
}

} // namespace

MediaHubClient::MediaHubClient(QObject *parent) : QObject(parent) {
    m_socket = new QLocalSocket(this);
    connect(m_socket, &QLocalSocket::connected, this, [this]() {
        m_daemonConnected = true;
        m_readBuffer.clear();
        const QByteArray hello =
            QByteArrayLiteral("{\"type\":\"hello\",\"role\":\"client\",\"subscribe\":true}\n");
        m_socket->write(hello);
        m_socket->flush();
        emit stateUpdated();
    });
    connect(m_socket, &QLocalSocket::readyRead, this, &MediaHubClient::onReadyRead);
    connect(m_socket, &QLocalSocket::disconnected, this, &MediaHubClient::onDisconnected);
    connect(m_socket, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError error) {
        qCDebug(lcMediaHub) << "media hub socket error" << error << m_socket->errorString();
        if (m_socket->state() == QLocalSocket::UnconnectedState) {
            m_daemonConnected = false;
            if (!m_reconnectTimer.isActive()) {
                m_reconnectTimer.start(1000);
            }
            emit stateUpdated();
        }
    });

    m_reconnectTimer.setSingleShot(true);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &MediaHubClient::tryConnect);
    m_expiryTimer.setInterval(30'000);
    connect(&m_expiryTimer, &QTimer::timeout, this, [this]() {
        const auto oldSize = m_browserPlayers.size();
        m_browserPlayers.erase(std::remove_if(m_browserPlayers.begin(), m_browserPlayers.end(),
                                       [](const BrowserMediaPlayer &player) {
                                           return !hasRecentPlayback(player);
                                       }),
                        m_browserPlayers.end());
        if (m_browserPlayers.size() != oldSize) {
            rebuildPlayers();
        }
    });
    m_expiryTimer.start();
    m_mprisRefreshTimer.setInterval(1000);
    connect(&m_mprisRefreshTimer, &QTimer::timeout, this,
            &MediaHubClient::refreshMprisPlayers);
    m_mprisRefreshTimer.start();
    QTimer::singleShot(0, this, &MediaHubClient::refreshMprisPlayers);
    tryConnect();
}

MediaHubClient::~MediaHubClient() {
    m_reconnectTimer.stop();
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
    }
}

QString MediaHubClient::socketPath() {
    const QByteArray override = qgetenv("WATCHERS_MEDIA_SOCK");
    if (!override.isEmpty()) {
        return QString::fromUtf8(override);
    }
    const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
    if (!runtime.isEmpty()) {
        return QString::fromUtf8(runtime) + QStringLiteral("/watchers-media.sock");
    }
    return QStringLiteral("/tmp/watchers-media-%1.sock").arg(static_cast<qint64>(::getuid()));
}

void MediaHubClient::tryConnect() {
    if (!m_socket || m_socket->state() != QLocalSocket::UnconnectedState) {
        return;
    }
    qCDebug(lcMediaHub) << "connecting to the media hub at" << socketPath();
    m_socket->connectToServer(socketPath());
}

void MediaHubClient::onDisconnected() {
    qCDebug(lcMediaHub) << "media hub disconnected";
    m_daemonConnected = false;
    m_bridgeConnected = false;
    m_browserPlayers.clear();
    rebuildPlayers();
    if (!m_reconnectTimer.isActive()) {
        m_reconnectTimer.start(1000);
    }
    emit stateUpdated();
}

void MediaHubClient::onReadyRead() {
    m_readBuffer.append(m_socket->readAll());
    while (true) {
        const qsizetype nl = m_readBuffer.indexOf('\n');
        if (nl < 0) {
            break;
        }
        const QByteArray line = m_readBuffer.left(nl).trimmed();
        m_readBuffer.remove(0, nl + 1);
        if (!line.isEmpty()) {
            handleMessage(line);
        }
    }
}

void MediaHubClient::handleMessage(const QByteArray &line) {
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return;
    }
    const QJsonObject root = doc.object();
    const QString type = root.value(QStringLiteral("type")).toString();
    if (type != QLatin1String("state")) {
        return;
    }

    m_daemonConnected = true;
    m_bridgeConnected = root.value(QStringLiteral("bridge_connected")).toBool();
    m_browserPlayers.clear();

    const QJsonArray arr = root.value(QStringLiteral("players")).toArray();
    qCDebug(lcMediaHub) << "media state: bridge connected =" << m_bridgeConnected
                        << "browser players =" << arr.size();
    m_browserPlayers.reserve(arr.size());
    for (const QJsonValue &val : arr) {
        if (!val.isObject()) {
            continue;
        }
        BrowserMediaPlayer p = parsePlayerJson(val.toObject());
        if (!hasRecentPlayback(p)) {
            // The daemon only sends players it considers recent; this keeps the
            // local list honest between state messages, and says why a tab the
            // user still has open is missing from the menu.
            qCDebug(lcMediaHub) << "dropping browser player" << p.id << p.site
                                << "last played"
                                << (QDateTime::currentMSecsSinceEpoch() - p.lastPlayedAtMs)
                                << "ms ago";
            continue;
        }
        if (!p.frameDataUrl.isEmpty()) {
            if (m_frameKeyByPlayer.value(p.id) != p.frameDataUrl) {
                QImage img;
                const QByteArray raw = decodeDataUrlPayload(p.frameDataUrl);
                if (!raw.isEmpty() && img.loadFromData(raw)) {
                    m_frameCache.insert(p.id, QPixmap::fromImage(img));
                    m_frameKeyByPlayer.insert(p.id, p.frameDataUrl);
                }
            }
        } else if (!p.artworkUrl.isEmpty()) {
            requestArtworkIfNeeded(p);
        }
        m_browserPlayers.append(std::move(p));
    }
    rebuildPlayers();
}

void MediaHubClient::requestArtworkIfNeeded(const BrowserMediaPlayer &player) {
    const QString &url = player.artworkUrl;
    if (url.isEmpty() || m_artworkCache.contains(url) || m_artworkInFlight.contains(url)) {
        return;
    }
    const QUrl parsed(url);
    if (!parsed.isValid()) {
        return;
    }
    if (parsed.isLocalFile()) {
        QImage img(parsed.toLocalFile());
        if (!img.isNull()) {
            m_artworkCache.insert(url, QPixmap::fromImage(img));
            emit stateUpdated();
        }
        return;
    }
    if (parsed.scheme() != QLatin1String("https") &&
        parsed.scheme() != QLatin1String("http")) {
        return;
    }
    m_artworkInFlight.insert(url);
    QNetworkRequest req(parsed);
    req.setTransferTimeout(5000);
    QNetworkReply *reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, url]() {
        m_artworkInFlight.remove(url);
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            return;
        }
        QImage img;
        if (img.loadFromData(reply->readAll())) {
            m_artworkCache.insert(url, QPixmap::fromImage(img));
            emit stateUpdated();
        }
    });
}

QPixmap MediaHubClient::previewFor(const BrowserMediaPlayer &player) {
    if (const auto it = m_mpvPreviews.constFind(player.id);
        it != m_mpvPreviews.constEnd() && !it->frame.isNull()) {
        return it->frame;
    }
    if (const auto it = m_frameCache.constFind(player.id);
        it != m_frameCache.constEnd() && !it->isNull()) {
        return *it;
    }
    if (!player.artworkUrl.isEmpty()) {
        if (const auto it = m_artworkCache.constFind(player.artworkUrl);
            it != m_artworkCache.constEnd() && !it->isNull()) {
            return *it;
        }
    }
    return {};
}
