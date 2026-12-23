#pragma once

#include "catalogue/cataloguecardgrid.h"
#include "core/models.h"

#include <common-qt/empty_state.h>
#include <common-qt/media_card.h>
#include <common-qt/network_image_cache.h>
#include <common-qt/theme.h>

#include <QDialog>
#include <QHash>
#include <QLabel>
#include <optional>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

// Dialog listing related titles and their watchlist status.

namespace CommonUi {
class MediaHeaderPanel;
}

class RelatedTitleCard : public CommonUi::MediaCard {
  Q_OBJECT
public:
  struct WatchlistStatus {
    QString text;
    CommonUi::ColorRole role = CommonUi::ColorRole::DimText;
  };

  RelatedTitleCard(const RelatedTitle &title, std::optional<WatchlistStatus> watchlistStatus,
                   QWidget *parent = nullptr);
  /// Compatibility for callers that still hold the matched watchlist item.
  RelatedTitleCard(const RelatedTitle &title, const MediaItem *watchlistMatch,
                   QWidget *parent = nullptr);

  const RelatedTitle &relatedTitle() const { return m_title; }
  bool isInWatchlist() const { return m_inWatchlist; }
  void updatePoster(const QPixmap &poster);

  QLabel *relationLabel() const { return m_relationLabel; }
  QLabel *statusLabel() const { return m_statusLabel; }
  QPushButton *primaryButton() const { return m_primaryBtn; }

signals:
  void addRequested(const RelatedTitle &title);
  void openRequested(const QString &imdbId);

protected:
  void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
  void buildBody(const WatchlistStatus *watchlistStatus);

  RelatedTitle m_title;
  bool m_inWatchlist = false;
  QLabel *m_relationLabel = nullptr;
  QLabel *m_statusLabel = nullptr;
  QPushButton *m_primaryBtn = nullptr;
};

class CatalogueController;

class RelatedTitlesDialog : public QDialog {
  Q_OBJECT
public:
  RelatedTitlesDialog(const MediaItem &currentItem, const QList<MediaItem> &watchlist,
                      CatalogueController *catalogue, QWidget *parent = nullptr);

  /// Shows an already resolved answer. The fetch path uses it too; tests use
  /// it to render without a daemon.
  void setRelatedTitles(const QList<RelatedTitle> &results);
  QList<RelatedTitleCard *> cards() const { return m_cards; }
  CommonUi::EmptyState *emptyState() const { return m_emptyState; }

signals:
  /// An untracked related title: open the add dialog pre-filled with it.
  void addTitleRequested(const QString &imdbId, const QString &title, const QString &type);
  /// A related title already in the watchlist: select and reveal it.
  void viewWatchlistItemRequested(const QString &imdbId);

private slots:
  void onRelatedReady(bool success, const QList<RelatedTitle> &results);
  void onPosterLoaded(const QString &url, const QPixmap &pixmap);

private:
  enum class Filter { All, Story, Spinoffs, Universe };

  void setupUi();
  void rebuildCards();
  void applyFilter(Filter filter);
  bool matchesFilter(const RelatedTitle &title) const;

  QString m_itemId;
  QString m_itemTitle;
  QHash<QString, RelatedTitleCard::WatchlistStatus> m_watchlistStatuses;
  CatalogueController *m_catalogue = nullptr;
  QList<RelatedTitle> m_results;
  QList<RelatedTitleCard *> m_cards;
  CatalogueCardGrid m_cardGrid;
  Filter m_filter = Filter::All;

  QWidget *m_filterBar = nullptr;
  QLabel *m_statusLabel = nullptr;
  CommonUi::EmptyState *m_emptyState = nullptr;
  QScrollArea *m_scrollArea = nullptr;
};
