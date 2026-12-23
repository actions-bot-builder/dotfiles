#pragma once

#include "timeline_state.h"

#include <QString>
#include <QUndoCommand>

#include <functional>

/// History event kinds the session recorder reacts to. `Reset` is emitted when
/// the document is replaced as a whole (project load, clear) rather than by an
/// undoable command.
enum class TimelineHistoryEventKind {
  Applied,
  Undone,
  Redone,
  Reset,
};

/// One undoable timeline operation.
///
/// Every operation (`TimelineDocument::pushSnapshot`) becomes one of these, so
/// the undo stack doubles as the recordable command history: undo/redo simply
/// walk it and are never stored as commands of their own. A command holds the
/// complete document before and after the operation instead of per-operation
/// inverse data: splitting, ripple cuts and stretch re-layout already shift
/// neighbour clips, so only a state snapshot reverts them exactly.
class TimelineCommand : public QUndoCommand {
public:
  using ApplyFn = std::function<void(const TimelineState &)>;
  using EventFn = std::function<void(TimelineHistoryEventKind)>;

  TimelineCommand(TimelineState before, TimelineState after, ApplyFn apply, EventFn event,
                  const QString &text);
  void undo() override;
  void redo() override;

private:
  TimelineState m_before;
  TimelineState m_after;
  ApplyFn m_apply;
  EventFn m_event;
  bool m_firstRedo = true;
};
