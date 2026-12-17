#pragma once

#include <QList>

#include <concepts>

namespace CommonUi {

/// Bounded undo/redo history for value snapshots.
///
/// Callers store the state *before* a mutation with push(), then apply the
/// returned value from undo()/redo(). The current state is never stored twice:
/// undo() moves the live value onto the redo stack so a redo can restore it.
/// Past `limit`, the oldest entries are dropped.
template <typename T> class StateHistory {
public:
  explicit StateHistory(int limit = 100) : m_limit(qMax(1, limit)) {}

  void setLimit(int limit) {
    m_limit = qMax(1, limit);
    trim(m_undo);
    trim(m_redo);
  }
  int limit() const { return m_limit; }

  /// Records `state` as the last good value and invalidates redo.
  void push(const T &state) {
    m_undo.append(state);
    trim(m_undo);
    m_redo.clear();
  }

  /// push() unless `state` equals the most recent entry. Requires T to be
  /// equality-comparable; use plain push() otherwise.
  void pushIfChanged(const T &state) {
    if constexpr (requires(const T &left, const T &right) {
                    { left == right } -> std::convertible_to<bool>;
                  }) {
      if (!m_undo.isEmpty() && m_undo.constLast() == state) {
        return;
      }
    }
    push(state);
  }

  /// Pops the previous state, remembering `currentState` for redo; returns
  /// `currentState` unchanged when nothing to undo.
  T undo(const T &currentState) {
    if (m_undo.isEmpty()) {
      return currentState;
    }
    m_redo.append(currentState);
    trim(m_redo);
    return m_undo.takeLast();
  }

  /// Pops the next state, remembering `currentState` for undo; returns
  /// `currentState` unchanged when nothing to redo.
  T redo(const T &currentState) {
    if (m_redo.isEmpty()) {
      return currentState;
    }
    m_undo.append(currentState);
    trim(m_undo);
    return m_redo.takeLast();
  }

  bool canUndo() const { return !m_undo.isEmpty(); }
  bool canRedo() const { return !m_redo.isEmpty(); }
  int undoCount() const { return static_cast<int>(m_undo.size()); }
  int redoCount() const { return static_cast<int>(m_redo.size()); }

  void clear() {
    m_undo.clear();
    m_redo.clear();
  }

private:
  void trim(QList<T> &states) {
    while (states.size() > m_limit) {
      states.removeFirst();
    }
  }

  QList<T> m_undo;
  QList<T> m_redo;
  int m_limit;
};

}