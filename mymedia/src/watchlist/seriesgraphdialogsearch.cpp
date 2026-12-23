#include "watchlist/seriesgraphdialog.h"
#include "core/config.h"
#include "core/models.h"
#include "core/styles.h"
#include "watchlist/watchlistclient.h"
#include "watchlist/watchordermodels.h"

#include <common-qt/browser_launcher.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QGraphicsBlurEffect>
#include <QPointer>


void SeriesGraphDialog::initSearchPopover() {
  // A plain child widget (not Qt::Popup) never activates a window or grabs the
  // keyboard, so the search field keeps focus while the debounced query updates
  // the list.
  m_searchPopover = new QWidget(this);
  m_searchPopover->setObjectName(QStringLiteral("seriesGraphSearchPopover"));
  m_searchPopover->setAttribute(Qt::WA_StyledBackground);
  CommonUi::setStyleVariant(m_searchPopover, CommonUi::StyleVariant::Panel);
  m_searchPopover->installEventFilter(this);
  // Child widgets default to visible: without this the empty overlay covers
  // the dialog as soon as it opens, before any search has run.
  m_searchPopover->hide();
  m_searchPopoverLayout = new QVBoxLayout(m_searchPopover);
  m_searchPopoverLayout->setContentsMargins(0, 0, 0, 0);
  m_searchPopoverLayout->setSpacing(0);

  m_searchPicker = new CommonUi::AsyncSearchPickerWidget<SeriesGraphSearchResult>(m_searchPopover);
  m_searchPicker->setObjectName(QStringLiteral("seriesGraphSearchPicker"));
  m_searchPicker->setDebounceInterval(0); // The dialog owns the 500 ms debounce
  m_searchPicker->setSearchVisible(false);
  m_searchPicker->setEmptyText("No matching series found. Try a different search term.");
  m_searchPicker->setBusyText("Searching SeriesGraph…");

  QListWidget *results = m_searchPicker->resultList();
  results->setObjectName(QStringLiteral("seriesGraphSearchResults"));
  results->setViewMode(QListView::ListMode);
  results->setResizeMode(QListView::Adjust);
  results->setUniformItemSizes(true);
  results->setWordWrap(false);
  results->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  results->setItemDelegate(new CommonUi::StandardListItemDelegate(results));

  m_searchPicker->setQueryHandler([this](const QString &query, auto done) {
    searchSeriesGraph(query, std::move(done));
  });

  m_searchPicker->setItemRenderer([](QListWidgetItem *item, const SeriesGraphSearchResult &result) {
    item->setText(result.name);
    QString subtitle = result.firstAirDate.left(4);
    if (!result.originalName.isEmpty() &&
        result.originalName.compare(result.name, Qt::CaseInsensitive) != 0) {
      if (!subtitle.isEmpty()) {
        subtitle += QStringLiteral("  •  ");
      }
      subtitle += result.originalName;
    }
    if (subtitle.isEmpty()) {
      subtitle = QStringLiteral("SeriesGraph ID %1").arg(result.id);
    }
    item->setData(CommonUi::SubtitleRole, subtitle);
    item->setData(CommonUi::SubtitleOnSecondLineRole, true);
    item->setData(CommonUi::HeightRole, 76);
    item->setData(CommonUi::ThumbnailSizeRole, QSize(44, 64));
    item->setData(CommonUi::PlaceholderTextRole, QStringLiteral("NO ART"));
    item->setData(Qt::ToolTipRole,
                  result.overview.isEmpty() ? result.name : result.overview);
  });

  m_searchPicker->setThumbnailRequest(
      [this](const SeriesGraphSearchResult &result, const QString &key) {
        requestSearchThumbnail(result, key);
      });

  m_searchPicker->setKeyExtractor([](const SeriesGraphSearchResult &result) {
    return QString::number(result.id);
  });

  m_searchPicker->setActivatedHandler([this](const SeriesGraphSearchResult *result) {
    if (result) {
      onSearchResultActivated(result);
    }
  });
  // The popover has no Select button, so a single click on a result is enough
  // to load it; double-click and Enter also activate through the picker. A
  // press starts the load too, so a platform that does not deliver the release
  // to a child overlay still selects the row the user pressed.
  const auto activateResult = [this, results](QListWidgetItem *item) {
    if (!item || !m_searchPopoverVisible) {
      return;
    }
    results->setCurrentItem(item);
    if (const SeriesGraphSearchResult *result = m_searchPicker->currentItem()) {
      onSearchResultActivated(result);
    }
  };
  connect(results, &QListWidget::itemPressed, this, [activateResult](QListWidgetItem *item) {
    if (QApplication::mouseButtons() & Qt::LeftButton) {
      activateResult(item);
    }
  });
  connect(results, &QListWidget::itemClicked, this, activateResult);

  m_searchPopoverLayout->addWidget(m_searchPicker);
}

