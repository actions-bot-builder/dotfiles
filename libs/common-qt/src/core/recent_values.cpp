#include "common-qt/recent_values.h"

#include <common-qt/json_store.h>
#include <dotfiles/safe_cxx_compat.hpp>

#include "recent_values_io.h"

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>
#include <optional>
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

bool hasOnlyStringEntries(const QJsonArray &array) {
  for (qsizetype index = 0; index < array.size(); ++index) {
    if (!array.at(index).isString()) {
      return false;
    }
  }
  return true;
}

QStringList loadVersioned(const QString &path, const RecentValues::Options &options) {
  const RecentValuesIo::StoredFile stored = RecentValuesIo::read(path);
  if (!stored.exists || !stored.valid) {
    return {};
  }
  if (stored.arrayRoot) {
    return normalizeValues(decode(stored.array), options);
  }
  const QJsonValue raw = stored.object.value(options.valuesKey);
  if (!raw.isArray()) {
    return {};
  }
  return normalizeValues(decode(raw.toArray()), options);
}

struct ValueUpdate {
  bool write = false;
  QStringList values;
};

template <typename Next>
bool updateVersioned(const QString &path, const RecentValues::Options &options, Next next) {
  return RecentValuesIo::update(
      path, [options, next = std::move(next)](const RecentValuesIo::StoredFile &stored) {
        RecentValuesIo::UpdateResult result;
        QJsonObject root;
        QStringList current;
        if (stored.arrayRoot) {
          if (!hasOnlyStringEntries(stored.array)) {
            return result;
          }
          current = normalizeValues(decode(stored.array), options);
        } else {
          root = stored.object;
          const int storedRevision = JsonStore::dataRevision(root);
          if (storedRevision > options.dataRevision) {
            return result;
          }
          const QJsonValue raw = root.value(options.valuesKey);
          if (!raw.isUndefined()) {
            if (!raw.isArray() || !hasOnlyStringEntries(raw.toArray())) {
              return result;
            }
            current = normalizeValues(decode(raw.toArray()), options);
          }
        }

        const ValueUpdate update = next(current);
        if (!update.write) {
          return result;
        }
        root.insert(options.valuesKey, QJsonArray::fromStringList(update.values));
        root.insert(QString::fromLatin1(JsonStore::kDataRevisionKey), options.dataRevision);
        result.write = true;
        result.object = root;
        return result;
      });
}

} // namespace

RecentValues::RecentValues(QString storageFilePath)
    : RecentValues(std::move(storageFilePath), Options{}) {}

RecentValues::RecentValues(QString storageFilePath, Options options)
    : m_storageFilePath(std::move(storageFilePath)),
      m_options(options) {
  m_options.maxEntries = std::max(1, m_options.maxEntries);
  if (m_options.dataRevision > 0 && m_options.valuesKey.isEmpty()) {
    m_options.valuesKey = QString::fromLatin1("values");
  }
}

QStringList RecentValues::normalize(const QStringList &values) const {
  return normalizeValues(values, m_options);
}

QStringList RecentValues::load() const {
  if (m_options.dataRevision > 0) {
    return loadVersioned(m_storageFilePath, m_options);
  }
  return normalize(decode(JsonStore::readArray(m_storageFilePath)));
}

bool RecentValues::remember(const QString &value) {
  const Options options = m_options;
  const QString clean = normalizeValue(value, options);
  if (clean.isEmpty()) {
    return false;
  }

  const QString storageFilePath = m_storageFilePath;
  if (options.dataRevision > 0) {
    return updateVersioned(
        storageFilePath, options,
        [clean, options](const QStringList &values) {
          ValueUpdate result;
          QStringList retained;
          for (qsizetype index = 0; index < values.size(); ++index) {
            const QString existing = values.at(index);
            if (existing.compare(clean, options.duplicateMatch) != 0) {
              retained.append(existing);
            }
          }
          result.values = std::move(retained);
          result.values.prepend(clean);
          while (result.values.size() > options.maxEntries) {
            result.values.removeLast();
          }
          result.write = true;
          return result;
        });
  }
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
  if (m_options.dataRevision > 0) {
    const QStringList normalized = normalize(values);
    return updateVersioned(m_storageFilePath, m_options, [normalized](const QStringList &) {
      ValueUpdate result;
      result.write = true;
      result.values = normalized;
      return result;
    });
  }
  return JsonStore::writeArray(m_storageFilePath,
                               QJsonArray::fromStringList(normalize(values)));
}

} // namespace CommonUi
