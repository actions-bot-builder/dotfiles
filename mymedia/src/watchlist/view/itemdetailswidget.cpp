#include "watchlist/view/itemdetailswidget.h"
#include <common-qt/ui.h>
#include "watchlist/view/itemdetailswidgetinternal.h"
#include "watchlist/controller/itemdetailspresenter.h"
#include <common-qt/date_utils.h>

#include "watchorder/watchordermodels.h"
#include "streaming/core/streamassignmentservice.h"
#include "watchorder/inlinewatchorderwidget.h"
#include "media/playback/foldermanager.h"
#include "media/playback/playbackresolver.h"
#include "seriesgraph/seriesgraphpanel.h"
#include <common-qt/perf_timer.h>
#include "app/styles.h"
#include "watchlist/model/watchlistmodel.h"
#include <common-qt/async_video_frame_extractor.h>

#include <common-qt/widgets.h>
#include <qnamespace.h>

#include <utility>

using namespace ItemDetails;

ItemDetailsWidget::ItemDetailsWidget(WatchlistModel *model, QWidget *parent,
                                     WatchlistActionController *actions,
                                     WatchlistClient *client,
                                     CatalogueController *catalogue,
                                     SeriesGraphLoader *seriesGraphLoader,
                                     StreamAssignmentService *streamAssignments)
    : QWidget(parent), m_model(model), m_seriesGraphLoader(seriesGraphLoader),
      m_client(client), m_streamAssignments(streamAssignments) {
  m_presenter = new ItemDetailsPresenter(model, actions, client, catalogue, this);
  m_notesSaver = new CommonUi::AutoSaveBuffer<QString>(
      kSaveDebounceMs,
      [this](const QString &imdbId, const QString &notes) { commitNotes(imdbId, notes); }, this);
  m_titleSaver = new CommonUi::AutoSaveBuffer<QString>(
      kSaveDebounceMs,
      [this](const QString &imdbId, const QString &title) { commitTitle(imdbId, title); }, this);

  setupUi();
  if (m_presenter->hasClient()) {
    // The opening row is picked from the cache before the daemon's lists land;
    // wait for that snapshot rather than fetching the same record again. The
    // AniList badge's link is built from the same record, so a late arrival
    // also refreshes the ratings instead of leaving the catalogue fallback.
    const auto refreshWatchOrderState = [this] {
      m_presenter->requestMissingWatchOrder(m_activeImdbId);
      const MediaItem *item =
          m_model && !m_activeImdbId.isEmpty() ? m_model->showById(m_activeImdbId) : nullptr;
      if (item) {
        const bool deleted = m_presenter->isItemDeleted(*item);
        updateAiringSuffix(item, deleted);
        updateRatings(*item, deleted);
      }
    };
    connect(m_presenter, &ItemDetailsPresenter::watchOrdersUpdated, this,
            refreshWatchOrderState);
    connect(m_presenter, &ItemDetailsPresenter::watchOrderUpdated, this,
            [refreshWatchOrderState](const QString &, const WatchOrderRecord &) {
              refreshWatchOrderState();
            });
    // Airing waits for a pending list fetch; retry once the items snapshot lands.
    connect(m_presenter, &ItemDetailsPresenter::showsFetchCompleted, this,
            [refreshWatchOrderState](const QString &, bool) { refreshWatchOrderState(); });
    connect(m_presenter, &ItemDetailsPresenter::relatedTitlesCacheLoaded, this,
            [this](const QString &imdbId) {
              if (imdbId.compare(m_activeImdbId, Qt::CaseInsensitive) == 0) {
                updateDetails();
              }
            });
  }
}

ItemDetailsWidget::~ItemDetailsWidget() {
  if (m_notesSaver) {
    m_notesSaver->discardAll();
  }
  if (m_titleSaver) {
    m_titleSaver->discardAll();
  }
  m_historyQueue.reset();
}

void ItemDetailsWidget::setAvailableTags(const QStringList &tags) {
  if (m_tagsEditor) {
    m_tagsEditor->setSuggestions(tags);
  }
}

void ItemDetailsWidget::setHistoryProvider(
    std::function<QList<HistoryMenuItem>(const QString &)> provider) {
  m_historyProvider = std::move(provider);
}

void ItemDetailsWidget::setWatchOrderTracking(bool trackAnime, bool trackManga) {
  if (m_inlineWatchOrder) {
    m_inlineWatchOrder->setTrackedSides(trackAnime, trackManga);
  }
}

void ItemDetailsWidget::setSeriesGraphLoadDelay(int msec) {
  if (m_seriesGraphPanel) {
    m_seriesGraphPanel->setLoadDelay(msec);
  }
}

void ItemDetailsWidget::resumeSeriesGraphPanelLoading() {
  if (m_seriesGraphPanelActive) {
    m_seriesGraphPanel->resumeLoading();
  }
}

