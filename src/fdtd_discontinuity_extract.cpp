// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fdtd_discontinuity_extract.hpp"

#include "kr/dsn_reader.hpp"
#include "kr/fdtd_materials.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

void require(bool ok, const std::string& message) {
    if (!ok) throw std::invalid_argument(message);
}

std::size_t node(const std::vector<double>& axis, double value) {
    // Allow roundoff in the conversion from mm, never snap to a nearby trace.
    const auto it = std::lower_bound(axis.begin(), axis.end(), value - 1e-6);
    require(it != axis.end() && std::abs(*it - value) <= 1e-6, "Launch coordinate is off the mesh");
    return static_cast<std::size_t>(it - axis.begin());
}

FdtdTerminal terminal(const FieldMesh& m, const std::string& net, const std::string& layer) {
    const auto it = std::find_if(m.layers.begin(), m.layers.end(), [&](const auto& l) {
        return !l.epsilon_r && l.name == layer;
    });
    require(it != m.layers.end(), "Missing copper layer " + layer);
    const auto id = std::find(m.conductors.begin(), m.conductors.end(), net);
    require(id != m.conductors.end(), "Missing launch net " + net);
    return {static_cast<std::size_t>(id - m.conductors.begin()), node(m.z, std::midpoint(it->top, it->bottom))};
}

FdtdNetworkPort launch(const FieldMesh& m, const FdtdLaunch& l, const FdtdSweep& sweep) {
    const bool x = l.direction == FdtdDirection::positive_x || l.direction == FdtdDirection::negative_x;
    auto signal = terminal(m, l.signal_net, l.signal_layer);
    auto ground = terminal(m, l.return_net, l.return_layer);
    // The gap integrator uses increasing z. Reverse the wave polarity for a bottom launch.
    const bool reverse = signal.z > ground.z;
    if (reverse) std::swap(signal, ground);
    FdtdPort port{signal, ground, l.direction, node(x ? m.x : m.y, l.plane_um), {}, l.z0, {},
                  sweep.band, sweep.hz, sweep.pulse_sigma_hz};
    for (double t : l.strips_um) port.strips.push_back(node(x ? m.y : m.x, t));
    return {std::move(port), reverse ? -1 : 1};
}

std::string quote(std::string_view value) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << '"';
    for (unsigned char c : value) {
        if (c < 32) out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << unsigned(c);
        else {
            if (c == '"' || c == '\\') out << '\\';
            out << c;
        }
    }
    out << '"';
    return out.str();
}

std::string describe(const FieldMesh& m, const FdtdRegion& region, const FdtdSweep& sweep,
                     const FdtdProfile& profile, double db_error) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(17) << R"({"mesh":)" << m.to_json()
        << R"(,"feed":)" << quote(region.mesh.feed) << R"(,"pitch_um":)" << region.mesh.pitch
        << R"(,"refine":)" << (region.mesh.refine ? "true" : "false") << R"(,"air_um":)" << region.mesh.air
        << R"(,"stackup_confirmed":true,"boundary_um":[)" << m.x.front() << ',' << m.y.front() << ','
        << m.z.front() << ',' << m.x.back() << ',' << m.y.back() << ',' << m.z.back()
        << R"(],"board_z_um":[)" << region.top_um << ',' << region.bottom_um
        << R"(],"steps":)" << sweep.steps << R"(,"dt_s":)" << 0.95 * m.dt
        << R"(,"cpml_cells":)" << sweep.cpml << R"(,"band_hz":[)" << sweep.band.low_hz << ',' << sweep.band.high_hz
        << R"(],"pulse_sigma_hz":)" << (sweep.pulse_sigma_hz ? sweep.pulse_sigma_hz :
                                         (sweep.band.high_hz - sweep.band.low_hz) / 2)
        << R"(,"loss":")";
    if (sweep.band.model == FdtdLoss::djordjevic_sarkar) {
        const auto& b = sweep.band;
        out << R"(djordjevic_sarkar","poles":)" << b.poles << R"(,"reference_hz":)"
            << (b.reference_hz ? b.reference_hz : std::midpoint(b.low_hz, b.high_hz));
    } else out << (sweep.band.model == FdtdLoss::debye ? "debye\"" : "conductivity\"");
    out << R"(,"backend":")" << (profile.backend == FdtdBackend::reference ? "reference" :
                                  profile.backend == FdtdBackend::planes ? "planes" :
                                  profile.backend == FdtdBackend::metal ? "metal" : "vulkan")
        << R"(","device":)" << quote(profile.device.name) << R"(,"driver":)" << quote(profile.device.driver)
        << R"(,"disable_gpu":)" << (sweep.disable_gpu ? "true" : "false");
    if (profile.backend == FdtdBackend::vulkan)
        out << R"(,"cpu_max_error_db":)" << db_error << R"(,"exclusive_timing_verified":false)";
    out << R"(,"exclusions":[)";
    if (!sweep.options.materials || sweep.options.materials->surfaces.empty())
        out << R"("PEC excludes skin effect and roughness",)";
    out << R"("No openEMS comparison"],"launches":[)";
    for (const auto& l : region.launches) {
        if (&l != &region.launches.front()) out << ',';
        out << R"({"signal":[)" << quote(l.signal_net) << ',' << quote(l.signal_layer)
            << R"(],"return":[)" << quote(l.return_net) << ',' << quote(l.return_layer)
            << R"(],"plane_um":)" << l.plane_um << R"(,"strips_um":[)";
        for (std::size_t i = 0; i < l.strips_um.size(); ++i) out << (i ? "," : "") << l.strips_um[i];
        out << "]}";
    }
    out << "]}";
    return out.str();
}

