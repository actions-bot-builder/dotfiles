#include "catalogue/relatedtitlesdialog.h"

#include "core/styles.h"
#include "catalogue/cataloguecontroller.h"

#include <common-qt/core.h>
#include <common-qt/icons.h>
#include <common-qt/media_header_panel.h>
#include <common-qt/score_badge.h>
#include <common-qt/small_button.h>
#include <common-qt/text_utils.h>
#include <common-qt/theme.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QButtonGroup>
#include <QApplication>
#include <QHBoxLayout>
#include <QMargins>
#include <QMouseEvent>
#include <QPointer>
#include <QScreen>

namespace {

int relatedTitlesInitialHeight(QWidget *parent) {
  const QWidget *mainWindow = parent ? parent->window() : QApplication::activeWindow();
  int referenceHeight = mainWindow ? mainWindow->height() : 0;
  if (referenceHeight <= 0) {
    if (QScreen *screen = QApplication::primaryScreen()) {
      referenceHeight = screen->availableGeometry().height();
    }
  }
  if (referenceHeight <= 0) {
    referenceHeight = 900;
  }
  return referenceHeight * 4 / 5;
}

QString relationDisplayName(const QString &relation) {
  const QString normalized = relation.trimmed().toLower();
  if (normalized == QLatin1String("spinoff")) {
    return QStringLiteral("SPIN-OFF");
  }
  return normalized.toUpper();
}

struct RelationBadge {
  CommonUi::ColorRole background;
  CommonUi::ColorRole ink;
};

RelationBadge relationBadge(const QString &relation) {
  RelationBadge badge{CommonUi::ColorRole::Violet, CommonUi::ColorRole::PrimaryText};
  const QString normalized = relation.trimmed().toLower();
  if (normalized == QLatin1String("prequel")) {
    badge = {CommonUi::ColorRole::Success, CommonUi::ColorRole::TextOnAccent};
  } else if (normalized == QLatin1String("sequel")) {
    badge = {CommonUi::ColorRole::Accent, CommonUi::ColorRole::TextOnAccent};
  } else if (normalized == QLatin1String("franchise")) {
    badge = {CommonUi::ColorRole::Warning, CommonUi::ColorRole::TextOnAccent};
  }
  return badge;
}

QString relatedTypeDisplayName(const QString &type) {
  const QString normalized = type.trimmed().toLower();
  if (normalized == QLatin1String("movie")) {
    return QStringLiteral("Movie");
  }
  if (normalized == QLatin1String("tv")) {
    return QStringLiteral("TV");
  }
  if (normalized == QLatin1String("game")) {
    return QStringLiteral("Game");
  }
  if (normalized == QLatin1String("short")) {
    return QStringLiteral("Short");
  }
  if (normalized == QLatin1String("video")) {
    return QStringLiteral("Video");
  }
  return QString();
}

/// The IMDb score as "9.3 (13K)"; only the score when OMDb has no vote count.
QString relatedRatingText(const RelatedTitle &title) {
  if (title.imdbRating <= 0.0) {
    return QString();
  }
  if (title.imdbVotes <= 0) {
    return QString::number(title.imdbRating, 'f', 1);
  }
  return QStringLiteral("%1 (%2)")
      .arg(QString::number(title.imdbRating, 'f', 1),
           CommonUi::Text::compactCount(title.imdbVotes));
}

QString relatedWatchlistStatus(const MediaItem &item) {
  if (item.isCompleted()) {
    return QStringLiteral("Watched");
  }
  if (item.isBacklog) {
    return QStringLiteral("Backlog");
  }
  if (item.isTV() && item.hasWatchedUnits()) {
    return QStringLiteral("Watching S%1").arg(item.progress.value());
  }
  if (!item.isTV() && item.hasPlaybackHistory()) {
    return QStringLiteral("Watching");
  }
  return QStringLiteral("Tracked");
}

CommonUi::ColorRole relatedWatchlistStatusRole(const MediaItem &item) {
  if (item.isCompleted()) {
    return CommonUi::ColorRole::SuccessText;
  }
  if (item.isBacklog) {
    return CommonUi::ColorRole::WarningText;
  }
  if (item.isTV() ? item.hasWatchedUnits() : item.hasPlaybackHistory()) {
    return CommonUi::ColorRole::Accent;
  }
  return CommonUi::ColorRole::DimText;
}

} // namespace

RelatedTitleCard::RelatedTitleCard(const RelatedTitle &title,
                                   std::optional<WatchlistStatus> watchlistStatus,
                                   QWidget *parent)
    : CommonUi::MediaCard(QMargins(8, 8, 8, 10), 8, QStringLiteral("[No artwork]"), parent),
      m_title(title), m_inWatchlist(watchlistStatus.has_value()) {
  buildBody(watchlistStatus ? &*watchlistStatus : nullptr);
}

