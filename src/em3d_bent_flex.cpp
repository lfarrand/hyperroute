// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/em3d_bent_flex.hpp"

#include <cmath>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}
}  // namespace

std::string export_em3d_cutout(const Em3dBentFlex& r) {
    require(r.air_below_nm > 0 && norm(r.origin_nm) < 1e12, "em.flex.envelope");
    curved::Cutout strip{r.length_nm, r.width_nm, r.thickness_nm, r.origin_nm, r.axis, {},
                         r.plies, r.remove_voids_up_to_nm, r.air_below_nm};
    for (const auto& fold : r.folds) {
        require(norm(fold.line_origin) < 1e6 && std::abs(fold.bend_angle_deg) <= 180 &&
                fold.bend_radius_mm < 1e6, "em.flex.cylinder");
        strip.bends.push_back(curved::from_fold(fold, r.thickness_nm));
    }
    const auto volume = curved::mesh(strip);
    const auto axis = r.axis * (1 / norm(r.axis));
    const Vec2 across{axis.y, -axis.x};
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17)
        << R"({"schema":"kr.em3d.cutout","schema_version":3,"units":"nm","length_nm":)" << r.length_nm
        << ",\"origin_nm\":[" << r.origin_nm.x << ',' << r.origin_nm.y << "],\"axis\":["
        << axis.x << ',' << axis.y << "],\"thickness_nm\":" << r.thickness_nm
        << ",\"width_nm\":" << r.width_nm << ",\"air_below_nm\":" << r.air_below_nm
        << ",\"remove_voids_up_to_nm\":" << r.remove_voids_up_to_nm
        << ",\"materials\":[{\"Attributes\":[1],\"Permittivity\":1}";
    std::set<int> attributes;
    for (auto m : r.dielectrics) {
        require(m.attribute > 1 && attributes.insert(m.attribute).second && std::isfinite(m.dk) &&
                m.dk >= 1 && std::isfinite(m.df) && m.df >= 0, "em.flex.material");
        out << ",{\"Attributes\":[" << m.attribute << "],\"Permittivity\":" << m.dk
            << ",\"LossTan\":" << m.df << '}';
    }
    for (const auto& ply : strip.plies)
        require(ply.net == 1 || ply.net == 2 || (!ply.net && attributes.contains(ply.material)),
                "em.flex.unknown_ply");

    // Check contacts at corners and edges as well as overlapping volumes.
    std::vector<int> nets(volume.nodes_nm.size());
    for (const auto& cell : volume.elements) {
        if (!cell.net) continue;
        for (int node : cell.nodes) {
            require(!nets[node] || nets[node] == cell.net, "em.flex.short");
            nets[node] = cell.net;
        }
    }
    out << "],\"bends\":[";
    std::size_t arc = 0;
    for (const auto& b : strip.bends) {
        if (&b != &strip.bends.front()) out << ',';
        out << "{\"bend_line\":[" << b.bend_line.x << ',' << b.bend_line.y << "],\"direction\":["
            << b.direction.x << ',' << b.direction.y << "],\"radius_nm\":" << b.radius_nm
            << ",\"angle_deg\":" << b.angle_deg << ",\"neutral_axis_ratio\":" << b.neutral_axis_ratio
            << ",\"start_nm\":" << dot(b.bend_line - r.origin_nm, across)
            << ",\"neutral_arc_nm\":" << (b.angle_deg ? volume.neutral_arcs_nm.at(arc++) : 0.) << '}';
    }
    out << "],\"reference_nm\":[";
    for (const auto& p : volume.reference_nm) {
        if (&p != &volume.reference_nm.front()) out << ',';
        out << '[' << p.x << ',' << p.y << ',' << p.z << ']';
    }
    out << "],\"geometry\":" << volume.json() << "}\n";
    return out.str();
}
}  // namespace kr
