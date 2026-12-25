#include "api/watchlistclient.h"
#include "app/mainwindow.h"
#include <dotfiles-qt/update_notice.h>
#include <common-qt/ui.h>
#include "app/ipccommand.h"
#include "bookmarks/sync/bookmarkservice.h"
#include <common-qt/pending_network_tracker.h>
#include "media/playback/playbackresolver.h"
#include "streaming/dialog/streamdialog.h"
#include "streaming/core/streamassignmentservice.h"
#include "streaming/streamcontroller.h"
#include "streaming/core/torrentresume.h"
#include "streaming/core/torrentstreammanager.h"
#include "app/settingsdialog.h"
#include "app/styles.h"
#include "watchlist/controller/watchlistservices.h"
#include "api/watchlistrepository.h"

#include <common-qt/async_task.h>
#include <common-qt/widgets.h>
#include <QDesktopServices>
#include <QPointer>

static constexpr int kShutdownNetworkWaitMs = 5000;
static constexpr qint64 kThumbnailCacheBudgetBytes = 16LL * 1024 * 1024;

MainWindow::MainWindow(const QString &initialTab, const QString &initialAddImdb,
                       const QString &initialTitle, QWidget *parent,
                       const QString &initialViewImdb)
    : QWidget(parent), m_config(Config::load()), m_thumbMgr(new ThumbnailManager(this)),
      m_folderMgr(new FolderManager(this)), m_settingsMgr(new SettingsManager(this)),
      m_imdbApi(new ImdbApi(this)), m_torrentMgr(new TorrentStreamManager(this)),
      m_initialTab(initialTab), m_initialAddImdb(initialAddImdb), m_initialTitle(initialTitle),
      m_initialViewImdb(initialViewImdb) {
  m_thumbMgr->setByteBudget(kThumbnailCacheBudgetBytes);
  m_streamAssignments =
      new StreamAssignmentService(StreamAssignmentStore::defaultFilePath(), this);
  m_streamController = new StreamController(m_torrentMgr, this, m_streamAssignments);
  setupUi();

  if (QScreen *screen = QGuiApplication::screenAt(QCursor::pos())) {
    const QRect available = screen->availableGeometry();
    move(available.center() - rect().center());
  }

  connect(qApp, &QCoreApplication::aboutToQuit, this, &MainWindow::shutdown);

  if (!m_initialViewImdb.isEmpty()) {
    switchToTab("watchlist");
    m_watchlistWidget->openItemById(m_initialViewImdb);
  } else if (!m_initialAddImdb.isEmpty()) {
    switchToTab("watchlist");
    QTimer::singleShot(150, this, [this]() {
      m_watchlistWidget->openAddDialogForImdb(m_initialAddImdb, m_initialTitle);
    });
  } else if (!m_initialTab.isEmpty()) {
    switchToTab(m_initialTab);
  } else {
    m_watchlistWidget->initialize();
    m_watchlistWidget->focusSearch();
  }
}

MainWindow::~MainWindow() {
  shutdown();
  // The client outlives the widgets that hold non-owning pointers to it.
  delete m_watchlistWidget;
  m_watchlistWidget = nullptr;
  delete m_mpvWidget;
  m_mpvWidget = nullptr;
}

void MainWindow::startRemoteContractCheck(const ContractGate::Options &options) {
  if (!ContractGate::shouldCheckRemote(options)) {
    return;
  }
  if (m_watchlistClient) {
    m_watchlistClient->setWriteGate(WatchlistGateway::WriteGate::Deferred);
  }
  const QPointer<MainWindow> guard(this);
  CommonUi::AsyncTask<ContractGate::Verdict>::run(
      this, [options](const auto &) { return ContractGate::checkRemote(options); },
      [guard](const ContractGate::Verdict &gate) {
        if (!guard) {
          return;
        }
        if (gate.blocked) {
          if (guard->m_watchlistClient) {
            guard->m_watchlistClient->setWriteGate(WatchlistGateway::WriteGate::Blocked,
                                                   gate.reason);
          }
          CommonUi::showError(guard, QStringLiteral("MyMedia needs to be rebuilt"), gate.reason);
          QCoreApplication::exit(1);
          return;
        }
        if (guard->m_watchlistClient) {
          guard->m_watchlistClient->setWriteGate(WatchlistGateway::WriteGate::Allowed);
        }
      },
      [guard](const QString &) {
        if (guard && guard->m_watchlistClient) {
          guard->m_watchlistClient->setWriteGate(WatchlistGateway::WriteGate::Allowed);
        }
      });
}

