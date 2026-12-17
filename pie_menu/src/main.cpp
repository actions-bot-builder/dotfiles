#include "config.h"
#include "configdialog.h"
#include "debuglog.h"
#include "mediamenuwindow.h"
#include "monitormanager.h"
#include "piemenuwindow.h"
#include "timerdialog.h"

#include <common-qt/ui.h>
#include <common-qt/window_chrome.h>

#include <common-qt/widgets.h>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <thread>

static constexpr uint32_t BRIGHTNESS_STEP_PERCENT = 5;

namespace {

/// Takes `-d`/`--debug` out of the command line and reports whether it was
/// there, so the subcommand stays argv[1] for every branch below.
bool takeDebugFlag(int &argc, char **argv) {
    bool enabled = false;
    int write = 1;
    for (int read = 1; read < argc; ++read) {
        if (std::strcmp(argv[read], "-d") == 0 || std::strcmp(argv[read], "--debug") == 0) {
            enabled = true;
            continue;
        }
        argv[write++] = argv[read];
    }
    argc = write;
    return enabled;
}

/// Non-fullscreen windows on Wayland ignore setScreen() and setGeometry()
/// placement, so opening one window per QScreen stacks duplicate overlays on
/// the active monitor and lets an invisible non-host overlay swallow clicks.
QList<QScreen *> overlayScreens() {
    const QList<QScreen *> screens = QGuiApplication::screens();
    if (QGuiApplication::platformName() != QLatin1String("xcb") && screens.size() > 1) {
        if (QScreen *primary = QGuiApplication::primaryScreen()) {
            return {primary};
        }
        return {screens.first()};
    }
    return screens;
}

} // namespace

static int runBrightnessCommand(const QStringList &args) {
    if (args.isEmpty()) {
        std::cerr << "usage: pie_menu brightness up|down\n";
        return 2;
    }

    const QString direction = args.first();
    bool up = false;
    if (direction == QStringLiteral("up")) {
        up = true;
    } else if (direction == QStringLiteral("down")) {
        up = false;
    } else {
        std::cerr << "pie_menu: expected 'up' or 'down', got '" << direction.toStdString() << "'\n";
        return 2;
    }

    MonitorManager mgr;
    const QList<MonitorInfo> monitors = mgr.detectMonitorsSync();
    if (monitors.isEmpty()) {
        std::cerr << "pie_menu: no monitors with brightness control found\n";
        return 1;
    }

    auto step = [up](uint32_t current) -> uint32_t {
        if (up) {
            return std::min(100u, current + BRIGHTNESS_STEP_PERCENT);
        } else {
            return current > BRIGHTNESS_STEP_PERCENT ? current - BRIGHTNESS_STEP_PERCENT : 0u;
        }
    };

    std::vector<std::thread> threads;
    for (const MonitorInfo &mon : monitors) {
        if (mon.monitorType == MonitorType::InternalBacklight) {
            const uint32_t pct = step(mon.brightness);
            if (pct == mon.brightness) {
                continue;
            }
            const QString dev = mon.backlightDevice;
            const uint32_t maxB = mon.maxBrightness;
            threads.emplace_back([dev, maxB, pct]() {
                MonitorManager::setInternalBrightness(dev, maxB, pct);
            });
        } else if (mon.monitorType == MonitorType::Ddc) {
            uint32_t current = mon.brightness;
            if (const auto cached = MonitorManager::readCachedDdcBrightness(mon.ddcBus)) {
                current = *cached;
            } else if (const auto queried = MonitorManager::queryDdcBrightnessSync(mon.ddcBus)) {
                current = *queried;
            }
            const uint32_t pct = step(current);
            if (pct == current) {
                continue;
            }
            const uint32_t bus = mon.ddcBus;
            const QString cacheFile = QStringLiteral("/dev/shm/ddc_brightness_%1").arg(bus);
            QFile f(cacheFile);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                f.write(QByteArray::number(pct));
            }
            threads.emplace_back([bus, pct]() {
                MonitorManager::setDdcBrightness(bus, pct);
            });
        }
    }

    for (auto &t : threads) {
        if (t.joinable()) {
            t.join();
        }
    }

    return 0;
}

