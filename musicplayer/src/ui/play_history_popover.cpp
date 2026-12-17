#include "play_history_popover.h"
#include <common-qt/widgets.h>

#include <common-qt/theme.h>


namespace {

constexpr int kPopoverWidth = 300;
constexpr int kVisibleRows = 10;
constexpr int kFallbackRowHeight = 22;
constexpr int kListPadding = 4;
constexpr int kCardPadding = 6;

QString entryLabel(const TrackItem &track) {
  if (track.artist.trimmed().isEmpty()) {
    return track.displayTitle();
  }
  return track.artist + QStringLiteral(" - ") + track.displayTitle();
}

} // namespace

PlayHistoryPopover::PlayHistoryPopover(const QList<PlayHistoryEntry> &entries, QWidget *parent)
    : CommonUi::PopoverCard(parent) {
  setAttribute(Qt::WA_DeleteOnClose);
  setFixedWidth(kPopoverWidth);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(kCardPadding, kCardPadding, kCardPadding, kCardPadding);
  layout->setSpacing(0);

  m_list = new QListWidget(this);
  m_list->setFrameShape(QFrame::NoFrame);
  m_list->setUniformItemSizes(true);
  m_list->setSelectionMode(QAbstractItemView::SingleSelection);
  m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_list->setFocusPolicy(Qt::NoFocus);
  CommonUi::makeFlat(m_list);
  CommonUi::setTextStyle(m_list, {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xs});

  for (int i = 0; i < entries.size(); ++i) {
    const TrackItem &track = entries.at(i).track;
    auto *item = new QListWidgetItem(entryLabel(track), m_list);
    item->setData(Qt::UserRole, i);
  }

  if (entries.isEmpty()) {
    auto *empty = new QListWidgetItem(tr("Nothing played yet"), m_list);
    empty->setFlags(Qt::NoItemFlags);
  }

  const int rowHeight = m_list->sizeHintForRow(0) > 0 ? m_list->sizeHintForRow(0)
                                                      : kFallbackRowHeight;
  const int rows = qBound(1, entries.size(), kVisibleRows);
  m_list->setFixedHeight(rows * rowHeight + kListPadding);
  layout->addWidget(m_list);
  setFixedHeight(m_list->height() + 2 * kCardPadding);

  connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
    if (!(item->flags() & Qt::ItemIsEnabled)) {
      return;
    }
    const int index = item->data(Qt::UserRole).toInt();
    if (index < 0) {
      return;
    }
    // Close first so the popup grab does not swallow the focus change.
    close();
    emit entryActivated(index);
  });
}
