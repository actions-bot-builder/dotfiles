#include "seriesgraph/seriesgraphdialog.h"
#include <common-qt/ui.h>
#include "core/config.h"
#include "core/models.h"
#include "app/styles.h"
#include "catalogue/cataloguecontroller.h"
#include "api/watchlistclient.h"
#include "watchorder/watchordermodels.h"

#include <common-qt/browser_launcher.h>
#include <common-qt/score_badge.h>
#include <common-qt/widgets.h>

#include <QGraphicsBlurEffect>


SeriesGraphDialog::SeriesGraphDialog(const MediaItem &show, QWidget *parent,
                                     WatchlistClient *controller,
                                     SeriesGraphLoader *loader,
                                     CatalogueController *catalogue)
    : QDialog(parent), m_show(show), m_controller(controller), m_loader(loader) {
  setObjectName(QStringLiteral("seriesGraphDialog"));
  setAttribute(Qt::WA_DeleteOnClose);
  if (!m_loader) {
    m_loader = new SeriesGraphLoader(this);
  }
  if (controller) {
    m_loader->setController(controller);
  }
  m_searchLoader = new SeriesGraphLoader(this);
  m_searchLoader->setController(controller);
  m_posterCache = catalogue ? catalogue->artworkCache() : nullptr;
  if (catalogue) {
    connect(catalogue, &CatalogueController::artworkThumbnailLoaded, this,
            &SeriesGraphDialog::applySearchThumbnail);
  }
  // AniList only schedules anime, so other series keep the ratings-only graph.
  // The watch order names the season that is actually airing, which the item's
  // own title does not: "Show" can resolve to a finished first season.
  const bool isAnime = m_show.tags.contains(QStringLiteral("ANIME"), Qt::CaseInsensitive);
  if (isAnime) {
    const quint64 airingId = controller ? controller->airingAnilistIdFor(m_show.id) : 0;
    m_loader->setAnimeContext(m_show.title, airingId);
  } else {
    m_loader->setAnimeContext(QString());
  }
  connect(m_loader, &SeriesGraphLoader::statusChanged, this,
          [this](const QString &status) { m_statusLabel->setText(status); });
  connect(m_loader, &SeriesGraphLoader::showResolved, this, &SeriesGraphDialog::onShowResolved);
  connect(m_loader, &SeriesGraphLoader::seasonsReady, this, &SeriesGraphDialog::onSeasonsReady);
  connect(m_loader, &SeriesGraphLoader::airingScheduleReady, this,
          &SeriesGraphDialog::onAiringScheduleReady);
  connect(m_loader, &SeriesGraphLoader::noMatchFound, this, [this]() {
    if (m_searchEdit->text().trimmed().isEmpty()) {
      // A failed heuristic match is the one case that needs the search field
      // filled in for the user; a successful automatic match leaves it empty.
      const QSignalBlocker blocker(m_searchEdit);
      m_searchEdit->setText(m_show.title);
    }
    // Defer until the dialog has been shown and laid out, so the overlay lands
    // under the search field even when the first reply arrives immediately.
    QTimer::singleShot(0, this, [this]() {
      if (!m_searchEdit->text().trimmed().isEmpty()) {
        showSearchPopover();
      }
    });
  });
  setupUi();
  if (m_show.isUnreleased()) {
    m_statusLabel->setText(QStringLiteral("SeriesGraph is unavailable for unreleased titles."));
  } else {
    startSearch(m_show.title);
  }
  // Application-wide so a click anywhere outside the overlay dismisses it.
  qApp->installEventFilter(this);
}