void MainWindow::shutdown() {
  if (m_shutdownComplete) {
    return;
  }
  m_shutdownComplete = true;
  if (m_watchlistWidget) {
    m_watchlistWidget->prepareForShutdown();
  }
  CommonUi::PendingNetworkTracker::instance().waitForCompletion(kShutdownNetworkWaitMs);
}

void MainWindow::setupUi() {
  setWindowTitle("MyMedia — Watchlist, Media & Bookmarks");
  resize(1620, 888);
  applyTorrentOptions();

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  // Keep the tabs inset while the root-level footer can meet the frame edge.
  auto *content = new QWidget(this);
  auto *contentLayout = new QVBoxLayout(content);
  contentLayout->setContentsMargins(6, 6, 6, 6);
  contentLayout->setSpacing(0);
  rootLayout->addWidget(content, 1);

  m_tabs = new CommonUi::TabWidget(content);
  m_tabs->setPaneHorizontalInset(CommonUi::scalePx(8));
  m_tabs->setDocumentMode(true);

  m_bookmarkService = new BookmarkService(m_config, this);
  m_watchlistClient = new WatchlistClient(m_config, this);
  m_watchlistClient->setContractRevision(ContractGate::compiledRevision());
  m_watchlistServices =
      new WatchlistServices(m_watchlistClient, m_imdbApi, this, m_streamAssignments);
  m_imdbApi->setWatchlistClient(m_watchlistClient);
  m_folderMgr->load();
  m_watchlistWidget = new WatchlistWidget(m_config, m_watchlistServices, this,
                                          m_thumbMgr, m_bookmarkService,
                                          m_folderMgr->existingFolders());
  m_watchlistClient->enableEventStream();
  m_mpvWidget = new MpvBrowserWidget(
      m_folderMgr, m_settingsMgr, m_thumbMgr, m_watchlistServices->client(), this,
      [] { return WatchlistRepository::loadCachedSnapshot(); }, m_streamAssignments);
  m_bookmarkWidget = new BookmarkViewerWidget(m_config, m_bookmarkService, this);

  m_tabs->addTab(m_watchlistWidget,
                 CommonUi::Icons::themeIcon({QStringLiteral("view-list-details")},
                                            QStyle::SP_FileDialogListView),
                 "Watchlist");
  m_tabs->addTab(m_mpvWidget, CommonUi::Icons::video(), "Media && History");
  m_tabs->addTab(
      m_bookmarkWidget,
      CommonUi::Icons::themeIcon({QStringLiteral("bookmarks")}, QStyle::SP_DirLinkIcon),
      "Bookmarks");

  auto *cornerWidget = new QWidget(m_tabs);
  cornerWidget->setObjectName(QStringLiteral("mainTabsCornerWidget"));
  auto *cornerLayout = new QHBoxLayout(cornerWidget);
  cornerLayout->setContentsMargins(0, 0, 0, 2);
  cornerLayout->setSpacing(6);

  auto *streamBtn = new QPushButton("Stream", cornerWidget);
  streamBtn->setIcon(CommonUi::Icons::play());
  streamBtn->setToolTip("Stream a torrent with mpv through watchlistd");
  streamBtn->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(streamBtn, CommonUi::StyleVariant::Muted);
  streamBtn->setProperty(CommonUi::StyleProperties::Borderless, true);
  connect(streamBtn, &QPushButton::clicked, this, [this]() { openStreamDialog(); });
  cornerLayout->addWidget(streamBtn);

  auto *settingsBtn = new QPushButton("Settings", cornerWidget);
  settingsBtn->setIcon(CommonUi::Icons::settings());
  settingsBtn->setToolTip("Open Settings (Media Folders, Ignored History, Bookmarks Importer)");
  settingsBtn->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(settingsBtn, CommonUi::StyleVariant::Muted);
  // Keep top-right tab corner controls visually uniform (both borderless).
  settingsBtn->setProperty(CommonUi::StyleProperties::Borderless, true);
  connect(settingsBtn, &QPushButton::clicked, this, &MainWindow::openSettings);
  cornerLayout->addWidget(settingsBtn);

  m_tabs->setCornerWidget(cornerWidget, Qt::TopRightCorner);

  connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::onTabChanged);

  connect(m_mpvWidget, &MpvBrowserWidget::foldersUpdated, this,
          [this](const QStringList &folders) { m_watchlistWidget->refreshLocalRoots(folders); });
  connect(m_mpvWidget, &MpvBrowserWidget::openHistorySettingsRequested, this,
          [this]() { openSettingsTab(SettingsDialog::IgnoredHistoryTab); });

  connect(m_watchlistWidget, &WatchlistWidget::playLocalFileRequested, this,
          [](const QString &path, const QString &itemID, double startSeconds) {
            if (!PlaybackResolver::openInMpv(path, itemID, startSeconds)) {
              CommonUi::ShellActions::openFile(path);
            }
          });

  connect(m_watchlistWidget, &WatchlistWidget::streamTorrentRequested, this,
          [this](const QString &title, const QString &itemID) {
            openStreamDialog(title, itemID);
          });
  connect(m_watchlistWidget, &WatchlistWidget::streamAssignmentsRequested, this,
          [this](const QString &title, const QString &itemID,
                 const QList<StreamAssignmentTarget> &targets) {
            openStreamDialog(title, itemID, targets);
          });
  connect(m_watchlistWidget, &WatchlistWidget::streamAssignmentPlayRequested, this,
          [this](const QString &title, const QString &itemID,
                 const QList<StreamAssignmentTarget> &targets, const QString &targetKey) {
            openStreamDialog(title, itemID, targets, targetKey);
          });
  connect(m_watchlistWidget, &WatchlistWidget::resumeTorrentRequested, this,
          &MainWindow::handleTorrentResume);
  connect(m_mpvWidget, &MpvBrowserWidget::torrentResumeRequested, this,
          &MainWindow::handleTorrentResume);

  connect(m_watchlistWidget, &WatchlistWidget::remotePlayRequested, this,
          [](const QString &streamUrl, const QString &remotePath, const QString &itemID,
             double startSeconds, const QString &nextStreamUrl, const QString &nextRemotePath) {
            if (streamUrl.isEmpty()) {
              return;
            }
            PlaybackResolver::openRemoteInMpv(streamUrl, remotePath, itemID, startSeconds,
                                              nextStreamUrl, nextRemotePath);
          });

  connect(m_watchlistWidget, &WatchlistWidget::openRemoteFolderRequested, this,
          [](const QString &url) {
            if (url.isEmpty()) {
              return;
            }
            QDesktopServices::openUrl(QUrl(url));
          });

  contentLayout->addWidget(m_tabs);
  auto *footer = m_watchlistWidget->footerPanel();
  CommonUi::setInstanceRadius(footer, 0);
  rootLayout->addWidget(footer);
  // Reserve room above the footer + heatmap corner button for floating notices.
  setProperty("commonUiBottomOverlayInset", CommonUi::scalePx(40));

  DotfilesQt::UpdateNotice::attachTo(this, QStringLiteral("mymedia"));

  auto *shortcuts = new CommonUi::ShortcutMap(this);
  shortcuts->add(
      QKeySequence("Ctrl+Tab"),
      [this]() {
        const int next = (m_tabs->currentIndex() + 1) % m_tabs->count();
        m_tabs->setCurrentIndex(next);
      },
      "Next tab");
  shortcuts->add(
      QKeySequence("Ctrl+Shift+Tab"),
      [this]() {
        const int prev = (m_tabs->currentIndex() - 1 + m_tabs->count()) % m_tabs->count();
        m_tabs->setCurrentIndex(prev);
      },
      "Previous tab");

  shortcuts->add(QKeySequence("Alt+1"), [this]() { m_tabs->setCurrentIndex(0); },
                 "Show Watchlist tab");
  shortcuts->add(QKeySequence("Alt+2"), [this]() { m_tabs->setCurrentIndex(1); },
                 "Show MPV tab");
  shortcuts->add(QKeySequence("Alt+3"), [this]() { m_tabs->setCurrentIndex(2); },
                 "Show Bookmarks tab");

  shortcuts->add(
      QKeySequence("Ctrl+F"),
      [this]() {
        QWidget *current = m_tabs->currentWidget();
        if (current == m_watchlistWidget) {
          m_watchlistWidget->focusSearch();
        } else if (current == m_mpvWidget) {
          m_mpvWidget->focusSearch();
        } else if (current == m_bookmarkWidget) {
          m_bookmarkWidget->focusSearch();
        }
      },
      "Focus search");

  CommonUi::EscapeHandler::install(
      this, {.onSingleEscape = [this]() { return m_watchlistWidget->closeMediaTreePopup(); },
             .onDoubleEscape = []() { QApplication::quit(); },
             .doubleEscapeTimeoutMs = 600});
  shortcuts->add(QKeySequence("Ctrl+Q"), []() { QApplication::quit(); }, "Quit");
  shortcuts->add(QKeySequence("Ctrl+Shift+S"), [this]() { openStreamDialog(); },
                 "Stream a torrent");
  shortcuts->add(
      QKeySequence("F1"),
      [this, shortcuts]() { shortcuts->showHelpDialog(this, "MyMedia Shortcuts"); },
      "Keyboard shortcuts");
}

