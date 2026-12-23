#pragma once

#include <common-qt/lru_cache.h>
#include <common-qt/qt_queued_callable.h>

#include <QHash>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QRunnable>
#include <QSet>
#include <QString>
#include <QThread>
#include <QThreadPool>

#include <exception>
#include <functional>
#include <optional>
#include <utility>

namespace CommonUi {

/// Deduplicated, bounded background cache for expensive values (thumbnails, previews).
/// request() ignores cached/in-flight keys; loader runs off GUI thread.
/// invalidate()/clear() supersede outstanding loads; stale results are dropped.
/// Uses callbacks (not signals) because moc cannot process class templates.
template <typename Key, typename Value> class AsyncAssetCache : public QObject {
public:
  using Loader = std::function<Value(const Key &)>;
  using ReadyHandler = std::function<void(const Key &, const Value &)>;
  using ErrorHandler = std::function<void(const Key &, const QString &)>;

  explicit AsyncAssetCache(Loader loader, int capacity = 100, int maxThreads = 2,
                           QObject *parent = nullptr)
      : QObject(parent), m_loader(std::move(loader)), m_cache(capacity) {
    m_pool.setMaxThreadCount(qMax(1, maxThreads));
  }

  ~AsyncAssetCache() override { m_pool.waitForDone(); }

  AsyncAssetCache(const AsyncAssetCache &) = delete;
  AsyncAssetCache &operator=(const AsyncAssetCache &) = delete;

  /// Cached value (MRU). Never starts a load.
  std::optional<Value> get(const Key &key) { return m_cache.get(key); }

  /// Value lookup without changing recency.
  std::optional<Value> peek(const Key &key) const { return m_cache.peek(key); }

  bool contains(const Key &key) const { return m_cache.contains(key); }

  /// Loads `key` if not cached or in-flight. Ready handler fires when cached.
  void request(const Key &key) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_tokens.contains(key) || !m_loader) {
      return;
    }
    if (auto cached = m_cache.get(key)) {
      if (m_readyHandler) {
        m_readyHandler(key, *cached);
      }
      return;
    }

    const quint64 token = ++m_nextToken;
    m_tokens.insert(key, token);
    Loader loader = m_loader;
    auto load = [this, key, token, loader = std::move(loader)]() mutable {
      Value value{};
      QString error;
      bool ok = true;
      try {
        value = loader(key);
      } catch (const std::exception &exception) {
        ok = false;
        error = QString::fromUtf8(exception.what());
      } catch (...) {
        ok = false;
        error = QStringLiteral("Unknown background task failure");
      }

      QMetaObject::invokeMethod(
          this,
          detail::QtQueuedCallable{[this, key, token, ok, error,
                                    value = std::move(value)]() mutable {
            if (m_tokens.value(key, 0) != token) {
              return;
            }
            m_tokens.remove(key);

            if (!ok) {
              if (m_errorHandler) {
                m_errorHandler(key, error);
              }
              return;
            }

            if (m_cache.capacity() <= 0) {
              if (m_readyHandler) {
                m_readyHandler(key, value);
              }
              return;
            }
            m_cache.insert(key, std::move(value));
            if (const auto stored = m_cache.peek(key); stored && m_readyHandler) {
              m_readyHandler(key, *stored);
            }
          }},
          Qt::QueuedConnection);
    };
    m_pool.start(QRunnable::create(detail::QtQueuedCallable{std::move(load)}));
  }

  void requestAll(const QList<Key> &keys) {
    for (const Key &key : keys) {
      request(key);
    }
  }

  /// Stores externally-produced value; supersedes in-flight load. Ready handler not called.
  void insert(const Key &key, const Value &value) {
    m_tokens.remove(key);
    m_cache.insert(key, value);
  }

  /// Drops cached value and supersedes in-flight load.
  void invalidate(const Key &key) {
    m_tokens.remove(key);
    m_cache.remove(key);
  }

  /// Empties cache and supersedes all outstanding loads.
  void clear() {
    m_tokens.clear();
    m_cache.clear();
  }

  void setCapacity(int capacity) { m_cache.setCapacity(capacity); }
  int capacity() const { return m_cache.capacity(); }

  /// Memory bound (in addition to entry count). No-op until size function is set.
  void setByteBudget(qint64 bytes) { m_cache.setByteBudget(bytes); }
  qint64 byteBudget() const { return m_cache.byteBudget(); }
  qint64 bytesUsed() const { return m_cache.bytesUsed(); }
  void setSizeFunction(std::function<qint64(const Key &, const Value &)> sizeOf) {
    m_cache.setSizeFunction(std::move(sizeOf));
  }
  /// Keys that must survive capacity/byte-budget eviction (e.g. visible rows).
  void setPinnedKeys(QSet<Key> keys) { m_cache.setPinnedKeys(std::move(keys)); }
  int size() const { return m_cache.size(); }
  bool isEmpty() const { return m_cache.isEmpty(); }

  bool isLoading(const Key &key) const { return m_tokens.contains(key); }
  int pendingCount() const { return static_cast<int>(m_tokens.size()); }

  void setReadyHandler(ReadyHandler handler) { m_readyHandler = std::move(handler); }
  void setErrorHandler(ErrorHandler handler) { m_errorHandler = std::move(handler); }

  int maxThreads() const { return m_pool.maxThreadCount(); }

private:
  Loader m_loader;
  ReadyHandler m_readyHandler;
  ErrorHandler m_errorHandler;
  LruCache<Key, Value> m_cache;
  QHash<Key, quint64> m_tokens;
  quint64 m_nextToken = 0;
  QThreadPool m_pool;
};

}
