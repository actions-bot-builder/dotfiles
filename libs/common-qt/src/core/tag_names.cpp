#include <common-qt/tag_names.h>

#include <common-qt/prelude.h>

#include <cstddef>
#include <vector>

namespace CommonUi {

QStringList normalizeTags(const QStringList &tags) {
  QStringList normalized;
  for (qsizetype index = 0; index < tags.size(); ++index) {
    const QString tag = tags.at(index);
    const QString clean = tag.trimmed().toUpper();
    if (!clean.isEmpty() && !normalized.contains(clean)) {
      normalized.append(clean);
    }
  }
  return normalized;
}

QStringList sortTagList(const QStringList &tags) {
  std::vector<qsizetype> sorted;
  sorted.reserve(static_cast<std::size_t>(tags.size()));
  for (qsizetype index = 0; index < tags.size(); ++index) {
    sorted.push_back(index);
  }
  std::stable_sort(sorted.begin(), sorted.end(), [&tags](qsizetype lhs, qsizetype rhs) {
    return QString::compare(tags.at(lhs), tags.at(rhs), Qt::CaseInsensitive) < 0;
  });

  QStringList result;
  for (const qsizetype index : sorted) {
    result.append(tags.at(index));
  }
  return result;
}

}
