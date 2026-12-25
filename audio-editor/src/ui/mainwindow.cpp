#include "mainwindow.h"

#include "../audio/audio_decoder.h"
#include "../audio/audio_exporter.h"
#include "../debuglog.h"
#include "../project/project_archive.h"
#include "../project/project_file.h"
#include "amplify_silence_dialog.h"
#include "clip_inspector_bar.h"
#include "clip_timeline_widget.h"
#include "remove_clipping_dialog.h"
#include "remove_silence_dialog.h"
#include "session_recovery_dialog.h"
#include "settings_dialog.h"

#include <common-qt/button_group.h>
#include <common-qt/context_menu.h>
#include <common-qt/dialog_helpers.h>
#include <common-qt/icons.h>
#include <common-qt/in_app_toast.h>
#include <common-qt/inset_panel.h>
#include <common-qt/json_store.h>
#include <common-qt/media_artwork.h>
#include <common-qt/path_utils.h>
#include <common-qt/shortcut_map.h>
#include <common-qt/small_button.h>
#include <common-qt/text_utils.h>
#include <common-qt/theme.h>
#include <common-qt/unsaved_changes.h>
#include <dotfiles-qt/update_notice.h>

#include <QAbstractItemView>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QPointer>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStyle>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

                        namespace {

  /// Overlap for a crossjoin with no range selected. A crossjoin needs *some*
  /// length, and only a range selection says how long the transition should be,
  /// so this stays out of the settings: it is the fallback, not a preference.
  constexpr int kDefaultCrossjoinMs = 1500;

  QIcon metadataSourceIcon(const TrackMetadata &metadata) {
    const CommonUi::EmbeddedPicture cover = metadata.frontCover();
    const QImage thumbnail = CommonUi::AudioMetadataUtils::thumbnailFromPicture(cover, 48);
    if (thumbnail.isNull()) {
      return {};
    }

    QPixmap pixmap(48, 48);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    CommonUi::MediaArtwork::drawRoundedImage(
        &painter, QRect(0, 0, 48, 48), thumbnail, 3.0, false,
        CommonUi::themeColor(CommonUi::ColorRole::Selection),
        CommonUi::themeColor(CommonUi::ColorRole::ArtworkBorder), 1.0);
    return QIcon(pixmap);
  }

  QString metadataSourceLabel(const QString &path, const TrackMetadata &metadata) {
    QString title = metadata.title().trimmed();
    if (title.isEmpty()) {
      title = QFileInfo(path).completeBaseName();
    }
    QString artist = metadata.artist().trimmed();
    if (artist.isEmpty()) {
      artist = QStringLiteral("Unknown artist");
    }
    return QStringLiteral("%1 - %2").arg(title, artist);
  }

  void updateMetadataSourcePopupWidth(QComboBox *combo) {
    if (!combo || !combo->view()) {
      return;
    }

    QAbstractItemView *view = combo->view();
    view->setTextElideMode(Qt::ElideNone);
    const int contentWidth = std::max(0, view->sizeHintForColumn(0));
    const int scrollbarWidth = combo->count() > combo->maxVisibleItems()
                                   ? view->verticalScrollBar()->sizeHint().width()
                                   : 0;
    const int popupWidth = std::max(
        combo->minimumWidth(), contentWidth + 2 * view->frameWidth() + scrollbarWidth);
    view->setMinimumWidth(popupWidth);
  }

  struct ProcessingDialogSelection {
    QList<quint64> trackIds;
    qint64 rangeStartFrame = 0;
    qint64 rangeEndFrame = -1;
  };

  ProcessingDialogSelection initialProcessingDialogSelection(
      const TimelineDocument *timeline, const ClipTimelineWidget *timelineWidget) {
    ProcessingDialogSelection selection;
    if (timelineWidget->hasSelection() &&
        !timelineWidget->selectionTrackIds().isEmpty()) {
      selection.trackIds = timelineWidget->selectionTrackIds();
      selection.rangeStartFrame = timelineWidget->selectionStartFrame();
      selection.rangeEndFrame = timelineWidget->selectionEndFrame();
    } else if (timelineWidget->activeTrackId() != 0) {
      selection.trackIds = {timelineWidget->activeTrackId()};
    } else if (timeline && timeline->defaultTrackId() != 0) {
      selection.trackIds = {timeline->defaultTrackId()};
    }
    return selection;
  }

  void decodeProjectSourcesSequentially(
      QPointer<MainWindow> window, const QStringList &paths, int index,
      int sampleRate,
      const std::shared_ptr<QHash<QString, std::shared_ptr<const AudioSource>>>
          &decoded,
      const std::shared_ptr<QStringList> &failures,
      const std::function<void()> &finish) {
    if (!window) {
      return;
    }
    if (index >= paths.size()) {
      finish();
      return;
    }

    const QString path = paths.at(index);
    AudioDecoder::decodeFileAsync(
        window, path, sampleRate,
        [window, paths, index, sampleRate, decoded, failures, finish,
         path](DecodeResult res) {
          if (!window) {
            return;
          }
          if (res.ok && res.source) {
            decoded->insert(path, res.source);
          } else {
            failures->append(QStringLiteral("%1: %2").arg(path, res.error));
          }
          decodeProjectSourcesSequentially(window, paths, index + 1, sampleRate,
                                           decoded, failures, finish);
        });
  }

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QWidget(parent), m_config(EditorConfig::load()),
      m_recentFiles(
    CommonUi::JsonStore::dataPath(QStringLiteral("audioeditor"),
                                  QStringLiteral("recent_files.json")),
    {.maxEntries = 15,
     .duplicateMatch = Qt::CaseSensitive,
     .normalizer = {}}),
      m_timeline(new TimelineDocument(this)),
      m_playback(new ClipPlaybackEngine(m_timeline, this)) {
  m_timeline->setSampleRate(m_config.sampleRate);
  m_currentClippingPolicy = std::clamp(m_config.clippingPolicy, 0, 2);
  setAcceptDrops(true);
  setupUi();
  setupShortcuts();

  if (QScreen *screen = QGuiApplication::screenAt(QCursor::pos())) {
    const QRect available = screen->availableGeometry();
    move(available.center() - rect().center());
  }

  m_session = new SessionStore(SessionStore::defaultRootDirectory(), this);
  if (!m_session->begin(m_timeline)) {
    qCWarning(lcAudioEditor) << "session recording is unavailable";
  }
  updateWindowTitle();
  updateStatusText();
  DotfilesQt::UpdateNotice::attachTo(this, QStringLiteral("audio-editor"));
  QTimer::singleShot(0, this, &MainWindow::onOfferSessionRecovery);
}

MainWindow::~MainWindow() {
  if (m_playback) {
    m_playback->stop();
  }
  if (m_session) {
    m_session->end();
  }
}

void MainWindow::setupUi() {
  resize(1120, 560);

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(8, 4, 8, 8);
  root->setSpacing(6);

  setupMenuBar();
  setupTransportToolbar();

  m_inspector = new ClipInspectorBar(m_timeline, this);
  connect(m_inspector, &ClipInspectorBar::crossjoinRequested, this,
          &MainWindow::onCrossjoinRequested);
  root->addWidget(m_inspector);

  m_timelineWidget = new ClipTimelineWidget(m_timeline, this);
  m_inspector->setTimelineWidget(m_timelineWidget);
  const auto updateClipStackActions = [this](const QList<quint64> &clipIds) {
    const bool hasSelection = !clipIds.isEmpty();
    m_bringClipsForwardAction->setEnabled(hasSelection);
    m_sendClipsBackwardAction->setEnabled(hasSelection);
  };
  connect(m_timelineWidget, &ClipTimelineWidget::selectedClipsChanged, this,
          updateClipStackActions);
  updateClipStackActions(m_timelineWidget->selectedClipIds());
  m_timelineWidget->setIsPlayingCallback([this]() {
    return m_playback &&
           m_playback->state() == ClipPlaybackEngine::State::Playing;
  });
  connect(m_timelineWidget, &ClipTimelineWidget::selectedClipChanged,
          m_inspector, &ClipInspectorBar::setSelectedClipId);
  connect(m_timelineWidget, &ClipTimelineWidget::selectedClipChanged, this,
          [this](quint64) { updateRepeatEffectAction(); });
  connect(m_timelineWidget, &ClipTimelineWidget::renameClipRequested, this,
          &MainWindow::onRenameClip);
  connect(m_timelineWidget, &ClipTimelineWidget::renameTrackRequested, this,
          &MainWindow::onRenameTrackSection);
  connect(m_timelineWidget, &ClipTimelineWidget::playheadSeekRequested,
          m_playback, &ClipPlaybackEngine::seekFrame);
  connect(m_timelineWidget, &ClipTimelineWidget::selectionChanged, this,
          [this](qint64 start, qint64 end) {
            if (m_playback->isLoopEnabled()) {
              m_playback->setLoopRange(start, end);
            }
            updateStatusText();
            updateRepeatEffectAction();
            updateSelectionActions();
          });
  connect(m_timelineWidget, &ClipTimelineWidget::contextMenuRequested, this,
          &MainWindow::onTimelineContextMenu);
  root->addWidget(m_timelineWidget, 1);

  auto *statusRow = new QHBoxLayout();
  statusRow->setContentsMargins(4, 0, 4, 0);
  statusRow->setSpacing(12);

  m_statusLabel = new QLabel(this);
  CommonUi::setTextStyle(m_statusLabel, CommonUi::TextStyles::Caption);
  statusRow->addWidget(m_statusLabel, 1);

  m_clipWarningLabel = new QLabel(QStringLiteral("CLIPPING"), this);
  m_clipWarningLabel->setObjectName(QStringLiteral("clippingWarningLabel"));
  CommonUi::setTextStyle(m_clipWarningLabel, {CommonUi::ColorRole::ErrorText,
                                              CommonUi::FontScale::Xs, true});
  m_clipWarningLabel->setToolTip(QStringLiteral(
      "The playback mix peaks above digital full scale and is being limited.\n"
      "Lower Vol, or select the clip and Normalize Clip (-1 dBFS)."));
  m_clipWarningLabel->hide();
  statusRow->addWidget(m_clipWarningLabel);

  root->addLayout(statusRow);

  connect(m_playback, &ClipPlaybackEngine::positionFrameChanged, this,
          [this](qint64 frame) {
            m_timelineWidget->setPlayheadFrame(frame);
            updateStatusText();
          });
  connect(m_playback, &ClipPlaybackEngine::lastPlayStartFrameChanged,
          m_timelineWidget, &ClipTimelineWidget::setLastPlayStartFrame);
  connect(m_playback, &ClipPlaybackEngine::stateChanged, this,
          [this](ClipPlaybackEngine::State) { updateTransportButtons(); });
  connect(m_playback, &ClipPlaybackEngine::clippingDetected, this,
          [this](bool clipped, double peakDb) {
            if (!m_config.clippingWarning) {
              m_clipWarningLabel->hide();
              return;
            }
            m_clipWarningLabel->setVisible(clipped);
            if (clipped) {
              m_clipWarningLabel->setText(
                  QStringLiteral("CLIPPING %1%2 dBFS")
                      .arg(peakDb >= 0.0 ? QStringLiteral("+") : QString())
                      .arg(peakDb, 0, 'f', 1));
            }
          });
  connect(m_timeline, &TimelineDocument::timelineChanged, this, [this]() {
    refreshMetadataSourceCombo();
    updateWindowTitle();
    updateStatusText();
    updateSelectionActions();
  });
  connect(m_timeline->undoStack(), &QUndoStack::cleanChanged, this,
          [this]() { updateWindowTitle(); });
  connect(m_timeline, &TimelineDocument::stretchActivityChanged, this,
          [this](bool) { updateStatusText(); });
  connect(m_timeline, &TimelineDocument::repairActivityChanged, this,
          [this](bool) { updateStatusText(); });
  refreshMetadataSourceCombo();
  updateSelectionActions();
}

void MainWindow::setupMenuBar() {
  auto *bar = new QMenuBar(this);
  layout()->addWidget(bar);

  QMenu *fileMenu = bar->addMenu(QStringLiteral("&File"));
  fileMenu->addAction(QStringLiteral("&Open Audio File…"), QKeySequence::Open,
                      this, &MainWindow::onOpenClicked);
  fileMenu->addAction(QStringLiteral("&Add / Append Clip…"),
                      QKeySequence(QStringLiteral("Ctrl+Shift+O")), this,
                      &MainWindow::onAddClipClicked);
  fileMenu->addAction(QStringLiteral("Import Audio to &New Track…"),
                      QKeySequence(QStringLiteral("Ctrl+Alt+O")), this,
                      &MainWindow::onAddTrackWithAudioClicked);
  m_recentMenu = fileMenu->addMenu(QStringLiteral("Open &Recent"));
  rebuildRecentMenu();
  fileMenu->addSeparator();
  fileMenu->addAction(QStringLiteral("Open &Project…"),
                      QKeySequence(QStringLiteral("Ctrl+Shift+P")), this,
                      &MainWindow::onOpenProjectClicked);
  fileMenu->addAction(QStringLiteral("&Save Project"), QKeySequence::Save, this,
                      &MainWindow::onSaveProjectClicked);
  fileMenu->addAction(QStringLiteral("Save Project &As…"),
                      QKeySequence(QStringLiteral("Ctrl+Shift+S")), this,
                      &MainWindow::onSaveProjectAsClicked);
  fileMenu->addSeparator();
  fileMenu->addAction(QStringLiteral("&Export Audio As…"),
                      QKeySequence(QStringLiteral("Ctrl+Shift+E")), this,
                      &MainWindow::onExportAsClicked);
  fileMenu->addSeparator();
  fileMenu->addAction(QStringLiteral("Se&ttings…"),
                      QKeySequence(QStringLiteral("Ctrl+,")), this,
                      &MainWindow::onSettingsClicked);
  fileMenu->addSeparator();
  fileMenu->addAction(QStringLiteral("&Quit"), QKeySequence::Quit, this,
                      &QWidget::close);

  QMenu *editMenu = bar->addMenu(QStringLiteral("&Edit"));
  QAction *undoAct = m_timeline->undoStack()->createUndoAction(
      editMenu, QStringLiteral("&Undo"));
  undoAct->setObjectName(QStringLiteral("editUndoAction"));
  undoAct->setShortcut(QKeySequence::Undo);
  editMenu->addAction(undoAct);

  QAction *redoAct = m_timeline->undoStack()->createRedoAction(
      editMenu, QStringLiteral("&Redo"));
  redoAct->setObjectName(QStringLiteral("editRedoAction"));
  QList<QKeySequence> redoShortcuts{QKeySequence::Redo};
  const QKeySequence shiftRedo(QStringLiteral("Ctrl+Shift+Z"));
  if (!redoShortcuts.contains(shiftRedo)) {
    redoShortcuts.append(shiftRedo);
  }
  redoAct->setShortcuts(redoShortcuts);
  editMenu->addAction(redoAct);
  editMenu->addSeparator();
  editMenu->addAction(QStringLiteral("&Copy"), QKeySequence::Copy, this,
                      &MainWindow::onCopySelection);
  editMenu->addAction(QStringLiteral("Cu&t"), QKeySequence::Cut, this,
                      &MainWindow::onCutSelection);
  editMenu->addAction(QStringLiteral("&Paste"), QKeySequence::Paste, this,
                      &MainWindow::onPasteSelection);
  editMenu->addSeparator();
  editMenu->addAction(QStringLiteral("Sp&lit at Last Click / Selection"),
                      QKeySequence(QStringLiteral("Ctrl+I")), this,
                      &MainWindow::onSplitAtLastClick);
  editMenu->addAction(QStringLiteral("&Delete Selection"), QKeySequence::Delete,
                      this, [this]() { onDeleteSelection(false); });
  editMenu->addAction(QStringLiteral("Ripple Cu&t Selection"),
                      QKeySequence(QStringLiteral("Shift+Delete")), this,
                      [this]() { onDeleteSelection(true); });
  editMenu->addSeparator();
  editMenu->addAction(
      QStringLiteral("Select &All"), QKeySequence::SelectAll, this, [this]() {
        if (!m_timeline->isEmpty()) {
          m_timelineWidget->setSelection(0, m_timeline->totalFrames());
        }
      });

  QMenu *clipMenu = bar->addMenu(QStringLiteral("&Clip && Effects"));
  clipMenu->addAction(QStringLiteral("Add &Track Section"),
                      QKeySequence(QStringLiteral("Ctrl+Shift+N")), this,
                      [this]() {
                        const quint64 trackId = m_timeline->addTrack();
                        m_timelineWidget->setActiveTrackId(trackId);
                      });
  clipMenu->addSeparator();
  clipMenu->addAction(QStringLiteral("&Mute / Unmute Clip"),
                      QKeySequence(Qt::Key_M), this, [this]() {
                        const quint64 id = m_timelineWidget->selectedClipId();
                        if (const AudioClip *clip = m_timeline->clipById(id)) {
                          m_timeline->setClipMuted(id, !clip->muted);
                        }
                      });
  QAction *muteTrackSectionAction = clipMenu->addAction(
      QStringLiteral("Mute / Unmute Track Section"),
      QKeySequence(QStringLiteral("Shift+M")), this, [this]() {
        const quint64 trackId = m_timelineWidget->activeTrackId();
        if (const AudioTrack *track = m_timeline->trackById(trackId)) {
          m_timeline->setTrackMuted(trackId, !track->muted);
        }
      });
  muteTrackSectionAction->setObjectName(
      QStringLiteral("toggleTrackSectionMuteAction"));

  m_bringClipsForwardAction = new QAction(
      QStringLiteral("Bring Selected Clips Forward"), this);
  const QKeySequence bringClipsForwardShortcut(
      QStringLiteral("Ctrl+Shift+Up"));
  m_bringClipsForwardAction->setText(
      QStringLiteral("Bring Selected Clips Forward\t%1")
          .arg(CommonUi::ShortcutMap::keyLabel(bringClipsForwardShortcut)));
  connect(m_bringClipsForwardAction, &QAction::triggered, this, [this]() {
    m_timeline->moveClipsInStack(m_timelineWidget->selectedClipIds(), true);
  });
  clipMenu->addAction(m_bringClipsForwardAction);
  m_bringClipsForwardAction->setObjectName(
      QStringLiteral("bringSelectedClipsForwardAction"));
  m_sendClipsBackwardAction = new QAction(
      QStringLiteral("Send Selected Clips Backward"), this);
  const QKeySequence sendClipsBackwardShortcut(
      QStringLiteral("Ctrl+Shift+Down"));
  m_sendClipsBackwardAction->setText(
      QStringLiteral("Send Selected Clips Backward\t%1")
          .arg(CommonUi::ShortcutMap::keyLabel(sendClipsBackwardShortcut)));
  connect(m_sendClipsBackwardAction, &QAction::triggered, this, [this]() {
    m_timeline->moveClipsInStack(m_timelineWidget->selectedClipIds(), false);
  });
  clipMenu->addAction(m_sendClipsBackwardAction);
  m_sendClipsBackwardAction->setObjectName(
      QStringLiteral("sendSelectedClipsBackwardAction"));
  m_bringClipsForwardAction->setEnabled(false);
  m_sendClipsBackwardAction->setEnabled(false);

  clipMenu->addAction(QStringLiteral("&Amplify Selection / Clip…"), this,
                      &MainWindow::onAmplifyDialog);
  m_repeatEffectAction =
      clipMenu->addAction(QStringLiteral("&Repeat Last Effect"),
                          QKeySequence(QStringLiteral("Ctrl+R")), this,
                          &MainWindow::onRepeatLastEffect);
  m_repeatEffectAction->setObjectName(QStringLiteral("repeatLastEffectAction"));
  m_repeatEffectAction->setEnabled(false);
  clipMenu->addAction(
      QStringLiteral("&Normalize Clip (-1 dBFS)"), this,
      [this]() { applyNormalizeEffect(m_config.normalizeTargetDb); });
  clipMenu->addAction(QStringLiteral("Remove &Silence…"), this,
                      &MainWindow::onRemoveSilenceDialog);
  m_amplifySilenceAction =
      clipMenu->addAction(QStringLiteral("Amplify &Silence…"), this,
                          &MainWindow::onAmplifySilenceDialog);
  m_amplifySilenceAction->setObjectName(QStringLiteral("amplifySilenceAction"));
  m_amplifySilenceAction->setEnabled(false);
  clipMenu->addAction(QStringLiteral("Remove &Clipping / Distortion…"), this,
                      &MainWindow::onRemoveClippingDialog);
  clipMenu->addSeparator();
  clipMenu->addAction(QStringLiteral("Fade &In Selection"), this,
                      [this]() { applyFadeEffect(true, FadeCurve::Linear); });
  clipMenu->addAction(QStringLiteral("Fade &Out Selection"), this,
                      [this]() { applyFadeEffect(false, FadeCurve::Linear); });
  clipMenu->addSeparator();
  clipMenu->addAction(
      QStringLiteral("Cross&join Adjacent Clip"),
      QKeySequence(QStringLiteral("Ctrl+J")), this,
      [this]() { onCrossjoinRequested(m_timelineWidget->selectedClipId()); });

  QMenu *viewMenu = bar->addMenu(QStringLiteral("&View"));
  viewMenu->addAction(QStringLiteral("Zoom &In"), QKeySequence::ZoomIn, this,
                      [this]() {
                        if (m_timelineWidget)
                          m_timelineWidget->zoomIn();
                      });
  viewMenu->addAction(QStringLiteral("Zoom &Out"), QKeySequence::ZoomOut, this,
                      [this]() {
                        if (m_timelineWidget)
                          m_timelineWidget->zoomOut();
                      });
  viewMenu->addAction(QStringLiteral("&Fit Project"),
                      QKeySequence(QStringLiteral("Ctrl+0")), this, [this]() {
                        if (m_timelineWidget)
                          m_timelineWidget->zoomToFit();
                      });
  viewMenu->addAction(QStringLiteral("Zoom to &Selection"),
                      QKeySequence(QStringLiteral("Ctrl+E")), this, [this]() {
                        if (m_timelineWidget)
                          m_timelineWidget->zoomToSelection();
                      });
  viewMenu->addSeparator();
  QAction *peakMeterAct =
      viewMenu->addAction(QStringLiteral("&Peak Meter (clipping warning)"));
  peakMeterAct->setObjectName(QStringLiteral("viewPeakMeterAction"));
  peakMeterAct->setCheckable(true);
  peakMeterAct->setChecked(m_config.clippingWarning);
  peakMeterAct->setToolTip(
      QStringLiteral("Warn when the playback mix exceeds digital full scale"));
  connect(peakMeterAct, &QAction::toggled, this, [this](bool enabled) {
    m_config.clippingWarning = enabled;
    m_config.save();
    if (!enabled && m_clipWarningLabel) {
      m_clipWarningLabel->hide();
    }
  });

  QMenu *helpMenu = bar->addMenu(QStringLiteral("&Help"));
  helpMenu->addAction(QStringLiteral("&Keyboard Shortcuts"),
                      QKeySequence(Qt::Key_F1), this,
                      [this]() { m_shortcuts->showHelpDialog(this); });
}

void MainWindow::setupTransportToolbar() {
  auto *row = new QHBoxLayout();
  row->setContentsMargins(0, 2, 0, 2);
  row->setSpacing(6);

  auto *transportGroup =
      new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, this);

  m_playPauseBtn = transportGroup->addButton(QString(), 0, /*checkable=*/false);
  m_playPauseBtn->setObjectName(QStringLiteral("transportPlayButton"));
  m_playPauseBtn->setIcon(CommonUi::Icons::play());
  m_playPauseBtn->setFixedWidth(42);
  m_playPauseBtn->setFocusPolicy(Qt::NoFocus);
  m_playPauseBtn->setToolTip(QStringLiteral("Play / Pause"));
  CommonUi::setStyleVariant(m_playPauseBtn, CommonUi::StyleVariant::Success);
  connect(m_playPauseBtn, &QPushButton::clicked, m_playback,
          &ClipPlaybackEngine::togglePlayPause);

  m_stopBtn = transportGroup->addButton(QString(), 1, /*checkable=*/false);
  m_stopBtn->setObjectName(QStringLiteral("transportStopButton"));
  m_stopBtn->setIcon(CommonUi::Icons::themeIcon(
      {QStringLiteral("media-playback-stop")}, QStyle::SP_MediaStop));
  m_stopBtn->setFixedWidth(34);
  m_stopBtn->setFocusPolicy(Qt::NoFocus);
  m_stopBtn->setToolTip(QStringLiteral("Stop"));
  connect(m_stopBtn, &QPushButton::clicked, this, [this]() {
    m_playback->stop();
    m_playback->seekFrame(0);
  });

  transportGroup->setPinnedButton(m_playPauseBtn);
  row->addWidget(transportGroup);

  m_loopBtn = new CommonUi::SmallButton(
      CommonUi::Icons::themeIcon(
          {QStringLiteral("media-playlist-repeat-song"),
           QStringLiteral("media-playlist-repeat")},
          QStyle::SP_BrowserReload),
      QString(), this);
  m_loopBtn->setObjectName(QStringLiteral("transportLoopButton"));
  m_loopBtn->setCheckable(true);
  m_loopBtn->setFocusPolicy(Qt::NoFocus);
  m_loopBtn->setToolTip(QStringLiteral("Loop the selection (L)"));
  connect(m_loopBtn, &QPushButton::toggled, this, [this](bool checked) {
    if (checked && m_timelineWidget->hasSelection()) {
      m_playback->setLoopRange(m_timelineWidget->selectionStartFrame(),
                               m_timelineWidget->selectionEndFrame());
    } else {
      m_playback->clearLoopRange();
    }
  });
  row->addWidget(m_loopBtn);

  row->addSpacing(8);

  auto *addClipBtn = new CommonUi::SmallButton(
      CommonUi::Icons::plus(), QStringLiteral("Add Clip"), this);
  addClipBtn->setObjectName(QStringLiteral("toolbarAddClipButton"));
  addClipBtn->setToolTip(QStringLiteral(
      "Append audio to the active track or empty track section"));
  connect(addClipBtn, &QPushButton::clicked, this,
          &MainWindow::onAddClipClicked);
  row->addWidget(addClipBtn);

  auto *fitTracksBtn = new CommonUi::SmallButton(
      CommonUi::Icons::themeIcon(
          {QStringLiteral("zoom-fit-best"), QStringLiteral("zoom-fit"),
           QStringLiteral("view-fit"), QStringLiteral("edit-find")},
          QStyle::SP_FileDialogContentsView),
      QString(), this);
  fitTracksBtn->setObjectName(QStringLiteral("toolbarFitTracksButton"));
  fitTracksBtn->setToolTip(QStringLiteral("Fit all tracks to the window"));
  connect(fitTracksBtn, &QPushButton::clicked, this, [this]() {
    if (m_timelineWidget) {
      m_timelineWidget->fitTracksToWindow();
    }
  });
  row->addWidget(fitTracksBtn);

  auto *resetTrackHeightsBtn =
      new CommonUi::SmallButton(QStringLiteral("Reset Heights"), this);
  resetTrackHeightsBtn->setObjectName(
      QStringLiteral("toolbarResetTrackHeightsButton"));
  resetTrackHeightsBtn->setToolTip(
      QStringLiteral("Reset all track sections to their default height"));
  connect(resetTrackHeightsBtn, &QPushButton::clicked, this, [this]() {
    if (m_timelineWidget) {
      m_timelineWidget->resetTrackHeights();
    }
  });
  row->addWidget(resetTrackHeightsBtn);

  auto *splitBtn = new CommonUi::SmallButton(QStringLiteral("Split"), this);
  splitBtn->setObjectName(QStringLiteral("toolbarSplitButton"));
  splitBtn->setToolTip(
      QStringLiteral("Split at selection boundaries or last click (Ctrl+I)"));
  connect(splitBtn, &QPushButton::clicked, this,
          &MainWindow::onSplitAtLastClick);
  row->addWidget(splitBtn);

  auto *embedAudioBtn =
      new CommonUi::SmallButton(QStringLiteral("Embed Audio"), this);
  embedAudioBtn->setObjectName(QStringLiteral("toolbarEmbedAudioButton"));
  embedAudioBtn->setCheckable(true);
  embedAudioBtn->setChecked(m_config.embedAudioInProject);
  embedAudioBtn->setToolTip(
      QStringLiteral("Embed audio files in .mue project archive (uncheck to "
                     "store relative paths)"));
  connect(embedAudioBtn, &QPushButton::toggled, this, [this](bool checked) {
    m_config.embedAudioInProject = checked;
    m_config.save();
  });
  row->addWidget(embedAudioBtn);

  auto *metadataSourceLabel = new QLabel(QStringLiteral("Export metadata:"), this);
  CommonUi::setTextStyle(metadataSourceLabel,
                         {CommonUi::ColorRole::DimText, CommonUi::FontScale::Xxs, true});
  row->addWidget(metadataSourceLabel);

  m_metadataSourceCombo = new QComboBox(this);
  m_metadataSourceCombo->setObjectName(QStringLiteral("exportMetadataSourceCombo"));
  // Part of the transport row's dense controls: without the compact contract
  // the combo keeps the regular control height and stands taller than the
  // SmallButtons beside it.
  CommonUi::setCompact(m_metadataSourceCombo);
  CommonUi::setTextStyle(m_metadataSourceCombo,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xxs});
  // The style paints the field's leading artwork at the button icon token, so
  // matching the combo's icon size keeps the field and its popup on that size.
  const int metadataIconExtent =
      CommonUi::scalePx(CommonUi::DesignTokens::Button::IconSize);
  m_metadataSourceCombo->setIconSize(
      QSize(metadataIconExtent, metadataIconExtent));
  m_metadataSourceCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_metadataSourceCombo->setMinimumContentsLength(12);
  m_metadataSourceCombo->setMinimumWidth(140);
  m_metadataSourceCombo->setMaximumWidth(260);
  CommonUi::setTextStyle(m_metadataSourceCombo->view(),
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xxs});
  m_metadataSourceCombo->view()->setIconSize(m_metadataSourceCombo->iconSize());
  m_metadataSourceCombo->view()->setTextElideMode(Qt::ElideNone);
  connect(m_metadataSourceCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this](int index) {
            if (index >= 0) {
              setMetadataSourcePath(m_metadataSourceCombo->itemData(index).toString());
            }
          });
  row->addWidget(m_metadataSourceCombo);

  row->addStretch(1);

  auto *timePanel = new CommonUi::InsetPanel(this);
  timePanel->setObjectName(QStringLiteral("timePanel"));
  auto *timeRow = timePanel->contentLayout();
  m_timeLabel = new QLabel(QStringLiteral("0:00"), timePanel);
  m_timeLabel->setObjectName(QStringLiteral("timePositionLabel"));
  CommonUi::setTextStyle(m_timeLabel, CommonUi::TextStyles::Mono);
  timeRow->addWidget(m_timeLabel);
  auto *timeDivider = timePanel->addDivider();
  timeDivider->setObjectName(QStringLiteral("timeDivider"));
  m_timeTotalLabel = new QLabel(QStringLiteral("0:00"), timePanel);
  m_timeTotalLabel->setObjectName(QStringLiteral("timeTotalLabel"));
  CommonUi::setTextStyle(m_timeTotalLabel, CommonUi::TextStyles::Mono);
  timeRow->addWidget(m_timeTotalLabel);
  row->addWidget(timePanel);

  row->addSpacing(8);

  auto *volumePanel = new CommonUi::InsetPanel(this);
  volumePanel->setObjectName(QStringLiteral("volumePanel"));
  auto *volumeRow = volumePanel->contentLayout();
  auto *volumeLabel = new QLabel(QStringLiteral("Vol"), volumePanel);
  volumeLabel->setObjectName(QStringLiteral("volumeLabel"));
  CommonUi::setTextStyle(volumeLabel, {CommonUi::ColorRole::DimText,
                                       CommonUi::FontScale::Xxs, true});
  volumeRow->addWidget(volumeLabel);
  m_volumeSlider = new QSlider(Qt::Horizontal, volumePanel);
  m_volumeSlider->setObjectName(QStringLiteral("volumeSlider"));
  m_volumeSlider->setRange(0, 100);
  m_volumeSlider->setValue(m_config.volumePercent);
  m_playback->setVolumePercent(m_config.volumePercent);
  m_volumeSlider->setFixedWidth(88);
  connect(m_volumeSlider, &QSlider::valueChanged, this, [this](int value) {
    m_playback->setVolumePercent(value);
    if (m_config.volumePercent != value) {
      m_config.volumePercent = value;
      m_config.save();
    }
  });
  volumeRow->addWidget(m_volumeSlider);
  row->addWidget(volumePanel);

  static_cast<QVBoxLayout *>(layout())->addLayout(row);
}

