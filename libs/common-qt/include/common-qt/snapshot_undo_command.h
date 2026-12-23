#pragma once

#include <QUndoCommand>

#include <functional>
#include <utility>

namespace CommonUi {

/// Undoable change stored as complete before/after snapshots. By default, the
/// caller applies the change before pushing; the first `redo()` is skipped.
/// `prepareAfter` lazily builds the after-state on that first redo, while
/// `applyOnFirstRedo` makes `push()` perform the change. Ensure callbacks do not
/// outlive captured objects (use `QPointer` when needed).

template <typename T> class SnapshotUndoCommand : public QUndoCommand {
public:
  using ApplyFn = std::function<void(const T &state)>;
  /// Mutates the stored after-state once, on the first redo.
  using PrepareFn = std::function<void(T &state)>;

  SnapshotUndoCommand(T before, T after, ApplyFn apply, const QString &text = QString(),
                      PrepareFn prepareAfter = {}, bool applyOnFirstRedo = false)
      : QUndoCommand(text), m_before(std::move(before)), m_after(std::move(after)),
        m_apply(std::move(apply)), m_prepareAfter(std::move(prepareAfter)),
        m_applyOnFirstRedo(applyOnFirstRedo) {}

  void undo() override {
    if (m_apply) {
      m_apply(m_before);
    }
  }

  void redo() override {
    if (m_firstRedo) {
      m_firstRedo = false;
      if (m_prepareAfter) {
        m_prepareAfter(m_after);
      } else if (!m_applyOnFirstRedo) {
        return;
      }
    }
    if (m_apply) {
      m_apply(m_after);
    }
  }

private:
  T m_before;
  T m_after;
  ApplyFn m_apply;
  PrepareFn m_prepareAfter;
  bool m_applyOnFirstRedo = false;
  bool m_firstRedo = true;
};

}