RelatedTitleCard::RelatedTitleCard(const RelatedTitle &title, const MediaItem *watchlistMatch,
                                   QWidget *parent)
    : CommonUi::MediaCard(QMargins(8, 8, 8, 10), 8, QStringLiteral("[No artwork]"), parent),
      m_title(title), m_inWatchlist(watchlistMatch != nullptr) {
  WatchlistStatus status;
  if (watchlistMatch) {
    status.text = relatedWatchlistStatus(*watchlistMatch);
    status.role = relatedWatchlistStatusRole(*watchlistMatch);
  }
  buildBody(watchlistMatch ? &status : nullptr);
}

void RelatedTitleCard::buildBody(const WatchlistStatus *watchlistStatus) {
  QVBoxLayout *layout = contentLayout();

  m_relationLabel = new QLabel(relationDisplayName(m_title.relation), this);
  m_relationLabel->setObjectName(QStringLiteral("relatedRelationBadge"));
  m_relationLabel->setAlignment(Qt::AlignCenter);
  const RelationBadge badge = relationBadge(m_title.relation);
  CommonUi::setInstanceColors(m_relationLabel, CommonUi::themeColor(badge.background), QColor(),
                              CommonUi::themeColor(badge.ink));
  CommonUi::setInstanceRadius(m_relationLabel,
                              std::max(0, CommonUi::currentThemeConfig().cornerRadiusPx - 1));
  CommonUi::setTextStyle(m_relationLabel,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xs, true});
  m_relationLabel->setContentsMargins(CommonUi::scalePx(8), CommonUi::scalePx(2),
                                      CommonUi::scalePx(8), CommonUi::scalePx(2));
  layout->addWidget(m_relationLabel, 0, Qt::AlignHCenter);

  auto *titleLabel = new QLabel(m_title.title, this);
  titleLabel->setWordWrap(true);
  titleLabel->setAlignment(Qt::AlignCenter);
  titleLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  setTextStyle(titleLabel, TextStyles::Title);
  layout->addWidget(titleLabel);

  QStringList metaParts;
  if (m_title.year > 0) {
    metaParts.append(QString::number(m_title.year));
  }
  if (const QString type = relatedTypeDisplayName(m_title.type); !type.isEmpty()) {
    metaParts.append(type);
  }
  const QString rating = relatedRatingText(m_title);
  if (!metaParts.isEmpty() || !rating.isEmpty()) {
    auto *metaRow = new QHBoxLayout();
    metaRow->setContentsMargins(0, 0, 0, 0);
    metaRow->setSpacing(6);
    metaRow->setAlignment(Qt::AlignCenter);
    if (!metaParts.isEmpty()) {
      auto *metaLabel = new QLabel(metaParts.join(QStringLiteral("  •  ")), this);
      metaLabel->setObjectName(QStringLiteral("relatedMetaLabel"));
      metaLabel->setAlignment(Qt::AlignCenter);
      CommonUi::setStyleVariant(metaLabel, CommonUi::StyleVariant::Hint);
      metaRow->addWidget(metaLabel, 0, Qt::AlignVCenter);
    }
    if (!rating.isEmpty()) {
      auto *scoreBadge = new CommonUi::ScoreBadge(this);
      scoreBadge->setScore(m_title.imdbRating, rating);
      scoreBadge->setObjectName(QStringLiteral("relatedScoreLabel"));
      metaRow->addWidget(scoreBadge, 0, Qt::AlignVCenter);
    }
    layout->addLayout(metaRow);
  }

  if (watchlistStatus) {
    m_statusLabel = new QLabel(watchlistStatus->text, this);
    m_statusLabel->setObjectName(QStringLiteral("relatedStatusLabel"));
    m_statusLabel->setAlignment(Qt::AlignCenter);
    CommonUi::setTextStyle(m_statusLabel,
                           {watchlistStatus->role, CommonUi::FontScale::Xs, true});
    layout->addWidget(m_statusLabel);
  }

  // Extra height goes above the button so every card in a row keeps it at the
  // bottom edge.
  layout->addStretch(1);

  if (m_inWatchlist) {
    m_primaryBtn = new CommonUi::SmallButton(QStringLiteral("Go to title"), this);
    m_primaryBtn->setObjectName(QStringLiteral("relatedGoBtn"));
    CommonUi::setStyleVariant(m_primaryBtn, CommonUi::StyleVariant::Accent);
  } else {
    m_primaryBtn =
        new CommonUi::SmallButton(CommonUi::Icons::plus(), QStringLiteral("Add to Watchlist"), this);
    m_primaryBtn->setObjectName(QStringLiteral("relatedAddBtn"));
    CommonUi::setStyleVariant(m_primaryBtn, CommonUi::StyleVariant::Success);
  }
  connect(m_primaryBtn, &QPushButton::clicked, this, [this]() {
    if (m_inWatchlist) {
      emit openRequested(m_title.id);
    } else {
      emit addRequested(m_title);
    }
  });
  layout->addWidget(m_primaryBtn, 0, Qt::AlignHCenter);
}

