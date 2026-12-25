#include "catalogue/recommendationsdialog.h"
#include <common-qt/core.h>
#include <common-qt/ui.h>
#include "app/styles.h"
#include "catalogue/cataloguecontroller.h"
#include <common-qt/media_header_panel.h>
#include <common-qt/color_utils.h>
#include <common-qt/design_tokens.h>
#include <common-qt/score_badge.h>

#include <common-qt/widgets.h>
#include <QApplication>
#include <QScreen>
#include <QToolTip>
#include <QMargins>


namespace {

QMargins recommendationCardMargins() {
  const int padding = CommonUi::scalePx(CommonUi::Spacing::Md);
  return QMargins(padding, padding, padding, padding);
}

}

RecommendationCard::RecommendationCard(const AniListRecommendation &rec, QWidget *parent)
    : CommonUi::MediaCard(recommendationCardMargins(), CommonUi::scalePx(CommonUi::Spacing::Sm),
                         QStringLiteral("[Loading cover…]"), parent),
      m_rec(rec), m_alreadyAdded(rec.inWatchlist) {
  QVBoxLayout *layout = contentLayout();

  m_displayTitle = !m_rec.titleEnglish.trimmed().isEmpty() ? m_rec.titleEnglish.trimmed()
                                                           : m_rec.titleRomaji.trimmed();
  if (m_rec.targetUrl.startsWith(QStringLiteral("https://www.imdb.com/"))) {
    m_imdbSearchUrl = m_rec.targetUrl;
  }

  m_titleLabel = new QLabel(m_displayTitle, this);
  m_titleLabel->setWordWrap(true);
  m_titleLabel->setAlignment(Qt::AlignCenter);
  m_titleLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  setTextStyle(m_titleLabel, TextStyles::Title);
  layout->addWidget(m_titleLabel);

  m_titleHover = new CommonUi::HoverActionController(this);
  m_titleHover->setDelayMs(1000);
  m_titleHover->setCallback([this](const QPoint &pos) {
    if (m_titleLabel && !m_displayTitle.isEmpty()) {
      QToolTip::showText(pos, m_displayTitle, m_titleLabel);
    }
  });
  m_titleHover->setCancelHandler([]() { QToolTip::hideText(); });
  m_titleHover->watch(m_titleLabel);

  if (!m_rec.genres.isEmpty()) {
    m_genresLabel = new QLabel(m_rec.genres.join(QStringLiteral(", ")), this);
    m_genresLabel->setWordWrap(true);
    m_genresLabel->setAlignment(Qt::AlignCenter);
    m_genresLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    CommonUi::setStyleVariant(m_genresLabel, CommonUi::StyleVariant::Hint);
    layout->addWidget(m_genresLabel);
  }

  // Extra vertical space goes above the rating and the buttons, so a long
  // title or many genres grow into it instead of moving the buttons away from
  // the bottom edge shared by every card in the grid row.
  layout->addStretch(1);

  if (m_rec.averageScore > 0) {
    auto *scoreBadge = new CommonUi::ScoreBadge(this);
    scoreBadge->setScore(m_rec.averageScore / 10.0,
                         QStringLiteral("★ %1%").arg(m_rec.averageScore));
    m_scoreLabel = scoreBadge;
    m_scoreLabel->setObjectName(QStringLiteral("recScoreLabel"));
    layout->addWidget(m_scoreLabel, 0, Qt::AlignHCenter);
  }

  auto *btnRow = new QHBoxLayout();
  btnRow->setContentsMargins(0, 4, 0, 0);
  btnRow->setSpacing(6);
  btnRow->setAlignment(Qt::AlignCenter);

  auto *addBtn = m_alreadyAdded ? new CommonUi::SmallButton(QStringLiteral("Already added"), this)
                                : new CommonUi::SmallButton(CommonUi::Icons::plus(),
                                                            QStringLiteral("Add"), this);
  addBtn->setObjectName(QStringLiteral("recAddBtn"));
  if (m_alreadyAdded) {
    addBtn->setEnabled(false);
    CommonUi::setStyleVariant(addBtn, CommonUi::StyleVariant::Muted);
  } else {
    // REGRESSION GUARD: Card grids repeat 8-20+ times on screen; use tinted
    // Add + neutral IMDb so buttons do not overpower the cover art.
    CommonUi::setStyleVariant(addBtn, CommonUi::StyleVariant::DarkGreen);
    connect(addBtn, &QPushButton::clicked, this,
            [this]() { emit addRequested(m_displayTitle, m_rec.format); });
  }
  btnRow->addWidget(addBtn);

  auto *imdbBtn = new CommonUi::SmallButton(QStringLiteral("IMDb"), this);
  imdbBtn->setObjectName(QStringLiteral("recImdbBtn"));
  CommonUi::setStyleVariant(imdbBtn, CommonUi::StyleVariant::Muted);
  connect(imdbBtn, &QPushButton::clicked, this, [this]() {
    const QString url = m_imdbSearchUrl.isEmpty()
                            ? QStringLiteral("https://www.imdb.com/find/?q=") +
                                  QString::fromUtf8(QUrl::toPercentEncoding(m_displayTitle))
                            : m_imdbSearchUrl;
    CommonUi::openUrlInBrowser(url);
  });
  btnRow->addWidget(imdbBtn);

  layout->addLayout(btnRow);

  if (m_alreadyAdded) {
    // One filter over the whole card: poster, title, genres and buttons read as
    // a single "already tracked" panel instead of only the Add button dimming.
    m_dimOverlay = new QWidget(this);
    m_dimOverlay->setObjectName(QStringLiteral("recDimOverlay"));
    m_dimOverlay->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_dimOverlay->setAttribute(Qt::WA_StyledBackground, true);
    // The scrim is a colour with alpha, not a look: the shared panel painter
    // still supplies the radius-lg corners.
    QColor scrim = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
    scrim.setAlpha(CommonUi::DesignTokens::Card::DimOverlayAlpha);
    CommonUi::setInstanceColors(m_dimOverlay, scrim);
    CommonUi::setInstanceRadius(m_dimOverlay,
                                CommonUi::currentThemeConfig().cornerRadiusPx + 1);
    m_dimOverlay->setGeometry(rect().adjusted(1, 1, -1, -1));
    m_dimOverlay->raise();
  }
}

