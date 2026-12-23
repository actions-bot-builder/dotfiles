// Build and run from the repository root:
// c++ -std=c++23 -O3 -DNDEBUG $(pkg-config --cflags Qt6Core) \
//   -I include \
//   benchmarks/lru_cache_bench.cpp \
//   $(pkg-config --libs Qt6Core) -o /tmp/lru-cache-bench && /tmp/lru-cache-bench

#include <common-qt/lru_cache.h>

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QString>

#include <algorithm>
#include <iostream>
#include <list>
#include <optional>
#include <random>
#include <vector>

/// The pre-refactor QHash + QList behavior, kept here as a benchmark baseline.
class ListScanCache {
public:
  explicit ListScanCache(int) {}

  void insert(const QString &key, int value) {
    m_values.insert(key, value);
    m_recency.append(key);
  }

  std::optional<int> get(const QString &key) {
    auto value = m_values.find(key);
    if (value == m_values.end()) {
      return std::nullopt;
    }
    m_recency.removeAll(key);
    m_recency.append(key);
    return value.value();
  }

private:
  QHash<QString, int> m_values;
  QList<QString> m_recency;
};

/// Candidate representation: a list node per entry and a hash from key to node.
class ListIteratorCache {
public:
  explicit ListIteratorCache(int) {}

  void insert(const QString &key, int value) {
    m_values.insert(key, value);
    m_recency.push_back(key);
    m_positions.insert(key, std::prev(m_recency.end()));
  }

  std::optional<int> get(const QString &key) {
    auto value = m_values.find(key);
    if (value == m_values.end()) {
      return std::nullopt;
    }
    auto position = m_positions.find(key);
    m_recency.splice(m_recency.end(), m_recency, position.value());
    return value.value();
  }

private:
  QHash<QString, int> m_values;
  std::list<QString> m_recency;
  QHash<QString, std::list<QString>::iterator> m_positions;
};

struct Trace {
  std::vector<QString> keys;
  std::vector<int> sequence;
};

Trace makeTrace(int capacity, int operations) {
  Trace trace;
  trace.keys.reserve(capacity);
  for (int i = 0; i < capacity; ++i) {
    trace.keys.push_back(QStringLiteral("poster-%1").arg(i));
  }
  trace.sequence.reserve(operations);
  std::mt19937 rng(0x5eed + capacity);
  std::uniform_int_distribution<int> all(0, capacity - 1);
  std::uniform_int_distribution<int> hot(0, std::max(0, capacity / 8 - 1));
  std::uniform_int_distribution<int> percent(0, 99);
  for (int i = 0; i < operations; ++i) {
    trace.sequence.push_back(percent(rng) < 80 ? hot(rng) : all(rng));
  }
  return trace;
}

template <typename Cache, typename Get>
qint64 measure(Cache &cache, const Trace &trace, int operations, Get get) {
  quint64 checksum = 0;
  QElapsedTimer timer;
  timer.start();
  for (int i = 0; i < operations; ++i) {
    const auto value = get(cache, trace.keys[trace.sequence[i]]);
    checksum += static_cast<quint64>(value.value_or(-1));
  }
  const qint64 elapsed = timer.nsecsElapsed();
  if (checksum == 0) {
    std::cerr << "unexpected checksum\n";
  }
  return elapsed;
}

template <typename Cache, typename Get>
std::vector<double> measureRepeats(const Trace &trace, int capacity, int operations,
                                   Get get) {
  std::vector<double> samples;
  for (int repeat = 0; repeat < 5; ++repeat) {
    Cache cache(capacity);
    for (int i = 0; i < capacity; ++i) {
      cache.insert(trace.keys[i], i);
    }
    samples.push_back(measure(cache, trace, operations, get) / 1e6);
  }
  std::sort(samples.begin(), samples.end());
  return samples;
}

int main() {
  constexpr int operations = 1'000'000;
  for (const int capacity : {200, 400, 500}) {
    const Trace trace = makeTrace(capacity, operations);
    const auto baseline = measureRepeats<ListScanCache>(
        trace, capacity, operations,
        [](auto &cache, const QString &key) { return cache.get(key); });
    const auto candidate = measureRepeats<ListIteratorCache>(
        trace, capacity, operations,
        [](auto &cache, const QString &key) { return cache.get(key); });
    const auto implementation = measureRepeats<CommonUi::LruCache<QString, int>>(
        trace, capacity, operations,
        [](auto &cache, const QString &key) { return cache.get(key); });
    std::cout << "capacity=" << capacity << " ops=" << operations
              << " repeats=5 median_ms baseline_QList=" << baseline[2]
              << " candidate_list_iterator=" << candidate[2]
              << " CommonUi_LruCache=" << implementation[2]
              << " speedup=" << baseline[2] / implementation[2] << "x\n";
  }
}
