#include "common-qt/model_utils.h"

#include <common-qt/widgets.h>
#include <common-qt/search_tokens.h>
#include <QItemSelectionModel>


#include "common-qt/clipboard.h"

namespace CommonUi::ModelUtils {

QStringList searchTokens(const QString &query) {
  return Text::searchTokens(query);
}

QModelIndexList sortedSelectedRows(const QAbstractItemView *view) {
  QModelIndexList rows;
  if (!view) {
    return rows;
  }

  if (const QItemSelectionModel *selection = view->selectionModel()) {
    rows = selection->selectedRows();
  }
  if (rows.isEmpty() && view->currentIndex().isValid()) {
    rows.append(view->currentIndex());
  }

  std::sort(rows.begin(), rows.end(),
            [](const QModelIndex &left, const QModelIndex &right) {
              return left.row() < right.row();
            });
  return rows;
}

QStringList selectedRowTexts(
    const QAbstractItemView *view, int role,
    const std::function<QString(const QModelIndex &)> &extractor) {
  QStringList texts;
  const QModelIndexList rows = sortedSelectedRows(view);
  texts.reserve(rows.size());
  for (const QModelIndex &index : rows) {
    const QString text =
        extractor ? extractor(index) : index.data(role).toString();
    if (!text.isEmpty()) {
      texts.append(text);
    }
  }
  return texts;
}

bool copySelectedRowsText(
    const QAbstractItemView *view, int role,
    const std::function<QString(const QModelIndex &)> &extractor) {
  const QStringList texts = selectedRowTexts(view, role, extractor);
  if (texts.isEmpty()) {
    return false;
  }
  return Clipboard::copyText(texts.join(QLatin1Char('\n')));
}

}