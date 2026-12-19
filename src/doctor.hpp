// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <iosfwd>

namespace kr::detail {

// Record only facts that can be checked without starting a tool or contacting a server.
enum class LargePages { Unknown, NoPrivilege, Disabled, Supported };

struct DoctorChecks {
    bool ordinary_pages;
    LargePages large_pages;
    bool kicad_cli;
    bool ipc_socket;
    bool ipc_token;
};

DoctorChecks check_host();
int report_doctor(const DoctorChecks& checks, std::ostream& out);

}  // namespace kr::detail
