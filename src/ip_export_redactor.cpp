// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "disclosure_internal.hpp"

#include "kr/ecxml_thermal_cfd.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/idx_exchange.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace kr::disclosure {

Profile profile(Recipient kind) {
    using F = Format;
    Profile p;
    switch (kind) {
        case Recipient::FabHouse:
            p = {{"F.Cu", "B.Cu"}, {"Edge.Cuts", "F.Mask", "B.Mask"}, {}, {F::Ipc2581, F::Json}};
            break;
        case Recipient::EnclosureMCAD:
            p = {{}, {"Edge.Cuts", "Body"}, {}, {F::Step, F::Idx, F::Json}};
            break;
        case Recipient::ThermalCFD:
            p = {{}, {"Edge.Cuts", "Body"}, {}, {F::Ecxml, F::Json}};
            break;
        case Recipient::ExternalPartner:
            p = {{}, {"Edge.Cuts"}, {}, {F::Idx, F::Bom, F::Json}};
            break;
        case Recipient::Custom: break;
        default: throw std::invalid_argument("Unknown recipient");
    }
    p.recipient = kind;
    return p;
}

namespace internal {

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

static exact::Point point(const Polygon& p, size_t i) {
    const auto [x, y] = p[i % p.size()];
    return {x, y};
}

static bool contains(const Polygon& p, exact::Point q) {
    bool inside = false;
    for (size_t i = 0; i < p.size(); ++i) {
        const auto a = point(p, i), b = point(p, i + 1);
        if ((a.y > q.y) != (b.y > q.y) && (exact::orientation(a, b, q) > 0) == (b.y > a.y))
            inside = !inside;
    }
    return inside;
}

static bool overlaps(const Polygon& a, const Polygon& b, bool perimeter) {
    for (size_t i = 0; i < a.size(); ++i)
        for (size_t j = 0; j < b.size(); ++j)
            if (exact::crossing(point(a, i), point(a, i + 1), point(b, j), point(b, j + 1)) !=
                exact::Crossing::Apart) return true;
    return contains(b, point(a, 0)) || (!perimeter && contains(a, point(b, 0)));
}

// Compare simple rings independent of closure, direction, first vertex and
// extra points on straight edges. Reduced directions avoid coordinate products.
Polygon ring(Polygon p) {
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
    for (size_t i = 0; i < corners.size(); ++i) {
        const auto a = point(corners, i), b = point(corners, i + 1);
        require(exact::orientation(a, b, point(corners, i + 2)) != 0);
        for (size_t j = i + 2; j < corners.size(); ++j) {
            if (!i && j + 1 == corners.size()) continue;
            require(exact::crossing(a, b, point(corners, j), point(corners, j + 1)) == exact::Crossing::Apart);
        }
    }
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
        return {{left - 1, bottom - 1}, {left - 1, top + 1},
                {right + 1, top + 1}, {right + 1, bottom - 1}};
    }
};

struct Outline {
    std::string layer, net;
    Polygon points;
    int height = 0;
    auto operator<=>(const Outline&) const = default;
};

std::string xml(const std::string& root, const std::vector<Outline>& shapes, bool electrical) {
    std::string out = "<" + root + " units=\"um\">\n";
    for (const auto& s : shapes) {
        out += "<Polygon layer=\"" + s.layer + "\"";
        if (electrical && !s.net.empty()) out += " net=\"" + s.net + "\"";
        if (s.height) out += " height=\"" + std::to_string(s.height) + "\"";
        out += ">";
        for (auto [x, y] : s.points)
            out += "<Point x=\"" + std::to_string(x) + "\" y=\"" + std::to_string(y) + "\"/>";
        out += "</Polygon>\n";
    }
    return out + "</" + root + ">\n";
}

