#pragma once

#include <QString>
#include <QStringList>

/// Shared tag normalization and stable case-insensitive sorting for media labels.
namespace CommonUi {

/// Trimmed, upper-cased, without empty or duplicate entries (order kept).
QStringList normalizeTags(const QStringList &tags);
/// Stable case-insensitive alphabetical order for tag lists.
QStringList sortTagList(const QStringList &tags);

}