void RecommendationCard::updateCover(const QPixmap &pm) {
  setPoster(pm);
}

void RecommendationCard::resizeEvent(QResizeEvent *event) {
  QFrame::resizeEvent(event);
  if (m_dimOverlay) {
    m_dimOverlay->setGeometry(rect().adjusted(1, 1, -1, -1));
    m_dimOverlay->raise();
  }
}

void RecommendationCard::mouseDoubleClickEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton) {
    emit activated(m_rec);
  }
  QFrame::mouseDoubleClickEvent(event);
}

void RecommendationCard::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
      event->key() == Qt::Key_Space) {
    emit activated(m_rec);
    return;
  }
  QFrame::keyPressEvent(event);
}

RecommendationsDialog::RecommendationsDialog(const QString &title, CatalogueController *catalogue,
                                             qint64 anilistId, QWidget *parent)
    : QDialog(parent), m_title(title), m_catalogue(catalogue) {
  setAttribute(Qt::WA_DeleteOnClose);
  if (m_catalogue) {
    connect(m_catalogue, &CatalogueController::artworkLoaded, this,
            &RecommendationsDialog::onCoverLoaded);
  }

  setupUi();
  if (m_catalogue && m_catalogue->hasClient()) {
    QPointer<RecommendationsDialog> guard(this);
    m_catalogue->fetchRecommendations(m_title, anilistId,
                                   [guard](bool, const QList<AniListRecommendation> &recs) {
                                     if (guard) {
                                       guard->onRecommendationsReady(recs);
                                     }
                                   });
  } else {
    onRecommendationsReady({});
  }
}

