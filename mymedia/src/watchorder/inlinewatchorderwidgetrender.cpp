#include "watchorder/inlinewatchorderwidget.h"
#include "streaming/core/streamassignments.h"
#include "streaming/core/streamassignmentservice.h"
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

QString InlineWatchOrderWidget::cachedRecordKey() const {
  if (!m_record.watchlistId.isEmpty()) {
    return m_record.watchlistId;
  }
  if (!m_controller || m_itemId.isEmpty()) {
    return {};
  }
  if (!m_controller->cachedWatchOrder(m_itemId).isEmpty()) {
    return m_itemId;
  }
  const QString mainId = m_controller->mainWatchlistIdFor(m_itemId);
  return mainId.isEmpty() ? m_itemId : mainId;
}

void InlineWatchOrderWidget::reload() {
  if (!m_loaded) {
    m_loaded = true;
    m_record = m_controller && !m_itemId.isEmpty()
                   ? m_controller->cachedWatchOrder(cachedRecordKey())
                   : WatchOrderRecord();
  }
  renderIfNeeded();
}

QString InlineWatchOrderWidget::renderKey() const {
  const QStringList parts{
      m_itemId,
      m_title,
      QString::number(m_isAnime ? 1 : 0),
      QString::number(m_isManga ? 1 : 0),
      QString::number(m_isMovie ? 1 : 0),
      QString::number(m_trackAnime ? 1 : 0),
      QString::number(m_trackManga ? 1 : 0),
      QString::number(m_showsRatings ? 1 : 0),
      QString::number(m_airingVersion),
      linkedShowsFingerprint(),
      showsStructureFingerprint(),
      // A new or removed assignment changes the row's Play action.
      QString::number(m_streamAssignments ? m_streamAssignments->revision() : 0),
  };
  return parts.join(QChar(0x1f));
}

QString InlineWatchOrderWidget::showsStructureFingerprint() const {
  if (!m_model) {
    return {};
  }
  const QList<MediaItem> &shows = m_model->allShowsRef();
  // FNV-1a over the titles: the list is small (a few hundred entries), and a
  // rebuild is far more expensive than hashing them on every details refresh.
  quint64 hash = 1469598103934665603ULL;
  for (const MediaItem &item : shows) {
    hash = (hash ^ static_cast<quint64>(qHash(item.id.toLower()))) * 1099511628211ULL;
    hash = (hash ^ static_cast<quint64>(qHash(item.title))) * 1099511628211ULL;
  }
  return QString::number(shows.size()) + QLatin1Char(':') + QString::number(hash);
}

QString InlineWatchOrderWidget::linkedShowsFingerprint() const {
  if (!m_model || m_rowLinkedIds.isEmpty()) {
    return {};
  }
  const QList<MediaItem> &shows = m_model->allShowsRef();
  QHash<QString, const MediaItem *> byId;
  byId.reserve(shows.size());
  for (const MediaItem &item : shows) {
    byId.insert(item.id.toLower(), &item);
  }
  QStringList parts;
  parts.reserve(m_rowLinkedIds.size());
  for (const QString &linkedId : m_rowLinkedIds) {
    if (linkedId.isEmpty()) {
      parts.append(QStringLiteral("-"));
      continue;
    }
    const MediaItem *item = byId.value(linkedId.toLower(), nullptr);
    if (!item) {
      parts.append(QStringLiteral("gone"));
      continue;
    }
    parts.append(linkedId.toLower() + QLatin1Char(':') +
                 QString::number(item->progress.value_or(0)) + QLatin1Char(':') +
                 QString::number(item->completedAt.toMSecsSinceEpoch()) + QLatin1Char(':') +
                 QString::number(item->totalUnits.value_or(0)) + QLatin1Char(':') +
                 QString::number(item->hasPlaybackHistory() ? 1 : 0) + QLatin1Char(':') +
                 QString::number(item->isIgnored ? 1 : 0) + QLatin1Char(':') + item->title);
  }
  return parts.join(QLatin1Char('|'));
}