void MainWindow::activateExisting(const QString &command) {
  CommonUi::SingleInstance::activateWindow(this);

  if (command.startsWith("CMD:ADD|")) {
    const auto [imdbId, title] = parseAddRequestCommand(command);
    switchToTab("watchlist");
    if (!imdbId.isEmpty()) {
      QTimer::singleShot(50, this, [this, imdbId, title]() {
        m_watchlistWidget->openAddDialogForImdb(imdbId, title);
      });
    }
    return;
  }

  if (command.startsWith("CMD:VIEW|")) {
    const QString imdbId = parseViewRequestCommand(command);
    if (!imdbId.isEmpty()) {
      switchToTab("watchlist");
      m_watchlistWidget->openItemById(imdbId);
    }
    return;
  }

  if (!command.isEmpty()) {
    switchToTab(command);
  } else {
    onTabChanged(m_tabs->currentIndex());
  }

  if (m_watchlistWidget) {
    m_watchlistWidget->refresh();
  }
  if (m_mpvWidget) {
    m_mpvWidget->refreshAll();
  }
  if (m_bookmarkWidget) {
    m_bookmarkWidget->reload();
  }
}

void MainWindow::switchToTab(const QString &tabName) {
  const QString lower = tabName.trimmed().toLower();
  QWidget *target = nullptr;
  if (lower == "watchlist" || lower == "shows" || lower == "tracker") {
    target = m_watchlistWidget;
  } else if (lower == "mpv" || lower == "media" || lower == "history") {
    target = m_mpvWidget;
  } else if (lower == "bookmarks" || lower == "bookmark" || lower == "urls") {
    target = m_bookmarkWidget;
  }
  if (!target) {
    return;
  }
  const bool changed = m_tabs->currentWidget() != target;
  m_tabs->setCurrentWidget(target);
  if (!changed) {
    onTabChanged(m_tabs->indexOf(target));
  }
}

