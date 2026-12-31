// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <initializer_list>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace kr::amd_bvh::detail {
#ifdef _WIN32
using LibraryName = const wchar_t*;
#else
using LibraryName = const char*;
#endif

// Release each library before the next probe. Do not keep a pointer to its code.
inline bool exports_symbol(std::initializer_list<LibraryName> names, const char* symbol) {
    for (auto name : names) {
#ifdef _WIN32
        HMODULE handle = LoadLibraryW(name);
        if (!handle) continue;
        const bool found = GetProcAddress(handle, symbol) != nullptr;
        FreeLibrary(handle);
#else
        void* handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (!handle) continue;
        const bool found = dlsym(handle, symbol) != nullptr;
        dlclose(handle);
#endif
        if (found) return true;
    }
    return false;
}
}  // namespace kr::amd_bvh::detail
