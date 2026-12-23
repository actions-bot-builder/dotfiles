#include "quit_signal.h"

#include <csignal>

namespace {

void requestQuit(int)
{
    quitRequested.store(true, std::memory_order_relaxed);
}

} // namespace

void installQuitSignalHandlers()
{
    struct sigaction action {};
    action.sa_handler = requestQuit;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0;

    const int handled[] = {SIGINT, SIGTERM, SIGHUP};
    for (int signalNumber : handled) {
        ::sigaction(signalNumber, &action, nullptr);
    }
}
