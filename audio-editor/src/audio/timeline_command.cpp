#include "timeline_command.h"

#include <utility>

TimelineCommand::TimelineCommand(TimelineState before, TimelineState after, ApplyFn apply,
                                 EventFn event, const QString &text)
    : QUndoCommand(text), m_before(std::move(before)), m_after(std::move(after)),
      m_apply(std::move(apply)), m_event(std::move(event)) {}

void TimelineCommand::undo() {
  if (m_apply) {
    m_apply(m_before);
  }
  if (m_event) {
    m_event(TimelineHistoryEventKind::Undone);
  }
}

void TimelineCommand::redo() {
  const TimelineHistoryEventKind kind =
      m_firstRedo ? TimelineHistoryEventKind::Applied : TimelineHistoryEventKind::Redone;
  m_firstRedo = false;
  if (m_apply) {
    m_apply(m_after);
  }
  if (m_event) {
    m_event(kind);
  }
}
