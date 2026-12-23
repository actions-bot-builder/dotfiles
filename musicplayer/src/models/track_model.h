#pragma once

#include "track_item.h"
#include <QAbstractTableModel>
#include <QList>
#include <QStringList>

// Track table model and its columns and roles.

class QMimeData;

class TrackModel : public QAbstractTableModel {
  Q_OBJECT

public:
  enum Column {
    ColPlaylistCheck = 0,
    ColTitle,
    ColArtist,
    ColAlbum,
    ColDuration,
    ColTrackNumber,
    ColYear,
    ColDate,
    ColPath,
    /// Kept last on purpose: the column numbers go into the machine config, so
    /// every stored width, visibility and sort keeps meaning the same column.
    /// Where the art sits on screen is the header's to decide.
    ColAlbumArt,
    /// Header text "Links". Renders linked author circles and a "+" circle
    /// when any author lacks a Spotify URL.
    ColArtistCircles,
    ColumnCount
  };

  enum Roles {
    FilePathRole = Qt::UserRole + 1,
    CanonicalPathRole,
    IsInPlaylistRole,
    IsFolderHiddenRole,
    RawDurationMsRole,
    LastModifiedTimeRole,
    IsPlayingRole,
    IsTrashedRole,
    IsPendingTrashRole
  };

  explicit TrackModel(QObject *parent = nullptr);

  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  int columnCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
  QVariant headerData(int section, Qt::Orientation orientation,
                      int role = Qt::DisplayRole) const override;

  void setTracks(const QList<TrackItem> &tracks);
  void addTrack(const TrackItem &track);
  void updateTrack(int row, const TrackItem &track);
  void removeTrack(int row);
  void clear();

  const TrackItem *trackAt(int row) const;
  TrackItem *trackAt(int row);
  const QList<TrackItem> &tracks() const { return m_tracks; }

  void setPlayingFilePath(const QString &filePath);
  QString playingFilePath() const { return m_playingFilePath; }

  void updatePlaylistMembership(const QSet<QString> &allPlaylistPaths);
  void updateHiddenFolderFlags(const QStringList &hiddenFolders);

  void setPendingTrashRows(const QList<int> &rows);
  void clearPendingTrashRows();
  bool isPendingTrashRow(int row) const;

  /// Only a playlist has a stored order worth reordering, so the view says when
  /// dragging means anything. A reorder drag then carries a contiguous run of rows.
  void setReorderable(bool reorderable) { m_reorderable = reorderable; }
  bool reorderable() const { return m_reorderable; }

  Qt::ItemFlags flags(const QModelIndex &index) const override;
  QMimeData *mimeData(const QModelIndexList &indexes) const override;
  QStringList mimeTypes() const override;
  Qt::DropActions supportedDropActions() const override;
  Qt::DropActions supportedDragActions() const override;
  bool canDropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
                       const QModelIndex &parent) const override;

  /// The format a reorder drag carries: one path per line, in stored order. Rows with
  /// another song between them are not a run and are never offered.
  static QString reorderMimeType();
  static QStringList reorderPaths(const QMimeData *data);

private:
  QList<TrackItem> m_tracks;
  QString m_playingFilePath;
  bool m_reorderable = false;
  QList<int> m_pendingTrashRows;
};
