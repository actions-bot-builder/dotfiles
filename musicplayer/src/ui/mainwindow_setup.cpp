#include "mainwindow.h"
using CommonUi::AudioEngine;
using CommonUi::PlaybackState;
using CommonUi::RepeatMode;
using CommonUi::StartMode;

#ifdef MUSICPLAYER_DOTFILES_BUILD
#include <dotfiles-qt/update_notice.h>
#endif

#include "mainwindow_helpers.h"

#include "../audio/audio_edit_manager.h"
#include "equalizer_button.h"
#include "spotify_cover_search.h"

#include "../playlist/xspf_handler.h"
#include "../metadata/tag_reader.h"

#include <common-qt/core.h>
#include <common-qt/footer_panel.h>
#include <common-qt/status_controller.h>
#include <common-qt/theme.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QDateTime>
#include <QDBusConnection>
#include <QDBusError>
#include <QDir>
#include <QFile>
#include <QFontMetrics>
#include <QSizePolicy>
#include <QtGlobal>

namespace {

std::mt19937::result_type musicShuffleSeed() {
  const auto clockSeed =
      static_cast<std::mt19937::result_type>(QDateTime::currentMSecsSinceEpoch());
  return clockSeed ^ std::random_device{}();
}

} // namespace

QString musicSearchHelpHtml() {
  return QStringLiteral(R"HTML(
<h3>Search filters</h3>
<table>
  <tr><td><code>zeppelin</code></td><td>every field: title, author, album, date and path</td></tr>
  <tr><td><code>title:heaven</code></td><td>title only, partial match</td></tr>
  <tr><td><code>author:led</code></td><td>author (artist) only; <code>artist:</code> is an alias</td></tr>
  <tr><td><code>author:&quot;led zeppelin&quot;</code></td><td>quoted phrases stay within that field</td></tr>
  <tr><td><code>album:IV</code></td><td>album only, partial match</td></tr>
  <tr><td><code>path:/music</code></td><td>file path only</td></tr>
  <tr><td><code>date:2024</code></td><td>file modification date only</td></tr>
  <tr><td><code>author:eagles album:hotel</code></td><td>every filter must match</td></tr>
</table>
<p class="hint">Plain words combine with field filters · empty field filters match everything</p>
)HTML");
}

CommonUi::SearchHighlightSet musicHighlightSet(const QString &query) {
  CommonUi::SearchHighlightSet set;
  const QStringList tokens = CommonUi::ModelUtils::searchTokens(query);
  const QStringList prefixes = LibraryFilterProxy::grammarPrefixes();
  for (const QString &token : tokens) {
    QString term = token;
    for (const QString &prefix : prefixes) {
      if (term.startsWith(prefix)) {
        term = term.mid(prefix.size());
        break;
      }
    }
    if (!term.isEmpty()) {
      set.terms.append({term, false, {}});
    }
  }
  return set;
}

void PlaylistListDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                                 const QModelIndex &index) const {
  QStyleOptionViewItem opt = option;
  initStyleOption(&opt, index);

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);

  if (opt.state & QStyle::State_Selected) {
    painter->fillRect(opt.rect, CommonUi::themeColor(CommonUi::ColorRole::Selection));
  } else if (opt.state & QStyle::State_MouseOver) {
    painter->fillRect(opt.rect, CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface));
  }
  if (index.data(kPlaylistDropTargetRole).toBool()) {
    painter->fillRect(opt.rect, CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface));
    QPen pen(CommonUi::themeColor(CommonUi::ColorRole::Accent), 1.5, Qt::DashLine);
    painter->setPen(pen);
    painter->setBrush(Qt::NoBrush);
    painter->drawRect(opt.rect.adjusted(1, 1, -2, -2));
  }

  const QString name = index.data(Qt::DisplayRole).toString();
  const int count = index.data(Qt::UserRole + 1).toInt();
  const QString countText = QString::number(count);

  QFont font = opt.font;
  painter->setFont(font);
  QFontMetrics fm(font);

  QFont countFont = font;
  if (countFont.pointSize() > 0) {
    countFont.setPointSize(std::max(7, countFont.pointSize() - 2));
  } else {
    countFont.setPointSize(8);
  }
  QFontMetrics fmCount(countFont);
  const int countWidth = fmCount.horizontalAdvance(countText);
  const QRect countRect(opt.rect.right() - countWidth - 8, opt.rect.top(), countWidth,
                        opt.rect.height());

  const bool containsSelectedTrack = index.data(kContainsSelectedTrackRole).toBool();
  const QColor selectedTrackPlaylistColor(CommonUi::themeColor(CommonUi::ColorRole::Accent));

  painter->setFont(countFont);
  painter->setPen(containsSelectedTrack
                      ? selectedTrackPlaylistColor
                      : CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));
  painter->drawText(countRect, Qt::AlignRight | Qt::AlignVCenter, countText);

  painter->setFont(font);
  int nameLeft = opt.rect.left() + 8;
  if (index.data(kDuplicateCountRole).toInt() > 0) {
    const QRect warningRect(nameLeft, opt.rect.center().y() - 5, 10, 10);
    QPainterPath triangle;
    triangle.moveTo(warningRect.center().x(), warningRect.top());
    triangle.lineTo(warningRect.right(), warningRect.bottom());
    triangle.lineTo(warningRect.left(), warningRect.bottom());
    triangle.closeSubpath();
    const QColor warning = CommonUi::themeColor(CommonUi::ColorRole::Orange);
    painter->setPen(QPen(warning, 1.0));
    painter->setBrush(warning);
    painter->drawPath(triangle);
    painter->setPen(CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
    painter->drawText(warningRect, Qt::AlignCenter, QStringLiteral("!"));
    nameLeft = warningRect.right() + 4;
  }

  const int nameWidth = countRect.left() - nameLeft - 6;
  const QRect nameRect(nameLeft, opt.rect.top(), std::max(10, nameWidth), opt.rect.height());
  painter->setPen(containsSelectedTrack
                      ? selectedTrackPlaylistColor
                      : CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
  painter->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                    fm.elidedText(name, Qt::ElideRight, nameRect.width()));

  painter->restore();
}

