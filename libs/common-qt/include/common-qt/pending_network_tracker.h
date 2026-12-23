#pragma once

#include <QElapsedTimer>
#include <QEventLoop>
#include <QList>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QString>
#include <QTimer>

namespace CommonUi {

/// Awaits in-flight QNetworkAccessManager requests on shutdown.
///
/// Register every manager a window owns; waitForCompletion() then drains the
/// event loop until their replies finish or the timeout expires. The single
/// process-wide instance is what the apps' shutdown paths share.
class PendingNetworkTracker {
public:
  static PendingNetworkTracker &instance() {
    static PendingNetworkTracker tracker;
    return tracker;
  }

  void registerManager(QNetworkAccessManager *manager) {
    if (!manager) {
      return;
    }
    m_managers.removeIf(
        [](const QPointer<QNetworkAccessManager> &entry) { return entry.isNull(); });
    const QPointer<QNetworkAccessManager> entry(manager);
    if (!m_managers.contains(entry)) {
      m_managers.append(entry);
    }
  }

  bool hasPendingRequests() const {
    for (const QPointer<QNetworkAccessManager> &manager : m_managers) {
      if (!manager) {
        continue;
      }
      const auto replies =
          manager->findChildren<QNetworkReply *>(QString(), Qt::FindDirectChildrenOnly);
      for (QNetworkReply *reply : replies) {
        if (reply && !reply->isFinished()) {
          return true;
        }
      }
    }
    return false;
  }

  bool waitForCompletion(int timeoutMs = 5000) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (hasPendingRequests() && elapsed.elapsed() < timeoutMs) {
      QEventLoop loop;
      QTimer::singleShot(10, &loop, &QEventLoop::quit);
      loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    return !hasPendingRequests();
  }

private:
  PendingNetworkTracker() = default;

  QList<QPointer<QNetworkAccessManager>> m_managers;
};

}