#pragma once

#include "streaming/core/streamassignments.h"
#include "streaming/core/torrenthistory.h"

#include <QDialog>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QString>

#include <optional>

class QComboBox;
class QLabel;
class QLineEdit;
class QProcess;
class QPushButton;
class QSpacerItem;
class QSplitter;
class QStandardItem;
class QStandardItemModel;
class QTreeWidget;
class QTreeWidgetItem;
class QTimer;
class QWidget;
class MediaTreeView;
class StreamController;
namespace CommonUi {
class HistoryCompleter;
}

/// One window for magnets, assignments and files. Opening it connects to
/// watchlistd and warms the remembered releases without playing anything.
class StreamDialog : public QDialog {
  Q_OBJECT
public:
  struct PreloadSource {
    QString source;
    QString hash;
    QString title;
  };

  explicit StreamDialog(StreamController *controller, QWidget *parent = nullptr);

  void preloadRemembered(const QString &preferredTargetKey = QString());
  static QList<PreloadSource> rememberedPreloadSources(
      const QString &itemID, const QList<StreamAssignment> &itemAssignments,
      const QList<TorrentHistoryEntry> &history, const QString &resumeSource,
      const QString &resumeHash, const QString &title,
      const QString &preferredTargetKey = QString());

  void setSuggestion(const QString &title, const QString &itemID,
                     const QString &episodeHint = QString());

  void setAssignmentContext(const QString &title, const QString &itemID,
                            const QList<StreamAssignmentTarget> &targets);
  void playAssignmentTarget(const QString &targetKey);
  /// Tests point this at a temporary file; the app uses the host-scoped default.
  void setAssignmentStorePath(const QString &path);
  /// Tests point this at a temporary file; the app uses the host-scoped default.
  void setSearchHistoryStorePath(const QString &path);
  /// Populates the loaded torrent state without contacting watchlistd.
  void setLoadedTorrent(const QString &source, const QString &hash, const QString &title,
                        const QJsonObject &status);
  /// Marks the last-played release/file from cache without streaming it.
  void setResumeContext(const QString &source, const QString &hash, qint64 fileID,
                        const QString &fileName, double positionSeconds);

public slots:
  void runSearch();
  void loadSearchResult(QTreeWidgetItem *item);

private:
  void buildUi();
  void chooseTorrentFile();
  void playFromInput();
  void addTorrentLink(const QString &input, bool autoPlay,
                      const QString &title = QString());
  void pollTorrent(const QString &hash, bool autoPlay, quint64 loadGeneration);
  void showFiles(const QJsonObject &status, bool autoPlay);
  void playSelectedFile();
  void playFile(int fileId, double startSeconds = 0);
  void stopCurrentPlayer();
  void pollPlaybackStatus();
  void stopPlaybackPolling();
  void rebuildFileTree(const QList<TorrentFileInfo> &files);
  int selectedFileId() const;
  void focusFile(int fileId);
  void markFileAsCurrent(int fileID);
  bool rememberCurrentTorrent(int fileID, double positionSeconds = 0);
  void applyFileFilter(const QString &text);

  void refreshTargets(bool selectResumeTarget);
  void refreshTargetChildren(QTreeWidgetItem *item, const StreamAssignmentTarget &target);
  void selectTarget(const QString &targetKey, bool loadCached);
  void selectTargetForFile(const QString &fileName, int fileID);
  void markTargetChild(int fileID);
  void onTargetSelectionChanged();
  QTreeWidgetItem *currentTargetItem() const;
  const StreamAssignmentTarget *currentTarget() const;
  const StreamAssignmentTarget *targetForKey(const QString &key) const;
  const StreamAssignment *currentAssignment() const;
  void refreshAssignmentEditor();
  void refreshAssignmentFolders();
  void refreshAssignmentFiles();
  QList<TorrentFileInfo> filesForAssignment(const StreamAssignment *assignment,
                                            bool requireSameTorrent) const;
  QList<TorrentFileInfo> videosForAssignment(const QList<TorrentFileInfo> &files,
                                             const StreamAssignment &assignment) const;
  void launchAssignmentLoad(const QString &source, bool reportAssignmentFailure);
  void assignLoadedTorrent();
  void toggleAssignment();
  void playTarget();
  void playTargetFile(int fileID, const QString &fileName, double positionSeconds);
  void unassignCurrentTarget();
  void setAssignmentMessage(const QString &text, bool error = false);

