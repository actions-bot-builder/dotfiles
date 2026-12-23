#include "playlist_merge_dialog.h"

#include <common-qt/theme.h>

#include <common-qt/widgets.h>

namespace {
constexpr int kChangeIndexRole = Qt::UserRole;
constexpr int kTrackIndexRole = Qt::UserRole + 1;
constexpr int kAddedRole = Qt::UserRole + 2;

QString trackLabel(const TrackItem &track) {
  if (!track.artist.isEmpty()) {
    return track.artist + QStringLiteral(" — ") + track.displayTitle();
  }
  return track.displayTitle();
}
} // namespace

PlaylistMergeDialog::PlaylistMergeDialog(const QList<PlaylistSyncChange> &changes, QWidget *parent)
    : QDialog(parent), m_changes(changes) {
  setWindowTitle(QStringLiteral("Sync Playlists"));
  resize(760, 560);

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(14, 14, 14, 14);
  root->setSpacing(10);

  auto *description = new QLabel(
      QStringLiteral("The device-synced M3U8 files and the internal XSPF playlists have "
                     "diverged, and the direction of the change is not clear, so nothing "
                     "has been written yet.\n\n"
                     "Select the changes to import into the internal XSPF playlists and "
                     "write the result back to the shared copies. Unselected changes are "
                     "kept local and overwritten on the device. Closing this dialog writes "
                     "nothing and asks again after the next edit on either side."),
      this);
  description->setWordWrap(true);
  root->addWidget(description);

  m_tree = new QTreeWidget(this);
  m_tree->setColumnCount(1);
  m_tree->setHeaderLabels({QStringLiteral("Change")});
  m_tree->header()->setStretchLastSection(true);
  m_tree->setRootIsDecorated(true);
  m_tree->setUniformRowHeights(true);
  root->addWidget(m_tree, 1);

  for (int changeIndex = 0; changeIndex < m_changes.size(); ++changeIndex) {
    const PlaylistSyncChange &change = m_changes[changeIndex];
    auto *playlistItem = new QTreeWidgetItem(m_tree);
    playlistItem->setText(0, change.playlistName);
    QFont font = playlistItem->font(0);
    font.setBold(true);
    playlistItem->setFont(0, font);
    playlistItem->setFlags(playlistItem->flags() & ~Qt::ItemIsUserCheckable);
    playlistItem->setExpanded(true);

    for (int trackIndex = 0; trackIndex < change.removed.size(); ++trackIndex) {
      auto *item = new QTreeWidgetItem(playlistItem);
      item->setText(0, QStringLiteral("[REMOVED] ") + trackLabel(change.removed[trackIndex]));
      item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
      item->setCheckState(0, Qt::Checked);
      item->setData(0, kChangeIndexRole, changeIndex);
      item->setData(0, kTrackIndexRole, trackIndex);
      item->setData(0, kAddedRole, false);
    }
    for (int trackIndex = 0; trackIndex < change.added.size(); ++trackIndex) {
      auto *item = new QTreeWidgetItem(playlistItem);
      item->setText(0, QStringLiteral("[NEW] ") + trackLabel(change.added[trackIndex]));
      item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
      item->setCheckState(0, Qt::Checked);
      item->setData(0, kChangeIndexRole, changeIndex);
      item->setData(0, kTrackIndexRole, trackIndex);
      item->setData(0, kAddedRole, true);
    }
  }

  auto *selectionRow = new QHBoxLayout();
  auto *selectAllButton = new QPushButton(QStringLiteral("Select All"), this);
  auto *selectNoneButton = new QPushButton(QStringLiteral("Select None"), this);
  connect(selectAllButton, &QPushButton::clicked, this, [this]() { setAllChecked(true); });
  connect(selectNoneButton, &QPushButton::clicked, this, [this]() { setAllChecked(false); });
  selectionRow->addWidget(selectAllButton);
  selectionRow->addWidget(selectNoneButton);
  selectionRow->addStretch(1);
  root->addLayout(selectionRow);

  auto *buttons = new QDialogButtonBox(this);
  auto *keepLocalButton = buttons->addButton(QStringLiteral("Keep Local (Overwrite Device)"),
                                             QDialogButtonBox::RejectRole);
  auto *applyButton =
      buttons->addButton(QStringLiteral("Apply Selected"), QDialogButtonBox::AcceptRole);
  CommonUi::setStyleVariant(applyButton, CommonUi::StyleVariant::Success);
  CommonUi::setStyleVariant(keepLocalButton, CommonUi::StyleVariant::Danger);
  // QDialogButtonBox emits clicked() before the role-driven accepted/rejected
  // signals, so the answer is recorded before the dialog closes. Escape and the
  // window close only emit rejected(), which leaves the default Cancel.
  connect(buttons, &QDialogButtonBox::clicked, this,
          [this, applyButton, keepLocalButton](QAbstractButton *button) {
            if (button == applyButton) {
              m_outcome = Outcome::Apply;
            } else if (button == keepLocalButton) {
              m_outcome = Outcome::KeepLocal;
            }
          });
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  root->addWidget(buttons);
}

void PlaylistMergeDialog::setAllChecked(bool checked) {
  for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
    QTreeWidgetItem *playlistItem = m_tree->topLevelItem(i);
    for (int child = 0; child < playlistItem->childCount(); ++child) {
      playlistItem->child(child)->setCheckState(0, checked ? Qt::Checked : Qt::Unchecked);
    }
  }
}

QList<PlaylistSyncChange> PlaylistMergeDialog::selectedChanges() const {
  QList<PlaylistSyncChange> result(m_changes.size());
  QList<bool> touched(m_changes.size(), false);
  for (int i = 0; i < m_changes.size(); ++i) {
    result[i].playlistName = m_changes[i].playlistName;
  }

  for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
    QTreeWidgetItem *playlistItem = m_tree->topLevelItem(i);
    for (int child = 0; child < playlistItem->childCount(); ++child) {
      QTreeWidgetItem *item = playlistItem->child(child);
      if (item->checkState(0) != Qt::Checked) {
        continue;
      }
      const int changeIndex = item->data(0, kChangeIndexRole).toInt();
      const int trackIndex = item->data(0, kTrackIndexRole).toInt();
      const bool added = item->data(0, kAddedRole).toBool();
      if (changeIndex < 0 || changeIndex >= m_changes.size()) {
        continue;
      }
      touched[changeIndex] = true;
      if (added) {
        result[changeIndex].added.append(m_changes[changeIndex].added[trackIndex]);
      } else {
        result[changeIndex].removed.append(m_changes[changeIndex].removed[trackIndex]);
      }
    }
  }

  for (int i = result.size() - 1; i >= 0; --i) {
    if (!touched[i] || (result[i].added.isEmpty() && result[i].removed.isEmpty())) {
      result.removeAt(i);
    }
  }
  return result;
}
