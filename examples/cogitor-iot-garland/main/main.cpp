#include "garland_app.hpp"

extern "C" void app_main(void)
{
    // Static, not on the main task stack: the app holds Wi-Fi, the loop and the
    // garland config scratch buffer. Everything else lives in run().
    static cogitor_example::GarlandApp app;
    app.run();
}
