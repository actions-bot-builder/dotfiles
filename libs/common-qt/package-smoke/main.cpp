// Confirms the installed package exposes its widget API and style plugin.
#include <common-qt/score_badge.h>

#include <QApplication>
#include <QDebug>
#include <QStyleFactory>

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  const QString pluginRoot = qEnvironmentVariable("QT_PLUGIN_PATH");
  if (pluginRoot.isEmpty()) {
    qCritical() << "QT_PLUGIN_PATH is empty";
    return 1;
  }
  QCoreApplication::setLibraryPaths({pluginRoot});

  QStyle *style = QStyleFactory::create(QStringLiteral("commonui"));
  if (!style) {
    qCritical() << "commonui style could not load from" << pluginRoot
                << "available styles:" << QStyleFactory::keys();
    return 1;
  }
  app.setStyle(style);

  CommonUi::ScoreBadge badge;
  badge.setScore(8.7, QStringLiteral("8.7"));
  if (badge.text() != QStringLiteral("8.7")) {
    qCritical() << "ScoreBadge text was" << badge.text();
    return 1;
  }
  return 0;
}
