#pragma once

#include <QList>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <utility>

namespace CommonUi {

/// Debounced writer for in-place text edits (notes, titles, tags).
/// Call flushNow() on selection change, window close, SIGTERM.
/// Keyed so commit targets correct record after selection moves.
/// Callback (not signal) because moc cannot process class templates.
template <typename T> class AutoSaveBuffer : public QObject {
public:
  using CommitHandler = std::function<void(const QString &key, const T &value)>;

  AutoSaveBuffer(int debounceMs, CommitHandler commitHandler, QObject *parent = nullptr)
      : QObject(parent), m_commit(std::move(commitHandler)) {
    m_timer.setSingleShot(true);
    m_timer.setInterval(qMax(0, debounceMs));
    connect(&m_timer, &QTimer::timeout, this, [this]() { flushNow(); });
  }

  void setCommitHandler(CommitHandler commitHandler) { m_commit = std::move(commitHandler); }

  /// Records `value` for `key` and (re)arms the debounce timer.
  void stage(const QString &key, const T &value) {
    if (key.isEmpty()) {
      return;
    }
    for (auto &entry : m_staged) {
      if (entry.first == key) {
        entry.second = value;
        if (m_timer.interval() > 0) {
          m_timer.start();
        } else {
          flushNow();
        }
        return;
      }
    }
    m_staged.append({key, value});
    if (m_timer.interval() > 0) {
      m_timer.start();
    } else {
      flushNow();
    }
  }

  /// Commits every staged value synchronously, in staging order. Staged values
  /// survive a flush with no commit handler set, so nothing is dropped silently.
  void flushNow() {
    m_timer.stop();
    if (m_staged.isEmpty() || !m_commit) {
      return;
    }

    auto staged = std::move(m_staged);
    m_staged.clear();
    for (const auto &entry : staged) {
      m_commit(entry.first, entry.second);
    }
  }

  bool isDirty(const QString &key) const {
    for (const auto &entry : m_staged) {
      if (entry.first == key) {
        return true;
      }
    }
    return false;
  }

  bool hasPendingWrites() const { return !m_staged.isEmpty(); }

  /// Drops staged value for `key` without writing.
  void discard(const QString &key) {
    for (auto it = m_staged.begin(); it != m_staged.end(); ++it) {
      if (it->first == key) {
        m_staged.erase(it);
        break;
      }
    }
    if (m_staged.isEmpty()) {
      m_timer.stop();
    }
  }

  void discardAll() {
    m_timer.stop();
    m_staged.clear();
  }

  QStringList dirtyKeys() const {
    QStringList keys;
    keys.reserve(m_staged.size());
    for (const auto &entry : m_staged) {
      keys.append(entry.first);
    }
    return keys;
  }

  int debounceInterval() const { return m_timer.interval(); }

  void setDebounceInterval(int msec) { m_timer.setInterval(qMax(0, msec)); }

private:
  QTimer m_timer;
  QList<QPair<QString, T>> m_staged;
  CommitHandler m_commit;
};

}