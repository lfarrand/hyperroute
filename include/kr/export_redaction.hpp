// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ip_export_redactor.hpp"

#include <string_view>

namespace kr::disclosure {

struct Certificate {
    bool zero_leakage_verified = false;
    std::string json;
};

// Supply the approved .hrjob or release jobset bytes. Keep the job and ledger private.
// The result includes jobset-manifest.json. Pin its SHA-256 before transport.
// An invalid policy or a disclosure stops the release before the caller gets any files.
Artifacts release_jobset(const Design&, const Profile&, const Manifest&, std::string_view job,
                         PrivateLedger* local = nullptr);

// Check the full inventory against the original inputs. Keep a failure report local.
Certificate verify_jobset(const Artifacts&, const Design&, const Profile&, const Manifest&,
                          std::string_view job);

}  // namespace kr::disclosure
