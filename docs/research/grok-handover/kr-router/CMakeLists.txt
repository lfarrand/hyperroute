cmake_minimum_required(VERSION 3.20)
project(kicad_router
    VERSION 0.1.0
    DESCRIPTION "High-performance heterogeneous KiCad autorouter"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Options for backends
option(KR_ENABLE_HIP    "Enable HIP/ROCm backend"    OFF)
option(KR_ENABLE_METAL  "Enable Metal backend"       OFF)
option(KR_ENABLE_CUDA   "Enable CUDA backend"        OFF)
option(KR_ENABLE_VULKAN "Enable Vulkan backend"      OFF)
option(KR_ENABLE_SYCL   "Enable SYCL backend"        OFF)
option(KR_ENABLE_AVX    "Enable AVX2 CPU path"       ON)
option(KR_BUILD_TESTS   "Build unit tests"           ON)
option(KR_BUILD_BENCH   "Build benchmark harness"    ON)

# Platform detection
if(APPLE)
    set(KR_ENABLE_METAL ON CACHE BOOL "" FORCE)
endif()

# Dependencies
include(FetchContent)

if(KR_BUILD_TESTS)
    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.5.2
    )
    FetchContent_MakeAvailable(Catch2)
endif()

# Core library
add_library(kr_core
    src/device_selector.cpp
    src/board_io.cpp
    src/router.cpp
)

target_include_directories(kr_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(kr_core PUBLIC cxx_std_20)

if(KR_ENABLE_AVX)
    target_compile_definitions(kr_core PUBLIC KR_HAS_AVX=1)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(kr_core PRIVATE -mavx2)
    elseif(MSVC)
        target_compile_options(kr_core PRIVATE /arch:AVX2)
    endif()
endif()

# Executable
add_executable(kicad-router
    src/main.cpp
)
target_link_libraries(kicad-router PRIVATE kr_core)

# Tests
if(KR_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# Benchmarks
if(KR_BUILD_BENCH)
    add_subdirectory(benchmarks)
endif()

# Install
install(TARGETS kicad-router
    RUNTIME DESTINATION bin
)
install(DIRECTORY include/ DESTINATION include)

# Summary
message(STATUS "kicad-router configuration:")
message(STATUS "  HIP:    ${KR_ENABLE_HIP}")
message(STATUS "  Metal:  ${KR_ENABLE_METAL}")
message(STATUS "  CUDA:   ${KR_ENABLE_CUDA}")
message(STATUS "  Vulkan: ${KR_ENABLE_VULKAN}")
message(STATUS "  SYCL:   ${KR_ENABLE_SYCL}")
message(STATUS "  AVX:    ${KR_ENABLE_AVX}")
message(STATUS "  Tests:  ${KR_BUILD_TESTS}")
