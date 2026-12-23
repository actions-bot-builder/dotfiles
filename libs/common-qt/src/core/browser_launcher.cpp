#include "common-qt/browser_launcher.h"

#include <QDesktopServices>
#include <common-qt/prelude.h>

namespace CommonUi {

bool externalLaunchSuppressed() {
  return QStandardPaths::isTestModeEnabled() || qEnvironmentVariableIsSet("CI") ||
         qgetenv("QT_QPA_PLATFORM") == "offscreen";
}

void openUrlInBrowser(const QString &url, const QString &preferredBrowser) {
  openUrlsInBrowser({url}, preferredBrowser);
}

void openUrlsInBrowser(const QStringList &urls, const QString &preferredBrowser) {
  if (externalLaunchSuppressed()) {
    return;
  }

  for (const QString &url : urls) {
    const QUrl parsed(url);
    if (!parsed.isValid() || parsed.isEmpty() ||
        parsed.scheme().compare(QStringLiteral("javascript"), Qt::CaseInsensitive) == 0) {
      continue;
    }
    if (preferredBrowser.isEmpty() ||
        !QProcess::startDetached(preferredBrowser, {parsed.toString()})) {
      QDesktopServices::openUrl(parsed);
    }
  }
}

}