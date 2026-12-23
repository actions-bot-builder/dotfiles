#include <common-qt/app_bootstrap.h>

#include <common-qt/shutdown_signal_watcher.h>
#include <common-qt/single_instance.h>
#include <common-qt/theme.h>
#include <common-qt/window_chrome.h>
#include <common-qt/app_ui_scale.h>

#include <common-qt/widgets.h>
#include <QJsonParseError>

#include <memory>

namespace CommonUi {

namespace {

void applyPayload(QWidget *window, const AppOptions &options, const QString &payload,
                  bool startup) {
  const auto &handler = startup ? options.onStartup : options.onActivate;
  if (handler) {
    handler(window, payload);
  }
}

int runApp(QApplication &app, const AppOptions &options,
           bool singleInstanceMode) {
  app.setApplicationName(options.appId);
  app.setDesktopFileName(options.desktopFileName.isEmpty() ? options.appId
                                                           : options.desktopFileName);
  // Must precede applyTheme() so stylesheet metrics use the stored scale.
  setUiScaleFactor(loadUiScalePercent(options.appId) / 100.0);
  applyTheme(&app);
  enableThemedApplicationWindowChrome(&app);
  if (options.applyBrandingFont) {
    applyBrandingFont(&app);
  }
  setApplicationIcon(&app, options.iconName);

  ShutdownSignalWatcher watcher;
  std::unique_ptr<QWidget> window;
  // A signal handled inside a nested loop during startup only ends that loop;
  // remember it so the app still exits before running a full session.
  bool terminationRequested = false;
  if (watcher.install()) {
    QObject::connect(
        &watcher, &ShutdownSignalWatcher::terminationSignalReceived, &app,
        [&app, &window, &options, &terminationRequested]() {
          terminationRequested = true;
          if (window && options.flushPendingSaves) {
            options.flushPendingSaves(window.get());
          }
          app.quit();
        },
        Qt::DirectConnection);
  }

  std::unique_ptr<SingleInstance> singleInstance;
  if (singleInstanceMode) {
    singleInstance = std::make_unique<SingleInstance>(
        options.socketId.isEmpty() ? options.appId : options.socketId);
    // Connected before the window exists so this runs before any quit handler
    // the window installs: a quick relaunch cannot reach a process that is
    // already shutting down.
    QObject::connect(&app, &QCoreApplication::aboutToQuit,
                     singleInstance.get(), &SingleInstance::stopListening);
    if (singleInstance->hasPrevious(options.handoverPayload)) {
      return 0;
    }
  }

  window.reset(options.makeWindow ? options.makeWindow() : nullptr);
  if (!window) {
    return 0;
  }
  enableThemedWindowChrome(window.get());

  if (singleInstance) {
    singleInstance->listen([&window, &options](const QString &payload) {
      // A launch that arrived while the app is closing must not revive it.
      if (QCoreApplication::closingDown()) {
        return;
      }
      if (window) {
        applyPayload(window.get(), options, payload, false);
      }
    });
  }
  if (options.startHidden) {
    // The window must survive being closed while the app keeps playing in the
    // background: a later launch activates this instance instead of starting
    // a second backend.
    app.setQuitOnLastWindowClosed(false);
  } else {
    window->show();
  }

  if (!options.startupPayload.isEmpty()) {
    applyPayload(window.get(), options, options.startupPayload, true);
  }

  if (terminationRequested) {
    return 0;
  }

  return app.exec();
}

} // namespace

int runSingleInstanceApp(QApplication &app, const AppOptions &options) {
  return runApp(app, options, true);
}

int runMultiWindowApp(QApplication &app, const AppOptions &options) {
  return runApp(app, options, false);
}

QString encodeFilePaths(const QStringList &paths) {
  QJsonArray array;
  for (const QString &path : paths) {
    array.append(path);
  }
  return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

QStringList decodeFilePaths(const QString &payload) {
  if (payload.isEmpty()) {
    return {};
  }

  QJsonParseError error;
  const QJsonDocument document = QJsonDocument::fromJson(payload.toUtf8(), &error);
  if (error.error != QJsonParseError::NoError || !document.isArray()) {
    return {};
  }

  QStringList paths;
  for (const QJsonValue &value : document.array()) {
    if (value.isString() && !value.toString().trimmed().isEmpty()) {
      paths.append(value.toString());
    }
  }
  return paths;
}

QStringList localFilePathsFromArguments(const QStringList &arguments) {
  QStringList paths;
  for (const QString &argument : arguments) {
    if (argument.trimmed().isEmpty()) {
      continue;
    }
    const QUrl url(argument);
    if (url.isLocalFile()) {
      paths.append(url.toLocalFile());
    } else {
      paths.append(argument);
    }
  }
  return paths;
}

}