QSize PlaylistListDelegate::sizeHint(const QStyleOptionViewItem &option,
                                     const QModelIndex &index) const {
  QSize s = QStyledItemDelegate::sizeHint(option, index);
  s.setHeight(22);
  return s;
}

MainWindow::MainWindow(QWidget *parent)
    : QWidget(parent), m_shuffleRng(musicShuffleSeed()) {
  m_plasmoidArtworkPool.setMaxThreadCount(2);
  m_config = PlayerConfig::load();
  m_artistLinks = ArtistLinksConfig::load();
  m_machineConfig = MachineConfig::load();

  migrateSpotifyArtistImages();

  m_spotifyArtistImageCache = new CommonUi::NetworkImageCache(QString(), this);
  m_spotifyArtistImageCache->setCacheDirectory(spotifyArtistImagesDir());
  m_spotifyArtistImageCache->setThumbnailGeneration(false);
  m_spotifyArtistImageCache->setMaxImageWidth(kSpotifyArtistImageMaxPx);
  m_spotifyArtistImageCache->setImageLoadedHandler(
      [this](const QString &key, const QPixmap &pixmap) {
        if (m_spotifyArtistImagesBeingNormalized.contains(key)) {
          return;
        }
        const QList<QPointer<QAction>> actions = m_spotifyArtistImageActions.take(key);
        if (!pixmap.isNull()) {
          const QImage image = CommonUi::ImageUtils::centerCropSquare(
              pixmap.toImage(), kSpotifyArtistImageMaxPx);
          const QImage avatar = artistAvatarThumbnail(image);
          if (!image.isNull()) {
            m_spotifyArtistImagesBeingNormalized.insert(key);
            m_spotifyArtistImageCache->saveImageDirect(key, image, true);
            m_spotifyArtistImagesBeingNormalized.remove(key);
          }
          if (!avatar.isNull() && QDir().mkpath(spotifyArtistThumbnailsDir())) {
            avatar.save(spotifyArtistThumbnailsDir() + QStringLiteral("/") + key +
                            QStringLiteral(".jpg"),
                        "JPG", 85);
          }
          const QIcon icon = artistIcon(avatar);
          for (const QPointer<QAction> &action : actions) {
            if (action) {
              action->setIcon(icon);
            }
          }
          if (m_trackTable) {
            for (auto it = m_artistLinks.images.constBegin();
                 it != m_artistLinks.images.constEnd(); ++it) {
              if (spotifyArtistImageCacheKey(it.value()) == key) {
                m_trackTable->invalidateArtistAvatar(it.key());
              }
            }
          }
          emit plasmoidArtistLinksChanged();
        }
      });
  m_spotifyNetwork = new CommonUi::LoggingNetworkAccessManager(this);
  m_spotifyNetwork->setLogSource(QStringLiteral("spotify"));
  CommonUi::PendingNetworkTracker::instance().registerManager(m_spotifyNetwork);
  m_spotifyArtistMatcher = new SpotifyCoverSearch(m_spotifyNetwork, this);

  m_audio = new AudioEngine(this, {m_machineConfig.audioBufferMs, m_machineConfig.lowCpuPitch,
                                   QStringLiteral("musicplayer")});
  m_audio->setVolume(m_machineConfig.volume);
  const int repeatMode = m_machineConfig.repeatMode;
  m_audio->setRepeatMode(
      static_cast<RepeatMode>(repeatMode >= 0 && repeatMode <= static_cast<int>(RepeatMode::All)
                                  ? repeatMode
                                  : static_cast<int>(RepeatMode::Off)));
  m_audio->setShuffleEnabled(m_machineConfig.shuffleEnabled);
  m_playlistMgr = new PlaylistManager(this);
  m_playlistMgr->setStorageDirectory(m_config.playlistsDirectory);

  m_scrobbler = new ListenBrainzScrobbler(this);
  m_scrobbler->setEnabled(m_config.listenBrainzEnabled);
  if (!m_config.listenBrainzUserToken.isEmpty()) {
    m_scrobbler->setCredentials(m_config.listenBrainzUsername,
                                m_config.listenBrainzUserToken);
  }

  m_libraryModel = new TrackModel(this);
  m_proxyModel = new LibraryFilterProxy(this);
  m_proxyModel->setSourceModel(m_libraryModel);
  m_proxyModel->setArtistAliases(m_config.artistAliases);
  m_proxyModel->setHiddenFolders(m_config.hiddenFolders);

  m_saveSessionTimer = new QTimer(this);
  m_saveSessionTimer->setSingleShot(true);
  m_saveSessionTimer->setInterval(250);
  connect(m_saveSessionTimer, &QTimer::timeout, this, [this]() { saveMachineConfig(); });

  m_plasmoidStatusTimer = new QTimer(this);
  m_plasmoidStatusTimer->setInterval(100);
  connect(m_plasmoidStatusTimer, &QTimer::timeout, this, &MainWindow::exportPlasmoidStatus);
  m_plasmoidStatusTimer->start();

  m_plasmoidTracksTimer = new QTimer(this);
  m_plasmoidTracksTimer->setSingleShot(true);
  // Zero delays export until the current model-change batch has settled, then
  // the socket pushes it immediately. The old 100 ms delay was visible when
  // switching playlists.
  m_plasmoidTracksTimer->setInterval(0);
  connect(m_plasmoidTracksTimer, &QTimer::timeout, this, &MainWindow::publishPlasmoidTracks);

  connect(m_proxyModel, &QAbstractItemModel::modelReset, this, [this]() {
    if (m_plasmoidTracksTimer) m_plasmoidTracksTimer->start();
  });
  connect(m_proxyModel, &QAbstractItemModel::layoutChanged, this, [this]() {
    if (m_plasmoidTracksTimer) m_plasmoidTracksTimer->start();
  });
  connect(m_proxyModel, &QAbstractItemModel::rowsInserted, this, [this]() {
    if (m_plasmoidTracksTimer) m_plasmoidTracksTimer->start();
  });
  connect(m_proxyModel, &QAbstractItemModel::rowsRemoved, this, [this]() {
    if (m_plasmoidTracksTimer) m_plasmoidTracksTimer->start();
  });
  connect(m_proxyModel, &QAbstractItemModel::dataChanged, this, [this]() {
    if (m_plasmoidTracksTimer) m_plasmoidTracksTimer->start();
  });

  registerPlasmoidDbus();

  m_positionCheckpointTimer = new QTimer(this);
  m_positionCheckpointTimer->setInterval(1000);
  connect(m_positionCheckpointTimer, &QTimer::timeout, this, [this]() {
    if (m_audio && m_audio->state() == PlaybackState::Playing && !m_restoringSession &&
        m_audio->positionMs() != m_lastCheckpointedPositionMs) {
      saveMachineConfig();
    }
  });

  m_pendingTrashTimer = new QTimer(this);
  m_pendingTrashTimer->setSingleShot(true);
  m_pendingTrashTimer->setInterval(3000);
  connect(m_pendingTrashTimer, &QTimer::timeout, this, &MainWindow::cancelPendingTrash);

  setupUi();
  m_mpris = new CommonUi::MprisService(QStringLiteral("musicplayer"),
                                       QStringLiteral("Music Player"), this, this);
  wireMprisRequests();

  m_history.installMouseFilter(this, [this](bool forward) {
    if (forward) {
      navigateHistoryForward();
    } else {
      navigateHistoryBack();
    }
  });

  connect(m_audio, &AudioEngine::trackChanged, this, [this](const QString &filePath) {
    const QString name = QFileInfo(filePath).completeBaseName();
    setWindowTitle(name.isEmpty() ? QStringLiteral("Music Player") : name);
    m_waveSeekBar->setHasUnsavedEdits(AudioEditManager::instance()->hasUnsavedChanges(filePath));
    if (m_nowPlayingLabel) {
      m_nowPlayingLabel->setCursor(filePath.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
    }
  });

  connect(m_waveSeekBar, &CommonUi::WaveformBar::editRequested, this,
          [this](const QString &action, qint64 startMs, qint64 endMs) {
            QString curFile = m_audio->currentFilePath();
            if (!curFile.isEmpty()) {
              AudioEditManager::instance()->addEdit(curFile, action, startMs, endMs);
            }
          });
  connect(m_waveSeekBar, &CommonUi::WaveformBar::applyEditsRequested, this, [this]() {
    QString curFile = m_audio->currentFilePath();
    if (!curFile.isEmpty() && !AudioEditManager::instance()->saveChanges(curFile)) {
      CommonUi::showWarning(this, QStringLiteral("Save failed"),
                            QStringLiteral("The edited audio could not be saved. Your changes are still available to retry."));
    }
  });
  connect(m_waveSeekBar, &CommonUi::WaveformBar::discardEditsRequested, this, [this]() {
    QString curFile = m_audio->currentFilePath();
    if (!curFile.isEmpty()) {
      AudioEditManager::instance()->discardChanges(curFile);
    }
  });
  connect(AudioEditManager::instance(), &AudioEditManager::unsavedEditsChanged, m_waveSeekBar,
          [this](const QString &originalFile, bool hasUnsaved) {
            if (m_audio->currentFilePath() == originalFile) {
              m_waveSeekBar->setHasUnsavedEdits(hasUnsaved);
            }
          });
  connect(AudioEditManager::instance(), &AudioEditManager::activeFileChanged, this,
          [this](const QString &originalFile, const QString &activePath) {
            TrackItem editedMeta;
            const qint64 knownDurationMs =
                TagReader::readMetadata(activePath, editedMeta) && editedMeta.durationMs > 0
                    ? editedMeta.durationMs
                    : 0;
            if (knownDurationMs > 0) {
              updateTrackDuration(originalFile, knownDurationMs, activePath == originalFile);
            }
            if (m_audio->currentFilePath() == originalFile) {
              qint64 pos = m_audio->positionMs();
              if (knownDurationMs > 0 && pos >= knownDurationMs) {
                pos = 0;
              }
              m_audio->loadFileWithTemp(
                  originalFile, activePath,
                  m_audio->state() == PlaybackState::Playing ? StartMode::Play : StartMode::Paused,
                  knownDurationMs);
              m_audio->seek(pos);
              m_waveSeekBar->setAudioFile(activePath);
            }
          });
  connect(m_audio, &AudioEngine::positionChanged, this, &MainWindow::onPositionChanged);
  connect(m_audio, &AudioEngine::durationChanged, this, &MainWindow::onDurationChanged);
  connect(m_audio, &AudioEngine::stateChanged, this, &MainWindow::onPlaybackStateChanged);
  connect(m_audio, &AudioEngine::trackFinished, this, &MainWindow::onTrackFinished);
  connect(m_audio, &AudioEngine::volumeChanged, this, [this](int vol) {
    if (!m_restoringSession) {
      m_machineConfig.volume = vol;
      m_saveSessionTimer->start();
    }
    updateVolumeButtonIcon();
    if (m_mpris) {
      m_mpris->setVolume(vol / 100.0);
    }
  });
  connect(m_audio, &AudioEngine::repeatModeChanged, this, [this](RepeatMode mode) {
    if (!m_restoringSession) {
      m_machineConfig.repeatMode = static_cast<int>(mode);
      saveMachineConfig();
    }
    if (m_mpris) {
      m_mpris->setLoopStatus(mode);
    }
  });
  connect(m_audio, &AudioEngine::shuffleEnabledChanged, this, [this](bool enabled) {
    updateShuffleButton();
    if (enabled) {
      rebuildShuffleOrder(m_activeQueueIndex);
    } else {
      m_shuffleOrder.clear();
      m_shufflePosition = -1;
    }
    if (!m_restoringSession) {
      m_machineConfig.shuffleEnabled = enabled;
      saveMachineConfig();
    }
  });

  m_playlistMgr->scanPlaylists();
  scanMusicLibrary();
  refreshPlaylistLibraryIndex();

  m_playlistSyncTimer = new QTimer(this);
  m_playlistSyncTimer->setInterval(15000);
  connect(m_playlistSyncTimer, &QTimer::timeout, this, [this]() {
    if (isVisible() && !isMinimized()) {
      syncPlaylistsWithM3u8(true);
    }
  });
  m_playlistSyncTimer->start();
  QTimer::singleShot(2000, this, [this]() { syncPlaylistsWithM3u8(true); });

  m_restoringSession = true;
  restorePlaylistView();
  restorePlaybackSession(m_machineConfig.loopAMs, m_machineConfig.loopBMs);
  if (!m_machineConfig.searchQuery.isEmpty() && m_searchEdit) {
    m_searchEdit->setText(m_machineConfig.searchQuery);
  }

  const int restoredTrackRow = currentViewRowForFile(m_audio->currentFilePath());
  if (restoredTrackRow >= 0) {
    const QModelIndex restoredTrack = m_proxyModel->index(restoredTrackRow, 0);
    m_trackTable->setCurrentIndex(restoredTrack);
    m_trackTable->selectRow(restoredTrackRow);
    m_trackTable->scrollTo(restoredTrack, QAbstractItemView::PositionAtCenter);
  }

  m_restoringSession = false;
  saveMachineConfig();

  if (!m_history.current()) {
    recordViewHistory(LibraryFilterProxy::LibraryView, QString());
  }

  refreshSpotifyFollowedArtists();

#ifdef MUSICPLAYER_DOTFILES_BUILD
  DotfilesQt::UpdateNotice::attachTo(this, QStringLiteral("musicplayer"));
#endif

  QTimer::singleShot(0, this, []() { optimizeSpotifyArtistImagesDir(); });
}

void MainWindow::prepareMinimizedStartup() {
  setWindowState(windowState() | Qt::WindowMinimized);
}

void MainWindow::registerPlasmoidDbus(int attempt) {
  if (m_plasmoidDbusServiceRegistered) return;
  QDBusConnection bus = QDBusConnection::sessionBus();
  if (!bus.isConnected()) {
    qWarning() << "Musicplayer: the session bus is not reachable; the Plasma widgets cannot see"
                  " this window";
    return;
  }

  const QString serviceName = QStringLiteral("org.dotfiles.musicplayer");
  if (bus.registerService(serviceName)) {
    if (!bus.registerObject(QStringLiteral("/org/dotfiles/musicplayer"), this,
                            QDBusConnection::ExportAllSlots |
                                QDBusConnection::ExportAllSignals)) {
      qWarning() << "Could not register Musicplayer D-Bus object:" << bus.lastError().message();
      bus.unregisterService(serviceName);
      return;
    }
    m_plasmoidDbusServiceRegistered = true;
    return;
  }

  // A relaunch lands here while the previous instance is still shutting down:
  // it drops the single-instance socket before it releases the bus name, so the
  // handoff finds nothing and this window would stay up as a nameless player
  // that every plasmoid call misses. Retry until the name is free.
  constexpr int maxAttempts = 10;
  constexpr int retryDelayMs = 300;
  if (attempt >= maxAttempts) {
    qWarning() << "Could not register Musicplayer D-Bus service:"
               << bus.lastError().message()
               << "- the Plasma widgets will not see this window";
    return;
  }
  QTimer::singleShot(retryDelayMs, this, [this, attempt] { registerPlasmoidDbus(attempt + 1); });
}

MainWindow::~MainWindow() {
  m_plasmoidArtworkPool.waitForDone();
  if (m_plasmoidDbusServiceRegistered) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.unregisterObject(QStringLiteral("/org/dotfiles/musicplayer"));
    bus.unregisterService(QStringLiteral("org.dotfiles.musicplayer"));
  }
  clearRenderedEffectsTemp();
  if (m_saveSessionTimer) {
    m_saveSessionTimer->stop();
  }
  if (m_positionCheckpointTimer) {
    m_positionCheckpointTimer->stop();
  }
  if (m_playlistSyncTimer) {
    m_playlistSyncTimer->stop();
  }
  if (m_pendingTrashTimer) {
    m_pendingTrashTimer->stop();
  }
  delete m_mpris;
  m_mpris = nullptr;
  saveColumnConfiguration();
}

