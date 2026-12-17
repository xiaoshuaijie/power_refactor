#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace test_harness
{

struct Stats
{
  int total_checks = 0;
  int failed_checks = 0;
  int total_cases = 0;
  int failed_cases = 0;
};

inline Stats& GlobalStats()
{
  static Stats stats;
  return stats;
}

inline void RecordCheck(bool ok, const char* expr, const char* file, int line)
{
  auto& s = GlobalStats();
  ++s.total_checks;
  if (!ok)
  {
    ++s.failed_checks;
    std::fprintf(stderr, "[FAIL] %s:%d: assertion failed: %s\n", file, line, expr);
  }
}

template <typename Fn>
inline void RunCase(const char* name, Fn&& fn)
{
  auto& s = GlobalStats();
  const int BEFORE = s.failed_checks;
  ++s.total_cases;
  fn();
  if (s.failed_checks > BEFORE)
  {
    ++s.failed_cases;
    std::fprintf(stderr, "[CASE FAIL] %s (%d new failure(s))\n", name,
                 s.failed_checks - BEFORE);
  }
  else
  {
    std::printf("[CASE PASS] %s\n", name);
  }
}

inline int Finish(const char* suite_name)
{
  const auto& s = GlobalStats();
  if (s.failed_checks == 0)
  {
    std::printf("[SUITE PASS] %s: %d/%d cases, %d checks passed\n", suite_name,
                s.total_cases, s.total_cases, s.total_checks);
    return 0;
  }
  std::fprintf(stderr, "[SUITE FAIL] %s: %d/%d cases failed, %d/%d checks failed\n",
               suite_name, s.failed_cases, s.total_cases, s.failed_checks,
               s.total_checks);
  return 1;
}

inline bool ApproxDouble(double a, double b, double eps)
{
  return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

inline bool ApproxFloat(float a, float b, float eps)
{
  return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

}  // namespace test_harness

#define EXPECT_TRUE(cond) \
  ::test_harness::RecordCheck(static_cast<bool>(cond), #cond, __FILE__, __LINE__)

#define EXPECT_FALSE(cond)                                                        \
  ::test_harness::RecordCheck(!static_cast<bool>(cond), "!(" #cond ")", __FILE__, \
                              __LINE__)

#define EXPECT_EQ(a, b) \
  ::test_harness::RecordCheck(((a) == (b)), #a " == " #b, __FILE__, __LINE__)

#define EXPECT_NE(a, b) \
  ::test_harness::RecordCheck(((a) != (b)), #a " != " #b, __FILE__, __LINE__)

#define EXPECT_NEAR(a, b, eps)                                                     \
  ::test_harness::RecordCheck(                                                     \
      ::test_harness::ApproxDouble(static_cast<double>(a), static_cast<double>(b), \
                                   static_cast<double>(eps)),                      \
      #a " ~= " #b, __FILE__, __LINE__)

#define RUN_TEST(fn) ::test_harness::RunCase(#fn, fn)
