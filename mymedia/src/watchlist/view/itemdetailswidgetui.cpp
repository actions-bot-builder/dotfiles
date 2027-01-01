#include "watchlist/view/itemdetailswidget.h"
#include "watchlist/view/itemdetailswidgetinternal.h"
#include "api/watchlistclient.h"
#include "watchlist/controller/itemdetailspresenter.h"
#include <common-qt/score_badge.h>
#include <common-qt/date_utils.h>

#include "watchorder/watchordermodels.h"
#include "watchorder/inlinewatchorderwidget.h"
#include "media/playback/foldermanager.h"
#include "media/playback/playbackresolver.h"
#include "seriesgraph/seriesgraphpanel.h"
#include <common-qt/perf_timer.h>
#include "app/styles.h"
#include "watchlist/model/watchlistmodel.h"
#include <common-qt/async_video_frame_extractor.h>
#include <common-qt/hover_action_controller.h>
#include <common-qt/proxy_style.h>

#include <QApplication>
#include <QFileInfo>
#include <common-qt/small_button.h>
#include <common-qt/splitter.h>
#include <common-qt/text_popover.h>
#include <common-qt/ui.h>

#include <common-qt/widgets.h>
#include <QAction>
#include <QMenu>
#include <QSplitter>
#include <qnamespace.h>

#include <optional>

using namespace ItemDetails;


void ItemDetailsWidget::setupUi() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 0, 0, 0);
  layout->setSpacing(0);
  const auto forwardContextMenu = [this](QWidget *widget) {
    widget->setContextMenuPolicy(Qt::NoContextMenu);
    widget->setProperty("detailsForwardContextMenu", true);
    widget->installEventFilter(this);
  };
  auto *splitter = new CommonUi::GripSplitter(Qt::Vertical, this);
  splitter->setObjectName(QStringLiteral("watchlistDetailsSplitter"));
  forwardContextMenu(splitter);

  auto *upper = new QWidget(splitter);
  forwardContextMenu(upper);
  auto *upperLayout = new QVBoxLayout(upper);
  upperLayout->setContentsMargins(0, 0, 0, 6);
  upperLayout->setSpacing(6);
  setupPosterRow(upperLayout);

  auto *lower = new QWidget(splitter);
  forwardContextMenu(lower);
  auto *lowerLayout = new QVBoxLayout(lower);
  lowerLayout->setContentsMargins(0, 6, 0, 0);
  lowerLayout->setSpacing(6);
  setupTitleRow(lowerLayout);
  setupTagsRow(lowerLayout);
  setupSeasonsRow(lowerLayout);
  setupLowerPane(lowerLayout);
  splitter->addWidget(upper);
  splitter->addWidget(lower);
  splitter->setStretchFactor(0, 0);
  splitter->setStretchFactor(1, 1);
  splitter->setSizes({upper->minimumSizeHint().height(), lower->sizeHint().height()});
  layout->addWidget(splitter, 1);
}

