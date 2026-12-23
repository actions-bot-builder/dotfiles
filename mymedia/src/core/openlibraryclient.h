#pragma once

#include "core/models.h"

#include <common-qt/api_error.h>
#include <common-qt/query_sequence.h>

#include <QObject>
#include <QQueue>
#include <QString>
#include <QStringList>

#include <functional>

/// Queues the book lookups the catalogue tab and the Kindle import make. The
/// provider call itself belongs to the daemon, so the owner injects it.
class OpenLibraryClient : public QObject {
  Q_OBJECT
public:
  using SearchCallback = std::function<void(bool success, const QList<BookSearchResult> &results)>;
  using Reply = std::function<void(bool success, const QList<BookSearchResult> &results,
                                   const CommonUi::ApiErrorInfo &error)>;
  using Searcher = std::function<void(const QString &query, Reply reply)>;

  explicit OpenLibraryClient(Searcher searcher, QObject *parent = nullptr);

  /// Only the newest request reports back, so typing is never answered out of
  /// order.
  void searchBooks(const QString &query, SearchCallback callback);

  /// Queued lookup where every job runs, one at a time: the Kindle import must
  /// not have all but its last reply dropped by the newest-wins rule above.
  void enqueueSearch(const QString &query, SearchCallback callback);

  QString lastError() const { return m_lastError; }
  int lastErrorStatus() const { return m_lastErrorStatus; }
  int pendingSearches() const { return int(m_queue.size()); }

signals:
  void queueDrained(int failed, const QString &lastError);
  void searchFailed(const QString &query, const QString &error);

private:
  struct Job {
    QString query;
    SearchCallback callback;
    quint64 id = 0;
  };

  void pumpQueue();
  void finishJob(bool success, const QList<BookSearchResult> &results, int status);
  /// Fails the rest of the queue after the catalogue proved unreachable.
  void failQueuedLookups();
  void noteFailure(const QString &query, int status, const QString &message);

  Searcher m_search;
  CommonUi::QuerySequence m_requests;

  QQueue<Job> m_queue;
  Job m_activeJob;
  bool m_jobRunning = false;
  quint64 m_jobSequence = 0;
  int m_batchFailures = 0;
  QString m_lastError;
  int m_lastErrorStatus = 0;
  /// Per batch: a later success must not erase an earlier failure.
  QString m_batchLastError;
};