void MainWindow::setupShortcuts() {
  m_shortcuts = new CommonUi::ShortcutMap(this);
  m_shortcuts->add(
      QKeySequence(QStringLiteral("Ctrl+Shift+Up")),
      [this]() {
        m_timeline->moveClipsInStack(m_timelineWidget->selectedClipIds(), true);
      },
      QStringLiteral("Bring selected clips forward"));
  m_shortcuts->add(
      QKeySequence(QStringLiteral("Ctrl+Shift+Down")),
      [this]() {
        m_timeline->moveClipsInStack(m_timelineWidget->selectedClipIds(), false);
      },
      QStringLiteral("Send selected clips backward"));
  m_shortcuts->add(
      QKeySequence(Qt::Key_Space), [this]() { onSpacePressed(); },
      QStringLiteral("Play from last click / Pause"));
  m_shortcuts->add(
      QKeySequence(Qt::Key_Home), [this]() { m_playback->seekFrame(0); },
      QStringLiteral("Jump to start"));
  m_shortcuts->add(
      QKeySequence(Qt::Key_End),
      [this]() { m_playback->seekFrame(m_timeline->totalFrames()); },
      QStringLiteral("Jump to end"));
  m_shortcuts->add(QKeySequence(Qt::Key_L), m_loopBtn,
                   QStringLiteral("Toggle loop over selection"));
  m_shortcuts->add(
      QKeySequence(Qt::Key_Escape),
      [this]() { m_timelineWidget->clearSelection(); },
      QStringLiteral("Clear selection"));
}

