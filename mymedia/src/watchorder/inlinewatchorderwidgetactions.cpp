#include "watchorder/inlinewatchorderwidget.h"
#include "streaming/core/streamassignments.h"
#include "watchorder/watchordertable.h"

#include "core/models.h"
#include <common-qt/perf_timer.h>
#include <common-qt/widgets.h>
#include "app/styles.h"
#include "api/watchlistclient.h"
#include "watchlist/model/watchlistmodel.h"

#include <common-qt/browser_launcher.h>
#include <common-qt/prelude.h>
#include <common-qt/ui.h>

#include <QCursor>
#include <QTableWidgetItem>



#include "watchorder/inlinewatchorderwidgetinternal.h"

using namespace inlinewatchorder_detail;

void InlineWatchOrderWidget::persistEntryMutation(quint64 id, const QString &field,
                                                  const QString &value, bool clear) {
  if (!m_controller || m_record.watchlistId.isEmpty()) {
    return;
  }
  const QPointer<InlineWatchOrderWidget> self(this);
  const QString key = m_record.watchlistId;
  m_controller->patchWatchOrder(
      m_record.watchlistId, id, field, value, clear,
      [self, key](bool success, const WatchOrderRecord &record) {
        if (!self || !success || record.isEmpty() ||
            record.watchlistId.compare(key, Qt::CaseInsensitive) != 0) {
          return;
        }
        self->m_record = record;
        self->render();
      });
}

void InlineWatchOrderWidget::setEntryWatched(quint64 id, bool watched) {
  if (!m_controller || m_record.watchlistId.isEmpty() || !m_record.entryFor(id)) {
    return;
  }
  const QPointer<InlineWatchOrderWidget> self(this);
  const QString key = m_record.watchlistId;
  m_controller->setWatchOrderEntryWatched(
      m_record.watchlistId, id, watched,
      [self, key](bool success, const WatchOrderRecord &record) {
        if (!self || !success || record.isEmpty() ||
            record.watchlistId.compare(key, Qt::CaseInsensitive) != 0) {
          return;
        }
        self->m_record = record;
        self->render();
      });
}

void InlineWatchOrderWidget::setEntryIgnored(quint64 id, bool ignored) {
  persistEntryMutation(id, QStringLiteral("ignored"), QStringLiteral("true"), !ignored);
}

void InlineWatchOrderWidget::ensureAiringSchedules(const QList<WatchOrderStoredEntry> &entries) {
  if (!m_controller) {
    return;
  }
  for (const WatchOrderStoredEntry &entry : entries) {
    const AniListAnimeNode &node = entry.node;
    if (node.isReadingFormat() || !node.isReleasing() || node.id == 0) {
      continue;
    }
    // One lookup per season for the life of the panel: a failed one is not
    // retried on every re-render, which would hammer a sleeping daemon.
    if (m_airing.contains(node.id) || m_airingRequested.contains(node.id)) {
      continue;
    }
    m_airingRequested.insert(node.id);
    const QPointer<InlineWatchOrderWidget> self(this);
    m_controller->fetchAnimeAiring(
        QString(), node.id, [self, id = node.id](bool ok, const AniListAiringSchedule &schedule) {
          if (!self || !ok) {
            return;
          }
          self->m_airing.insert(id, schedule);
          ++self->m_airingVersion;
          self->refreshAiringRow(id);
        });
  }
}

void InlineWatchOrderWidget::showTableContextMenu(const QPoint &pos) {
  const int row = m_table->rowAt(pos.y());
  if (row < 0 || row >= m_table->rowCount()) {
    return;
  }
  const auto *titleItem = m_table->item(row, kTitleColumn);
  if (!titleItem) {
    return;
  }
  const quint64 id = titleItem->data(WatchOrderTable::kEntryIdRole).toULongLong();
  QMenu *menu = createTableContextMenu(id);
  if (!menu) {
    return;
  }
  menu->exec(m_table->viewport()->mapToGlobal(pos));
  menu->deleteLater();
}

