# SPDX-License-Identifier: AGPL-3.0-or-later
# The post-build loader check also runs this module directly with cmake -P.
if(CMAKE_SCRIPT_MODE_FILE)
  cmake_minimum_required(VERSION 3.20)
endif()
# Only the native worker may link inference libraries.
option(KR_AI_RUNTIME_AUTO_DETECT "Look for optional installed inference runtimes" OFF)
option(KR_ENABLE_LLAMACPP "Require llama.cpp in hyperroute-ai-worker" OFF)
option(KR_ENABLE_ONNXRUNTIME "Require ONNX Runtime in hyperroute-ai-worker" OFF)
set(KR_LLAMA_CPP_ROOT "" CACHE PATH "Installed llama.cpp and ggml prefix")
set(KR_MTMD_ROOT "" CACHE PATH "Installed mtmd prefix (defaults to llama.cpp prefix)")
set(KR_ONNXRUNTIME_ROOT "" CACHE PATH "Installed ONNX Runtime prefix")

set(KR_AI_CLI_TOOLS "" CACHE STRING "Optional semicolon-separated tools, e.g. llama-cli;llama-quantize")
set(KR_LLAMA_CPP_COMMIT "" CACHE STRING "Full lfarrand/llama.cpp source revision")
set(KR_LLAMA_CPP_REPO "https://github.com/lfarrand/llama.cpp" CACHE STRING "llama.cpp source repository")

option(KR_BUNDLE_AI_RUNTIME "Require the pinned SDK for release packaging" ${KR_REPRODUCIBLE_BUILD})
set(KR_AI_RELEASE_SDK "" CACHE PATH "Fresh prefix from tools/build_ai_runtime.py")
if(KR_BUNDLE_AI_RUNTIME)
  if(NOT KR_AI_RELEASE_SDK OR NOT EXISTS "${KR_AI_RELEASE_SDK}/.kr_llama_provenance.json")
    message(FATAL_ERROR "Build KR_AI_RELEASE_SDK with tools/build_ai_runtime.py")
  endif()
  set(KR_LLAMA_CPP_REPO "https://github.com/lfarrand/llama.cpp")
  set(KR_LLAMA_CPP_COMMIT "17b3658aaf7df0821b551bedb5a940e4df0a51c5")
  set(KR_LLAMA_CPP_ROOT "${KR_AI_RELEASE_SDK}")
  set(KR_MTMD_ROOT "${KR_AI_RELEASE_SDK}")
  set(KR_ONNXRUNTIME_ROOT "${KR_AI_RELEASE_SDK}")
  set(KR_AI_CLI_TOOLS llama-cli llama-quantize)
endif()

# SDK metadata is optional for developer builds. Never substitute the router's
# own Git revision, a moving branch, or a shortened build number.
function(kr_llama_provenance root)
  string(TOLOWER "${KR_LLAMA_CPP_COMMIT}" commit)
  set(repo "${KR_LLAMA_CPP_REPO}")
  set(metadata "${root}/.kr_llama_provenance.json")
  if(root AND EXISTS "${metadata}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${metadata}")
    file(READ "${metadata}" data)
    foreach(field IN ITEMS repo commit)
      string(JSON value ERROR_VARIABLE err GET "${data}" llama_cpp_${field})
      if(err)
        string(JSON value GET "${data}" ${field})
      endif()
      if(${field} AND NOT "${${field}}" STREQUAL "${value}")
        message(FATAL_ERROR "Conflicting llama.cpp ${field} in ${metadata}")
      endif()
      set(${field} "${value}")
    endforeach()
  endif()
  # Installed llama-config.cmake usually carries only an abbreviated hash.
  # Treat it as a consistency check, never as an exact release revision.
  foreach(info IN ITEMS "${root}/lib/cmake/llama/llama-config.cmake" "${root}/include/llama.h")
    if(root AND EXISTS "${info}")
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${info}")
      file(STRINGS "${info}" lines REGEX "LLAMA_BUILD_COMMIT")
      foreach(line IN LISTS lines)
        if(line MATCHES "LLAMA_BUILD_COMMIT[ \t]+\"?([0-9a-fA-F]+)\"?[)]?[ \t]*$")
          string(TOLOWER "${CMAKE_MATCH_1}" revision)
          string(LENGTH "${revision}" length)
          if(commit AND NOT commit MATCHES "^${revision}")
            message(FATAL_ERROR "llama.cpp commit differs from ${info}")
          elseif(length EQUAL 40)
            set(commit "${revision}")
          endif()
        endif()
      endforeach()
    endif()
  endforeach()
  if(commit)
    string(LENGTH "${commit}" size)
    if(NOT size EQUAL 40 OR NOT commit MATCHES "^[0-9a-fA-F]+$" OR
       NOT repo MATCHES "^https://github[.]com/[A-Za-z0-9_.-]+/llama[.]cpp$")
      message(FATAL_ERROR "Expected a GitHub llama.cpp repository and full 40-digit commit SHA")
    endif()
    string(TOLOWER "${commit}" commit)
    set(llama_repo "\"${repo}\"" PARENT_SCOPE)
    set(llama_commit "\"${commit}\"" PARENT_SCOPE)
  endif()
