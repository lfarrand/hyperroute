# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
# Resolve the Git commit for this build and write generated/kr/version.hpp when its content changes.
# Uses only the full Git object ID and clean/dirty working-tree state (no timestamps, no build
# paths, no core.abbrev dependence) so clean builds of the same commit remain reproducible.

if(DEFINED KR_BUILD_COMMIT_OVERRIDE AND NOT KR_BUILD_COMMIT_OVERRIDE STREQUAL "")
  if(NOT KR_BUILD_COMMIT_OVERRIDE MATCHES "^[A-Za-z0-9._+-]+$")
    message(FATAL_ERROR "KR_BUILD_COMMIT must match ^[A-Za-z0-9._+-]+$ (got '${KR_BUILD_COMMIT_OVERRIDE}')")
  endif()
  set(_commit "${KR_BUILD_COMMIT_OVERRIDE}")
else()
  set(_commit "unknown")
  # Check for .git directly inside the source tree (directory in a clone, file in a worktree or
  # submodule) so a source archive unpacked inside a parent Git checkout stays "unknown".
  if(EXISTS "${KR_SOURCE_DIR}/.git")
    unset(_git)
    if(DEFINED KR_GIT_EXECUTABLE)
      if(KR_GIT_EXECUTABLE AND EXISTS "${KR_GIT_EXECUTABLE}")
        set(_git "${KR_GIT_EXECUTABLE}")
      endif()
    else()
      find_program(_git git)
    endif()
    if(_git)
      # `git -C` does not override GIT_DIR, GIT_INDEX_FILE and similar variables. Git sets them for hooks,
      # `rebase --exec` and aliases, where they can name a different repository. Clear all of them. If Git
      # cannot list them, the commit stays "unknown".
      execute_process(
        COMMAND "${_git}" rev-parse --local-env-vars
        RESULT_VARIABLE _env_rc
        OUTPUT_VARIABLE _env_out
        ERROR_QUIET
        OUTPUT_STRIP_TRAILING_WHITESPACE
      )
      string(REGEX MATCHALL "[A-Z_]+" _env_names "${_env_out}")
      foreach(_name IN LISTS _env_names)
        unset(ENV{${_name}})
      endforeach()
      execute_process(
        COMMAND "${_git}" --no-optional-locks -C "${KR_SOURCE_DIR}" rev-parse --verify HEAD
        RESULT_VARIABLE _rev_rc
        OUTPUT_VARIABLE _rev_out
        ERROR_QUIET
        OUTPUT_STRIP_TRAILING_WHITESPACE
      )
      string(LENGTH "${_rev_out}" _rev_len)
      if(_env_rc EQUAL 0 AND _rev_rc EQUAL 0 AND _rev_len GREATER_EQUAL 40 AND _rev_out MATCHES "^[0-9a-f]+$")
        execute_process(
          COMMAND "${_git}" --no-optional-locks -C "${KR_SOURCE_DIR}" status --porcelain --untracked-files=no
          RESULT_VARIABLE _status_rc
          OUTPUT_VARIABLE _status_out
          ERROR_QUIET
          OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        string(LENGTH "${_status_out}" _status_len)
        if(NOT _status_rc EQUAL 0 OR _status_len GREATER 0)
          set(_commit "${_rev_out}-dirty")
        else()
          set(_commit "${_rev_out}")
        endif()
      endif()
    endif()
  endif()
endif()

set(KR_BUILD_COMMIT "${_commit}")
set(_before "")
if(EXISTS "${KR_VERSION_OUT}")
  file(SHA256 "${KR_VERSION_OUT}" _before)
endif()
configure_file("${KR_VERSION_IN}" "${KR_VERSION_OUT}" @ONLY)
if(NOT _before STREQUAL "")
  file(SHA256 "${KR_VERSION_OUT}" _after)
  if(NOT _after STREQUAL _before)
    # Move into the next integer second so 1-second Make tools (such as Apple GNU Make 3.81)
    # see the changed header as newer than objects built earlier in the same second.
    file(TIMESTAMP "${KR_VERSION_OUT}" _written_sec "%s" UTC)
    if(_written_sec MATCHES "^[0-9]+$")
      set(_cur_sec "${_written_sec}")
      set(_tries 0)
      while(_cur_sec MATCHES "^[0-9]+$" AND NOT _cur_sec GREATER _written_sec AND _tries LESS 25)
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.1)
        file(TOUCH_NOCREATE "${KR_VERSION_OUT}")
        file(TIMESTAMP "${KR_VERSION_OUT}" _cur_sec "%s" UTC)
        math(EXPR _tries "${_tries} + 1")
      endwhile()
    endif()
  endif()
endif()
