#pragma once

#include "../models/play_history.h"
#include <common-qt/popover_card.h>
#include <QList>

// Popover listing recently played tracks.

class QListWidget;

class PlayHistoryPopover : public CommonUi::PopoverCard {
  Q_OBJECT

public:
  explicit PlayHistoryPopover(const QList<PlayHistoryEntry> &entries, QWidget *parent = nullptr);

signals:
  void entryActivated(int index);

private:
  QListWidget *m_list = nullptr;
};
