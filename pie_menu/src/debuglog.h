#pragma once

#include <QLoggingCategory>

/// Debug channel for `pie_menu`: silent unless the app was started with `-d`
/// (or `--debug`), or the environment asks for it:
/// `QT_LOGGING_RULES=pie_menu.debug=true pie_menu media`.
Q_DECLARE_LOGGING_CATEGORY(lcPieMenu)

/// Turns the channel on. Called from main() once the command line is known, so
/// a normal launch stays quiet on stderr.
void enableDebugLogging();