void InlineWatchOrderWidget::renderIfNeeded() {
  const QString key = renderKey();
  if (key == m_renderKey) {
    return;
  }
  if (CommonUi::perfLoggingEnabled("MYMEDIA_PERF")) {
    // Opt-in diagnostic: which inputs changed is what tells a duplicate refresh
    // from a real update when this table is investigated again.
    qInfo().noquote() << "inlineOrder rebuilt:"
                      << QString(key).replace(QChar(0x1f), QLatin1Char('|'))
                      << "previous:" << QString(m_renderKey).replace(QChar(0x1f), QLatin1Char('|'));
  }
  render();
}

void InlineWatchOrderWidget::render() {
  // The key is taken at every exit, once the rows (and so their linked titles)
  // are known.
  m_rowEntryIds.clear();
  m_rowLinkedIds.clear();
  m_rendering = true;
  const bool hasWatchOrder = (m_isAnime || m_isManga) && !m_itemId.isEmpty();

  {
    const QSignalBlocker blocker(m_trackSideCheck);
    m_trackSideCheck->setVisible(hasWatchOrder);
    m_trackSideCheck->setText(trackCheckLabel());
    m_trackSideCheck->setChecked(m_isManga ? m_trackAnime : m_trackManga);
    m_trackSideCheck->setToolTip(
        m_isManga ? QStringLiteral("Flag new anime entries of this manga's watch order as NEW")
                  : QStringLiteral("Flag new manga/light novel entries of this watch "
                                   "order as NEW once the anime is finished"));
  }

  m_ratingsToggle->setVisible(hasWatchOrder);

  m_table->clearContents();
  m_table->setRowCount(0);
  if (!hasWatchOrder) {
    m_table->hide();
    m_emptyState->hide();
    m_renderKey = renderKey();
    m_rendering = false;
    return;
  }

  // The owner shows its SeriesGraph panel in the table's place; the table and
  // its empty caption stay hidden until the toggle flips back.
  if (m_showsRatings) {
    m_table->hide();
    m_emptyState->hide();
    m_renderKey = renderKey();
    m_rendering = false;
    return;
  }

  CommonUi::PerfTimer perfRender("InlineWatchOrderWidget::render", "MYMEDIA_PERF");
  QList<WatchOrderStoredEntry> entries = m_record.entries;
  std::stable_sort(entries.begin(), entries.end(), [](const auto &left, const auto &right) {
    return left.displayOrder < right.displayOrder;
  });
  perfRender.detail("entries", entries.size());
  perfRender.detail("item", m_itemId);
  m_assignedTargets.clear();
  if (m_streamAssignments) {
    for (const StreamAssignment &assignment : m_streamAssignments->forItem(m_itemId)) {
      m_assignedTargets.insert(assignment.targetKey);
    }
  }
  static const QList<MediaItem> kNoShows;
  const QList<MediaItem> &watchlist = m_model ? m_model->allShowsRef() : kNoShows;
  ensureAiringSchedules(entries);

  m_table->setRowCount(entries.size());

  m_rowEntryIds.reserve(entries.size());
  m_rowLinkedIds.resize(entries.size());
  for (int row = 0; row < entries.size(); ++row) {
    populateRow(row, entries.at(row), watchlist);
    m_rowEntryIds.append(entries.at(row).node.id);
  }

  // The two sides share one table; a rule under the last row of the title's own
  // side marks where the other side begins (the manga of an anime, the anime of
  // a manga).
  int primarySideEndRow = -1;
  for (int row = 0; row < entries.size(); ++row) {
    if (isReadingEntry(entries.at(row)) == m_isManga) {
      primarySideEndRow = row;
    }
  }
  m_table->setRowDividerAfterRow(primarySideEndRow);

  const bool hasEntries = !entries.isEmpty();
  m_table->setVisible(hasEntries);
  m_emptyState->setVisible(!hasEntries);
  m_emptyState->setTitle(m_record.isEmpty() ? QStringLiteral("No watch order saved yet.")
                                            : QStringLiteral("No watch order entries yet."));
  m_renderKey = renderKey();
  m_rendering = false;
}

