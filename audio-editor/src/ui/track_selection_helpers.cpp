#include "track_selection_helpers.h"

#include "../audio/clip_timeline.h"

#include <common-qt/text_utils.h>

#include <QListWidget>

#include <algorithm>

namespace TrackSelectionUi {

void populateTrackList(QListWidget *list, const TimelineDocument *timeline,
                       const QList<quint64> &selectedTrackIds) {
  if (!list || !timeline) {
    return;
  }
  const QList<AudioTrack> &tracks = timeline->tracks();
  for (const AudioTrack &track : tracks) {
    const qsizetype clipCount = timeline->clipsOnTrack(track.id).size();
    auto *item = new QListWidgetItem(
        QStringLiteral("%1 (%2 clip(s))").arg(track.name).arg(clipCount), list);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    const bool checked = selectedTrackIds.contains(track.id);
    item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
    item->setData(Qt::UserRole, QVariant::fromValue(track.id));
  }
  const int rowH = list->sizeHintForRow(0) > 0 ? list->sizeHintForRow(0) : 22;
  list->setFixedHeight(
      std::clamp(static_cast<int>(tracks.size()) * rowH + 8, 56, 132));
}

QList<quint64> selectedTrackIds(const QListWidget *list) {
  QList<quint64> selected;
  if (!list) {
    return selected;
  }
  for (int i = 0; i < list->count(); ++i) {
    const QListWidgetItem *item = list->item(i);
    if (item && item->checkState() == Qt::Checked) {
      selected.append(item->data(Qt::UserRole).toULongLong());
    }
  }
  return selected;
}

QString formatTimeWithMilliseconds(qint64 frames, int sampleRate) {
  const double sec = static_cast<double>(frames) / std::max(1, sampleRate);
  const qint64 whole = static_cast<qint64>(sec);
  const int ms = qRound((sec - static_cast<double>(whole)) * 1000.0) % 1000;
  return QStringLiteral("%1.%2")
      .arg(CommonUi::Text::formatClockSeconds(whole))
      .arg(ms, 3, 10, QLatin1Char('0'));
}

} // namespace TrackSelectionUi