void MainWindow::setupUi() {
  setWindowTitle("Music Player");
  resize(750, 950);

  m_coverPreviewHelper = new CoverPreviewHelper(this);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);

  const bool showCookieWarning = qEnvironmentVariable("SPOTIFY_COOKIE").trimmed().isEmpty();
  rootLayout->setSpacing(showCookieWarning ? 6 : 0);

  auto *mainContent = new QWidget(this);
  auto *contentLayout = new QVBoxLayout(mainContent);
  contentLayout->setContentsMargins(8, 8, 8, showCookieWarning ? 0 : 8);
  contentLayout->setSpacing(6);

  setupTopBar(contentLayout);
  setupNavBar(contentLayout);
  setupLibraryPane();
  setupTrackTable();
  setupTrackSplitter(contentLayout);
  rootLayout->addWidget(mainContent, 1);
  setupFooter(rootLayout);
  setupShortcuts();
  setupPlaylistModelSync();

  m_searchEdit->setFocus();
}

void MainWindow::setupFooter(QVBoxLayout *rootLayout) {
  if (!qEnvironmentVariable("SPOTIFY_COOKIE").trimmed().isEmpty()) {
    return;
  }

  auto *footer = new CommonUi::FooterPanel(this);
  CommonUi::setInstanceRadius(footer, 0);
  auto *statusLabel = new QLabel(footer);
  statusLabel->setObjectName(QStringLiteral("spotifyCookieWarning"));
  footer->leftLayout()->addWidget(statusLabel);
  rootLayout->addWidget(footer);

  auto *status = new CommonUi::StatusController(
      statusLabel,
      {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs, true}, this);
  status->showError(QStringLiteral("SPOTIFY_COOKIE not set"), 0);
}

