#pragma once

#include "core/models.h"

#include <QAbstractListModel>
#include <QDate>
#include <QList>
#include <QString>

/// One dated premiere row shown by the panel's Premieres tab: a release still
/// ahead ("Premiere") or one that already aired during the last month ("Aired").
struct PremiereEntry {
  QString id;
  QString title;
  QString type;
  QDate date;
  bool aired = false;
  /// Two-digit season number, or "??" when the item carries none.
  QString season;
};

/// Builds the premiere rows for `shows` as of `today`, sorted by date ascending
/// so the recently aired entries come first and upcoming premieres follow in
/// the order they arrive. Deleted and ignored titles are skipped.
QList<PremiereEntry> relatedPremiereEntries(const QList<MediaItem> &shows, const QDate &today);

class RelatedItemsModel : public QAbstractListModel {
  Q_OBJECT
public:
  enum Mode {
    Related,
    Premieres,
  };
  enum Roles {
    SourceIdRole = Qt::UserRole + 1,
    SourceTitleRole,
    RelatedIdRole,
    TitleRole,
    TypeRole,
    ReleaseDateRole,
    PosterUrlRole,
    SourcePosterUrlRole,
    IsPremiereRole,
    PremiereDateRole,
    PremiereAiredRole,
    PremiereLabelRole,
  };

  explicit RelatedItemsModel(QObject *parent = nullptr);

  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

  void setItems(const QList<RelatedItem> &items);
  void setPremieres(const QList<PremiereEntry> &entries);
  void setMode(Mode mode);
  Mode mode() const { return m_mode; }
  int relatedCount() const { return static_cast<int>(m_items.size()); }
  int premiereCount() const { return static_cast<int>(m_premieres.size()); }

  /// Drops every row for `relatedId`: a hidden title is hidden under all of
  /// the sources that relate to it, not only the row that was right-clicked.
  void removeRelatedId(const QString &relatedId);
  const RelatedItem *itemAt(int row) const;
  const PremiereEntry *premiereAt(int row) const;

signals:
  void countsChanged();

private:
  Mode m_mode = Premieres;
  QList<RelatedItem> m_items;
  QList<PremiereEntry> m_premieres;
};