using Json = detail::JsonValue;
using Kind = Json::Kind;

const Json& field(const Json& obj, const std::string& key, Kind kind) {
    const auto it = obj.obj_val.find(key);
    require(it != obj.obj_val.end() && it->second.kind == kind, "Missing or invalid field " + key);
    return it->second;
}

std::string string_value(const Json& obj, const std::string& key) {
    return field(obj, key, Kind::String).str_val;
}

double number(const Json& obj, const std::string& key) {
    return field(obj, key, Kind::Number).num_val;
}

std::size_t count(const Json& obj, const std::string& key) {
    const auto& n = field(obj, key, Kind::Number);
    require(n.is_int && n.int_val > 0 && n.int_val <= 10000000, "Invalid count " + key);
    return static_cast<std::size_t>(n.int_val);
}

std::vector<double> numbers(const Json& obj, const std::string& key) {
    std::vector<double> values;
    for (const auto& v : field(obj, key, Kind::Array).arr_val) {
        require(v.kind == Kind::Number, "Expected numbers in " + key);
        values.push_back(v.num_val);
    }
    return values;
}

FdtdRegion read_region(const Json& obj) {
    FdtdRegion r;
    r.stackup_confirmed = field(obj, "stackup_confirmed", Kind::Bool).bool_val;
    const auto b = numbers(obj, "box_um");
    require(b.size() == 6, "Specify six coordinates for box_um");
    r.mesh.crop = Box{b[0], b[1], b[3], b[4]};
    r.top_um = b[2];
    r.bottom_um = b[5];
    r.mesh.feed = string_value(obj, "feed");
    r.mesh.refill_source = string_value(obj, "refill_source");
    r.mesh.pitch = number(obj, "pitch_um");
    r.mesh.fine_pitch = std::min(r.mesh.pitch, r.mesh.fine_pitch);
    r.mesh.refine = field(obj, "refine", Kind::Bool).bool_val;
    r.mesh.air = number(obj, "air_um");
    for (const auto& p : field(obj, "launches", Kind::Array).arr_val) {
        const auto d = string_value(p, "direction");
        require(d == "+x" || d == "-x" || d == "+y" || d == "-y", "Invalid launch direction");
        r.launches.push_back({string_value(p, "signal_net"), string_value(p, "signal_layer"),
                              string_value(p, "return_net"), string_value(p, "return_layer"),
                              d == "+x" ? FdtdDirection::positive_x : d == "-x" ? FdtdDirection::negative_x :
                              d == "+y" ? FdtdDirection::positive_y : FdtdDirection::negative_y,
                              number(p, "plane_um"), numbers(p, "strips_um"), number(p, "z0")});
    }
    return r;
}
}  // namespace

