#include "mediamenuwindow.h"

#include "debuglog.h"
#include "piemenuwindow_internal.h"

#include <common-qt/confirm_button.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPolygonF>
#include <QProcess>
#include <QSet>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <unistd.h>

namespace {

QColor pausedOverlayColor() {
    QColor color = CommonUi::themeColor(CommonUi::ColorRole::DimText);
    color.setAlphaF(0.22f);
    return color;
}

class MediaCloseButton : public CommonUi::ConfirmButton {
public:
    using CommonUi::ConfirmButton::ConfirmButton;

protected:
    void paintEvent(QPaintEvent *event) override {
        CommonUi::ConfirmButton::paintEvent(event);
        if (!property("mediaPaused").toBool()) {
            return;
        }

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(pausedOverlayColor());
        painter.drawRoundedRect(rect(), 4.0, 4.0);
    }
};

constexpr double kPanelWidth = 500.0;
constexpr double kPanelMargin = 12.0;
constexpr double kHeaderHeight = 32.0;
constexpr double kCardHeight = 96.0;
constexpr double kCardSpacing = 8.0;
constexpr double kThumbWidth = 144.0;
constexpr double kThumbHeight = 81.0;
constexpr double kBtnHeight = 22.0;
constexpr qint64 kPlayerVisibleWindowMs = 30 * 60 * 1000;
constexpr double kMinVolumeDb = -60.0;
constexpr double kMaxVolumeDb = 0.0;

bool hasRecentPlayback(const BrowserMediaPlayer &player) {
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    return player.lastPlayedAtMs > 0 && player.lastPlayedAtMs <= nowMs &&
           nowMs - player.lastPlayedAtMs <= kPlayerVisibleWindowMs;
}

QString formatMediaTime(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0.0) {
        return QStringLiteral("0:00");
    }
    const qint64 total = static_cast<qint64>(std::floor(seconds));
    const qint64 hrs = total / 3600;
    const qint64 mins = (total % 3600) / 60;
    const qint64 secs = total % 60;
    if (hrs > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hrs)
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2").arg(mins).arg(secs, 2, 10, QLatin1Char('0'));
}

QRectF volumeTrackRect(const QRectF &sliderRect) {
    const double labelWidth = std::min(62.0, sliderRect.width() / 2.0);
    return sliderRect.adjusted(6.0, 0.0, -(labelWidth + 4.0), 0.0);
}

double volumeToDb(double volume) {
    return volume <= 0.0 ? kMinVolumeDb
                         : std::clamp(20.0 * std::log10(volume), kMinVolumeDb, kMaxVolumeDb);
}

double volumeAtPosition(const QRectF &sliderRect, double x) {
    const QRectF track = volumeTrackRect(sliderRect);
    if (track.width() <= 0.0) {
        return 1.0;
    }
    const double fraction = std::clamp((x - track.left()) / track.width(), 0.0, 1.0);
    return fraction;
}

QString formatVolumeDb(double volume) {
    if (volume <= 0.0) {
        return QStringLiteral("−∞ dB");
    }
    return QStringLiteral("%1 dB").arg(volumeToDb(volume), 0, 'f', 1);
}

void drawVolumeIcon(QPainter &painter, const QRectF &buttonRect, bool muted) {
    const double iconSize = std::min(buttonRect.width(), buttonRect.height()) * 0.72;
    const double scale = iconSize / 24.0;
    painter.save();
    painter.translate(buttonRect.center());
    painter.scale(scale, scale);
    painter.translate(-12.0, -12.0);

    QPolygonF speaker;
    speaker << QPointF(3.0, 9.0) << QPointF(7.0, 9.0) << QPointF(12.0, 5.0)
            << QPointF(12.0, 19.0) << QPointF(7.0, 15.0) << QPointF(3.0, 15.0);

    painter.setPen(Qt::NoPen);
    painter.setBrush(TEXT_COLOR);
    painter.drawPolygon(speaker);
    painter.setPen(QPen(TEXT_COLOR, 1.4, Qt::SolidLine, Qt::RoundCap));
    if (muted) {
        painter.drawLine(QPointF(16.0, 9.0), QPointF(22.0, 15.0));
        painter.drawLine(QPointF(22.0, 9.0), QPointF(16.0, 15.0));
    } else {
        painter.drawArc(QRectF(9.0, 7.0, 8.0, 10.0), -55 * 16, 110 * 16);
        painter.drawArc(QRectF(8.0, 3.0, 16.0, 18.0), -55 * 16, 110 * 16);
    }
    painter.restore();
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

// -----------------------------------------------------------------------------
// MediaHubClient
// -----------------------------------------------------------------------------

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
        qCDebug(lcPieMenu) << "media hub socket error" << error << m_socket->errorString();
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
    qCDebug(lcPieMenu) << "connecting to the media hub at" << socketPath();
    m_socket->connectToServer(socketPath());
}