void MainWindow::onSpacePressed() {
  if (!m_playback) {
    return;
  }
  if (m_playback->state() == ClipPlaybackEngine::State::Playing) {
    m_playback->pause();
    return;
  }
  if (m_timelineWidget && m_timelineWidget->lastPlayStartFrame().has_value()) {
    m_playback->seekFrame(*m_timelineWidget->lastPlayStartFrame());
  }
  m_playback->play();
}

void MainWindow::rebuildRecentMenu() {
  if (!m_recentMenu) {
    return;
  }
  m_recentMenu->clear();
  const QStringList entries = m_recentFiles.load();
  if (entries.isEmpty()) {
    QAction *empty = m_recentMenu->addAction(QStringLiteral("(Empty)"));
    empty->setEnabled(false);
    return;
  }
  for (const QString &path : entries) {
    m_recentMenu->addAction(QFileInfo(path).fileName(), this,
                            [this, path]() { openFile(path); });
  }
}

void MainWindow::openOrAppendFiles(const QStringList &filePaths) {
  QStringList existingFiles;
  QStringList projectFiles;
  for (const QString &path : filePaths) {
    if (path.trimmed().isEmpty() || !QFileInfo::exists(path)) {
      continue;
    }
    if (ProjectFile::isProjectFilePath(path) ||
        ProjectArchive::hasZipMagic(path)) {
      projectFiles.append(path);
    } else {
      existingFiles.append(path);
    }
  }
  if (!projectFiles.isEmpty()) {
    if (projectFiles.size() > 1 || !existingFiles.isEmpty()) {
      qCWarning(lcAudioEditor)
          << "opening only the first project from the dropped selection";
    }
    openProject(projectFiles.first());
    return;
  }
  if (existingFiles.isEmpty()) {
    return;
  }
  if (m_timeline->isEmpty()) {
    const QPointer<MainWindow> self(this);
    openFile(existingFiles.first(), [self, existingFiles]() {
      if (self) {
        self->appendFilesAsTracks(existingFiles, 1);
      }
    });
    return;
  }
  appendFilesAsTracks(existingFiles, 0);
}

void MainWindow::appendFilesAsTracks(const QStringList &filePaths, int index) {
  if (index < 0 || index >= filePaths.size()) {
    if (!m_timeline->clips().isEmpty()) {
      m_timelineWidget->selectClip(m_timeline->clips().last().id);
      m_timelineWidget->zoomToFit();
    }
    return;
  }
  const QPointer<MainWindow> self(this);
  appendClipFile(
      filePaths.at(index), 0, 0, true,
      [self, filePaths, index]() {
        if (self) {
          self->appendFilesAsTracks(filePaths, index + 1);
        }
      },
      /*deferViewUpdate=*/true);
}

