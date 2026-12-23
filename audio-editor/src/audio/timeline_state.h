#pragma once

#include "audio_clip.h"

#include <QList>

/// Complete model state of the edited document: one history entry's
/// before/after image and the unit written to a project or session file.
///
/// Rendered Rubber Band buffers are not persisted (they are reproducible from
/// the stretch parameters), but the shared audio sources are kept alive here so
/// undo never frees PCM a clip still references.
struct TimelineState {
  QList<AudioTrack> tracks;
  QList<AudioClip> clips;
};
