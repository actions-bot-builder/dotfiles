#include "NativeRecentValues.h"

#include <common-qt/recent_values.h>

#include <algorithm>

NativeRecentValues::NativeRecentValues(QObject *parent) : QObject(parent) {}

QString NativeRecentValues::storageFilePath() const {
    return m_storageFilePath;
}

void NativeRecentValues::setStorageFilePath(const QString &path) {
    if (m_storageFilePath == path) {
        return;
    }
    m_storageFilePath = path;
    emit storageFilePathChanged();
    emit valuesChanged();
}

int NativeRecentValues::maxEntries() const {
    return m_maxEntries;
}

void NativeRecentValues::setMaxEntries(int maxEntries) {
    const int bounded = std::max(1, maxEntries);
    if (m_maxEntries == bounded) {
        return;
    }
    m_maxEntries = bounded;
    emit maxEntriesChanged();
    emit valuesChanged();
}

bool NativeRecentValues::caseSensitive() const {
    return m_caseSensitive;
}

void NativeRecentValues::setCaseSensitive(bool caseSensitive) {
    if (m_caseSensitive == caseSensitive) {
        return;
    }
    m_caseSensitive = caseSensitive;
    emit caseSensitiveChanged();
    emit valuesChanged();
}

QStringList NativeRecentValues::values() const {
    return load();
}

QStringList NativeRecentValues::load() const {
    return makeHistory().load();
}

bool NativeRecentValues::remember(const QString &value) {
    const bool saved = makeHistory().remember(value);
    if (saved) {
        emit valuesChanged();
    }
    return saved;
}

bool NativeRecentValues::save(const QStringList &values) {
    const bool saved = makeHistory().save(values);
    if (saved) {
        emit valuesChanged();
    }
    return saved;
}

CommonUi::RecentValues NativeRecentValues::makeHistory() const {
    CommonUi::RecentValues::Options options;
    options.maxEntries = m_maxEntries;
    options.duplicateMatch = m_caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    return CommonUi::RecentValues(m_storageFilePath, options);
}