endfunction()

# Inspect actual loader records, including indirect dependencies. An absolute
# system framework is normal; a system copy of a bundled library is not.
function(kr_check_loader path worker)
  if(APPLE)
    execute_process(COMMAND otool -l "${path}" OUTPUT_VARIABLE records COMMAND_ERROR_IS_FATAL ANY)
    string(REGEX MATCHALL "(name|path) [^\n]+ \\(offset [0-9]+\\)" loads "${records}")
    foreach(line IN LISTS loads)
      string(REGEX REPLACE "^(name|path) (.+) \\(offset [0-9]+\\)$" "\\2" dep "${line}")
      if((line MATCHES "^path " AND dep STREQUAL "@loader_path") OR
         (line MATCHES "^name " AND dep MATCHES "^(@loader_path|@rpath)/[a-zA-Z0-9_+.-]+[.]dylib$"))
        if(dep MATCHES "/(lib(llama|ggml|mtmd|onnxruntime)[^/]+)$")
          list(FIND libraries "${CMAKE_MATCH_1}" index)
          if(index EQUAL -1)
            message(FATAL_ERROR "Missing staged dependency in ${path}: ${dep}")
          endif()
        endif()
        continue()
      endif()
      if(line MATCHES "^name " AND dep MATCHES "^(/usr/lib/|/System/Library/)" AND
         NOT dep MATCHES "/lib(llama|ggml|mtmd|onnxruntime)")
        continue()
      endif()
      message(FATAL_ERROR "Non-relocatable load in ${path}: ${dep}")
    endforeach()
    if(worker AND NOT records MATCHES "path @loader_path \\(offset")
      message(FATAL_ERROR "Missing @loader_path in ${path}")
    endif()
  else()
    execute_process(COMMAND "${CMAKE_READELF}" -d "${path}" OUTPUT_VARIABLE records COMMAND_ERROR_IS_FATAL ANY)
    if(records MATCHES "\\((NEEDED|SONAME)\\)[^\n]*\\[[^\n]*/")
      message(FATAL_ERROR "Non-relocatable dependency in ${path}")
    endif()
    string(REGEX MATCHALL "\\(NEEDED\\)[^\n]*\\[lib(llama|ggml|mtmd|onnxruntime)[^]]+\\]" deps "${records}")
    foreach(line IN LISTS deps)
      string(REGEX REPLACE ".*\\[([^]]+)\\]$" "\\1" name "${line}")
      list(FIND libraries "${name}" index)
      if(index EQUAL -1)
        message(FATAL_ERROR "Missing staged dependency in ${path}: ${name}")
      endif()
    endforeach()
    string(REGEX MATCHALL "\\((RPATH|RUNPATH)\\)[^\n]*" paths "${records}")
    if(worker AND NOT paths)
      message(FATAL_ERROR "Missing $ORIGIN in ${path}")
    endif()
    foreach(line IN LISTS paths)
      if(NOT line MATCHES "\\[[$]ORIGIN\\]$")
        message(FATAL_ERROR "Non-relocatable search path in ${path}: ${line}")
      endif()
    endforeach()
  endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE)
  kr_check_loader("${worker}" TRUE)
  foreach(lib IN LISTS libraries)
    if(lib)
      kr_check_loader("${dir}/${lib}" FALSE)
    endif()
  endforeach()
  return()