void MainWindow::setupTopBar(QVBoxLayout *rootLayout) {
  auto *topBar = new QHBoxLayout();
  topBar->setContentsMargins(0, 0, 0, 0);
  topBar->setSpacing(8);
  topBar->setAlignment(Qt::AlignTop);

  m_coverArtLabel = new QLabel(this);
  m_coverArtLabel->setFixedSize(112, 112);
  m_coverArtLabel->setAlignment(Qt::AlignCenter);
  m_coverArtLabel->setContentsMargins(0, 0, 0, 0);
  m_coverArtLabel->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_coverArtLabel, &QLabel::customContextMenuRequested, this,
          &MainWindow::onNowPlayingContextMenu);
  CommonUi::makeFlat(m_coverArtLabel);
  m_coverArtLabel->installEventFilter(this);
  topBar->addWidget(m_coverArtLabel, 0, Qt::AlignTop);
  // Show the no-art CD placeholder even before a track has been restored.
  updateCoverArt(QString());

  m_playbackControlsWidget = new QWidget(this);
  auto *playbackControls = new QVBoxLayout(m_playbackControlsWidget);
  playbackControls->setContentsMargins(0, 0, 0, 0);
  playbackControls->setSpacing(6);

  auto *btnRow = new QHBoxLayout();
  btnRow->setContentsMargins(0, 0, 0, 0);
  btnRow->setSpacing(8);

  auto *playbackGroup =
      new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, m_playbackControlsWidget);

  m_prevBtn = playbackGroup->addButton(QString(), 0, /*checkable=*/false);
  m_prevBtn->setIcon(CommonUi::Icons::themeIcon({QStringLiteral("media-skip-backward")},
                                                QStyle::SP_MediaSkipBackward));
  m_prevBtn->setFixedWidth(34);
  connect(m_prevBtn, &QPushButton::clicked, this, &MainWindow::onPrevClicked);

  m_playPauseBtn = playbackGroup->addButton(QString(), 1, /*checkable=*/false);
  m_playPauseBtn->setIcon(CommonUi::Icons::play());
  m_playPauseBtn->setFixedWidth(42);
  CommonUi::setStyleVariant(m_playPauseBtn, CommonUi::StyleVariant::Success);
  connect(m_playPauseBtn, &QPushButton::clicked, this, &MainWindow::onPlayPauseClicked);

  m_nextBtn = playbackGroup->addButton(QString(), 2, /*checkable=*/false);
  m_nextBtn->setIcon(CommonUi::Icons::themeIcon({QStringLiteral("media-skip-forward")},
                                                QStyle::SP_MediaSkipForward));
  m_nextBtn->setFixedWidth(34);
  connect(m_nextBtn, &QPushButton::clicked, this, &MainWindow::onNextClicked);

  playbackGroup->setPinnedButton(m_playPauseBtn);
  btnRow->addWidget(playbackGroup, 0, Qt::AlignTop);

  m_nowPlayingLabel = new QLabel("Not Playing", m_playbackControlsWidget);
  m_nowPlayingLabel->setObjectName(QStringLiteral("nowPlayingLabel"));
  CommonUi::setTextStyle(m_nowPlayingLabel, CommonUi::TextStyles::Title);
  m_nowPlayingLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  m_nowPlayingLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_nowPlayingLabel->setContextMenuPolicy(Qt::CustomContextMenu);
  m_nowPlayingLabel->installEventFilter(this);
  connect(m_nowPlayingLabel, &QLabel::customContextMenuRequested, this,
          &MainWindow::onNowPlayingContextMenu);
  btnRow->addWidget(m_nowPlayingLabel, 1);

  m_timeLabel = new QLabel(QStringLiteral("0:00 / 0:00"), m_playbackControlsWidget);
  m_timeLabel->setObjectName(QStringLiteral("timeLabel"));
  CommonUi::setTextStyle(m_timeLabel,
                         {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs, true, true});
  m_timeLabel->setContentsMargins(0, 0, 6, 0);
  m_timeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

  QFont timeFont(CommonUi::codeFontFamily());
  timeFont.setStyleHint(QFont::Monospace);
  if (!QFontInfo(timeFont).fixedPitch()) {
    timeFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  }
  timeFont.setPixelSize(CommonUi::scalePx(11));
  timeFont.setBold(true);
  m_timeLabel->setFont(timeFont);

  btnRow->addWidget(m_timeLabel);
  updateTimeLabelWidth(0);

  auto *settingsBtn =
      new CommonUi::SmallButton(CommonUi::Icons::settings(), "Settings", m_playbackControlsWidget);
  connect(settingsBtn, &QPushButton::clicked, this, &MainWindow::onSettingsClicked);
  btnRow->addWidget(settingsBtn);

  playbackControls->addLayout(btnRow);

  m_waveSeekBar = new CommonUi::WaveformBar(m_playbackControlsWidget);
  connect(m_waveSeekBar, &CommonUi::WaveformBar::seekRequested, this, [this](qint64 ms) {
    m_audio->seek(ms);
    if (!m_restoringSession) {
      m_machineConfig.lastPlayedPositionMs = ms;
      saveMachineConfig();
    }
  });
  connect(m_waveSeekBar, &CommonUi::WaveformBar::loopPointRequested, m_audio,
          &AudioEngine::toggleLoopAt);
  connect(m_waveSeekBar, &CommonUi::WaveformBar::trackMenuRequested, this,
          &MainWindow::onWaveformContextMenu);
  connect(m_audio, &AudioEngine::loopPointsChanged, this, [this](qint64 aMs, qint64 bMs) {
    m_waveSeekBar->setLoopPoints(aMs, bMs);
    if (!m_restoringSession) {
      saveMachineConfig();
    }
  });
  playbackControls->addWidget(m_waveSeekBar);

  m_playbackControlsWidget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  topBar->addWidget(m_playbackControlsWidget, 1, Qt::AlignTop);
  rootLayout->addLayout(topBar);
}