RecommendationsDialog::~RecommendationsDialog() = default;

void RecommendationsDialog::setupUi() {
  setWindowTitle(QStringLiteral("Anime Recommendations — ") + m_title);
  int targetHeight = 860;
  const QWidget *mainWindow = parentWidget() ? parentWidget()->window() : QApplication::activeWindow();
  if (const QScreen *screen = mainWindow && mainWindow->screen() ? mainWindow->screen() : QApplication::primaryScreen()) {
    targetHeight = qMin(1040, screen->availableGeometry().height() * 85 / 100);
  }
  resize(1080, qMax(540, targetHeight));

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(14, 14, 14, 14);
  rootLayout->setSpacing(10);

  auto *header =
      new QLabel(QStringLiteral("Recommendations for ") + m_title + QStringLiteral(":"), this);
  CommonUi::setStyleVariant(header, CommonUi::StyleVariant::Title);
  rootLayout->addWidget(header);

  m_emptyState = new CommonUi::EmptyState(this);
  m_emptyState->setTitle(QStringLiteral("No recommendations found."));
  m_emptyState->hide();
  rootLayout->addWidget(m_emptyState, 1);

  m_scrollArea = new QScrollArea(this);
  CommonUi::setStyleVariant(m_scrollArea, CommonUi::StyleVariant::Panel);
  const int gutter = CommonUi::scalePx(CommonUi::Spacing::Lg);
  m_cardGrid.configure(m_scrollArea, gutter, gutter);
  rootLayout->addWidget(m_scrollArea, 1);

  auto *bottomRow = new QHBoxLayout();
  auto *hintLabel = new QLabel(
      "Double-click recommendation to open (IMDb if in watchlist, else MAL/AniList)", this);
  CommonUi::setStyleVariant(hintLabel, CommonUi::StyleVariant::Hint);
  bottomRow->addWidget(hintLabel);
  bottomRow->addStretch(1);

  m_closeBtn = new QPushButton("Close", this);
  connect(m_closeBtn, &QPushButton::clicked, this, &QDialog::accept);
  bottomRow->addWidget(m_closeBtn);
  rootLayout->addLayout(bottomRow);
}

void RecommendationsDialog::onRecommendationsReady(const QList<AniListRecommendation> &recs) {
  m_recommendations = recs;
  // Keep AniList's ranking inside each group, but show what the user already
  // tracks after the fresh recommendations.
  std::stable_sort(m_recommendations.begin(), m_recommendations.end(),
                   [](const AniListRecommendation &left, const AniListRecommendation &right) {
                     return !left.inWatchlist && right.inWatchlist;
                   });

  m_cardGrid.clear();
  m_cards.clear();

  if (m_recommendations.isEmpty()) {
    m_scrollArea->hide();
    m_emptyState->show();
    return;
  }

  m_emptyState->hide();
  m_scrollArea->show();

  for (const auto &rec : m_recommendations) {
    auto *card = new RecommendationCard(rec, m_cardGrid.container());
    connect(card, &RecommendationCard::activated, this, [](const AniListRecommendation &r) {
      if (!r.targetUrl.isEmpty()) {
        CommonUi::openUrlInBrowser(r.targetUrl);
      }
    });
    connect(card, &RecommendationCard::addRequested, this,
            &RecommendationsDialog::addShowRequested);

    m_cardGrid.addCard(card);
    m_cards.append(card);
    const QPointer<RecommendationCard> cardGuard(card);
    m_cardGrid.requestPoster(m_catalogue, rec.coverImageMediumUrl,
                             [cardGuard](const QPixmap &poster) {
                               if (cardGuard) {
                                 cardGuard->updateCover(poster);
                               }
                             });
  }
}

void RecommendationsDialog::onCoverLoaded(const QString &url, const QPixmap &pixmap) {
  // NetworkImageCache reports the normalized key, which differs from the
  // AniList URL in case (its filenames mix upper- and lower-case letters).
  m_cardGrid.deliverPoster(url, pixmap);
}
