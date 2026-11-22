cmake_minimum_required(VERSION 3.20)
project(hyperroute VERSION 0.1.0 DESCRIPTION "HyperRoute: hyper-accelerated heterogeneous routing for KiCad" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KR_BUILD_TESTS "Build unit tests (fetches Catch2 if not installed)" ON)
option(KR_COVERAGE "Instrument for coverage (GCC/Clang)" OFF)
option(KR_WERROR "Treat warnings as errors" OFF)
option(KR_FUZZ "Build the libFuzzer harness (Clang only)" OFF)
option(KR_INT_COSTS "Use fixed-point integer search costs (plan item 30 development option)" OFF)
option(KR_DIAL_HEAP "Use DialRadixHeap bucket queue for integer search costs (plan item 30 step 2)" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(kr_core STATIC
  src/sexpr.cpp
  src/geometry.cpp
  src/board.cpp
  src/dsn_reader.cpp
  src/obstacles.cpp
  src/router.cpp
  src/router_grid.cpp
  src/global_router.cpp
  src/page_alloc.cpp
  src/router_search.cpp
  src/router_negotiate.cpp
  src/router_endgame.cpp
  src/router_repair.cpp
  src/router_escape.cpp
  src/router_cleanup.cpp
  src/router_incremental.cpp
  src/existing.cpp
  src/verify.cpp
  src/smooth.cpp
  src/ses_writer.cpp
  src/cli.cpp
)
# The version, written once (project() above), reaches the code through a generated header.
configure_file(include/kr/version.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/kr/version.hpp @ONLY)
target_include_directories(kr_core PUBLIC include ${CMAKE_CURRENT_BINARY_DIR}/generated PRIVATE src)
if(KR_INT_COSTS)
  target_compile_definitions(kr_core PUBLIC KR_INT_COSTS=1)
endif()
if(KR_DIAL_HEAP)
  target_compile_definitions(kr_core PUBLIC KR_DIAL_HEAP=1)
endif()
find_package(Threads REQUIRED)
target_link_libraries(kr_core PUBLIC Threads::Threads)

if(MSVC)
  target_compile_options(kr_core PRIVATE /W4 /permissive- /utf-8)
  target_compile_definitions(kr_core PRIVATE _CRT_SECURE_NO_WARNINGS)
  if(KR_WERROR)
    target_compile_options(kr_core PRIVATE /WX)
  endif()
else()
  target_compile_options(kr_core PRIVATE -Wall -Wextra -Wpedantic)
  # No fused multiply-add contraction: ARM compilers contract by default, which changes
  # rounding and so the routes. Routing must be identical on every platform. PUBLIC, because the
  # headers hold inline arithmetic (dot, cross, norm) that every target using them compiles too.
  target_compile_options(kr_core PUBLIC -ffp-contract=off)
  if(KR_WERROR)
    target_compile_options(kr_core PRIVATE -Werror)
  endif()
endif()

if(KR_COVERAGE AND NOT MSVC)
  # Atomic counters: the router is multithreaded, and racy counters give gcovr negative hits.
  target_compile_options(kr_core PUBLIC --coverage -O0 -g -fprofile-update=atomic)
  target_link_options(kr_core PUBLIC --coverage)
endif()

add_executable(hyperroute src/main.cpp)
target_link_libraries(hyperroute PRIVATE kr_core)
install(TARGETS hyperroute RUNTIME DESTINATION bin)

if(KR_BUILD_TESTS)
  enable_testing()
  find_package(Catch2 3 QUIET)
  if(NOT Catch2_FOUND)
    include(FetchContent)
    FetchContent_Declare(Catch2 GIT_REPOSITORY https://github.com/catchorg/Catch2.git GIT_TAG v3.7.1 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(Catch2)
  endif()
  add_subdirectory(tests)
endif()

if(KR_FUZZ)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "KR_FUZZ needs Clang (libFuzzer)")
  endif()
  # The library must be instrumented too, for coverage-guided fuzzing and the sanitizers.
  # -fno-sanitize-recover: undefined behaviour stops the run, as in CI's sanitizers job. Without
  # it UBSan prints a report and the harness carries on and exits 0.
  target_compile_options(kr_core PRIVATE -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined)
  target_link_options(kr_core PUBLIC -fsanitize=address,undefined)
  add_subdirectory(fuzz)
endif()
