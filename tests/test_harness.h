#ifndef LIVEPIN_TESTS_TEST_HARNESS_H_
#define LIVEPIN_TESTS_TEST_HARNESS_H_

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace livepin_test {

inline int& FailureCount() noexcept {
    static int failures = 0;
    return failures;
}

inline int& AssertionCount() noexcept {
    static int assertions = 0;
    return assertions;
}

inline void RecordCheck(bool ok, const char* expr, const char* file, int line) noexcept {
    AssertionCount() += 1;
    if (!ok) {
        FailureCount() += 1;
        std::fprintf(stderr, "[FAIL] %s:%d: assertion failed: %s\n", file, line, expr);
    }
}

inline int FinalizeSuite(const char* suite_name) noexcept {
    if (FailureCount() == 0) {
        std::printf("[PASS] %s (%d assertions verified)\n", suite_name, AssertionCount());
        return 0;
    }
    std::fprintf(
        stderr,
        "[SUITE FAILED] %s: %d failed out of %d assertions\n",
        suite_name,
        FailureCount(),
        AssertionCount());
    return 1;
}

}  // namespace livepin_test

#define LP_EXPECT_TRUE(expr) \
    ::livepin_test::RecordCheck(static_cast<bool>(expr), #expr, __FILE__, __LINE__)

#define LP_EXPECT_FALSE(expr) \
    ::livepin_test::RecordCheck(!static_cast<bool>(expr), "!(" #expr ")", __FILE__, __LINE__)

#define LP_EXPECT_EQ(a, b) \
    ::livepin_test::RecordCheck(((a) == (b)), #a " == " #b, __FILE__, __LINE__)

#define LP_EXPECT_NEAR(a, b, eps) \
    ::livepin_test::RecordCheck((std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= static_cast<double>(eps)), #a " ~= " #b, __FILE__, __LINE__)

#endif  // LIVEPIN_TESTS_TEST_HARNESS_H_