void MediaHubClient::onDisconnected() {
    qCDebug(lcPieMenu) << "media hub disconnected";
    m_daemonConnected = false;
    m_bridgeConnected = false;
    m_browserPlayers.clear();
    rebuildPlayers();
    if (!m_reconnectTimer.isActive()) {
        m_reconnectTimer.start(1000);
    }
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
    qCDebug(lcPieMenu) << "media state: bridge connected =" << m_bridgeConnected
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
            qCDebug(lcPieMenu) << "dropping browser player" << p.id << p.site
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

// -----------------------------------------------------------------------------
// MediaMenuWindow
// -----------------------------------------------------------------------------

QList<MediaMenuWindow *> MediaMenuWindow::s_instances;

MediaHubClient &MediaMenuWindow::sharedClient() {
    static MediaHubClient s_client;
    return s_client;
}

MediaMenuWindow::MediaMenuWindow(QScreen *targetScreen, std::optional<QPointF> initialCursorPos,
                                 QWidget *parent)
    : QWidget(parent),
      m_startTime(std::chrono::steady_clock::now()),
      m_targetScreen(targetScreen) {
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    setupFonts();
    s_instances.append(this);
    sharedClient().sendCommand(QString(), QStringLiteral("start_stream"));

    create();
    if (!m_targetScreen) {
        m_targetScreen = QGuiApplication::primaryScreen();
    }
    if (m_targetScreen && windowHandle()) {
        windowHandle()->setScreen(m_targetScreen);
        setGeometry(m_targetScreen->geometry().adjusted(0, 0, 0, -1));
    }

    if (initialCursorPos.has_value()) {
        m_cursorPos = initialCursorPos;
        m_isMenuHost = true;
    } else if (QGuiApplication::platformName() == QStringLiteral("xcb")) {
        const QPoint globalPos = QCursor::pos();
        if (m_targetScreen && m_targetScreen->geometry().contains(globalPos)) {
            m_cursorPos = globalPos - m_targetScreen->geometry().topLeft();
            m_isMenuHost = true;
        }
    }

    connect(&sharedClient(), &MediaHubClient::stateUpdated, this, [this]() {
        const auto &players = sharedClient().players();
        const auto selected = std::find_if(players.cbegin(), players.cend(),
                                           [this](const BrowserMediaPlayer &player) {
                                               return player.id == m_selectedPlayerId;
                                           });
        if (selected == players.cend()) {
            m_selectedPlayerId.clear();
            m_selectedIndex = 0;
        } else {
            m_selectedIndex = static_cast<int>(selected - players.cbegin());
        }
        if (!m_volumeSliderPlayerId.isEmpty() &&
            std::none_of(players.cbegin(), players.cend(), [this](const BrowserMediaPlayer &player) {
                return player.id == m_volumeSliderPlayerId;
            })) {
            m_volumeSliderPlayerId.clear();
            m_isVolumeSliderDragging = false;
        }
        clampScroll();
        update();
    });
}

MediaMenuWindow::~MediaMenuWindow() {
    s_instances.removeAll(this);
    if (s_instances.isEmpty()) {
        sharedClient().sendCommand(QString(), QStringLiteral("stop_stream"));
    }
}

void MediaMenuWindow::closeAllWindows() {
    sharedClient().sendCommand(QString(), QStringLiteral("stop_stream"));
    const auto instances = s_instances;
    for (auto *w : instances) {
        if (w) {
            w->close();
        }
    }
    QCoreApplication::quit();
}

void MediaMenuWindow::setupFonts() {
    if (QFontDatabase::hasFamily(QStringLiteral("Atkinson Hyperlegible Next"))) {
        m_uiFontFamily = QStringLiteral("Atkinson Hyperlegible Next");
    } else {
        m_uiFontFamily = QGuiApplication::font().family();
    }
    for (const QString &fam :
         {QStringLiteral("JetBrainsMono Nerd Font"), QStringLiteral("Symbols Nerd Font")}) {
        if (QFontDatabase::hasFamily(fam)) {
            m_hasNerdFont = true;
            break;
        }
    }
    QFont base(m_uiFontFamily);
    setFont(base);
}

void MediaMenuWindow::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (QGuiApplication::platformName() == QStringLiteral("xcb") && !m_cursorPos.has_value()) {
        const QPoint local = mapFromGlobal(QCursor::pos());
        if (rect().contains(local)) {
            m_cursorPos = local;
            m_isMenuHost = true;
        }
    }
}

void MediaMenuWindow::enterEvent(QEnterEvent *event) {
    QWidget::enterEvent(event);
    m_lastHoverPos = event->position();

    bool otherIsHost = false;
    for (auto *w : s_instances) {
        if (w != this && w->m_isMenuHost) {
            otherIsHost = true;
            break;
        }
    }
    if (!otherIsHost && !m_cursorPos.has_value()) {
        m_isMenuHost = true;
        m_cursorPos = event->position();
        for (auto *w : s_instances) {
            if (w != this) {
                w->m_isMenuHost = false;
                w->m_cursorPos = std::nullopt;
                w->update();
            }
        }
        activateWindow();
        raise();
        update();
    }
}

void MediaMenuWindow::changeEvent(QEvent *event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::ActivationChange) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - m_startTime)
                                 .count();
        if (elapsed > 200) {
            bool anyActive = false;
            for (auto *w : s_instances) {
                if (w && w->isActiveWindow()) {
                    anyActive = true;
                    break;
                }
            }
            if (!anyActive) {
                closeAllWindows();
                return;
            }
        }
    }
}

