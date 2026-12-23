#pragma once

#include <QHash>
#include <QList>
#include <QSet>

#include <functional>
#include <iterator>
#include <list>
#include <optional>
#include <utility>

namespace CommonUi {

/// Fixed-capacity least-recently-used cache.
///
/// Recency is a std::list with a hash map of iterators, so a hit moves its node
/// to the MRU end in O(1) time without scanning the recency sequence.
template <typename Key, typename Value> class LruCache {
public:
  explicit LruCache(int capacity = 0) : m_capacity(qMax(0, capacity)) {}

  LruCache(const LruCache &other)
      : m_entries(other.m_entries), m_sizes(other.m_sizes), m_pinned(other.m_pinned),
        m_capacity(other.m_capacity), m_sizeOf(other.m_sizeOf),
        m_byteBudget(other.m_byteBudget), m_bytesUsed(other.m_bytesUsed) {
    for (const Key &key : other.m_recency) {
      m_recency.push_back(key);
      m_recencyPositions.insert(key, std::prev(m_recency.end()));
    }
  }

  LruCache &operator=(const LruCache &other) {
    if (this != &other) {
      LruCache copy(other);
      swap(copy);
    }
    return *this;
  }

  LruCache(LruCache &&) = default;
  LruCache &operator=(LruCache &&) = default;

  void setCapacity(int capacity) {
    m_capacity = qMax(0, capacity);
    evictOverflow();
    evictToBudget();
  }
  int capacity() const { return m_capacity; }

  /// Optional value weighing for byte-bounded caches (images, decoded payloads).
  /// Without one the cache is bounded by capacity alone.
  void setSizeFunction(std::function<qint64(const Key &, const Value &)> sizeOf) {
    m_sizeOf = std::move(sizeOf);
    recomputeBytes();
  }
  bool hasSizeFunction() const { return static_cast<bool>(m_sizeOf); }
  void setByteBudget(qint64 bytes) {
    m_byteBudget = qMax<qint64>(0, bytes);
    evictToBudget();
  }
  qint64 byteBudget() const { return m_byteBudget; }
  qint64 bytesUsed() const { return m_bytesUsed; }
  int size() const { return static_cast<int>(m_entries.size()); }
  bool isEmpty() const { return m_entries.isEmpty(); }

  /// Keys that must stay cached even when capacity or the byte budget would
  /// otherwise evict them. Used for thumbnails currently painted in a view.
  /// If every entry is pinned the cache may temporarily exceed its bounds.
  void setPinnedKeys(QSet<Key> keys) {
    m_pinned = std::move(keys);
    evictOverflow();
    evictToBudget();
  }
  const QSet<Key> &pinnedKeys() const { return m_pinned; }

  bool contains(const Key &key) const { return m_entries.contains(key); }

  std::optional<Value> get(const Key &key) {
    auto it = m_entries.find(key);
    if (it == m_entries.end()) {
      return std::nullopt;
    }
    touch(key);
    return it.value();
  }

  /// Value lookup that does not change recency.
  std::optional<Value> peek(const Key &key) const {
    auto it = m_entries.constFind(key);
    if (it == m_entries.constEnd()) {
      return std::nullopt;
    }
    return it.value();
  }

  void insert(const Key &key, const Value &value) {
    insertEntry(key, Value(value));
  }

  void insert(const Key &key, Value &&value) { insertEntry(key, std::move(value)); }

  void remove(const Key &key) {
    const auto size = m_sizes.constFind(key);
    if (size != m_sizes.constEnd()) {
      m_bytesUsed -= size.value();
      m_sizes.erase(size);
    }
    if (m_entries.remove(key) > 0) {
      removeFromRecency(key);
    }
  }

  void clear() {
    m_entries.clear();
    m_recency.clear();
    m_recencyPositions.clear();
    m_sizes.clear();
    m_bytesUsed = 0;
  }

  /// Keys from least to most recently used.
  QList<Key> keysByRecency() const {
    QList<Key> keys;
    keys.reserve(static_cast<qsizetype>(m_recency.size()));
    for (const Key &key : m_recency) {
      keys.append(key);
    }
    return keys;
  }

  template <typename Predicate> void removeIf(Predicate predicate) {
    for (auto it = m_entries.begin(); it != m_entries.end();) {
      if (predicate(it.key())) {
        const Key key = it.key();
        m_bytesUsed -= m_sizes.value(key, 0);
        m_sizes.remove(key);
        removeFromRecency(key);
        it = m_entries.erase(it);
      } else {
        ++it;
      }
    }
  }

private:
  using Recency = std::list<Key>;

  void swap(LruCache &other)  noexcept {
    m_entries.swap(other.m_entries);
    m_sizes.swap(other.m_sizes);
    m_recency.swap(other.m_recency);
    m_recencyPositions.swap(other.m_recencyPositions);
    m_pinned.swap(other.m_pinned);
    std::swap(m_capacity, other.m_capacity);
    m_sizeOf.swap(other.m_sizeOf);
    std::swap(m_byteBudget, other.m_byteBudget);
    std::swap(m_bytesUsed, other.m_bytesUsed);
  }

  void removeFromRecency(const Key &key) {
    auto it = m_recencyPositions.find(key);
    if (it == m_recencyPositions.end()) {
      return;
    }
    m_recency.erase(it.value());
    m_recencyPositions.erase(it);
  }

  void insertEntry(const Key &key, Value &&value) {
    if (m_capacity <= 0) {
      return;
    }
    const qint64 size = m_sizeOf ? m_sizeOf(key, value) : 0;
    m_bytesUsed -= m_sizes.value(key, 0);
    if (m_sizeOf) {
      m_sizes.insert(key, size);
      m_bytesUsed += size;
    }
    m_entries.insert(key, std::move(value));
    touch(key);
    evictOverflow();
    evictToBudget();
  }

  void recomputeBytes() {
    m_bytesUsed = 0;
    m_sizes.clear();
    if (!m_sizeOf) {
      return;
    }
    for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
      const qint64 size = m_sizeOf(it.key(), it.value());
      m_sizes.insert(it.key(), size);
      m_bytesUsed += size;
    }
    evictToBudget();
  }

