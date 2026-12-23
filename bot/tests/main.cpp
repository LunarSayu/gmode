#include "test.hpp"

int main() {
    for (auto const& test : test::cases()) {
        int before = test::failures;
        test.run();
        std::printf("%s %s\n", test::failures == before ? "ok  " : "FAIL", test.name);
    }
    std::printf("%zu tests, %d failed checks\n", test::cases().size(), test::failures);
    return test::failures != 0;
}
