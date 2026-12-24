#include "catalogue/openlibraryclient.h"

#include <common-qt/prelude.h>

OpenLibraryClient::OpenLibraryClient(Searcher searcher, QObject *parent)
    : QObject(parent), m_search(std::move(searcher)) {}

void OpenLibraryClient::searchBooks(const QString &query, SearchCallback callback) {
  const QString clean = query.trimmed();
  if (clean.isEmpty() || !m_search) {
    if (callback) {
      callback(false, {});
    }
    return;
  }

  const quint64 token = m_requests.next();
  m_search(clean, [this, clean, token, callback = std::move(callback)](
                      bool success, const QList<BookSearchResult> &results,
                      const CommonUi::ApiErrorInfo &error) {
    if (!m_requests.isCurrent(token)) {
      return;
    }
    if (success) {
      m_lastError.clear();
      m_lastErrorStatus = 0;
    } else {
      noteFailure(clean, error.httpStatus, error.message);
    }
    if (callback) {
      callback(success, results);
    }
  });
}

void OpenLibraryClient::enqueueSearch(const QString &query, SearchCallback callback) {
  const QString clean = query.trimmed();
  if (clean.isEmpty() || !m_search) {
    if (callback) {
      callback(false, {});
    }
    return;
  }
  if (m_queue.isEmpty() && !m_jobRunning) {
    m_batchFailures = 0;
    m_batchLastError.clear();
  }
  Job job;
  job.query = clean;
  job.callback = std::move(callback);
  job.id = ++m_jobSequence;
  m_queue.enqueue(job);
  pumpQueue();
}

void OpenLibraryClient::pumpQueue() {
  if (m_jobRunning) {
    return;
  }
  if (m_queue.isEmpty()) {
    if (m_batchFailures > 0) {
      const int failed = m_batchFailures;
      m_batchFailures = 0;
      emit queueDrained(failed, m_batchLastError);
    }
    return;
  }

  m_activeJob = m_queue.dequeue();
  m_jobRunning = true;

  const quint64 jobId = m_activeJob.id;
  const QString query = m_activeJob.query;
  m_search(query, [this, jobId, query](bool success, const QList<BookSearchResult> &results,
                                       const CommonUi::ApiErrorInfo &error) {
    if (!m_jobRunning || m_activeJob.id != jobId) {
      return;
    }
    if (!success) {
      noteFailure(query, error.httpStatus, error.message);
    }
    finishJob(success, results, error.httpStatus);
  });
}

void OpenLibraryClient::finishJob(bool success, const QList<BookSearchResult> &results,
                                  int status) {
  const Job job = m_activeJob;
  m_jobRunning = false;
  m_activeJob = Job();
  if (!success) {
    ++m_batchFailures;
    // No status means the daemon never answered: fail the rest of the queue
    // instead of repeating the same failure.
    if (status <= 0) {
      failQueuedLookups();
    }
  } else {
    m_lastError.clear();
    m_lastErrorStatus = 0;
  }
  if (job.callback) {
    job.callback(success, results);
  }
  pumpQueue();
}

void OpenLibraryClient::failQueuedLookups() {
  if (m_queue.isEmpty()) {
    return;
  }
  const QQueue<Job> pending = m_queue;
  m_queue.clear();
  m_batchLastError = m_lastError;
  qWarning().noquote() << QStringLiteral("[OpenLibrary] catalogue unreachable; skipping %1 "
                                         "queued lookup(s)")
                              .arg(pending.size());
  for (const Job &job : pending) {
    ++m_batchFailures;
    if (job.callback) {
      job.callback(false, {});
    }
  }
}

void OpenLibraryClient::noteFailure(const QString &query, int status, const QString &message) {
  // A negative status is Qt's "never answered" marker; the queue logic below
  // and the import summary both read 0 as "no answer".
  m_lastErrorStatus = qMax(status, 0);
  m_lastError = message.isEmpty() ? CommonUi::apiErrorStatusText(m_lastErrorStatus) : message;
  m_batchLastError = m_lastError;
  qWarning().noquote()
      << QStringLiteral("[OpenLibrary] search failed for \"%1\": %2").arg(query, m_lastError);
  emit searchFailed(query, m_lastError);
}
