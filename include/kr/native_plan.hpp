// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/xsignal.hpp"

namespace kr {

// The isolated v11 adapter reads connectivity only. Never pass its board
// through the production reader or change the version of a source document.
struct NativeChainFiles {
    std::string schematic, board;
    std::string sidecar = {};  // xSignal JSON, including fields absent from native records
    std::string project = {};  // optional, preserved verbatim
};

struct NativeChainExchange {
    XSignalConfig paths;
    NativeChainFiles files;
    std::vector<std::string> losses;  // fields requiring the sidecar or retained source
    std::string error;
    bool ok() const { return error.empty(); }
};

// On failure the original documents are retained, with no partial path set.
// Write to copies of a matching board and schematic. A downgrade produces
// only a recovery sidecar and loss ledger, never a relabelled board.
NativeChainExchange read_native_chains(const NativeChainFiles& files);
NativeChainExchange write_native_chains(const NativeChainFiles& files, const XSignalConfig& paths,
                                        int target_major = 11);

}  // namespace kr