void ItemDetailsWidget::setupPosterRow(QVBoxLayout *detailsLayout) {
  auto *posterActionsWidget = new QWidget(this);
  posterActionsWidget->setContextMenuPolicy(Qt::NoContextMenu);
  posterActionsWidget->setProperty("detailsForwardContextMenu", true);
  posterActionsWidget->installEventFilter(this);
  posterActionsWidget->setObjectName(QStringLiteral("watchlistPosterActionsRow"));
  auto *posterActionsRow = new QHBoxLayout(posterActionsWidget);
  posterActionsRow->setContentsMargins(0, 0, 0, 0);
  posterActionsRow->setSpacing(8);

  m_posterLabel = new QLabel(posterActionsWidget);
  m_posterLabel->setObjectName("watchlistPoster");
  m_posterLabel->setAlignment(Qt::AlignCenter);
  // The artwork width follows a fixed 2:3 crop of the row height (see
  // applyPosterPixmap), independent of each source image's aspect ratio.
  m_posterLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Ignored);
  m_posterLabel->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(m_posterLabel, CommonUi::StyleVariant::Panel);
  m_posterLabel->setMargin(CommonUi::scalePx(4));
  m_posterLabel->installEventFilter(this);

  // The poster keeps its fixed 2:3 crop; any extra width goes to frame/notes.
  posterActionsRow->addWidget(m_posterLabel, 0);

  // All actions live in one fixed-width rightmost column; the frame/notes
  // stack sits between it and the poster.
  auto *actionColumnWidget = new QWidget(posterActionsWidget);
  actionColumnWidget->setObjectName(QStringLiteral("watchlistActionColumn"));
  actionColumnWidget->setContextMenuPolicy(Qt::NoContextMenu);
  actionColumnWidget->setProperty("detailsForwardContextMenu", true);
  actionColumnWidget->installEventFilter(this);
  actionColumnWidget->setFixedWidth(kActionColumnWidth);
  auto *actionColumn = new QVBoxLayout(actionColumnWidget);
  actionColumn->setContentsMargins(0, 0, 0, 0);
  actionColumn->setSpacing(4);

  // Keep the frame/notes column at least kFrameColumnWidth wide and let it
  // absorb any extra details-pane width instead of leaving a gap.
  auto *frameAndNotesWidget = new QWidget(posterActionsWidget);
  frameAndNotesWidget->setContextMenuPolicy(Qt::NoContextMenu);
  frameAndNotesWidget->setProperty("detailsForwardContextMenu", true);
  frameAndNotesWidget->installEventFilter(this);
  frameAndNotesWidget->setObjectName("watchlistFrameAndNotes");
  frameAndNotesWidget->setMinimumWidth(kFrameColumnWidth);
  auto *frameAndNotes = new QVBoxLayout(frameAndNotesWidget);
  frameAndNotes->setContentsMargins(0, 0, 0, 0);
  frameAndNotes->setSpacing(6);

  m_frameLabel = new QLabel(frameAndNotesWidget);
  m_frameLabel->setObjectName("watchlistLastFrame");
  m_frameLabel->setAlignment(Qt::AlignCenter);
  m_frameLabel->setFixedHeight(kFramePreviewHeight);
  m_frameLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  CommonUi::setStyleVariant(m_frameLabel, CommonUi::StyleVariant::Panel);
  m_frameLabel->setMargin(CommonUi::scalePx(4));
  m_frameLabel->installEventFilter(this);
  m_frameLabel->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_frameLabel, &QLabel::customContextMenuRequested, this, [this](const QPoint &pos) {
    if (m_historyPath.isEmpty()) {
      return;
    }
    CommonUi::ContextMenu::ContextMenuBuilder menu(this);
    if (m_frameIsTorrent) {
      menu.addAction(QStringLiteral("Resume torrent stream"),
                     [this]() { emit playHistoryPathClicked(); });
    } else {
      menu.addAction(QStringLiteral("Copy path"),
                     [this]() { CommonUi::ShellActions::copyFilePaths({m_historyPath}); });
      menu.addAction(QStringLiteral("Open in dolphin"), [this]() {
        // A gone file cannot be highlighted; reveal the surviving folder.
        const QString target =
            QFileInfo::exists(m_historyPath) ? m_historyPath : m_historyRevealTarget;
        if (!target.isEmpty()) {
          CommonUi::ShellActions::revealInFileManager(target);
        }
      });
    }
    menu.exec(m_frameLabel->mapToGlobal(pos));
  });
  // Hovering the frame for 800 ms names the full path a click would play;
  // a torrent stream shows the torrent-relative path the daemon stored.
  m_framePopover = new CommonUi::TextPopover(this);
  m_frameHover = new CommonUi::HoverActionController(this);
  m_frameHover->setDelayMs(800);
  m_frameHover->setCallback([this](const QPoint &pos) { showFramePathPopover(pos); });
  m_frameHover->setCancelHandler([this]() {
    if (m_framePopover) {
      m_framePopover->hide();
    }
  });
  m_frameHover->watch(m_frameLabel);
  m_frameLabel->hide();
  frameAndNotes->addWidget(m_frameLabel, 0);

  m_frameTimestampLabel = new QLabel(m_frameLabel);
  m_frameTimestampLabel->setObjectName(QStringLiteral("watchlistLastFrameTimestamp"));
  m_frameTimestampLabel->setAlignment(Qt::AlignCenter);
  m_frameTimestampLabel->setFrameShape(QFrame::NoFrame);
  m_frameTimestampLabel->setAutoFillBackground(false);
  m_frameTimestampLabel->setAttribute(Qt::WA_StyledBackground, true);
  m_frameTimestampLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
  m_frameTimestampLabel->setTextInteractionFlags(Qt::NoTextInteraction);
  CommonUi::setTextStyle(
      m_frameTimestampLabel,
      {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs, false, true});
  const auto applyTimestampStyle = [this]() {
    if (!m_frameTimestampLabel) {
      return;
    }
    const QColor bg = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
    // Pass the same opaque colour as the border with width 0 so drawPanelBackground
    // paints one flat rounded fill without an inset shadow or border stroke.
    CommonUi::setInstanceColors(m_frameTimestampLabel, bg, bg,
                                CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));
    CommonUi::setInstanceBorderWidth(m_frameTimestampLabel, 0);
    CommonUi::setInstanceRadius(m_frameTimestampLabel,
                                qMax(0, CommonUi::currentThemeConfig().cornerRadiusPx - 1));
    applyFrameTimestampBadge();
  };
  applyTimestampStyle();
  if (auto *style = CommonUi::proxyStyle(qApp)) {
    connect(style, &CommonUi::ProxyStyle::themeChanged, m_frameTimestampLabel,
            applyTimestampStyle);
  }
  const int padX = CommonUi::scalePx(6);
  const int padY = CommonUi::scalePx(2);
  m_frameTimestampLabel->setContentsMargins(padX, padY, padX, padY);
  m_frameTimestampLabel->hide();

  m_frameLoader = new CommonUi::AsyncVideoFrameExtractor(this);
  connect(m_frameLoader, &CommonUi::AsyncVideoFrameExtractor::frameReady, this,
          [this](const QString &path, double position, const QImage &image) {
            // A stale result means the selection moved on while ffmpeg ran.
            if (path != m_frameInput || position != m_framePosition) {
              return;
            }
            if (image.isNull()) {
              showFrameTextFallback();
              m_frameLabel->show();
              return;
            }
            m_frameTextFallback = false;
            m_frameSource = QPixmap::fromImage(image);
            applyFramePixmap();
          });

  m_notesEdit = new CommonUi::ResizableTextEdit(QString(), QString(), frameAndNotesWidget);
  m_notesEdit->editor()->setObjectName("watchlistNotes");
  // Notes are prose, not a line-based list: wrap them at the panel width.
  m_notesEdit->editor()->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  m_notesEdit->setPlaceholderText("Write notes, review, stream availability, etc…");
  m_notesEdit->setEditorHeight(90);
  m_notesEdit->setEditorExpands(true);
  m_notesEdit->setResizeGripVisible(false);
  connect(m_notesEdit, &CommonUi::ResizableTextEdit::editorResizeDeltaRequested, this,
          [this](int delta) {
            auto *splitter = findChild<QSplitter *>(QStringLiteral("watchlistDetailsSplitter"));
            if (!splitter || delta == 0) {
              return;
            }
            const QList<int> sizes = splitter->sizes();
            if (sizes.size() != 2) {
              return;
            }
            splitter->setSizes({qMax(0, sizes.at(0) + delta),
                                qMax(0, sizes.at(1) - delta)});
          });
  m_notesEdit->editor()->installEventFilter(this);
  connect(m_notesEdit->editor(), &QPlainTextEdit::textChanged, this,
          &ItemDetailsWidget::queueNotesSave);
  frameAndNotes->addWidget(m_notesEdit, 1);

  posterActionsRow->addWidget(frameAndNotesWidget, 1);
  setupActionButtons(actionColumn);
  posterActionsRow->addWidget(actionColumnWidget, 0);
  // The button column is the tallest fixed content in the row, so its own
  // height is what the row above the horizontal splitter opens at.
  actionColumnWidget->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  posterActionsWidget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
  frameAndNotesWidget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
  posterActionsWidget->setMinimumHeight(actionColumnWidget->sizeHint().height());
  detailsLayout->addWidget(posterActionsWidget, 1);
}

