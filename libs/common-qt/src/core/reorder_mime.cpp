#include "common-qt/reorder_mime.h"

#include <QModelIndex>
#include <QMimeData>

#include <utility>

namespace CommonUi {

ReorderMime::ReorderMime(QString mimeType) : m_mimeType(std::move(mimeType)) {}

QMimeData *ReorderMime::create(const QStringList &keys) const {
  if (keys.isEmpty()) {
    return nullptr;
  }
  auto *data = new QMimeData();
  data->setData(m_mimeType, keys.join(QLatin1Char('\n')).toUtf8());
  return data;
}

bool ReorderMime::matches(const QMimeData *data) const {
  return data && data->hasFormat(m_mimeType);
}

QStringList ReorderMime::keys(const QMimeData *data) const {
  if (!matches(data)) {
    return {};
  }
  return QString::fromUtf8(data->data(m_mimeType)).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

int ReorderMime::targetRow(int dropRow, const QModelIndex &parent, int rowCount) {
  if (dropRow >= 0) {
    return dropRow;
  }
  if (parent.isValid()) {
    return parent.row();
  }
  return rowCount;
}

}