#include "watchlist/controller/watchlistdaemonstatus.h"

#include "app/styles.h"
#include "api/watchlistpoller.h"

#include <common-qt/issue_log.h>

#include <common-qt/widgets.h>

#include <QRegularExpression>

#include <algorithm>

namespace {

QString backgroundJobLabel(const QString &name) {
  if (name == QLatin1String("calendar")) {
    return QStringLiteral("Calendar refresh");
  }
  if (name == QLatin1String("tvmaze")) {
    return QStringLiteral("TVmaze background sync");
  }
  if (name == QLatin1String("anilist")) {
    return QStringLiteral("AniList background sync");
  }
  if (name == QLatin1String("watch-order-counts")) {
    return QStringLiteral("Anime watch-order check");
  }
  if (name == QLatin1String("local-availability")) {
    return QStringLiteral("Local media availability export");
  }
  if (name == QLatin1String("local-watch-history")) {
    return QStringLiteral("Local watch history export");
  }
  if (name == QLatin1String("journal-replay")) {
    return QStringLiteral("Watchlist journal replay");
  }
  if (name == QLatin1String("snapshot-integrity")) {
    return QStringLiteral("Watchlist snapshot recovery");
  }
  if (name == QLatin1String("metadata-integrity")) {
    return QStringLiteral("TVMaze metadata recovery");
  }
  if (name == QLatin1String("local-state-integrity")) {
    return QStringLiteral("Local library state recovery");
  }
  if (name == QLatin1String("patch-recovery")) {
    return QStringLiteral("Interrupted watchlist edit recovery");
  }
  return name;
}

}
WatchlistDaemonStatus::WatchlistDaemonStatus(WatchlistPoller *poller, CommonUi::IssueLog *log,
                                             QLabel *peersLabel, QObject *parent)
    : QObject(parent), m_log(log), m_peersLabel(peersLabel) {
  if (poller) {
    connect(poller, &WatchlistPoller::peersReceived, this,
            &WatchlistDaemonStatus::updatePeersLabel);
    connect(poller, &WatchlistPoller::peersUnavailable, this, [this]() { updatePeersLabel({}); });
    connect(poller, &WatchlistPoller::healthReceived, this,
            [this](int skippedEvents, const QString &, const QList<WatchlistJobHealth> &jobs) {
              reportHealth(skippedEvents, jobs);
            });
  }
}

void WatchlistDaemonStatus::reportHealth(int skippedEvents, const QList<WatchlistJobHealth> &jobs) {
  if (m_log) {
    const bool journalReplayReported = std::any_of(
        jobs.cbegin(), jobs.cend(), [](const WatchlistJobHealth &job) {
          return job.name == QLatin1String("journal-replay") &&
                 job.status == QLatin1String("failing");
        });
    if (journalReplayReported) {
      m_log->remove(QStringLiteral("health:skipped_events"));
    } else {
      // Zero clears the warning the count raised.
      m_log->reportSkippedEvents(skippedEvents);
    }
  }
  reportJobs(jobs);
}

void WatchlistDaemonStatus::reportPeers(const QList<WatchlistLANPeer> &peers) {
  updatePeersLabel(peers);
}

void WatchlistDaemonStatus::updatePeersLabel(const QList<WatchlistLANPeer> &peers) {
  emit peersUpdated(peers);
  if (!m_peersLabel) {
    return;
  }
  const QString dotColor =
      (peers.isEmpty() ? themeColor(ColorRole::ErrorText) : themeColor(ColorRole::SuccessText))
          .name();
  m_peersLabel->setText(QStringLiteral("<span style=\"color:%1;\">●</span> Peers: %2")
                            .arg(dotColor)
                            .arg(peers.size()));

  QStringList names;
  names.reserve(peers.size());
  for (const WatchlistLANPeer &peer : peers) {
    names.append(peer.serving ? QStringLiteral("%1 (serving)").arg(peer.hostname) : peer.hostname);
  }
  m_peersLabel->setToolTip(
      names.isEmpty() ? QStringLiteral("No peers found on the local network")
                      : QStringLiteral("LAN peers: %1").arg(names.join(QStringLiteral(", "))));
}

