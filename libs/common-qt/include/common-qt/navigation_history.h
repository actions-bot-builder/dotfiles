#pragma once

#include <QList>
#include <QString>
#include <QWidget>

#include <concepts>
#include <functional>
#include <optional>

namespace CommonUi {

namespace NavigationDetail {
/// Installs a back/forward mouse-button filter over `target` and everything
/// inside it. The filter is owned by `target`.
void installBackForwardFilter(QWidget *target, std::function<void(bool forward)> navigate);
}
/// Browser-style back/forward history for value snapshots.
///
/// Recording a new entry after going back trims the forward branch, duplicate
/// consecutive entries are ignored, and past `maxEntries` the oldest entry is
/// dropped. Navigation is a plain value in/out, so it works for a QString id, a
/// window view description, or any other copyable type.
///
/// Callbacks replace Qt signals because moc cannot process class templates;
/// `currentChanged` fires for a recorded entry and for every back/forward move,
/// which is where a host applies the returned value.
template <typename T> class NavigationHistory {
public:
  using ChangeHandler = std::function<void()>;
  using CurrentHandler = std::function<void(const T &entry)>;
  /// True when `record()` should treat the two entries as the same place.
  using Comparator = std::function<bool(const T &left, const T &right)>;

  explicit NavigationHistory(int maxEntries = 100) : m_maxEntries(qMax(1, maxEntries)) {}

  void setMaxEntries(int maxEntries) {
    m_maxEntries = qMax(1, maxEntries);
    trim();
  }
  int maxEntries() const { return m_maxEntries; }

  /// Entries nearer than this are treated as duplicates by record().
  void setComparator(Comparator comparator) { m_comparator = std::move(comparator); }

  void setChangeHandler(ChangeHandler handler) { m_changeHandler = std::move(handler); }
  void setCurrentHandler(CurrentHandler handler) { m_currentHandler = std::move(handler); }

  /// Records `entry` as the current place. A matching current entry is ignored
  /// and a new entry after going back discards the forward branch.
  void record(const T &entry) {
    if (samePlace(currentValue(), entry)) {
      return;
    }
    while (m_items.size() > m_currentIndex + 1) {
      m_items.removeLast();
    }
    m_items.append(entry);
    trim();
    m_currentIndex = m_items.size() - 1;
    notifyChanged();
    notifyCurrent();
  }

  bool canGoBack() const { return m_currentIndex > 0; }
  bool canGoForward() const { return m_currentIndex >= 0 && m_currentIndex < m_items.size() - 1; }

  /// Previous entry, or nothing when there is nowhere to go. Also notifies
  /// handlers with the entry it returned.
  std::optional<T> goBack() {
    if (!canGoBack()) {
      return std::nullopt;
    }
    --m_currentIndex;
    notifyAfterNavigation();
    return currentValue();
  }

  /// Next entry, or nothing when there is nowhere to go.
  std::optional<T> goForward() {
    if (!canGoForward()) {
      return std::nullopt;
    }
    ++m_currentIndex;
    notifyAfterNavigation();
    return currentValue();
  }

  std::optional<T> current() const { return currentValue(); }

  const QList<T> &history() const { return m_items; }
  int currentIndex() const { return m_currentIndex; }

  void clear() {
    m_items.clear();
    m_currentIndex = -1;
    notifyChanged();
  }

  /// Intercepts Qt::BackButton / Qt::ForwardButton anywhere inside `target` and
  /// drives goBack()/goForward(). Presses inside the target are consumed.
  ///
  /// A host whose navigation also changes what it displays (selecting a row,
  /// switching a view) passes `navigate` and applies the result itself; the
  /// callback replaces the default goBack()/goForward() call.
  void installMouseFilter(QWidget *target,
                          std::function<void(bool forward)> navigate = {}) {
    if (!target) {
      return;
    }
    NavigationDetail::installBackForwardFilter(
        target, [this, navigate = std::move(navigate)](bool forward) {
          if (navigate) {
            navigate(forward);
            return;
          }
          if (forward) {
            goForward();
          } else {
            goBack();
          }
        });
  }

private:
  std::optional<T> currentValue() const {
    if (m_currentIndex < 0 || m_currentIndex >= m_items.size()) {
      return std::nullopt;
    }
    return m_items[m_currentIndex];
  }

  bool samePlace(const std::optional<T> &left, const T &right) const {
    if (!left.has_value()) {
      return false;
    }
    if (m_comparator) {
      return m_comparator(*left, right);
    }
    if constexpr (requires(const T &a, const T &b) {
                    { a == b } -> std::convertible_to<bool>;
                  }) {
      return *left == right;
    }
    return false;
  }

  void trim() {
    while (m_items.size() > m_maxEntries) {
      m_items.removeFirst();
      if (m_currentIndex > 0) {
        --m_currentIndex;
      }
    }
    if (m_items.isEmpty()) {
      m_currentIndex = -1;
    } else if (m_currentIndex >= m_items.size()) {
      m_currentIndex = m_items.size() - 1;
    }
  }

  void notifyChanged() {
    if (m_changeHandler) {
      m_changeHandler();
    }
  }
  void notifyCurrent() {
    if (!m_currentHandler) {
      return;
    }
    if (const std::optional<T> value = currentValue()) {
      m_currentHandler(*value);
    }
  }
  void notifyAfterNavigation() {
    notifyChanged();
    notifyCurrent();
  }

  QList<T> m_items;
  int m_currentIndex = -1;
  int m_maxEntries;
  Comparator m_comparator;
  ChangeHandler m_changeHandler;
  CurrentHandler m_currentHandler;
};

}
