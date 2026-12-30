# SPDX-License-Identifier: AGPL-3.0-or-later
# Only the native worker may link inference libraries.
option(KR_AI_RUNTIME_AUTO_DETECT "Look for optional installed inference runtimes" OFF)
option(KR_ENABLE_LLAMACPP "Require llama.cpp in hyperroute-ai-worker" OFF)
option(KR_ENABLE_ONNXRUNTIME "Require ONNX Runtime in hyperroute-ai-worker" OFF)
set(KR_LLAMA_CPP_ROOT "" CACHE PATH "Installed llama.cpp and ggml prefix")
set(KR_MTMD_ROOT "" CACHE PATH "Installed mtmd prefix (defaults to llama.cpp prefix)")
set(KR_ONNXRUNTIME_ROOT "" CACHE PATH "Installed ONNX Runtime prefix")

# A named prefix is authoritative. Re-discover when a build tree changes SDKs.
# Use a private cache entry for compatibility with CMake 3.20.
function(kr_ai_find result kind name root)
  if(NOT root AND DEFINED ${result})
    return()
  endif()
  set(search)
  if(root)
    set(search PATHS "${root}" NO_DEFAULT_PATH)
  endif()
  unset(_kr_found CACHE)
  if(kind STREQUAL "header")
    find_path(_kr_found "${name}" ${search} PATH_SUFFIXES include include/mtmd
      include/onnxruntime include/onnxruntime/core/session onnxruntime onnxruntime/core/session)
  else()
    find_library(_kr_found "${name}" ${search} PATH_SUFFIXES lib lib64)
  endif()
  set(${result} "${_kr_found}" PARENT_SCOPE)
  unset(_kr_found CACHE)
endfunction()

# Stage the versioned loader name, e.g. libggml.1.dylib, once per library.
# Device backends are siblings of ggml and may be loaded dynamically.
function(kr_ai_collect output library family)
  get_filename_component(dir "${library}" DIRECTORY)
  if(WIN32)
    set(dirs "${dir}" "${dir}/../bin")
    set(prefix "")
    set(suffix ".dll")
  elseif(library MATCHES "[.]a$")
    return()
  else()
    set(dirs "${dir}")
    set(prefix "lib")
    set(suffix "${CMAKE_SHARED_LIBRARY_SUFFIX}")
  endif()
  set(files ${${output}})
  foreach(folder IN LISTS dirs)
    file(GLOB matches LIST_DIRECTORIES false CONFIGURE_DEPENDS "${folder}/${prefix}${family}${suffix}")
    foreach(path IN LISTS matches)
      # A wildcard for device plugins also matches versioned Mach-O names.
      if(APPLE AND path MATCHES "[.][0-9]+[.]dylib$")
        continue()
      endif()
      if(IS_SYMLINK "${path}")
        file(READ_SYMLINK "${path}" link)
        get_filename_component(path "${link}" ABSOLUTE BASE_DIR "${folder}")
      endif()
      list(APPEND files "${path}")
    endforeach()
  endforeach()
  set(${output} "${files}" PARENT_SCOPE)
endfunction()

