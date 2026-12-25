#include "harness.hpp"

namespace tests {
void core();
void loop();
void json();
void host();
void buses();
void coap();
void state_machine();
void mqtt();
void session();
void iot_service();
void motor();
void fs();
#ifdef COGITOR_TEST_ALICLOUD
void alicloud();
#endif
#ifdef COGITOR_TEST_THINGSBOARD
void thingsboard();
#endif
#ifdef COGITOR_TEST_HTTP
void http();
#endif
#ifdef COGITOR_TEST_OTA
void ota();
#endif
#ifdef COGITOR_TEST_WS
void ws();
#endif
} // namespace tests

int main()
{
    tests::core();
    tests::loop();
    tests::json();
    tests::host();
    tests::buses();
    tests::coap();
    tests::state_machine();
    tests::mqtt();
    tests::session();
    tests::iot_service();
    tests::motor();
    tests::fs();
#ifdef COGITOR_TEST_ALICLOUD
    tests::alicloud();
#endif
#ifdef COGITOR_TEST_THINGSBOARD
    tests::thingsboard();
#endif
#ifdef COGITOR_TEST_HTTP
    tests::http();
#endif
#ifdef COGITOR_TEST_OTA
    tests::ota();
#endif
#ifdef COGITOR_TEST_WS
    tests::ws();
#endif
    std::printf("checks=%d failures=%d\n", test::g_checks, test::g_failures);
    return test::g_failures == 0 ? 0 : 1;
}
