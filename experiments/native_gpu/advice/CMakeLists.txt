# SPDX-License-Identifier: AGPL-3.0-or-later
if(KR_ADVICE_VULKAN)
  find_package(Vulkan REQUIRED)
  find_program(KR_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin" REQUIRED)
  set(shader "${CMAKE_CURRENT_BINARY_DIR}/advice_shader.inc")
  add_custom_command(OUTPUT "${shader}"
    COMMAND "${KR_GLSLC}" -mfmt=num "${CMAKE_CURRENT_SOURCE_DIR}/advice.comp" -o "${shader}"
    DEPENDS advice.comp winner.inc VERBATIM)
  add_executable(kr_advice_vulkan main.cpp vulkan.cpp "${shader}")
  target_include_directories(kr_advice_vulkan PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_libraries(kr_advice_vulkan PRIVATE Vulkan::Vulkan)
endif()

if(KR_ADVICE_CUDA)
  enable_language(CUDA)
  add_executable(kr_advice_cuda main.cpp cuda.cu)
  set_target_properties(kr_advice_cuda PROPERTIES CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED ON)
endif()
