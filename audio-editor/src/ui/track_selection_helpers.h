#pragma once

#include <QList>
#include <QString>
#include <QtGlobal>

// Track list and time-formatting helpers for the editor UI.

class QListWidget;
class TimelineDocument;

namespace TrackSelectionUi {

void populateTrackList(QListWidget *list, const TimelineDocument *timeline,
                       const QList<quint64> &selectedTrackIds);
QList<quint64> selectedTrackIds(const QListWidget *list);
QString formatTimeWithMilliseconds(qint64 frames, int sampleRate);

} // namespace TrackSelectionUi
