#pragma once

#include <QString>
#include <QStringList>

class QMimeData;
class QModelIndex;

namespace CommonUi {

/// The MIME payload of an internal reorder drag: one stable model key per line
/// under a private MIME type. Models use it instead of hand-rolling a
/// QDataStream, so the format and the drop-row rules stay identical.
class ReorderMime {
public:
  explicit ReorderMime(QString mimeType);

  QString mimeType() const { return m_mimeType; }

  QMimeData *create(const QStringList &keys) const;
  bool matches(const QMimeData *data) const;
  QStringList keys(const QMimeData *data) const;

  /// The row a drop lands on: the explicit drop row, the parent row, or the end
  /// of the list.
  static int targetRow(int dropRow, const QModelIndex &parent, int rowCount);

private:
  QString m_mimeType;
};

}
