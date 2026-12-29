#include "garland_app.hpp"

extern "C" void app_main(void)
{
    // Static, not on the main task stack: the app holds every service, the
    // session and the garland config scratch buffer as members.
    static cogitor_example::GarlandApp app;
    app.run();
}