void SeriesGraphDialog::setupUi() {
  setWindowTitle(QString("%1 — SeriesGraph Episode Ratings").arg(m_show.title));
  resize(1020, 700);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(12, 12, 12, 12);
  rootLayout->setSpacing(8);

  auto *topRow = new QHBoxLayout();
  topRow->setSpacing(8);

  m_titleLabel = new QLabel(m_show.title, this);
  m_titleLabel->setObjectName(QStringLiteral("seriesGraphTitle"));
  CommonUi::setStyleVariant(m_titleLabel, CommonUi::StyleVariant::TitleLarge);
  topRow->addWidget(m_titleLabel);

  m_matchWarningLabel = new QLabel(QStringLiteral("⚠ Not matched"), this);
  m_matchWarningLabel->setObjectName(QStringLiteral("seriesGraphMatchWarning"));
  CommonUi::setTextStyle(m_matchWarningLabel,
                         {CommonUi::ColorRole::Orange, CommonUi::FontScale::Sm, true});
  m_matchWarningLabel->hide();
  topRow->addWidget(m_matchWarningLabel);

  m_statusLabel = new QLabel("Connecting to SeriesGraph API…", this);
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Muted);
  topRow->addWidget(m_statusLabel);

  topRow->addStretch(1);

  m_searchEdit = new QLineEdit(this);
  m_searchEdit->setObjectName(QStringLiteral("seriesGraphSearchEdit"));
  m_searchEdit->setPlaceholderText("Search alternate title on SeriesGraph…");
  m_searchEdit->setFixedWidth(280);
  m_searchEdit->setClearButtonEnabled(true);
  connect(m_searchEdit, &QLineEdit::textChanged, this, [this]() {
    if (m_searchDebounceTimer.isActive()) {
      m_searchDebounceTimer.stop();
    }
    m_searchDebounceTimer.start(500);
  });
  connect(&m_searchDebounceTimer, &QTimer::timeout, this,
          [this]() { showSearchPopover(); });
  m_searchDebounceTimer.setSingleShot(true);
  connect(m_searchEdit, &QLineEdit::returnPressed, this, [this]() {
    m_searchDebounceTimer.stop();
    showSearchPopover();
  });
  topRow->addWidget(m_searchEdit);

  rootLayout->addLayout(topRow);

  m_showSynopsisLabel = new QLabel(this);
  m_showSynopsisLabel->setObjectName(QStringLiteral("seriesGraphShowSynopsis"));
  m_showSynopsisLabel->setTextFormat(Qt::PlainText);
  m_showSynopsisLabel->setWordWrap(true);
  CommonUi::setStyleVariant(m_showSynopsisLabel, CommonUi::StyleVariant::Muted);
  m_showSynopsisLabel->hide();
  rootLayout->addWidget(m_showSynopsisLabel);

  auto *controlRow = new QHBoxLayout();
  controlRow->setSpacing(10);

  auto *filterLabel = new QLabel("Filter Seasons:", this);
  CommonUi::setStyleVariant(filterLabel, CommonUi::StyleVariant::Section);
  controlRow->addWidget(filterLabel);

  m_seasonFilterCombo = new QComboBox(this);
  m_seasonFilterCombo->setObjectName(QStringLiteral("seriesGraphSeasonFilter"));
  m_seasonFilterCombo->setMinimumWidth(180);
  connect(m_seasonFilterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          &SeriesGraphDialog::onSeasonFilterChanged);
  controlRow->addWidget(m_seasonFilterCombo);

  m_transposeBtn = new QPushButton("⇄ Transpose (Seasons as Columns)", this);
  m_transposeBtn->setObjectName(QStringLiteral("seriesGraphTranspose"));
  CommonUi::setStyleVariant(m_transposeBtn, CommonUi::StyleVariant::Accent);
  connect(m_transposeBtn, &QPushButton::clicked, this, &SeriesGraphDialog::toggleTranspose);
  controlRow->addWidget(m_transposeBtn);

  m_webBtn = new QPushButton("Web", this);
  m_webBtn->setObjectName(QStringLiteral("seriesGraphWeb"));
  m_webBtn->setToolTip("Open series page on seriesgraph.com");
  CommonUi::setStyleVariant(m_webBtn, CommonUi::StyleVariant::DarkGreen);
  connect(m_webBtn, &QPushButton::clicked, this, &SeriesGraphDialog::openOnSeriesGraphWeb);
  controlRow->addWidget(m_webBtn);

  controlRow->addStretch(1);

  auto *legendContainer = new QWidget(this);
  auto *legendLayout = new QHBoxLayout(legendContainer);
  legendLayout->setContentsMargins(0, 0, 0, 0);
  legendLayout->setSpacing(6);

  const struct {
    QString label;
    double score;
  } legendItems[] = {{"< 6.5", 6.0}, {"7.5", 7.5}, {"8.0", 8.0}, {"9.0", 9.0}, {"> 9.0", 9.5}};

  for (const auto &item : legendItems) {
    auto *pill = new CommonUi::ScoreBadge(legendContainer);
    pill->setScore(item.score, QStringLiteral(" %1 ").arg(item.label));
    legendLayout->addWidget(pill);
  }
  controlRow->addWidget(legendContainer);

  rootLayout->addLayout(controlRow);

  m_scrollArea = new QScrollArea(this);
  m_scrollArea->setWidgetResizable(true);
  CommonUi::setStyleVariant(m_scrollArea, CommonUi::StyleVariant::Panel);

  m_graphView = new CommonUi::HeatmapGridWidget(m_scrollArea);
  m_graphView->setFocusPolicy(Qt::StrongFocus);
  connect(m_graphView, &CommonUi::HeatmapGridWidget::cellClicked, this,
          [this](int episodeRow, int seasonColumn, double, const QVariant &) {
            const auto episode = seriesGraphEpisodeAt(
                m_seasons, static_cast<quint32>(m_seasonFilterCombo->currentData().toInt()),
                episodeRow, seasonColumn);
            if (episode.has_value()) {
              onEpisodeSelected(episode.value());
            }
          });
  connect(m_graphView, &CommonUi::HeatmapGridWidget::cellDoubleClicked, this,
          [this](int episodeRow, int seasonColumn, double, const QVariant &) {
            const auto episode = seriesGraphEpisodeAt(
                m_seasons, static_cast<quint32>(m_seasonFilterCombo->currentData().toInt()),
                episodeRow, seasonColumn);
            if (episode.has_value()) {
              onEpisodeActivated(episode.value());
            }
          });

  m_scrollArea->setWidget(m_graphView);
  rootLayout->addWidget(m_scrollArea, 1);

  m_episodeDetailBox = new QWidget(this);
  CommonUi::setStyleVariant(m_episodeDetailBox, CommonUi::StyleVariant::Panel);
  auto *detailLayout = new QVBoxLayout(m_episodeDetailBox);
  detailLayout->setContentsMargins(8, 6, 8, 6);
  detailLayout->setSpacing(4);

  auto *detailHeaderRow = new QHBoxLayout();
  m_episodeDetailTitle =
      new QLabel("Click any episode cell to view details & synopsis", m_episodeDetailBox);
  CommonUi::setStyleVariant(m_episodeDetailTitle, CommonUi::StyleVariant::CardTitle);
  // The row names whatever episode was clicked last. A label's minimum size is
  // its text, so without this every click on a longer title widened the whole
  // dialog and nothing could shrink it back.
  m_episodeDetailTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_episodeDetailTitle->setMinimumWidth(0);
  detailHeaderRow->addWidget(m_episodeDetailTitle, 1);

  m_openImdbEpisodeBtn = new QPushButton("Open Episode on IMDb", m_episodeDetailBox);
  m_openImdbEpisodeBtn->setEnabled(false);
  CommonUi::setStyleVariant(m_openImdbEpisodeBtn, CommonUi::StyleVariant::Gold);
  connect(m_openImdbEpisodeBtn, &QPushButton::clicked, this, [this]() {
    if (!m_currentSelectedEpisode.tconst.isEmpty()) {
      CommonUi::openUrlInBrowser(MediaItem::providerUrlForId(m_currentSelectedEpisode.tconst));
    }
  });
  detailHeaderRow->addWidget(m_openImdbEpisodeBtn);
  detailLayout->addLayout(detailHeaderRow);

  m_episodeDetailOverview = new QPlainTextEdit(m_episodeDetailBox);
  m_episodeDetailOverview->setReadOnly(true);
  m_episodeDetailOverview->setMaximumHeight(54);
  CommonUi::makeFlat(m_episodeDetailOverview);
  CommonUi::setTextStyle(m_episodeDetailOverview,
                         {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs, false});

  m_overviewBlur = new QGraphicsBlurEffect(this);
  m_overviewBlur->setBlurRadius(8);
  m_overviewBlur->setEnabled(false);
  m_episodeDetailOverview->setGraphicsEffect(m_overviewBlur);
  m_episodeDetailOverview->installEventFilter(this);
  m_episodeDetailOverview->viewport()->installEventFilter(this);

  detailLayout->addWidget(m_episodeDetailOverview);

  rootLayout->addWidget(m_episodeDetailBox);

  auto *bottomRow = new QHBoxLayout();

  m_defaultSeriesGraphBtn = new CommonUi::ConfirmButton(
      "Make default seriesgraph",
      "Confirm: set as default",
      3000,
      this
  );
  m_defaultSeriesGraphBtn->setObjectName(QStringLiteral("seriesGraphMakeDefault"));
  m_defaultSeriesGraphBtn->setToolTip("Save this SeriesGraph show as the default for this title");
  CommonUi::setStyleVariant(m_defaultSeriesGraphBtn, CommonUi::StyleVariant::Accent);
  connect(m_defaultSeriesGraphBtn, &CommonUi::ConfirmButton::confirmedWithContext, this,
          &SeriesGraphDialog::onDefaultSeriesGraphConfirmed);
  bottomRow->addWidget(m_defaultSeriesGraphBtn);

  bottomRow->addStretch(1);

  auto *closeBtn = new QPushButton("Close", this);
  closeBtn->setObjectName(QStringLiteral("seriesGraphClose"));
  connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);
  bottomRow->addWidget(closeBtn);
  rootLayout->addLayout(bottomRow);

  initSearchPopover();
}

SeriesGraphDialog::~SeriesGraphDialog() {
  m_searchDebounceTimer.stop();
  // Children are deleted with the dialog; just dismiss the overlay so no
  // pending show() races the teardown.
  if (m_searchPopover) {
    m_searchPopover->hide();
  }
  m_searchPicker = nullptr;
  m_posterCache = nullptr;
  m_searchPopover = nullptr;
}

void SeriesGraphDialog::openOnSeriesGraphWeb() {
  if (m_loader->showId() > 0) {
    CommonUi::openUrlInBrowser(QString("https://seriesgraph.com/show/%1").arg(m_loader->showId()));
  } else {
    CommonUi::openUrlInBrowser(QString("https://seriesgraph.com/search?query=%1")
                       .arg(QString::fromUtf8(QUrl::toPercentEncoding(m_show.title))));
  }
}
