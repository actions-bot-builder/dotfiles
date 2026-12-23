#pragma once

#include <QString>

class QWidget;
class QApplication;

namespace CommonUi {

/// Adds the themed client titlebar to an eligible top-level widget.
///
/// In an opted-in app, every QMainWindow and every QDialog receives chrome
/// automatically; a custom QWidget-based window asks through this call, before
/// its first show. The CommonUI style must be installed first.
///
/// Right-clicking the titlebar asks the compositor for its own window menu, the
/// one a decorated window shows there (Move, Resize, More Actions).
void enableThemedWindowChrome(QWidget *window);

/// Keeps one top-level widget undecorated in an opted-in application.
/// Call this before the widget is shown.
void disableThemedWindowChrome(QWidget *window);

/// Enables automatic chrome for the QMainWindow and QDialog windows of an app.
/// Call this after installing the CommonUI style and before showing windows.
void enableThemedApplicationWindowChrome(QApplication *application);

/// Returns " (DEVELOPMENT)" appended to title when developmentBuild is true.
/// Empty titles and titles that already end in the marker are left unchanged.
QString formatDevWindowTitle(const QString &title, bool developmentBuild);

/// Whether this binary was compiled with DOTFILES_DEV_BUILD=ON.
bool isDevelopmentBuild();

/// formatDevWindowTitle(title, isDevelopmentBuild()); used by the client title
/// bar so QWidget::windowTitle() keeps its plain app-visible value.
QString developmentWindowTitle(const QString &title);

} // namespace CommonUi