void WatchlistDaemonStatus::reportJobs(const QList<WatchlistJobHealth> &jobs) {
  m_lastJobs = jobs;
  emit backgroundJobsReported(jobs);
  if (!m_log) {
    return;
  }

  QSet<QString> liveKeys;
  for (const WatchlistJobHealth &job : jobs) {
    // "retrying" means one failed pass that the next cycle may fix; only the
    // daemon's persistent-failure verdict becomes an issue here.
    if (job.status != QLatin1String("failing")) {
      continue;
    }
    const QString key = QStringLiteral("daemon:job:%1").arg(job.name);
    liveKeys.insert(key);

    QString detail = job.message;
    if (job.failingSince.isValid()) {
      const QString since =
          QLocale().toString(job.failingSince.toLocalTime(), QLocale::ShortFormat);
      if (!detail.isEmpty()) {
        detail += QLatin1Char('\n');
      }
      detail += QStringLiteral("Failing since %1.").arg(since);
    }
    if (detail.isEmpty()) {
      detail = QStringLiteral("The daemon reported this background job as failing "
                              "repeatedly.");
    }

    const QString label = backgroundJobLabel(job.name);
    const QString summary =
        job.name == QLatin1String("watch-order-counts") ||
                job.name == QLatin1String("local-availability") ||
                job.name == QLatin1String("local-watch-history") ||
                job.name == QLatin1String("journal-replay") ||
                job.name == QLatin1String("snapshot-integrity") ||
                job.name == QLatin1String("metadata-integrity") ||
                job.name == QLatin1String("local-state-integrity") ||
                job.name == QLatin1String("patch-recovery")
            ? QStringLiteral("%1 needs attention").arg(label)
            : QStringLiteral("%1 failed %2 times in a row")
                  .arg(label)
                  .arg(std::max(job.consecutiveFailures, 1));
    m_log->add(key, CommonUi::IssueSeverity::Warning, summary, detail,
               /*increment=*/false);
  }

  for (const QString &key : std::as_const(m_jobIssueKeys)) {
    if (!liveKeys.contains(key)) {
      m_log->remove(key);
    }
  }
  m_jobIssueKeys = liveKeys;
}


QList<MediaIssueItem> WatchlistDaemonStatus::mediaIssues(
    const QList<MediaItem> &shows, const QStringList &ignoredAnilistShows,
    const QStringList &extraAnimeFailures) const {
  QList<MediaIssueItem> result;
  QSet<QString> seenKeys;

  const auto isIgnored = [&ignoredAnilistShows](const QString &idOrTitle) {
    const QString clean = idOrTitle.trimmed().toLower();
    if (clean.isEmpty()) {
      return false;
    }
    for (const QString &ignored : ignoredAnilistShows) {
      if (ignored.trimmed().toLower() == clean) {
        return true;
      }
    }
    return false;
  };

  const auto addIssue = [&](const QString &title, const QString &service, const QString &error) {
    QString cleanTitle = title.trimmed();
    QString errorMsg = error.trimmed();
    if (cleanTitle.isEmpty()) {
      return;
    }
    for (const MediaItem &m : shows) {
      const QString prefix = m.title + QStringLiteral(": ");
      const QString combined = cleanTitle + QStringLiteral(": ") + errorMsg;
      if (combined.startsWith(prefix, Qt::CaseInsensitive)) {
        // A colon-containing show title splits into a short title plus the
        // rest of the title as error text; strip the real title prefix.
        const QString remainder = combined.mid(prefix.length()).trimmed();
        cleanTitle = m.title;
        errorMsg = remainder;
        break;
      }
    }
    const QString key = cleanTitle.toLower() + QLatin1Char('|') + service;
    if (seenKeys.contains(key)) {
      return;
    }
    seenKeys.insert(key);

    MediaIssueItem item;
    item.showTitle = cleanTitle;
    item.service = service;
    item.errorMessage = errorMsg;

    for (const MediaItem &m : shows) {
      if (m.title.compare(cleanTitle, Qt::CaseInsensitive) == 0) {
        item.showId = m.id;
        break;
      }
    }
    const QString checkId = item.showId.isEmpty() ? item.showTitle : item.showId;
    item.isIgnored = isIgnored(checkId);
    result.append(item);
  };

  for (const WatchlistJobHealth &job : m_lastJobs) {
    if (job.status != QLatin1String("failing") && job.status != QLatin1String("retrying")) {
      continue;
    }
    if (job.name != QLatin1String("anilist") &&
        job.name != QLatin1String("watch-order-counts") &&
        job.name != QLatin1String("tvmaze")) {
      continue;
    }
    if (job.message.isEmpty()) {
      continue;
    }
    const QString service =
        (job.name == QLatin1String("anilist") || job.name == QLatin1String("watch-order-counts"))
            ? QStringLiteral("AniList")
            : (job.name == QLatin1String("tvmaze") ? QStringLiteral("TVmaze") : job.name);
    const QStringList lines = job.message.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &rawLine : lines) {
      QString line = rawLine.trimmed();
      if (line.isEmpty()) {
        continue;
      }
      static const QRegularExpression prefixRegex(
          QStringLiteral(R"(^(?:\d+\s+title\(s\)\s+failed(?::\s*|,\s*first:\s*)|first:\s*))"),
          QRegularExpression::CaseInsensitiveOption);
      line.remove(prefixRegex);
      line = line.trimmed();

      const int colonIdx = line.indexOf(QStringLiteral(": "));
      if (colonIdx > 0) {
        const QString title = line.left(colonIdx).trimmed();
        const QString errorMsg = line.mid(colonIdx + 2).trimmed();
        addIssue(title, service, errorMsg);
      } else {
        addIssue(line, service, line);
      }
    }
  }

  for (const QString &rawFailure : extraAnimeFailures) {
    QString line = rawFailure.trimmed();
    const int colonIdx = line.indexOf(QStringLiteral(": "));
    if (colonIdx > 0) {
      const QString title = line.left(colonIdx).trimmed();
      const QString errorMsg = line.mid(colonIdx + 2).trimmed();
      addIssue(title, QStringLiteral("AniList"), errorMsg);
    } else {
      addIssue(line, QStringLiteral("AniList"), line);
    }
  }

  return result;
}
