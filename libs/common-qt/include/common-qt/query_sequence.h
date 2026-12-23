#pragma once

#include <QtGlobal>

namespace CommonUi {

/// Drops replies superseded by a newer request: take a token via `next()`
/// before starting the request, check `isCurrent()` in the reply handler -- a
/// slow first query must not overwrite the results of a later one.
class QuerySequence {
public:
  quint64 next() { return ++m_current; }
  bool isCurrent(quint64 token) const { return token == m_current; }
  quint64 current() const { return m_current; }

  /// Invalidates every token handed out so far.
  void invalidate() { ++m_current; }

private:
  quint64 m_current = 0;
};

}