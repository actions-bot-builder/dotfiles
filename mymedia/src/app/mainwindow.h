#pragma once

#include "bookmarks/view/bookmarkviewerwidget.h"
#include "bookmarks/sync/bookmarkservice.h"
#include "streaming/core/streamassignments.h"
#include "core/config.h"
#include "app/contractgate.h"
#include "media/playback/foldermanager.h"
#include "catalogue/imdbapi.h"
#include "media/history/mpvbrowserwidget.h"
#include "core/settingsmanager.h"
#include <common-qt/thumbnail_manager.h>
#include "watchlist/view/watchlistwidget.h"
#include <common-qt/tab_widget.h>

#include <QWidget>

// MyMedia main window and its library, search and watchlist views.

class TorrentStreamManager;
class WatchlistServices;

class StreamAssignmentService;
class StreamController;

class MainWindow : public QWidget {
  Q_OBJECT
public:
  explicit MainWindow(const QString &initialTab = QString(),
                      const QString &initialAddImdb = QString(),
                      const QString &initialTitle = QString(), QWidget *parent = nullptr,
                      const QString &initialViewImdb = QString());
  ~MainWindow() override;

  /// Runs the remote GitHub contract check in parallel with startup while
  /// holding non-GET writes until it settles.
  void startRemoteContractCheck(const ContractGate::Options &options);

public slots:
  void activateExisting(const QString &command = QString());
  void switchToTab(const QString &tabName);
  void shutdown();

private slots:
  void onTabChanged(int index);
  void openSettings();
  void openSettingsTab(int tabIndex);
  /// Opens the torrent stream dialog. `title`/`itemID` come from a watchlist
  /// row; both empty is the general "Stream" entry point. `targets` populates
  /// the seasons and movies assignment list for a show or movie, and
  /// `playTargetKey` starts that target's saved assignment immediately.
  void openStreamDialog(const QString &title = QString(), const QString &itemID = QString(),
                        const QList<StreamAssignmentTarget> &targets = {},
                        const QString &playTargetKey = QString(),
                        const QString &resumeSource = QString(),
                        const QString &resumeHash = QString(), qint64 resumeFileID = 0,
                        const QString &resumeFileName = QString(),
                        double resumePositionSeconds = 0);

private:
  void setupUi();
  void applyTorrentOptions();
  /// Resumes a known torrent file; the torrent window opens instead when impossible.
  void resumeTorrentStream(const QString &title, const QString &itemID,
                           const QList<StreamAssignmentTarget> &targets,
                           const QString &source, const QString &hash, qint64 fileID,
                           const QString &fileName, double positionSeconds);
  void handleTorrentResume(const QString &title, const QString &itemID,
                           const QList<StreamAssignmentTarget> &targets,
                           const QString &source, const QString &hash, qint64 fileID,
                           const QString &fileName, double positionSeconds);

  Config m_config;
  ThumbnailManager *m_thumbMgr = nullptr;
  FolderManager *m_folderMgr = nullptr;
  SettingsManager *m_settingsMgr = nullptr;
  ImdbApi *m_imdbApi = nullptr;
  TorrentStreamManager *m_torrentMgr = nullptr;
  StreamAssignmentService *m_streamAssignments = nullptr;
  StreamController *m_streamController = nullptr;

  CommonUi::TabWidget *m_tabs = nullptr;
  WatchlistClient *m_watchlistClient = nullptr;
  WatchlistServices *m_watchlistServices = nullptr;
  WatchlistWidget *m_watchlistWidget = nullptr;
  BookmarkService *m_bookmarkService = nullptr;
  MpvBrowserWidget *m_mpvWidget = nullptr;
  BookmarkViewerWidget *m_bookmarkWidget = nullptr;

  QString m_initialTab;
  QString m_initialAddImdb;
  QString m_initialTitle;
  QString m_initialViewImdb;
  bool m_shutdownComplete = false;
};