  void evictToBudget() {
    if (!m_sizeOf || m_byteBudget <= 0) {
      return;
    }
    while (m_bytesUsed > m_byteBudget && removeOldestUnpinned()) {
    }
  }

  /// Removes the least-recently-used entry that is not pinned. Pinned entries
  /// stay cached even if that leaves the cache above its configured bounds.
  bool removeOldestUnpinned() {
    std::optional<Key> oldestUnpinned;
    for (const Key &key : m_recency) {
      if (!m_pinned.contains(key)) {
        oldestUnpinned = key;
        break;
      }
    }
    if (!oldestUnpinned) {
      return false;
    }
    remove(*oldestUnpinned);
    return true;
  }

  void touch(const Key &key) {
    auto position = m_recencyPositions.find(key);
    if (position == m_recencyPositions.end()) {
      m_recency.push_back(key);
      m_recencyPositions.insert(key, std::prev(m_recency.end()));
      return;
    }
    m_recency.splice(m_recency.end(), m_recency, position.value());
  }

  void evictOverflow() {
    while (m_entries.size() > m_capacity && removeOldestUnpinned()) {
    }
    if (m_capacity <= 0) {
      clear();
    }
  }

  QHash<Key, Value> m_entries;
  QHash<Key, qint64> m_sizes;
  Recency m_recency;
  QHash<Key, typename Recency::iterator> m_recencyPositions;
  QSet<Key> m_pinned;
  int m_capacity;
  std::function<qint64(const Key &, const Value &)> m_sizeOf;
  qint64 m_byteBudget = 0;
  qint64 m_bytesUsed = 0;
};

}