MediaMenuWindow::Layout MediaMenuWindow::computeLayout(const QRectF &screen) const {
    Layout layout;
    if (!m_cursorPos.has_value() || screen.width() <= 1.0 || screen.height() <= 1.0) {
        return layout;
    }

    const QList<BrowserMediaPlayer> &players = sharedClient().players();
    const double maxPanelH = std::max(180.0, screen.height() - 2.0 * kPanelMargin);

    double contentH = 0.0;
    if (players.isEmpty()) {
        contentH = 74.0;
    } else {
        contentH = players.size() * kCardHeight +
                   std::max(0, static_cast<int>(players.size()) - 1) * kCardSpacing;
    }

    const double desiredH =
        kPanelMargin + kHeaderHeight + 8.0 + contentH + kPanelMargin;
    const double panelH = std::min(desiredH, maxPanelH);
    const double panelW = std::min(kPanelWidth, screen.width() - 2.0 * kPanelMargin);

    double px = m_cursorPos->x();
    double py = m_cursorPos->y();
    if (!players.isEmpty()) {
        px -= panelW / 2.0;
        py -= kPanelMargin + kHeaderHeight + 8.0 + kCardHeight / 2.0;
    }
    if (px + panelW > screen.right() - kPanelMargin) {
        px = screen.right() - kPanelMargin - panelW;
    }
    if (py + panelH > screen.bottom() - kPanelMargin) {
        py = screen.bottom() - kPanelMargin - panelH;
    }
    px = std::max(screen.left() + kPanelMargin, px);
    py = std::max(screen.top() + kPanelMargin, py);

    layout.panelRect = QRectF(px, py, panelW, panelH);

    const bool anyPlaying = std::any_of(players.cbegin(), players.cend(),
                                        [](const BrowserMediaPlayer &p) { return p.playing; });
    if (anyPlaying) {
        layout.pauseAllBtn = QRectF(layout.panelRect.right() - kPanelMargin - 80.0,
                                    layout.panelRect.top() + kPanelMargin + 4.0, 80.0, 24.0);
    }

    const double listTop = layout.panelRect.top() + kPanelMargin + kHeaderHeight + 8.0;
    const double listBottom = layout.panelRect.bottom() - kPanelMargin;
    layout.listClipRect = QRectF(layout.panelRect.left() + kPanelMargin, listTop,
                                 panelW - 2.0 * kPanelMargin, std::max(0.0, listBottom - listTop));

    layout.maxScroll = std::max(0.0, contentH - layout.listClipRect.height());
    const double scroll = std::clamp(m_scrollOffset, 0.0, layout.maxScroll);

    layout.cards.reserve(static_cast<size_t>(players.size()));
    double cy = listTop - scroll;
    for (int i = 0; i < players.size(); ++i) {
        const QRectF cardRect(layout.listClipRect.left(), cy, layout.listClipRect.width(),
                              kCardHeight);
        CardLayout card;
        card.playerId = players.at(i).id;
        card.cardRect = cardRect;
        card.thumbRect = QRectF(cardRect.left() + 8.0,
                                cardRect.top() + (cardRect.height() - kThumbHeight) / 2.0,
                                kThumbWidth, kThumbHeight);

        const double infoLeft = card.thumbRect.right() + 10.0;
        const double infoRight = cardRect.right() - 8.0;
        const double infoW = std::max(40.0, infoRight - infoLeft);

        // Action row at the bottom-right of the card.
        const double btnY = cardRect.bottom() - kBtnHeight - 6.0;
        card.volumeBtn = QRectF(infoLeft, btnY, kBtnHeight, kBtnHeight);
        card.closeBtn = QRectF(infoRight - 56.0, btnY, 56.0, kBtnHeight);
        const double timeLeft = card.volumeBtn.right() + 6.0;
        const double timeRight = card.closeBtn.left() - 6.0;
        card.timeRect = QRectF(timeLeft, btnY, std::max(0.0, timeRight - timeLeft), kBtnHeight);

        // Leave a clear gap between the progress bar and action row.
        card.seekRect = QRectF(infoLeft, btnY - 14.0, infoW, 12.0);

        layout.cards.push_back(card);
        cy += kCardHeight + kCardSpacing;
    }

    return layout;
}

void MediaMenuWindow::updateCloseButtons(const Layout &layout) {
    const QList<BrowserMediaPlayer> &players = sharedClient().players();
    QSet<QString> currentPlayerIds;

    for (size_t i = 0; i < layout.cards.size() && static_cast<int>(i) < players.size(); ++i) {
        const CardLayout &card = layout.cards[i];
        const BrowserMediaPlayer &player = players.at(static_cast<int>(i));
        currentPlayerIds.insert(player.id);

        CommonUi::ConfirmButton *button = m_closeButtons.value(player.id).data();
        if (!button) {
            button = new MediaCloseButton(tr("Close"), tr("Confirm"), 3000, this);
            button->setObjectName(QStringLiteral("mediaCloseButton"));
            button->setFocusPolicy(Qt::NoFocus);
            button->setToolTip(tr("Double-click to close a browser tab or stop an MPRIS player"));
            button->setConfirmVariant(CommonUi::StyleVariant::Danger);
            CommonUi::setStyleVariant(button, CommonUi::StyleVariant::Danger);
            connect(button, &CommonUi::ConfirmButton::confirmedWithContext, this,
                    [this](const QString &playerId) { closePlayer(playerId); });
            m_closeButtons.insert(player.id, button);
        }

        button->setContext(player.id);
        if (button->property("mediaPaused").toBool() != player.paused) {
            button->setProperty("mediaPaused", player.paused);
            button->update();
        }
        const QRect geometry = card.closeBtn.toRect();
        if (button->geometry() != geometry) {
            button->setGeometry(geometry);
        }
        button->setVisible(layout.listClipRect.contains(card.closeBtn));
    }

    for (auto it = m_closeButtons.begin(); it != m_closeButtons.end();) {
        if (currentPlayerIds.contains(it.key())) {
            ++it;
            continue;
        }
        if (it.value()) {
            it.value()->deleteLater();
        }
        it = m_closeButtons.erase(it);
    }
}

