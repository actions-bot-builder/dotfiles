#pragma once

#include "media/playback/foldermanager.h"
#include "media/history/historyentry.h"
#include "streaming/core/streamassignments.h"
#include "core/models.h"
#include "core/settingsmanager.h"
#include <common-qt/search_filter_header.h>
#include <common-qt/thumbnail_manager.h>

// Embedded mpv player browser widget.

namespace CommonUi {
class PanelFocusController;
}
#include <QCheckBox>
#include <QFileSystemWatcher>
#include <QHash>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QPushButton>
#include <QSplitter>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>
#include <QWidget>

#include <functional>

class HistoryModel;
class StreamAssignmentService;
class WatchlistClient;
class HistoryItemDelegate;
class MediaTreeWidget;
using ThumbnailManager = CommonUi::ThumbnailManager;

class MpvBrowserWidget : public QWidget {
  Q_OBJECT
public:
  explicit MpvBrowserWidget(FolderManager *folderMgr, SettingsManager *settingsMgr,
                            ThumbnailManager *thumbMgr,
                            WatchlistClient *workspace = nullptr,
                            QWidget *parent = nullptr,
                            std::function<QList<MediaItem>()> watchlistSnapshotLoader = {},
                            StreamAssignmentService *streamAssignments = nullptr);
  ~MpvBrowserWidget() override;

  void initialize();
  void focusSearch();
  void refreshAll();
  void selectAndExpandFolder(const QString &folderPath);
  bool isExcludeMissing() const;
  void setExcludeMissing(bool exclude);

signals:
  void foldersUpdated(const QStringList &folders);
  void openHistorySettingsRequested();
  /// Resume this torrent row; the main window opens the dialog if the file is unknown.
  void torrentResumeRequested(const QString &title, const QString &itemID,
                              const QList<StreamAssignmentTarget> &targets,
                              const QString &source, const QString &hash, qint64 fileID,
                              const QString &fileName, double positionSeconds);

protected:
  bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
  void onHistoryLoaded(const QList<HistoryEntry> &entries);
  void applyFilter();
  void onHistoryActivated(const QModelIndex &index);
  void showHistoryContextMenu(const QPoint &pos);
  void copyFocusedFullPath();
  void openInDolphin(const QString &path);
  /// Reveals a history path, falling back to the nearest folder still inside
  /// a marked media folder when the played file has been deleted.
  void revealHistoryPath(const QString &path);
  void ignoreFolder(const QString &folderPath);
  void checkIncompleteFiles();
  void updateIncompleteWatches();

private:
  void setupUi();
  void startHistoryLoad();
  void resumeTorrentEntry(const HistoryEntry &entry);
  void launchMpv(const QString &path);
  void selectFirstHistory();
  void selectFirstMedia();
  /// Mirrors the selected history entry in the media tree: the file itself when
  /// it is still there, otherwise the nearest surviving ancestor inside a
  /// marked folder (MediaTreeWidget::focusPath walks up).
  void focusMediaTreeAt(const QModelIndex &historyIndex);

  FolderManager *m_folderMgr;
  SettingsManager *m_settingsMgr;
  ThumbnailManager *m_thumbMgr;
  WatchlistClient *m_client = nullptr;
  std::function<QList<MediaItem>()> m_watchlistSnapshotLoader;
  StreamAssignmentService *m_streamAssignments = nullptr;
  HistoryModel *m_historyModel = nullptr;
  MediaTreeWidget *m_mediaTree = nullptr;
  /// Items that contributed a torrent history row, for target building.
  QHash<QString, MediaItem> m_torrentItems;
  QString m_historyPath;
  bool m_historyLoadPending = false;
  bool m_initialized = false;

  CommonUi::SearchFilterHeader *m_header = nullptr;
  QCheckBox *m_seeAllFilesCheck = nullptr;
  QCheckBox *m_excludeMissingCheck = nullptr;
  QLabel *m_helpLabel = nullptr;
  QListView *m_historyView = nullptr;

  QTimer *m_incompleteTimer = nullptr;
  QFileSystemWatcher *m_fileWatcher = nullptr;
  CommonUi::PanelFocusController *m_panelFocus = nullptr;
};
