#pragma once

#include "track_item.h"

#include <QList>
#include <QStringList>

/// Reads supported audio files under the configured roots once, even when
/// Music Folders and Hidden Folders overlap.
QList<TrackItem> scanAudioFolders(const QStringList &folders,
                                  const QStringList &ignoredFolders = {});