void MainWindow::setupNavBar(QVBoxLayout *rootLayout) {
  auto *navBar = new QHBoxLayout();
  navBar->setSpacing(8);

  auto *searchBar = new CommonUi::SearchBar(this);
  m_searchEdit = searchBar;
  m_searchEdit->setObjectName(QStringLiteral("searchEdit"));
  m_searchEdit->setPlaceholderText("Search tracks by title, artist, album, date, path (Ctrl+F)...");
  m_searchEdit->setClearButtonEnabled(true);
  CommonUi::setStyleVariant(m_searchEdit, CommonUi::StyleVariant::Compact);
  searchBar->setGrammarPrefixes(LibraryFilterProxy::grammarPrefixes());
  searchBar->setHelpHtml(musicSearchHelpHtml());
  connect(m_searchEdit, &QLineEdit::textChanged, this, &MainWindow::onSearchTextChanged);
  connect(m_searchEdit, &CommonUi::SearchLineEdit::downArrowPressed, this,
          &MainWindow::focusFirstTrackRow);
  navBar->addWidget(m_searchEdit, 1);

  m_navButtonGroup = new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, this);
  m_navButtonGroup->setExclusive(false);

  m_equalizerBtn = new EqualizerButton(this);
  m_equalizerBtn->setFixedWidth(32);
  connect(m_equalizerBtn, &QPushButton::clicked, this, &MainWindow::onEqualizerClicked);
  connect(m_equalizerBtn, &EqualizerButton::rightClicked, this,
          &MainWindow::toggleAudioEffectsBypass);
  m_navButtonGroup->addButton(m_equalizerBtn, 0, /*checkable=*/true);

  m_historyBtn = new CommonUi::SmallButton(this);
  m_historyBtn->setFixedWidth(32);
  m_historyBtn->setToolTip("Recently played");
  m_historyBtn->setIcon(CommonUi::Icons::themeIcon(
      {QStringLiteral("view-history"), QStringLiteral("document-open-recent"),
       QStringLiteral("appointment-soon")},
      QStyle::SP_BrowserReload));
  connect(m_historyBtn, &QPushButton::clicked, this, &MainWindow::onHistoryClicked);
  m_navButtonGroup->addButton(m_historyBtn, 1, /*checkable=*/false);

  m_volumeBtn = new CommonUi::SmallButton(this);
  m_volumeBtn->setFixedWidth(32);
  m_volumeBtn->setToolTip("Volume");
  updateVolumeButtonIcon();
  connect(m_volumeBtn, &QPushButton::clicked, this, &MainWindow::onVolumeClicked);
  m_navButtonGroup->addButton(m_volumeBtn, 2, /*checkable=*/false);

  m_shuffleBtn = new CommonUi::SmallButton(this);
  m_shuffleBtn->setFixedWidth(34);
  connect(m_shuffleBtn, &QPushButton::clicked, this, [this](bool checked) {
    if (m_audio) {
      m_audio->setShuffleEnabled(checked);
    }
  });
  m_navButtonGroup->addButton(m_shuffleBtn, 3, /*checkable=*/true);

  updateShuffleButton();
  updateEqualizerButton();
  navBar->addWidget(m_navButtonGroup);

  m_abWidget = new AbRepeatWidget(m_audio, this);
  navBar->addWidget(m_abWidget);

  rootLayout->addLayout(navBar);
}

