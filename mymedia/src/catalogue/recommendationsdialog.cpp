#include "catalogue/recommendationsdialog.h"
#include <common-qt/core.h>
#include <common-qt/ui.h>
#include "core/styles.h"
#include "watchlist/watchlistclient.h"
#include <common-qt/media_header_panel.h>
#include <common-qt/color_utils.h>
#include <common-qt/score_badge.h>

#include <common-qt/widgets.h>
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
                         QStringLiteral("%1% rating").arg(m_rec.averageScore));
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
    CommonUi::setStyleVariant(addBtn, CommonUi::StyleVariant::Success);
    const QColor ink = CommonUi::ColorUtils::accessibleTextColor(
        CommonUi::themeColor(CommonUi::ColorRole::Success));
    CommonUi::setInstanceColors(addBtn, QColor(), QColor(), ink);
    connect(addBtn, &QPushButton::clicked, this,
            [this]() { emit addRequested(m_displayTitle, m_rec.format); });
  }
  btnRow->addWidget(addBtn);

  auto *imdbBtn = new CommonUi::SmallButton(QStringLiteral("IMDb"), this);
  imdbBtn->setObjectName(QStringLiteral("recImdbBtn"));
  CommonUi::setStyleVariant(imdbBtn, CommonUi::StyleVariant::Warning);
  const QColor imdbInk = CommonUi::ColorUtils::accessibleTextColor(
      CommonUi::themeColor(CommonUi::ColorRole::Warning));
  CommonUi::setInstanceColors(imdbBtn, QColor(), QColor(), imdbInk);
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
    scrim.setAlpha(70);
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

RecommendationsDialog::RecommendationsDialog(const QString &title, WatchlistClient *client,
                                             qint64 anilistId, QWidget *parent)
    : QDialog(parent), m_title(title), m_client(client) {
  setAttribute(Qt::WA_DeleteOnClose);
  m_coverCache.setMaxImageWidth(188);
  m_coverCache.setMemoryBudget(8LL * 1024 * 1024);
  m_coverCache.setImageLoadedHandler(
      [this](const QString &url, const QPixmap &pixmap) { onCoverLoaded(url, pixmap); });

  setupUi();
  if (m_client) {
    QPointer<RecommendationsDialog> guard(this);
    m_client->fetchRecommendations(m_title, anilistId,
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
  resize(1080, 1040);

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
  m_scrollArea->setWidgetResizable(true);
  CommonUi::setStyleVariant(m_scrollArea, CommonUi::StyleVariant::Panel);

  m_gridContainer = new QWidget(m_scrollArea);
  m_gridLayout = new QGridLayout(m_gridContainer);
  m_gridLayout->setAlignment(Qt::AlignTop);
  const int gutter = CommonUi::scalePx(CommonUi::Spacing::Lg);
  m_gridLayout->setContentsMargins(gutter, gutter, gutter, gutter);
  m_gridLayout->setSpacing(gutter);
  m_gridLayout->setColumnStretch(0, 1);
  m_gridLayout->setColumnStretch(1, 1);
  m_gridLayout->setColumnStretch(2, 1);
  m_gridLayout->setColumnStretch(3, 1);

  m_scrollArea->setWidget(m_gridContainer);
  CommonUi::makeFlat(m_gridContainer);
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

  QLayoutItem *child;
  while ((child = m_gridLayout->takeAt(0)) != nullptr) {
    if (child->widget()) {
      child->widget()->deleteLater();
    }
    delete child;
  }
  m_cards.clear();

  if (m_recommendations.isEmpty()) {
    m_scrollArea->hide();
    m_emptyState->show();
    return;
  }

  m_emptyState->hide();
  m_scrollArea->show();

  for (int i = 0; i < m_recommendations.size(); ++i) {
    const auto &rec = m_recommendations[i];
    auto *card = new RecommendationCard(rec, m_gridContainer);
    connect(card, &RecommendationCard::activated, this, [](const AniListRecommendation &r) {
      if (!r.targetUrl.isEmpty()) {
        CommonUi::openUrlInBrowser(r.targetUrl);
      }
    });
    connect(card, &RecommendationCard::addRequested, this,
            &RecommendationsDialog::addShowRequested);

    const int row = i / 4;
    const int col = i % 4;
    m_gridLayout->addWidget(card, row, col);
    m_cards.append(card);

    if (!rec.coverImageMediumUrl.isEmpty()) {
      const QPixmap pm = m_coverCache.cachedOrRequest(QUrl(rec.coverImageMediumUrl),
                                                       rec.coverImageMediumUrl, false);
      if (!pm.isNull()) {
        card->updateCover(pm);
      }
    }
  }
}

void RecommendationsDialog::onCoverLoaded(const QString &url, const QPixmap &pixmap) {
  // NetworkImageCache reports the normalized key, which differs from the
  // AniList URL in case (its filenames mix upper- and lower-case letters).
  const QString key = CommonUi::NetworkImageCache::normalizeKey(url);
  for (auto *card : m_cards) {
    if (card && CommonUi::NetworkImageCache::normalizeKey(
                    card->recommendation().coverImageMediumUrl) == key) {
      card->updateCover(pixmap);
    }
  }
}