void ItemDetailsWidget::setupTitleRow(QVBoxLayout *detailsLayout) {
  auto *titleRow = new QHBoxLayout();
  titleRow->setSpacing(8);
  m_titleEditor = new CommonUi::InlineLabelEdit(this);
  m_titleEditor->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  m_titleEditor->setText("Select a show or movie");
  QLabel *titleLabel = m_titleEditor->label();
  titleLabel->setObjectName("watchlistTitle");
  setTextStyle(titleLabel, {Accent, FontScale::Lg, true});
  titleLabel->setWordWrap(true);
  titleLabel->setCursor(Qt::PointingHandCursor);
  titleLabel->installEventFilter(this);
  QLineEdit *titleEdit = m_titleEditor->editor();
  titleEdit->setObjectName("watchlistTitleEdit");
  titleEdit->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  setTextStyle(titleEdit, {Accent, FontScale::Md, true});
  titleEdit->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  connect(titleEdit, &QLineEdit::textChanged, this, &ItemDetailsWidget::queueTitleSave);
  connect(m_titleEditor, &CommonUi::InlineLabelEdit::editFinished, this,
          &ItemDetailsWidget::finishTitleEdit);
  connect(m_titleEditor, &CommonUi::InlineLabelEdit::cancelled, this,
          &ItemDetailsWidget::cancelTitleEdit);
  titleRow->addWidget(m_titleEditor, 0);
  // Pills sit a little further from the title than they do from each other.
  titleRow->addSpacing(4);
  m_imdbRatingBadge = new CommonUi::ScoreBadge(this);
  m_imdbRatingBadge->setObjectName(QStringLiteral("providerScore_imdb"));
  m_imdbRatingBadge->installEventFilter(this);
  m_imdbRatingBadge->hide();
  titleRow->addWidget(m_imdbRatingBadge, 0, Qt::AlignVCenter);
  m_anilistRatingBadge = new CommonUi::ScoreBadge(this);
  m_anilistRatingBadge->setObjectName(QStringLiteral("providerScore_anilist"));
  m_anilistRatingBadge->installEventFilter(this);
  m_anilistRatingBadge->hide();
  titleRow->addWidget(m_anilistRatingBadge, 0, Qt::AlignVCenter);
  titleRow->addStretch(1);
  m_statusInfoLabel = new QLabel(this);
  m_statusInfoLabel->setObjectName("watchlistStatus");
  CommonUi::setStyleVariant(m_statusInfoLabel, CommonUi::StyleVariant::Status);
  m_statusInfoLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  titleRow->addWidget(m_statusInfoLabel, 0, Qt::AlignRight | Qt::AlignVCenter);
  detailsLayout->addLayout(titleRow);
}