void MainWindow::setupLibraryPane() {
  m_splitter = new CommonUi::PersistedSplitter(Qt::Horizontal, this);

  auto *sidePane = new QWidget(this);
  auto *sideLayout = new QVBoxLayout(sidePane);
  sideLayout->setContentsMargins(0, 0, 4, 0);
  sideLayout->setSpacing(4);

  m_libraryBtn = new CommonUi::SmallButton("All Tracks", sidePane);
  m_libraryBtn->setCheckable(true);
  m_libraryBtn->setChecked(true);
  CommonUi::setStyleVariant(m_libraryBtn, CommonUi::StyleVariant::Accent);
  connect(m_libraryBtn, &QPushButton::clicked, this, &MainWindow::onLibraryViewRequested);
  sideLayout->addWidget(m_libraryBtn);

  auto *plLabel = new QLabel("Playlists:", sidePane);
  CommonUi::setStyleVariant(plLabel, CommonUi::StyleVariant::Section);
  sideLayout->addWidget(plLabel);

  m_playlistView = new QListView(sidePane);
  m_playlistView->setEditTriggers(QAbstractItemView::NoEditTriggers);

  QFont plFont = m_playlistView->font();
  if (plFont.pointSize() > 0) {
    plFont.setPointSize(std::max(8, plFont.pointSize() - 1));
  } else {
    plFont.setPointSize(9);
  }
  m_playlistView->setFont(plFont);
  m_playlistView->setItemDelegate(new PlaylistListDelegate(this));
  m_playlistView->setContextMenuPolicy(Qt::CustomContextMenu);
  m_playlistView->setAcceptDrops(true);
  m_playlistView->viewport()->setAcceptDrops(true);
  m_playlistView->installEventFilter(this);
  m_playlistView->viewport()->installEventFilter(this);
  connect(m_playlistView, &QListView::customContextMenuRequested, this,
          &MainWindow::onPlaylistContextMenu);
  connect(m_playlistView, &QListView::doubleClicked, this, [this](const QModelIndex &) {
    if (m_proxyModel->rowCount() > 0) {
      onPlayTrack(m_proxyModel->index(0, 0));
    }
  });
  sideLayout->addWidget(m_playlistView, 1);

  auto *playlistButtons = new QHBoxLayout();
  playlistButtons->setContentsMargins(0, 0, 0, 0);
  playlistButtons->setSpacing(4);

  auto *newPlaylistBtn = new CommonUi::SmallButton("+", sidePane);
  newPlaylistBtn->setToolTip("New Playlist");
  newPlaylistBtn->setFixedWidth(30);
  connect(newPlaylistBtn, &QPushButton::clicked, this, &MainWindow::onNewPlaylistClicked);
  playlistButtons->addWidget(newPlaylistBtn);

  auto *syncPlaylistsBtn = new CommonUi::SmallButton("Sync", sidePane);
  syncPlaylistsBtn->setToolTip("Export M3U8 copies and merge changes made by the device");
  connect(syncPlaylistsBtn, &QPushButton::clicked, this, &MainWindow::onSyncPlaylistsClicked);
  playlistButtons->addWidget(syncPlaylistsBtn, 1);

  sideLayout->addLayout(playlistButtons);

  m_splitter->addWidget(sidePane);
}

