#include "mediamenuwindow.h"

#include <QDBusConnection>
#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QMetaType>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <utility>

namespace {

constexpr auto kMprisPrefix = "org.mpris.MediaPlayer2.";
constexpr auto kMprisPath = "/org/mpris/MediaPlayer2";
constexpr auto kMprisRoot = "org.mpris.MediaPlayer2";
constexpr auto kMprisPlayer = "org.mpris.MediaPlayer2.Player";
constexpr auto kProperties = "org.freedesktop.DBus.Properties";

struct MprisRefreshRound {
    quint64 serial = 0;
    int remainingServices = 0;
    QList<BrowserMediaPlayer> players;
};

struct MprisServiceProperties {
    QString service;
    QVariantMap root;
    QVariantMap player;
    int remainingInterfaces = 2;
    std::shared_ptr<MprisRefreshRound> round;
};

QVariant unwrapDbusVariant(QVariant value) {
    if (value.metaType().id() == qMetaTypeId<QDBusVariant>()) {
        return value.value<QDBusVariant>().variant();
    }
    return value;
}

QVariant property(const QVariantMap &properties, const QString &name) {
    return unwrapDbusVariant(properties.value(name));
}

QString propertyString(const QVariantMap &properties, const QString &name) {
    return property(properties, name).toString();
}

bool propertyBool(const QVariantMap &properties, const QString &name) {
    return property(properties, name).toBool();
}

bool isBrowserMprisProvider(const MprisServiceProperties &service) {
    const QString busEntry =
        service.service.mid(QString::fromLatin1(kMprisPrefix).size()).section('.', 0, 0);
    // Browser MPRIS providers duplicate the richer per-tab extension entries;
    // playerctld only proxies another player's controls.
    if (busEntry == QLatin1String("playerctld") ||
        service.service.contains(QLatin1String("plasma-browser-integration"))) {
        return true;
    }

    const QString identity = propertyString(service.root, QStringLiteral("Identity")).toLower();
    const QString desktopEntry =
        propertyString(service.root, QStringLiteral("DesktopEntry")).toLower();
    static const QStringList browserNames = {
        QStringLiteral("chrome"), QStringLiteral("google chrome"),
        QStringLiteral("google-chrome"), QStringLiteral("chromium"),
        QStringLiteral("chromium-browser"), QStringLiteral("org.chromium.chromium"),
        QStringLiteral("brave"), QStringLiteral("brave-browser"),
        QStringLiteral("firefox"), QStringLiteral("microsoft edge"),
        QStringLiteral("microsoft-edge"), QStringLiteral("msedge"), QStringLiteral("opera"),
        QStringLiteral("vivaldi")};
    return browserNames.contains(busEntry.toLower()) || browserNames.contains(identity) ||
           browserNames.contains(desktopEntry);
}

QStringList artistNames(const QVariant &value) {
    const QVariant unwrapped = unwrapDbusVariant(value);
    QStringList sourceArtists;
    if (unwrapped.metaType().id() == qMetaTypeId<QDBusArgument>()) {
        sourceArtists = qdbus_cast<QStringList>(unwrapped.value<QDBusArgument>());
    } else if (unwrapped.metaType().id() == QMetaType::fromType<QStringList>().id()) {
        sourceArtists = unwrapped.toStringList();
    } else {
        for (const QVariant &artist : unwrapped.toList()) {
            sourceArtists.append(artist.toString());
        }
        if (sourceArtists.isEmpty() &&
            unwrapped.metaType().id() == QMetaType::fromType<QString>().id()) {
            sourceArtists.append(unwrapped.toString());
        }
    }

    QStringList artists;
    for (const QString &sourceArtist : sourceArtists) {
        const QStringList splitArtists = sourceArtist.split(QLatin1Char(';'), Qt::SkipEmptyParts);
        for (const QString &artist : splitArtists) {
            const QString trimmedArtist = artist.trimmed();
            if (!trimmedArtist.isEmpty()) {
                artists.append(trimmedArtist);
            }
        }
    }
    return artists;
}

QString trackId(const QVariant &value) {
    const QVariant unwrapped = unwrapDbusVariant(value);
    if (unwrapped.metaType().id() == qMetaTypeId<QDBusObjectPath>()) {
        return unwrapped.value<QDBusObjectPath>().path();
    }
    return unwrapped.toString();
}

BrowserMediaPlayer makeMprisPlayer(const MprisServiceProperties &service) {
    const QVariant metadataValue = property(service.player, QStringLiteral("Metadata"));
    const QVariantMap metadata = metadataValue.metaType().id() == qMetaTypeId<QDBusArgument>()
                                     ? qdbus_cast<QVariantMap>(metadataValue.value<QDBusArgument>())
                                     : metadataValue.toMap();
    const QString identity = propertyString(service.root, QStringLiteral("Identity"));
    const QString desktopEntry = propertyString(service.root, QStringLiteral("DesktopEntry"));
    const QString busEntry =
        service.service.mid(QString::fromLatin1(kMprisPrefix).size()).section('.', 0, 0);

    BrowserMediaPlayer player;
    player.id = QStringLiteral("mpris:%1").arg(service.service);
    player.site = !identity.isEmpty() ? identity
                                      : (!desktopEntry.isEmpty() ? desktopEntry : busEntry);
    player.title = property(metadata, QStringLiteral("xesam:title")).toString();
    if (player.title.isEmpty()) {
        player.title = player.site;
    }
    player.artist = artistNames(property(metadata, QStringLiteral("xesam:artist"))).join(
        QStringLiteral(", "));
    player.url = property(metadata, QStringLiteral("xesam:url")).toString();
    player.artworkUrl = property(metadata, QStringLiteral("mpris:artUrl")).toString();
    player.mprisService = service.service;
    player.mprisTrackId = trackId(property(metadata, QStringLiteral("mpris:trackid")));
    player.isMpris = true;
    player.isMpv = busEntry == QLatin1String("mpv");
    player.isKdeConnect = service.service.contains(QStringLiteral("kdeconnect"),
                                                  Qt::CaseInsensitive) ||
                          identity.contains(QStringLiteral("kde connect"),
                                             Qt::CaseInsensitive) ||
                          desktopEntry.contains(QStringLiteral("kdeconnect"),
                                                Qt::CaseInsensitive);
    player.canRaise = propertyBool(service.root, QStringLiteral("CanRaise"));
    player.canGoNext = propertyBool(service.player, QStringLiteral("CanGoNext"));
    player.canGoPrevious = propertyBool(service.player, QStringLiteral("CanGoPrevious"));

    const QString status = propertyString(service.player, QStringLiteral("PlaybackStatus"));
    player.playing = status == QLatin1String("Playing");
    player.paused = status == QLatin1String("Paused");
    player.canSeek = propertyBool(service.player, QStringLiteral("CanSeek"));
    player.position = property(service.player, QStringLiteral("Position")).toLongLong() / 1'000'000.0;
    player.duration = property(metadata, QStringLiteral("mpris:length")).toLongLong() / 1'000'000.0;
    player.volume = std::clamp(property(service.player, QStringLiteral("Volume")).toDouble(), 0.0, 1.0);
    player.muted = player.volume <= 0.0;
    player.lastPlayedAtMs = QDateTime::currentMSecsSinceEpoch();
    return player;
}

void requestProperties(QObject *context, const QString &service, const QString &interfaceName,
                       std::function<void(QVariantMap)> completed) {
    QDBusMessage message = QDBusMessage::createMethodCall(
        service, QString::fromLatin1(kMprisPath), QString::fromLatin1(kProperties),
        QStringLiteral("GetAll"));
    message << interfaceName;
    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(message, 500), context);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, context,
                     [watcher, completed = std::move(completed)]() mutable {
                         QDBusPendingReply<QVariantMap> reply = *watcher;
                         watcher->deleteLater();
                         completed(reply.isError() ? QVariantMap() : reply.value());
                     });
}

