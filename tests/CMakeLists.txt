add_executable(kr_tests
  test_sexpr.cpp
  test_geometry.cpp
  test_dsn_reader.cpp
  test_router.cpp
  test_ses_writer.cpp
  test_cli.cpp
  test_smooth.cpp
  test_fuzz.cpp
  test_reverse_bar.cpp
)
target_link_libraries(kr_tests PRIVATE kr_core Catch2::Catch2WithMain)
target_include_directories(kr_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
include(Catch)
catch_discover_tests(kr_tests)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME python_tools COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_tools.py)
  # The agent briefs (AGENTS.md, CLAUDE.md) and docs/PLAN.md: links resolve, item statuses agree.
  add_test(NAME python_briefs COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_briefs.py)
  # The plugin's live flow also runs when KiCad's Python module is importable by this
  # interpreter; otherwise those cases skip.
  add_test(NAME python_plugin COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/python/test_plugin.py)
  set_tests_properties(python_plugin PROPERTIES ENVIRONMENT "KR_ROUTER=$<TARGET_FILE:hyperroute>")
endif()