void MainWindow::setupTrackTable() {
  m_trackTable = new TrackTable(this);
  m_trackTable->setObjectName(QStringLiteral("trackTable"));
  m_trackTable->setModel(m_proxyModel);
  m_trackTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_trackTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_trackTable->setSortingEnabled(true);
  m_trackTable->verticalHeader()->setVisible(false);
  m_trackTable->setCoverPreviewHelper(m_coverPreviewHelper);
  m_trackTable->setPlaylistLookup(
      [this](const QString &filePath, const QString &canonicalPath) {
        return m_playlistMgr ? m_playlistMgr->playlistsForTrack(filePath, canonicalPath)
                             : QStringList();
      });
  m_trackTable->setArtistLookup(
      [this](const QString &artistName) { return artistLinkInfoFor(artistName); });
  m_trackTable->setArtistPathLookup(
      [this](const QString &artistName) { return spotifyArtistThumbnailPath(artistName); });
  m_trackTable->setArtistPreviewPathLookup(
      [this](const QString &artistName) { return spotifyArtistImagePath(artistName); });
  connect(m_trackTable, &TrackTable::artistLinkClicked, this,
          [this](const QString &authorName, const QString &) {
            if (authorName.trimmed().isEmpty()) {
              return;
            }
            m_searchEdit->setText(LibraryFilterProxy::authorSearchQuery(authorName));
            m_searchEdit->setFocus(Qt::MouseFocusReason);
          });
  connect(m_trackTable, &TrackTable::artistLinkMiddleClicked, this,
          [this](const QString &, const QString &spotifyUrl) {
            openSpotifyArtist(spotifyUrl);
          });
  connect(m_trackTable, &TrackTable::addArtistLinkRequested, this,
          &MainWindow::showAddArtistPopover);

  m_highlighter = new CommonUi::SearchHighlighter(this);
  m_highlighter->setParser(&musicHighlightSet);
  m_highlighter->attach(m_searchEdit);
  m_highlighter->attachView(m_trackTable);
  m_trackTable->setSearchHighlighter(m_highlighter);
  connect(m_trackTable, &TrackTable::filesDropped, this, &MainWindow::onFilesDropped);
  connect(m_trackTable, &TrackTable::reorderDragStarted, this, &MainWindow::onReorderDragStarted);
  connect(m_trackTable, &TrackTable::reorderDropped, this, &MainWindow::onTracksDropped);
  connect(m_trackTable, &TrackTable::deleteRequested, this, &MainWindow::handleDeletePressed);
  connect(m_trackTable, &TrackTable::escapeRequested, this, &MainWindow::cancelPendingTrash);

  CommonUi::applyTableStyle(m_trackTable);
  m_trackTable->setShowGrid(false);
  m_trackTable->verticalHeader()->setDefaultSectionSize(
      QFontMetrics(m_trackTable->font()).height() +
      2 * CommonUi::scalePx(CommonUi::Spacing::Xs));

  auto *header = m_trackTable->horizontalHeader();
  header->setSectionResizeMode(QHeaderView::Interactive);
  header->setSectionsMovable(true);
  connect(header, &QHeaderView::sortIndicatorChanged, this, &MainWindow::onSortIndicatorChanged);

  m_trackTable->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_trackTable, &QTableView::doubleClicked, this, &MainWindow::onPlayTrack);
  connect(m_trackTable, &QTableView::customContextMenuRequested, this,
          &MainWindow::onTrackContextMenu);
  m_trackTable->installEventFilter(this);
  m_trackTable->viewport()->installEventFilter(this);
  if (QItemSelectionModel *selection = m_trackTable->selectionModel()) {
    const auto onTrackSelectionChanged = [this]() {
      if (m_isPendingTrash && !m_updatingPendingTrashRows) {
        QTimer::singleShot(0, this, [this]() {
          if (m_isPendingTrash && !m_updatingPendingTrashRows) {
            cancelPendingTrash();
          }
        });
      }
      updatePlaylistMembershipHighlights();
    };
    connect(selection, &QItemSelectionModel::selectionChanged, this,
            [onTrackSelectionChanged](const QItemSelection &, const QItemSelection &) {
              onTrackSelectionChanged();
            });
    connect(selection, &QItemSelectionModel::currentRowChanged, this,
            [onTrackSelectionChanged](const QModelIndex &, const QModelIndex &) {
              onTrackSelectionChanged();
            });
  }
  connect(m_proxyModel, &QAbstractItemModel::modelReset, this,
          &MainWindow::updatePlaylistMembershipHighlights);
  connect(m_proxyModel, &QAbstractItemModel::layoutChanged, this,
          &MainWindow::updatePlaylistMembershipHighlights);
  connect(m_proxyModel, &QAbstractItemModel::rowsRemoved, this,
          &MainWindow::updatePlaylistMembershipHighlights);
  connect(m_proxyModel, &QAbstractItemModel::rowsInserted, this,
          &MainWindow::updatePlaylistMembershipHighlights);

  applyColumnConfiguration();
}

void MainWindow::setupTrackSplitter(QVBoxLayout *rootLayout) {
  m_contentSplitter = new CommonUi::GripSplitter(Qt::Vertical, this);
  m_contentSplitter->setChildrenCollapsible(false);
  m_contentSplitter->addWidget(m_trackTable);
  m_splitter->addWidget(m_contentSplitter);
  m_splitter->setDefaultSizes({240, 960});
  m_splitter->enablePersistence(QStringLiteral("musicplayer"), QStringLiteral("main"));
  m_splitter->installEventFilter(this);
  m_waveSeekBar->installEventFilter(this);

  rootLayout->addWidget(m_splitter, 1);
}

