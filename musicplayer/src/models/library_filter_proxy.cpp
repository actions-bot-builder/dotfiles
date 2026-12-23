#include "library_filter_proxy.h"
#include <common-qt/prelude.h>

#include "../ui/config.h"
#include "track_model.h"

#include <QSet>
#include <common-qt/theme.h>


LibraryFilterProxy::LibraryFilterProxy(QObject *parent)
    : QSortFilterProxyModel(parent) {
  setDynamicSortFilter(true);
  setSortCaseSensitivity(Qt::CaseInsensitive);
}

namespace {
struct FieldPrefix {
  QLatin1StringView prefix;
  int column;
};
constexpr FieldPrefix fields[] = {
    {QLatin1StringView("title:"), TrackModel::ColTitle},
    {QLatin1StringView("author:"), TrackModel::ColArtist},
    {QLatin1StringView("artist:"), TrackModel::ColArtist},
    {QLatin1StringView("album:"), TrackModel::ColAlbum},
    {QLatin1StringView("date:"), TrackModel::ColDate},
    {QLatin1StringView("path:"), TrackModel::ColPath}};
}

QStringList LibraryFilterProxy::grammarPrefixes() {
  QStringList prefixes;
  for (const auto &field : fields)
    prefixes.append(field.prefix);
  return prefixes;
}

QString LibraryFilterProxy::authorSearchQuery(const QString &authorName) {
  QString escaped = authorName.trimmed();
  escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
  escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
  return QStringLiteral("author:\"%1\"").arg(escaped);
}

void LibraryFilterProxy::setSearchText(const QString &query) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
#endif
  m_terms.clear();
  const auto tokens = CommonUi::ModelUtils::searchTokens(query);
  for (const auto &token : tokens) {
    SearchTerm term{-1, token};
    for (const auto &field : fields) {
      if (token.startsWith(field.prefix)) {
        term.column = field.column;
        term.text = token.mid(field.prefix.size());
        break;
      }
    }
    // A bare prefix imposes no constraint while the user is typing.
    if (!term.text.isEmpty())
      m_terms.append(std::move(term));
  }
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  invalidate();
#endif
}

void LibraryFilterProxy::setArtistAliases(const QHash<QString, QString> &aliases) {
  QHash<QString, QSet<QString>> graph;
  for (auto it = aliases.cbegin(); it != aliases.cend(); ++it) {
    const QString alias = it.key().trimmed().toCaseFolded();
    const QString canonical = it.value().trimmed().toCaseFolded();
    if (alias.isEmpty() || canonical.isEmpty() || alias == canonical) {
      continue;
    }
    graph[alias].insert(canonical);
    graph[canonical].insert(alias);
  }

  QList<QPair<QString, QStringList>> groups;
  groups.reserve(graph.size());
  QSet<QString> visited;
  for (auto it = graph.cbegin(); it != graph.cend(); ++it) {
    if (visited.contains(it.key())) {
      continue;
    }

    QStringList pending{it.key()};
    QSet<QString> component;
    while (!pending.isEmpty()) {
      const QString name = pending.takeLast();
      if (visited.contains(name)) {
        continue;
      }
      visited.insert(name);
      component.insert(name);
      const auto neighbors = graph.constFind(name);
      if (neighbors != graph.cend()) {
        for (const QString &neighbor : neighbors.value()) {
          if (!visited.contains(neighbor)) {
            pending.append(neighbor);
          }
        }
      }
    }

    QStringList names = component.values();
    names.sort(Qt::CaseInsensitive);
    for (auto name = names.cbegin(); name != names.cend(); ++name) {
      groups.append(qMakePair(*name, names));
    }
  }
  std::sort(groups.begin(), groups.end(), [](const auto &left, const auto &right) {
    return QStringView(left.first).compare(QStringView(right.first), Qt::CaseSensitive) < 0;
  });

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
  m_artistAliasGroups = std::move(groups);
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  m_artistAliasGroups = std::move(groups);
  invalidate();
#endif
}

void LibraryFilterProxy::setHiddenFolders(const QStringList &folders) {
  m_hiddenFolders = folders;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  invalidate();
#endif
}

