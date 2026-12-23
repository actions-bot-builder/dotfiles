#pragma once

#include "core/models.h"
#include "core/watchlistcache.h"
#include "watchlist/watchlistgateway.h"
#include "watchlist/watchordermodels.h"

#include <QAbstractItemModel>
#include <QAbstractItemModelTester>
#include <QAbstractItemView>
#include <QByteArray>
#include <QDateTime>
#include <QFile>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <QtTest>

class QListView;
class WatchlistClient;
class WatchlistWidget;

/// Shared fixtures and assertions for mymedia tests.
namespace TestSupport {

inline constexpr const char *kOfflineApiUrl = "http://127.0.0.1:1/api";

inline QDateTime utcDate(qint64 msecs) {
  return QDateTime::fromMSecsSinceEpoch(msecs, QTimeZone::UTC);
}

/// Daemon-shaped watch orders a WidgetHarness injects directly, bypassing the
/// daemon: fill the computed fields (display_order, status, links) as the daemon
/// would.
void seedWatchOrder(const WatchOrderRecord &record);
void clearWatchOrders();
QList<WatchOrderRecord> seededWatchOrders();

/// Mirrors a real client snapshot: the repository is updated before the
/// showsLoaded signal repaints the views.
void emitShowsLoaded(WatchlistClient &client, QList<MediaItem> shows);

MediaItem makeMediaItem(const QString &id, const QString &type, const QString &title);
MediaItem makeShow(const QString &id, const QString &title, quint32 watched, quint32 latest,
                   const QString &nextAir = QString());
/// A show one season behind whose newest season released after the user's last
/// watched mark, i.e. the only shape that is genuinely a NEW SEASON alert.
MediaItem makeNewSeasonShow(const QString &id, const QString &title, quint32 watched = 1,
                            quint32 latest = 2);
MediaItem makeMovie(const QString &id, const QString &title, bool watched = false,
                    const QString &notes = QString());
MediaItem makeBook(const QString &id, const QString &title, const QString &author = QString());
MediaItem makeGame(const QString &id, const QString &title);

QString idAt(const QAbstractItemModel &model, int row);
QStringList idsOf(const QAbstractItemModel &model);
int rowOf(const QAbstractItemModel &model, const QString &id);
QString currentId(const QAbstractItemView &view);
void selectId(QAbstractItemView *view, const QString &id);

bool writeShowToDir(const QString &dirPath, const MediaItem &show);
bool readShowFromClient(const WatchlistClient *client, const QString &imdbId, QJsonObject &out);
bool writeTestFile(const QString &path, const QByteArray &contents = QByteArrayLiteral("dummy"));
QString installCreditsFfprobe(const QString &binDir);
bool clickDelegateOpenButton(QListView *list);
bool seedPosterCache(const QString &imdbId);
QString watchlistCacheFilePath();

QByteArray httpResponse(int status, const char *reason, const QByteArray &body,
                        const QByteArray &headers = QByteArray());
QByteArray jsonResponse(const QByteArray &body, const QByteArray &headers = QByteArray());
QByteArray sseResponse(const QByteArray &body);
ApiErrorInfo apiError(int status, const QString &method, const QString &endpoint,
                      const QString &message = {}, const QString &code = {});

/// Attaches Qt's model-contract checker (`FailureReportingMode::QtTest`) to
/// `model` so index, parent, rowCount, and signal invariants are verified live.
inline QAbstractItemModelTester *installModelTester(QAbstractItemModel *model,
                                                    QObject *parent = nullptr) {
  return new QAbstractItemModelTester(
      model, QAbstractItemModelTester::FailureReportingMode::QtTest, parent ? parent : model);
}

} // namespace TestSupport

using namespace TestSupport;

/// Removes the on-disk watchlist first-paint cache around a test, so a test
/// that counts daemon requests starts from an empty cache.
class WatchlistCacheFileGuard {
public:
  WatchlistCacheFileGuard() { removeCacheFiles(); }
  ~WatchlistCacheFileGuard() { removeCacheFiles(); }

private:
  static void removeCacheFiles() {
    QFile::remove(watchlistCacheFilePath());
    QFile::remove(WatchlistCache::defaultPath());
    QFile::remove(WatchlistCache::pendingCustomOrderPath());
    QFile::remove(WatchlistCache::pendingItemEditsPath());
  }
};
