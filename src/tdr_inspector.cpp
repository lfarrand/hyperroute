// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/cascaded_tdr_correlator.hpp"
#include "kr/stackup_dispersion.hpp"
#include "kr/xsignal.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
namespace fs = std::filesystem;
using namespace rule_json;
using Step = XSignalStep::Kind;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

std::string read_local(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream bytes;
    require(in && (bytes << in.rdbuf()) && !in.bad(), "Cannot read TDR input " + file.string());
    return bytes.str();
}

double number(const Value& v, const char* key) {
    return get(v, key, Kind::Number).num_val;
}

TdrEdge read_edge(const Value& root) {
    const auto& shape = text(root, "shape");
    const auto& levels = text(root, "levels");
    const double rise = number(root, "rise_ps");
    require(shape == "gaussian" || shape == "raised_cosine", "Invalid TDR edge shape");
    require(levels == "10-90" || levels == "20-80", "Invalid TDR edge levels");
    require(rise > 0, "The TDR rise time must be positive");
    return {shape == "gaussian" ? TdrEdge::Shape::Gaussian : TdrEdge::Shape::RaisedCosine,
            levels == "10-90" ? TdrEdge::Levels::TenNinety : TdrEdge::Levels::TwentyEighty, rise};
}

TdrPoint point(Vec2 p, const std::string& layer, const std::string& uuid) {
    require(!uuid.empty(), "Missing PCB UUID");
    return {p.x / 1000, p.y / 1000, layer, uuid};
}

const XSignalMeasurement& signal(const XSignalAuditReport& audit, const std::string& name) {
    const auto it = std::find_if(audit.xsignals.begin(), audit.xsignals.end(),
                                 [&](const auto& x) { return x.name == name; });
    require(it != audit.xsignals.end() && it->connected && !it->ambiguous_branch &&
            !it->polarity_swapped && !it->path.empty(), "No unique routed xSignal for " + name);
    return *it;
}

// Use the slope of phase at the edge bandwidth. The stack solver returns phase delay.
StackupEstimate line_model(const ImpedanceSynthesizer& solver, StackupTrace q) {
    const double f = q.frequency_hz;
    auto estimate = solver.solve(q);
    auto phase = [&](double ratio) {
        q.frequency_hz = f * ratio;
        return ratio * solver.solve(q).delay.ps_per_mm;
    };
    estimate.delay.ps_per_mm = (phase(1.001) - phase(.999)) / .002;
    return estimate;
}

