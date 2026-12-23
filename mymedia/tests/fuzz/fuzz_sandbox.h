#pragma once

#include "process_sandbox.h"

#include <QApplication>

// Qt and process isolation sandbox shared by MyMedia fuzz tests.

namespace FuzzSandbox {

inline void ensureQtApp() {
  static const bool initialized = []() {
    CommonQtTest::isolateProcess();
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char *argv[] = {const_cast<char *>("mymedia-fuzz"), nullptr};
    static QApplication app(argc, argv);
    return true;
  }();
  Q_UNUSED(initialized);
}

} // namespace FuzzSandbox
