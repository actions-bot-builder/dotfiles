#include "track_model.h"

#include <common-qt/reorder_mime.h>

#include "../ui/track_icons.h"
#include <common-qt/theme.h>
#include <common-qt/widgets.h>

TrackModel::TrackModel(QObject *parent) : QAbstractTableModel(parent) {}

int TrackModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : m_tracks.size();
}

int TrackModel::columnCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : ColumnCount;
}

QVariant TrackModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() < 0 || index.row() >= m_tracks.size()) {
    return {};
  }

  const TrackItem &item = m_tracks[index.row()];
  const bool isCurrentPlaying =
      (!m_playingFilePath.isEmpty() &&
       (item.filePath == m_playingFilePath || item.canonicalPath == m_playingFilePath));

  if (role == FilePathRole)
    return item.filePath;
  if (role == CanonicalPathRole)
    return item.canonicalPath;
  if (role == IsInPlaylistRole)
    return item.isInPlaylist;
  if (role == IsFolderHiddenRole)
    return item.isFolderHidden;
  if (role == RawDurationMsRole)
    return item.durationMs;
  if (role == LastModifiedTimeRole)
    return item.lastModifiedTime;
  if (role == IsPlayingRole)
    return isCurrentPlaying;
  if (role == IsTrashedRole)
    return item.isTrashed;
  if (role == IsPendingTrashRole)
    return isPendingTrashRow(index.row());

  if (isPendingTrashRow(index.row())) {
    if (role == Qt::DisplayRole) {
      if (index.column() == ColTitle) {
        return QStringLiteral("Move song to trash?");
      }
      return QString();
    }
    if (role == Qt::ForegroundRole) {
      return CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
    }
    if (role == Qt::FontRole) {
      QFont font;
      font.setBold(true);
      return font;
    }
    if (role == Qt::TextAlignmentRole) {
      return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    }
    if (role == Qt::BackgroundRole) {
      QColor pending = CommonUi::themeColor(CommonUi::ColorRole::DimText);
      pending.setAlpha(45);
      return pending;
    }
  }

  if (role == Qt::ForegroundRole && item.isTrashed) {
    return CommonUi::themeColor(CommonUi::ColorRole::DimText);
  }

  if (role == Qt::BackgroundRole) {
    if (isCurrentPlaying && !item.isTrashed) {
      QColor playing = CommonUi::themeColor(CommonUi::ColorRole::Rose);
      playing.setAlpha(100);
      return playing;
    }
    return {};
  }

  if (role == Qt::FontRole && isCurrentPlaying && !item.isTrashed) {
    QFont font;
    font.setBold(true);
    return font;
  }

  if (role == Qt::ToolTipRole && index.column() == ColDate) {
    return TrackItem::formatDateTime(item.lastModifiedTime);
  }

  if (role == Qt::TextAlignmentRole) {
    if (index.column() == ColPlaylistCheck || index.column() == ColTrackNumber ||
        index.column() == ColYear || index.column() == ColDuration) {
      return Qt::AlignCenter;
    }
    return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
  }

  if (role == Qt::DisplayRole) {
    switch (index.column()) {
    case ColTitle:
      return item.displayTitle();
    case ColArtist:
      return item.artist;
    case ColAlbum:
      return item.album;
    case ColDuration:
      return TrackItem::formatDuration(item.durationMs);
    case ColTrackNumber:
      return item.trackNumber > 0 ? QString::number(item.trackNumber) : QString();
    case ColYear:
      return item.year > 0 ? QString::number(item.year) : QString();
    case ColDate:
      return TrackItem::formatDate(item.lastModifiedTime);
    case ColPath:
      return item.filePath;
    default:
      return {};
    }
  }

  return {};
}