int main(int argc, char *argv[]) {
    if (takeDebugFlag(argc, argv)) {
        enableDebugLogging();
    }
    qCDebug(lcPieMenu) << "pie_menu starting with" << qMax(0, argc - 1) << "argument(s)";

    if (argc >= 2 && std::strcmp(argv[1], "brightness") == 0) {
        QCoreApplication coreApp(argc, argv);
        QStringList args;
        for (int i = 2; i < argc; ++i) {
            args.append(QString::fromUtf8(argv[i]));
        }
        qCDebug(lcPieMenu) << "brightness command" << args;
        return runBrightnessCommand(args);
    }

    if (argc >= 2 && (std::strcmp(argv[1], "config") == 0 || std::strcmp(argv[1], "settings") == 0)) {
        QApplication configApp(argc, argv);
        configApp.setApplicationName(QStringLiteral("pie_menu_config"));
        QGuiApplication::setDesktopFileName(QStringLiteral("pie-menu.desktop"));
        CommonUi::applyTheme(&configApp);
        CommonUi::enableThemedApplicationWindowChrome(&configApp);
        CommonUi::setApplicationIcon(&configApp, QStringLiteral("pie-menu"));

        qCDebug(lcPieMenu) << "opening the configuration dialog";
        ConfigDialog dialog;
        CommonUi::enableThemedWindowChrome(&dialog);
        dialog.show();
        dialog.raise();
        dialog.activateWindow();
        return configApp.exec();
    }

    if (argc >= 2 && std::strcmp(argv[1], "timer") == 0) {
        if (argc >= 3 && std::strcmp(argv[2], "--stop") == 0) {
            CommonUi::SingleInstance singleInstance(QStringLiteral("pie_menu_timer"));
            if (singleInstance.hasPrevious(QStringLiteral("stop"))) {
                return 0;
            }
            QFile::remove(QString::fromUtf8("/dev/shm/pie_menu_timer_state"));
            return 0;
        }

        QApplication timerApp(argc, argv);
        timerApp.setApplicationName(QStringLiteral("pie_menu_timer"));
        QGuiApplication::setDesktopFileName(QStringLiteral("pie-menu.desktop"));

        CommonUi::applyTheme(&timerApp);
        CommonUi::enableThemedApplicationWindowChrome(&timerApp);
        CommonUi::setApplicationIcon(&timerApp, QStringLiteral("pie-menu"));

        CommonUi::SingleInstance singleInstance(QStringLiteral("pie_menu_timer"));
        if (singleInstance.hasPrevious(QStringLiteral("show"))) {
            return 0;
        }

        qCDebug(lcPieMenu) << "opening the timer dialog";
        TimerDialog dialog;
        CommonUi::enableThemedWindowChrome(&dialog);
        singleInstance.listen([&dialog](const QString &payload) {
            dialog.handleIpc(payload);
        });

        dialog.show();
        dialog.raise();
        dialog.activateWindow();
        return timerApp.exec();
    }

    if (argc >= 2 && std::strcmp(argv[1], "media") == 0) {
        QApplication mediaApp(argc, argv);
        mediaApp.setApplicationName(QStringLiteral("pie_menu_media"));
        QGuiApplication::setDesktopFileName(QStringLiteral("pie-menu.desktop"));
        CommonUi::applyTheme(&mediaApp);
        CommonUi::setApplicationIcon(&mediaApp, QStringLiteral("pie-menu"));

        CommonUi::SingleInstance singleInstance(QStringLiteral("pie_menu_media"));
        if (singleInstance.hasPrevious(QStringLiteral("toggle"))) {
            return 0;
        }

        const auto screens = overlayScreens();
        qCDebug(lcPieMenu) << "opening the media menu for" << screens.size() << "screen(s)";
        std::vector<std::unique_ptr<MediaMenuWindow>> windows;
        windows.reserve(screens.size());
        MediaMenuWindow *hostWindow = nullptr;
        for (QScreen *screen : screens) {
            auto win = std::make_unique<MediaMenuWindow>(screen);
            win->show();
            if (win->isMenuHost()) {
                hostWindow = win.get();
            }
            windows.push_back(std::move(win));
        }
        if (hostWindow) {
            hostWindow->raise();
            hostWindow->activateWindow();
        } else if (!windows.empty()) {
            windows.front()->raise();
            windows.front()->activateWindow();
        }

        singleInstance.listen([](const QString &) { MediaMenuWindow::closeAllWindows(); });

        return mediaApp.exec();
    }

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("pie_menu"));
    QGuiApplication::setDesktopFileName(QStringLiteral("pie-menu.desktop"));
    CommonUi::applyTheme(&app);
    CommonUi::setApplicationIcon(&app, QStringLiteral("pie-menu"));

    // The launcher toggles: a second launch closes the menu that is already up
    // and exits, so the socket carries a payload the running instance acts on.
    CommonUi::SingleInstance singleInstance(QStringLiteral("pie_menu"));
    if (singleInstance.hasPrevious(QStringLiteral("toggle"))) {
        return 0;
    }

    const auto screens = overlayScreens();
    qCDebug(lcPieMenu) << "opening the pie menu for" << screens.size() << "screen(s)";
    std::vector<std::unique_ptr<PieMenuWindow>> windows;
    windows.reserve(screens.size());
    PieMenuWindow *hostWindow = nullptr;
    for (QScreen *screen : screens) {
        auto win = std::make_unique<PieMenuWindow>(screen);

        // show() instead of showFullScreen() bypasses KWin's heavy fullscreen transition.
        win->show();
        if (win->isMenuHost()) {
            hostWindow = win.get();
        }
        windows.push_back(std::move(win));
    }
    if (hostWindow) {
        hostWindow->raise();
        hostWindow->activateWindow();
    } else if (!windows.empty()) {
        windows.front()->raise();
        windows.front()->activateWindow();
    }

    singleInstance.listen([](const QString &) { PieMenuWindow::closeAllWindows(); });

    return app.exec();
}