void sendMprisCall(const QString &service, const QString &interfaceName, const QString &method,
                   const QList<QVariant> &arguments = {}) {
    QDBusMessage message = QDBusMessage::createMethodCall(
        service, QString::fromLatin1(kMprisPath), interfaceName, method);
    message.setArguments(arguments);
    QDBusConnection::sessionBus().asyncCall(message, 500);
}

} // namespace

void MediaHubClient::refreshMprisPlayers() {
    const quint64 serial = ++m_mprisRefreshSerial;
    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
        QStringLiteral("org.freedesktop.DBus"), QStringLiteral("ListNames"));
    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(message, 500), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, serial]() {
        QDBusPendingReply<QStringList> reply = *watcher;
        watcher->deleteLater();
        if (reply.isError() || serial != m_mprisRefreshSerial) {
            return;
        }

        QStringList services;
        for (const QString &name : reply.value()) {
            if (name.startsWith(QLatin1String(kMprisPrefix))) {
                services.append(name);
            }
        }
        if (services.isEmpty()) {
            m_mprisPlayers.clear();
            refreshMpvPreviews();
            rebuildPlayers();
            return;
        }

        auto round = std::make_shared<MprisRefreshRound>();
        round->serial = serial;
        round->remainingServices = services.size();
        for (const QString &service : services) {
            auto properties = std::make_shared<MprisServiceProperties>();
            properties->service = service;
            properties->round = round;

            const auto finishService = [this, properties]() {
                if (--properties->remainingInterfaces != 0) {
                    return;
                }

                const QString status =
                    propertyString(properties->player, QStringLiteral("PlaybackStatus"));
                if (!isBrowserMprisProvider(*properties) &&
                    (status == QLatin1String("Playing") || status == QLatin1String("Paused"))) {
                    watchMprisService(properties->service);
                    properties->round->players.append(makeMprisPlayer(*properties));
                }

                auto &refresh = *properties->round;
                if (--refresh.remainingServices == 0 && refresh.serial == m_mprisRefreshSerial) {
                    std::stable_sort(refresh.players.begin(), refresh.players.end(),
                                     [](const BrowserMediaPlayer &left,
                                        const BrowserMediaPlayer &right) {
                                         return left.site.localeAwareCompare(right.site) < 0;
                                     });
                    m_mprisPlayers = std::move(refresh.players);
                    refreshMpvPreviews();
                    rebuildPlayers();
                }
            };

            requestProperties(this, service, QString::fromLatin1(kMprisRoot),
                              [properties, finishService](QVariantMap root) {
                                  properties->root = std::move(root);
                                  finishService();
                              });
            requestProperties(this, service, QString::fromLatin1(kMprisPlayer),
                              [properties, finishService](QVariantMap player) {
                                  properties->player = std::move(player);
                                  finishService();
                              });
        }
    });
}

