#pragma once

#include <QString>
#include <QStringList>

namespace CommonUi {

/// True when external programs must not start: unit-test mode, CI, or an
/// offscreen Qt platform session.
bool externalLaunchSuppressed();

/// Launches the preferred browser (or the first available Chrome/Chromium/
/// Brave/Firefox) detached from the desktop startup notification, falling back
/// to xdg-open/QDesktopServices. No-op in unit-test, CI, and offscreen runs.
void openUrlInBrowser(const QString &url,
                      const QString &preferredBrowser = QString());
void openUrlsInBrowser(const QStringList &urls,
                       const QString &preferredBrowser = QString());

}