void MainWindow::setupShortcuts() {
  auto *shortcuts = new CommonUi::ShortcutMap(this);
  shortcuts->add(QKeySequence::Back, [this]() { navigateHistoryBack(); });
  shortcuts->add(QKeySequence::Forward, [this]() { navigateHistoryForward(); });
  shortcuts->add(QKeySequence(QStringLiteral("Alt+Left")), [this]() { navigateHistoryBack(); });
  shortcuts->add(QKeySequence(QStringLiteral("Alt+Right")), [this]() { navigateHistoryForward(); });
  shortcuts->add(QKeySequence("Ctrl+1"), [this]() { onLibraryViewRequested(); });
  shortcuts->add(QKeySequence("Ctrl+2"), [this]() {
    if (!m_previousPlaylistName.isEmpty()) {
      selectPlaylist(m_previousPlaylistName);
    }
  });
  shortcuts->add(QKeySequence("Ctrl+R"), [this]() { scanMusicLibrary(); });
  shortcuts->add(QKeySequence("Ctrl+F"), [this]() {
    m_searchEdit->setFocus();
    m_searchEdit->selectAll();
  });
  shortcuts->add(QKeySequence(Qt::Key_Space), [this]() {
    QWidget *focus = QApplication::focusWidget();
    if (qobject_cast<QLineEdit *>(focus) || qobject_cast<QTextEdit *>(focus)) {
      return;
    }
    onPlayPauseClicked();
  });
  shortcuts->add(QKeySequence(Qt::Key_Return), [this]() {
    if (trackTableHasFocus()) {
      playSelectedTrack();
    }
  });
  shortcuts->add(QKeySequence(Qt::Key_Enter), [this]() {
    if (trackTableHasFocus()) {
      playSelectedTrack();
    }
  });
  shortcuts->add(QKeySequence(Qt::Key_F2), [this]() {
    if (!trackTableHasFocus() || !m_trackTable) {
      return;
    }
    const QList<TrackItem> items = selectedTracks(m_trackTable->currentIndex());
    if (items.size() == 1) {
      onEditTagsSelected(items.first());
    }
  });
  auto undoAction = [this]() {
    QWidget *focus = QApplication::focusWidget();
    if (auto *edit = qobject_cast<QLineEdit *>(focus)) {
      edit->undo();
      return;
    }
    if (auto *edit = qobject_cast<QTextEdit *>(focus)) {
      edit->undo();
      return;
    }
    if (AudioEditManager::instance()->undoStack()->canUndo()) {
      AudioEditManager::instance()->undoStack()->undo();
    } else {
      m_playlistMgr->undoStack()->undo();
    }
  };
  shortcuts->add(QKeySequence::Undo, undoAction);

  auto redoAction = [this]() {
    QWidget *focus = QApplication::focusWidget();
    if (auto *edit = qobject_cast<QLineEdit *>(focus)) {
      edit->redo();
      return;
    }
    if (auto *edit = qobject_cast<QTextEdit *>(focus)) {
      edit->redo();
      return;
    }
    if (AudioEditManager::instance()->undoStack()->canRedo()) {
      AudioEditManager::instance()->undoStack()->redo();
    } else {
      m_playlistMgr->undoStack()->redo();
    }
  };
  shortcuts->add(QKeySequence::Redo, redoAction);
  shortcuts->add(QKeySequence(QStringLiteral("Ctrl+Shift+Z")), redoAction);
}

void MainWindow::setupPlaylistModelSync() {
  connect(m_playlistMgr, &PlaylistManager::playlistsChanged, this, [this]() {
    const QString selected = m_playlistView->currentIndex().data(Qt::DisplayRole).toString();
    const bool playlistView = m_proxyModel->viewMode() == LibraryFilterProxy::PlaylistView;

    auto *model = new QStandardItemModel(this);
    int selectedRow = -1;
    const QList<PlaylistData> playlists = m_playlistMgr->playlists();
    for (const auto &pl : playlists) {
      auto *item = new QStandardItem(pl.name);
      item->setData(static_cast<int>(pl.tracks.size()), Qt::UserRole + 1);
      const int duplicates = m_playlistMgr->duplicateTrackCount(pl.name);
      item->setData(duplicates, kDuplicateCountRole);
      if (duplicates > 0) {
        item->setToolTip(duplicates == 1 ? QStringLiteral("1 duplicate track")
                                         : QStringLiteral("%1 duplicate tracks").arg(duplicates));
      }
      if (pl.name == selected) {
        selectedRow = model->rowCount();
      }
      model->appendRow(item);
    }
    m_playlistView->setModel(model);
    connect(m_playlistView->selectionModel(), &QItemSelectionModel::currentChanged, this,
            &MainWindow::onPlaylistSelectionChanged);
    m_libraryModel->updatePlaylistMembership(m_playlistMgr->allReferencedTrackPaths());

    if (playlistView && selectedRow >= 0) {
      m_playlistView->setCurrentIndex(model->index(selectedRow, 0));
      onPlaylistSelectionChanged();
    }
    updatePlaylistMembershipHighlights();
  });
  connect(m_playlistView, &QListView::clicked, this, &MainWindow::onPlaylistSelectionChanged);

  connect(m_playlistMgr, &PlaylistManager::playlistWriteRefused, this,
          [this](const QString &playlistName, int declaredRevision) {
            CommonUi::showWarning(
                this, QStringLiteral("Playlist left untouched"),
                QStringLiteral("\"%1\" was written by a newer musicplayer build "
                               "(playlist data revision %2; this build writes %3), so it was "
                               "not modified.\n\nUpdate the dotfiles checkout and run "
                               "`make build APP=musicplayer` to rebuild musicplayer, then try again.")
                    .arg(playlistName)
                    .arg(declaredRevision)
                    .arg(XspfHandler::kDataRevision));
          });
}