void ItemDetailsWidget::setupTagsRow(QVBoxLayout *detailsLayout) {
  auto *tagsRow = new QHBoxLayout();
  tagsRow->setContentsMargins(0, 0, 0, 0);
  tagsRow->setSpacing(8);
  m_tagsEditor = new CommonUi::TagChipEditor(this);
  m_tagsEditor->setObjectName("watchlistTags");
  connect(m_tagsEditor, &CommonUi::TagChipEditor::tagsChanged, this,
          [this](const QStringList &tags) {
            const MediaItem *selected = currentItem();
            if (!selected || m_presenter->isItemDeleted(*selected)) {
              return;
            }
            m_presenter->updateTags(selected->id, tags);
          });
  tagsRow->addWidget(m_tagsEditor, 1);
  // Group Playlists popover right beside Tags so taxonomy lives on one row
  // instead of lengthening the right-hand action column.
  setupPlaylistsPanel(tagsRow);
  detailsLayout->addLayout(tagsRow);
}

void ItemDetailsWidget::setupSeasonsRow(QVBoxLayout *detailsLayout) {
  m_seasonsLabel = new QLabel("", this);
  m_seasonsLabel->setObjectName("watchlistSeasons");
  CommonUi::setTextStyle(m_seasonsLabel,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Sm, true});

  m_seasonsRow = new QWidget(this);
  m_seasonsRow->setContextMenuPolicy(Qt::NoContextMenu);
  m_seasonsRow->setProperty("detailsForwardContextMenu", true);
  m_seasonsRow->installEventFilter(this);
  auto *seasonsRowLayout = new QHBoxLayout(m_seasonsRow);
  seasonsRowLayout->setContentsMargins(0, 0, 0, 0);
  seasonsRowLayout->setSpacing(8);
  seasonsRowLayout->addWidget(m_seasonsLabel, 1);

  m_watchHistoryBtn = new CommonUi::SmallButton(QStringLiteral("S??E??"), this);
  m_watchHistoryBtn->setObjectName("watchlistHistory");
  m_watchHistoryBtn->setIcon(CommonUi::Icons::themeIcon(
      {QStringLiteral("document-open-recent")}, QStyle::SP_BrowserReload));
  m_watchHistoryBtn->setToolTip(QStringLiteral("Latest watch history"));
  m_watchHistoryBtn->setAccessibleName(QStringLiteral("Watch history"));
  CommonUi::setStyleVariant(m_watchHistoryBtn, CommonUi::StyleVariant::Muted);
  m_watchHistoryBtn->hide();
  connect(m_watchHistoryBtn, &QPushButton::clicked, this,
          &ItemDetailsWidget::showWatchHistoryMenu);
  seasonsRowLayout->addWidget(m_watchHistoryBtn, 0, Qt::AlignRight | Qt::AlignVCenter);

  m_nextEpisodeBtn = new CommonUi::SmallButton(
      QIcon(QStringLiteral(":/icons/next-episode.svg")), QString(), this);
  m_nextEpisodeBtn->setObjectName(QStringLiteral("watchlistNextEpisode"));
  m_nextEpisodeBtn->setIconSize(QSize(16, 16));
  m_nextEpisodeBtn->setToolTip(QStringLiteral("Play next episode"));
  m_nextEpisodeBtn->setAccessibleName(QStringLiteral("Next episode"));
  CommonUi::setStyleVariant(m_nextEpisodeBtn, CommonUi::StyleVariant::Muted);
  m_nextEpisodeBtn->setEnabled(false);
  m_nextEpisodeBtn->hide();
  connect(m_nextEpisodeBtn, &QPushButton::clicked, this, [this]() {
    if (!m_nextEpisodePath.isEmpty()) {
      emit playNextEpisodeRequested(m_nextEpisodePath);
    }
  });
  seasonsRowLayout->addWidget(m_nextEpisodeBtn, 0, Qt::AlignRight | Qt::AlignVCenter);

  m_watchHistoryMenu = new QMenu(this);
  m_watchHistoryMenu->setToolTipsVisible(true);

  detailsLayout->addWidget(m_seasonsRow);

  m_trackNextSeasonCheck = new QCheckBox("Force new season tracking", this);
  m_trackNextSeasonCheck->setObjectName("watchlistTrackNextSeason");
  m_trackNextSeasonCheck->setToolTip(
      "Put every new season in the calendar and mark the show NEW SEASON when it airs, even if "
      "you have not started it");
  connect(m_trackNextSeasonCheck, &QCheckBox::toggled, this,
          &ItemDetailsWidget::trackNextSeasonToggled);
  m_trackNextSeasonCheck->hide();
}

