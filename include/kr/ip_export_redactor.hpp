// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace kr::disclosure {

enum class Recipient { FabHouse, EnclosureMCAD, ThermalCFD, ExternalPartner, Custom };
enum class Format { Step, Idx, Ecxml, Ipc2581, Bom, Json };
struct Profile {
    std::set<std::string> copper, mechanical, black_box_groups;
    std::set<Format> formats;
    bool anonymize = true;
    bool allow_public_mpn = false;
};
Profile profile(Recipient);

using Polygon = std::vector<std::pair<int, int>>;  // Simple, implicitly closed, integer um.
struct Feature {
    std::string layer, net, group;
    bool copper;
    Polygon outline;
};
struct Part {
    std::string ref, group, mpn, unit_cost, distributor, internal_notes;
    bool restricted_mpn = false;
};
struct Design {
    std::vector<Feature> features;
    std::vector<Part> parts;
};
struct Manifest {
    std::set<std::string> forbidden, secret_nets, restricted_layers, secret_bom;
    std::vector<Polygon> secret_polygons;
};

using Artifacts = std::map<std::string, std::string>;
struct PrivateLedger { std::map<std::string, std::string> aliases; };  // Original to alias. Never distribute.

// Normalized outline exchanges only. No opaque source files, free-form attributes,
// model payloads or comments pass through. Throws before returning any bytes on
// a disclosure or invalid input. Keep the optional ledger on the local side.
Artifacts release(const Design&, const Profile&, const Manifest&, PrivateLedger* local = nullptr);

// Use the original trusted inputs, including the exact recipient policy. Validates
// the entire package (names and bytes), including metadata and any added files.
bool verify(const Artifacts&, const Design&, const Profile&, const Manifest&);

}  // namespace kr::disclosure
