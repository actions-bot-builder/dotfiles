#include "support/test_support.h"

#include "mock_http_server.h"
#include "test_environment.h"

#include "core/config.h"
#include "catalogue/imdbapi.h"
#include "watchlist/view/itemdetailswidget.h"
#include "api/watchlistclient.h"
#include "watchlist/view/watchlistdelegate.h"
#include "watchlist/model/watchlistmodel.h"
#include "watchlist/view/watchlistwidget.h"

#include <common-qt/widgets.h>

namespace TestSupport {

namespace {
QList<WatchOrderRecord> &watchOrderFixtures() {
  static QList<WatchOrderRecord> records;
  return records;
}
} // namespace

void seedWatchOrder(const WatchOrderRecord &record) {
  watchOrderFixtures().append(record);
}

void clearWatchOrders() {
  watchOrderFixtures().clear();
}

QList<WatchOrderRecord> seededWatchOrders() {
  return watchOrderFixtures();
}

void emitShowsLoaded(WatchlistClient &client, QList<MediaItem> shows) {
  client.setCachedShowsInMemory(shows);
  client.showsLoaded(std::move(shows));
}

/// Keep helper-linked suites safe when they are launched outside CTest. The
/// shared test bootstrap has already installed the sandbox, so this call is a
/// no-op for normal test runs.
const bool kIsolatedTestProcess = [] {
  TestEnvironment::isolateProcess();
  return true;
}();

/// Never let a test talk to the daemon running on this machine: a fixture item
/// that does not exist there would still be looked up, refreshed and logged, and
/// the user sees the daemon answering 404 for `tt1` forever. Tests that want a
/// server set `config.watchlistApiUrl` explicitly (WidgetHarness points it at a
/// refused port), and the default here catches the ones that forget.
const bool kOfflineDaemonDefault = [] {
  qputenv("WATCHLIST_API_URL", QByteArray(kOfflineApiUrl));
  return true;
}();

MediaItem makeMediaItem(const QString &id, const QString &type, const QString &title) {
  MediaItem item;
  item.id = id;
  item.type = type;
  item.title = title;
  item.addedAt = QDateTime::currentDateTimeUtc();
  return item;
}

MediaItem makeShow(const QString &id, const QString &title, quint32 watched, quint32 latest,
                   const QString &nextAir) {
  MediaItem show = makeMediaItem(id, QStringLiteral("tv"), title);
  show.unitName = QStringLiteral("Season");
  show.progress = watched;
  show.totalUnits = latest;
  show.nextReleaseDate = nextAir;
  return show;
}

MediaItem makeNewSeasonShow(const QString &id, const QString &title, quint32 watched,
                            quint32 latest) {
  MediaItem show = makeShow(id, title, watched, latest);
  const QDateTime now = QDateTime::currentDateTimeUtc();
  show.progressUpdatedAt = now.addDays(-30);
  show.lastAirDate = now.date().addDays(-1).toString(Qt::ISODate);
  return show;
}

MediaItem makeMovie(const QString &id, const QString &title, bool watched, const QString &notes) {
  MediaItem movie = makeMediaItem(id, QStringLiteral("movie"), title);
  if (watched) {
    movie.completedAt = QDateTime::currentDateTimeUtc();
  }
  movie.notes = notes;
  return movie;
}

MediaItem makeBook(const QString &id, const QString &title, const QString &author) {
  MediaItem book = makeMediaItem(id, QStringLiteral("book"), title);
  book.creator = author;
  book.unitName = QStringLiteral("Page");
  return book;
}

MediaItem makeGame(const QString &id, const QString &title) {
  return makeMediaItem(id, QStringLiteral("game"), title);
}

QString idAt(const QAbstractItemModel &model, int row) {
  return model.index(row, 0).data(WatchlistModel::ImdbIdRole).toString();
}

QStringList idsOf(const QAbstractItemModel &model) {
  QStringList ids;
  for (int row = 0; row < model.rowCount(); ++row) {
    ids << idAt(model, row);
  }
  return ids;
}

int rowOf(const QAbstractItemModel &model, const QString &id) {
  for (int row = 0; row < model.rowCount(); ++row) {
    if (idAt(model, row) == id) {
      return row;
    }
  }
  return -1;
}

QString currentId(const QAbstractItemView &view) {
  return view.currentIndex().data(WatchlistModel::ImdbIdRole).toString();
}

void selectId(QAbstractItemView *view, const QString &id) {
  QAbstractItemModel *model = view->model();
  QVERIFY2(model, "view has no model");
  const int row = rowOf(*model, id);
  QVERIFY2(row >= 0, qPrintable(id));
  view->setCurrentIndex(model->index(row, 0));
}

bool writeShowToDir(const QString &dirPath, const MediaItem &show) {
  QDir().mkpath(dirPath);
  QFile file(dirPath + "/" + show.id + ".json");
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return false;
  }
  file.write(QJsonDocument(show.toJsonObject()).toJson(QJsonDocument::Indented));
  file.close();
  return true;
}