void ItemDetailsWidget::showWatchHistoryMenu() {
  rebuildWatchHistoryMenu();
  if (!m_watchHistoryMenu || m_watchHistoryMenu->isEmpty()) {
    return;
  }
  // Anchor the wider menu's right edge to the history button and let the list
  // grow left over the pane.
  const QSize hint = m_watchHistoryMenu->sizeHint();
  const QPoint origin = m_watchHistoryBtn->mapToGlobal(
      QPoint(m_watchHistoryBtn->width() - hint.width(), m_watchHistoryBtn->height()));
  m_watchHistoryMenu->popup(origin);
}

void ItemDetailsWidget::rebuildWatchHistoryMenu() {
  if (!m_watchHistoryMenu) {
    return;
  }
  m_watchHistoryMenu->clear();
  if (!m_historyProvider || m_activeImdbId.isEmpty()) {
    return;
  }
  for (const HistoryMenuItem &entry : m_historyProvider(m_activeImdbId)) {
    QAction *action = m_watchHistoryMenu->addAction(entry.icon, entry.label);
    action->setEnabled(static_cast<bool>(entry.play));
    action->setToolTip(entry.tooltip);
    if (entry.play) {
      const std::function<void()> play = entry.play;
      connect(action, &QAction::triggered, this, [play]() { play(); });
    }
  }
}