QVariant TrackModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (orientation != Qt::Horizontal) {
    return {};
  }

  if (role == Qt::DecorationRole) {
    return section == ColPlaylistCheck ? QVariant(TrackIcons::playlistIcon()) : QVariant();
  }

  if (role == Qt::DisplayRole) {
    switch (section) {
    case ColTitle:
      return QStringLiteral("Title");
    case ColArtist:
      return QStringLiteral("Artist");
    case ColAlbum:
      return QStringLiteral("Album");
    case ColDuration:
      return QStringLiteral("Length");
    case ColTrackNumber:
      return QStringLiteral("Track");
    case ColYear:
      return QStringLiteral("Year");
    case ColDate:
      return QStringLiteral("Date");
    case ColPath:
      return QStringLiteral("Path");
    case ColArtistCircles:
      return QStringLiteral("Links");
    default:
      return {};
    }
  }

  if (role == Qt::AccessibleTextRole || role == Qt::ToolTipRole) {
    switch (section) {
    case ColPlaylistCheck:
      return QStringLiteral("In Playlist");
    case ColAlbumArt:
      return QStringLiteral("Album Art");
    case ColArtistCircles:
      return QStringLiteral("Links");
    default:
      return headerData(section, orientation, Qt::DisplayRole);
    }
  }

  return {};
}

void TrackModel::setPlayingFilePath(const QString &filePath) {
  if (m_playingFilePath == filePath) {
    return;
  }
  m_playingFilePath = filePath;
  // An empty model has no rows to repaint: index(m_tracks.size() - 1) is row
  // -1, and a dataChanged spanning rows 0..-1 is not a valid range.
  if (m_tracks.isEmpty()) {
    return;
  }
  emit dataChanged(index(0, 0), index(m_tracks.size() - 1, ColumnCount - 1),
                   {Qt::BackgroundRole, Qt::FontRole, IsPlayingRole});
}

void TrackModel::setTracks(const QList<TrackItem> &tracks) {
  beginResetModel();
  m_tracks = tracks;
  m_pendingTrashRows.clear();
  endResetModel();
}

void TrackModel::addTrack(const TrackItem &track) {
  const int row = m_tracks.size();
  beginInsertRows(QModelIndex(), row, row);
  m_tracks.append(track);
  endInsertRows();
}

void TrackModel::updateTrack(int row, const TrackItem &track) {
  if (row >= 0 && row < m_tracks.size()) {
    m_tracks[row] = track;
    emit dataChanged(index(row, 0), index(row, ColumnCount - 1));
  }
}

void TrackModel::removeTrack(int row) {
  if (row >= 0 && row < m_tracks.size()) {
    beginRemoveRows(QModelIndex(), row, row);
    m_tracks.removeAt(row);
    endRemoveRows();
  }
}

void TrackModel::clear() {
  beginResetModel();
  m_tracks.clear();
  m_pendingTrashRows.clear();
  endResetModel();
}

const TrackItem *TrackModel::trackAt(int row) const {
  if (row >= 0 && row < m_tracks.size()) {
    return &m_tracks[row];
  }
  return nullptr;
}

TrackItem *TrackModel::trackAt(int row) {
  if (row >= 0 && row < m_tracks.size()) {
    return &m_tracks[row];
  }
  return nullptr;
}

void TrackModel::updatePlaylistMembership(const QSet<QString> &allPlaylistPaths) {
  for (int i = 0; i < m_tracks.size(); ++i) {
    const bool in = allPlaylistPaths.contains(m_tracks[i].filePath) ||
                    allPlaylistPaths.contains(m_tracks[i].canonicalPath);
    if (m_tracks[i].isInPlaylist != in) {
      m_tracks[i].isInPlaylist = in;
      emit dataChanged(index(i, ColPlaylistCheck), index(i, ColPlaylistCheck));
    }
  }
}

void TrackModel::updateHiddenFolderFlags(const QStringList &hiddenFolders) {
  for (int i = 0; i < m_tracks.size(); ++i) {
    bool hidden = false;
    const QString p = m_tracks[i].canonicalPath;
    for (const QString &hf : hiddenFolders) {
      if (p.startsWith(hf)) {
        hidden = true;
        break;
      }
    }
    m_tracks[i].isFolderHidden = hidden;
  }
}

void TrackModel::setPendingTrashRows(const QList<int> &rows) {
  m_pendingTrashRows = rows;
  if (!rows.isEmpty()) {
    const int r = rows.first();
    emit dataChanged(index(r, 0), index(r, ColumnCount - 1));
  }
}