void SeriesGraphDialog::showSearchPopover() {
  if (!m_searchPopover || !m_searchPicker || !m_searchEdit) {
    return;
  }

  const QString query = m_searchEdit->text().trimmed();
  if (query.isEmpty()) {
    hideSearchPopover();
    return;
  }

  // Fit the list under the search field's right edge, where the field lives in
  // the header row, and keep it inside the dialog.
  const int popoverWidth = qBound(360, width() - 24, 560);
  const int popoverHeight = qBound(220, height() / 2, 420);
  m_searchPopover->resize(popoverWidth, popoverHeight);
  updateSearchPopoverPosition();

  if (!m_searchPopoverVisible) {
    m_searchPopover->show();
    m_searchPopoverVisible = true;
  }
  m_searchPopover->raise();

  m_searchPicker->searchFor(query);
}

void SeriesGraphDialog::hideSearchPopover() {
  // Dismissing the overlay also cancels a still-pending debounce, so clicking
  // elsewhere does not pop it back open a moment later.
  m_searchDebounceTimer.stop();
  if (m_searchPopover && m_searchPopover->isVisible()) {
    m_searchPopover->hide();
  }
  m_searchPopoverVisible = false;
}

void SeriesGraphDialog::updateSearchPopoverPosition() {
  if (!m_searchPopover || !m_searchEdit) {
    return;
  }
  const QRect bounds = rect().adjusted(8, 8, -8, -8);
  const QPoint searchTop = m_searchEdit->mapTo(this, QPoint(0, 0));
  const QPoint searchBottom = m_searchEdit->mapTo(this, QPoint(0, m_searchEdit->height() + 4));

  int x = searchTop.x() + m_searchEdit->width() - m_searchPopover->width();
  int y = searchBottom.y();
  if (y + m_searchPopover->height() > bounds.bottom()) {
    const int above = searchTop.y() - m_searchPopover->height() - 4;
    if (above >= bounds.top()) {
      y = above;
    }
  }
  x = qBound(bounds.left(), x,
             qMax(bounds.left(), bounds.right() - m_searchPopover->width() + 1));
  y = qBound(bounds.top(), y,
             qMax(bounds.top(), bounds.bottom() - m_searchPopover->height() + 1));
  m_searchPopover->move(x, y);
}

void SeriesGraphDialog::searchSeriesGraph(
    const QString &query, std::function<void(QList<SeriesGraphSearchResult>, QString)> done) {
  if (query.trimmed().isEmpty()) {
    done(QList<SeriesGraphSearchResult>(), QString());
    return;
  }
  m_searchLoader->searchShows(query, std::move(done));
}

void SeriesGraphDialog::requestSearchThumbnail(const SeriesGraphSearchResult &result,
                                               const QString &key) {
  if (!m_posterCache || key.isEmpty() || result.posterUrl.isEmpty()) {
    return;
  }
  // A cached thumbnail is handed back through the loaded handler without a
  // network request; a missing one is fetched once per result id.
  m_posterCache->requestThumbnail(key);
  m_posterCache->request(QUrl(result.posterUrl), key);
}

void SeriesGraphDialog::applySearchThumbnail(const QString &key, const QPixmap &pixmap) {
  if (!m_searchPicker || key.isEmpty() || pixmap.isNull()) {
    return;
  }
  QListWidget *results = m_searchPicker->resultList();
  for (int row = 0; row < results->count(); ++row) {
    QListWidgetItem *item = results->item(row);
    if (item && item->data(Qt::UserRole + 1).toString().compare(key, Qt::CaseInsensitive) == 0) {
      item->setData(CommonUi::ThumbnailRole, pixmap);
      results->viewport()->update();
      break;
    }
  }
}

void SeriesGraphDialog::loadSelectedSearchResult(const SeriesGraphSearchResult &result) {
  qInfo().noquote() << "[SeriesGraph] loading selected show" << result.id << result.name;
  m_loader->load(result.name, m_show.progress.value_or(0), seriesGraphImdbId(m_show.id), result.id,
                 m_show.id);
  hideSearchPopover();
}

void SeriesGraphDialog::onSearchResultActivated(const SeriesGraphSearchResult *result) {
  // Press and click both route here, and a double-click fires again; once the
  // popover is dismissed the selection has already been handled.
  if (!result || !m_searchPopoverVisible) {
    return;
  }
  qInfo().noquote() << "[SeriesGraph] activating search result" << result->id << result->name;
  loadSelectedSearchResult(*result);
}

void SeriesGraphDialog::onDefaultSeriesGraphConfirmed() {
  const qint64 showId = m_loader->showId();
  if (showId <= 0) {
    m_statusLabel->setText(QStringLiteral("Load a SeriesGraph show before saving a default."));
    return;
  }
  if (!m_controller) {
    m_statusLabel->setText(QStringLiteral("Failed to save default SeriesGraph ID"));
    return;
  }
  QPointer<SeriesGraphDialog> self(this);
  m_controller->setSeriesGraphOverride(m_show.id, showId, [self, showId](bool success) {
    if (!self) {
      return;
    }
    if (success) {
      self->m_statusLabel->setText(
          QStringLiteral("Saved SeriesGraph ID %1 as default for %2")
              .arg(showId)
              .arg(self->m_show.title));
    } else {
      self->m_statusLabel->setText(QStringLiteral("Failed to save default SeriesGraph ID"));
    }
  });
}
