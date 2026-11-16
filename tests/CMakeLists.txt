add_executable(kr_tests
  test_sexpr.cpp
  test_geometry.cpp
  test_dsn_reader.cpp
  test_router.cpp
  test_ses_writer.cpp
  test_cli.cpp
)
target_link_libraries(kr_tests PRIVATE kr_core Catch2::Catch2WithMain)
target_include_directories(kr_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
include(Catch)
catch_discover_tests(kr_tests)
