#include "test_environment.h"

#include <gtest/gtest.h>

namespace {

/// The domain (GoogleTest) suites get the same RAM-backed process sandbox as
/// the Qt suites. gmock_main runs this before the first test body, so no
/// QStandardPaths lookup in a test can reach the real config/cache homes.
class DomainTestEnvironment : public ::testing::Environment {
public:
  void SetUp() override { TestEnvironment::isolateProcess(); }
};

[[maybe_unused]] const bool kRegistered = [] {
  ::testing::AddGlobalTestEnvironment(new DomainTestEnvironment);
  return true;
}();

} // namespace