  void refreshRecentSources();
  void onRecentSourceActivated(int index);
  void forgetRecentSource();

  void loadCachedAssignment(const StreamAssignment &assignment);
  QJsonObject cachedStatusForHash(const QString &hash) const;
  QString sourceForHash(const QString &hash) const;
  QString assignmentTitle(const StreamAssignment &assignment) const;
  QString currentFileNameForAssignment(const StreamAssignment &assignment) const;
  QString resumeFileNameForAssignment(const StreamAssignment &assignment) const;
  std::optional<double> resumePositionForAssignment(const StreamAssignment &assignment) const;
  int assignmentSeason(const StreamAssignment &assignment) const;

  void setStatus(const QString &text, bool error = false);
  void setBusy(bool busy);
  void setFileAreaVisible(bool visible);
  void resetFiles();
  QString statusTitle(const QJsonObject &status) const;
  const TorrentHistoryEntry *findHistoryEntry(const QString &hash) const;
  QString sourceFromInput() const;
  bool inputLooksLoadable(const QString &input) const;

  StreamController *m_controller;
  QList<StreamAssignmentTarget> m_assignmentTargets;
  bool m_assignmentBusy = false;
  bool m_torrentLoadedInServer = false;
  bool m_selectingTarget = false;

  QString m_title;
  QString m_itemID;
  QString m_episodeHint;
  QString m_hash;
  QString m_loadedInput;
  QString m_loadedTitle;
  QJsonObject m_status;

  QString m_selectedTargetKey;
  int m_currentEpisodeFileID = 0;
  double m_currentEpisodePosition = 0;

  QString m_resumeSource;
  QString m_resumeHash;
  QString m_resumeFileName;
  int m_resumeFileID = 0;
  double m_resumePosition = 0;

  int m_pendingFileID = 0;
  double m_pendingPosition = 0;

  QLabel *m_heading = nullptr;
  QLabel *m_hint = nullptr;
  QLineEdit *m_linkEdit = nullptr;
  QLineEdit *m_searchEdit = nullptr;
  CommonUi::HistoryCompleter *m_searchHistoryCompleter = nullptr;
  QPushButton *m_searchButton = nullptr;
  QTreeWidget *m_searchResults = nullptr;
  QComboBox *m_recentCombo = nullptr;
  QPushButton *m_forgetButton = nullptr;
  QPushButton *m_browseButton = nullptr;
  QPushButton *m_playButton = nullptr;
  QLabel *m_statusLabel = nullptr;

  QSplitter *m_splitter = nullptr;
  QTreeWidget *m_targetTree = nullptr;
  QLabel *m_assignmentHint = nullptr;
  QWidget *m_editor = nullptr;
  QWidget *m_fileRow = nullptr;
  QSpacerItem *m_gapSpacer = nullptr;
  QComboBox *m_folderCombo = nullptr;
  QComboBox *m_fileCombo = nullptr;
  QLineEdit *m_filterEdit = nullptr;
  MediaTreeView *m_files = nullptr;
  QStandardItemModel *m_fileModel = nullptr;
  QHash<int, QStandardItem *> m_fileItems;
  QString m_fileFolderBoundary;
  QPushButton *m_assignButton = nullptr;
  QPushButton *m_targetPlayButton = nullptr;
  QLabel *m_assignmentMessage = nullptr;

  QPointer<QProcess> m_player;
  QTimer *m_playbackTimer = nullptr;
  QString m_playbackTitle;
  QString m_playbackResumeAt;
  qint64 m_playbackFileSize = 0;
  qint64 m_playbackLastBytes = 0;
  qint64 m_playbackLastPollMs = 0;
  double m_playbackBytesPerSecond = 0;
  int m_pollAttempts = 0;
  quint64 m_loadGeneration = 0;
};
