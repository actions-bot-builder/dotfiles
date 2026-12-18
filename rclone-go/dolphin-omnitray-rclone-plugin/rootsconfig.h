// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef ROOTSCONFIG_H
#define ROOTSCONFIG_H

#include <QJsonArray>
#include <QString>
#include <QVector>

#include "overlaymatcher.h"

/**
 * @brief The sync roots and link metadata published by the host app.
 *
 * Both Dolphin plugins read the same dolphin_roots.json, so one loader owns its
 * shape: the overlay plugin adds snapshot and pending state per root, while the
 * link plugins use the remote/link fields directly.
 */
struct RootsConfig {
  QString configPath;
  QString pendingStatePath;
  QString linksDir;
  QVector<SyncRoot> roots;
  // The raw array, for PlacesIcons which wants places_badge without a model.
  QJsonArray rawRoots;
  bool parsed = false;

  bool hasRoots() const { return parsed && !roots.isEmpty(); }
  bool hasLinks() const { return hasRoots() && !linksDir.isEmpty(); }
  bool isUsable() const { return hasLinks(); }
};

namespace SyncRoots {
RootsConfig load(const QString &path);
}

#endif // ROOTSCONFIG_H
