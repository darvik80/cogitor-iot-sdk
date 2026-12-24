#pragma once

#include <cstdio>

namespace test {

inline int g_checks = 0;
inline int g_failures = 0;

inline void fail(const char* file, int line, const char* expr)
{
    ++g_failures;
    std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
}

inline void fail_eq_int(const char* file, int line, const char* expr, long long got, long long want)
{
    ++g_failures;
    std::fprintf(stderr, "FAIL %s:%d: %s (got %lld, want %lld)\n", file, line, expr, got, want);
}

} // namespace test

#define CHECK(expr)                                                                      \
    do {                                                                                 \
        ++test::g_checks;                                                                \
        if (!(expr)) {                                                                   \
            test::fail(__FILE__, __LINE__, #expr);                                       \
        }                                                                                \
    } while (0)

#define CHECK_EQ_INT(a, b)                                                               \
    do {                                                                                 \
        ++test::g_checks;                                                                \
        const long long a_ = static_cast<long long>(a);                                  \
        const long long b_ = static_cast<long long>(b);                                  \
        if (a_ != b_) {                                                                  \
            test::fail_eq_int(__FILE__, __LINE__, #a " == " #b, a_, b_);                 \
        }                                                                                \
    } while (0)
