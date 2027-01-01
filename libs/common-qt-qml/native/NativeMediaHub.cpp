#include "NativeMediaHub.h"

#include <QImage>
#include <QSet>

#include <algorithm>

NativeMediaHub::NativeMediaHub(QObject *parent) : QAbstractListModel(parent) {
    connect(&m_client, &MediaHubClient::stateUpdated, this, &NativeMediaHub::syncFromClient);
    syncFromClient();
}

NativeMediaHub::~NativeMediaHub() {
    if (m_streaming) {
        m_client.sendCommand(QString(), QStringLiteral("stop_stream"));
    }
}

int NativeMediaHub::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

QVariant NativeMediaHub::data(const QModelIndex &modelIndex, int role) const {
    if (!modelIndex.isValid() || modelIndex.column() != 0 || modelIndex.row() < 0 ||
        modelIndex.row() >= m_rows.size()) {
        return {};
    }
    const QByteArray name = roleNames().value(role);
    if (name.isEmpty()) {
        return {};
    }
    return m_rows.at(modelIndex.row()).value(QString::fromLatin1(name));
}

namespace {

struct MediaRoleProjection {
    int role;
    const char *name;
    QVariant (*value)(const BrowserMediaPlayer &);
};

template <auto Member>
QVariant playerValue(const BrowserMediaPlayer &player) {
    return QVariant::fromValue(player.*Member);
}

constexpr MediaRoleProjection mediaRoles[] = {
    {NativeMediaHub::PlayerIdRole, "playerId", playerValue<&BrowserMediaPlayer::id>},
    {NativeMediaHub::TabIdRole, "tabId", playerValue<&BrowserMediaPlayer::tabId>},
    {NativeMediaHub::SiteRole, "site", playerValue<&BrowserMediaPlayer::site>},
    {NativeMediaHub::TitleRole, "title", playerValue<&BrowserMediaPlayer::title>},
    {NativeMediaHub::ArtistRole, "artist", playerValue<&BrowserMediaPlayer::artist>},
    {NativeMediaHub::UrlRole, "url", playerValue<&BrowserMediaPlayer::url>},
    {NativeMediaHub::PlayingRole, "playing", playerValue<&BrowserMediaPlayer::playing>},
    {NativeMediaHub::PausedRole, "paused", playerValue<&BrowserMediaPlayer::paused>},
    {NativeMediaHub::MutedRole, "muted", playerValue<&BrowserMediaPlayer::muted>},
    {NativeMediaHub::LiveRole, "live", playerValue<&BrowserMediaPlayer::live>},
    {NativeMediaHub::CanSeekRole, "canSeek", playerValue<&BrowserMediaPlayer::canSeek>},
    {NativeMediaHub::PositionRole, "position", playerValue<&BrowserMediaPlayer::position>},
    {NativeMediaHub::DurationRole, "duration", playerValue<&BrowserMediaPlayer::duration>},
    {NativeMediaHub::VolumeRole, "volume", playerValue<&BrowserMediaPlayer::volume>},
    {NativeMediaHub::PlaybackRateRole, "playbackRate", playerValue<&BrowserMediaPlayer::playbackRate>},
    {NativeMediaHub::IsMprisRole, "isMpris", playerValue<&BrowserMediaPlayer::isMpris>},
    {NativeMediaHub::IsMpvRole, "isMpv", playerValue<&BrowserMediaPlayer::isMpv>},
    {NativeMediaHub::CanRaiseRole, "canRaise", playerValue<&BrowserMediaPlayer::canRaise>},
    {NativeMediaHub::CanGoNextRole, "canGoNext", playerValue<&BrowserMediaPlayer::canGoNext>},
    {NativeMediaHub::CanGoPreviousRole, "canGoPrevious", playerValue<&BrowserMediaPlayer::canGoPrevious>},
    {NativeMediaHub::IsKdeConnectRole, "isKdeConnect", playerValue<&BrowserMediaPlayer::isKdeConnect>},
    {NativeMediaHub::MediaWidthRole, "mediaWidth", playerValue<&BrowserMediaPlayer::width>},
    {NativeMediaHub::MediaHeightRole, "mediaHeight", playerValue<&BrowserMediaPlayer::height>},
};

} // namespace

