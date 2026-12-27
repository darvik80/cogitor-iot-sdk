#include "harness.hpp"

namespace tests {
void core();
void loop();
void json();
void host();
void mem();
void buses();
void netlink();
void coap();
void state_machine();
void mqtt();
void session();
void iot_service();
void metrics();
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
void stm32_web();
void stm32_log_ring();
#endif
void stm32_telemetry();
void stm32_identity();
#ifdef COGITOR_TEST_OTA
void ota();
#endif
#ifdef COGITOR_TEST_WS
void ws();
#endif
#ifdef COGITOR_TEST_GARLAND
void garland();
#endif
#ifdef COGITOR_TEST_DISPLAY
void display();
#endif
#ifdef COGITOR_TEST_EXTENSIONS
void extensions();
#endif
} // namespace tests

int main()
{
    tests::core();
    tests::loop();
    tests::json();
    tests::host();
    tests::mem();
    tests::buses();
    tests::netlink();
    tests::coap();
    tests::state_machine();
    tests::mqtt();
    tests::session();
    tests::iot_service();
    tests::metrics();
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
    tests::stm32_web();
    tests::stm32_log_ring();
#endif
    tests::stm32_telemetry();
    tests::stm32_identity();
#ifdef COGITOR_TEST_OTA
    tests::ota();
#endif
#ifdef COGITOR_TEST_WS
    tests::ws();
#endif
#ifdef COGITOR_TEST_GARLAND
    tests::garland();
#endif
#ifdef COGITOR_TEST_DISPLAY
    tests::display();
#endif
#ifdef COGITOR_TEST_EXTENSIONS
    tests::extensions();
#endif
    std::printf("checks=%d failures=%d\n", test::g_checks, test::g_failures);
    return test::g_failures == 0 ? 0 : 1;
}
