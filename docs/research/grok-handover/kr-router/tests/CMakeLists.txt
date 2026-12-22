add_executable(kr_tests
    test_device_selector.cpp
    test_router_smoke.cpp
    test_wavefront_host.cpp
)

target_link_libraries(kr_tests PRIVATE kr_core Catch2::Catch2WithMain)

include(Catch)
catch_discover_tests(kr_tests)
