#include "watchlist/view/watchlistwidget.h"
#include "watchlist/view/mediaissuesdialog.h"
#include "watchlist/controller/watchlistdaemonstatus.h"

#include <common-qt/issue_log.h>

QList<MediaIssueItem> WatchlistWidget::currentMediaIssues() const {
  if (!m_daemonStatus) {
    return {};
  }
  static const QList<MediaItem> kNoShows;
  const QList<MediaItem> &shows = m_model ? m_model->allShowsRef() : kNoShows;
  return m_daemonStatus->mediaIssues(shows, m_config.ignoredAnilistShows, m_lastAnimeFailures);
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
  MediaIssuesDialog dialog(currentMediaIssues(), m_config.ignoredAnilistShows, m_client,
                           m_model, this);
  connect(&dialog, &MediaIssuesDialog::issueIgnoreToggled, this,
          [this](const QString &showIdOrTitle, bool ignored) {
            setAnilistIssueIgnored(showIdOrTitle, ignored);
          });
  connect(&dialog, &MediaIssuesDialog::recheckRequested, this,
          [this]() { refreshAllWatchOrders(); });
  dialog.exec();
  refreshMediaIssuesButton();
}