endif()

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
  set(llama_repo null)
  set(llama_commit null)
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
      kr_llama_provenance("${root}")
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

  set(tools)
  set(tool_names)
  if(KR_AI_CLI_TOOLS)
    if(NOT llama_cpp OR NOT KR_LLAMA_CPP_ROOT)
      message(FATAL_ERROR "CLI staging requires KR_LLAMA_CPP_ROOT")
    endif()
    kr_ai_collect(files "${KR_LLAMA_LIBRARY}" llama-common)
    foreach(tool IN LISTS KR_AI_CLI_TOOLS)
      set(name "${tool}${CMAKE_EXECUTABLE_SUFFIX}")
      set(path "${KR_LLAMA_CPP_ROOT}/bin/${name}")
      if(NOT tool MATCHES "^llama-[a-z0-9-]+$" OR NOT EXISTS "${path}" OR name IN_LIST tool_names)
        message(FATAL_ERROR "Invalid llama.cpp CLI tool: ${tool}")
      endif()
      list(APPEND tools "${path}")
      list(APPEND tool_names "${name}")
      kr_ai_collect(files "${KR_LLAMA_LIBRARY}" "${tool}-impl")
      # llama-cli-impl imports the server implementation, even for --version.
      if(tool STREQUAL "llama-cli")
        kr_ai_collect(files "${KR_LLAMA_LIBRARY}" llama-server-impl)
      endif()
    endforeach()
    list(SORT tool_names)
  endif()

  set(asset_hashes)
  if(KR_BUNDLE_AI_RUNTIME)
    file(READ "${KR_AI_RELEASE_SDK}/.kr_llama_provenance.json" provenance)
    set(license_files "${KR_AI_RELEASE_SDK}/llama_cpp.LICENSE.txt"
      "${KR_AI_RELEASE_SDK}/onnxruntime.LICENSE.txt")
    set(assets ${tools} ${license_files})
    foreach(path IN LISTS files assets)
      get_filename_component(name "${path}" NAME)
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
      string(JSON expected GET "${provenance}" sha256 "${name}")
      file(SHA256 "${path}" actual)
      if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "Release SDK SHA-256 mismatch for ${name}")
      endif()
      if(path IN_LIST assets)
        list(APPEND asset_hashes "\"${name}\": \"${actual}\"")
      endif()
    endforeach()
  endif()
  list(JOIN asset_hashes ", " asset_digests)
  set(rpath "")
  set(names)
  set(hashes)
  if(files)
    list(REMOVE_DUPLICATES files)
    foreach(path IN LISTS files)
      get_filename_component(name "${path}" NAME)
      if(name IN_LIST names OR NOT name MATCHES "^[a-zA-Z0-9_.+-]+$")
        message(FATAL_ERROR "Ambiguous runtime filename: ${name}")
      endif()
      list(APPEND names "${name}")
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
      file(SHA256 "${path}" hash)
      list(APPEND hashes "\"${name}\": \"${hash}\"")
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
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${files} ${tools} ${license_files} "$<TARGET_FILE_DIR:${target}>"
      VERBATIM)
    add_dependencies(${target} kr_stage_ai_runtime)
    if(UNIX)
      set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${files} ${tools})
      add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}" "-Dworker=$<TARGET_FILE:${target}>"
          "-Ddir=$<TARGET_FILE_DIR:${target}>" "-Dlibraries=${names};${tool_names}"
          "-DCMAKE_READELF=${CMAKE_READELF}" -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
        VERBATIM)
    endif()
  endif()
  list(SORT hashes)
  list(JOIN hashes ", " digests)
  set(notices)
  if(llama_cpp)
    list(APPEND notices "\"llama_cpp.LICENSE.txt\"")
  endif()
  if(onnxruntime)
    list(APPEND notices "\"onnxruntime.LICENSE.txt\"")
  endif()
  list(JOIN notices ", " notices)
  set(cli "")
  if(tool_names)
    list(JOIN tool_names "\", \"" joined)
    set(cli "\"${joined}\"")
  endif()
  set(libs "")
  if(names)
    list(JOIN names "\", \"" joined)
    set(libs "\"${joined}\"")
  endif()
  file(WRITE "${CMAKE_BINARY_DIR}/ai_runtime_manifest.json"
    "{\n  \"platform\": \"${CMAKE_SYSTEM_NAME}\", \"rpath\": \"${rpath}\",\n"
    "  \"llama_cpp\": ${llama_cpp}, \"mtmd\": ${mtmd}, \"onnxruntime\": ${onnxruntime},\n"
    "  \"llama_cpp_repo\": ${llama_repo}, \"llama_cpp_commit\": ${llama_commit},\n"
    "  \"cli_tools\": [${cli}], \"required_notices\": [${notices}],\n"
    "  \"asset_sha256\": {${asset_digests}},\n"
    "  \"library_sha256\": {${digests}},\n"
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
