#pragma once

#include <QModelIndex>
#include <QString>
#include <QStringList>
#include <functional>

class QAbstractItemView;

namespace CommonUi::ModelUtils {

/// Case-folded search terms, shared by list models and search bars. A
/// double-quoted phrase stays one term with the quotes removed, and a
/// backslash escapes the next character inside quotes.
QStringList searchTokens(const QString &query);

/// Selected rows in visual order. Falls back to the current row when nothing
/// is selected, and returns nothing when the view has no selection model.
QModelIndexList sortedSelectedRows(const QAbstractItemView *view);

/// One string per selected row, skipping empty ones. `extractor` overrides
/// `role` when the text does not live in the model's item data.
QStringList selectedRowTexts(
    const QAbstractItemView *view, int role = Qt::DisplayRole,
    const std::function<QString(const QModelIndex &)> &extractor = {});

/// Copies `selectedRowTexts` to the clipboard, one row per line. Returns false
/// when there was nothing to copy.
bool copySelectedRowsText(
    const QAbstractItemView *view, int role = Qt::DisplayRole,
    const std::function<QString(const QModelIndex &)> &extractor = {});

}