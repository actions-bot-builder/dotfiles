#include <QCoreApplication>
#include <QDebug>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QStringList>
#include <QUrl>

namespace {

bool registerSnapshotFont(const QString &fontPath) {
  const int fontId = QFontDatabase::addApplicationFont(fontPath);
  if (fontId < 0 ||
      !QFontDatabase::applicationFontFamilies(fontId).contains(
          QStringLiteral("Atkinson Hyperlegible Next"))) {
    qCritical().noquote() << "Could not register snapshot font:" << fontPath;
    return false;
  }
  return true;
}

} // namespace

int main(int argc, char **argv) {
  QGuiApplication application(argc, argv);
  const QStringList arguments = QCoreApplication::arguments();
  if (arguments.size() < 10) {
    qCritical().noquote() << "Usage: commonui_qml_snapshot_renderer render.qml fixture.qml width height "
                             "target.png item-id module-dir native-import-dir font-dir [extra-import-dir ...]";
    return 2;
  }

  const QString &fontDirectory = arguments.at(9);
  for (const QString &weight : {QStringLiteral("Regular"), QStringLiteral("Bold")}) {
    if (!registerSnapshotFont(fontDirectory + QStringLiteral("/AtkinsonHyperlegibleNext-") + weight +
                              QStringLiteral(".ttf"))) {
      return 2;
    }
  }

  bool widthOk = false;
  bool heightOk = false;
  const int width = arguments.at(3).toInt(&widthOk);
  const int height = arguments.at(4).toInt(&heightOk);
  if (!widthOk || !heightOk || width <= 0 || height <= 0) {
    qCritical() << "Snapshot dimensions must be positive integers";
    return 2;
  }

  QQmlApplicationEngine engine;
  engine.addImportPath(arguments.at(7));
  engine.addImportPath(arguments.at(8));
  for (qsizetype index = 10; index < arguments.size(); ++index) {
    engine.addImportPath(arguments.at(index));
  }
  QQmlContext *context = engine.rootContext();
  context->setContextProperty(QStringLiteral("snapshotFixturePath"), arguments.at(2));
  context->setContextProperty(QStringLiteral("snapshotFixtureWidth"), width);
  context->setContextProperty(QStringLiteral("snapshotFixtureHeight"), height);
  context->setContextProperty(QStringLiteral("snapshotTarget"), arguments.at(5));
  context->setContextProperty(QStringLiteral("snapshotItemId"), arguments.at(6));

  engine.load(QUrl::fromLocalFile(arguments.at(1)));
  if (engine.rootObjects().isEmpty()) {
    qCritical().noquote() << "Could not load QML renderer:" << arguments.at(1);
    return 2;
  }

  return application.exec();
}