bool readShowFromClient(const WatchlistClient *client, const QString &imdbId, QJsonObject &out) {
  if (!client) {
    return false;
  }
  for (const MediaItem &show : client->cachedActiveShows()) {
    if (show.id.compare(imdbId, Qt::CaseInsensitive) == 0) {
      out = show.toJsonObject();
      return true;
    }
  }
  for (const MediaItem &show : client->cachedTrash()) {
    if (show.id.compare(imdbId, Qt::CaseInsensitive) == 0) {
      out = show.toJsonObject();
      return true;
    }
  }
  return false;
}

bool writeTestFile(const QString &path, const QByteArray &contents) {
  if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
    return false;
  }
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return false;
  }
  return file.write(contents) == contents.size();
}

QString installCreditsFfprobe(const QString &binDir) {
  const QString ffprobe = binDir + QStringLiteral("/ffprobe");
  if (!writeTestFile(
          ffprobe,
          "#!/bin/sh\n"
          "cat <<'EOF'\n"
          "{\"chapters\":[{\"start_time\":\"0.000000\",\"end_time\":\"1300.000000\","
          "\"tags\":{\"title\":\"Chapter 01\"}},"
          "{\"start_time\":\"1300.000000\",\"end_time\":\"1433.620000\","
          "\"tags\":{\"title\":\"End Credits\"}}]}\n"
          "EOF\n")) {
    return {};
  }
  QFile script(ffprobe);
  if (!script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                             QFileDevice::ExeOwner)) {
    return {};
  }
  return binDir;
}

bool clickDelegateOpenButton(QListView *list) {
  auto *delegate = list ? qobject_cast<WatchlistDelegate *>(list->itemDelegate()) : nullptr;
  const QModelIndex index = list ? list->currentIndex() : QModelIndex();
  if (!delegate || !index.isValid()) {
    return false;
  }
  if (QItemSelectionModel *selection = list->selectionModel()) {
    if (!selection->isSelected(index)) {
      selection->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect |
                                           QItemSelectionModel::Rows);
      QCoreApplication::processEvents();
    }
  }
  // Mirror the option an item view passes to editorEvent: geometry and widget
  // only, without synthetic selection or hover flags.
  QStyleOptionViewItem option;
  option.initFrom(list->viewport());
  option.rect = list->visualRect(index);
  option.font = list->font();
  option.widget = list->viewport();
  for (const CommonUi::CardAction &area : delegate->actionAreas(option, index)) {
    if (area.actionId == WatchlistDelegate::HoverLocal) {
      if (!area.rect.isValid() || !option.rect.contains(area.rect.center())) {
        return false;
      }
      QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, area.rect.center());
      return true;
    }
  }
  return false;
}

bool seedPosterCache(const QString &imdbId) {
  const QString id = imdbId.trimmed().toLower();
  if (id.isEmpty()) {
    return false;
  }

  const QString postersRoot = ImdbApi::posterCacheRoot();
  // Mirror ImdbApi's own naming: a real IMDb id keeps its name at the root, any
  // other provider id is hex-encoded under `providers`.
  const bool realImdbId = ImdbApi::isImdbPosterId(id);
  const QString cacheDir =
      postersRoot + (realImdbId ? QString() : QStringLiteral("/providers"));
  if (!QDir().mkpath(cacheDir)) {
    return false;
  }

  QImage image(4, 4, QImage::Format_RGB32);
  image.fill(Qt::black);
  const QString filename = realImdbId ? id : QString::fromLatin1(id.toUtf8().toHex());
  return image.save(cacheDir + "/" + filename + ".jpg");
}

QString watchlistCacheFilePath() {
  return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation))
      .filePath(QStringLiteral("mymedia/watchlist_cache.json"));
}

QByteArray httpResponse(int status, const char *reason, const QByteArray &body,
                        const QByteArray &headers) {
  return CommonQtTest::httpResponse(status, reason, body, headers);
}

QByteArray jsonResponse(const QByteArray &body, const QByteArray &headers) {
  return CommonQtTest::jsonResponse(body, headers);
}

QByteArray sseResponse(const QByteArray &body) {
  return CommonQtTest::sseResponse(body);
}

ApiErrorInfo apiError(int status, const QString &method, const QString &endpoint,
                      const QString &message, const QString &code) {
  ApiErrorInfo error;
  error.httpStatus = status;
  error.method = method;
  error.endpoint = endpoint;
  error.message = message;
  error.errorCode = code;
  return error;
}

} // namespace TestSupport