void LibraryFilterProxy::setViewMode(ViewMode mode) {
  if (m_viewMode != mode) {
    m_viewMode = mode;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    invalidate();
#endif
  }
}

void LibraryFilterProxy::setHideMissingTracks(bool hide) {
  if (m_hideMissingTracks != hide) {
    m_hideMissingTracks = hide;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
    invalidate();
#endif
  }
}

void LibraryFilterProxy::clearSort() {
  sort(-1, Qt::AscendingOrder);
}

void LibraryFilterProxy::setPendingTrashRows(const QList<int> &rows) {
  m_pendingTrashSourceRows = rows;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  invalidate();
#endif
}

void LibraryFilterProxy::clearPendingTrashRows() {
  m_pendingTrashSourceRows.clear();
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  invalidate();
#endif
}

Qt::DropActions LibraryFilterProxy::supportedDropActions() const {
  return Qt::CopyAction | Qt::MoveAction;
}

QVariant LibraryFilterProxy::data(const QModelIndex &index, int role) const {
  if (!index.isValid()) {
    return {};
  }

  if (role == Qt::ForegroundRole) {
    const QModelIndex src = mapToSource(index);
    if (sourceModel()->data(src, TrackModel::IsTrashedRole).toBool()) {
      return CommonUi::themeColor(CommonUi::ColorRole::DimText);
    }
    if (sourceModel()->data(src, TrackModel::IsPendingTrashRole).toBool()) {
      return CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
    }
    if (m_viewMode == PlaylistView) {
      const bool isHiddenFolder = sourceModel()
                                      ->data(src, TrackModel::IsFolderHiddenRole)
                                      .toBool();
      if (isHiddenFolder) {
        // Resolved per call so a theme change restyles existing rows.
        return CommonUi::themeColor(CommonUi::ColorRole::Accent);
      }
    }
  }

  return QSortFilterProxyModel::data(index, role);
}

bool LibraryFilterProxy::filterAcceptsRow(int sourceRow,
                                          const QModelIndex &sourceParent) const {
  Q_UNUSED(sourceParent);

  if (!m_pendingTrashSourceRows.isEmpty()) {
    // The first pending row shows the "move to trash?" prompt instead of the
    // track, so a search would filter it out and Delete would look inert.
    if (sourceRow == m_pendingTrashSourceRows.first()) {
      return true;
    }
    if (m_pendingTrashSourceRows.contains(sourceRow)) {
      return false;
    }
  }

  if (m_hideMissingTracks) {
    const QModelIndex pathIdx = sourceModel()->index(sourceRow, TrackModel::ColPath);
    const QString filePath =
        sourceModel()->data(pathIdx, TrackModel::FilePathRole).toString();
    const QString canonicalPath =
        sourceModel()->data(pathIdx, TrackModel::CanonicalPathRole).toString();
    if (!QFileInfo::exists(filePath) && !QFileInfo::exists(canonicalPath)) {
      return false;
    }
  }

  if (m_viewMode == LibraryView && !m_hiddenFolders.isEmpty()) {
    const QModelIndex pathIdx =
        sourceModel()->index(sourceRow, TrackModel::ColPath);
    const QString canPath =
        sourceModel()->data(pathIdx, TrackModel::CanonicalPathRole).toString();

    for (const QString &hf : m_hiddenFolders) {
      if (canPath.startsWith(hf)) {
        return false;
      }
    }
  }

  if (m_terms.isEmpty()) {
    return true;
  }

  // Fetch each display value only if a term needs it. In particular, formatting
  // a local date for every song is expensive during a title or artist search.
  std::array<std::optional<QString>, TrackModel::ColumnCount> folded;
  const auto matches = [&](int column, const QString &text) {
    auto &value = folded[column];
    if (!value)
      value = sourceModel()->index(sourceRow, column).data().toString().toCaseFolded();
    return value->contains(text);
  };
  const auto matchesArtist = [&](const QString &text) {
    if (matches(TrackModel::ColArtist, text)) {
      return true;
    }
    if (m_artistAliasGroups.isEmpty()) {
      return false;
    }
    const QString &artistField = *folded[TrackModel::ColArtist];
    const QStringView artistFieldView(artistField);
    for (qsizetype start = 0; start < artistFieldView.size();) {
      const qsizetype semicolon = artistFieldView.indexOf(QChar(u';'), start);
      const qsizetype comma = artistFieldView.indexOf(QChar(0xFF0C), start);
      const qsizetype separator =
          semicolon < 0 || (comma >= 0 && comma < semicolon) ? comma : semicolon;
      const qsizetype end = separator < 0 ? artistFieldView.size() : separator;
      const QStringView artist = artistFieldView.mid(start, end - start).trimmed();
      const auto aliases = std::lower_bound(
          m_artistAliasGroups.cbegin(), m_artistAliasGroups.cend(), artist,
          [](const auto &group, QStringView key) {
            return QStringView(group.first).compare(key, Qt::CaseSensitive) < 0;
          });
      if (!artist.isEmpty() && aliases != m_artistAliasGroups.cend() &&
          QStringView(aliases->first).compare(artist, Qt::CaseSensitive) == 0) {
        for (const QString &alias : aliases->second) {
          if (alias.contains(text)) {
            return true;
          }
        }
      }
      if (separator < 0) {
        break;
      }
      start = separator + 1;
    }
    return false;
  };
  constexpr int columns[] = {TrackModel::ColTitle, TrackModel::ColArtist, TrackModel::ColAlbum,
                             TrackModel::ColPath, TrackModel::ColDate};
  for (const auto &term : m_terms) {
    if (term.column >= 0) {
      const bool matched = term.column == TrackModel::ColArtist
                               ? matchesArtist(term.text)
                               : matches(term.column, term.text);
      if (!matched)
        return false;
    } else if (std::none_of(std::begin(columns), std::end(columns),
                            [&](int column) {
                              return column == TrackModel::ColArtist
                                         ? matchesArtist(term.text)
                                         : matches(column, term.text);
                            })) {
      return false;
    }
  }
  return true;
}

