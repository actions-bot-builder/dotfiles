#include "watchlist/related/relateditemsmodel.h"

#include <algorithm>

namespace {

QString premiereSeasonLabel(const MediaItem &item, bool aired) {
  std::optional<quint32> season = aired ? item.premiereStartedSeason : item.nextReleaseUnit;
  if (aired && (!season.has_value() || season.value() == 0)) {
    season = item.nextReleaseUnit;
  }
  if (season.has_value() && season.value() > 0) {
    return QStringLiteral("%1").arg(season.value(), 2, 10, QLatin1Char('0'));
  }
  return QStringLiteral("??");
}

bool sameRelatedItem(const RelatedItem &left, const RelatedItem &right) {
  return left.sourceId == right.sourceId && left.sourceTitle == right.sourceTitle &&
         left.id == right.id && left.title == right.title && left.relation == right.relation &&
         left.type == right.type && left.posterUrl == right.posterUrl &&
         left.releaseDate == right.releaseDate && left.sourcePosterUrl == right.sourcePosterUrl;
}

bool samePremiereEntry(const PremiereEntry &left, const PremiereEntry &right) {
  return left.id == right.id && left.title == right.title && left.type == right.type &&
         left.date == right.date && left.aired == right.aired && left.season == right.season;
}

template <typename T, typename Equal>
bool sameEntries(const QList<T> &left, const QList<T> &right, Equal equal) {
  return left.size() == right.size() &&
         std::equal(left.cbegin(), left.cend(), right.cbegin(), equal);
}

} // namespace

QList<PremiereEntry> relatedPremiereEntries(const QList<MediaItem> &shows, const QDate &today) {
  QList<PremiereEntry> entries;
  if (!today.isValid()) {
    return entries;
  }
  const QDate earliestAired = today.addMonths(-1);
  for (const MediaItem &item : shows) {
    if (item.id.trimmed().isEmpty() || item.isDeleted || item.isIgnored) {
      continue;
    }
    const QDate started = CommonUi::Dates::day(item.premiereStartedDate);
    const QDate next = CommonUi::Dates::day(item.nextReleaseDate);

    QDate airedDate;
    if (started.isValid() && started <= today && started >= earliestAired) {
      airedDate = started;
    } else if (next.isValid() && next <= today && next >= earliestAired) {
      airedDate = next;
    }
    if (airedDate.isValid()) {
      entries.append(PremiereEntry{item.id, item.title, item.type, airedDate, true,
                                  premiereSeasonLabel(item, true)});
    }
    if (next.isValid() && next > today) {
      QDate premiereDate = next;
      if (premiereDate.month() == 1 && premiereDate.day() == 1) {
        premiereDate = QDate(premiereDate.year(), 12, 31);
      }
      entries.append(PremiereEntry{item.id, item.title, item.type, premiereDate, false,
                                  premiereSeasonLabel(item, false)});
    }
  }
  std::sort(entries.begin(), entries.end(),
            [](const PremiereEntry &left, const PremiereEntry &right) {
              if (left.date != right.date) {
                return left.date < right.date;
              }
              const int byTitle =
                  QString::compare(left.title, right.title, Qt::CaseInsensitive);
              if (byTitle != 0) {
                return byTitle < 0;
              }
              const int byId = QString::compare(left.id, right.id, Qt::CaseInsensitive);
              if (byId != 0) {
                return byId < 0;
              }
              return left.aired > right.aired;
            });
  return entries;
}

RelatedItemsModel::RelatedItemsModel(QObject *parent) : QAbstractListModel(parent) {}

int RelatedItemsModel::rowCount(const QModelIndex &parent) const {
  if (parent.isValid()) {
    return 0;
  }
  return m_mode == Premieres ? static_cast<int>(m_premieres.size())
                             : static_cast<int>(m_items.size());
}