FdtdExtraction extract_fdtd_discontinuity(std::string_view board, const FdtdRegion& region, const FdtdSweep& sweep) {
    require(region.stackup_confirmed, "Confirm the board stackup");
    require(region.mesh.crop && region.top_um == 0 && region.bottom_um > 0, "Specify the full stack in the 3D box");
    require(region.launches.size() >= 2, "Specify at least two launches");
    auto request = region.mesh;
    request.returns.clear();
    for (const auto& p : region.launches) {
        require(!p.signal_net.empty() && !p.signal_layer.empty(), "Missing signal terminal");
        require(!p.return_net.empty() && !p.return_layer.empty(), "Missing return terminal");
        require(p.signal_net != p.return_net, "Signal and return must differ");
        if (std::find(request.returns.begin(), request.returns.end(), p.return_net) == request.returns.end())
            request.returns.push_back(p.return_net);
    }
    require(sweep.cpml && sweep.steps && sweep.steps <= request.max_steps, "Invalid step count or CPML depth");
    auto m = make_field_mesh(board, request);
    require(m.pass, m.refusal);
    require(std::abs(m.layers.back().bottom - region.bottom_um) <= 1e-6, "Box does not match stackup thickness");
    require(m.conductor_nets.at(m.terminals.front().conductor) == region.launches.front().signal_net,
            "Feed and first signal disagree");
    for (const auto* axis : {&m.x, &m.y, &m.z}) {
        require(sweep.cpml < axis->size() / 2 && (*axis)[sweep.cpml] < axis->front() + request.air &&
                (*axis)[axis->size() - 1 - sweep.cpml] > axis->back() - request.air,
                "Leave air between the absorber and the board");
    }
    // The contact test ran on individual shapes. A launch can touch both a
    // track and a pad on the same net. Keep the actual copper cells unchanged.
    m.conductors.clear();
    std::map<std::string, std::size_t> ids;
    std::vector<std::size_t> remap;
    for (const auto& net : m.conductor_nets) {
        const auto [it, added] = ids.emplace(net, ids.size());
        if (added) m.conductors.push_back(net);
        remap.push_back(it->second);
    }
    for (auto& cell : m.copper) cell.conductor = remap[cell.conductor];
    for (auto& cell : m.terminals) cell.conductor = remap[cell.conductor];
    m.conductor_nets = m.conductors;
    std::vector<FdtdNetworkPort> ports;
    for (const auto& p : region.launches) ports.push_back(launch(m, p, sweep));
    // Replace the mesh preview duration with the actual step count and trace budget.
    require(sweep.steps <= request.max_output_bytes / (2 * sizeof(double)) / ports.size(),
            "Port history exceeds the output limit");
    m.steps = sweep.steps;
    m.output_bytes = sweep.steps * ports.size() * 2 * sizeof(double);
    FdtdRequest run;
    run.steps = run.step_limit = sweep.steps;
    run.workers = sweep.workers;
    run.cpml.fill(sweep.cpml);
    auto options = sweep.options;
    if (sweep.disable_gpu && options.backend != FdtdBackend::planes) options.backend = FdtdBackend::reference;
    FdtdProfile profile;
    auto network = solve_fdtd_multiport(m, run, ports, sweep.isolation_floor, options, profile);
    double error = 0;
    if (options.backend == FdtdBackend::vulkan) {
        const auto cpu = solve_fdtd_multiport(m, run, ports, sweep.isolation_floor);
        for (std::size_t k = 0; k < network.bins.size(); ++k) {
            const auto& a = cpu.bins[k];
            const auto& b = network.bins[k];
            for (std::size_t i = 0; i < ports.size(); ++i) {
                for (std::size_t j = 0; j < ports.size(); ++j) {
                    const auto x = std::abs(a.s[i][j]), y = std::abs(b.s[i][j]);
                    if (x < a.isolation_floor && y < b.isolation_floor) continue;
                    error = std::max(error, std::abs(20 * std::log10(x / y)));
                }
            }
        }
        require(error <= 0.5, "Vulkan and CPU magnitudes differ by more than 0.5 dB");
    }
    return {std::move(network), describe(m, region, sweep, profile, error)};
}

