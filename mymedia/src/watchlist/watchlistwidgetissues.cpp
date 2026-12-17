#include "watchlist/watchlistwidget.h"
#include "watchlist/mediaissuesdialog.h"

#include <common-qt/issue_log.h>

#include <QRegularExpression>

namespace {
const QList<MediaItem> kNoShows;
}

QList<MediaIssueItem> WatchlistWidget::currentMediaIssues() const {
  QList<MediaIssueItem> result;
  QSet<QString> seenKeys;

  const auto addIssue = [&](const QString &title, const QString &service, const QString &error) {
    QString cleanTitle = title.trimmed();
    QString errorMsg = error.trimmed();
    if (cleanTitle.isEmpty()) {
      return;
    }
    const QList<MediaItem> &shows = m_model ? m_model->allShowsRef() : kNoShows;
    if (m_model) {
      for (const MediaItem &m : shows) {
        const QString prefix = m.title + QStringLiteral(": ");
        if ((cleanTitle + QStringLiteral(": ") + errorMsg).startsWith(prefix, Qt::CaseInsensitive)) {
          cleanTitle = m.title;
          errorMsg = (cleanTitle + QStringLiteral(": ") + errorMsg).mid(prefix.length()).trimmed();
          break;
        }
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

    if (m_model) {
      for (const MediaItem &m : shows) {
        if (m.title.compare(cleanTitle, Qt::CaseInsensitive) == 0) {
          item.showId = m.id;
          break;
        }
      }
    }
    const QString checkId = item.showId.isEmpty() ? item.showTitle : item.showId;
    item.isIgnored = isAnilistIssueIgnored(checkId);
    result.append(item);
  };

  for (const WatchlistJobHealth &job : m_lastReportedJobs) {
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
    const QString service = (job.name == QLatin1String("anilist") || job.name == QLatin1String("watch-order-counts"))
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

  for (const QString &rawFailure : m_lastAnimeFailures) {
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

bool WatchlistWidget::isAnilistIssueIgnored(const QString &idOrTitle) const {
  const QString clean = idOrTitle.trimmed().toLower();
  if (clean.isEmpty()) {
    return false;
  }
  for (const QString &s : m_config.ignoredAnilistShows) {
    if (s.trimmed().toLower() == clean) {
      return true;
    }
  }
  return false;
}

void WatchlistWidget::setAnilistIssueIgnored(const QString &idOrTitle, bool ignored) {
  const QString clean = idOrTitle.trimmed();
  if (clean.isEmpty()) {
    return;
  }
  const QString cleanLower = clean.toLower();
  m_config.ignoredAnilistShows.removeIf([&](const QString &s) {
    return s.trimmed().toLower() == cleanLower;
  });
  if (ignored) {
    m_config.ignoredAnilistShows.append(clean);
  }
  m_config.save();
  refreshMediaIssuesButton();
}

void WatchlistWidget::refreshMediaIssuesButton() {
  if (!m_mediaIssuesBtn) {
    return;
  }
  const QList<MediaIssueItem> issues = currentMediaIssues();
  int unignoredCount = 0;
  for (const MediaIssueItem &issue : issues) {
    if (!issue.isIgnored) {
      unignoredCount++;
    }
  }
  if (unignoredCount > 0) {
    m_mediaIssuesBtn->setText(unignoredCount == 1
                                  ? QStringLiteral("1 media issue")
                                  : QStringLiteral("%1 media issues").arg(unignoredCount));
    m_mediaIssuesBtn->show();
  } else {
    m_mediaIssuesBtn->hide();
  }
}

void WatchlistWidget::openMediaIssuesDialog() {
  MediaIssuesDialog dialog(currentMediaIssues(), &m_config, m_client, m_model, this);
  connect(&dialog, &MediaIssuesDialog::issueIgnoreToggled, this,
          [this](const QString &showIdOrTitle, bool ignored) {
            setAnilistIssueIgnored(showIdOrTitle, ignored);
          });
  connect(&dialog, &MediaIssuesDialog::recheckRequested, this,
          [this]() { refreshAllWatchOrders(); });
  dialog.exec();
  refreshMediaIssuesButton();
}
