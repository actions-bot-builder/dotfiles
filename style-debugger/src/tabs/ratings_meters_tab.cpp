#include "tabs/ratings_meters_tab.h"

#include <common-qt/media_card.h>
#include <common-qt/meter_bar.h>
#include <common-qt/score_badge.h>
#include <common-qt/theme.h>

#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QVBoxLayout>

#include <utility>

namespace {

QGroupBox *section(const QString &title, QWidget *body, QWidget *parent) {
  auto *box = new QGroupBox(title, parent);
  auto *layout = new QVBoxLayout(box);
  layout->addWidget(body);
  return box;
}

} // namespace

RatingsMetersTab::RatingsMetersTab(QWidget *parent) : QWidget(parent) {
  setupUi();
}

void RatingsMetersTab::setupUi() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(8);

  auto *badgesBody = new QWidget(this);
  auto *badgesRow = new QHBoxLayout(badgesBody);
  for (const auto &[score, text] :
       {std::pair{2.4, QStringLiteral("2.4")}, std::pair{6.8, QStringLiteral("6.8")},
        std::pair{8.2, QStringLiteral("8.2")}, std::pair{9.4, QStringLiteral("9.4")},
        std::pair{10.0, QStringLiteral("10")}}) {
    auto *badge = new CommonUi::ScoreBadge(badgesBody);
    badge->setScore(score, text);
    badgesRow->addWidget(badge, 0, Qt::AlignVCenter);
  }
  auto *imdb = new CommonUi::ScoreBadge(badgesBody);
  imdb->setScore(8.7, QStringLiteral("IMDB: 8.7"));
  badgesRow->addWidget(imdb, 0, Qt::AlignVCenter);
  badgesRow->addStretch(1);
  layout->addWidget(section(QStringLiteral("Score badges"), badgesBody, this));

  auto *formattedBody = new QWidget(this);
  auto *formattedRow = new QHBoxLayout(formattedBody);
  auto *imdbBadge = new CommonUi::ScoreBadge(formattedBody);
  imdbBadge->setScore(8.7, QStringLiteral("IMDB: 8.7 (1M)"));
  formattedRow->addWidget(imdbBadge, 0, Qt::AlignVCenter);
  auto *aniListBadge = new CommonUi::ScoreBadge(formattedBody);
  aniListBadge->setScore(8.2, QStringLiteral("ANILIST: 8.2 S2 (4K)"));
  formattedRow->addWidget(aniListBadge, 0, Qt::AlignVCenter);
  auto *unknownSeason = new CommonUi::ScoreBadge(formattedBody);
  unknownSeason->setScore(7.4, QStringLiteral("ANILIST: 7.4 S? (1K)"));
  formattedRow->addWidget(unknownSeason, 0, Qt::AlignVCenter);
  auto *loading = new CommonUi::ScoreBadge(formattedBody);
  loading->setScore(0.0, QStringLiteral("IMDB: Loading…"));
  formattedRow->addWidget(loading, 0, Qt::AlignVCenter);
  formattedRow->addStretch(1);
  layout->addWidget(section(QStringLiteral("Formatted scores"), formattedBody, this));

  auto *metersBody = new QWidget(this);
  auto *metersColumn = new QVBoxLayout(metersBody);
  for (const auto &[value, caption] :
       {std::pair{0, QStringLiteral("0%")}, std::pair{35, QStringLiteral("35%")},
        std::pair{100, QStringLiteral("100%")}}) {
    auto *meter = new CommonUi::MeterBar(metersBody);
    meter->setRange(0, 100);
    meter->setValue(value);
    meter->setCaption(caption);
    metersColumn->addWidget(meter);
  }
  auto *warning = new CommonUi::MeterBar(metersBody);
  warning->setRange(0, 100);
  warning->setValue(82);
  warning->setCaption(QStringLiteral("Disk 82%"));
  warning->setFillRole(CommonUi::ColorRole::Warning);
  metersColumn->addWidget(warning);
  layout->addWidget(section(QStringLiteral("Meters"), metersBody, this));

  auto *cardsBody = new QWidget(this);
  auto *cardsRow = new QHBoxLayout(cardsBody);
  for (const auto &[title, subtitle] :
       {std::pair{QStringLiteral("Example Movie A"), QStringLiteral("Movie · 2020")},
        std::pair{QStringLiteral("Example Series A"), QStringLiteral("TV · Season 2")}}) {
    auto *card = new CommonUi::MediaCard(cardsBody);
    card->setFixedWidth(210);
    QPixmap poster(188, 266);
    poster.fill(CommonUi::themeColor(CommonUi::ColorRole::Accent));
    card->setPoster(poster);

    auto *titleLabel = new QLabel(title, card);
    titleLabel->setAlignment(Qt::AlignCenter);
    CommonUi::setStyleVariant(titleLabel, CommonUi::StyleVariant::CardTitle);
    card->contentLayout()->addWidget(titleLabel);

    auto *subtitleLabel = new QLabel(subtitle, card);
    subtitleLabel->setAlignment(Qt::AlignCenter);
    CommonUi::setStyleVariant(subtitleLabel, CommonUi::StyleVariant::Hint);
    card->contentLayout()->addWidget(subtitleLabel);

    cardsRow->addWidget(card, 0, Qt::AlignTop);
  }
  cardsRow->addStretch(1);
  layout->addWidget(section(QStringLiteral("Media cards"), cardsBody, this));

  layout->addStretch(1);
}
