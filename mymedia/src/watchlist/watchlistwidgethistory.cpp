/// The watch-history dropdown: the newest plays for a title, each resolved to
/// what this machine can open and tagged with the source that played it.
#include "watchlist/watchhistory.h"
#include "watchlist/watchlistwidget.h"

#include <media/streamassignments.h>
#include <media/torrentmetadata.h>

#include <common-qt/icons.h>
#include <common-qt/in_app_toast.h>

#include <QFileInfo>
#include <QStyle>
#include <QStringList>

/// Must live outside every namespace: Q_INIT_RESOURCE declares the generated
/// initializer in the global namespace. mymedia-core is a static library, so
/// the resource object is only linked when something references it.
static bool initWatchHistoryResources() {
  Q_INIT_RESOURCE(resources);
  return true;
}

[[maybe_unused]] static const bool kWatchHistoryResourcesInitialized =
    initWatchHistoryResources();

namespace {

QIcon historyPlayIcon(const ViewHistoryEntry &entry) {
  if (entry.isTorrentStream()) {
    // Use the desktop glyph when available and a Qt-owned generic fallback.
    return CommonUi::Icons::themeIcon(
        {QStringLiteral("qbittorrent"), QStringLiteral("network-server")},
        QStyle::SP_ComputerIcon);
  }
  return CommonUi::Icons::play();
}

QString historyLabel(const ViewHistoryEntry &entry) {
  const QString name = QFileInfo(entry.path).fileName();
  return name.isEmpty() ? entry.path : name;
}

QString historyTooltip(const ViewHistoryEntry &entry, bool playable) {
  QStringList lines;
  if (entry.at.isValid()) {
    lines.append(QStringLiteral("Last played %1")
                     .arg(entry.at.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"))));
  }
  lines.append(entry.path);
  if (!entry.hostname.trimmed().isEmpty()) {
    lines.append(QStringLiteral("Played on %1").arg(entry.hostname));
  }
  if (!playable) {
    // Nothing here can open it; naming another machine prevents the greyed row
    // from reading as a delete.
    lines.append(QStringLiteral("Not reachable from this machine; it may still be on another host."));
  }
  return lines.join(QLatin1Char('\n'));
}

} // namespace

QList<HistoryMenuItem> WatchlistWidget::historyMenuItems(const QString &imdbId) {
  QList<HistoryMenuItem> items;
  const MediaItem *found = m_model ? m_model->showById(imdbId) : nullptr;
  if (!found) {
    return items;
  }
  const MediaItem item = *found;
  const QStringList markedFolders = m_model->markedFolders();
  const bool peerHostsItem = !item.remoteHosts.isEmpty();

  for (const ViewHistoryEntry &entry : WatchHistory::newest(item.viewHistory)) {
    const WatchHistoryTarget target =
        WatchHistory::resolve(entry, markedFolders, peerHostsItem);
    HistoryMenuItem row;
    row.icon = historyPlayIcon(entry);
    row.label = historyLabel(entry);
    row.tooltip = historyTooltip(entry, target.isPlayable());
    switch (target.kind) {
    case WatchHistoryTarget::Kind::Local:
      row.play = [this, item, target]() {
        m_model->notePlayed(item.id, target.path);
        emit playLocalFileRequested(target.path, item.id, target.startSeconds);
      };
      break;
    case WatchHistoryTarget::Kind::Torrent:
      row.play = [this, item, entry]() { playHistoryTorrent(item, entry); };
      break;
    case WatchHistoryTarget::Kind::Remote:
      row.play = [this, item, entry]() { playHistoryRemote(item, entry); };
      break;
    case WatchHistoryTarget::Kind::Unavailable:
      break;
    }
    items.append(row);
  }
  return items;
}

void WatchlistWidget::playHistoryTorrent(const MediaItem &item,
                                         const ViewHistoryEntry &entry) {
  // The same one-player guard the resume path uses: a stream takes a moment to
  // start, and a second click must not queue another.
  if (!m_activeTorrentResumes.isEmpty()) {
    return;
  }
  m_activeTorrentResumes.insert(item.id);
  const QString code = TorrentMeta::episodeCode(entry.path);
  CommonUi::InAppToast::post(
      window(), code.isEmpty() ? tr("Loading stream") : tr("Loading stream %1").arg(code),
      item.title, 10000);
  const WatchOrderRecord record = m_client->cachedWatchOrder(item.id);
  emit resumeTorrentRequested(item.title, item.id, streamAssignmentTargets(item, record),
                              entry.source, entry.hash, entry.fileId.value_or(0), entry.path,
                              entry.position.value_or(0.0));
}

void WatchlistWidget::playHistoryRemote(const MediaItem &item, const ViewHistoryEntry &entry) {
  withRemoteSource(
      item.id, [this, entry](const MediaItem &current, const RemoteMediaSource &source) {
        if (!source.isValid()) {
          showNoServerTooltip(current.remoteHosts);
          return;
        }
        playRemoteItemAt(current, source, entry.path, entry.position);
      });
}