void MainWindow::onTabChanged(int index) {
  QWidget *target = m_tabs->widget(index);
  if (target == m_watchlistWidget) {
    m_watchlistWidget->initialize();
    m_watchlistWidget->focusSearch();
  } else if (target == m_mpvWidget) {
    m_mpvWidget->initialize();
    m_mpvWidget->focusSearch();
  } else if (target == m_bookmarkWidget) {
    m_bookmarkWidget->initialize();
    m_bookmarkWidget->focusSearch();
  }
}

void MainWindow::openSettings() {
  openSettingsTab(SettingsDialog::MediaFoldersTab);
}

void MainWindow::openStreamDialog(const QString &title, const QString &itemID,
                                  const QList<StreamAssignmentTarget> &targets,
                                  const QString &playTargetKey, const QString &resumeSource,
                                  const QString &resumeHash, qint64 resumeFileID,
                                  const QString &resumeFileName, double resumePositionSeconds) {
  applyTorrentOptions();
  StreamDialog dialog(m_streamController, this);
  dialog.setSuggestion(title, itemID);
  if (!targets.isEmpty()) {
    dialog.setAssignmentContext(title, itemID, targets);
  }
  if (!resumeFileName.isEmpty() || !resumeSource.isEmpty() || !resumeHash.isEmpty()) {
    dialog.setResumeContext(resumeSource, resumeHash, resumeFileID, resumeFileName,
                            resumePositionSeconds);
  }
  dialog.preloadRemembered(playTargetKey);
  if (!playTargetKey.isEmpty()) {
    dialog.playAssignmentTarget(playTargetKey);
  }
  dialog.exec();
}