function(kr_ai_runtime target)
  set(llama_cpp false)
  set(mtmd false)
  set(onnxruntime false)
  set(files)
  if(KR_AI_RUNTIME_AUTO_DETECT OR KR_ENABLE_LLAMACPP OR KR_LLAMA_CPP_ROOT OR KR_MTMD_ROOT)
    set(root "${KR_LLAMA_CPP_ROOT}")
    if(NOT root)
      set(root "${KR_MTMD_ROOT}")
    endif()
    kr_ai_find(KR_LLAMA_INCLUDE header llama.h "${root}")
    kr_ai_find(KR_GGML_INCLUDE header ggml.h "${root}")
    kr_ai_find(KR_LLAMA_LIBRARY lib llama "${root}")
    kr_ai_find(KR_GGML_LIBRARY lib ggml "${root}")
    kr_ai_find(KR_GGML_BASE_LIBRARY lib ggml-base "${root}")
    if(KR_LLAMA_INCLUDE AND KR_GGML_INCLUDE AND KR_LLAMA_LIBRARY AND KR_GGML_LIBRARY AND KR_GGML_BASE_LIBRARY)
      set(llama_cpp true)
      target_include_directories(${target} SYSTEM PRIVATE "${KR_LLAMA_INCLUDE}" "${KR_GGML_INCLUDE}")
      target_link_libraries(${target} PRIVATE "${KR_LLAMA_LIBRARY}" "${KR_GGML_LIBRARY}" "${KR_GGML_BASE_LIBRARY}")
      target_compile_definitions(${target} PRIVATE KR_HAS_LLAMACPP)
      if(APPLE)
        target_link_libraries(${target} PRIVATE "-framework Metal" "-framework Accelerate")
      endif()
      kr_ai_collect(files "${KR_LLAMA_LIBRARY}" llama)
      kr_ai_collect(files "${KR_GGML_LIBRARY}" ggml)
      kr_ai_collect(files "${KR_GGML_BASE_LIBRARY}" ggml-base)
      kr_ai_collect(files "${KR_GGML_LIBRARY}" "ggml-*")
      if(KR_MTMD_ROOT)
        set(root "${KR_MTMD_ROOT}")
      endif()
      kr_ai_find(KR_MTMD_INCLUDE header mtmd-helper.h "${root}")
      kr_ai_find(KR_MTMD_LIBRARY lib mtmd "${root}")
      if(KR_MTMD_INCLUDE AND EXISTS "${KR_MTMD_INCLUDE}/mtmd.h" AND KR_MTMD_LIBRARY)
        set(mtmd true)
        target_include_directories(${target} SYSTEM PRIVATE "${KR_MTMD_INCLUDE}")
        target_link_libraries(${target} PRIVATE "${KR_MTMD_LIBRARY}")
        target_compile_definitions(${target} PRIVATE KR_HAS_LLAMACPP_MTMD)
        kr_ai_collect(files "${KR_MTMD_LIBRARY}" mtmd)
      elseif(KR_MTMD_ROOT)
        message(FATAL_ERROR "Incomplete mtmd headers or library under KR_MTMD_ROOT")
      endif()
    elseif(KR_ENABLE_LLAMACPP OR KR_LLAMA_CPP_ROOT OR KR_MTMD_ROOT)
      message(FATAL_ERROR "Missing llama.cpp or ggml headers or libraries")
    endif()
  endif()

  if(KR_AI_RUNTIME_AUTO_DETECT OR KR_ENABLE_ONNXRUNTIME OR KR_ONNXRUNTIME_ROOT)
    kr_ai_find(KR_ORT_INCLUDE header onnxruntime_c_api.h "${KR_ONNXRUNTIME_ROOT}")
    kr_ai_find(KR_ORT_LIBRARY lib onnxruntime "${KR_ONNXRUNTIME_ROOT}")
    if(KR_ORT_INCLUDE AND KR_ORT_LIBRARY)
      set(onnxruntime true)
      target_include_directories(${target} SYSTEM PRIVATE "${KR_ORT_INCLUDE}")
      target_link_libraries(${target} PRIVATE "${KR_ORT_LIBRARY}")
      target_compile_definitions(${target} PRIVATE KR_HAS_ONNXRUNTIME)
      kr_ai_collect(files "${KR_ORT_LIBRARY}" onnxruntime)
      kr_ai_collect(files "${KR_ORT_LIBRARY}" "onnxruntime_providers_*")
    elseif(KR_ENABLE_ONNXRUNTIME OR KR_ONNXRUNTIME_ROOT)
      message(FATAL_ERROR "Missing ONNX Runtime headers or library")
    endif()
  endif()

  set(rpath "")
  set(names)
  if(files)
    list(REMOVE_DUPLICATES files)
    foreach(path IN LISTS files)
      get_filename_component(name "${path}" NAME)
      if(name IN_LIST names OR NOT name MATCHES "^[a-zA-Z0-9_.+-]+$")
        message(FATAL_ERROR "Ambiguous runtime filename: ${name}")
      endif()
      list(APPEND names "${name}")
    endforeach()
    list(SORT names)
    if(APPLE)
      set(rpath "@loader_path")
    elseif(UNIX)
      set(rpath "$ORIGIN")
      # The loader must also find indirect dependencies of llama and mtmd.
      target_link_options(${target} PRIVATE "LINKER:--disable-new-dtags")
    endif()
    set_target_properties(${target} PROPERTIES BUILD_WITH_INSTALL_RPATH YES
      INSTALL_RPATH_USE_LINK_PATH NO INSTALL_RPATH "${rpath}")
    # Refresh plugins even if only a dynamically loaded library changed.
    add_custom_target(kr_stage_ai_runtime
      COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${files} "$<TARGET_FILE_DIR:${target}>"
      VERBATIM)
    add_dependencies(${target} kr_stage_ai_runtime)
  endif()
  set(libs "")
  if(names)
    list(JOIN names "\", \"" joined)
    set(libs "\"${joined}\"")
  endif()
  file(WRITE "${CMAKE_BINARY_DIR}/ai_runtime_manifest.json"
    "{\n  \"platform\": \"${CMAKE_SYSTEM_NAME}\", \"rpath\": \"${rpath}\",\n"
    "  \"llama_cpp\": ${llama_cpp}, \"mtmd\": ${mtmd}, \"onnxruntime\": ${onnxruntime},\n"
    "  \"libraries\": [${libs}]\n}\n")
  message(STATUS "AI worker: llama.cpp=${llama_cpp}, mtmd=${mtmd}, onnxruntime=${onnxruntime}")
