#include "harness.hpp"

namespace tests {
void core();
void loop();
void json();
void linux_port();
} // namespace tests

int main()
{
    tests::core();
    tests::loop();
    tests::json();
    tests::linux_port();
    std::printf("checks=%d failures=%d\n", test::g_checks, test::g_failures);
    return test::g_failures == 0 ? 0 : 1;
}
