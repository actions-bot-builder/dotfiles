#pragma once

#include <atomic>

/// Quit request set by the POSIX signal handlers.
///
/// A signal handler may not call `QCoreApplication::quit()` (it is not async-signal-safe), and
/// waking the event loop would need a self-pipe plus another `QSocketNotifier` -- the exact
/// mechanism that dropped pipe commands before. So the handler only flips this flag and the
/// controller polls it from the GUI thread; the flag is visible within one poll interval
/// (~100 ms) and the process then unlinks its pipe and releases its lock on the way out.
inline std::atomic<bool> quitRequested{false};

/// Installs handlers for SIGINT, SIGTERM and SIGHUP.
void installQuitSignalHandlers();