void MainWindow::openFile(const QString &filePath, std::function<void()> done) {
  if (ProjectFile::isProjectFilePath(filePath) ||
      ProjectArchive::hasZipMagic(filePath)) {
    openProject(filePath);
    return;
  }
  if (filePath.trimmed().isEmpty() || !confirmDiscardIfDirty()) {
    if (done) {
      done();
    }
    return;
  }
  m_playback->stop();

  const QPointer<MainWindow> self(this);
  const int decodeSampleRate =
      m_config.automaticSampleRate ? 0 : m_config.sampleRate;
  AudioDecoder::decodeFileAsync(
      this, filePath, decodeSampleRate,
      [self, filePath, done = std::move(done)](DecodeResult res) {
        if (!self) {
          return;
        }
        if (!res.ok || !res.source) {
          CommonUi::showWarning(self, QStringLiteral("Could not open audio"),
                                res.error);
          if (done) {
            done();
          }
          return;
        }
        self->m_primaryFilePath = filePath;
        self->m_metadataSourcePath = filePath;
        self->m_savedMetadataSourcePath = filePath;
        self->m_projectMetadata = res.source->metadata;
        self->m_savedProjectMetadata = self->m_projectMetadata;
        self->m_currentClippingPolicy =
            std::clamp(self->m_config.clippingPolicy, 0, 2);
        self->m_exportBitDepth = 0;
        self->m_session->setProjectSettings(
            self->m_primaryFilePath, self->m_metadataSourcePath, self->m_projectMetadata, true,
            self->m_currentClippingPolicy, self->m_exportBitDepth);
        self->m_timeline->clear();
        self->resetLastEffect();
        self->releaseEmbeddedProjectState();
        self->m_timeline->setSampleRate(res.source->sampleRate);
        const quint64 id = self->m_timeline->appendSource(res.source);
        self->warnIfSourceExceedsFullScale(res.source);
        self->m_timeline->markClean();
        self->m_projectPath.clear();
        self->m_recoveredSession = false;
        qCDebug(lcAudioEditor) << "opened audio file" << filePath;
        self->m_playback->clearLastPlayStartFrame();
        self->m_timelineWidget->clearLastPlayStartFrame();
        self->m_playback->seekFrame(0);
        self->m_timelineWidget->clearSelection();
        self->m_timelineWidget->selectClip(id);
        self->m_timelineWidget->zoomToFit();
        self->m_recentFiles.remember(filePath);
        self->rebuildRecentMenu();
        self->m_config.lastOpenDir = QFileInfo(filePath).absolutePath();
        self->m_config.save();
        self->updateWindowTitle();
        self->updateStatusText();
        if (done) {
          done();
        }
      });
}

void MainWindow::appendClipFile(const QString &filePath, quint64 targetTrackId,
                                qint64 targetFrame, bool createNewTrack,
                                std::function<void()> done,
                                bool deferViewUpdate) {
  if (filePath.trimmed().isEmpty()) {
    if (done) {
      done();
    }
    return;
  }
  const bool adoptFirstSourceRate =
      m_timeline->isEmpty() && m_projectPath.isEmpty();
  const int decodeSampleRate =
      adoptFirstSourceRate && m_config.automaticSampleRate
          ? 0
          : (adoptFirstSourceRate ? m_config.sampleRate
                                  : m_timeline->sampleRate());
  const QPointer<MainWindow> self(this);
  AudioDecoder::decodeFileAsync(
      this, filePath, decodeSampleRate,
      [self, filePath, targetTrackId, targetFrame, createNewTrack,
       adoptFirstSourceRate, done = std::move(done),
       deferViewUpdate](DecodeResult res) {
        if (!self) {
          return;
        }
        if (!res.ok || !res.source) {
          CommonUi::showWarning(self, QStringLiteral("Could not load clip"),
                                res.error);
          if (done) {
            done();
          }
          return;
        }
        if (self->m_primaryFilePath.isEmpty()) {
          self->m_primaryFilePath = filePath;
          self->m_metadataSourcePath = filePath;
          self->m_projectMetadata = res.source->metadata;
          self->m_currentClippingPolicy =
              std::clamp(self->m_config.clippingPolicy, 0, 2);
          self->m_exportBitDepth = 0;
          self->m_session->setProjectSettings(
              self->m_primaryFilePath, self->m_metadataSourcePath, self->m_projectMetadata, true,
              self->m_currentClippingPolicy, self->m_exportBitDepth);
        }
        if (adoptFirstSourceRate) {
          self->m_timeline->setSampleRate(res.source->sampleRate);
        }
        quint64 id = 0;
        if (createNewTrack) {
          id = self->m_timeline->appendSourceToNewTrack(res.source);
        } else {
          const quint64 resolvedTrack =
              targetTrackId != 0 ? targetTrackId
                                 : self->m_timelineWidget->activeTrackId();
          if (targetFrame >= 0) {
            const qint64 start =
                self->m_timeline->clipsOnTrack(resolvedTrack).isEmpty()
                    ? 0
                    : targetFrame;
            id = self->m_timeline->insertSourceAt(res.source, start,
                                                  resolvedTrack);
          } else {
            id = self->m_timeline->appendSource(res.source, resolvedTrack);
          }
        }
        self->warnIfSourceExceedsFullScale(res.source);
        if (!deferViewUpdate) {
          self->m_timelineWidget->selectClip(id);
          self->m_timelineWidget->zoomToFit();
        }
        qCDebug(lcAudioEditor)
            << "appended audio source" << filePath << "PCM bytes"
            << static_cast<quint64>(res.source->samples.size()) * sizeof(float)
            << "track count" << self->m_timeline->tracks().size();
        self->m_recentFiles.remember(filePath);
        self->rebuildRecentMenu();
        CommonUi::InAppToast::post(self, QStringLiteral("Clip added"),
                                   QFileInfo(filePath).fileName());
        if (done) {
          done();
        }
      });
}

void MainWindow::onOpenClicked() {
  const QString chosen = QFileDialog::getOpenFileName(
      this, QStringLiteral("Open Audio File"), m_config.lastOpenDir,
      AudioDecoder::fileDialogFilter());
  if (!chosen.isEmpty()) {
    openFile(chosen);
  }
}

void MainWindow::onAddClipClicked() {
  const QString chosen = QFileDialog::getOpenFileName(
      this, QStringLiteral("Add Audio Clip"), m_config.lastOpenDir,
      AudioDecoder::fileDialogFilter());
  if (!chosen.isEmpty()) {
    appendClipFile(chosen, m_timelineWidget->activeTrackId(), -1, false);
  }
}

void MainWindow::onAddTrackWithAudioClicked() {
  const QString chosen = QFileDialog::getOpenFileName(
      this, QStringLiteral("Import Audio to New Track"), m_config.lastOpenDir,
      AudioDecoder::fileDialogFilter());
  if (!chosen.isEmpty()) {
    appendClipFile(chosen, 0, 0, true);
  }
}

bool MainWindow::isOriginalSourceFile(const QString &filePath) const {
  const QString target = CommonUi::PathUtils::cleanCanonical(filePath);
  if (target.isEmpty()) {
    return false;
  }
  if (!m_primaryFilePath.isEmpty() &&
      CommonUi::PathUtils::cleanCanonical(m_primaryFilePath) == target) {
    return true;
  }
  if (m_timeline) {
    for (const AudioClip &clip : m_timeline->clips()) {
      if (clip.source && !clip.source->filePath.isEmpty() &&
          CommonUi::PathUtils::cleanCanonical(clip.source->filePath) ==
              target) {
        return true;
      }
    }
  }
  return false;
}

void MainWindow::onOpenProjectClicked() {
  const QString chosen = QFileDialog::getOpenFileName(
      this, QStringLiteral("Open Project"), projectDialogDirectory(),
      ProjectFile::fileDialogFilter());
  if (!chosen.isEmpty()) {
    openProject(chosen);
  }
}

void MainWindow::onSaveProjectClicked() {
  if (m_projectPath.isEmpty() || !QFileInfo::exists(m_projectPath)) {
    onSaveProjectAsClicked();
    return;
  }
  saveProjectTo(m_projectPath);
}

void MainWindow::onSaveProjectAsClicked() {
  const QString suggested =
      QDir(projectDialogDirectory()).filePath(defaultProjectFileName());
  QString target =
      QFileDialog::getSaveFileName(this, QStringLiteral("Save Project"),
                                   suggested, ProjectFile::fileDialogFilter());
  if (target.isEmpty()) {
    return;
  }
  if (QFileInfo(target).suffix().isEmpty()) {
    target += QStringLiteral(".mue");
  }
  saveProjectTo(target);
}

void MainWindow::onExportAsClicked() {
  if (m_timeline->isEmpty()) {
    return;
  }
  const QString baseName =
      m_primaryFilePath.isEmpty()
          ? QStringLiteral("edited")
          : QFileInfo(m_primaryFilePath).completeBaseName() +
                QStringLiteral(" (edited)");
  const QString base = QDir(m_config.lastExportDir).filePath(baseName + QStringLiteral(".mp3"));

  QFileDialog dialog(this, QStringLiteral("Export Audio"), base,
                     AudioDecoder::fileDialogFilter());
  dialog.setAcceptMode(QFileDialog::AcceptSave);
  dialog.setDefaultSuffix(QStringLiteral("mp3"));
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }
  const QString target = dialog.selectedFiles().value(0);
  if (target.isEmpty()) {
    return;
  }
  if (isOriginalSourceFile(target)) {
    CommonUi::showWarning(
        this, QStringLiteral("Cannot overwrite original file"),
        QStringLiteral(
            "Refusing to overwrite the original source file \"%1\".\n"
            "Please choose a different file name.")
            .arg(QFileInfo(target).fileName()));
    return;
  }
  m_config.lastExportDir = QFileInfo(target).absolutePath();
  m_config.save();
  exportToPath(target, false);
}

void MainWindow::exportToPath(const QString &outputPath,
                              bool overwritingOriginal) {
  if (isOriginalSourceFile(outputPath)) {
    CommonUi::showWarning(
        this, QStringLiteral("Cannot overwrite original file"),
        QStringLiteral(
            "Refusing to overwrite the original source file \"%1\".\n"
            "Please choose a different file name.")
            .arg(QFileInfo(outputPath).fileName()));
    return;
  }

  ExportOptions options;
  options.outputPath = outputPath;
  options.clippingPolicy = static_cast<ExportClippingPolicy>(
      std::clamp(m_currentClippingPolicy, 0, 2));
  options.preserveMtime = overwritingOriginal;
  options.metadata = m_projectMetadata;

  QApplication::setOverrideCursor(Qt::WaitCursor);
  const QPointer<MainWindow> self(this);
  AudioExporter::exportClipsAsync(
      this, *m_timeline, options, [self, outputPath](ExportResult res) {
        QApplication::restoreOverrideCursor();
        if (!self) {
          return;
        }
        if (!res.ok) {
          CommonUi::showWarning(self, QStringLiteral("Export failed"),
                                res.error);
          return;
        }
        QString msg =
            res.clipped
                ? QStringLiteral("Exported with clipping policy applied")
                : QFileInfo(outputPath).fileName();
        if (!res.warnings.isEmpty()) {
          msg += QStringLiteral(" · %1").arg(
              res.warnings.join(QStringLiteral(", ")));
        }
        CommonUi::InAppToast::post(self, QStringLiteral("Exported audio"), msg);
        qCDebug(lcAudioEditor) << "exported audio to" << outputPath;
      });
}