bool LibraryFilterProxy::lessThan(const QModelIndex &sourceLeft,
                                  const QModelIndex &sourceRight) const {
  if (sourceLeft.column() == TrackModel::ColPlaylistCheck) {
    const bool left = sourceModel()->data(sourceLeft, TrackModel::IsInPlaylistRole).toBool();
    const bool right = sourceModel()->data(sourceRight, TrackModel::IsInPlaylistRole).toBool();
    return left < right;
  }
  if (sourceLeft.column() == TrackModel::ColAlbumArt ||
      sourceLeft.column() == TrackModel::ColArtistCircles) {
    return sourceLeft.row() < sourceRight.row();
  }
  if (sourceLeft.column() == TrackModel::ColDuration) {
    const qint64 d1 = sourceModel()->data(sourceLeft, TrackModel::RawDurationMsRole).toLongLong();
    const qint64 d2 = sourceModel()->data(sourceRight, TrackModel::RawDurationMsRole).toLongLong();
    return d1 < d2;
  }
  if (sourceLeft.column() == TrackModel::ColDate) {
    const qint64 m1 = sourceModel()->data(sourceLeft, TrackModel::LastModifiedTimeRole).toLongLong();
    const qint64 m2 = sourceModel()->data(sourceRight, TrackModel::LastModifiedTimeRole).toLongLong();
    return m1 < m2;
  }
  if (sourceLeft.column() == TrackModel::ColTrackNumber) {
    const int t1 = sourceModel()->data(sourceLeft, Qt::DisplayRole).toInt();
    const int t2 = sourceModel()->data(sourceRight, Qt::DisplayRole).toInt();
    return t1 < t2;
  }
  if (sourceLeft.column() == TrackModel::ColYear) {
    const int y1 = sourceModel()->data(sourceLeft, Qt::DisplayRole).toInt();
    const int y2 = sourceModel()->data(sourceRight, Qt::DisplayRole).toInt();
    return y1 < y2;
  }
  return QSortFilterProxyModel::lessThan(sourceLeft, sourceRight);
}
