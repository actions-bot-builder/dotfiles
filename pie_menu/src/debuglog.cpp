#include "debuglog.h"

// Debug level is off by default: the menus run from a launcher, and a qCDebug
// line must not cost every user a message on stderr. -d enables it.
Q_LOGGING_CATEGORY(lcPieMenu, "pie_menu", QtWarningMsg)

void enableDebugLogging() {
    // Qt sends its messages to the journal when stderr is not a terminal (a
    // launcher, a pipe), which would hide -d output exactly where it is needed.
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    // The macro exposes a const category, so the switch goes through the
    // process-wide rules; only this category is named.
    QLoggingCategory::setFilterRules(QStringLiteral("pie_menu.debug=true"));
}