bool MainWindow::openProject(const QString &filePath, bool recoveredSession) {
  if (filePath.trimmed().isEmpty()) {
    return false;
  }
  if (!confirmDiscardIfDirty()) {
    m_restoredSessionDirectory.clear();
    return false;
  }

  ProjectData data;
  QString error;
  std::shared_ptr<QTemporaryDir> embeddedDir;
  QHash<QString, QString> sourceEntries;
  bool readOk = false;
  if (recoveredSession) {
    readOk = ProjectFile::read(filePath, &data, &error);
  } else if (!ProjectArchive::hasZipMagic(filePath)) {
    error = QStringLiteral("Not a .mue project archive");
  } else {
    embeddedDir = std::make_shared<QTemporaryDir>(
        QDir::tempPath() + QStringLiteral("/audioeditor-mue-XXXXXX"));
    if (!embeddedDir->isValid()) {
      error = QStringLiteral(
          "Cannot create the temporary folder for embedded audio");
    } else {
      readOk = ProjectArchive::read(filePath, embeddedDir->path(), &data,
                                    &sourceEntries, &error);
    }
  }
  if (!readOk) {
    qCWarning(lcAudioEditor) << "cannot read project" << filePath << error;
    CommonUi::showWarning(this, QStringLiteral("Could not open project"),
                          error);
    m_restoredSessionDirectory.clear();
    emit projectOpenFailed(filePath, error);
    return false;
  }

  m_playback->stop();
  const QPointer<MainWindow> self(this);
  const QStringList paths = ProjectFile::sourcePaths(data.state);
  auto decoded =
      std::make_shared<QHash<QString, std::shared_ptr<const AudioSource>>>();
  auto failures = std::make_shared<QStringList>();
  QStringList pathsToDecode;
  const QString oldEmbeddedRoot =
      m_embeddedAudioDir ? m_embeddedAudioDir->path() : QString();
  const auto insideOldEmbedded = [&oldEmbeddedRoot](const QString &path) {
    if (oldEmbeddedRoot.isEmpty()) {
      return false;
    }
    const QString relative = QDir(oldEmbeddedRoot).relativeFilePath(path);
    return !relative.startsWith(QStringLiteral("..")) &&
           !QDir::isAbsolutePath(relative);
  };
  for (const AudioClip &clip : m_timeline->clips()) {
    const std::shared_ptr<const AudioSource> &source = clip.source;
    if (!source || source->filePath.isEmpty() ||
        source->sampleRate != data.sampleRate || source->sourceFileSize < 0 ||
        source->sourceFileMtimeMs < 0 || insideOldEmbedded(source->filePath)) {
      continue;
    }
    const QFileInfo currentFile(source->filePath);
    if (!currentFile.isFile() || currentFile.size() != source->sourceFileSize ||
        currentFile.lastModified().toMSecsSinceEpoch() !=
            source->sourceFileMtimeMs) {
      continue;
    }
    decoded->insert(source->filePath, source);
  }
  for (const QString &path : paths) {
    if (!decoded->contains(path)) {
      pathsToDecode.append(path);
    }
  }

  const auto finish = [self, data, filePath, decoded, failures,
                       recoveredSession, embeddedDir, sourceEntries]() {
    if (!self) {
      return;
    }
    if (!failures->isEmpty()) {
      const QString message = QStringLiteral("Missing audio:\n%1")
                                  .arg(failures->join(QLatin1Char('\n')));
      qCWarning(lcAudioEditor) << "project is missing audio" << *failures;
      CommonUi::showWarning(self, QStringLiteral("Could not open project"),
                            message);
      self->m_restoredSessionDirectory.clear();
      emit self->projectOpenFailed(filePath, message);
      return;
    }
    TimelineState state = data.state;
    QString bindError;
    if (!ProjectFile::bindSources(&state, *decoded, &bindError)) {
      qCWarning(lcAudioEditor) << "cannot bind project audio:" << bindError;
      CommonUi::showWarning(self, QStringLiteral("Could not open project"),
                            bindError);
      self->m_restoredSessionDirectory.clear();
      emit self->projectOpenFailed(filePath, bindError);
      return;
    }

    const AudioClip *primaryClip = nullptr;
    if (!data.primarySourcePath.isEmpty()) {
      for (const AudioClip &clip : state.clips) {
        if (clip.source && clip.source->filePath == data.primarySourcePath) {
          primaryClip = &clip;
          break;
        }
      }
    }
    if (!primaryClip) {
      for (const AudioClip &clip : state.clips) {
        if (clip.source) {
          primaryClip = &clip;
          break;
        }
      }
    }
    const QString requestedMetadataPath = data.metadataSourcePath.isEmpty()
                                             ? data.primarySourcePath
                                             : data.metadataSourcePath;
    const AudioClip *metadataClip = nullptr;
    if (!requestedMetadataPath.isEmpty()) {
      for (const AudioClip &clip : state.clips) {
        if (clip.source && clip.source->filePath == requestedMetadataPath) {
          metadataClip = &clip;
          break;
        }
      }
    }
    if (!metadataClip) {
      metadataClip = primaryClip;
    }
    self->m_primaryFilePath =
        !data.primarySourcePath.isEmpty()
            ? data.primarySourcePath
            : (primaryClip ? primaryClip->source->filePath : QString());
    self->m_metadataSourcePath =
        metadataClip ? metadataClip->source->filePath : QString();
    self->m_projectMetadata =
        metadataClip ? metadataClip->source->metadata : TrackMetadata();
    if (data.hasMetadataSnapshot) {
      self->m_projectMetadata.properties = data.metadataSnapshot.properties;
      if (data.hasMetadataPicturesSnapshot) {
        self->m_projectMetadata.pictures = data.metadataSnapshot.pictures;
      }
    }
    {
      QSignalBlocker blocker(self->m_metadataSourceCombo);
      self->m_metadataSourceCombo->clear();
    }
    self->m_currentClippingPolicy =
        data.hasExportSettings
            ? data.clippingPolicy
            : std::clamp(self->m_config.clippingPolicy, 0, 2);
    self->m_exportBitDepth = data.exportBitDepth;
    self->m_session->setProjectSettings(
        self->m_primaryFilePath, self->m_metadataSourcePath, self->m_projectMetadata,
        data.hasMetadataSnapshot || metadataClip != nullptr,
        self->m_currentClippingPolicy, self->m_exportBitDepth);

    self->m_timeline->restoreState(state, data.sampleRate, data.nextTrackId,
                                   data.nextClipId);
    self->resetLastEffect();
    self->releaseEmbeddedProjectState();
    self->m_embeddedAudioDir = embeddedDir;
    self->m_embeddedSourceEntries = sourceEntries;
    self->m_projectPath = recoveredSession ? QString() : filePath;
    self->m_recoveredSession = recoveredSession;
    self->m_timeline->markClean();
    self->m_savedMetadataSourcePath = self->m_metadataSourcePath;
    self->m_savedProjectMetadata = self->m_projectMetadata;
    self->m_playback->clearLastPlayStartFrame();
    self->m_timelineWidget->clearLastPlayStartFrame();
    self->m_playback->seekFrame(0);
    self->m_timelineWidget->clearSelection();
    self->m_timelineWidget->zoomToFit();
    if (!recoveredSession) {
      self->m_config.lastProjectDir = QFileInfo(filePath).absolutePath();
      self->m_config.save();
    }
    self->updateWindowTitle();
    self->updateStatusText();
    qCDebug(lcAudioEditor) << "opened project" << filePath << "with"
                           << state.tracks.size() << "track(s) and"
                           << state.clips.size() << "clip(s)";
    CommonUi::InAppToast::post(
        self,
        recoveredSession ? QStringLiteral("Session restored")
                         : QStringLiteral("Project opened"),
        recoveredSession ? QStringLiteral("Save it as a project with Ctrl+S")
                         : QFileInfo(filePath).fileName());
    emit self->projectOpened(filePath);
    self->discardRestoredSessionDirectory();
  };

  if (pathsToDecode.isEmpty()) {
    finish();
    return true;
  }

  decodeProjectSourcesSequentially(self, pathsToDecode, 0, data.sampleRate,
                                   decoded, failures, finish);
  qCDebug(lcAudioEditor) << "loading project" << filePath << "from"
                         << paths.size() << "audio file(s), reusing"
                         << (paths.size() - pathsToDecode.size())
                         << "decoded source(s)";
  return true;
}

bool MainWindow::saveProjectTo(const QString &filePath) {
  if (filePath.trimmed().isEmpty()) {
    return false;
  }
  if (!ProjectFile::isProjectFilePath(filePath)) {
    CommonUi::showWarning(
        this, QStringLiteral("Could not save project"),
        QStringLiteral("Projects are saved as .mue archives."));
    return false;
  }
  if (m_session) {
    m_session->setProjectSettings(m_primaryFilePath, m_metadataSourcePath, m_projectMetadata,
                                  !m_metadataSourcePath.isEmpty(),
                                  m_currentClippingPolicy, m_exportBitDepth);
  }

  QString error;
  QHash<QString, QString> writtenEntries;
  bool saved;
  if (m_config.embedAudioInProject) {
    saved =
        ProjectArchive::write(filePath, currentProjectData(),
                              m_embeddedSourceEntries, &writtenEntries, &error);
    if (saved) {
      m_embeddedSourceEntries = writtenEntries;
    }
  } else {
    saved =
        ProjectArchive::writeReferenced(filePath, currentProjectData(), &error);
    m_embeddedSourceEntries.clear();
    m_embeddedAudioDir.reset();
  }
  if (!saved) {
    qCWarning(lcAudioEditor) << "cannot save project" << filePath << error;
    CommonUi::showWarning(this, QStringLiteral("Could not save project"),
                          error);
    return false;
  }

  m_projectPath = filePath;
  m_recoveredSession = false;
  m_timeline->markClean();
  m_savedMetadataSourcePath = m_metadataSourcePath;
  m_savedProjectMetadata = m_projectMetadata;
  m_config.lastProjectDir = QFileInfo(filePath).absolutePath();
  m_config.save();
  updateWindowTitle();
  qCDebug(lcAudioEditor) << "saved project to" << filePath;
  CommonUi::InAppToast::post(this, QStringLiteral("Project saved"),
                             QFileInfo(filePath).fileName());
  return true;
}

ProjectData MainWindow::currentProjectData() const {
  ProjectData data;
  data.sampleRate = m_timeline->sampleRate();
  data.nextTrackId = m_timeline->nextTrackId();
  data.nextClipId = m_timeline->nextClipId();
  data.primarySourcePath = m_primaryFilePath;
  data.metadataSourcePath = m_metadataSourcePath;
  data.metadataSnapshot = m_projectMetadata;
  data.hasMetadataSnapshot = !m_metadataSourcePath.isEmpty();
  data.clippingPolicy = m_currentClippingPolicy;
  data.exportBitDepth = m_exportBitDepth;
  data.state = m_timeline->state();
  return data;
}

void MainWindow::refreshMetadataSourceCombo() {
  if (!m_timeline || !m_metadataSourceCombo) {
    return;
  }

  QStringList sourcePaths;
  for (const AudioClip &clip : m_timeline->clips()) {
    if (clip.source && !clip.source->filePath.isEmpty() &&
        !sourcePaths.contains(clip.source->filePath)) {
      sourcePaths.append(clip.source->filePath);
    }
  }

  QStringList displayedPaths;
  for (int index = 0; index < m_metadataSourceCombo->count(); ++index) {
    displayedPaths.append(m_metadataSourceCombo->itemData(index).toString());
  }

  QSignalBlocker blocker(m_metadataSourceCombo);
  if (displayedPaths != sourcePaths) {
    m_metadataSourceCombo->clear();
    for (const QString &path : sourcePaths) {
      const AudioSource *source = nullptr;
      for (const AudioClip &clip : m_timeline->clips()) {
        if (clip.source && clip.source->filePath == path) {
          source = clip.source.get();
          break;
        }
      }
      if (!source) {
        continue;
      }
      const TrackMetadata &metadata =
          path == m_metadataSourcePath ? m_projectMetadata : source->metadata;
      m_metadataSourceCombo->addItem(metadataSourceIcon(metadata),
                                     metadataSourceLabel(path, metadata), path);
    }
  }

  QString selectedPath;
  bool automatic = false;
  if (sourcePaths.contains(m_metadataSourcePath)) {
    selectedPath = m_metadataSourcePath;
  } else if (sourcePaths.contains(m_primaryFilePath)) {
    selectedPath = m_primaryFilePath;
  } else if (!sourcePaths.isEmpty()) {
    selectedPath = sourcePaths.first();
    // Nobody picked this source: it is the only one available. Record it so
    // the metadata combo has a value, but do not turn that into unsaved work.
    automatic = true;
  }

  const int selectedIndex =
      selectedPath.isEmpty() ? -1 : m_metadataSourceCombo->findData(selectedPath);
  m_metadataSourceCombo->setCurrentIndex(selectedIndex);
  updateMetadataSourcePopupWidth(m_metadataSourceCombo);
  setMetadataSourcePath(selectedPath);
  if (automatic) {
    m_savedMetadataSourcePath = m_metadataSourcePath;
    m_savedProjectMetadata = m_projectMetadata;
  }
}