void InlineWatchOrderWidget::populateRow(int row, const WatchOrderStoredEntry &entry,
                                         const QList<MediaItem> &watchlist) {
  const AniListAnimeNode &node = entry.node;
  const bool reading = isReadingEntry(entry);

  WatchOrderTable::populateSharedCells(
      m_table, row, entry, m_record,
      {kTitleColumn, kFormatColumn, kEpisodesColumn, kReleasedColumn});

  const auto linkedIt = std::find_if(watchlist.cbegin(), watchlist.cend(),
                                     [&entry](const MediaItem &item) {
    return item.id.compare(entry.linkedWatchlistId, Qt::CaseInsensitive) == 0 &&
           !entry.linkedWatchlistId.isEmpty();
  });
  const MediaItem *linked = linkedIt == watchlist.cend() ? nullptr : &*linkedIt;
  if (row >= 0 && row < m_rowLinkedIds.size()) {
    m_rowLinkedIds[row] = linked ? linked->id : QString();
  }
  // A season row at or below the item's watched progress is already counted by
  // "Mark as watched": changing it from here could lower the last watched
  // season by accident. Fix a wrong tag instead, or use the button itself.
  const int rowSeason = entry.season;
  const quint32 watchedThrough = linked ? linked->progress.value_or(0) : 0;
  // The daemon compares progress against the row's own unit, so a split cour's
  // "Part 2" stays actionable while its season number matches the first batch.
  const bool watchedThroughRow = !reading && linked && rowSeason > 0 &&
                                 entry.seasonStarted &&
                                 entry.statusState == QStringLiteral("watched");
  const bool isNewBadge = entry.isNew;
  const QString statusState = entry.statusState;
  const QString statusText = entry.statusText.isEmpty() ? QStringLiteral("Not started")
                                                         : entry.statusText;
  const QString airingSuffix = isNewBadge ? QString() : nextEpisodeSuffix(node);
  const bool airing = !entry.ignored && !isNewBadge && !entry.seen && entry.seasonStarted &&
                      !airingSuffix.isEmpty() && statusState != QStringLiteral("watched");
  auto *statusItem = new QTableWidgetItem(isNewBadge ? newBadgeText(node)
                                          : airing   ? QStringLiteral("Airing")
                                                     : statusText);
  if (isNewBadge) {
    QFont font = statusItem->font();
    font.setBold(true);
    statusItem->setFont(font);
    statusItem->setForeground(themeColor(ColorRole::SuccessText));
  } else if (airing) {
    QFont font = statusItem->font();
    font.setBold(true);
    statusItem->setFont(font);
    statusItem->setForeground(themeColor(ColorRole::WarningText));
  } else {
    CommonUi::ColorRole statusColor = CommonUi::ColorRole::DimText;
    if (statusState == QStringLiteral("watched")) {
      statusColor = CommonUi::ColorRole::SuccessText;
    } else if (statusState == QStringLiteral("in_progress")) {
      statusColor = CommonUi::ColorRole::WarningText;
    }
    statusItem->setForeground(themeColor(statusColor));
    if (statusState == QStringLiteral("in_progress")) {
      QFont font = statusItem->font();
      font.setBold(true);
      statusItem->setFont(font);
    }
  }
  // Same dropdown cell as the Type column; the editor lists the actions the
  // row can still take. A NEW badge and an unlinked reading row carry none and
  // stay read-only.
  if (!isNewBadge && (!reading || !linked)) {
    statusItem->setData(WatchOrderTable::kStatusActionsRole,
                        WatchOrderTable::statusActions(entry.ignored, !watchedThroughRow));
    statusItem->setFlags(statusItem->flags() | Qt::ItemIsEditable);
    statusItem->setToolTip(
        watchedThroughRow
            ? tr("Season %1 is already watched (progress is S%2). Change its season tag, or use "
                 "Mark unfinished to lower it.")
                  .arg(rowSeason)
                  .arg(watchedThrough)
            : tr("Click to mark this row watched, unwatched, or ignored"));
  }
  m_table->setItem(row, kStatusColumn, statusItem);

  if (!reading && node.isReleasing()) {
    const QString episodes = episodeCellText(node);
    if (!episodes.isEmpty()) {
      auto *episodesItem = m_table->item(row, kEpisodesColumn);
      if (!episodesItem) {
        episodesItem = new QTableWidgetItem();
        m_table->setItem(row, kEpisodesColumn, episodesItem);
      }
      episodesItem->setText(episodes);
      episodesItem->setToolTip(
          airingSuffix.isEmpty()
              ? node.displayTitle()
              : QStringLiteral("%1 · next episode %2").arg(node.displayTitle(), airingSuffix));
    }
  }

  QList<CommonUi::TableCellAction> actions;
  const QString targetKey = assignmentTargetKey(entry, m_record, m_isMovie);
  if (!targetKey.isEmpty() && m_assignedTargets.contains(targetKey)) {
    CommonUi::TableCellAction play;
    play.icon = CommonUi::Icons::play();
    play.objectName = QStringLiteral("watchOrderInlinePlay_%1").arg(node.id);
    play.tooltip = QStringLiteral("Play the torrent assigned to \"%1\"").arg(node.displayTitle());
    play.handler = [this, targetKey]() { emit playStreamAssignmentRequested(targetKey); };
    actions.append(play);
  }

  CommonUi::TableCellAction action;
  action.text = linked ? QStringLiteral("View") : QStringLiteral("Add");
  action.objectName = linked ? QStringLiteral("watchOrderInlineView_%1").arg(node.id)
                             : QStringLiteral("watchOrderInlineAdd_%1").arg(node.id);
  action.tooltip = linked ? QStringLiteral("Show \"%1\" in the watchlist").arg(linked->title)
                          : QStringLiteral("Add \"%1\" to the watchlist").arg(node.displayTitle());
  if (linked) {
    const QString watchlistId = linked->id;
    action.handler = [this, watchlistId]() { emit viewRequested(watchlistId); };
  } else {
    action.handler = [this, node]() { emit addShowRequested(node.displayTitle(), node.format); };
  }
  actions.append(action);
  CommonUi::setTableActionCell(m_table, row, kActionsColumn, actions,
                               QStringLiteral("watchOrderInlineActionsCell"));
}