void MediaHubClient::watchMprisService(const QString &service) {
    if (m_mprisSignalServices.contains(service)) {
        return;
    }

    const bool connected = QDBusConnection::sessionBus().connect(
        service, QString::fromLatin1(kMprisPath), QString::fromLatin1(kProperties),
        QStringLiteral("PropertiesChanged"), QStringLiteral("sa{sv}as"), this,
        SLOT(onMprisPropertiesChanged(QString,QVariantMap,QStringList)));
    if (connected) {
        m_mprisSignalServices.insert(service);
    }
}

void MediaHubClient::onMprisPropertiesChanged(const QString &interfaceName,
                                              const QVariantMap &changedProperties,
                                              const QStringList &invalidatedProperties) {
    if (interfaceName != QLatin1String(kMprisPlayer)) {
        return;
    }

    const QString playbackStatus = QStringLiteral("PlaybackStatus");
    const QString metadata = QStringLiteral("Metadata");
    if (changedProperties.contains(playbackStatus) ||
        invalidatedProperties.contains(playbackStatus) || changedProperties.contains(metadata) ||
        invalidatedProperties.contains(metadata)) {
        refreshMprisPlayers();
    }
}

void MediaHubClient::rebuildPlayers() {
    QList<BrowserMediaPlayer> incoming = m_browserPlayers;
    incoming.append(m_mprisPlayers);

    // The two sources report independently. Insert newly discovered playing
    // cards ahead of the paused group while keeping every existing card in
    // its original group and relative order for this opening of the menu.
    QHash<QString, qsizetype> previousOrder;
    for (qsizetype i = 0; i < m_players.size(); ++i) {
        previousOrder.insert(m_players.at(i).id, i);
    }
    QSet<QString> discoveredPlaying;
    for (const BrowserMediaPlayer &player : incoming) {
        if (previousOrder.contains(player.id) ? m_playersDiscoveredPlaying.contains(player.id)
                                              : player.playing) {
            discoveredPlaying.insert(player.id);
        }
    }
    const auto order = [&](const BrowserMediaPlayer &player) {
        return std::pair{!discoveredPlaying.contains(player.id),
                         previousOrder.value(player.id, m_players.size())};
    };
    std::stable_sort(incoming.begin(), incoming.end(),
                     [&](const BrowserMediaPlayer &left, const BrowserMediaPlayer &right) {
                         return order(left) < order(right);
                     });
    m_playersDiscoveredPlaying = std::move(discoveredPlaying);
    m_players = std::move(incoming);

    for (const BrowserMediaPlayer &player : m_mprisPlayers) {
        requestArtworkIfNeeded(player);
    }
    emit stateUpdated();
}

void MediaHubClient::sendBrowserCommand(const QString &playerId, const QString &action,
                                        std::optional<double> value) {
    if (!m_socket || m_socket->state() != QLocalSocket::ConnectedState) {
        return;
    }
    QJsonObject object;
    object.insert(QStringLiteral("type"), QStringLiteral("command"));
    object.insert(QStringLiteral("id"), playerId);
    object.insert(QStringLiteral("action"), action);
    if (value.has_value()) {
        object.insert(QStringLiteral("value"), *value);
    }
    QByteArray line = QJsonDocument(object).toJson(QJsonDocument::Compact);
    line.append('\n');
    m_socket->write(line);
    m_socket->flush();
}