// Write only the approved contours. Convert micrometres to exact decimal millimetres.
static std::string ipc2581(const std::vector<Outline>& shapes, const Profile& policy) {
    auto mm = [](std::int64_t n) {
        const auto magnitude = std::abs(n);
        return (n < 0 ? "-" : "") + std::to_string(magnitude / 1000) + "." +
               std::to_string(1000 + magnitude % 1000).substr(1);
    };
    auto polygon = [&](const Polygon& points) {
        std::string result = "<Polygon>";
        for (size_t i = 0; i <= points.size(); ++i) {
            const auto [x, y] = point(points, i);
            result += i ? "<PolyStepSegment" : "<PolyBegin";
            result += " x=\"" + mm(x) + "\" y=\"" + mm(-y) + "\"/>";
        }
        return result + "</Polygon>";
    };
    std::set<std::string> layers;
    for (const auto& s : shapes) layers.insert(s.layer);
    std::string out = "<IPC-2581 revision=\"C\" xmlns=\"http://webstds.ipc.org/2581\">\n"
                      "<Content roleRef=\"Owner\"><FunctionMode mode=\"FABRICATION\"/><StepRef name=\"Board\"/>";
    for (const auto& layer : layers) out += "<LayerRef name=\"" + layer + "\"/>";
    out += "</Content>\n<LogisticHeader><Role id=\"Owner\" roleFunction=\"SENDER\"/></LogisticHeader>\n"
           "<Ecad name=\"Design\"><CadHeader units=\"MILLIMETER\"/><CadData>\n";
    for (const auto& layer : layers) {
        const auto function = policy.copper.contains(layer) ? "CONDUCTOR" :
                              layer == "Edge.Cuts" ? "BOARD_OUTLINE" :
                              layer == "F.Mask" || layer == "B.Mask" ? "SOLDERMASK" : "DOCUMENT";
        const auto side = layer.starts_with("F.") ? "TOP" : layer.starts_with("B.") ? "BOTTOM" :
                          policy.copper.contains(layer) ? "INTERNAL" : "ALL";
        out += "<Layer name=\"" + layer + "\" layerFunction=\"" + function +
               "\" polarity=\"POSITIVE\" side=\"" + side + "\"/>\n";
    }
    out += "<Step name=\"Board\" type=\"BOARD\"><Datum x=\"0\" y=\"0\"/>\n";
    for (const auto& s : shapes)
        if (s.layer == "Edge.Cuts") out += "<Profile>" + polygon(s.points) + "</Profile>\n";
    for (const auto& s : shapes) {
        if (s.layer == "Edge.Cuts") continue;
        out += "<LayerFeature layerRef=\"" + s.layer + "\"><Set";
        if (!s.net.empty()) out += " net=\"" + s.net + "\"";
        out += "><Features><Location x=\"0\" y=\"0\"/><Contour>" + polygon(s.points) +
               "</Contour></Features></Set></LayerFeature>\n";
    }
    return out + "</Step></CadData></Ecad></IPC-2581>\n";
}

static std::string step(const std::vector<Outline>& shapes) {
    std::string out = R"STEP(ISO-10303-21;
HEADER;
FILE_DESCRIPTION(('Outlines in um'),'2;1');
FILE_NAME('outline.step','2000-01-01T00:00:00',(''),(''),'','','');
FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));
ENDSEC;
DATA;
#1=APPLICATION_CONTEXT('automotive design');
#2=APPLICATION_PROTOCOL_DEFINITION('international standard','automotive_design',2000,#1);
#3=PRODUCT_CONTEXT('',#1,'mechanical');
#4=PRODUCT('1','Outline','',(#3));
#5=PRODUCT_DEFINITION_FORMATION('','',#4);
#6=PRODUCT_DEFINITION_CONTEXT('part definition',#1,'design');
#7=PRODUCT_DEFINITION('design','',#5,#6);
#8=PRODUCT_DEFINITION_SHAPE('','',#7);
#9=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MICRO.,.METRE.));
#10=(NAMED_UNIT(*)PLANE_ANGLE_UNIT()SI_UNIT($,.RADIAN.));
#11=(NAMED_UNIT(*)SI_UNIT($,.STERADIAN.)SOLID_ANGLE_UNIT());
#12=(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNIT_ASSIGNED_CONTEXT((#9,#10,#11))REPRESENTATION_CONTEXT('','3D'));
)STEP";
    size_t index = 12;
    auto entity = [&](const std::string& record) {
        const auto id = "#" + std::to_string(++index);
        out += id + "=" + record + ";\n";
        return id;
    };
    std::string curves;
    auto line = [&](const std::string& refs) {
        if (!curves.empty()) curves += ",";
        curves += entity("POLYLINE('',(" + refs + "))");
    };
    for (const auto& s : shapes) {
        auto contour = [&](int z) {
            std::vector<std::string> ids;
            std::string refs;
            for (auto [x, y] : s.points) {
                ids.push_back(entity("CARTESIAN_POINT('',(" + std::to_string(x) + ".," +
                                     std::to_string(y) + ".," + std::to_string(z) + ".))"));
                refs += ids.back() + ",";
            }
            line(refs + ids.front());
            return ids;
        };
        const auto base = contour(0);
        if (s.height) {
            const auto top = contour(s.height);
            for (size_t i = 0; i < base.size(); ++i) line(base[i] + "," + top[i]);
        }
    }
    require(!curves.empty());
    const auto set = entity("GEOMETRIC_CURVE_SET('',(" + curves + "))");
    const auto rep = entity("SHAPE_REPRESENTATION('',(" + set + "),#12)");
    entity("SHAPE_DEFINITION_REPRESENTATION(#8," + rep + ")");
    return out + "ENDSEC;\nEND-ISO-10303-21;\n";
}

