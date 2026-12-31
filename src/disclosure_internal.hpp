// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/export_redaction.hpp"

namespace kr::disclosure::internal {

struct Package {
    Artifacts files;
    PrivateLedger local;
    std::set<std::string> forbidden, excluded_layers;
    std::multiset<Polygon> approved, elevated;

    bool clean(const Artifacts&) const;
};

std::string normalized_token(std::string_view);
Package render(const Design&, const Profile&, const Manifest&, bool jobset);

}  // namespace kr::disclosure::internal