void InlineWatchOrderWidget::refreshAiringRow(quint64 nodeId) {
  if (m_rendering) {
    // An answer that lands while the table is being built is already in
    // m_airing; drop the key so the next renderIfNeeded() picks it up.
    m_renderKey.clear();
    return;
  }
  const WatchOrderStoredEntry *entry = m_record.entryFor(nodeId);
  if (!entry || !m_table->isVisible()) {
    m_renderKey.clear();
    return;
  }
  static const QList<MediaItem> kNoShows;
  const QList<MediaItem> &watchlist = m_model ? m_model->allShowsRef() : kNoShows;
  const int rows = qMin(m_rowEntryIds.size(), m_table->rowCount());
  for (int row = 0; row < rows; ++row) {
    if (m_rowEntryIds.at(row) != nodeId) {
      continue;
    }
    m_rendering = true;
    populateRow(row, *entry, watchlist);
    m_rendering = false;
    break;
  }
  m_renderKey = renderKey();
}

QString InlineWatchOrderWidget::episodeCellText(const AniListAnimeNode &node) const {
  const auto it = m_airing.constFind(node.id);
  if (it == m_airing.constEnd()) {
    return QString();
  }
  const AniListAiringSchedule &schedule = it.value();
  // AniList numbers the episodes of the season it airs, so the episode before
  // the next one is the newest that has aired.
  const int aired = schedule.next.has_value() ? schedule.next->episode - 1 : schedule.episodes;
  const int announced = schedule.episodes > 0 ? schedule.episodes : schedule.announcedEpisode();
  if (aired <= 0) {
    return QString();
  }
  return announced > aired ? QStringLiteral("%1 / %2").arg(aired).arg(announced)
                           : QString::number(aired);
}

QString InlineWatchOrderWidget::nextEpisodeSuffix(const AniListAnimeNode &node) const {
  const auto it = m_airing.constFind(node.id);
  if (it == m_airing.constEnd() || !it.value().next.has_value()) {
    return QString();
  }
  const AniListAiringEpisode &next = *it.value().next;
  const QDate airDate = next.airDate().toLocalTime().date();
  if (!airDate.isValid()) {
    return QStringLiteral("ep %1").arg(next.episode);
  }
  return QStringLiteral("ep %1 on %2")
      .arg(next.episode)
      .arg(airDate.toString(QStringLiteral("d MMM")));
}

QString InlineWatchOrderWidget::trackCheckLabel() const {
  return m_isManga ? QStringLiteral("Track animes") : QStringLiteral("Track mangas");
}
