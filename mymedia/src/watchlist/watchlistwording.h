#pragma once

#include "core/models.h"

#include <QList>
#include <QString>

/// Reading media reuse the shared rule templates with literal wording mappings.
/// Mappings run in file order before placeholder expansion; list longer phrases first.
namespace WatchlistWording {

struct Mapping {
  QString from;
  QString to;

  bool operator==(const Mapping &other) const {
    return from == other.from && to == other.to;
  }
};

QString defaultWordingFilePath();

QList<Mapping> defaultReadingMappings();

QList<Mapping> readingMappings();

/// Loads mappings; unreadable or malformed files leave the defaults in place.
bool load(const QString &filePath = QString());

bool save(const QString &filePath = QString());

bool resetToDefaults();

bool isReadingMedia(const MediaItem &item);

QString apply(const MediaItem &item, const QString &text);

QString applyToReading(const QString &text);

}
