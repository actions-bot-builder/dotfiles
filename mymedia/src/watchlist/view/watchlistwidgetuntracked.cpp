#include "watchlist/view/watchlistwidget.h"
#include "watchlist/view/untrackedmediadialog.h"
#include "api/watchlistclient.h"

#include <QTimer>

void WatchlistWidget::scheduleUntrackedRefresh() {
  if (!m_untrackedButton) {
    return;
  }
  if (!m_untrackedTimer) {
    m_untrackedTimer = new QTimer(this);
    m_untrackedTimer->setSingleShot(true);
    m_untrackedTimer->setInterval(300);
    connect(m_untrackedTimer, &QTimer::timeout, this, &WatchlistWidget::refreshUntrackedMedia);
  }
  m_untrackedTimer->start();
}

void WatchlistWidget::refreshUntrackedMedia() {
  if (!m_untrackedButton) {
    return;
  }
  const quint64 request = ++m_untrackedRequest;
  QPointer<WatchlistWidget> self(this);
  m_client->fetchUntrackedMedia(
      [self, request](bool ok, const QList<UntrackedMediaEntry> &entries) {
        if (self && self->m_untrackedRequest == request && ok) {
          self->applyUntrackedMedia(entries);
        }
      });
}

void WatchlistWidget::applyUntrackedMedia(const QList<UntrackedMediaEntry> &entries) {
  if (!m_untrackedButton) {
    return;
  }
  m_untrackedCount = entries.size();
  m_untrackedButton->setText(m_untrackedCount == 1
                                 ? tr("1 media item untracked")
                                 : tr("%1 media items untracked").arg(m_untrackedCount));
  m_untrackedButton->setVisible(m_untrackedCount > 0);
  updateStatusRowVisibility();
}

void WatchlistWidget::openUntrackedMediaDialog() {
  UntrackedMediaDialog dialog(m_client, m_config.untrackedIgnoredFolders, this);
  dialog.setAddHandler([this](const QString &query) { showAddDialog(query); });
  connect(&dialog, &UntrackedMediaDialog::ignoredPathsChanged, this,
          [this](const QStringList &paths) {
            m_config.untrackedIgnoredFolders = paths;
            m_config.save();
            refreshUntrackedMedia();
          });
  dialog.exec();
  refreshUntrackedMedia();
}

void WatchlistWidget::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  // The marked roots gain folders while the app is up, and the chip is the only
  // place that reports them, so it rescans whenever the tab comes back into view.
  scheduleUntrackedRefresh();
  updatePinnedThumbnails();
}
