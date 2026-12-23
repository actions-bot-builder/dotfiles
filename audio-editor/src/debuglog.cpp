#include "debuglog.h"

// Off by default: the editor is launched from a desktop entry, and a crash
// investigation opts in with -d instead of every user paying for stderr lines.
Q_LOGGING_CATEGORY(lcAudioEditor, "audioeditor", QtWarningMsg)

void enableDebugLogging() {
  // Qt routes messages to the journal when stderr is not a terminal, which would
  // hide -d output exactly where it is needed.
  qputenv("QT_FORCE_STDERR_LOGGING", "1");
  // The macro exposes a const category, so the switch goes through the
  // process-wide rules; only this category is named.
  QLoggingCategory::setFilterRules(QStringLiteral("audioeditor.debug=true"));
}