void FdtdExtraction::write_snp(const std::filesystem::path& path, const FdtdExtraction& straight) const {
    const auto& ref = straight.network;
    require(network.ports.size() >= 2 && network.ports.size() == ref.ports.size() &&
            network.bins.size() == ref.bins.size(), "Control port or bin count differs");
    for (std::size_t i = 0; i < network.ports.size(); ++i) {
        require(network.ports[i].gap.z0 == ref.ports[i].gap.z0, "Control impedance differs");
        require(network.ports[i].gap.band == ref.ports[i].gap.band, "Control loss band differs");
    }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    const bool broadband = network.ports.front().gap.band.model == FdtdLoss::djordjevic_sarkar;
    out << std::setprecision(17) << R"({"sigma_limit":)" << (broadband ? "1.001" : "1.01")
        << R"(,"dut":)" << provenance
        << R"(,"straight":)" << straight.provenance << R"(,"straight_network":)" << ref.json()
        << R"(,"comparison":[)";
    for (std::size_t k = 0; k < network.bins.size(); ++k) {
        const auto& a = network.bins[k];
        const auto& b = ref.bins[k];
        require(a.hz == b.hz && a.s.size() == network.ports.size(), "Control frequency or matrix differs");
        check_fdtd_scattering(a);
        if (k) out << ',';
        out << R"({"hz":)" << a.hz << R"(,"s11_abs":)" << std::abs(a.s[0][0])
            << R"(,"straight_s11_abs":)" << std::abs(b.s[0][0]) << R"(,"s21_abs":)" << std::abs(a.s[1][0])
            << R"(,"straight_s21_abs":)" << std::abs(b.s[1][0]) << '}';
    }
    out << "]}";
    network.write_snp(path, out.str());
}

void fdtd_extract_files(const std::string& board, const std::string& spec, const std::filesystem::path& output) {
    Json obj;
    std::string error;
    if (!detail::StrictJsonParser(read_file(spec)).parse(obj, error)) throw std::invalid_argument(error);
    FdtdSweep sweep;
    const auto model = string_value(obj, "loss");
    require(model == "debye" || model == "conductivity" || model == "djordjevic_sarkar",
            "Invalid dielectric model");
    sweep.hz = numbers(obj, "hz");
    require(sweep.hz.size() >= 2, "Specify the sweep endpoints");
    sweep.band = {sweep.hz.front(), sweep.hz.back(), model == "debye" ? FdtdLoss::debye : FdtdLoss::conductivity};
    if (model == "djordjevic_sarkar") {
        sweep.band.model = FdtdLoss::djordjevic_sarkar;
        if (obj.obj_val.contains("reference_hz")) sweep.band.reference_hz = number(obj, "reference_hz");
        if (obj.obj_val.contains("poles")) sweep.band.poles = static_cast<unsigned>(count(obj, "poles"));
        fdtd_permittivity({"", "", 0, 0, 1, 0}, sweep.band, sweep.band.low_hz);
    }
    sweep.pulse_sigma_hz = number(obj, "pulse_sigma_hz");
    sweep.isolation_floor = number(obj, "isolation_floor");
    sweep.steps = count(obj, "steps");
    sweep.cpml = count(obj, "cpml");
    const auto backend = string_value(obj, "backend");
    require(backend == "reference" || backend == "planes" || backend == "vulkan" || backend == "metal",
            "Invalid FDTD backend");
    sweep.options.backend = backend == "planes" ? FdtdBackend::planes :
                            backend == "metal" ? FdtdBackend::metal :
                            backend == "vulkan" ? FdtdBackend::vulkan : FdtdBackend::reference;
    sweep.disable_gpu = field(obj, "disable_gpu", Kind::Bool).bool_val;
    const auto dut = read_region(field(obj, "dut", Kind::Object));
    const auto control = read_region(field(obj, "straight", Kind::Object));
    const auto path = std::filesystem::path(spec).parent_path() / string_value(obj, "straight_board");
    auto companion = output;
    require(!std::filesystem::exists(output) && !std::filesystem::exists(companion.replace_extension(".json")),
            "Select new Touchstone and JSON paths");
    const auto a = extract_fdtd_discontinuity(read_file(board), dut, sweep);
    const auto b = extract_fdtd_discontinuity(read_file(path.string()), control, sweep);
    a.write_snp(output, b);
}

}  // namespace kr
