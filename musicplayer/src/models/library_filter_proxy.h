#pragma once

#include <common-qt/model_utils.h>
#include <common-qt/theme.h>
#include <QColor>
#include <QHash>
#include <QList>
#include <QPair>
#include <QSortFilterProxyModel>
#include <QStringList>

// Filter proxy for music library searches.

class LibraryFilterProxy : public QSortFilterProxyModel {
  Q_OBJECT

public:
  enum ViewMode { LibraryView, PlaylistView, TransientView };

  explicit LibraryFilterProxy(QObject *parent = nullptr);

  /// Field prefixes the search bar paints and documents. Plain words still
  /// search every field, so the prefixes only narrow an individual token.
  static QStringList grammarPrefixes();
  /// Builds a field-scoped query for an artist name, including names with spaces.
  static QString authorSearchQuery(const QString &authorName);

  void setSearchText(const QString &query);
  /// Adds equivalent artist names to author searches. Keys are case-folded
  /// tagged names; values are the names they alias.
  void setArtistAliases(const QHash<QString, QString> &aliases);
  void setHiddenFolders(const QStringList &folders);
  void setViewMode(ViewMode mode);
  ViewMode viewMode() const { return m_viewMode; }
  void setHideMissingTracks(bool hide);
  bool hideMissingTracks() const { return m_hideMissingTracks; }
  void clearSort();
  Qt::DropActions supportedDropActions() const override;

  void setPendingTrashRows(const QList<int> &rows);
  void clearPendingTrashRows();

  QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

protected:
  bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;
  bool lessThan(const QModelIndex &sourceLeft, const QModelIndex &sourceRight) const override;

private:
  struct SearchTerm {
    int column; // -1 searches all displayed text fields.
    QString text;
  };

  ViewMode m_viewMode = LibraryView;
  QList<SearchTerm> m_terms;
  QList<QPair<QString, QStringList>> m_artistAliasGroups;
  QStringList m_hiddenFolders;
  QList<int> m_pendingTrashSourceRows;
  bool m_hideMissingTracks = false;
};
