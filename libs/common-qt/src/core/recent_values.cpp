#include "common-qt/recent_values.h"

#include <common-qt/json_store.h>
#include <dotfiles/safe_cxx_compat.hpp>

#include <QJsonArray>

#include <algorithm>
#include <utility>

namespace CommonUi {

namespace {

// Safe C++ cannot verify that an arbitrary std::function does not retain its
// borrowed argument. Keep this trust boundary in the smallest helper.
SAFE_CXX_VOUCHED QString normalizeValue(const QString &raw,
                                       const RecentValues::Options &options) {
  const QString trimmed = raw.trimmed();
  if (trimmed.isEmpty() || !options.normalizer) {
    return trimmed;
  }
  return options.normalizer(trimmed).trimmed();
}

QStringList decode(const QJsonArray &array) {
  QStringList values;
  for (qsizetype index = 0; index < array.size(); ++index) {
    const QJsonValue entry = array.at(index);
    const QString value = entry.toString();
    if (!value.trimmed().isEmpty()) {
      values.append(value);
    }
  }
  return values;
}

QStringList normalizeValues(const QStringList &values, const RecentValues::Options &options) {
  QStringList normalized;
  for (qsizetype index = 0; index < values.size(); ++index) {
    const QString raw = values.at(index);
    const QString value = normalizeValue(raw, options);
    if (value.isEmpty()) {
      continue;
    }
    bool duplicate = false;
    for (qsizetype existingIndex = 0; existingIndex < normalized.size(); ++existingIndex) {
      if (normalized.at(existingIndex).compare(value, options.duplicateMatch) == 0) {
        duplicate = true;
        break;
      }
    }
    if (!duplicate) {
      normalized.append(value);
      if (normalized.size() >= options.maxEntries) {
        break;
      }
    }
  }
  return normalized;
}

} // namespace

RecentValues::RecentValues(QString storageFilePath)
    : RecentValues(std::move(storageFilePath), Options{}) {}

RecentValues::RecentValues(QString storageFilePath, Options options)
    : m_storageFilePath(std::move(storageFilePath)),
      m_options(options) {
  m_options.maxEntries = std::max(1, m_options.maxEntries);
}

QStringList RecentValues::normalize(const QStringList &values) const {
  return normalizeValues(values, m_options);
}

QStringList RecentValues::load() const {
  return normalize(decode(JsonStore::readArray(m_storageFilePath)));
}

bool RecentValues::remember(const QString &value) {
  const Options options = m_options;
  const QString clean = normalizeValue(value, options);
  if (clean.isEmpty()) {
    return false;
  }

  const QString storageFilePath = m_storageFilePath;
  return JsonStore::updateArray(storageFilePath, [clean, options](QJsonArray &array) {
    const QStringList values = normalizeValues(decode(array), options);
    QStringList retained;
    for (qsizetype index = 0; index < values.size(); ++index) {
      const QString existing = values.at(index);
      if (existing.compare(clean, options.duplicateMatch) != 0) {
        retained.append(existing);
      }
    }
    QStringList updated = std::move(retained);
    updated.prepend(clean);
    while (updated.size() > options.maxEntries) {
      updated.removeLast();
    }
    array = QJsonArray::fromStringList(updated);
  });
}

bool RecentValues::save(const QStringList &values) const {
  return JsonStore::writeArray(m_storageFilePath,
                               QJsonArray::fromStringList(normalize(values)));
}

} // namespace CommonUi