QHash<int, QByteArray> NativeMediaHub::roleNames() const {
    static const auto roles = [] {
        QHash<int, QByteArray> index;
        for (const auto &entry : mediaRoles) {
            index.insert(entry.role, entry.name);
        }
        return index;
    }();
    return roles;
}

int NativeMediaHub::roleForKey(const QString &key) {
    static const auto roles = [] {
        QHash<QString, int> index;
        for (const auto &entry : mediaRoles) {
            index.insert(QString::fromLatin1(entry.name), entry.role);
        }
        return index;
    }();
    return roles.value(key, -1);
}

QVariantMap NativeMediaHub::toRowMap(const BrowserMediaPlayer &player) {
    QVariantMap row;
    for (const auto &entry : mediaRoles) {
        row.insert(QString::fromLatin1(entry.name), entry.value(player));
    }
    return row;
}

void NativeMediaHub::setStreaming(bool streaming) {
    if (m_streaming == streaming) {
        return;
    }
    m_streaming = streaming;
    m_client.sendCommand(QString(),
                         m_streaming ? QStringLiteral("start_stream")
                                     : QStringLiteral("stop_stream"));
    emit streamingChanged();
}

void NativeMediaHub::setUpdatesEnabled(bool enabled) {
    if (m_updatesEnabled == enabled) {
        return;
    }
    m_updatesEnabled = enabled;
    emit updatesEnabledChanged();
    if (m_updatesEnabled && m_pendingSync) {
        syncFromClient();
    }
}

QVariantMap NativeMediaHub::playerAt(int index) const {
    if (index < 0 || index >= m_rows.size()) {
        return {};
    }
    return m_rows.at(index);
}

QImage NativeMediaHub::previewImage(const QString &playerId) {
    const QList<BrowserMediaPlayer> &players = m_client.players();
    const auto player = std::find_if(players.cbegin(), players.cend(),
                                     [&playerId](const BrowserMediaPlayer &item) {
                                         return item.id == playerId;
                                     });
    if (player == players.cend()) {
        return {};
    }
    const QPixmap frame = m_client.previewFor(*player);
    return frame.isNull() ? QImage() : frame.toImage();
}

void NativeMediaHub::sendCommand(const QString &playerId, const QString &action) {
    m_client.sendCommand(playerId, action);
}

void NativeMediaHub::sendCommandWithValue(const QString &playerId, const QString &action,
                                          double value) {
    m_client.sendCommand(playerId, action, value);
}

void NativeMediaHub::pauseAll() {
    m_client.sendCommand(QString(), QStringLiteral("pause_all"));
}

void NativeMediaHub::closePlayer(const QString &playerId) {
    const auto &players = m_client.players();
    const auto player = std::find_if(players.cbegin(), players.cend(),
                                     [&playerId](const BrowserMediaPlayer &item) {
                                         return item.id == playerId;
                                     });
    if (player == players.cend()) {
        return;
    }
    m_client.sendCommand(player->id,
                         !player->isMpris ? QStringLiteral("close_tab")
                                          : QStringLiteral("stop"));
}

void NativeMediaHub::focusPlayer(const QString &playerId) {
    const auto &players = m_client.players();
    const auto player = std::find_if(players.cbegin(), players.cend(),
                                     [&playerId](const BrowserMediaPlayer &item) {
                                         return item.id == playerId;
                                     });
    if (player == players.cend()) {
        return;
    }
    m_client.sendCommand(player->id,
                         player->isMpris && !player->canRaise && player->canGoNext
                             ? QStringLiteral("next")
                             : QStringLiteral("switch_tab"));
}