endfunction()

# On Windows a direct subprocess cannot enter the worker's network-free
# AppContainer. Reuse the native host for the release check. This build tool
# stays outside the archive and accepts only the three packaging requests.
if(WIN32)
  file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ai_package_probe.cpp" CONTENT [=[
#include "kr/ai_native_worker_protocol.hpp"
#include "kr/version.hpp"
#include <string_view>
#include <iostream>
int wmain(int argc, wchar_t** argv) try {
    using namespace kr::ai_worker_proto;
    constexpr auto usage = "Usage: kr_ai_package_probe PATH_TO_WORKER\n"
                           "Read packaging probes as newline-delimited JSON on stdin.\n";
    if (argc == 2 && std::wstring_view(argv[1]) == L"--help") {
        std::cout << usage;
        return 0;
    }
    if (argc == 2 && std::wstring_view(argv[1]) == L"--version") {
        std::cout << "kr_ai_package_probe " KR_VERSION "\n";
        return 0;
    }
    if (argc != 2 || argv[1][0] == L'-') {
        std::cerr << usage;
        return 1;
    }
    NativeWorkerClient worker{std::filesystem::path(argv[1])};
    for (std::string line; std::getline(std::cin, line);) {
        auto request = decode_request(line);
        if (request.op != Operation::probe_capabilities && request.op != Operation::self_test &&
            request.op != Operation::onnx_score) return 1;
        worker.send(request);
        std::cout << encode(worker.read(std::chrono::seconds(30)).value()) << '\n';
    }
    return worker.shutdown() ? 0 : 1;
} catch (const std::exception& e) {
    std::cerr << "Cannot probe worker: " << e.what() << '\n';
    return 1;
}
]=] @ONLY)
  add_executable(kr_ai_package_probe "${CMAKE_CURRENT_BINARY_DIR}/ai_package_probe.cpp")
  target_link_libraries(kr_ai_package_probe PRIVATE kr_ai_native)
  target_include_directories(kr_ai_package_probe PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  if(MINGW)
    target_link_options(kr_ai_package_probe PRIVATE -municode)
  endif()
  add_dependencies(hyperroute-ai-worker kr_ai_package_probe)
endif()
