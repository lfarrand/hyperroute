# TheRock supplies AMD Clang for HIP. The host compiler still builds kr_core.
find_path(GPU2_ROCM include/hip/hip_runtime.h HINTS ENV HIP_PATH ENV ROCM_PATH /opt/rocm REQUIRED)
find_program(GPU2_CLANG NAMES amdclang++ clang++ HINTS "${GPU2_ROCM}/lib/llvm/bin"
  "${GPU2_ROCM}/llvm/bin" "${GPU2_ROCM}/bin" NO_DEFAULT_PATH REQUIRED)
find_library(GPU2_HIP NAMES amdhip64 HINTS "${GPU2_ROCM}/lib" NO_DEFAULT_PATH REQUIRED)

set(obj "${CMAKE_CURRENT_BINARY_DIR}/scores-$<CONFIG>${CMAKE_CXX_OUTPUT_EXTENSION}")
add_custom_command(OUTPUT "${obj}"
  COMMAND "${GPU2_CLANG}" -x hip "--rocm-path=${GPU2_ROCM}" --offload-arch=gfx1201 -std=c++20
          -O2 -ffp-contract=off "-I${PROJECT_SOURCE_DIR}/include"
          "$<$<BOOL:${MSVC}>:-fms-runtime-lib=dll$<$<CONFIG:Debug>:_dbg>>"
          -MD -MF "${obj}.d" -c "${CMAKE_CURRENT_SOURCE_DIR}/scores.hip" -o "${obj}"
  DEPENDS scores.hip scores.hpp DEPFILE "${obj}.d" COMMAND_EXPAND_LISTS VERBATIM)
set_source_files_properties("${obj}" PROPERTIES EXTERNAL_OBJECT TRUE)
add_executable(kr_gpu2_screen screen.cpp "${obj}")
target_include_directories(kr_gpu2_screen PRIVATE "${PROJECT_SOURCE_DIR}/tests")
target_link_libraries(kr_gpu2_screen PRIVATE kr_core "${GPU2_HIP}")