void MediaMenuWindow::closePlayer(const QString &playerId) {
    const auto &players = sharedClient().players();
    const auto player = std::find_if(players.cbegin(), players.cend(),
                                     [&playerId](const BrowserMediaPlayer &item) {
                                         return item.id == playerId;
                                     });
    if (player == players.cend()) {
        return;
    }

    const bool isBrowserPlayer = !player->isMpris;
    sharedClient().sendCommand(player->id,
                               isBrowserPlayer ? QStringLiteral("close_tab")
                                               : QStringLiteral("stop"));
}

void MediaMenuWindow::focusPlayer(const BrowserMediaPlayer &player) {
    sharedClient().sendCommand(
        player.id, player.isMpris && !player.canRaise && player.canGoNext
                       ? QStringLiteral("next")
                       : QStringLiteral("switch_tab"));
    if (!player.isMpris) {
        closeAllWindows();
    }
}

void MediaMenuWindow::clampScroll() {
    const auto layout = computeLayout(rect());
    m_scrollOffset = std::clamp(m_scrollOffset, 0.0, layout.maxScroll);
}

MediaMenuWindow::HitResult MediaMenuWindow::hitTest(const Layout &layout,
                                                    const std::optional<QPointF> &pos) const {
    if (!pos.has_value()) {
        return {};
    }
    const QPointF p = *pos;
    if (layout.pauseAllBtn.isValid() && layout.pauseAllBtn.contains(p)) {
        return {HitKind::PauseAll, -1, layout.pauseAllBtn};
    }
    if (!layout.listClipRect.contains(p)) {
        return {};
    }

    for (size_t i = 0; i < layout.cards.size(); ++i) {
        const CardLayout &c = layout.cards[i];
        if (!c.cardRect.contains(p)) {
            continue;
        }
        const int idx = static_cast<int>(i);
        if (c.playerId == m_volumeSliderPlayerId && c.seekRect.contains(p)) {
            return {HitKind::VolumeSlider, idx, c.seekRect};
        }
        if (c.volumeBtn.contains(p)) return {HitKind::Volume, idx, c.volumeBtn};
        return {HitKind::CardBody, idx, c.cardRect};
    }
    return {};
}

void MediaMenuWindow::mousePressEvent(QMouseEvent *event) {
    m_lastHoverPos = event->position();
    if (!m_isMenuHost) {
        closeAllWindows();
        return;
    }

    const Layout layout = computeLayout(rect());
    if (event->button() == Qt::LeftButton && !layout.panelRect.contains(event->position())) {
        closeAllWindows();
        return;
    }

    const HitResult hit = hitTest(layout, event->position());
    const QList<BrowserMediaPlayer> &players = sharedClient().players();

    if (event->button() == Qt::RightButton) {
        if (hit.cardIndex >= 0 && hit.cardIndex < players.size()) {
            focusPlayer(players.at(hit.cardIndex));
            return;
        }
        closeAllWindows();
        return;
    }

    if (event->button() == Qt::MiddleButton) {
        if (hit.cardIndex >= 0 && hit.cardIndex < players.size()) {
            m_selectedIndex = hit.cardIndex;
            m_selectedPlayerId = players.at(hit.cardIndex).id;
            focusPlayer(players.at(hit.cardIndex));
            event->accept();
        }
        return;
    }

    if (event->button() != Qt::LeftButton) {
        return;
    }

    if (hit.kind == HitKind::PauseAll) {
        sharedClient().sendCommand(QString(), QStringLiteral("pause_all"));
        return;
    }

    if (hit.cardIndex < 0 || hit.cardIndex >= players.size()) {
        return;
    }

    m_selectedIndex = hit.cardIndex;
    const BrowserMediaPlayer &player = players.at(hit.cardIndex);
    m_selectedPlayerId = player.id;

    switch (hit.kind) {
    case HitKind::CardBody:
        sharedClient().sendCommand(player.id, QStringLiteral("play_pause"));
        break;
    case HitKind::Volume:
        m_volumeSliderPlayerId = m_volumeSliderPlayerId == player.id ? QString() : player.id;
        m_isVolumeSliderDragging = false;
        break;
    case HitKind::VolumeSlider:
        m_isVolumeSliderDragging = true;
        sharedClient().sendCommand(
            player.id, QStringLiteral("set_volume"),
            volumeAtPosition(layout.cards[static_cast<size_t>(hit.cardIndex)].seekRect,
                             event->position().x()));
        break;
    case HitKind::None:
    case HitKind::PauseAll:
        break;
    }
    event->accept();
    update();
}

