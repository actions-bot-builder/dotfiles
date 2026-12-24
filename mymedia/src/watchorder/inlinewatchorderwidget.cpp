#include "watchorder/inlinewatchorderwidget.h"
#include <common-qt/prelude.h>
#include <common-qt/ui.h>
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

#include <QTableWidgetItem>



#include "watchorder/inlinewatchorderwidgetinternal.h"

using namespace inlinewatchorder_detail;

InlineWatchOrderWidget::InlineWatchOrderWidget(WatchlistModel *model,
                                             StreamAssignmentService *streamAssignments,
                                             QWidget *parent)
    : QWidget(parent), m_model(model), m_streamAssignments(streamAssignments) {
  if (m_streamAssignments) {
    connect(m_streamAssignments, &StreamAssignmentService::changed, this,
            [this]() { renderIfNeeded(); });
  }
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(4);

  auto *header = new QHBoxLayout();
  header->setContentsMargins(0, 0, 0, 0);
  header->setSpacing(10);
  m_trackSideCheck = new QCheckBox(this);
  m_trackSideCheck->setObjectName(QStringLiteral("watchlistTrackWatchOrderSide"));
  connect(m_trackSideCheck, &QCheckBox::toggled, this,
          [this](bool checked) { emit trackedSideToggled(checked); });
  header->addWidget(m_trackSideCheck);
  m_headerRow = header;
  header->addStretch(1);

  m_ratingsToggle = new CommonUi::SmallButton(QStringLiteral("Show watch order"), this);
  m_ratingsToggle->setObjectName(QStringLiteral("watchlistShowRatings"));
  m_ratingsToggle->setCursor(Qt::PointingHandCursor);
  m_ratingsToggle->setToolTip(
      QStringLiteral("Replace the ratings heatmap with the watch order"));
  CommonUi::setStyleVariant(m_ratingsToggle, CommonUi::StyleVariant::Muted);
  m_ratingsToggle->hide();
  connect(m_ratingsToggle, &QPushButton::clicked, this,
          [this]() { setShowsRatings(!m_showsRatings); });
  header->addWidget(m_ratingsToggle);
  layout->addLayout(header);

  m_table = new CommonUi::TableWidget(this);
  m_table->setObjectName(QStringLiteral("watchOrderInlineTable"));
  const QStringList headers{QStringLiteral("Title"), QStringLiteral("Type"),
                            QStringLiteral("Ep"), QStringLiteral("Released"),
                            QStringLiteral("Status"), QStringLiteral("Actions")};
  m_table->setColumnCount(headers.size());
  m_table->setHorizontalHeaderLabels(headers);
  auto *columns = m_table->horizontalHeader();
  columns->setSectionResizeMode(QHeaderView::ResizeToContents);
  columns->setResizeContentsPrecision(-1);
  m_table->setFlexColumn(kTitleColumn);
  CommonUi::configureTableActionColumn(m_table, kActionsColumn);
  auto *rows = m_table->verticalHeader();
  rows->setMinimumSectionSize(CommonUi::scalePx(kRowHeight));
  rows->setSectionResizeMode(QHeaderView::ResizeToContents);
  // Cell selection (not rows) so every cell's text can be copied on its own.
  m_table->setSelectionBehavior(QAbstractItemView::SelectItems);
  m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
  WatchOrderTable::configure(
      m_table, kTitleColumn, kFormatColumn, kStatusColumn, this,
      [this](QTableWidgetItem *item) {
        if (m_rendering) {
          return;
        }
        const auto *titleItem = m_table->item(item->row(), kTitleColumn);
        const quint64 id =
            titleItem ? titleItem->data(WatchOrderTable::kEntryIdRole).toULongLong() : 0;
        const QString newFormat = item->text().trimmed();
        if (id > 0 && !newFormat.isEmpty()) {
          persistEntryMutation(id, QStringLiteral("format"), newFormat);
        }
      });
  WatchOrderTable::configureStatusColumn(
      m_table, kStatusColumn, kTitleColumn,
      [this](quint64 id, bool watched) {
        QTimer::singleShot(0, this, [this, id, watched]() { setEntryWatched(id, watched); });
      },
      [this](quint64 id, bool ignored) {
        QTimer::singleShot(0, this, [this, id, ignored]() { setEntryIgnored(id, ignored); });
      });
  connect(m_table, &QTableWidget::customContextMenuRequested, this,
          &InlineWatchOrderWidget::showTableContextMenu);
  layout->addWidget(m_table, 1);

  m_emptyState = new CommonUi::EmptyState(this);
  m_emptyState->setObjectName(QStringLiteral("watchOrderInlineEmpty"));
  m_emptyState->setTextAlignment(Qt::AlignLeft | Qt::AlignTop);
  m_emptyState->setContentCentered(false);
  layout->addWidget(m_emptyState, 1);

  setItem(nullptr);
}

