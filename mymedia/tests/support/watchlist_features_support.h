#pragma once

// Fixtures shared by the mymedia watchlist feature test suites.

#include "mock_http_server.h"
#include "test_environment.h"
#include "support/test_support.h"
#include "support/widget_harness.h"
#include "catalogue/addshowdialog.h"
#include "core/config.h"
#include <common-qt/file_lock.h>
#include "core/imdbapi.h"
#include "media/streamassignments.h"
#include "watchlist/inlinewatchorderwidget.h"
#include "watchlist/itemdetailswidget.h"
#include "core/models.h"
#include "catalogue/recommendationsdialog.h"
#include "watchlist/seriesgraphdialog.h"
#include "watchlist/watchordertable.h"
#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistmodels.h"
#include "OAIWatchOrderRecord.h"
#include "watchlist/watchlistdelegate.h"
#include "watchlist/watchlistmodel.h"
#include "watchlist/watchlistwidget.h"
#include <common-qt/json_store.h>
#include <common-qt/resizable_text_edit.h>
#include <common-qt/standard_list_item_delegate.h>
#include <common-qt/table_widget.h>
#include <common-qt/widgets.h>
#include <QJsonArray>
#include <QJsonObject>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QtTest>
#include <atomic>
#include <thread>

Q_DECLARE_METATYPE(AniListRecommendation)

namespace {


/// The inline SeriesGraph panel holds a fetch for 300 ms so arrowing through the
/// list requests one show instead of one per row. Cases that only wait for the
/// fetch shorten it; the cases that exercise the settling itself do not.
inline void shortenSeriesGraphLoad(WatchlistWidget &widget, int msec = 20) {
  if (auto *details = widget.findChild<ItemDetailsWidget *>()) {
    details->setSeriesGraphLoadDelay(msec);
  }
}


inline QJsonObject seriesGraphEpisodeObject(int season, int episode, double rating = 0.0,
                                    bool announced = false,
                                    const QString &airDate = QString()) {
  QJsonObject object{{QStringLiteral("season_number"), season},
                     {QStringLiteral("episode_number"), episode},
                     {QStringLiteral("name"), QStringLiteral("Episode %1").arg(episode)},
                     {QStringLiteral("rating"), rating},
                     {QStringLiteral("votes"), rating > 0.0 ? 10 : 0},
                     {QStringLiteral("announced"), announced}};
  if (!airDate.isEmpty()) {
    object.insert(QStringLiteral("air_date"), airDate);
  }
  return object;
}

inline QJsonObject seriesGraphSeasonObject(int season, const QJsonArray &episodes) {
  double sum = 0.0;
  int rated = 0;
  for (const auto &value : episodes) {
    const double rating = value.toObject().value(QStringLiteral("rating")).toDouble();
    if (rating > 0.0) {
      sum += rating;
      ++rated;
    }
  }
  return QJsonObject{{QStringLiteral("season_number"), season},
                     {QStringLiteral("average_rating"), rated > 0 ? sum / rated : 0.0},
                     {QStringLiteral("episodes"), episodes}};
}

inline QJsonObject seriesGraphAiringObject(qint64 id, int nextEpisode) {
  QJsonArray upcoming;
  for (int episode = nextEpisode; episode < nextEpisode + 3; ++episode) {
    upcoming.append(QJsonObject{{QStringLiteral("episode"), episode},
                                {QStringLiteral("airing_at"), 1794495360},
                                {QStringLiteral("time_until_airing"), 154093}});
  }
  return QJsonObject{
      {QStringLiteral("id"), id},
      {QStringLiteral("title"), QStringLiteral("Airing Show")},
      {QStringLiteral("status"), QStringLiteral("RELEASING")},
      {QStringLiteral("next"),
       QJsonObject{{QStringLiteral("episode"), nextEpisode},
                   {QStringLiteral("airing_at"), 1794495360},
                   {QStringLiteral("time_until_airing"), 154093}}},
      {QStringLiteral("upcoming"), upcoming}};
}

/// One /api/shows/graph answer: the daemon resolved the show and its seasons.
inline QByteArray seriesGraphAnswer(qint64 id, const QString &name, const QJsonArray &seasons,
                             int startSeason = 1, const QJsonObject &airing = QJsonObject(),
                             const QString &year = QString(), const QString &imdbId = QString(),
                             const QString &expectedImdbId = QString(), bool matched = false,
                             const QString &synopsis = QString()) {
  QJsonObject show{{QStringLiteral("id"), id},
                   {QStringLiteral("name"), name},
                   {QStringLiteral("imdb_matched"), matched}};
  if (!year.isEmpty()) {
    show.insert(QStringLiteral("year"), year);
  }
  if (!imdbId.isEmpty()) {
    show.insert(QStringLiteral("imdb_id"), imdbId);
  }
  if (!expectedImdbId.isEmpty()) {
    show.insert(QStringLiteral("expected_imdb_id"), expectedImdbId);
  }
  if (!synopsis.isEmpty()) {
    show.insert(QStringLiteral("synopsis"), synopsis);
  }
  QJsonObject answer{{QStringLiteral("show"), show},
                     {QStringLiteral("seasons"), seasons},
                     {QStringLiteral("start_season"), startSeason}};
  if (!airing.isEmpty()) {
    answer.insert(QStringLiteral("airing"), airing);
  }
  return QJsonDocument(answer).toJson(QJsonDocument::Compact);
}

inline QJsonObject seriesGraphSearchRow(qint64 id, const QString &name,
                                   const QString &originalName = QString(),
                                   const QString &firstAirDate = QString(),
                                   double popularity = 5.0,
                                   const QString &posterUrl = QString()) {
  QJsonObject row{{QStringLiteral("id"), id},
                  {QStringLiteral("name"), name},
                  {QStringLiteral("popularity"), popularity}};
  if (!originalName.isEmpty()) {
    row.insert(QStringLiteral("original_name"), originalName);
  }
  if (!firstAirDate.isEmpty()) {
    row.insert(QStringLiteral("first_air_date"), firstAirDate);
  }
  if (!posterUrl.isEmpty()) {
    row.insert(QStringLiteral("poster_url"), posterUrl);
  }
  return row;
}

/// /api/shows/search answers a plain array of rows.
inline QByteArray seriesGraphSearchAnswer(const QJsonArray &rows) {
  return QJsonDocument(rows).toJson(QJsonDocument::Compact);
}

/// Counts the GETs whose path starts with `prefix` (path includes the query).
inline int requestsWithPrefix(const MockHttpServer &server, const QString &prefix) {
  int count = 0;
  for (const MockHttpServer::Request &request : server.receivedRequests) {
    if (request.method == QStringLiteral("GET") && request.path.startsWith(prefix)) {
      ++count;
    }
  }
  return count;
}

/// A dialog reaches the daemon through a WatchlistClient pointing at the mock.
struct SeriesGraphDaemonClient {
  explicit SeriesGraphDaemonClient(const QString &apiUrl) : config(makeConfig(apiUrl)), client(config) {}