void ItemDetailsWidget::setupLowerPane(QVBoxLayout *detailsLayout) {
  m_inlineWatchOrder = new InlineWatchOrderWidget(m_model, m_streamAssignments, this);
  m_inlineWatchOrder->setController(m_client);
  m_inlineWatchOrder->setObjectName("watchlistInlineWatchOrder");
  m_inlineWatchOrder->setTrackNextSeasonsCheck(m_trackNextSeasonCheck);
  connect(m_inlineWatchOrder, &InlineWatchOrderWidget::trackedSideToggled, this,
          &ItemDetailsWidget::watchOrderTrackingToggled);
  connect(m_inlineWatchOrder, &InlineWatchOrderWidget::ratingsToggled, this,
          &ItemDetailsWidget::updateDetails);
  connect(m_inlineWatchOrder, &InlineWatchOrderWidget::addShowRequested, this,
          &ItemDetailsWidget::addRelatedShowRequested);
  connect(m_inlineWatchOrder, &InlineWatchOrderWidget::viewRequested, this,
          &ItemDetailsWidget::viewWatchlistItemRequested);
  connect(m_inlineWatchOrder, &InlineWatchOrderWidget::playStreamAssignmentRequested, this,
          &ItemDetailsWidget::playStreamAssignment);
  detailsLayout->addWidget(m_inlineWatchOrder, 1);

  m_seriesGraphPanel = new SeriesGraphPanel(this, m_seriesGraphLoader);
  m_seriesGraphPanel->setController(m_client);
  m_seriesGraphBtn = new CommonUi::SmallButton("Open dialog", m_seriesGraphPanel);
  m_seriesGraphBtn->setObjectName(QStringLiteral("watchlistSeriesGraph"));
  m_seriesGraphBtn->setToolTip(QStringLiteral("Open SeriesGraph in a dialog"));
  connect(m_seriesGraphBtn, &QPushButton::clicked, this, &ItemDetailsWidget::seriesGraphClicked);
  m_seriesGraphPanel->setDialogButton(m_seriesGraphBtn);
  m_seriesGraphPanel->hide();
  detailsLayout->addWidget(m_seriesGraphPanel, 0);

  // Expands in updateDetails() for books/movies (no lower view) to keep their header pinned at the
  // top.
  m_bottomSpacer = new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Minimum);
  detailsLayout->addSpacerItem(m_bottomSpacer);
}