void MediaMenuWindow::mouseReleaseEvent(QMouseEvent *event) {
    m_isVolumeSliderDragging = false;
    QWidget::mouseReleaseEvent(event);
}

void MediaMenuWindow::mouseMoveEvent(QMouseEvent *event) {
    m_lastHoverPos = event->position();
    if (!m_isMenuHost) {
        return;
    }

    if (m_isVolumeSliderDragging && (event->buttons() & Qt::LeftButton)) {
        const auto &players = sharedClient().players();
        const auto player = std::find_if(players.cbegin(), players.cend(), [this](const auto &item) {
            return item.id == m_volumeSliderPlayerId;
        });
        const Layout layout = computeLayout(rect());
        const auto card = std::find_if(layout.cards.cbegin(), layout.cards.cend(), [this](const auto &item) {
            return item.playerId == m_volumeSliderPlayerId;
        });
        if (player != players.cend() && card != layout.cards.cend()) {
            sharedClient().sendCommand(
                player->id, QStringLiteral("set_volume"),
                volumeAtPosition(card->seekRect, event->position().x()));
            update();
        }
        return;
    }

    const Layout layout = computeLayout(rect());
    const HitResult hit = hitTest(layout, m_lastHoverPos);
    setCursor(hit.kind == HitKind::None ? Qt::ArrowCursor : Qt::PointingHandCursor);
    update();
}

void MediaMenuWindow::wheelEvent(QWheelEvent *event) {
    if (!m_isMenuHost) {
        return;
    }
    const int delta = event->angleDelta().y();
    if (delta == 0) {
        return;
    }

    const Layout layout = computeLayout(rect());
    const HitResult hit = hitTest(layout, event->position());
    const auto &players = sharedClient().players();
    if (hit.cardIndex >= 0 && hit.cardIndex < players.size()) {
        sharedClient().sendCommand(players.at(hit.cardIndex).id, QStringLiteral("seek_by"),
                                   delta > 0 ? 3.0 : -3.0);
        event->accept();
        return;
    }

    if (layout.maxScroll > 0.0) {
        m_scrollOffset = std::clamp(m_scrollOffset - (delta > 0 ? 40.0 : -40.0), 0.0,
                                    layout.maxScroll);
        update();
    }
}

