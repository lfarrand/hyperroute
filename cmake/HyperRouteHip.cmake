# Use one SDK for both HIP backends. The host compiler still builds kr_core.
if(KR_ROCM_ROOT)
  set(kr_hip_root "${KR_ROCM_ROOT}")
else()
  find_path(kr_hip_root include/hip/hip_runtime.h
    HINTS "${KR_GPU_MIS_ROCM}" "${GPU2_ROCM}" ENV HIP_PATH ENV ROCM_PATH /opt/rocm)
  if(NOT kr_hip_root)
    # TheRock can add its bin directory to PATH without setting HIP_PATH.
    find_path(kr_hip_root include/hip/hip_runtime.h PATHS ENV PATH PATH_SUFFIXES .. NO_DEFAULT_PATH)
  endif()
endif()
if(kr_hip_root)
  get_filename_component(kr_hip_root "${kr_hip_root}" ABSOLUTE)
endif()

# Search again if the user selects another SDK in the same build directory.
unset(kr_hip_clang CACHE)
unset(kr_hip_runtime CACHE)
unset(kr_hip_bitcode CACHE)
find_program(kr_hip_clang NAMES amdclang++ clang++ PATHS
  "${kr_hip_root}/lib/llvm/bin" "${kr_hip_root}/llvm/bin" "${kr_hip_root}/bin" NO_DEFAULT_PATH)
find_library(kr_hip_runtime NAMES amdhip64 PATHS
  "${kr_hip_root}/lib" "${kr_hip_root}/lib64" NO_DEFAULT_PATH)
find_path(kr_hip_bitcode ocml.bc PATHS
  "${kr_hip_root}/amdgcn/bitcode" "${kr_hip_root}/lib/llvm/amdgcn/bitcode"
  "${kr_hip_root}/llvm/amdgcn/bitcode" NO_DEFAULT_PATH)
if(NOT EXISTS "${kr_hip_root}/include/hip/hip_runtime.h" OR NOT kr_hip_clang OR
   NOT kr_hip_runtime OR NOT kr_hip_bitcode)
  message(FATAL_ERROR
    "The selected HIP backend requires the HIP SDK with hip_runtime.h, AMD Clang, amdhip64 and device bitcode. "
    "Set KR_ROCM_ROOT to the SDK directory or disable KR_ENABLE_GPU_MIS_HIP, KR_GPU_ESCAPE_MACROS and KR_GPU2_SCREEN.")
endif()
message(STATUS "HIP SDK for gfx1201: ${kr_hip_root}")

function(kr_hip_object output source)
  get_filename_component(name "${source}" NAME_WE)
  set(obj "${CMAKE_CURRENT_BINARY_DIR}/${name}-$<CONFIG>${CMAKE_CXX_OUTPUT_EXTENSION}")
  add_custom_command(OUTPUT "${obj}"
    COMMAND "${kr_hip_clang}" -x hip "--rocm-path=${kr_hip_root}" "--rocm-device-lib-path=${kr_hip_bitcode}"
            --offload-arch=gfx1201 -std=c++20 -O2 -ffp-contract=off "-I${PROJECT_SOURCE_DIR}/include"
            "$<$<BOOL:${MSVC}>:-fms-runtime-lib=dll$<$<CONFIG:Debug>:_dbg>>"
            "$<$<BOOL:${KR_WERROR}>:-Werror>"
            -MD -MF "${obj}.d" -c "${CMAKE_CURRENT_SOURCE_DIR}/${source}" -o "${obj}"
    DEPENDS "${source}" ${ARGN} DEPFILE "${obj}.d" COMMAND_EXPAND_LISTS VERBATIM)
  set_source_files_properties("${obj}" PROPERTIES EXTERNAL_OBJECT TRUE)
  set(${output} "${obj}" PARENT_SCOPE)
endfunction()