void TrackModel::clearPendingTrashRows() {
  if (!m_pendingTrashRows.isEmpty()) {
    const int r = m_pendingTrashRows.first();
    m_pendingTrashRows.clear();
    emit dataChanged(index(r, 0), index(r, ColumnCount - 1));
  }
}

bool TrackModel::isPendingTrashRow(int row) const {
  return !m_pendingTrashRows.isEmpty() && m_pendingTrashRows.first() == row;
}

QString TrackModel::reorderMimeType() {
  return QStringLiteral("application/x-musicplayer-track-order");
}

static CommonUi::ReorderMime reorderMime() {
  return CommonUi::ReorderMime(TrackModel::reorderMimeType());
}

Qt::ItemFlags TrackModel::flags(const QModelIndex &index) const {
  Qt::ItemFlags itemFlags = QAbstractTableModel::flags(index);
  if (index.isValid()) {
    itemFlags |= Qt::ItemIsDragEnabled;
    if (m_reorderable) {
      itemFlags |= Qt::ItemIsDropEnabled;
    }
  }
  return itemFlags;
}

QMimeData *TrackModel::mimeData(const QModelIndexList &indexes) const {
  QSet<int> rows;
  for (const QModelIndex &index : indexes) {
    if (index.isValid()) {
      rows.insert(index.row());
    }
  }
  if (rows.isEmpty()) {
    return nullptr;
  }

  if (!m_reorderable) {
    // In library view, drags are meant for external drop targets (e.g. file managers).
    // They carry URLs, not reorder paths, so reordering inside the library is impossible.
    QList<int> sortedRows = rows.values();
    std::sort(sortedRows.begin(), sortedRows.end());
    QList<QUrl> urls;
    for (int row : sortedRows) {
      const TrackItem *track = trackAt(row);
      if (!track) continue;
      const QString path = track->canonicalPath.isEmpty() ? track->filePath : track->canonicalPath;
      if (!path.isEmpty()) {
        urls.append(QUrl::fromLocalFile(path));
      }
    }
    if (urls.isEmpty()) {
      return nullptr;
    }
    auto *data = new QMimeData();
    data->setUrls(urls);
    return data;
  }

  // A move carries one run of neighbouring rows. Rows with a song between them cannot
  // land in a gap without pushing that song too.
  const int first = *std::min_element(rows.begin(), rows.end());
  const int last = *std::max_element(rows.begin(), rows.end());
  if (last - first + 1 != rows.size()) {
    return nullptr;
  }

  // The source model's rows are the stored order, so the block is emitted in it.
  QStringList paths;
  QList<QUrl> urls;
  for (int row = first; row <= last; ++row) {
    const TrackItem *track = trackAt(row);
    if (!track) {
      return nullptr;
    }
    const QString path = track->canonicalPath.isEmpty() ? track->filePath : track->canonicalPath;
    paths.append(path);
    if (!path.isEmpty()) {
      urls.append(QUrl::fromLocalFile(path));
    }
  }

  QMimeData *data = reorderMime().create(paths);
  data->setUrls(urls);
  return data;
}

QStringList TrackModel::reorderPaths(const QMimeData *data) {
  return reorderMime().keys(data);
}

QStringList TrackModel::mimeTypes() const {
  // Keep URLs discoverable by external drop targets (file managers and browser
  // upload controls) as well as the private payload used for playlist reorders.
  return {reorderMimeType(), QStringLiteral("text/uri-list")};
}

Qt::DropActions TrackModel::supportedDropActions() const {
  return Qt::CopyAction | Qt::MoveAction;
}

Qt::DropActions TrackModel::supportedDragActions() const {
  // Songs only ever leave the app as copies. Reordering inside a
  // playlist is a view-level operation, not a move of the file.
  return Qt::CopyAction;
}

bool TrackModel::canDropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
                                 const QModelIndex &parent) const {
  Q_UNUSED(action);
  Q_UNUSED(row);
  Q_UNUSED(column);
  Q_UNUSED(parent);
  return m_reorderable && reorderMime().matches(data);
}