void MediaMenuWindow::keyPressEvent(QKeyEvent *event) {
    const auto &players = sharedClient().players();
    switch (event->key()) {
    case Qt::Key_Escape:
        closeAllWindows();
        return;
    case Qt::Key_Down:
    case Qt::Key_J:
        if (!players.isEmpty()) {
            m_selectedIndex = (m_selectedIndex + 1) % players.size();
            m_selectedPlayerId = players.at(m_selectedIndex).id;
            update();
        }
        return;
    case Qt::Key_Up:
    case Qt::Key_K:
        if (!players.isEmpty()) {
            m_selectedIndex = (m_selectedIndex - 1 + players.size()) % players.size();
            m_selectedPlayerId = players.at(m_selectedIndex).id;
            update();
        }
        return;
    case Qt::Key_Space:
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (m_selectedIndex >= 0 && m_selectedIndex < players.size()) {
            sharedClient().sendCommand(players.at(m_selectedIndex).id,
                                       QStringLiteral("play_pause"));
        }
        return;
    case Qt::Key_Left:
        if (m_selectedIndex >= 0 && m_selectedIndex < players.size()) {
            sharedClient().sendCommand(players.at(m_selectedIndex).id,
                                       QStringLiteral("seek_by"), -5.0);
        }
        return;
    case Qt::Key_Right:
        if (m_selectedIndex >= 0 && m_selectedIndex < players.size()) {
            sharedClient().sendCommand(players.at(m_selectedIndex).id,
                                       QStringLiteral("seek_by"), 5.0);
        }
        return;
    case Qt::Key_M:
        if (m_selectedIndex >= 0 && m_selectedIndex < players.size()) {
            sharedClient().sendCommand(players.at(m_selectedIndex).id,
                                       QStringLiteral("toggle_mute"));
        }
        return;
    case Qt::Key_O:
    case Qt::Key_T:
        if (m_selectedIndex >= 0 && m_selectedIndex < players.size()) {
            focusPlayer(players.at(m_selectedIndex));
        }
        return;
    case Qt::Key_N:
    case Qt::Key_P:
        if (m_selectedIndex >= 0 && m_selectedIndex < players.size()) {
            const BrowserMediaPlayer &player = players.at(m_selectedIndex);
            sharedClient().sendCommand(player.id,
                                       event->key() == Qt::Key_N ? QStringLiteral("next")
                                                                 : QStringLiteral("previous"));
        }
        return;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

void MediaMenuWindow::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.fillRect(rect(), QColor(0, 0, 0, 1));

    if (!m_isMenuHost) {
        bool anyHost = false;
        for (auto *w : s_instances) {
            if (w->m_isMenuHost) {
                anyHost = true;
                break;
            }
        }
        if (!anyHost) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - m_startTime)
                                     .count();
            if (elapsed > 120) {
                if (s_instances.size() == 1 ||
                    m_targetScreen == QGuiApplication::primaryScreen()) {
                    m_isMenuHost = true;
                    m_cursorPos = rect().center();
                    QTimer::singleShot(0, this, [this]() {
                        raise();
                        activateWindow();
                    });
                } else {
                    return;
                }
            } else {
                QTimer::singleShot(10, this, [this]() { update(); });
                return;
            }
        } else {
            return;
        }
    }

    if (!m_cursorPos.has_value()) {
        m_cursorPos = rect().center();
    }

    const Layout layout = computeLayout(rect());
    const HitResult hit = hitTest(layout, m_lastHoverPos);
    const QList<BrowserMediaPlayer> &players = sharedClient().players();
    updateCloseButtons(layout);

    // Panel shadow + container
    const QRectF shadowRect = layout.panelRect.adjusted(-3.0, -4.0 + 2.0, 3.0, 4.0 + 2.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(SHADOW_COLOR);
    painter.drawRoundedRect(shadowRect, 12.0, 12.0);

    painter.setPen(QPen(BORDER_COLOR, 1.2));
    painter.setBrush(PANEL_BG);
    painter.drawRoundedRect(layout.panelRect, 10.0, 10.0);

    // Header
    const QRectF headerArea(layout.panelRect.left() + kPanelMargin,
                            layout.panelRect.top() + kPanelMargin,
                            layout.panelRect.width() - 2.0 * kPanelMargin, kHeaderHeight);
    QFont titleFont(m_uiFontFamily);
    titleFont.setPointSizeF(11.0);
    titleFont.setBold(true);
    painter.setFont(titleFont);
    painter.setPen(TEXT_COLOR);
    painter.drawText(headerArea, Qt::AlignLeft | Qt::AlignVCenter,
                     QStringLiteral("Media"));

    QFont badgeFont(m_uiFontFamily);
    badgeFont.setPointSizeF(8.5);
    badgeFont.setBold(true);
    if (!sharedClient().isBridgeConnected()) {
        const bool daemonOffline = !sharedClient().isDaemonConnected();
        const QString statusText = daemonOffline ? QStringLiteral("daemon offline")
                                                 : QStringLiteral("Chrome disconnected");
        const QColor statusCol = CommonUi::themeColor(
            daemonOffline ? CommonUi::ColorRole::Error : CommonUi::ColorRole::Warning);

        const QFontMetricsF titleFm(titleFont);
        const double badgeLeft =
            headerArea.left() + titleFm.horizontalAdvance(QStringLiteral("Media")) + 10.0;
        const QFontMetricsF badgeFm(badgeFont);
        const double badgeW = badgeFm.horizontalAdvance(statusText) + 14.0;
        const QRectF badgeRect(badgeLeft, headerArea.center().y() - 10.0, badgeW, 20.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(CommonUi::tintedSurface(statusCol, 0.25));
        painter.drawRoundedRect(badgeRect, 10.0, 10.0);
        painter.setFont(badgeFont);
        painter.setPen(statusCol);
        painter.drawText(badgeRect, Qt::AlignCenter, statusText);
    }

    if (layout.pauseAllBtn.isValid()) {
        const bool hovered = hit.kind == HitKind::PauseAll;
        painter.setPen(QPen(hovered ? BUTTON_HOVER_BORDER : BORDER_COLOR, 1.0));
        painter.setBrush(hovered ? BUTTON_HOVER_BG : BUTTON_NORMAL_BG);
        painter.drawRoundedRect(layout.pauseAllBtn, 5.0, 5.0);
        painter.setFont(badgeFont);
        painter.setPen(TEXT_COLOR);
        painter.drawText(layout.pauseAllBtn, Qt::AlignCenter, QStringLiteral("Pause all"));
    }

    const double sepY = headerArea.bottom() + 4.0;
    painter.setPen(QPen(BORDER_COLOR, 1.0));
    painter.drawLine(QPointF(headerArea.left(), sepY), QPointF(headerArea.right(), sepY));

    // Empty state
    if (players.isEmpty()) {
        QFont emptyFont(m_uiFontFamily);
        emptyFont.setPointSizeF(9.5);
        painter.setFont(emptyFont);
        painter.setPen(MUTED_TEXT_COLOR);
        const QString msg =
            !sharedClient().isDaemonConnected()
                ? QStringLiteral("watchers daemon is not running.\nStart with: systemctl --user start watchers.service")
                : (!sharedClient().isBridgeConnected()
                       ? QStringLiteral("Chrome extension not connected.\nLoad apps/watchers/chrome-media-extension and run:\nwatchers media install-host <extension-id>")
                       : QStringLiteral("No active media players.\nStart a browser video or audio player to control it here."));
        painter.drawText(layout.listClipRect, Qt::AlignCenter | Qt::TextWordWrap, msg);
        return;
    }

    // Cards
    painter.save();
    painter.setClipRect(layout.listClipRect);

    for (size_t i = 0; i < layout.cards.size() && static_cast<int>(i) < players.size(); ++i) {
        const CardLayout &card = layout.cards[i];
        if (card.cardRect.bottom() < layout.listClipRect.top() ||
            card.cardRect.top() > layout.listClipRect.bottom()) {
            continue;
        }
        const BrowserMediaPlayer &p = players.at(static_cast<int>(i));
        const bool selected = static_cast<int>(i) == m_selectedIndex;
        const bool cardHovered = hit.cardIndex == static_cast<int>(i);
        const QRectF previewRect = p.isMpris && !p.isMpv
                                       ? QRectF(card.thumbRect.right() - card.thumbRect.height(),
                                                card.thumbRect.top(), card.thumbRect.height(),
                                                card.thumbRect.height())
                                       : card.thumbRect;

        QColor cardBg = BUTTON_NORMAL_BG;
        QColor cardBorder = BORDER_COLOR;
        if (p.isKdeConnect) {
            cardBg = CommonUi::themeColor(CommonUi::ColorRole::VioletDeep);
        } else if (p.playing) {
            cardBg = CommonUi::tintedSurface(CommonUi::themeColor(CommonUi::ColorRole::Accent), 0.46);
        }
        if (selected || cardHovered) {
            cardBorder = ACCENT_COLOR;
        }
        painter.setPen(QPen(cardBorder, (selected || cardHovered) ? 1.4 : 1.0));
        painter.setBrush(cardBg);
        painter.drawRoundedRect(card.cardRect, 8.0, 8.0);

        // Video frame thumbnail (16:9)
        const QPixmap frame = sharedClient().previewFor(p);
        QPainterPath thumbClip;
        thumbClip.addRoundedRect(previewRect, 5.0, 5.0);
        painter.save();
        painter.setClipPath(thumbClip);
        painter.fillRect(previewRect, CommonUi::themeColor(CommonUi::ColorRole::Surface));
        if (!frame.isNull()) {
            const QPixmap scaled = frame.scaled(previewRect.size().toSize(),
                                                Qt::KeepAspectRatioByExpanding,
                                                Qt::SmoothTransformation);
            const QRect srcRect(
                std::max(0, (scaled.width() - static_cast<int>(previewRect.width())) / 2),
                std::max(0, (scaled.height() - static_cast<int>(previewRect.height())) / 2),
                static_cast<int>(previewRect.width()),
                static_cast<int>(previewRect.height()));
            painter.drawPixmap(previewRect.topLeft(), scaled, srcRect);
        } else {
            QFont phFont(m_uiFontFamily);
            phFont.setPointSizeF(8.0);
            painter.setFont(phFont);
            painter.setPen(MUTED_TEXT_COLOR);
            painter.drawText(previewRect, Qt::AlignCenter,
                             p.site.isEmpty() ? QStringLiteral("No frame") : p.site.toUpper());
        }
        painter.restore();

        painter.setPen(QPen(BORDER_COLOR, 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(previewRect, 5.0, 5.0);

        // Status pill on thumbnail
        const QString stateLabel = p.live ? (p.playing ? QStringLiteral("LIVE") : QStringLiteral("PAUSED"))
                                          : (p.playing ? QStringLiteral("PLAYING") : QStringLiteral("PAUSED"));
        const QColor stateColor = p.live && p.playing
                                      ? CommonUi::themeColor(CommonUi::ColorRole::Error)
                                      : (p.playing ? CommonUi::themeColor(CommonUi::ColorRole::Success)
                                                   : CommonUi::themeColor(CommonUi::ColorRole::Warning));
        QFont pillFont(m_uiFontFamily);
        pillFont.setPointSizeF(7.2);
        pillFont.setBold(true);
        const QFontMetricsF pillFm(pillFont);
        const double pw = pillFm.horizontalAdvance(stateLabel) + 10.0;
        const QRectF pillRect(previewRect.left() + 4.0, previewRect.top() + 4.0, pw, 15.0);
        painter.setPen(Qt::NoPen);
        QColor pillInk = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
        pillInk.setAlpha(205);
        painter.setBrush(pillInk);
        painter.drawRoundedRect(pillRect, 4.0, 4.0);
        painter.setFont(pillFont);
        painter.setPen(stateColor);
        painter.drawText(pillRect, Qt::AlignCenter, stateLabel);

        // Title & channel/site metadata
        const double textLeft = card.thumbRect.right() + 10.0;
        const double textWidth = std::max(40.0, card.cardRect.right() - 8.0 - textLeft);

        QFont cardTitleFont(m_uiFontFamily);
        cardTitleFont.setPointSizeF(9.8);
        cardTitleFont.setBold(true);
        const QFontMetricsF ctFm(cardTitleFont);
        const QString titleText = p.title.isEmpty() ? p.url : p.title;
        const QString elidedTitle = ctFm.elidedText(titleText, Qt::ElideRight, textWidth);
        painter.setFont(cardTitleFont);
        painter.setPen(TEXT_COLOR);
        painter.drawText(QRectF(textLeft, card.cardRect.top() + 6.0, textWidth, 18.0),
                         Qt::AlignLeft | Qt::AlignVCenter, elidedTitle);

        QString sub = p.artist;
        if (!p.site.isEmpty() && (sub.isEmpty() || !p.isMpris)) {
            sub = sub.isEmpty() ? p.site : QStringLiteral("%1 · %2").arg(sub, p.site);
        }
        QFont subFont(m_uiFontFamily);
        subFont.setPointSizeF(8.3);
        const QFontMetricsF subFm(subFont);
        painter.setFont(subFont);
        painter.setPen(MUTED_TEXT_COLOR);
        painter.drawText(QRectF(textLeft, card.cardRect.top() + 25.0, textWidth, 16.0),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         subFm.elidedText(sub, Qt::ElideRight, textWidth));

        const bool volumeSliderOpen = p.id == m_volumeSliderPlayerId;
        if (volumeSliderOpen) {
            const QRectF track = volumeTrackRect(card.seekRect);
            const QRectF trackBounds(track.left(), card.seekRect.center().y() - 2.5,
                                     track.width(), 5.0);
            const double frac = std::clamp(p.volume, 0.0, 1.0);
            painter.setPen(Qt::NoPen);
            QColor trackInk = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
            trackInk.setAlpha(55);
            painter.setBrush(trackInk);
            painter.drawRoundedRect(trackBounds, 2.5, 2.5);
            if (frac > 0.0) {
                painter.setBrush(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
                painter.drawRoundedRect(QRectF(trackBounds.left(), trackBounds.top(),
                                               trackBounds.width() * frac,
                                               trackBounds.height()),
                                        2.5, 2.5);
            }
            const double knobX = trackBounds.left() + trackBounds.width() * frac;
            painter.setBrush(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
            painter.drawEllipse(QPointF(knobX, trackBounds.center().y()), 5.0, 5.0);

            QFont volumeFont(m_uiFontFamily);
            volumeFont.setPointSizeF(7.8);
            painter.setFont(volumeFont);
            painter.setPen(MUTED_TEXT_COLOR);
            painter.drawText(QRectF(track.right() + 4.0, card.seekRect.top(),
                                    card.seekRect.right() - track.right() - 4.0,
                                    card.seekRect.height()),
                             Qt::AlignRight | Qt::AlignVCenter, formatVolumeDb(p.volume));
        } else if (p.canSeek && p.duration > 0.0) {
            // Progress bar sits above the action row; its timestamp is drawn below.
            const QRectF barBounds(card.seekRect.left(), card.seekRect.center().y() - 2.5,
                                   std::max(20.0, card.seekRect.width()), 5.0);
            const double frac = std::clamp(p.position / p.duration, 0.0, 1.0);

            painter.setPen(Qt::NoPen);
            QColor progressTrack = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
            progressTrack.setAlpha(35);
            painter.setBrush(progressTrack);
            painter.drawRoundedRect(barBounds, 2.5, 2.5);
            if (frac > 0.0) {
                painter.setBrush(ACCENT_COLOR);
                painter.drawRoundedRect(QRectF(barBounds.left(), barBounds.top(),
                                               barBounds.width() * frac, barBounds.height()),
                                        2.5, 2.5);
            }

        }

        if (p.canSeek && p.duration > 0.0) {
            const QString timeStr = QStringLiteral("%1 / %2")
                                        .arg(formatMediaTime(p.position),
                                             formatMediaTime(p.duration));
            QFont timeFont(m_uiFontFamily);
            timeFont.setPointSizeF(7.8);
            painter.setFont(timeFont);
            painter.setPen(MUTED_TEXT_COLOR);
            painter.drawText(card.timeRect, Qt::AlignCenter, timeStr);
        } else if (p.live) {
            QFont timeFont(m_uiFontFamily);
            timeFont.setPointSizeF(7.8);
            painter.setFont(timeFont);
            painter.setPen(MUTED_TEXT_COLOR);
            painter.drawText(card.timeRect, Qt::AlignCenter, QStringLiteral("Live stream"));
        }

        // Action buttons
        auto drawActionBtn = [&](const QRectF &r, const QString &label, HitKind kind,
                                 const QColor &activeAccent = QColor()) {
            const bool hovered =
                hit.cardIndex == static_cast<int>(i) && hit.kind == kind;
            QColor bg = activeAccent.isValid()
                            ? CommonUi::tintedSurface(activeAccent, 0.28)
                            : BUTTON_ACTIVE_BG;
            QColor border = BORDER_COLOR;
            if (hovered) {
                bg = BUTTON_HOVER_BG;
                border = BUTTON_HOVER_BORDER;
            }
            painter.setPen(QPen(border, hovered ? 1.2 : 0.9));
            painter.setBrush(bg);
            painter.drawRoundedRect(r, 4.0, 4.0);

            QFont bFont(m_uiFontFamily);
            bFont.setPointSizeF(8.0);
            bFont.setBold(true);
            painter.setFont(bFont);
            painter.setPen(TEXT_COLOR);
            painter.drawText(r, Qt::AlignCenter, label);
        };

        drawActionBtn(card.volumeBtn, QString(), HitKind::Volume,
                      volumeSliderOpen ? ACCENT_COLOR : QColor());
        drawVolumeIcon(painter, card.volumeBtn, p.muted || p.volume <= 0.0);
        if (p.paused) {
            QPainterPath cardMask;
            cardMask.addRoundedRect(card.cardRect, 8.0, 8.0);
            painter.fillPath(cardMask, pausedOverlayColor());
        }
    }

    painter.restore();
}