void InlineWatchOrderWidget::setItem(const MediaItem *item) {
  const QString id = item ? item->id : QString();
  const QString title = item ? item->title : QString();
  const bool isAnime = item && item->tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive);
  const bool isManga = item && (item->isManga() || item->isNovel());
  const bool isMovie = item && item->isMovie();

  if (id != m_itemId || title != m_title) {
    m_itemId = id;
    m_title = title;
    m_loaded = false;
    m_record = WatchOrderRecord();
  }
  m_isAnime = isAnime;
  m_isManga = isManga;
  m_isMovie = isMovie;

  reload();
}

void InlineWatchOrderWidget::setController(WatchlistClient *controller) {
  if (m_controller) {
    disconnect(m_controller, nullptr, this, nullptr);
  }
  m_controller = controller;
  if (m_controller) {
    connect(m_controller, &WatchlistClient::watchOrderUpdated, this,
            [this](const QString &watchlistId, const WatchOrderRecord &record) {
      const QString key = m_record.watchlistId.isEmpty() ? m_itemId : m_record.watchlistId;
      if (watchlistId.compare(key, Qt::CaseInsensitive) == 0) {
        m_record = record;
        m_loaded = true;
        render();
      }
    });
    // The record may be filed under the franchise id, not the item id.
    connect(m_controller, &WatchlistClient::watchOrdersUpdated, this, [this] {
      const QString key = cachedRecordKey();
      if (key.isEmpty()) {
        return;
      }
      const WatchOrderRecord record = m_controller->cachedWatchOrder(key);
      if (record.isEmpty() && m_record.isEmpty()) {
        return;
      }
      m_record = record;
      m_loaded = !record.isEmpty();
      render();
    });
  }
}

void InlineWatchOrderWidget::setTrackNextSeasonsCheck(QCheckBox *check) {
  if (!check || m_headerRow->indexOf(check) >= 0) {
    return;
  }
  m_headerRow->insertWidget(0, check);
}

void InlineWatchOrderWidget::setTrackedSides(bool trackAnime, bool trackManga) {
  if (m_trackAnime == trackAnime && m_trackManga == trackManga) {
    return;
  }
  m_trackAnime = trackAnime;
  m_trackManga = trackManga;
  renderIfNeeded();
}

void InlineWatchOrderWidget::setShowsRatings(bool showRatings) {
  if (m_showsRatings == showRatings) {
    return;
  }
  m_showsRatings = showRatings;
  m_ratingsToggle->setText(showRatings ? QStringLiteral("Show watch order")
                                       : QStringLiteral("Show ratings"));
  m_ratingsToggle->setToolTip(showRatings
                                  ? QStringLiteral("Replace the ratings heatmap with the watch "
                                                   "order")
                                  : QStringLiteral("Replace the watch order with the series' "
                                                   "episode ratings heatmap"));
  renderIfNeeded();
  emit ratingsToggled(showRatings);
}