void RelatedTitleCard::updatePoster(const QPixmap &poster) {
  setPoster(poster);
}

void RelatedTitleCard::mouseDoubleClickEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton) {
    if (m_inWatchlist) {
      emit openRequested(m_title.id);
    } else {
      emit addRequested(m_title);
    }
  }
  QFrame::mouseDoubleClickEvent(event);
}

RelatedTitlesDialog::RelatedTitlesDialog(const MediaItem &currentItem,
                                         const QList<MediaItem> &watchlist,
                                         CatalogueController *catalogue, QWidget *parent)
    : QDialog(parent), m_itemId(currentItem.id), m_itemTitle(currentItem.title),
      m_catalogue(catalogue) {
  // Keep only the status each related card needs; copying the entire watchlist
  // kept every title's strings alive for the lifetime of the dialog.
  for (const MediaItem &item : watchlist) {
    const QString key = item.id.toLower();
    if (!key.isEmpty() && !m_watchlistStatuses.contains(key)) {
      m_watchlistStatuses.insert(
          key, {relatedWatchlistStatus(item), relatedWatchlistStatusRole(item)});
    }
  }
  setAttribute(Qt::WA_DeleteOnClose);
  if (m_catalogue) {
    connect(m_catalogue, &CatalogueController::artworkLoaded, this,
            &RelatedTitlesDialog::onPosterLoaded);
  }

  setMinimumWidth(1080);
  setupUi();
  resize(1080, relatedTitlesInitialHeight(parent));
  if (!m_catalogue || !m_catalogue->hasClient() || m_itemId.isEmpty()) {
    onRelatedReady(true, {});
    return;
  }
  // Paint the session's answer while the daemon answers again.
  const QList<RelatedTitle> cached = m_catalogue->cachedRelatedTitles(m_itemId);
  if (!cached.isEmpty()) {
    setRelatedTitles(cached);
  }
  QPointer<RelatedTitlesDialog> guard(this);
  m_catalogue->fetchRelatedTitles(
      m_itemId,
      [guard](bool success, const QList<RelatedTitle> &results, const CommonUi::ApiErrorInfo &) {
        if (guard) {
          guard->onRelatedReady(success, results);
        }
      });
}

void RelatedTitlesDialog::setupUi() {
  setWindowTitle(QStringLiteral("Related Titles — ") + m_itemTitle);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(14, 14, 14, 14);
  rootLayout->setSpacing(10);

  auto *header = new QLabel(QStringLiteral("Related titles for ") + m_itemTitle + QStringLiteral(":"),
                            this);
  CommonUi::setStyleVariant(header, CommonUi::StyleVariant::Title);
  rootLayout->addWidget(header);

  m_statusLabel = new QLabel(QStringLiteral("Loading related titles…"), this);
  m_statusLabel->setObjectName(QStringLiteral("relatedDialogStatus"));
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Hint);
  rootLayout->addWidget(m_statusLabel);

  m_filterBar = new QWidget(this);
  auto *filterLayout = new QHBoxLayout(m_filterBar);
  filterLayout->setContentsMargins(0, 0, 0, 0);
  filterLayout->setSpacing(6);
  auto *group = new QButtonGroup(m_filterBar);
  group->setExclusive(true);

  struct FilterSpec {
    const char *label;
    const char *objectName;
    Filter filter;
  };
  const FilterSpec filters[] = {
      {"All", "relatedFilterAll", Filter::All},
      {"Prequels / Sequels", "relatedFilterStory", Filter::Story},
      {"Spin-offs", "relatedFilterSpinoffs", Filter::Spinoffs},
      {"Universe", "relatedFilterUniverse", Filter::Universe},
  };
  for (const FilterSpec &spec : filters) {
    auto *button = new CommonUi::SmallButton(QString::fromUtf8(spec.label), m_filterBar);
    button->setObjectName(QString::fromUtf8(spec.objectName));
    button->setCheckable(true);
    button->setChecked(spec.filter == Filter::All);
    group->addButton(button);
    filterLayout->addWidget(button);
    connect(button, &QPushButton::clicked, this,
            [this, filter = spec.filter]() { applyFilter(filter); });
  }
  filterLayout->addStretch(1);
  m_filterBar->hide();
  rootLayout->addWidget(m_filterBar);

  m_emptyState = new CommonUi::EmptyState(this);
  m_emptyState->setIcon(CommonUi::Icons::link());
  m_emptyState->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  m_emptyState->hide();
  rootLayout->addWidget(m_emptyState, 1);

  m_scrollArea = new QScrollArea(this);
  m_scrollArea->setObjectName(QStringLiteral("relatedTitlesScroll"));
  m_scrollArea->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  CommonUi::setStyleVariant(m_scrollArea, CommonUi::StyleVariant::Panel);
  m_scrollArea->hide();
  m_cardGrid.configure(m_scrollArea, 8, 10);
  rootLayout->addWidget(m_scrollArea, 1);

  auto *bottomRow = new QHBoxLayout();
  auto *hintLabel = new QLabel(
      QStringLiteral("Double-click a title to add it or reveal it in the watchlist."), this);
  CommonUi::setStyleVariant(hintLabel, CommonUi::StyleVariant::Hint);
  bottomRow->addWidget(hintLabel);
  bottomRow->addStretch(1);

  auto *closeBtn = new QPushButton(QStringLiteral("Close"), this);
  connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
  bottomRow->addWidget(closeBtn);
  rootLayout->addLayout(bottomRow);
}