void MediaHubClient::sendMprisCommand(const BrowserMediaPlayer &player, const QString &action,
                                      std::optional<double> value) {
    const QString service = player.mprisService;
    const QString playerInterface = QString::fromLatin1(kMprisPlayer);
    if (action == QLatin1String("play_pause")) {
        sendMprisCall(service, playerInterface, QStringLiteral("PlayPause"));
    } else if (action == QLatin1String("play")) {
        sendMprisCall(service, playerInterface, QStringLiteral("Play"));
    } else if (action == QLatin1String("pause")) {
        sendMprisCall(service, playerInterface, QStringLiteral("Pause"));
    } else if (action == QLatin1String("stop")) {
        sendMprisCall(service, playerInterface, QStringLiteral("Stop"));
    } else if (action == QLatin1String("seek_by") && player.canSeek && value.has_value()) {
        sendMprisCall(service, playerInterface, QStringLiteral("Seek"),
                      {QVariant::fromValue<qlonglong>(
                          static_cast<qlonglong>(std::llround(*value * 1'000'000.0)))});
    } else if (action == QLatin1String("seek") && player.canSeek && value.has_value() &&
               !player.mprisTrackId.isEmpty()) {
        sendMprisCall(service, playerInterface, QStringLiteral("SetPosition"),
                      {QVariant::fromValue(QDBusObjectPath(player.mprisTrackId)),
                       QVariant::fromValue<qlonglong>(
                           static_cast<qlonglong>(std::llround(*value * 1'000'000.0)))});
    } else if (action == QLatin1String("next") && player.canGoNext) {
        sendMprisCall(service, playerInterface, QStringLiteral("Next"));
    } else if (action == QLatin1String("previous") && player.canGoPrevious) {
        sendMprisCall(service, playerInterface, QStringLiteral("Previous"));
    } else if (action == QLatin1String("switch_tab") && player.canRaise) {
        sendMprisCall(service, QString::fromLatin1(kMprisRoot), QStringLiteral("Raise"));
    } else if (action == QLatin1String("set_volume") && value.has_value()) {
        const double volume = std::clamp(*value, 0.0, 1.0);
        QDBusMessage message = QDBusMessage::createMethodCall(
            service, QString::fromLatin1(kMprisPath), QString::fromLatin1(kProperties),
            QStringLiteral("Set"));
        message << playerInterface << QStringLiteral("Volume")
                << QVariant::fromValue(QDBusVariant(volume));
        QDBusConnection::sessionBus().asyncCall(message, 500);
    } else if (action == QLatin1String("toggle_mute")) {
        double volume = player.volume;
        if (volume > 0.0) {
            m_mprisPreMuteVolume.insert(player.id, volume);
            volume = 0.0;
        } else {
            volume = m_mprisPreMuteVolume.value(player.id, 1.0);
        }
        sendMprisCommand(player, QStringLiteral("set_volume"), volume);
    }
}

void MediaHubClient::sendCommand(const QString &playerId, const QString &action,
                                 std::optional<double> value) {
    const auto mprisPlayer = std::find_if(
        m_mprisPlayers.cbegin(), m_mprisPlayers.cend(),
        [&playerId](const BrowserMediaPlayer &player) { return player.id == playerId; });

    if (action == QLatin1String("pause_all")) {
        for (const BrowserMediaPlayer &player : m_mprisPlayers) {
            if (player.playing) {
                sendMprisCommand(player, QStringLiteral("pause"), std::nullopt);
            }
        }
        sendBrowserCommand(playerId, action, value);
        return;
    }

    if (action == QLatin1String("solo")) {
        for (const BrowserMediaPlayer &player : m_mprisPlayers) {
            if (player.id != playerId && player.playing) {
                sendMprisCommand(player, QStringLiteral("pause"), std::nullopt);
            }
        }
        if (mprisPlayer != m_mprisPlayers.cend()) {
            sendBrowserCommand(QString(), QStringLiteral("pause_all"), std::nullopt);
            sendMprisCommand(*mprisPlayer, QStringLiteral("play"), std::nullopt);
        } else {
            sendBrowserCommand(playerId, action, value);
        }
        return;
    }

    if (mprisPlayer != m_mprisPlayers.cend()) {
        sendMprisCommand(*mprisPlayer, action, value);
        return;
    }
    sendBrowserCommand(playerId, action, value);
}
