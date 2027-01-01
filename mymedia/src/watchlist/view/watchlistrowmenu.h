#pragma once

#include "api/watchlisttypes.h"
#include "watchlist/model/watchlistmodel.h"

#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

class QListView;
class QMenu;
class QModelIndex;
class QPoint;
class QWidget;

/// Builds the context menu of one watchlist card.
/// The menu is a read of the model plus a list of user actions, so it lives
/// outside WatchlistWidget: the widget keeps the actions (they mutate the
/// daemon, dialogs and selection) and this class keeps the entries, their
/// order and their enablement. `build()` runs without a window, which is what
/// the widget tests exercise.
class WatchlistRowMenu : public QObject {
  Q_OBJECT
public:
  /// Everything the menu can do. Each callback receives the row's id (and, for
  /// a collection, the whole selection) so the widget does not have to re-read
  /// the view; an empty callback means the action is not offered.
  struct Actions {
    /// Copies the current selection rather than one title; used by the list,
    /// whose rows can be multi-selected.
    std::function<void()> copySelection;
    std::function<void(const QString &imdbId)> setPoster;
    /// Called after the book was un-ignored, to refresh the review chip.
    std::function<void(const QString &imdbId)> kindleImportRestored;
    std::function<void(const QString &imdbId, bool ignored)> setKindleIgnored;
    /// Asks for a new collection name; empty cancels.
    std::function<QString()> promptCollectionName;
    std::function<void(const QStringList &ids, const QString &name)> assignCollection;
    /// The playlists to offer, read when the menu opens; empty when the user
    /// has not made any yet.
    std::function<QList<PlaylistEntry>()> playlists;
    /// Adds the whole target selection to a playlist, or removes it from one.
    std::function<void(const QString &name, const QStringList &ids, bool present,
                       std::function<void(bool success)>)>
        setPlaylistMembership;
    std::function<void(const QString &imdbId)> showLocalMedia;
    std::function<void(const QString &imdbId)> streamTorrent;
    std::function<void(const QString &imdbId)> setBacklog;
    std::function<void(const QString &imdbId, bool movie)> setMovie;
    std::function<bool(const QString &imdbId)> isSeriesGraphDisabled;
    std::function<void(const QString &imdbId, bool disabled)> setSeriesGraphDisabled;
    std::function<void(const QString &imdbId)> setIgnored;
    std::function<void(const QString &imdbId)> fullyIgnore;
    std::function<void(const QString &imdbId)> reorderToFirst;
    std::function<void(const QString &imdbId)> trash;
    std::function<void(const QString &imdbId)> restore;
    std::function<void(const QString &imdbId, bool ignored)> toggleIgnoreAnilistIssues;
    std::function<bool(const QString &imdbId)> isAnilistIssuesIgnored;
  };

  WatchlistRowMenu(WatchlistModel *model, QWidget *host, Actions actions,
                   QObject *parent = nullptr);

  /// Builds the menu for `index` without showing it. `allowReorder` is false
  /// for the latest-watched panel, whose order comes from history.
  QMenu *build(QListView *view, const QModelIndex &index, bool allowReorder);

  /// Builds the same menu for a title id, used by details-pane background
  /// right-clicks where there is no row under the cursor.
  QMenu *buildForItem(const QString &imdbId, bool allowReorder = true);

  void show(QListView *view, const QPoint &pos, bool allowReorder);
  void showForItem(const QString &imdbId, const QPoint &globalPos);

private:
  QMenu *buildMenu(const QString &imdbId, const QString &localPath, bool isItemDeleted,
                   const QStringList &targetIds, bool allowReorder, bool useViewSelection);
  /// The rows a collection acts on: the clicked row, or the whole multi-row
  /// selection when it contains the clicked row.
  QStringList collectionTargets(QListView *view, const QModelIndex &index, bool allowReorder) const;

  WatchlistModel *m_model;
  QWidget *m_host;
  Actions m_actions;
};
