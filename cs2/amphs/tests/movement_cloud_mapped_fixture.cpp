// Test-only DLL. The host maps it into its own process, never into CS2.
#define main movement_cloud_unused_test_main
#include "movement_cloud_client_test.cpp"
#undef main

extern "C" __declspec(dllexport) int CloudErrorFixture() {
    return movement_cloud_unused_test_main();
}