static std::string baseline(const std::vector<Outline>& shapes) {
    IdxMessage msg;
    msg.transaction = "outline";
    msg.sequence = 1;
    msg.board_sha256 = msg.base_sha256 = input_sha256(step(shapes));
    auto nm = [](int um) {
        require(um >= std::numeric_limits<int>::min() / 1000 && um <= std::numeric_limits<int>::max() / 1000);
        return um * 1000;
    };
    for (const auto& s : shapes) {
        IdxItem item;
        item.kind = s.layer == "Keepout" ? IdxKind::Keepout : IdxKind::Outline;
        item.shape = IdxShape::Polygon;
        for (auto [x, y] : s.points) item.points.push_back({nm(x), nm(y)});
        msg.items.emplace("P" + std::to_string(msg.items.size()), std::move(item));
    }
    return idx_xml(msg);
}

// The ECXML source uses metres from the enclosure origin. Require an exact
// match with an approved body in board coordinates before retaining a package.
static std::string thermal(const ThermalSource& source, int conductivity,
                           const std::map<std::string, Polygon>& parts,
                           const std::vector<Outline>& visible) {
    require(conductivity > 0);
    EcxmlThermalHandoff handoff(source.board_bytes);
    auto model = handoff.parse_ecxml(source.ecxml);
    auto um = [](double metres) {
        const double n = metres * 1e6;
        require(n >= 0 && n <= std::numeric_limits<int>::max() && std::abs(n - std::round(n)) < 1e-6);
        return static_cast<int>(std::round(n));
    };
    const int width = um(model.pcb_length), depth = um(model.pcb_width);
    const Polygon perimeter{{0, 0}, {0, depth}, {width, depth}, {width, 0}};
    require(std::any_of(visible.begin(), visible.end(), [&](const auto& shape) {
        return shape.layer == "Edge.Cuts" && shape.points == perimeter;
    }));
    std::erase_if(model.packages, [&](const auto& device) {
        const auto part = parts.find(device.ref);
        if (part == parts.end()) return true;
        const double x = device.x - model.pcb_x, y = device.y - model.pcb_y;
        const int x0 = um(x), y0 = um(y), x1 = um(x + device.w), y1 = um(y + device.l);
        const Polygon body{{x0, y0}, {x0, y1}, {x1, y1}, {x1, y0}};
        require(part->second == body);
        return std::none_of(visible.begin(), visible.end(), [&](const auto& shape) {
            return shape.layer == "Body" && shape.points == body && shape.height == um(device.h);
        });
    });
    std::sort(model.packages.begin(), model.packages.end(), [](const auto& a, const auto& b) {
        return a.ref < b.ref;
    });
    size_t number = 0;
    for (auto& device : model.packages) {
        device.ref = "P" + std::to_string(++number);
        device.zone = "Public";
        device.branches.clear();
        device.pads.clear();
        device.sink.reset();
    }
    const auto board = EcxmlThermalHandoff::conductivity(model);
    model.layers = {{board.thickness_m, 0}};
    model.k_fr4 = model.k_cu = conductivity / 1000.0;
    auto bytes = handoff.export_ecxml(model);
    const auto check = handoff.parse_ecxml(bytes);
    require(check.layers.size() == 1 && check.packages.size() == model.packages.size());
    for (size_t i = 0; i < check.packages.size(); ++i) {
        const auto& a = check.packages[i];
        const auto& b = model.packages[i];
        require(a.ref == b.ref && a.zone == b.zone && a.branches.empty() && a.pads.empty() && !a.sink &&
                a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w && a.l == b.l && a.h == b.h);
    }
    return bytes;
}