void ItemDetailsWidget::setupActionButtons(QVBoxLayout *actionColumn) {
  struct ActionButtonSpec {
    QPushButton *ItemDetailsWidget::*member;
    const char *text;
    const char *objectName;
    QString tooltip;
    std::optional<CommonUi::StyleVariant> variant;
    void (ItemDetailsWidget::*signal)();
    bool hidden = false;
  };
  const ActionButtonSpec actionButtons[] = {
      {&ItemDetailsWidget::m_markWatchedBtn, "Mark as watched", "watchlistMarkWatched", QString(),
       CommonUi::StyleVariant::DarkGreen, &ItemDetailsWidget::markWatchedClicked},
      // REGRESSION GUARD: Keep at most one success + one accent primary action
      // in this column. Secondary links (IMDb, Anime Recs, Related) stay neutral.
      {&ItemDetailsWidget::m_streamBtn, "Stream", "watchlistStream",
       "Assign torrents to seasons and watch-order movies, then stream them",
       CommonUi::StyleVariant::Accent,
       &ItemDetailsWidget::requestStreamAssignments},
      {&ItemDetailsWidget::m_openImdbBtn, "IMDb", "watchlistOpenImdb", QString(),
       std::nullopt,
       &ItemDetailsWidget::openImdbClicked},
      {&ItemDetailsWidget::m_backlogBtn, "Backlog", "watchlistBacklog", "Move title to Backlog",
       std::nullopt,
       &ItemDetailsWidget::backlogClicked},
      {&ItemDetailsWidget::m_ignoreBtn, "Ignore", "watchlistIgnore",
       "Ignore title (move to bottom of list)", std::nullopt, &ItemDetailsWidget::ignoreClicked},
      {&ItemDetailsWidget::m_refreshDataBtn, "Refresh data", "watchlistRefreshData", QString(),
       std::nullopt,
       &ItemDetailsWidget::refreshDataClicked},
      {&ItemDetailsWidget::m_updateProgressBtn, "Update progress", "watchlistUpdateProgress",
       QString(), CommonUi::StyleVariant::Accent, &ItemDetailsWidget::updateProgressClicked, true},
      {&ItemDetailsWidget::m_fullyIgnoreBtn, "Fully ignore", "watchlistFullyIgnore",
       "Remove from watchlist and keep only in ignored list", CommonUi::StyleVariant::Error,
       &ItemDetailsWidget::fullyIgnoreClicked},
      {&ItemDetailsWidget::m_recommendationsBtn, "Anime Recs", "watchlistAnimeRecs",
       "View anime recommendations from AniList", std::nullopt,
       &ItemDetailsWidget::recommendationsClicked, true},
      {&ItemDetailsWidget::m_relatedBtn, "Related", "watchlistRelated",
       "Prequels, sequels, spin-offs and franchise titles cached by the daemon",
       std::nullopt,
       &ItemDetailsWidget::relatedClicked, true},
      {&ItemDetailsWidget::m_deleteBtn, "✕ Remove", "watchlistDelete", QString(),
       CommonUi::StyleVariant::Error,
       &ItemDetailsWidget::deleteClicked},
      {&ItemDetailsWidget::m_permanentDeleteBtn, "Delete permanently", "watchlistPermanentDelete",
       "Delete this entry permanently so it can be added again as new",
       CommonUi::StyleVariant::Danger,
       &ItemDetailsWidget::permanentDeleteClicked, true},
  };

  m_goToMainTitleBtn = new QPushButton(QStringLiteral("Go to main title"), this);
  m_goToMainTitleBtn->setObjectName(QStringLiteral("watchlistGoToMainTitle"));
  m_goToMainTitleBtn->setToolTip(QStringLiteral("Open the main title this entry is linked to"));
  m_goToMainTitleBtn->setIcon(
      CommonUi::Icons::themeIcon(
          {QStringLiteral("go-previous"), QStringLiteral("go-previous-symbolic")},
          QStyle::SP_ArrowBack));
  CommonUi::setStyleVariant(m_goToMainTitleBtn, CommonUi::StyleVariant::Muted);
  m_goToMainTitleBtn->hide();
  connect(m_goToMainTitleBtn, &QPushButton::clicked, this, [this]() {
    if (!m_goToMainTitleId.isEmpty()) {
      emit goToMainTitleClicked(m_goToMainTitleId);
    }
  });
  actionColumn->addWidget(m_goToMainTitleBtn);

  for (const ActionButtonSpec &spec : actionButtons) {
    auto *button = new QPushButton(QString::fromUtf8(spec.text), this);
    button->setObjectName(QString::fromUtf8(spec.objectName));
    if (!spec.tooltip.isEmpty()) {
      button->setToolTip(spec.tooltip);
    }
    if (spec.variant) {
      CommonUi::setStyleVariant(button, *spec.variant);
    }
    if (spec.hidden) {
      button->hide();
    }
    connect(button, &QPushButton::clicked, this, spec.signal);
    if (spec.member == &ItemDetailsWidget::m_deleteBtn) {
      auto *divider = new QFrame(this);
      CommonUi::setStyleVariant(divider, CommonUi::StyleVariant::Divider);
      divider->setFixedHeight(CommonUi::scalePx(1));
      actionColumn->addSpacing(CommonUi::scalePx(2));
      actionColumn->addWidget(divider);
      actionColumn->addSpacing(CommonUi::scalePx(2));
    }
    actionColumn->addWidget(button);
    this->*spec.member = button;
  }
  setMarkWatchedIcon(m_markWatchedBtn, false);

}