TdrRoute decompose(const KiCadPcb& pcb, const XSignalMeasurement& x, const XSignalMeasurement* mate,
                   const Value& root, const fs::path& dir, TdrEdge edge, std::vector<TdrTrace>& traces) {
    auto stack = StackupModel::from_kicad_pcb(pcb.raw_text);
    require(stack.regions.size() == 1, "Select a board with one TDR stack region");
    auto& [region, model] = *stack.regions.begin();
    for (const auto& plane : get(root, "planes", Kind::Array).arr_val) {
        auto it = std::find_if(model.foils.begin(), model.foils.end(),
                               [&](const auto& f) { return f.layer == text(plane); });
        require(it != model.foils.end(), "Unknown TDR reference plane");
        it->reference_plane = true;
    }
    // Plain KiCad stacks carry Dk and Df without the measurement frequency.
    for (auto& entry : stack.library.materials) {
        if (entry.second.reference_hz == 0)
            entry.second.reference_hz = number(root, "material_reference_hz");
    }
    ImpedanceSynthesizer solver(stack);
    TdrRoute route{{}, {}, number(root, "reference_ohm"), number(root, "load_ohm"),
                   number(root, "velocity_uncertainty_fraction")};
    require(*route.velocity_uncertainty_fraction > 0 && *route.velocity_uncertainty_fraction < 1,
            "Supply a positive velocity uncertainty fraction below one");
    std::map<std::string, const Value*> blocks;
    if (root.obj_val.contains("blocks")) {
        for (const auto& block : get(root, "blocks", Kind::Array).arr_val) {
            fields(block, {"uuid", "shunt_pf", "series_nh", "open_stub_ps", "fixture", "offset_mm", "slot_mm"});
            require(blocks.emplace(text(block, "uuid"), &block).second, "Duplicate TDR block");
        }
    }
    // A via can span several gaps. Apply its lumped block once, at the entry face.
    double echo_ps = 0;
    auto append = [&](TdrSection s) {
        echo_ps += 2 * s.length_mm * s.ps_mm;
        auto entry = blocks.extract(s.start.object_uuid);
        if (entry) {
            const auto& b = *entry.mapped();
            if (b.obj_val.contains("offset_mm")) {
                double offset = number(b, "offset_mm");
                if (b.obj_val.contains("slot_mm")) {
                    const double span = number(b, "slot_mm");
                    require(span > 0 && offset >= 0 && offset + span <= s.length_mm && number(b, "series_nh") > 0,
                            "A plane slot requires a valid span and a positive series inductance");
                    // Place the lumped return-path inductance at the center of the crossing.
                    if (s.trace_end) traces.back().slot = {{offset / s.length_mm, (offset + span) / s.length_mm}};
                    offset += span / 2;
                }
                require(s.trace_end && offset > 0 && offset < s.length_mm, "Invalid TDR trace offset");
                const double part = offset / s.length_mm;
                auto& before = route.sections.emplace_back(s);
                before.length_mm = offset;
                before.attenuation_db *= part;
                s.length_mm -= offset;
                s.attenuation_db -= before.attenuation_db;
                s.start.x_mm = std::lerp(s.start.x_mm, s.trace_end->x_mm, part);
                s.start.y_mm = std::lerp(s.start.y_mm, s.trace_end->y_mm, part);
                before.trace_end = s.start;
            } else {
                require(!b.obj_val.contains("slot_mm"), "Supply the start offset of the plane slot");
            }
            if (b.obj_val.contains("shunt_pf")) s.shunt_pf = number(b, "shunt_pf");
            if (b.obj_val.contains("series_nh")) s.series_nh = number(b, "series_nh");
            if (b.obj_val.contains("open_stub_ps")) s.open_stub_ps = number(b, "open_stub_ps");
            if (b.obj_val.contains("fixture")) {
                const fs::path file = dir / text(b, "fixture");
                require(file.extension() == (mate ? ".s4p" : ".s2p"), "Incorrect TDR fixture port count");
                s.fixture = tdr_fixture(read_local(file), mate != nullptr, route.reference_ohm);
            }
        }
        route.sections.push_back(std::move(s));
    };
    const double rise = edge.rise_ps * (edge.levels == TdrEdge::Levels::TwentyEighty ? 1.52 : 1.);
    auto pad = [&](const std::string& id, const std::string& layer, double tau) {
        const auto* p = pcb.find_pad_by_uuid(id);
        require(p != nullptr, "Missing TDR pad UUID");
        append({point(p->position_um, layer, id), 0, tau, route.reference_ohm});
    };
    for (std::size_t i = 0; i < x.path.size(); ++i) {
        const auto& a = x.path[i];
        if (mate) {
            const auto& b = mate->path[i];
            require(a.kind == b.kind && a.layer == b.layer && a.to_layer == b.to_layer &&
                    std::abs(a.delay_ps - b.delay_ps) < .01, "Asymmetric differential TDR path");
        }
        if (a.kind == Step::Bridge) {
            require(i && i + 1 < x.path.size() && route.sections.back().start.object_uuid == a.from_pad_uuid,
                    "Missing TDR bridge pad");
            route.sections.back().component_ps = a.delay_ps;
            echo_ps += 2 * a.delay_ps;
            continue;
        }
        const auto start = point(a.from_um, a.layer, a.uuid);
        TdrSection s{start, a.length_mm, a.delay_ps / a.length_mm, route.reference_ohm};
        if (a.kind == Step::Trace) {
            StackupTrace q;
            q.region = region;
            q.layer = a.layer;
            q.width_um = a.width_um;
            q.frequency_hz = .35e12 / rise;
            if (a.layer != model.foils.front().layer && a.layer != model.foils.back().layer)
                q.geometry = LineGeometry::AsymmetricStripline;
            if (mate) {
                const auto& b = mate->path[i];
                const Vec2 delta = b.from_um - a.from_um;
                require(a.width_um == b.width_um && norm((b.to_um - a.to_um) - delta) < .01 &&
                        std::abs(dot(delta, a.to_um - a.from_um)) < .01 * a.length_mm * 1000,
                        "The differential tracks must be parallel and aligned");
                q.differential = true;
                q.spacing_um = norm(delta) - a.width_um;
            }
            s = tdr_trace(start, a.length_mm, line_model(solver, q));
            s.trace_end = point(a.to_um, a.layer, a.uuid);
            traces.push_back({start, *s.trace_end, q.width_um, q.spacing_um,
                              echo_ps, echo_ps + 2 * a.length_mm * s.ps_mm});
        }
        if (!i || x.path[i - 1].kind == Step::Bridge) pad(a.from_pad_uuid, a.layer, s.ps_mm);
        const double tau = s.ps_mm;
        append(std::move(s));
        if (!a.to_pad_uuid.empty()) pad(a.to_pad_uuid, a.to_layer, tau);
    }
    require(!x.path.back().to_pad_uuid.empty(), "Missing TDR load pad");
    require(blocks.empty(), "A TDR block is outside the selected path");
    route.end = route.sections.back().start;
    return route;
}
} // namespace