QVariant RelatedItemsModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() < 0) {
    return {};
  }
  if (m_mode == Premieres) {
    if (index.row() >= static_cast<int>(m_premieres.size())) {
      return {};
    }
    const PremiereEntry &entry = m_premieres.at(index.row());
    switch (role) {
    case SourceIdRole:
      return entry.id;
    case TitleRole:
    case SourceTitleRole:
      return entry.title;
    case RelatedIdRole:
      return QString();
    case TypeRole:
      return entry.type;
    case ReleaseDateRole:
    case PremiereDateRole:
      return entry.date.toString(Qt::ISODate);
    case PosterUrlRole:
    case SourcePosterUrlRole:
      return QString();
    case IsPremiereRole:
      return true;
    case PremiereAiredRole:
      return entry.aired;
    case PremiereLabelRole: {
      const QString season = QStringLiteral("S%1").arg(entry.season);
      if (!entry.date.isValid()) {
        return entry.aired ? QStringLiteral("Aired %1").arg(season) : season;
      }
      if (!entry.aired && entry.date.month() == 12 && entry.date.day() == 31) {
        return QStringLiteral("%1 · In %2").arg(season).arg(entry.date.year());
      }
      const int days = QDate::currentDate().daysTo(entry.date);
      QString when;
      if (days == 0) {
        when = QStringLiteral("today");
      } else if (days == 1) {
        when = QStringLiteral("tomorrow");
      } else if (days > 1) {
        when = QStringLiteral("in %1d").arg(days);
      } else {
        when = QStringLiteral("%1d ago").arg(-days);
      }
      return entry.aired ? QStringLiteral("Aired %1 · %2").arg(season, when)
                         : QStringLiteral("%1 · %2").arg(season, when);
    }
    case Qt::ToolTipRole: {
      QString label;
      if (!entry.aired && entry.date.isValid() && entry.date.month() == 12 && entry.date.day() == 31) {
        label = QStringLiteral("Premiere S%1 In %2").arg(entry.season).arg(entry.date.year());
      } else {
        label = QStringLiteral("%1 S%2")
                    .arg(entry.aired ? QStringLiteral("Aired") : QStringLiteral("Premiere"),
                         entry.season);
        if (entry.date.isValid()) {
          label += QStringLiteral(" ") + entry.date.toString(QStringLiteral("dd/MM/yyyy"));
        }
      }
      return entry.title.isEmpty() ? label : QStringLiteral("%1 · %2").arg(entry.title, label);
    }
    default:
      return {};
    }
  }

  if (index.row() >= static_cast<int>(m_items.size())) {
    return {};
  }
  const RelatedItem &item = m_items.at(index.row());
  switch (role) {
  case SourceIdRole:
    return item.sourceId;
  case SourceTitleRole:
    return item.sourceTitle;
  case RelatedIdRole:
    return item.id;
  case TitleRole:
    return item.title;
  case TypeRole:
    return item.type;
  case ReleaseDateRole:
    return item.releaseDate;
  case PosterUrlRole:
    return item.posterUrl;
  case SourcePosterUrlRole:
    return item.sourcePosterUrl;
  case IsPremiereRole:
  case PremiereAiredRole:
    return false;
  case PremiereLabelRole:
    return QString();
  case PremiereDateRole:
    return item.releaseDate;
  case Qt::ToolTipRole:
    return item.type.trimmed().isEmpty() ? item.title
                                         : QStringLiteral("%1 · %2").arg(item.title, item.type);
  default:
    return {};
  }
}

void RelatedItemsModel::setItems(const QList<RelatedItem> &items) {
  if (sameEntries(m_items, items, sameRelatedItem)) {
    return;
  }
  beginResetModel();
  m_items = items;
  endResetModel();
  emit countsChanged();
}

void RelatedItemsModel::setPremieres(const QList<PremiereEntry> &entries) {
  if (sameEntries(m_premieres, entries, samePremiereEntry)) {
    return;
  }
  beginResetModel();
  m_premieres = entries;
  endResetModel();
  emit countsChanged();
}

void RelatedItemsModel::setMode(Mode mode) {
  if (m_mode == mode) {
    return;
  }
  beginResetModel();
  m_mode = mode;
  endResetModel();
}

void RelatedItemsModel::removeRelatedId(const QString &relatedId) {
  if (relatedId.isEmpty()) {
    return;
  }
  bool removed = false;
  const bool relatedVisible = m_mode == Related;
  for (int row = m_items.size() - 1; row >= 0; --row) {
    if (m_items.at(row).id != relatedId) {
      continue;
    }
    if (relatedVisible) {
      beginRemoveRows(QModelIndex(), row, row);
    }
    m_items.removeAt(row);
    if (relatedVisible) {
      endRemoveRows();
    }
    removed = true;
  }
  if (removed) {
    emit countsChanged();
  }
}

const RelatedItem *RelatedItemsModel::itemAt(int row) const {
  if (m_mode != Related || row < 0 || row >= m_items.size()) {
    return nullptr;
  }
  return &m_items.at(row);
}

const PremiereEntry *RelatedItemsModel::premiereAt(int row) const {
  if (m_mode != Premieres || row < 0 || row >= m_premieres.size()) {
    return nullptr;
  }
  return &m_premieres.at(row);
}