  static Config makeConfig(const QString &apiUrl) {
    Config config;
    config.watchlistApiUrl = apiUrl;
    return config;
  }

  Config config;
  WatchlistClient client;
};

/// Text a watch order Status cell shows to the user.
inline QString watchOrderStatusText(const QTableWidget *table, int row, int column) {
  const auto *item = table->item(row, column);
  return item ? item->text() : QString();
}

/// Opens the row's Status dropdown the way a click does: the cell's own
/// ComboBoxDelegate editor, the same one the Type column uses. Null when the
/// cell offers no actions (a NEW badge, a reading row with no linked item).
inline QComboBox *openWatchOrderStatusEditor(QTableWidget *table, int row, int column) {
  // The view edits one cell at a time: an editor left open for another cell
  // (Escape is how a user abandons one) blocks the next.
  const QList<QComboBox *> open = table->viewport()->findChildren<QComboBox *>();
  for (QComboBox *combo : open) {
    if (combo->isVisible()) {
      QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
      QCoreApplication::sendEvent(combo, &escape);
    }
  }
  table->editItem(table->item(row, column));
  const QList<QComboBox *> editors = table->viewport()->findChildren<QComboBox *>();
  return editors.isEmpty() ? nullptr : editors.last();
}

/// Chooses option `option` in the row's Status editor, which applies the row
/// action: Watched, Not watched, Ignored or Stop ignoring.
inline bool activateWatchOrderStatus(QTableWidget *table, int row, int column, int option) {
  QComboBox *combo = openWatchOrderStatusEditor(table, row, column);
  if (!combo || option < 0 || option >= combo->count()) {
    return false;
  }
  return QMetaObject::invokeMethod(combo, "activated", Qt::DirectConnection, Q_ARG(int, option));
}

inline void resetWatchOrders() {
  TestSupport::clearWatchOrders();
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
}

/// Seeds a record as the daemon serves it: row order is the input order, the
/// computed status/season/link fields are part of the fixture.
inline void seedOrderRecord(WatchOrderRecord record) {
  for (int index = 0; index < record.entries.size(); ++index) {
    record.entries[index].displayOrder = index;
  }
  TestSupport::seedWatchOrder(record);
}

AniListAnimeNode makeOrderNode(quint64 id, const QString &title, const QString &format,
                               const QString &date, const QString &status = QString(),
                               int episodes = 12) {
  return AniListAnimeNode{id,     0,        title,  QString(), QString(),
                          format, episodes, status, date,      QString()};
}

[[maybe_unused]] WatchOrderStoredEntry makeOrderEntry(
  quint64 id, const QString &title, const QString &format, const QString &date,
  WatchOrderSection section, quint64 anchor = 0, const QString &linkedId = QString(),
  bool isNew = false, const QString &status = QString(), int episodes = 12) {
  return WatchOrderStoredEntry{makeOrderNode(id, title, format, date, status, episodes), section,
                               anchor, isNew, linkedId};
}

inline void saveOrderRecord(const QString &watchlistId, quint64 anilistId, const QString &title,
                     const QList<WatchOrderStoredEntry> &entries) {
  WatchOrderRecord record;
  record.watchlistId = watchlistId;
  record.anilistId = anilistId;
  record.title = title;
  record.entries = entries;
  seedOrderRecord(record);
}

inline QString watchOrderSectionKey(WatchOrderSection section) {
  switch (section) {
  case WatchOrderSection::SideStory:
    return QStringLiteral("side");
  case WatchOrderSection::Alternative:
    return QStringLiteral("alternative");
  case WatchOrderSection::Summary:
    return QStringLiteral("summary");
  case WatchOrderSection::Reading:
    return QStringLiteral("reading");
  case WatchOrderSection::Main:
    break;
  }
  return QStringLiteral("main");
}

inline QJsonObject watchOrderEntryJson(const WatchOrderStoredEntry &entry) {
  return QJsonObject{
      {"id", static_cast<qint64>(entry.node.id)},
      {"id_mal", static_cast<qint64>(entry.node.idMal)},
      {"title_romaji", entry.node.titleRomaji},
      {"title_english", entry.node.titleEnglish},
      {"site_url", entry.node.siteUrl},
      {"format", entry.node.format},
      {"episodes", entry.node.episodes},
      {"status", entry.node.status},
      {"start_date", entry.node.startDate},
      {"cover_image", entry.node.coverImage},
      {"section", watchOrderSectionKey(entry.section)},
      {"anchor_id", static_cast<qint64>(entry.anchorId)},
      {"new", entry.isNew},
      {"linked_watchlist_id", entry.linkedWatchlistId},
  };
}

/// The move a real cursor would make at `position` inside `target`. QTest's
/// platform mouse simulation drops moves under the offscreen platform.
inline void sendPointerMove(QWidget *target, const QPoint &position) {
  QMouseEvent event(QEvent::MouseMove, QPointF(position),
                    QPointF(target->mapToGlobal(position)), Qt::NoButton, Qt::NoButton,
                    Qt::NoModifier);
  QCoreApplication::sendEvent(target, &event);
}

inline QByteArray watchOrderRecordJson(const WatchOrderRecord &record) {
  QJsonArray items;
  for (const WatchOrderStoredEntry &entry : record.entries) {
    items.append(watchOrderEntryJson(entry));
  }
  const QJsonObject object{
      {"anilist_id", static_cast<qint64>(record.anilistId)},
      {"watchlist_id", record.watchlistId},
      {"title", record.title},
      {"items", items},
  };
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

} // namespace