void MainWindow::setMetadataSourcePath(const QString &path, bool forceRefresh) {
  if (!forceRefresh && path == m_metadataSourcePath) {
    return;
  }

  const AudioSource *source = nullptr;
  if (!path.isEmpty()) {
    for (const AudioClip &clip : m_timeline->clips()) {
      if (clip.source && clip.source->filePath == path) {
        source = clip.source.get();
        break;
      }
    }
    if (!source) {
      return;
    }
  }

  m_metadataSourcePath = source ? path : QString();
  m_projectMetadata = source ? source->metadata : TrackMetadata();
  if (m_session) {
    m_session->setProjectSettings(m_primaryFilePath, m_metadataSourcePath, m_projectMetadata,
                                  !m_metadataSourcePath.isEmpty(), m_currentClippingPolicy,
                                  m_exportBitDepth);
  }
  updateWindowTitle();
}

void MainWindow::releaseEmbeddedProjectState() {
  m_embeddedSourceEntries.clear();
  m_embeddedAudioDir.reset();
}

QString MainWindow::projectDialogDirectory() const {
  if (!m_config.lastProjectDir.isEmpty()) {
    return m_config.lastProjectDir;
  }
  if (!m_config.lastOpenDir.isEmpty()) {
    return m_config.lastOpenDir;
  }
  return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
}

QString MainWindow::defaultProjectFileName() const {
  if (!m_projectPath.isEmpty()) {
    return QFileInfo(m_projectPath).fileName();
  }
  if (!m_primaryFilePath.isEmpty()) {
    return QFileInfo(m_primaryFilePath).completeBaseName() +
           QStringLiteral(".mue");
  }
  return QStringLiteral("untitled.mue");
}

void MainWindow::onOfferSessionRecovery() {
  if (qEnvironmentVariable("AUDIOEDITOR_SESSION_RECOVERY") ==
      QStringLiteral("0")) {
    return;
  }
  const QList<SessionStore::RecoverableSession> sessions =
      SessionStore::listRecoverable(SessionStore::defaultRootDirectory());
  if (sessions.isEmpty()) {
    return;
  }
  qCDebug(lcAudioEditor) << "found" << sessions.size()
                         << "recoverable session(s)";
  SessionRecoveryDialog dialog(sessions, this);
  if (dialog.exec() != QDialog::Accepted) {
    return;
  }
  const QString directory = dialog.selectedDirectory();
  if (directory.isEmpty()) {
    return;
  }
  qCDebug(lcAudioEditor) << "restoring crashed session" << directory;
  m_restoredSessionDirectory = directory;
  openProject(SessionStore::projectFilePathIn(directory),
              /*recoveredSession=*/true);
}

void MainWindow::warnIfSourceExceedsFullScale(
    const std::shared_ptr<const AudioSource> &source) {
  if (!source || !source->exceedsFullScale()) {
    return;
  }
  const QString name = source->displayName.isEmpty()
                           ? QFileInfo(source->filePath).fileName()
                           : source->displayName;
  const double peakDb = source->peakDbfs();
  qCDebug(lcAudioEditor) << "source peaks above full scale" << source->filePath
                         << peakDb << "dBFS";
  CommonUi::InAppToast::post(
      this, QStringLiteral("Audio peaks above 0 dBFS"),
      QStringLiteral("\"%1\" peaks at %2%3 dBFS. Normalize the clip to -1 dBFS "
                     "(or lower Vol) to leave headroom.")
          .arg(name)
          .arg(peakDb >= 0.0 ? QStringLiteral("+") : QString())
          .arg(peakDb, 0, 'f', 1));
}

void MainWindow::discardRestoredSessionDirectory() {
  if (m_restoredSessionDirectory.isEmpty()) {
    return;
  }
  QDir(m_restoredSessionDirectory).removeRecursively();
  m_restoredSessionDirectory.clear();
}

void MainWindow::onSettingsClicked() {
  const int savedDefaultPolicy = m_config.clippingPolicy;
  m_config.clippingPolicy = m_currentClippingPolicy;
  SettingsDialog dlg(&m_config, this);
  bool saved = false;
  connect(&dlg, &SettingsDialog::configSaved, this, [this, &saved]() {
    saved = true;
    m_currentClippingPolicy = std::clamp(m_config.clippingPolicy, 0, 2);
    if (m_session) {
      m_session->setProjectSettings(m_primaryFilePath, m_metadataSourcePath, m_projectMetadata,
                                    !m_metadataSourcePath.isEmpty(),
                                    m_currentClippingPolicy, m_exportBitDepth);
    }
  });
  dlg.exec();
  if (!saved) {
    m_config.clippingPolicy = savedDefaultPolicy;
  }
}

void MainWindow::onRenameClip(quint64 clipId) {
  const AudioClip *clip = m_timeline->clipById(clipId);
  if (!clip) {
    return;
  }
  bool accepted = false;
  const QString name = QInputDialog::getText(
      this, QStringLiteral("Rename Clip"), QStringLiteral("Clip name:"),
      QLineEdit::Normal, clip->name, &accepted);
  if (accepted) {
    m_timeline->setClipName(clipId, name);
  }
}

void MainWindow::onRenameTrackSection(quint64 trackId) {
  const AudioTrack *track = m_timeline->trackById(trackId);
  if (!track) {
    return;
  }
  bool accepted = false;
  const QString name = QInputDialog::getText(
      this, QStringLiteral("Rename Track Section"),
      QStringLiteral("Track name:"), QLineEdit::Normal, track->name, &accepted);
  if (accepted) {
    m_timeline->setTrackName(trackId, name);
  }
}

void MainWindow::onSplitAtLastClick() {
  const quint64 trackId = m_timelineWidget->activeTrackId();
  if (m_timelineWidget->hasSelection()) {
    m_timeline->splitAtSelection(m_timelineWidget->selectionStartFrame(),
                                 m_timelineWidget->selectionEndFrame(),
                                 m_timelineWidget->selectionTrackIds());
    return;
  }
  const auto splitAnchor = m_timelineWidget->lastPlayStartFrame();
  if (!splitAnchor.has_value()) {
    return;
  }
  const qint64 frame = *splitAnchor;
  const AudioClip *clip = m_timeline->clipAtFrame(frame, trackId);
  if (!clip) {
    clip = m_timeline->clipAtFrame(frame);
  }
  if (clip) {
    m_timeline->splitClipAt(clip->id, frame);
  }
}

void MainWindow::onCopySelection() {
  const quint64 trackId = m_timelineWidget->activeTrackId();
  QList<AudioClip> copied;
  QList<quint64> copiedTrackIds;
  if (m_timelineWidget->hasSelection()) {
    copiedTrackIds = m_timelineWidget->selectionTrackIds();
    copied = m_timeline->copyRange(m_timelineWidget->selectionStartFrame(),
                                   m_timelineWidget->selectionEndFrame(),
                                   copiedTrackIds,
                                   m_timelineWidget->selectedClipId());
  } else {
    copiedTrackIds.append(trackId);
    copied = m_timeline->copyRange(0, 0, trackId,
                                   m_timelineWidget->selectedClipId());
  }
  if (!copied.isEmpty()) {
    m_clipboardClips = std::move(copied);
    m_clipboardTrackIds = std::move(copiedTrackIds);
    CommonUi::InAppToast::post(
        this, QStringLiteral("Copied"),
        QStringLiteral("%1 clip slice(s)").arg(m_clipboardClips.size()));
  }
}

void MainWindow::onCutSelection() {
  onCopySelection();
  if (m_timelineWidget->hasSelection()) {
    onDeleteSelection(true);
  } else if (const quint64 id = m_timelineWidget->selectedClipId()) {
    m_timeline->removeClip(id);
  }
}

void MainWindow::onPasteSelection() {
  if (m_clipboardClips.isEmpty()) {
    return;
  }
  const quint64 trackId = m_timelineWidget->activeTrackId();
  const qint64 targetFrame = m_timeline->clipsOnTrack(trackId).isEmpty()
                                 ? (m_playback->positionFrame())
                                 : m_playback->positionFrame();
  const quint64 targetTrackId = m_clipboardTrackIds.size() > 1 ? 0 : trackId;
  if (m_timeline->pasteClips(m_clipboardClips, targetFrame, targetTrackId)) {
    updateStatusText();
  }
}

void MainWindow::onDeleteSelection(bool ripple) {
  if (m_timelineWidget->hasSelection()) {
    const qint64 s = m_timelineWidget->selectionStartFrame();
    const qint64 e = m_timelineWidget->selectionEndFrame();
    if (m_timeline->deleteRange(s, e, ripple,
                                m_timelineWidget->selectionTrackIds())) {
      m_timelineWidget->clearSelection();
      m_playback->seekFrame(s);
    }
    return;
  }
  const quint64 clipId = m_timelineWidget->selectedClipId();
  if (clipId != 0) {
    m_timeline->removeClip(clipId);
  }
}

void MainWindow::onAmplifyDialog() {
  if (m_timeline->isEmpty()) {
    return;
  }
  QDialog dlg(this);
  dlg.setWindowTitle(QStringLiteral("Amplify"));
  auto *layout = CommonUi::initDialog(&dlg, QStringLiteral("Amplify"), 320, 0);

  auto *spin = new QDoubleSpinBox(&dlg);
  spin->setObjectName(QStringLiteral("amplifyGainSpin"));
  spin->setRange(-36.0, 36.0);
  spin->setSingleStep(0.5);
  spin->setDecimals(1);
  spin->setSuffix(QStringLiteral(" dB"));
  layout->addWidget(new QLabel(QStringLiteral("Gain change (+/- dB):"), &dlg));
  layout->addWidget(spin);

  QPushButton *ok =
      CommonUi::addDialogButtons(layout, &dlg, QStringLiteral("Apply"));
  ok->setObjectName(QStringLiteral("amplifyApplyButton"));
  connect(ok, &QPushButton::clicked, &dlg, &QDialog::accept);
  if (dlg.exec() != QDialog::Accepted) {
    return;
  }

  applyAmplifyEffect(spin->value());
}

void MainWindow::onRemoveSilenceDialog() {
  if (m_timeline->isEmpty()) {
    return;
  }
  RemoveSilenceOptions initial = m_lastRemoveSilenceOptions;
  const ProcessingDialogSelection selection =
      initialProcessingDialogSelection(m_timeline, m_timelineWidget);
  initial.selectedTrackIds = selection.trackIds;
  initial.rangeStartFrame = selection.rangeStartFrame;
  initial.rangeEndFrame = selection.rangeEndFrame;

  RemoveSilenceDialog dlg(m_timeline, initial, this);
  if (dlg.exec() != QDialog::Accepted) {
    return;
  }

  const RemoveSilenceOptions chosen = dlg.options();
  m_lastRemoveSilenceOptions = chosen;
  m_lastRemoveSilenceOptions.selectedTrackIds.clear();
  m_lastRemoveSilenceOptions.rangeStartFrame = 0;
  m_lastRemoveSilenceOptions.rangeEndFrame = -1;

  RemoveSilenceResult result;
  if (!m_timeline->removeSilence(chosen, &result)) {
    CommonUi::InAppToast::post(
        this, QStringLiteral("Remove Silence"),
        QStringLiteral("No matching silent fragments found."));
    return;
  }

  if (m_timelineWidget->hasSelection()) {
    m_timelineWidget->clearSelection();
  }
  if (m_playback->positionFrame() > m_timeline->totalFrames()) {
    m_playback->seekFrame(m_timeline->totalFrames());
  }
  updateStatusText();

  const double removedSec =
      m_timeline->sampleRate() > 0
          ? static_cast<double>(result.totalFramesRemoved) /
                m_timeline->sampleRate()
          : 0.0;
  CommonUi::InAppToast::post(this, QStringLiteral("Silence removed"),
                             QStringLiteral("%1 fragment(s) · %2 s")
                                 .arg(result.regions.size())
                                 .arg(removedSec, 0, 'f', 2));
}

