#pragma once

#include <QLoggingCategory>

/// Debug channel for `audioeditor`: silent unless the app was started with `-d`
/// (or `--debug`), or the environment asks for it:
/// `QT_LOGGING_RULES=audioeditor.debug=true audioeditor`.
Q_DECLARE_LOGGING_CATEGORY(lcAudioEditor)

/// Turns the channel on. Called from main() once the command line is known, so
/// a normal launch writes nothing to stderr.
void enableDebugLogging();
