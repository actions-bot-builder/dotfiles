#pragma once

#include "core/models.h"
#include "watchlist/watchlisttypes.h"

#include <QObject>
#include <QSet>
#include <QString>

class QLabel;
class WatchlistPoller;

namespace CommonUi {
class IssueLog;
}

/// Mirrors optional daemon health and LAN peer status onto the watchlist.
/// Both come from WatchlistPoller, which polls them off the GUI thread;
/// recovered jobs clear their corresponding issue-log warnings.
class WatchlistDaemonStatus : public QObject {
  Q_OBJECT
public:
  /// `peersLabel` may be null; `log` must outlive this object.
  WatchlistDaemonStatus(WatchlistPoller *poller, CommonUi::IssueLog *log, QLabel *peersLabel,
                        QObject *parent = nullptr);

  void reportHealth(int skippedEvents, const QList<WatchlistJobHealth> &jobs);
  void reportPeers(const QList<WatchlistLANPeer> &peers);
  /// Parses failing/retrying job messages and extra watch-order failures into
  /// displayable issue rows, matching titles against the current watchlist.
  QList<MediaIssueItem> mediaIssues(const QList<MediaItem> &shows,
                                    const QStringList &ignoredAnilistShows,
                                    const QStringList &extraAnimeFailures) const;

signals:
  void backgroundJobsReported(const QList<WatchlistJobHealth> &jobs);
  void peersUpdated(const QList<WatchlistLANPeer> &peers);

private:
  void updatePeersLabel(const QList<WatchlistLANPeer> &peers);
  void reportJobs(const QList<WatchlistJobHealth> &jobs);

  CommonUi::IssueLog *m_log = nullptr;
  QLabel *m_peersLabel = nullptr;
  QSet<QString> m_jobIssueKeys;
  QList<WatchlistJobHealth> m_lastJobs;
};