void MainWindow::onAmplifySilenceDialog() {
  if (m_timeline->isEmpty() || !m_timelineWidget->hasSelection()) {
    CommonUi::InAppToast::post(
        this, QStringLiteral("Amplify Silence"),
        QStringLiteral("Select a range on the timeline first."));
    return;
  }
  AmplifySilenceOptions initial = m_lastAmplifySilenceOptions;
  initial.selectedTrackIds = m_timelineWidget->selectionTrackIds();
  if (initial.selectedTrackIds.isEmpty()) {
    if (m_timelineWidget->activeTrackId() != 0) {
      initial.selectedTrackIds = {m_timelineWidget->activeTrackId()};
    } else if (m_timeline->defaultTrackId() != 0) {
      initial.selectedTrackIds = {m_timeline->defaultTrackId()};
    }
  }
  initial.rangeStartFrame = m_timelineWidget->selectionStartFrame();
  initial.rangeEndFrame = m_timelineWidget->selectionEndFrame();

  AmplifySilenceDialog dlg(m_timeline, initial, this);
  if (dlg.exec() != QDialog::Accepted) {
    return;
  }

  const AmplifySilenceOptions chosen = dlg.options();
  m_lastAmplifySilenceOptions = chosen;
  m_lastAmplifySilenceOptions.selectedTrackIds.clear();
  m_lastAmplifySilenceOptions.rangeStartFrame = 0;
  m_lastAmplifySilenceOptions.rangeEndFrame = 0;

  AmplifySilenceResult result;
  if (!m_timeline->amplifySilence(chosen, &result)) {
    CommonUi::InAppToast::post(
        this, QStringLiteral("Amplify Silence"),
        QStringLiteral("No quiet regions in selection needed boosting."));
    return;
  }
  updateStatusText();
  CommonUi::InAppToast::post(this, QStringLiteral("Silence amplified"),
                             QStringLiteral("%1 region(s) boosted (max +%2 dB)")
                                 .arg(result.regionsModified)
                                 .arg(result.maxBoostAppliedDb, 0, 'f', 1));
}

void MainWindow::onRemoveClippingDialog() {
  if (m_timeline->isEmpty()) {
    return;
  }
  RemoveClippingOptions initial = m_lastRemoveClippingOptions;
  const ProcessingDialogSelection selection =
      initialProcessingDialogSelection(m_timeline, m_timelineWidget);
  initial.selectedTrackIds = selection.trackIds;
  initial.rangeStartFrame = selection.rangeStartFrame;
  initial.rangeEndFrame = selection.rangeEndFrame;

  RemoveClippingDialog dlg(m_timeline, initial, this);
  if (dlg.exec() != QDialog::Accepted) {
    return;
  }

  const RemoveClippingOptions chosen = dlg.options();
  m_lastRemoveClippingOptions = chosen;
  m_lastRemoveClippingOptions.selectedTrackIds.clear();
  m_lastRemoveClippingOptions.rangeStartFrame = 0;
  m_lastRemoveClippingOptions.rangeEndFrame = -1;

  if (!m_timeline->removeClipping(chosen)) {
    CommonUi::InAppToast::post(
        this, QStringLiteral("Remove Clipping & Distortion"),
        QStringLiteral("No audio in the selected range to repair."));
    return;
  }
  updateStatusText();
  CommonUi::InAppToast::post(
      this, QStringLiteral("Repairing audio…"),
      QStringLiteral("Removing clipping & distortion in background"));
}

void MainWindow::applyAmplifyEffect(double gainDb) {
  bool applied = false;
  if (m_timelineWidget->hasSelection()) {
    applied =
        m_timeline->amplifyRange(m_timelineWidget->selectionStartFrame(),
                                 m_timelineWidget->selectionEndFrame(), gainDb,
                                 m_timelineWidget->selectionTrackIds());
  } else if (const AudioClip *clip =
                 m_timeline->clipById(m_timelineWidget->selectedClipId())) {
    applied = m_timeline->setClipGainDb(clip->id, clip->gainDb + gainDb);
  }
  if (applied) {
    m_lastEffect.kind = LastEffectKind::Amplify;
    m_lastEffect.gainDb = gainDb;
  }
  updateRepeatEffectAction();
}

void MainWindow::applyNormalizeEffect(double targetPeakDb, quint64 clipId) {
  const quint64 id = clipId != 0 ? clipId : m_timelineWidget->selectedClipId();
  if (id != 0 && m_timeline->normalizeClip(id, targetPeakDb)) {
    m_lastEffect.kind = LastEffectKind::Normalize;
    m_lastEffect.targetPeakDb = targetPeakDb;
  }
  updateRepeatEffectAction();
}

void MainWindow::applyFadeEffect(bool fadeIn, FadeCurve curve) {
  if (!m_timelineWidget->hasSelection()) {
    return;
  }
  if (m_timeline->applyFadeToRange(m_timelineWidget->selectionStartFrame(),
                                   m_timelineWidget->selectionEndFrame(),
                                   fadeIn, curve,
                                   m_timelineWidget->selectionTrackIds())) {
    m_lastEffect.kind =
        fadeIn ? LastEffectKind::FadeIn : LastEffectKind::FadeOut;
    m_lastEffect.fadeCurve = curve;
  }
  updateRepeatEffectAction();
}

void MainWindow::onRepeatLastEffect() {
  switch (m_lastEffect.kind) {
  case LastEffectKind::None:
    return;
  case LastEffectKind::Amplify:
    applyAmplifyEffect(m_lastEffect.gainDb);
    break;
  case LastEffectKind::Normalize:
    applyNormalizeEffect(m_lastEffect.targetPeakDb);
    break;
  case LastEffectKind::FadeIn:
    applyFadeEffect(true, m_lastEffect.fadeCurve);
    break;
  case LastEffectKind::FadeOut:
    applyFadeEffect(false, m_lastEffect.fadeCurve);
    break;
  }
}

void MainWindow::updateRepeatEffectAction() {
  if (!m_repeatEffectAction) {
    return;
  }
  const bool hasSelection =
      m_timelineWidget && m_timelineWidget->hasSelection();
  const bool hasClip =
      m_timelineWidget && m_timeline &&
      m_timeline->clipById(m_timelineWidget->selectedClipId()) != nullptr;
  bool hasTarget = false;
  switch (m_lastEffect.kind) {
  case LastEffectKind::None:
    break;
  case LastEffectKind::Amplify:
    hasTarget = hasSelection || hasClip;
    break;
  case LastEffectKind::Normalize:
    hasTarget = hasClip;
    break;
  case LastEffectKind::FadeIn:
  case LastEffectKind::FadeOut:
    hasTarget = hasSelection;
    break;
  }
  m_repeatEffectAction->setEnabled(hasTarget);
}

void MainWindow::updateSelectionActions() {
  if (m_amplifySilenceAction) {
    m_amplifySilenceAction->setEnabled(m_timeline && !m_timeline->isEmpty() &&
                                       m_timelineWidget &&
                                       m_timelineWidget->hasSelection());
  }
}

void MainWindow::resetLastEffect() {
  m_lastEffect = LastEffect{};
  updateRepeatEffectAction();
}

qint64 MainWindow::crossjoinOverlapFrames() const {
  if (m_timelineWidget && m_timelineWidget->hasSelection()) {
    return std::max<qint64>(1, m_timelineWidget->selectionEndFrame() -
                                   m_timelineWidget->selectionStartFrame());
  }
  return qRound64((kDefaultCrossjoinMs / 1000.0) * m_timeline->sampleRate());
}

void MainWindow::onCrossjoinRequested(quint64 clipId) {
  if (!m_timeline->crossjoinWithNeighbor(clipId, crossjoinOverlapFrames())) {
    CommonUi::InAppToast::post(
        this, QStringLiteral("Crossjoin"),
        QStringLiteral("Add or split a second clip first."));
  }
}

void MainWindow::onClipFadesDialog(quint64 clipId) {
  const AudioClip *clip = m_timeline->clipById(clipId);
  if (!clip) {
    return;
  }
  const int sr = m_timeline->sampleRate();
  const int fadeInMs =
      qRound((static_cast<double>(clip->fadeInFrames) / sr) * 1000.0);
  const int fadeOutMs =
      qRound((static_cast<double>(clip->fadeOutFrames) / sr) * 1000.0);
  const FadeCurve curve = clip->fadeInCurve;
  const double fadeInIntensity = clip->fadeInIntensity;
  const double fadeOutIntensity = clip->fadeOutIntensity;

  QDialog dlg(this);
  dlg.setWindowTitle(QStringLiteral("Clip Fades"));
  auto *layout =
      CommonUi::initDialog(&dlg, QStringLiteral("Clip Fades"), 320, 0);

  auto *fadeInSpin = new QSpinBox(&dlg);
  fadeInSpin->setObjectName(QStringLiteral("clipFadesInSpin"));
  fadeInSpin->setRange(0, 60000);
  fadeInSpin->setSingleStep(100);
  fadeInSpin->setSuffix(QStringLiteral(" ms"));
  fadeInSpin->setValue(fadeInMs);
  layout->addWidget(new QLabel(QStringLiteral("Fade in:"), &dlg));
  layout->addWidget(fadeInSpin);

  auto *fadeOutSpin = new QSpinBox(&dlg);
  fadeOutSpin->setObjectName(QStringLiteral("clipFadesOutSpin"));
  fadeOutSpin->setRange(0, 60000);
  fadeOutSpin->setSingleStep(100);
  fadeOutSpin->setSuffix(QStringLiteral(" ms"));
  fadeOutSpin->setValue(fadeOutMs);
  layout->addWidget(new QLabel(QStringLiteral("Fade out:"), &dlg));
  layout->addWidget(fadeOutSpin);

  auto *curveCombo = new QComboBox(&dlg);
  curveCombo->setObjectName(QStringLiteral("clipFadesCurveCombo"));
  curveCombo->addItem(QStringLiteral("Linear"),
                      static_cast<int>(FadeCurve::Linear));
  curveCombo->addItem(QStringLiteral("Equal Power"),
                      static_cast<int>(FadeCurve::EqualPower));
  const int curveIdx = curveCombo->findData(static_cast<int>(curve));
  curveCombo->setCurrentIndex(curveIdx >= 0 ? curveIdx : 0);
  layout->addWidget(new QLabel(QStringLiteral("Curve:"), &dlg));
  layout->addWidget(curveCombo);

  QPushButton *apply =
      CommonUi::addDialogButtons(layout, &dlg, QStringLiteral("Apply"));
  apply->setObjectName(QStringLiteral("clipFadesApplyButton"));
  connect(apply, &QPushButton::clicked, &dlg, &QDialog::accept);
  if (dlg.exec() != QDialog::Accepted) {
    return;
  }

  const FadeCurve chosen =
      static_cast<FadeCurve>(curveCombo->currentData().toInt());
  m_timeline->setClipFades(clipId,
                           qRound64((fadeInSpin->value() / 1000.0) * sr),
                           qRound64((fadeOutSpin->value() / 1000.0) * sr),
                           chosen, chosen, fadeInIntensity, fadeOutIntensity);
}