void NativeMediaHub::syncFromClient() {
    // Connection state must stay live even while row and preview updates are
    // frozen; otherwise a desktop widget that freezes its card list shows a
    // stale "daemon offline" badge after startup.
    const bool nextDaemon = m_client.isDaemonConnected();
    const bool nextBridge = m_client.isBridgeConnected();
    const bool daemonReconnected = !m_daemonConnected && nextDaemon;
    const bool connectionUpdated =
        (nextDaemon != m_daemonConnected) || (nextBridge != m_bridgeConnected);
    m_daemonConnected = nextDaemon;
    m_bridgeConnected = nextBridge;
    if (connectionUpdated) {
        emit connectionChanged();
    }
    if (daemonReconnected && m_streaming) {
        m_client.sendCommand(QString(), QStringLiteral("start_stream"));
    }

    if (!m_updatesEnabled) {
        m_pendingSync = true;
        return;
    }
    m_pendingSync = false;

    const QList<BrowserMediaPlayer> &players = m_client.players();
    QList<QVariantMap> nextRows;
    nextRows.reserve(players.size());
    QSet<QString> currentIds;
    QHash<QString, qint64> nextPreviewKeys;
    int nextPlayingCount = 0;
    for (const BrowserMediaPlayer &player : players) {
        currentIds.insert(player.id);
        if (player.playing) {
            ++nextPlayingCount;
        }
        const QPixmap preview = m_client.previewFor(player);
        nextPreviewKeys.insert(player.id, preview.isNull() ? 0 : preview.cacheKey());
        nextRows.append(toRowMap(player));
    }

    for (int i = static_cast<int>(m_rows.size()) - 1; i >= 0; --i) {
        const QString rowId = m_rows.at(i).value(QStringLiteral("playerId")).toString();
        if (!currentIds.contains(rowId)) {
            beginRemoveRows(QModelIndex(), i, i);
            m_rows.removeAt(i);
            endRemoveRows();
        }
    }

    for (int i = 0; i < nextRows.size(); ++i) {
        const QVariantMap &nextRow = nextRows.at(i);
        const QString nextId = nextRow.value(QStringLiteral("playerId")).toString();

        int existing = -1;
        for (int j = i; j < m_rows.size(); ++j) {
            if (m_rows.at(j).value(QStringLiteral("playerId")).toString() == nextId) {
                existing = j;
                break;
            }
        }

        if (existing < 0) {
            beginInsertRows(QModelIndex(), i, i);
            m_rows.insert(i, nextRow);
            endInsertRows();
            continue;
        }

        if (existing != i) {
            beginMoveRows(QModelIndex(), existing, existing, QModelIndex(), i);
            m_rows.move(existing, i);
            endMoveRows();
        }

        QVariantMap &currentRow = m_rows[i];
        QList<int> changedRoles;
        for (auto it = nextRow.cbegin(); it != nextRow.cend(); ++it) {
            if (currentRow.value(it.key()) != it.value()) {
                currentRow.insert(it.key(), it.value());
                const int role = roleForKey(it.key());
                if (role >= 0) {
                    changedRoles.append(role);
                }
            }
        }
        if (!changedRoles.isEmpty()) {
            emit dataChanged(index(i, 0), index(i, 0), changedRoles);
        }
    }

    const int nextCount = static_cast<int>(m_rows.size());
    if (nextCount != m_reportedCount) {
        m_reportedCount = nextCount;
        emit countChanged();
    }
    const bool nextAnyPlaying = nextPlayingCount > 0;
    if (nextAnyPlaying != m_anyPlaying || nextPlayingCount != m_playingCount) {
        m_anyPlaying = nextAnyPlaying;
        m_playingCount = nextPlayingCount;
        emit playbackSummaryChanged();
    }

    QStringList previewChangedIds;
    for (auto it = nextPreviewKeys.cbegin(); it != nextPreviewKeys.cend(); ++it) {
        if (m_previewKeys.value(it.key(), 0) != it.value()) {
            previewChangedIds.append(it.key());
        }
    }
    for (auto it = m_previewKeys.cbegin(); it != m_previewKeys.cend(); ++it) {
        if (!nextPreviewKeys.contains(it.key())) {
            previewChangedIds.append(it.key());
        }
    }
    m_previewKeys = nextPreviewKeys;
    for (const QString &playerId : previewChangedIds) {
        emit previewChanged(playerId);
    }
}
