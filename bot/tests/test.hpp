#pragma once

#include <cstdio>
#include <vector>

// A minimal test runner: TEST(name) { CHECK(condition); } in any file of this folder.
namespace test {
    struct Case {
        char const* name;
        void (*run)();
    };

    inline std::vector<Case>& cases() {
        static std::vector<Case> all;
        return all;
    }

    inline int failures = 0;

    struct Register {
        Register(char const* name, void (*run)()) {
            cases().push_back({name, run});
        }
    };
}

#define TEST(name)                                        \
    static void test_##name();                            \
    static test::Register register_##name(#name, test_##name); \
    static void test_##name()

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            ++test::failures;                                                  \
            std::printf("  %s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
        }                                                                      \
    } while (false)