void MainWindow::onTimelineContextMenu(const QPoint &globalPos,
                                       qint64 timelineFrame, quint64 clipId,
                                       quint64 trackId) {
  CommonUi::ContextMenu::ContextMenuBuilder menu(this);

  if (trackId != 0) {
    menu.addAction(QStringLiteral("Rename Track Section…"),
                   [this, trackId]() { onRenameTrackSection(trackId); });
  }

  menu.addAction(
      QStringLiteral("Add Track Section"),
      [this]() {
        const quint64 newTrackId = m_timeline->addTrack();
        m_timelineWidget->setActiveTrackId(newTrackId);
      },
      QKeySequence(QStringLiteral("Ctrl+Shift+N")));
  menu.addAction(QStringLiteral("Import Audio to New Track…"),
                 [this]() { onAddTrackWithAudioClicked(); });

  if (m_timeline->tracks().size() > 1 && trackId != 0) {
    menu.addAction(QStringLiteral("Remove Track Section"),
                   [this, trackId]() { m_timeline->removeTrack(trackId); });
  }

  menu.addSeparator();

  if (const AudioClip *clip = m_timeline->clipById(clipId)) {
    menu.addAction(QStringLiteral("Rename Clip…"),
                   [this, clipId]() { onRenameClip(clipId); });

    QList<AudioClip> overlappingClips;
    for (const AudioClip &candidate : m_timeline->clips()) {
      if (candidate.trackId == trackId &&
          timelineFrame >= candidate.timelineStartFrame &&
          timelineFrame < candidate.timelineEndFrame()) {
        overlappingClips.append(candidate);
      }
    }
    if (overlappingClips.size() > 1) {
      std::stable_sort(overlappingClips.begin(), overlappingClips.end(),
                       [](const AudioClip &a, const AudioClip &b) {
                         return a.stackOrder < b.stackOrder;
                       });
      QMenu *selectOverlapMenu =
          menu.addMenu(QStringLiteral("Select Overlapping Clip"));
      selectOverlapMenu->setObjectName(
          QStringLiteral("selectOverlappingClipMenu"));
      for (const AudioClip &overlap : overlappingClips) {
        QAction *action = selectOverlapMenu->addAction(
            QStringLiteral("%1 (Clip %2)").arg(overlap.name).arg(overlap.id));
        action->setData(QVariant::fromValue(overlap.id));
        action->setCheckable(true);
        action->setChecked(
            m_timelineWidget->selectedClipIds().contains(overlap.id));
        connect(action, &QAction::triggered, this,
                [this, overlapId = overlap.id]() {
                  m_timelineWidget->selectClip(overlapId);
                });
      }
    }

    const auto targetClipIds = [this, clipId]() {
      QList<quint64> selectedClipIds = m_timelineWidget->selectedClipIds();
      if (selectedClipIds.isEmpty()) {
        selectedClipIds.append(clipId);
      }
      return selectedClipIds;
    };
    QAction *bringForwardAction = menu.addAction(
        QStringLiteral("Bring Forward"),
        [this, targetClipIds]() {
          m_timeline->moveClipsInStack(targetClipIds(), true);
        },
        QKeySequence(QStringLiteral("Ctrl+Shift+Up")));
    bringForwardAction->setObjectName(QStringLiteral("bringClipForwardAction"));
    QAction *sendBackwardAction = menu.addAction(
        QStringLiteral("Send Backward"),
        [this, targetClipIds]() {
          m_timeline->moveClipsInStack(targetClipIds(), false);
        },
        QKeySequence(QStringLiteral("Ctrl+Shift+Down")));
    sendBackwardAction->setObjectName(QStringLiteral("sendClipBackwardAction"));
    menu.addSeparator();

    if (m_timelineWidget->hasSelection()) {
      menu.addAction(
          QStringLiteral("Split at Selection"),
          [this]() {
            m_timeline->splitAtSelection(
                m_timelineWidget->selectionStartFrame(),
                m_timelineWidget->selectionEndFrame(),
                m_timelineWidget->selectionTrackIds());
          },
          QKeySequence(QStringLiteral("Ctrl+I")));
    } else {
      menu.addAction(
          QStringLiteral("Split at Cursor"),
          [this, clipId, timelineFrame]() {
            m_timeline->splitClipAt(clipId, timelineFrame);
          },
          QKeySequence(QStringLiteral("Ctrl+I")));
    }
    menu.addAction(
        QStringLiteral("Copy"), [this]() { onCopySelection(); },
        QKeySequence::Copy);
    menu.addAction(
        QStringLiteral("Cut"), [this]() { onCutSelection(); },
        QKeySequence::Cut);
    menu.addAction(
        QStringLiteral("Paste"),
        [this, trackId, timelineFrame]() {
          if (!m_clipboardClips.isEmpty()) {
            const qint64 targetF =
                m_timeline->clipsOnTrack(trackId).isEmpty() ? 0 : timelineFrame;
            m_timeline->pasteClips(m_clipboardClips, targetF, trackId);
          }
        },
        QKeySequence::Paste, !m_clipboardClips.isEmpty());
    menu.addSeparator();
    menu.addAction(clip->muted ? QStringLiteral("Unmute Clip")
                               : QStringLiteral("Mute Clip"),
                   [this, clipId, muted = !clip->muted]() {
                     m_timeline->setClipMuted(clipId, muted);
                   });
    menu.addAction(QStringLiteral("Normalize Clip (-1 dBFS)"),
                   [this, clipId]() {
                     applyNormalizeEffect(m_config.normalizeTargetDb, clipId);
                   });
    menu.addAction(
        QStringLiteral("Crossjoin with Adjacent Clip"),
        [this, clipId]() { onCrossjoinRequested(clipId); },
        QKeySequence(QStringLiteral("Ctrl+J")),
        m_timeline->clips().size() >= 2);
    menu.addAction(QStringLiteral("Clip Fades…"),
                   [this, clipId]() { onClipFadesDialog(clipId); });
    menu.addSeparator();
    menu.addAction(clip->activeCurve == CurveMode::Pitch
                       ? QStringLiteral("Hide Pitch Curve (P)")
                       : QStringLiteral("Show Pitch Curve (P)"),
                   [this, clipId]() {
                     if (const AudioClip *c = m_timeline->clipById(clipId)) {
                       const CurveMode next =
                           (c->activeCurve == CurveMode::Pitch)
                               ? CurveMode::None
                               : CurveMode::Pitch;
                       m_timeline->setClipCurveMode(clipId, next);
                     }
                   });
    menu.addAction(clip->activeCurve == CurveMode::Tempo
                       ? QStringLiteral("Hide Tempo Curve (T)")
                       : QStringLiteral("Show Tempo Curve (T)"),
                   [this, clipId]() {
                     if (const AudioClip *c = m_timeline->clipById(clipId)) {
                       const CurveMode next =
                           (c->activeCurve == CurveMode::Tempo)
                               ? CurveMode::None
                               : CurveMode::Tempo;
                       m_timeline->setClipCurveMode(clipId, next);
                     }
                   });
    menu.addSeparator();
    menu.addAction(QStringLiteral("Remove Clip"),
                   [this, clipId]() { m_timeline->removeClip(clipId); });
    menu.addAction(QStringLiteral("Reset Clip Effects"),
                   [this, clipId]() { m_timeline->resetClipEffects(clipId); });
  } else {
    menu.addAction(
        QStringLiteral("Paste"),
        [this, trackId, timelineFrame]() {
          if (!m_clipboardClips.isEmpty()) {
            const qint64 targetF =
                m_timeline->clipsOnTrack(trackId).isEmpty() ? 0 : timelineFrame;
            m_timeline->pasteClips(m_clipboardClips, targetF, trackId);
          }
        },
        QKeySequence::Paste, !m_clipboardClips.isEmpty());
  }

  if (!m_timeline->isEmpty()) {
    menu.addSeparator();
    menu.addAction(QStringLiteral("Remove Silence…"),
                   [this]() { onRemoveSilenceDialog(); });
    menu.addAction(QStringLiteral("Remove Clipping / Distortion…"),
                   [this]() { onRemoveClippingDialog(); });
  }

  if (m_timelineWidget->hasSelection()) {
    menu.addSeparator();
    menu.addAction(QStringLiteral("Amplify Silence…"),
                   [this]() { onAmplifySilenceDialog(); });
    menu.addAction(QStringLiteral("Delete Selection"),
                   [this]() { onDeleteSelection(false); });
    menu.addAction(QStringLiteral("Ripple Cut Selection"),
                   [this]() { onDeleteSelection(true); });
    menu.addAction(QStringLiteral("Fade In Selection"),
                   [this]() { applyFadeEffect(true, FadeCurve::Linear); });
    menu.addAction(QStringLiteral("Fade Out Selection"),
                   [this]() { applyFadeEffect(false, FadeCurve::Linear); });
  }
  if (!menu.isEmpty()) {
    menu.exec(globalPos);
  }
}

void MainWindow::updateTransportButtons() {
  const bool playing =
      m_playback->state() == ClipPlaybackEngine::State::Playing;
  m_playPauseBtn->setIcon(
      playing
          ? CommonUi::Icons::themeIcon({QStringLiteral("media-playback-pause")},
                                       QStyle::SP_MediaPause)
          : CommonUi::Icons::play());
  CommonUi::setStyleVariant(m_playPauseBtn,
                            playing ? CommonUi::StyleVariant::Danger
                                    : CommonUi::StyleVariant::Success);
}

void MainWindow::updateWindowTitle() {
  const QString file = !m_projectPath.isEmpty()
                           ? QFileInfo(m_projectPath).fileName()
                           : (m_primaryFilePath.isEmpty()
                                  ? QStringLiteral("Untitled")
                                  : QFileInfo(m_primaryFilePath).fileName());
  const QString dirty = hasUnsavedWork() ? QStringLiteral(" *") : QString();
  setWindowTitle(QStringLiteral("%1%2 — Audio Editor").arg(file, dirty));
}

void MainWindow::updateStatusText() {
  const int sr = m_timeline->sampleRate();
  const auto fmt = [sr](qint64 frames) {
    const double sec = static_cast<double>(frames) / sr;
    const qint64 whole = static_cast<qint64>(sec);
    const int ms = qRound((sec - static_cast<double>(whole)) * 1000.0) % 1000;
    return QStringLiteral("%1.%2")
        .arg(CommonUi::Text::formatClockSeconds(whole))
        .arg(ms, 3, 10, QLatin1Char('0'));
  };
  const auto clock = [sr](qint64 frames) {
    return CommonUi::Text::formatClockSeconds(
        static_cast<qint64>(static_cast<double>(frames) / sr));
  };

  if (m_timeLabel) {
    m_timeLabel->setText(clock(m_playback->positionFrame()));
  }
  if (m_timeTotalLabel) {
    m_timeTotalLabel->setText(clock(m_timeline->totalFrames()));
  }

  QStringList parts;
  parts << QStringLiteral("%1 track(s)").arg(m_timeline->tracks().size());
  parts << QStringLiteral("%1 clip(s)").arg(m_timeline->clips().size());
  parts << QStringLiteral("%1 Hz").arg(sr);
  if (m_timelineWidget && m_timelineWidget->hasSelection()) {
    const qint64 s = m_timelineWidget->selectionStartFrame();
    const qint64 e = m_timelineWidget->selectionEndFrame();
    parts
        << QStringLiteral("Sel: %1 – %2 (%3)").arg(fmt(s), fmt(e), fmt(e - s));
  }
  if (m_timeline->activeStretchJobs() > 0) {
    parts << QStringLiteral("Rubber Band stretching (%1)…")
                 .arg(m_timeline->activeStretchJobs());
  }
  if (m_timeline->activeRepairJobs() > 0) {
    parts << QStringLiteral("Repairing audio (%1)…")
                 .arg(m_timeline->activeRepairJobs());
  }
  if (m_statusLabel) {
    m_statusLabel->setText(parts.join(QStringLiteral("  ·  ")));
  }
}

bool MainWindow::hasUnsavedWork() const {
  if (m_timeline->hasUnsavedChanges()) {
    return true;
  }
  if (m_metadataSourcePath != m_savedMetadataSourcePath) {
    return true;
  }
  if (m_projectMetadata != m_savedProjectMetadata) {
    return true;
  }
  return m_recoveredSession && !m_timeline->isEmpty();
}

bool MainWindow::confirmDiscardIfDirty() {
  if (!hasUnsavedWork()) {
    return true;
  }
  const QString description =
      m_projectPath.isEmpty() && m_recoveredSession
          ? QStringLiteral("The session restored from the crash journal has "
                           "not been saved "
                           "as a project file.")
          : QStringLiteral("The current audio timeline has unsaved edits.");
  const auto choice = CommonUi::promptUnsavedChanges(this, description);
  if (choice == CommonUi::UnsavedChangesChoice::Cancel) {
    return false;
  }
  if (choice == CommonUi::UnsavedChangesChoice::Save) {
    onSaveProjectClicked();
    return !hasUnsavedWork();
  }
  return true;
}

void MainWindow::closeEvent(QCloseEvent *event) {
  if (!confirmDiscardIfDirty()) {
    event->ignore();
    return;
  }
  m_playback->stop();
  if (m_session) {
    m_session->end();
  }
  QWidget::closeEvent(event);
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event) {
  if (event->mimeData() && event->mimeData()->hasUrls()) {
    for (const QUrl &url : event->mimeData()->urls()) {
      if (url.isLocalFile()) {
        event->acceptProposedAction();
        return;
      }
    }
  }
  QWidget::dragEnterEvent(event);
}

void MainWindow::dropEvent(QDropEvent *event) {
  if (!event->mimeData() || !event->mimeData()->hasUrls()) {
    return;
  }
  QStringList files;
  for (const QUrl &url : event->mimeData()->urls()) {
    if (url.isLocalFile()) {
      files.append(url.toLocalFile());
    }
  }
  if (files.isEmpty()) {
    return;
  }

  openOrAppendFiles(files);
  event->acceptProposedAction();
}
