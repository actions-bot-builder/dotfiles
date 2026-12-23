#include "process_sandbox.h"

namespace {

struct ProcessSandbox {
  ProcessSandbox() { CommonQtTest::isolateProcess(); }
};

[[maybe_unused]] const ProcessSandbox kProcessSandbox;

} // namespace