TdrInspector inspect_tdr(const KiCadPcb& pcb, const fs::path& request, const fs::path& xsignals) {
    const auto root = rule_json::parse(read_local(request),
        {"schema_version", "name", "shape", "levels", "rise_ps", "reference_ohm", "load_ohm",
         "velocity_uncertainty_fraction", "material_reference_hz", "planes", "blocks", "capture", "plane_offset_ps"});
    const auto edge = read_edge(root);
    XSignalConfig config;
    std::vector<std::string> errors;
    if (!xsignals.empty() && !parse_xsignal_config_json(read_local(xsignals), config, errors))
        throw std::invalid_argument(errors.empty() ? "Invalid xSignal data" : errors.front());
    XSignalAuditOptions options;
    options.discoveries = config.discoveries;
    options.retain_path = true;
    const auto audit = audit_xsignals(pcb, config.xsignals, config.groups, options);
    const auto& x = signal(audit, text(root, "name"));
    const XSignalMeasurement* mate = nullptr;
    if (x.polarity != XSignalPolarity::SingleEnded) {
        for (const auto& pair : audit.diff_pairs) {
            if (pair.positive_xsignal == x.name) mate = &signal(audit, pair.negative_xsignal);
            if (pair.negative_xsignal == x.name) mate = &signal(audit, pair.positive_xsignal);
        }
        require(mate && mate->path.size() == x.path.size(), "Missing or incompatible TDR pair");
    }
    std::vector<TdrTrace> traces;
    auto route = decompose(pcb, x, mate, root, request.parent_path(), edge, traces);
    std::optional<TdrCapture> capture;
    std::string csv;
    if (root.obj_val.contains("capture")) {
        csv = read_local(request.parent_path() / text(root, "capture"));
        capture = {csv, number(root, "plane_offset_ps")};
    } else {
        require(!root.obj_val.contains("plane_offset_ps"), "A TDR offset requires a capture");
    }
    auto profile = profile_tdr(x, route, edge, capture);
    require(profile.status == "assessed", "Invalid TDR parameters, capture, time window or fixture bandwidth");
    // The transform also contains a tail beyond the load. Do not assign those samples to board features.
    while (!profile.samples.empty() && !profile.samples.back().location) profile.samples.pop_back();
    auto nets = x.net_names;
    if (mate) nets.insert(nets.end(), mate->net_names.begin(), mate->net_names.end());
    return {x.name, mate != nullptr, route.reference_ohm, *route.velocity_uncertainty_fraction,
            capture ? capture->plane_offset_ps : 0, std::move(profile), std::move(traces), std::move(nets)};
}

std::string tdr_json(const TdrInspector& view) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    const auto& e = view.profile.edge;
    const auto quoted = [](const std::string& value) {
        require(std::none_of(value.begin(), value.end(), [](unsigned char ch) { return ch < 32; }),
                "Control character in TDR identifier");
        return std::quoted(value);
    };
    out << std::setprecision(15) << std::boolalpha
        << R"({"schema_version":1,"name":)" << quoted(view.name)
        << R"(,"differential":)" << view.differential << R"(,"reference_ohm":)" << view.reference_ohm
        << R"(,"shape":")" << (e.shape == TdrEdge::Shape::Gaussian ? "gaussian" : "raised_cosine")
        << R"(","levels":")" << (e.levels == TdrEdge::Levels::TenNinety ? "10-90" : "20-80")
        << R"(","rise_ps":)" << e.rise_ps << R"(,"rise_10_90_ps":)" << view.profile.rise_10_90_ps
        << R"(,"velocity_uncertainty_fraction":)" << view.velocity_uncertainty_fraction
        << R"(,"plane_offset_ps":)" << view.plane_offset_ps << R"(,"samples":[)";
    for (const auto& s : view.profile.samples) {
        const auto& loc = s.location.value();
        const auto& p = loc.point;
        if (&s != &view.profile.samples.front()) out << ',';
        out << R"({"time_ps":)" << s.time_ps << R"(,"synthetic_ohm":)" << s.synthetic_ohm
            << R"(,"measured_ohm":)";
        if (s.measured_ohm) out << *s.measured_ohm;
        else out << "null";
        out << R"(,"distance_mm":)" << loc.distance_mm << R"(,"resolution_mm":)" << loc.resolution_mm
            << R"(,"velocity_error_mm":)" << loc.velocity_error_mm
            << R"(,"x_mm":)" << p.x_mm << R"(,"y_mm":)" << p.y_mm
            << R"(,"layer":)" << quoted(p.layer) << R"(,"object_uuid":)" << quoted(p.object_uuid) << '}';
    }
    out << "]}\n";
    return out.str();
}
} // namespace kr