void ItemDetailsWidget::setSeriesGraphDisabledIds(const QStringList &ids) {
  if (ids == m_seriesGraphDisabledIds) {
    return;
  }
  m_seriesGraphDisabledIds = ids;
  if (!m_activeImdbId.isEmpty()) {
    updateDetails();
  }
}

bool ItemDetailsWidget::isSeriesGraphDisabled(const QString &imdbId) const {
  for (const QString &id : m_seriesGraphDisabledIds) {
    if (id.compare(imdbId, Qt::CaseInsensitive) == 0) {
      return true;
    }
  }
  return false;
}

void ItemDetailsWidget::setMarkedFolders(const QStringList &folders) {
  if (m_markedFolders == folders) {
    return;
  }
  m_markedFolders = folders;
  // The history memo is keyed on the item and its recorded path, not on the
  // roots the reveal target was resolved against. A newly marked (or unmarked)
  // root changes that target, so the stored answer has to be recomputed
  // instead of reused.
  m_historyResolvingKey.clear();
  updateDetails();
}

void ItemDetailsWidget::setItem(const QModelIndex &index) {
  setItemById(index.isValid() ? index.data(WatchlistModel::ImdbIdRole).toString() : QString());
}

void ItemDetailsWidget::setItemById(const QString &imdbId) {
  const bool changed = imdbId.compare(m_activeImdbId, Qt::CaseInsensitive) != 0;
  if (m_titleEditor && m_titleEditor->isEditing() && !m_titleEditImdbId.isEmpty() &&
      imdbId.compare(m_titleEditImdbId, Qt::CaseInsensitive) != 0) {
    m_activeImdbId = imdbId;
    m_titleEditor->commit();
  }
  m_activeImdbId = imdbId;
  if (changed) {
    m_presenter->requestMissingWatchOrder(imdbId);
  }
  updateDetails();
}

void ItemDetailsWidget::setConfirmingDelete(bool confirming) {
  if (m_confirmingDelete != confirming) {
    m_confirmingDelete = confirming;
    updateDetails();
  }
}

void ItemDetailsWidget::flushPendingSaves() {
  saveCurrentNotes();
  savePendingTitle();
}

void ItemDetailsWidget::setSaveDebounceInterval(int msec) {
  m_notesSaver->setDebounceInterval(msec);
  m_titleSaver->setDebounceInterval(msec);
}

int ItemDetailsWidget::saveDebounceInterval() const { return m_notesSaver->debounceInterval(); }

void ItemDetailsWidget::prepareForShutdown() {
  flushPendingSaves();
  if (m_historyQueue) {
    m_historyQueue->cancelAll();
    m_historyQueue.reset();
  }
}

const MediaItem *ItemDetailsWidget::currentItem() const {
  if (m_activeImdbId.isEmpty())
    return nullptr;
  return m_model->showById(m_activeImdbId);
}

void ItemDetailsWidget::requestStreamAssignments() {
  const MediaItem *item = currentItem();
  if (!item || item->isDeleted || m_model->isSessionDeleted(item->id) ||
      !(item->isTV() || item->isMovie())) {
    return;
  }
  // The inline watch order reads the same store on every render; the button
  // only runs on a click, so a direct read is enough to name the movie rows.
  const WatchOrderRecord record = m_presenter->cachedWatchOrder(item->id);
  emit streamAssignmentsRequested(item->title, item->id,
                                  streamAssignmentTargets(*item, record));
}

void ItemDetailsWidget::playStreamAssignment(const QString &targetKey) {
  const MediaItem *item = currentItem();
  if (targetKey.isEmpty() || !item || item->isDeleted ||
      m_model->isSessionDeleted(item->id) || !(item->isTV() || item->isMovie())) {
    return;
  }
  const WatchOrderRecord record = m_presenter->cachedWatchOrder(item->id);
  emit streamAssignmentPlayRequested(item->title, item->id,
                                     streamAssignmentTargets(*item, record), targetKey);
}

void ItemDetailsWidget::setNextEpisodePath(const QString &path) {
  m_nextEpisodePath = path;
  updateNextEpisodeButton();
}

void ItemDetailsWidget::updateNextEpisodeButton() {
  if (!m_nextEpisodeBtn) {
    return;
  }
  const MediaItem *item = currentItem();
  const bool canPlay = !m_nextEpisodePath.isEmpty() && item && !item->isDeleted &&
                       !m_model->isSessionDeleted(item->id);
  m_nextEpisodeBtn->setVisible(canPlay);
  m_nextEpisodeBtn->setEnabled(canPlay);
  m_nextEpisodeBtn->setToolTip(
      canPlay
          ? QStringLiteral("Play next episode: %1").arg(QFileInfo(m_nextEpisodePath).fileName())
          : QStringLiteral("Play next episode"));
}