Package render(const Design& design, const Profile& policy, const Manifest& m, bool jobset) {
    require(policy.recipient >= Recipient::FabHouse && policy.recipient <= Recipient::Custom);
    require(policy.public_conductivity_mw_per_mk >= 0);
    require(!policy.formats.empty() && !policy.black_box_groups.contains(""));
    require(policy.formats != std::set{Format::Json});
    if (policy.copper.empty() && policy.mechanical.empty())
        require(policy.formats.contains(Format::Bom) && std::all_of(policy.formats.begin(), policy.formats.end(),
            [](Format f) { return f == Format::Bom || f == Format::Json; }));
    for (const auto* layers : {&policy.copper, &policy.mechanical})
        for (const auto& layer : *layers) {
            identifier(layer);
            require(layer != "Keepout" && !(policy.copper.contains(layer) && policy.mechanical.contains(layer)));
        }

    Package result;
    auto& deny = result.forbidden;
    for (const auto* list : {&m.forbidden, &m.secret_nets, &m.restricted_layers, &m.secret_bom,
                             &policy.black_box_groups})
        for (const auto& token : *list) deny.insert(token);
    auto normalized = [](const auto& values) {
        std::set<std::string> keys;
        for (const auto& value : values) keys.insert(normalized_token(value));
        return keys;
    };
    const auto restricted_layers = normalized(m.restricted_layers);
    const auto secret_nets = normalized(m.secret_nets);
    const auto secret_bom = normalized(m.secret_bom);
    const auto groups = normalized(policy.black_box_groups);
    require(!groups.contains("") && groups.size() == policy.black_box_groups.size());
    std::set<Polygon> hidden;
    for (const auto& p : m.secret_polygons) hidden.insert(ring(p));
    std::map<std::string, Envelope> boxes;
    auto include_group = [&](const std::string& name, const Polygon& outline) {
        const auto key = normalized_token(name);
        if (groups.contains(key) && !outline.empty()) boxes[key].include(outline);
    };
    for (const auto& f : design.features) include_group(f.group, f.outline);
    for (const auto& part : design.parts) include_group(part.group, part.body);
    std::vector<Polygon> regions;
    std::set<std::string> nets;
    std::vector<Outline> visible;
    for (const auto& region : policy.black_boxes) {
        const auto& mask = regions.emplace_back(ring(region));
        Envelope box;
        box.include(mask);
        visible.push_back({"Keepout", {}, box.keepout()});
    }
    for (const auto& group : groups) {
        require(boxes.contains(group));
        const auto bounds = boxes.at(group).keepout();
        visible.push_back({"Keepout", {}, bounds});
        if (jobset) regions.push_back(bounds);
    }
    auto masked = [&](const Polygon& shape, bool perimeter = false) {
        return std::any_of(regions.begin(), regions.end(), [&](const auto& region) {
            return overlaps(shape, region, perimeter);
        });
    };
    for (const auto& f : design.features) {
        require(!f.layer.empty() && f.height_um >= 0);
        const auto shape = ring(f.outline);
        const bool grouped = groups.contains(normalized_token(f.group));
        // The board perimeter can surround a mask. Its edges must stay outside.
        const bool boxed = grouped || masked(shape, !f.copper && f.layer == "Edge.Cuts");
        const auto& allowed = f.copper ? policy.copper : policy.mechanical;
        const bool restricted = restricted_layers.contains(normalized_token(f.layer)) || !allowed.contains(f.layer);
        if (restricted) result.excluded_layers.insert(f.layer);
        if ((policy.anonymize || boxed || restricted) && !f.net.empty()) deny.insert(f.net);
        if (boxed) {
            hidden.insert(shape);
        } else if (!restricted) {
            std::string net;
            if (f.copper && policy.formats.contains(Format::Ipc2581) && !f.net.empty()) {
                net = f.net;
                if (policy.anonymize || secret_nets.contains(normalized_token(net))) nets.insert(net);
                else identifier(net);
            }
            visible.push_back({f.layer, net, shape, f.height_um});
        }
    }

    std::map<std::string, std::pair<std::string, std::string>> bom;
    std::set<std::string> refs;
    std::map<std::string, Polygon> public_bodies;
    for (const auto& part : design.parts) {
        const bool grouped = groups.contains(normalized_token(part.group));
        const bool export_bom = policy.formats.contains(Format::Bom);
        require(grouped || !export_bom || regions.empty() || !part.body.empty());
        const auto body = part.body.empty() ? Polygon{} : ring(part.body);
        const bool boxed = grouped || (!body.empty() && masked(body));
        if (boxed && !body.empty()) hidden.insert(body);
        if (!part.ref.empty()) require(refs.insert(part.ref).second);
        if (!boxed && !body.empty()) public_bodies.emplace(part.ref, body);
        if (boxed && !part.ref.empty()) deny.insert(part.ref);
        for (const auto* field : {&part.unit_cost, &part.distributor, &part.internal_notes})
            if (!field->empty()) deny.insert(*field);
        auto field = [&](const std::string& text, bool allowed) -> std::string {
            if (text.empty()) return {};
            if (boxed || !export_bom || !allowed || secret_bom.contains(normalized_token(text))) {
                deny.insert(text);
                return {};
            }
            identifier(text);
            return text;
        };
        auto mpn = field(part.mpn, policy.allow_public_mpn && !part.restricted_mpn);
        auto value = field(part.value, policy.allow_public_value && !part.restricted_value);
        if (boxed || !export_bom) continue;
        identifier(part.ref);
        bom.emplace(part.ref, std::pair{mpn, value});
    }
    size_t index = 0;
    for (const auto& net : nets) {
        const auto digits = std::to_string(++index);
        result.local.aliases[net] = "NET_" + std::string(4 - std::min<size_t>(4, digits.size()), '0') + digits;
    }
    for (auto& shape : visible) {
        require(!hidden.contains(shape.points));
        result.approved.insert(shape.points);
        if (shape.height) result.elevated.insert(shape.points);
        if (nets.contains(shape.net)) shape.net = result.local.aliases.at(shape.net);
        else if (!shape.net.empty())
            for (const auto& alias : result.local.aliases)
                require(normalized_token(alias.second) != normalized_token(shape.net));
    }
    std::sort(visible.begin(), visible.end());

    auto& files = result.files;
    for (auto format : policy.formats) {
        switch (format) {
            case Format::Step: files["outline.step"] = step(visible); break;
            case Format::Idx: files["outline.idx"] = jobset ? baseline(visible) : xml("IDX", visible, false); break;
            case Format::Ecxml:
                files["thermal.ecxml"] = design.thermal
                    ? thermal(*design.thermal, policy.public_conductivity_mw_per_mk, public_bodies, visible)
                    : xml("ECXML", visible, false);
                break;
            case Format::Ipc2581:
                files["board.xml"] = jobset ? ipc2581(visible, policy) : xml("IPC-2581", visible, true);
                break;
            case Format::Bom: {
                auto& csv = files["bom.csv"];
                csv = policy.allow_public_value ? "reference,mpn,value\n" : "reference,mpn\n";
                for (const auto& [ref, fields] : bom) {
                    csv += ref + "," + fields.first;
                    if (policy.allow_public_value) csv += "," + fields.second;
                    csv += "\n";
                }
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

}  // namespace internal

Artifacts release(const Design& design, const Profile& policy, const Manifest& m, PrivateLedger* local) {
    auto result = internal::render(design, policy, m, false);
    internal::require(result.clean(result.files));
    if (local) *local = std::move(result.local);
    return std::move(result.files);
}

bool verify(const Artifacts& files, const Design& design, const Profile& policy, const Manifest& m) {
    try {
        const auto expected = internal::render(design, policy, m, false);
        return expected.clean(files);
    } catch (const std::invalid_argument&) {
        return false;
    }
}

}  // namespace kr::disclosure
