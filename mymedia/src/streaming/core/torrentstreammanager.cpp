#include "streaming/core/torrentstreammanager.h"
#include <common-qt/prelude.h>

#include "streaming/core/torrentstreamclient.h"



namespace {

QString cleanApiUrl(QString url) {
  url = url.trimmed();
  while (url.endsWith(QLatin1Char('/'))) {
    url.chop(1);
  }
  return url;
}

} // namespace

TorrentStreamManager::TorrentStreamManager(QObject *parent)
    : QObject(parent), m_client(new TorrentStreamClient(this)) {
  connect(m_client, &TorrentStreamClient::transportFailed, this,
          [this]() { m_ready = false; });
}

void TorrentStreamManager::setOptions(const Options &options) {
  Options cleaned = options;
  cleaned.apiUrl = cleanApiUrl(cleaned.apiUrl);
  if (cleaned.apiUrl == m_options.apiUrl) {
    m_options = cleaned;
    return;
  }
  m_options = cleaned;
  m_ready = false;
  m_client->setBaseUrl(QUrl(m_options.apiUrl));
}

void TorrentStreamManager::ensureRunning(
    std::function<void(bool ok, const QString &error)> done) {
  if (m_ready) {
    if (done) {
      done(true, QString());
    }
    return;
  }
  if (!done) {
    return;
  }
  m_waiters.append(std::move(done));
  if (m_starting) {
    return;
  }
  if (m_options.apiUrl.isEmpty()) {
    finishStart(false, QStringLiteral(
                          "No watchlistd address is configured. Set the watchlist API URL in "
                          "Settings → General and try again."));
    return;
  }

  m_starting = true;
  m_client->setBaseUrl(QUrl(m_options.apiUrl));
  m_client->ping([this](bool ok, const QString &error) {
    if (ok) {
      finishStart(true, QString());
      return;
    }
    QString message = QStringLiteral(
        "watchlistd is not reachable at %1. Start it with `systemctl --user start watchlistd` "
        "and try again.")
                          .arg(m_options.apiUrl);
    if (!error.trimmed().isEmpty()) {
      message += QStringLiteral(" (%1)").arg(error.trimmed());
    }
    finishStart(false, message);
  });
}

void TorrentStreamManager::finishStart(bool ok, const QString &error) {
  m_starting = false;
  m_ready = ok;
  auto waiters = std::move(m_waiters);
  m_waiters.clear();
  for (auto &callback : waiters) {
    callback(ok, error);
  }
}
