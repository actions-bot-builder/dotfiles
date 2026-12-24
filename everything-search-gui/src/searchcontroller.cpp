#include "searchcontroller.h"
#include "es_core.h"

#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPromise>
#include <QString>

#include <thread>
#include <utility>

namespace {

QString crawlErrorText(char *error) {
  return error ? QString::fromUtf8(error) : QString();
}

} // namespace

SearchController::SearchController(QObject *parent)
    : QObject(parent), m_model(new SearchModel(this)) {}

SearchController::~SearchController() {
  cancelSession();
}

void SearchController::cancelSession() {
  if (m_currentSession) {
    es_search_cancel(m_currentSession);
    es_search_free(m_currentSession);
    m_currentSession = nullptr;
  }
}

void SearchController::startSearch(const SearchOptions &options) {
  cancelSession();

  const QByteArray queryBytes = options.query.trimmed().toUtf8();
  EsSearchRequest req{};
  req.query = queryBytes.constData();
  req.fuzzy = options.fuzzy;
  req.case_sensitive = options.caseSensitive;
  req.folders_only = options.foldersOnly;
  req.backend = options.backend;
  req.max_results = options.limit;

  // Freeing the previous session fences its C callback, but that callback may
  // already have posted results to the event loop. Bump the generation so the
  // queued handler discards them.
  m_receivedResults = false;
  m_searchGeneration.fetch_add(1, std::memory_order_relaxed);
  m_currentSession = es_search_start(&req, &SearchController::onSearchCallback, this);
}

void SearchController::setUiActive(bool active) {
  es_set_ui_active(active);
  if (!active) {
    // Return freed heap pages when the window parks instead of stalling the
    // GUI thread on malloc_trim after every search.
    es_core_trim_memory();
  }
}

bool SearchController::indexIsStale() const {
  return es_is_hdd_stale();
}

void SearchController::reportRemovedPaths(const QList<QByteArray> &paths) {
  if (paths.isEmpty()) {
    return;
  }
  QVector<const uint8_t *> raw;
  QVector<size_t> lengths;
  raw.reserve(paths.size());
  lengths.reserve(paths.size());
  for (const QByteArray &path : paths) {
    raw.append(reinterpret_cast<const uint8_t *>(path.constData()));
    lengths.append(static_cast<size_t>(path.size()));
  }
  es_report_removed_paths_bytes(raw.constData(), lengths.constData(),
                                static_cast<size_t>(raw.size()));
}

QStringList SearchController::queryHistory() const {
  char *json = es_config_get_json();
  if (!json) {
    return {};
  }
  const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(json));
  es_string_free(json);

  QStringList history;
  const QJsonArray saved = doc.object().value(QStringLiteral("query_history")).toArray();
  for (const QJsonValue &entry : saved) {
    const QString query = entry.toString().trimmed();
    if (!query.isEmpty()) {
      history.append(query);
    }
  }
  return history;
}

bool SearchController::rememberQuery(const QString &query, QString *error) {
  if (query.trimmed().isEmpty()) {
    return true;
  }

  char *engineError = nullptr;
  if (!es_remember_query(query.toUtf8().constData(), &engineError)) {
    if (error) {
      *error = crawlErrorText(engineError);
    }
    if (engineError) {
      es_string_free(engineError);
    }
    return false;
  }
  return true;
}

void SearchController::rebuildIndex() {
  if (m_rebuildRunning) {
    return;
  }
  m_rebuildRunning = true;

  struct CrawlResult {
    bool ok;
    QString error;
    qulonglong indexed;
  };
  QPromise<CrawlResult> promise;
  auto *watcher = new QFutureWatcher<CrawlResult>(this);
  connect(watcher, &QFutureWatcher<CrawlResult>::finished, this, [this, watcher]() {
    const auto result = watcher->result();
    watcher->deleteLater();
    m_rebuildRunning = false;
    emit rebuildFinished(result.ok, result.error, result.indexed);
  });
  watcher->setFuture(promise.future());
  std::thread([promise = std::move(promise)]() mutable {
    promise.start();
    char *error = nullptr;
    const bool ok = es_index_hdd(&error);
    promise.addResult(CrawlResult{ok, crawlErrorText(error), es_in_memory_index_len()});
    es_string_free(error);
    promise.finish();
  }).detach();
}

void SearchController::onSearchCallback(const EsSearchResultPayload *payload, void *userData) {
  if (!payload || !userData)
    return;
  auto *self = static_cast<SearchController *>(userData);

  std::vector<SearchResultItem> results;
  results.reserve(payload->count);

  for (size_t i = 0; i < payload->count; ++i) {
    const auto &item = payload->items[i];
    SearchResultItem row;
    row.fullPath = QString::fromUtf8(item.full_path);
    if (item.full_path_bytes && item.full_path_bytes_len > 0) {
      row.fullPathBytes = QByteArray(reinterpret_cast<const char *>(item.full_path_bytes),
                                     static_cast<qsizetype>(item.full_path_bytes_len));
    } else {
      row.fullPathBytes = row.fullPath.toUtf8();
    }
    row.name = QString::fromUtf8(item.name);
    row.dir = QString::fromUtf8(item.dir);
    row.symlinkTarget = QString::fromUtf8(item.symlink_target);
    row.sizeBytes = item.size_bytes;
    row.mtimeSec = item.mtime_sec;
    row.sortTimeSec = item.sort_time_sec;
    row.kind = static_cast<EsFileKind>(item.kind);
    row.dolphinStatus = static_cast<EsDolphinStatus>(item.dolphin_status);
    row.isDir = item.is_dir;
    row.deprioritized = item.deprioritized;
    row.matchPriority = item.match_priority;
    results.push_back(std::move(row));
  }

  const size_t totalMatched = payload->total_matched;
  const double elapsedSec = payload->elapsed_sec;
  const bool isPreview = payload->is_preview;
  const QString warning =
      payload->warning_message ? QString::fromUtf8(payload->warning_message) : QString();

  const quint64 generation = self->m_searchGeneration.load(std::memory_order_relaxed);
  QMetaObject::invokeMethod(
      self,
      [self, generation, results = std::move(results), totalMatched, elapsedSec, warning,
       isPreview]() mutable {
        if (self->m_searchGeneration.load(std::memory_order_relaxed) != generation) {
          return;
        }
        self->handleIncomingResults(std::move(results), totalMatched, elapsedSec, warning, isPreview);
      },
      Qt::QueuedConnection);
}

void SearchController::handleIncomingResults(std::vector<SearchResultItem> results,
                                             size_t totalMatched, double elapsedSec,
                                             const QString &warning, bool isPreview) {
  const bool refresh = m_receivedResults;
  m_receivedResults = true;

  SearchBatch batch;
  batch.totalMatched = totalMatched;
  batch.elapsedSec = elapsedSec;
  batch.warning = warning;
  batch.isPreview = isPreview;
  batch.isRefresh = refresh;

  // Let the view snapshot its selection before the model reset invalidates
  // persistent indexes, then publish the new rows and let it restore them.
  emit resultsAboutToApply(batch);
  m_model->setResults(std::move(results));
  batch.indexLength = es_in_memory_index_len();
  emit resultsReady(batch);
}
