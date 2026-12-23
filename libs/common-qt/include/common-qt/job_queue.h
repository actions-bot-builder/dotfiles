#pragma once

#include <common-qt/qt_queued_callable.h>

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QRunnable>
#include <QThread>
#include <QThreadPool>

#include <atomic>
#include <functional>
#include <memory>
#include <utility>

namespace CommonUi {

/// Runs background job generations on a private thread pool. Starting a new
/// generation cancels the previous one; stale results are dropped.

template <typename Input, typename Output> class JobQueue {
  class DeliveryDispatcher : public QObject {
  public:
    explicit DeliveryDispatcher(QObject *owner) : m_owner(owner) {}

    void post(std::function<void()> delivery) {
      QMetaObject::invokeMethod(
          this,
          [this, delivery = std::move(delivery)]() mutable {
            // This check runs on the owner's Qt thread. Workers only enqueue
            // against this queue-owned dispatcher, never a borrowed owner ptr.
            if (m_owner) {
              delivery();
            }
          },
          Qt::QueuedConnection);
    }

  private:
    QPointer<QObject> m_owner;
  };

public:
  using CancelToken = std::shared_ptr<std::atomic_bool>;
  using Emit = std::function<void(const Output &)>;
  using Work =
      std::function<Output(const Input &, const CancelToken &, const Emit &)>;

  using ProgressHandler = std::function<void(quint64, const Output &)>;
  using CompletedHandler = std::function<void(quint64, const Output &)>;
  using FinishedHandler = std::function<void(quint64)>;

  /// `owner` receives queued deliveries and must outlive the queue. A null
  /// owner invokes handlers inline on the worker thread.
  explicit JobQueue(QObject *owner, int maxThreadCount = 1)
      : m_inlineDispatch(owner == nullptr),
        m_dispatcher(owner ? std::make_unique<DeliveryDispatcher>(owner) : nullptr),
        m_state(std::make_shared<State>()) {
    if (owner && m_dispatcher->thread() != owner->thread()) {
      m_dispatcher->moveToThread(owner->thread());
    }
    m_pool = new QThreadPool();
    m_pool->setMaxThreadCount(qMax(1, maxThreadCount));
    m_pool->setExpiryTimeout(30000);
  }

  ~JobQueue() {
    // The owner may already be mid-destruction, so nothing is posted here.
    m_state->cancelled->store(true);
    m_state->pending = 0;
    // The dispatcher is captured by worker closures, so it must remain alive
    // until every runnable has returned. Cancellation is cooperative; a work
    // item that ignores it can make destruction wait for that item.
    m_pool->waitForDone();
    delete m_pool;
    m_pool = nullptr;
    if (m_dispatcher && m_dispatcher->thread() != QThread::currentThread()) {
      // The queue is normally destroyed with its owner on the same thread.
      // If it is not, defer QObject deletion to its affinity thread.
      m_dispatcher->deleteLater();
      m_dispatcher.release();
    }
  }

  JobQueue(const JobQueue &) = delete;
  JobQueue &operator=(const JobQueue &) = delete;

  void setHandlers(ProgressHandler onProgress, CompletedHandler onCompleted,
                   FinishedHandler onFinished) {
    Q_ASSERT(!m_dispatcher || QThread::currentThread() == m_dispatcher->thread());
    m_state->onProgress = std::move(onProgress);
    m_state->onCompleted = std::move(onCompleted);
    m_state->onFinished = std::move(onFinished);
  }

  /// Cancels the active generation and starts a fresh one.
  quint64 startGeneration() {
    Q_ASSERT(!m_dispatcher || QThread::currentThread() == m_dispatcher->thread());
    cancelAll();
    const quint64 generation = m_state->generation.fetch_add(1) + 1;
    m_state->cancelled = std::make_shared<std::atomic_bool>(false);
    return generation;
  }

  /// Abandons outstanding jobs. Emits the finished callback if work was
  /// pending, so callers waiting on pendingJobs() never stall.
  void cancelAll() {
    Q_ASSERT(!m_dispatcher || QThread::currentThread() == m_dispatcher->thread());
    m_state->cancelled->store(true);
    if (m_state->pending > 0) {
      m_state->pending = 0;
      if (m_state->onFinished) {
        m_state->onFinished(m_state->generation.load());
      }
    }
  }

  /// Queues one job. Ignored when `generation` is stale or empty.
  void submit(quint64 generation, Input input, Work work) {
    Q_ASSERT(!m_dispatcher || QThread::currentThread() == m_dispatcher->thread());
    if (!work || generation != m_state->generation.load() ||
        m_state->cancelled->load()) {
      return;
    }

    const std::shared_ptr<State> state = m_state;
    const CancelToken cancelled = m_state->cancelled;
    DeliveryDispatcher *const dispatcher = m_dispatcher.get();
    const bool inlineDispatch = m_inlineDispatch;
    ++m_state->pending;

    auto run = [state, cancelled, dispatcher, inlineDispatch, generation,
                input = std::move(input),
                work = std::move(work)]() mutable {
      if (cancelled->load()) {
        return;
      }

      const auto post = [state, cancelled, dispatcher, inlineDispatch,
                         generation](std::function<void(State &)> apply) {
        if (cancelled->load()) {
          return;
        }
        if (inlineDispatch) {
          if (state->generation.load() == generation && !cancelled->load()) {
            apply(*state);
          }
          return;
        }
        dispatcher->post([state, cancelled, generation, apply = std::move(apply)]() mutable {
          if (state->generation.load() == generation && !cancelled->load()) {
            apply(*state);
          }
        });
      };

      Output output{};
      try {
        output = work(input, cancelled, [post](const Output &progress) {
          post([progress](State &state) {
            if (state.onProgress) {
              state.onProgress(state.generation.load(), progress);
            }
          });
        });
      } catch (...) {
        // Contained on purpose: the pending slot is released below so the
        // generation still finishes; work reports failure through its output.
        output = Output{};
      }

      if (cancelled->load()) {
        return;
      }

      post([output = std::move(output)](State &state) {
        if (state.onCompleted) {
          state.onCompleted(state.generation.load(), output);
        }
        // Atomic: cancelAll() on the owner's thread clears the counter while a
        // worker may still be finishing. A cleared counter must not make this
        // decrement look like the last job, hence the fetch_sub result.
        const int remaining = state.pending.fetch_sub(1) - 1;
        if (remaining == 0 && state.onFinished) {
          state.onFinished(state.generation.load());
        }
      });
    };
    m_pool->start(QRunnable::create(detail::QtQueuedCallable{std::move(run)}));
  }

  quint64 generation() const { return m_state->generation.load(); }
  int pendingJobs() const { return m_state->pending.load(); }

  bool isCancelled(quint64 generation) const {
    return generation != m_state->generation.load() || m_state->cancelled->load();
  }

private:
  struct State {
    std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
    std::atomic<quint64> generation{0};
    std::atomic<int> pending{0};
    ProgressHandler onProgress;
    CompletedHandler onCompleted;
    FinishedHandler onFinished;
  };

  const bool m_inlineDispatch;
  std::unique_ptr<DeliveryDispatcher> m_dispatcher;
  std::shared_ptr<State> m_state;
  QThreadPool *m_pool = nullptr;
};

}