void ItemDetailsWidget::resetActionButtons() {
  for (QPushButton *button :
       {m_goToMainTitleBtn, m_markWatchedBtn, m_backlogBtn, m_ignoreBtn, m_fullyIgnoreBtn,
        m_openImdbBtn, m_recommendationsBtn, m_relatedBtn, m_streamBtn,
        m_permanentDeleteBtn}) {
    button->setEnabled(false);
  }
  for (QPushButton *button : {m_goToMainTitleBtn, m_updateProgressBtn, m_fullyIgnoreBtn,
                              m_recommendationsBtn, m_relatedBtn, m_streamBtn,
                              m_permanentDeleteBtn}) {
    button->setVisible(false);
  }
  m_goToMainTitleId.clear();
  m_backlogBtn->setText("Backlog");
  m_ignoreBtn->setText("Ignore");
  {
    const QSignalBlocker blocker(m_trackNextSeasonCheck);
    m_trackNextSeasonCheck->setChecked(false);
    m_trackNextSeasonCheck->setEnabled(false);
  }
  m_trackNextSeasonCheck->hide();
}

void ItemDetailsWidget::setBacklogButton(bool active, const QString &activeTooltip,
                                         const QString &inactiveTooltip) {
  m_backlogBtn->setEnabled(true);
  m_backlogBtn->setText(active ? QStringLiteral("✓ Backlog") : QStringLiteral("Backlog"));
  m_backlogBtn->setToolTip(active ? activeTooltip : inactiveTooltip);
  if (active) {
    CommonUi::setStyleVariant(m_backlogBtn, CommonUi::StyleVariant::Accent);
  } else {
    CommonUi::clearStyleVariant(m_backlogBtn);
  }
}

void ItemDetailsWidget::queueNotesSave() {
  if (m_activeImdbId.isEmpty() || !m_notesSaver) {
    return;
  }
  m_notesSaver->stage(m_activeImdbId, m_notesEdit->editor()->toPlainText());
}

void ItemDetailsWidget::saveCurrentNotes() {
  if (!m_notesSaver) {
    return;
  }
  if (!m_activeImdbId.isEmpty()) {
    m_notesSaver->stage(m_activeImdbId, m_notesEdit->editor()->toPlainText());
  }
  m_notesSaver->flushNow();
}

void ItemDetailsWidget::commitNotes(const QString &imdbId, const QString &notes) {
  if (imdbId.isEmpty()) {
    return;
  }
  m_presenter->updateNotes(imdbId, notes);
}

void ItemDetailsWidget::queueTitleSave() {
  if (!m_titleEditor || !m_titleEditor->isEditing() || m_titleEditImdbId.isEmpty() ||
      !m_titleSaver) {
    return;
  }
  m_titleSaver->stage(m_titleEditImdbId, m_titleEditor->text().trimmed());
}

void ItemDetailsWidget::cancelPendingTitleSave() {
  if (m_titleSaver) {
    m_titleSaver->discardAll();
  }
}

void ItemDetailsWidget::savePendingTitle() {
  if (!m_titleSaver) {
    return;
  }
  if (m_titleEditor && m_titleEditor->isEditing() && !m_titleEditImdbId.isEmpty()) {
    m_titleSaver->stage(m_titleEditImdbId, m_titleEditor->text().trimmed());
  }
  m_titleSaver->flushNow();
}

void ItemDetailsWidget::commitTitle(const QString &imdbId, const QString &title) {
  if (imdbId.isEmpty() || title.isEmpty()) {
    return;
  }
  m_presenter->updateTitle(imdbId, title);
}

void ItemDetailsWidget::beginTitleEdit() {
  const MediaItem *show = currentItem();
  if (!show || m_titleEditor->isEditing() || show->isDeleted ||
      m_model->isSessionDeleted(show->id)) {
    return;
  }

  cancelPendingTitleSave();
  m_titleEditImdbId = show->id;
  m_titleEditor->setText(show->title);
  m_titleEditor->beginEdit();
  emit titleEditStarted();
}

void ItemDetailsWidget::finishTitleEdit() {
  const QString imdbId = m_titleEditImdbId;
  const QString title = m_titleEditor->text().trimmed();
  m_titleEditImdbId.clear();
  cancelPendingTitleSave();
  if (!imdbId.isEmpty() && !title.isEmpty()) {
    commitTitle(imdbId, title);
  } else {
    updateDetails();
  }
  emit titleEditFinished();
}

void ItemDetailsWidget::cancelTitleEdit() {
  m_titleEditImdbId.clear();
  cancelPendingTitleSave();
  updateDetails();
  emit titleEditCancelled();
}