void RelatedTitlesDialog::onRelatedReady(bool success, const QList<RelatedTitle> &results) {
  m_statusLabel->hide();
  if (!success && !m_results.isEmpty()) {
    // An unreachable daemon must not wipe the rows already on screen.
    return;
  }
  if (!success) {
    m_filterBar->hide();
    m_scrollArea->hide();
    m_emptyState->setTitle(QStringLiteral("Could not load related titles."));
    m_emptyState->setMessage(QStringLiteral(
        "Could not load related titles from the watchlist daemon. Try again later."));
    m_emptyState->show();
    return;
  }
  setRelatedTitles(results);
}

void RelatedTitlesDialog::setRelatedTitles(const QList<RelatedTitle> &results) {
  m_results = results;
  m_statusLabel->hide();
  if (m_results.isEmpty()) {
    m_filterBar->hide();
    m_scrollArea->hide();
    m_emptyState->setTitle(QStringLiteral("No related titles found."));
    m_emptyState->setMessage(QStringLiteral(
        "No prequels, sequels, spin-offs or franchise titles are available for this one."));
    m_emptyState->show();
    return;
  }
  m_filterBar->show();
  rebuildCards();
}

void RelatedTitlesDialog::applyFilter(Filter filter) {
  m_filter = filter;
  if (!m_results.isEmpty()) {
    rebuildCards();
  }
}

bool RelatedTitlesDialog::matchesFilter(const RelatedTitle &title) const {
  switch (m_filter) {
  case Filter::All:
    return true;
  case Filter::Story:
    return title.isPrequel() || title.isSequel();
  case Filter::Spinoffs:
    return title.isSpinoff();
  case Filter::Universe:
    return title.isFranchise();
  }
  return true;
}

void RelatedTitlesDialog::rebuildCards() {
  m_cardGrid.clear();
  m_cards.clear();

  QList<RelatedTitle> filtered;
  for (const RelatedTitle &title : m_results) {
    if (matchesFilter(title)) {
      filtered.append(title);
    }
  }

  if (filtered.isEmpty()) {
    m_scrollArea->hide();
    m_emptyState->setTitle(QStringLiteral("No related titles in this filter."));
    m_emptyState->clearAction();
    m_emptyState->setMessage(QStringLiteral("Switch back to All to see every relation."));
    m_emptyState->show();
    return;
  }

  m_emptyState->hide();
  m_scrollArea->show();

  for (int i = 0; i < filtered.size(); ++i) {
    const RelatedTitle &title = filtered[i];
    const auto status = m_watchlistStatuses.constFind(title.id.toLower());
    const std::optional<RelatedTitleCard::WatchlistStatus> watchlistStatus =
        status == m_watchlistStatuses.cend()
            ? std::nullopt
            : std::optional<RelatedTitleCard::WatchlistStatus>(status.value());
    auto *card = new RelatedTitleCard(title, watchlistStatus, m_cardGrid.container());
    connect(card, &RelatedTitleCard::addRequested, this,
            [this](const RelatedTitle &related) {
              emit addTitleRequested(related.id, related.title, related.type);
            });
    connect(card, &RelatedTitleCard::openRequested, this,
            &RelatedTitlesDialog::viewWatchlistItemRequested);

    m_cardGrid.addCard(card);
    m_cards.append(card);
    const QPointer<RelatedTitleCard> cardGuard(card);
    m_cardGrid.requestPoster(m_catalogue, title.posterUrl,
                             [cardGuard](const QPixmap &poster) {
                               if (cardGuard) {
                                 cardGuard->updatePoster(poster);
                               }
                             });
  }
}

void RelatedTitlesDialog::onPosterLoaded(const QString &url, const QPixmap &pixmap) {
  m_cardGrid.deliverPoster(url, pixmap);
}
