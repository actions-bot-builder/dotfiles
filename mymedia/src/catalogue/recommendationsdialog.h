#pragma once

#include "catalogue/cataloguecardgrid.h"
#include "core/anilistmodels.h"
#include "core/models.h"

#include <common-qt/empty_state.h>
#include <common-qt/media_card.h>
#include <common-qt/network_image_cache.h>

#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

// Dialog showing provider recommendations as selectable cards.

namespace CommonUi {
class HoverActionController;
class MediaHeaderPanel;
}

class RecommendationCard : public CommonUi::MediaCard {
  Q_OBJECT
public:
  RecommendationCard(const AniListRecommendation &rec, QWidget *parent = nullptr);
  void updateCover(const QPixmap &pm);
  const AniListRecommendation &recommendation() const { return m_rec; }
  /// True when the recommendation is the show itself, one of its watch order
  /// rows, or a title already in the watchlist. Those cards are dimmed and
  /// sorted after the fresh recommendations.
  bool isAlreadyAdded() const { return m_alreadyAdded; }

  QLabel *scoreLabel() const { return m_scoreLabel; }
  QLabel *titleLabel() const { return m_titleLabel; }
  QLabel *genresLabel() const { return m_genresLabel; }
  /// Translucent filter drawn over the whole card for an already-added show.
  QWidget *dimOverlay() const { return m_dimOverlay; }
  QString titlePopupText() const { return m_displayTitle; }

signals:
  void activated(const AniListRecommendation &rec);
  void addRequested(const QString &title, const QString &format);

protected:
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  AniListRecommendation m_rec;
  QString m_imdbSearchUrl;
  bool m_alreadyAdded = false;
  QString m_displayTitle;
  QLabel *m_scoreLabel = nullptr;
  QWidget *m_dimOverlay = nullptr;
  QLabel *m_titleLabel = nullptr;
  QLabel *m_genresLabel = nullptr;
  CommonUi::HoverActionController *m_titleHover = nullptr;
};

class CatalogueController;

class RecommendationsDialog : public QDialog {
  Q_OBJECT
public:
  /// `anilistId` is the show's known AniList entry, which saves the daemon its
  /// own title search; 0 resolves by title.
  RecommendationsDialog(const QString &title, CatalogueController *catalogue,
                        qint64 anilistId = 0, QWidget *parent = nullptr);
  ~RecommendationsDialog() override;
  /// Cards in display order; exposed for tests.
  QList<RecommendationCard *> cards() const { return m_cards; }

signals:
  void addShowRequested(const QString &title, const QString &format);

private slots:
  void onRecommendationsReady(const QList<AniListRecommendation> &recs);
  void onCoverLoaded(const QString &url, const QPixmap &pixmap);

private:
  void setupUi();

  QString m_title;
  CatalogueController *m_catalogue = nullptr;
  QList<AniListRecommendation> m_recommendations;
  QList<RecommendationCard *> m_cards;
  CatalogueCardGrid m_cardGrid;

  CommonUi::EmptyState *m_emptyState = nullptr;
  QScrollArea *m_scrollArea = nullptr;
  QPushButton *m_closeBtn = nullptr;
};
