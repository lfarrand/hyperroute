// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ip_export_redactor.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <cstdint>
#include <numeric>

namespace kr::disclosure {

Profile profile(Recipient kind) {
    using F = Format;
    switch (kind) {
        case Recipient::FabHouse:
            return {{"F.Cu", "B.Cu"}, {"Edge.Cuts", "F.Mask", "B.Mask"}, {}, {F::Ipc2581, F::Json}};
        case Recipient::EnclosureMCAD:
            return {{}, {"Edge.Cuts", "Body"}, {}, {F::Step, F::Idx, F::Json}};
        case Recipient::ThermalCFD:
            return {{}, {"Edge.Cuts", "Body"}, {}, {F::Ecxml, F::Json}};
        case Recipient::ExternalPartner:
            return {{}, {"Edge.Cuts"}, {}, {F::Idx, F::Bom, F::Json}};
        case Recipient::Custom:
            return {};
    }
    throw std::invalid_argument("unknown recipient");
}

namespace {

void require(bool ok) {
    if (!ok) throw std::invalid_argument("recipient release denied");
}

// Attribute values shared by XML and CSV use a deliberately narrow alphabet.
// Never quote a formula or pass through entity references and escape sequences.
void identifier(const std::string& s) {
    require(!s.empty() && s.front() != '-' && s.front() != '+');
    for (char c : s)
        require((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                c == '_' || c == '-' || c == '.' || c == '+' || c == '/');
}

std::string fold(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

// Compare simple rings independent of closure, direction, first vertex and
// extra points on straight edges. Reduced directions avoid coordinate products.
Polygon canonical(Polygon p) {
    p.erase(std::unique(p.begin(), p.end()), p.end());
    if (p.size() > 1 && p.front() == p.back()) p.pop_back();
    require(p.size() >= 3);
    auto direction = [](auto a, auto b) {
        const auto dx = std::int64_t(b.first) - a.first, dy = std::int64_t(b.second) - a.second;
        const auto divisor = std::gcd(dx, dy);
        return std::pair{dx / divisor, dy / divisor};
    };
    Polygon corners;
    const size_t n = p.size();
    for (size_t i = 0; i < n; ++i)
        if (direction(p[(i + n - 1) % n], p[i]) != direction(p[i], p[(i + 1) % n]))
            corners.push_back(p[i]);
    require(corners.size() >= 3);
    std::rotate(corners.begin(), std::min_element(corners.begin(), corners.end()), corners.end());
    if (corners.back() < corners[1]) std::reverse(corners.begin() + 1, corners.end());
    return corners;
}

struct Envelope {
    int left = std::numeric_limits<int>::max(), bottom = left;
    int right = std::numeric_limits<int>::min(), top = right;
    void include(const Polygon& p) {
        for (auto [x, y] : p) {
            left = std::min(left, x);
            bottom = std::min(bottom, y);
            right = std::max(right, x);
            top = std::max(top, y);
        }
    }
    Polygon keepout() const {
        // Expand outward so even a rectangular secret is never reproduced verbatim.
        require(left > std::numeric_limits<int>::min() && bottom > std::numeric_limits<int>::min() &&
                right < std::numeric_limits<int>::max() && top < std::numeric_limits<int>::max());
        return {{left - 1, bottom - 1}, {right + 1, bottom - 1},
                {right + 1, top + 1}, {left - 1, top + 1}};
    }
};

struct Outline {
    std::string layer, net;
    Polygon points;
    auto operator<=>(const Outline&) const = default;
};

std::string xml(const std::string& root, const std::vector<Outline>& shapes, bool electrical) {
    std::string out = "<" + root + " units=\"um\">\n";
    for (const auto& s : shapes) {
        out += "<Polygon layer=\"" + s.layer + "\"";
        if (electrical && !s.net.empty()) out += " net=\"" + s.net + "\"";
        out += ">";
        for (auto [x, y] : s.points)
            out += "<Point x=\"" + std::to_string(x) + "\" y=\"" + std::to_string(y) + "\"/>";
        out += "</Polygon>\n";
    }
    return out + "</" + root + ">\n";
}

std::string step(const std::vector<Outline>& shapes) {
    std::string out = "ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION(('Outlines in um'),'2;1');\n"
                      "FILE_NAME('outline','',(''),(''),'','','');\n"
                      "FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));\nENDSEC;\nDATA;\n";
    size_t index = 0;
    for (const auto& s : shapes) {
        std::string refs;
        const auto first = index + 1;
        for (auto [x, y] : s.points) {
            const auto id = "#" + std::to_string(++index);
            out += id + "=CARTESIAN_POINT('',(" + std::to_string(x) + ".," + std::to_string(y) + ".,0.));\n";
            refs += id + ",";
        }
        out += "#" + std::to_string(++index) + "=POLYLINE('',(" + refs + "#" + std::to_string(first) + "));\n";
    }
    return out + "ENDSEC;\nEND-ISO-10303-21;\n";
}

struct Package {
    Artifacts files;
    PrivateLedger local;
    std::set<std::string> forbidden;

    bool clean(const Artifacts& artifacts) const {
        for (const auto& [name, bytes] : artifacts) {
            const auto path = fold(name), body = fold(bytes);
            for (const auto& token : forbidden) {
                const auto key = fold(token);
                if (path.find(key) != std::string::npos || body.find(key) != std::string::npos) return false;
            }
        }
        return true;
    }
};

Package render(const Design& design, const Profile& policy, const Manifest& m) {
    require(!policy.formats.empty() && !policy.black_box_groups.contains(""));
    Package result;
    auto& deny = result.forbidden;
    deny = m.forbidden;
    for (const auto* list : {&m.secret_nets, &m.restricted_layers, &m.secret_bom})
        deny.insert(list->begin(), list->end());
    require(!deny.contains(""));
    std::set<Polygon> hidden;
    for (const auto& p : m.secret_polygons) hidden.insert(canonical(p));
    for (const auto& group : policy.black_box_groups) deny.insert(group);
    std::map<std::string, Envelope> boxes;
    std::set<std::string> nets;
    std::vector<Outline> visible;
    for (const auto& f : design.features) {
        require(f.outline.size() >= 3 && !f.layer.empty());
        const bool boxed = policy.black_box_groups.contains(f.group);
        const auto& allowed = f.copper ? policy.copper : policy.mechanical;
        const bool restricted = m.restricted_layers.contains(f.layer) || !allowed.contains(f.layer);
        if (restricted) deny.insert(f.layer);
        if ((policy.anonymize || boxed || restricted) && !f.net.empty()) deny.insert(f.net);
        if (boxed) {
            boxes[f.group].include(f.outline);
            hidden.insert(canonical(f.outline));
        } else if (!restricted) {
            identifier(f.layer);
            std::string net;
            if (f.copper && policy.formats.contains(Format::Ipc2581) && !f.net.empty()) {
                net = f.net;
                if (policy.anonymize || m.secret_nets.contains(net)) nets.insert(net);
                else identifier(net);
            }
            visible.push_back({f.layer, net, f.outline});
        }
    }
    for (const auto& group : policy.black_box_groups) {
        require(boxes.contains(group));
        visible.push_back({"Keepout", {}, boxes.at(group).keepout()});
    }
    size_t index = 0;
    for (const auto& net : nets) {
        const auto digits = std::to_string(++index);
        result.local.aliases[net] = "NET_" + std::string(4 - std::min<size_t>(4, digits.size()), '0') + digits;
    }
    for (auto& shape : visible) {
        require(!hidden.contains(canonical(shape.points)));
        if (nets.contains(shape.net)) shape.net = result.local.aliases.at(shape.net);
        else if (!shape.net.empty())
            for (const auto& alias : result.local.aliases) require(alias.second != shape.net);
    }
    std::sort(visible.begin(), visible.end());

    std::map<std::string, std::string> bom;
    for (const auto& part : design.parts) {
        const bool boxed = policy.black_box_groups.contains(part.group);
        const bool strip = boxed || part.restricted_mpn || !policy.allow_public_mpn || m.secret_bom.contains(part.mpn);
        if (boxed && !part.ref.empty()) deny.insert(part.ref);
        for (const auto* field : {&part.unit_cost, &part.distributor, &part.internal_notes})
            if (!field->empty()) deny.insert(*field);
        if (strip && !part.mpn.empty()) deny.insert(part.mpn);
        if (boxed || !policy.formats.contains(Format::Bom)) continue;
        identifier(part.ref);
        if (!strip) identifier(part.mpn);
        require(bom.emplace(part.ref, strip ? "" : part.mpn).second);
    }
    auto& files = result.files;
    for (auto format : policy.formats) {
        switch (format) {
            case Format::Step: files["outline.step"] = step(visible); break;
            case Format::Idx: files["outline.idx"] = xml("IDX", visible, false); break;
            case Format::Ecxml: files["thermal.ecxml"] = xml("ECXML", visible, false); break;
            case Format::Ipc2581: files["board.xml"] = xml("IPC-2581", visible, true); break;
            case Format::Bom: {
                auto& csv = files["bom.csv"];
                csv = "reference,mpn\n";
                for (const auto& [ref, mpn] : bom) csv += ref + "," + mpn + "\n";
                break;
            }
            case Format::Json:
                files["metadata.json"] = "{\"outlines\":" + std::to_string(visible.size()) + "}\n";
                break;
            default: require(false);
        }
    }
    return result;
}

}  // namespace

Artifacts release(const Design& design, const Profile& policy, const Manifest& m, PrivateLedger* local) {
    auto result = render(design, policy, m);
    require(result.clean(result.files));
    if (local) *local = std::move(result.local);
    return std::move(result.files);
}

bool verify(const Artifacts& files, const Design& design, const Profile& policy, const Manifest& m) {
    try {
        const auto expected = render(design, policy, m);
        return expected.clean(files) && files == expected.files;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

}  // namespace kr::disclosure