void MainWindow::handleTorrentResume(const QString &title, const QString &itemID,
                                     const QList<StreamAssignmentTarget> &targets,
                                     const QString &source, const QString &hash, qint64 fileID,
                                     const QString &fileName, double positionSeconds) {
  if (fileID > 0 && (!source.isEmpty() || !hash.isEmpty())) {
    resumeTorrentStream(title, itemID, targets, source, hash, fileID, fileName,
                        positionSeconds);
    return;
  }
  openStreamDialog(title, itemID, targets, QString(), source, hash, fileID, fileName,
                   positionSeconds);
  if (m_watchlistWidget) {
    m_watchlistWidget->torrentResumeFinished(itemID);
  }
}

void MainWindow::resumeTorrentStream(const QString &title, const QString &itemID,
                                     const QList<StreamAssignmentTarget> &targets,
                                     const QString &source, const QString &hash, qint64 fileID,
                                     const QString &fileName, double positionSeconds) {
  applyTorrentOptions();
  if (m_streamController && !m_streamController->isReady()) {
    CommonUi::InAppToast::post(this, QStringLiteral("Connecting to watchlistd…"),
                               title.isEmpty() ? QStringLiteral("MyMedia") : title);
  }
  TorrentResume::Request request;
  request.itemID = itemID;
  request.title = title;
  request.source = source;
  request.hash = hash;
  request.fileID = fileID;
  request.fileName = fileName;
  request.positionSeconds = positionSeconds;
  TorrentResume::play(m_streamController, request,
                      [this, title, itemID, targets, source, hash, fileID, fileName,
                       positionSeconds](bool ok, const QString &error) {
                        if (m_watchlistWidget) {
                          m_watchlistWidget->torrentResumeFinished(itemID);
                        }
                        if (ok) {
                          if (!error.isEmpty()) {
                            CommonUi::showWarning(this, QStringLiteral("Torrent history"), error);
                          }
                          return;
                        }
                        CommonUi::showWarning(
                            this, QStringLiteral("Torrent stream"),
                            error.isEmpty()
                                ? QStringLiteral("The torrent could not be resumed.")
                                : error);
                        openStreamDialog(title, itemID, targets, QString(), source, hash,
                                         fileID, fileName, positionSeconds);
                      });
}

void MainWindow::applyTorrentOptions() {
  if (!m_torrentMgr) {
    return;
  }
  TorrentStreamManager::Options options;
  options.apiUrl = m_config.resolvedWatchlistApiUrl();
  m_torrentMgr->setOptions(options);
}

void MainWindow::openSettingsTab(int tabIndex) {
  const auto initialTab = static_cast<SettingsDialog::Tab>(tabIndex);
  SettingsDialog dlg(m_folderMgr, m_settingsMgr, &m_config, this, initialTab);
  dlg.exec();
  m_watchlistWidget->updateConfig(m_config);
  applyTorrentOptions();
  m_mpvWidget->refreshAll();
  m_watchlistWidget->refreshLocalRoots(m_folderMgr->existingFolders());
}