QMenu *InlineWatchOrderWidget::createTableContextMenu(quint64 id) {
  WatchOrderStoredEntry *entry = m_record.entryFor(id);
  if (!entry) {
    return nullptr;
  }

  static const QList<MediaItem> kNoShows;
  const QList<MediaItem> &watchlist = m_model ? m_model->allShowsRef() : kNoShows;
  const auto linkedIt = std::find_if(watchlist.cbegin(), watchlist.cend(),
                                     [entry](const MediaItem &item) {
    return !entry->linkedWatchlistId.isEmpty() &&
           item.id.compare(entry->linkedWatchlistId, Qt::CaseInsensitive) == 0;
  });
  const MediaItem *linked = linkedIt == watchlist.cend() ? nullptr : &*linkedIt;
  const bool hasOverride = entry->hasLinkOverride;
  // A season pin only means something for a main-storyline series row; a movie,
  // a side story and the manga side are not seasons of the title.
  const bool isSeriesRow =
      entry->section == WatchOrderSection::Main && entry->node.isSeriesFormat();
  const bool hasSeasonOverride = entry->hasSeasonOverride;

  CommonUi::ContextMenu::ContextMenuBuilder menu(this);
  menu.addAction(QStringLiteral("Link to watchlist item…"), [this, id]() { promptLinkEntry(id); });
  menu.addAction(
      QStringLiteral("Unlink from watchlist item"), [this, id]() { unlinkEntry(id); },
      QKeySequence(), linked != nullptr || !entry->linkedWatchlistId.isEmpty());
  menu.addAction(
      QStringLiteral("Reset link to automatic"), [this, id]() { resetEntryLink(id); },
      QKeySequence(), hasOverride);
  menu.addSeparator();
  menu.addAction(
      QStringLiteral("Set as season…"), [this, id]() { promptSeasonEntry(id); }, QKeySequence(),
      isSeriesRow);
  menu.addAction(
      QStringLiteral("Reset season to automatic"), [this, id]() { resetEntrySeason(id); },
      QKeySequence(), hasSeasonOverride);
  return menu.takeMenu();
}

void InlineWatchOrderWidget::promptSeasonEntry(quint64 id) {
  WatchOrderStoredEntry *entry = m_record.entryFor(id);
  if (!entry) {
    return;
  }
  const bool pinnedNotSeason = entry->hasSeasonOverride && entry->season == 0;
  const int current = entry->season;

  QDialog dialog(this);
  dialog.setWindowTitle(tr("Set as season"));
  auto *layout = new QVBoxLayout(&dialog);
  layout->addWidget(
      new QLabel(tr("Season number for \"%1\":").arg(entry->node.displayTitle()), &dialog));
  auto *row = new QHBoxLayout();
  auto *spin = new QSpinBox(&dialog);
  spin->setRange(1, 99);
  spin->setValue(current > 0 ? current : 1);
  spin->setEnabled(!pinnedNotSeason);
  auto *notSeason = new QCheckBox(tr("Not a season"), &dialog);
  notSeason->setChecked(pinnedNotSeason);
  notSeason->setToolTip(tr("Keep this row out of the title's season numbering"));
  connect(notSeason, &QCheckBox::toggled, spin,
          [spin](bool checked) { spin->setEnabled(!checked); });
  row->addWidget(spin, 1);
  row->addWidget(notSeason);
  layout->addLayout(row);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }
  const int season = notSeason->isChecked() ? 0 : spin->value();
  persistEntryMutation(id, QStringLiteral("season"), QString::number(season));
}

void InlineWatchOrderWidget::resetEntrySeason(quint64 id) {
  persistEntryMutation(id, QStringLiteral("season"), QString(), true);
}

void InlineWatchOrderWidget::promptLinkEntry(quint64 id) {
  WatchOrderStoredEntry *entry = m_record.entryFor(id);
  if (!entry) {
    return;
  }
  const QList<MediaItem> watchlist = m_model ? m_model->allShows() : QList<MediaItem>();
  LinkWatchlistItemDialog dialog(
      QStringLiteral("Link \"%1\" to Watchlist Item").arg(entry->node.displayTitle()), watchlist,
      [](QListWidgetItem *item, const MediaItem &entity) {
        item->setText(
            QStringLiteral("%1  •  %2  •  %3").arg(entity.title, entity.type.toUpper(), entity.id));
      },
      [](const MediaItem &entity, const QString &query) {
        const QString haystack =
            (entity.title + " " + entity.id + " " + entity.creator + " " + entity.notes)
                .toCaseFolded();
        const QStringList tokens = query.trimmed().toCaseFolded().split(' ', Qt::SkipEmptyParts);
        return std::all_of(tokens.cbegin(), tokens.cend(),
                           [&haystack](const QString &t) { return haystack.contains(t); });
      },
      [](const MediaItem &entity) { return entity.id; }, this);
  if (dialog.exec() == QDialog::Accepted && !dialog.selectedKey().isEmpty()) {
    persistEntryMutation(id, QStringLiteral("linked_watchlist_id"), dialog.selectedKey());
  }
}

void InlineWatchOrderWidget::unlinkEntry(quint64 id) {
  persistEntryMutation(id, QStringLiteral("linked_watchlist_id"), QString());
}

void InlineWatchOrderWidget::resetEntryLink(quint64 id) {
  persistEntryMutation(id, QStringLiteral("linked_watchlist_id"), QString(), true);
}
