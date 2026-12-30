// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ecxml_thermal_cfd.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace kr {
namespace {

using Exchange = EcxmlThermalHandoff;
using Model = Exchange::Model;
using Package = Exchange::Package;
constexpr std::size_t max_bytes = 2 * 1024 * 1024;
constexpr std::size_t max_parts = 32;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

bool positive(double x) { return x > 0 && std::isfinite(x); }
bool fraction(double x) { return x >= 0 && x <= 1; }
bool temperature(double x) { return x > -273.15 && x < 2000; }

bool identifier(std::string_view s) {
    return !s.empty() && s.size() <= 64 &&
           s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.+-") ==
               std::string_view::npos;
}

int network_size(const Package& p) {
    std::array<bool, 8> connected{true, true, true};
    int count = 3;
    require(p.branches.size() <= 32, "too many package branches");
    for (const auto& r : p.branches) {
        require(r.from >= 0 && r.from < 8 && r.to >= 0 && r.to < 8 && r.from != r.to &&
                    positive(r.kelvin_per_w), "invalid compact resistance");
        count = std::max({count, r.from + 1, r.to + 1});
    }
    for (int pass = 3; pass < count; ++pass) {
        for (const auto& r : p.branches) {
            if (connected[r.from] || connected[r.to]) connected[r.from] = connected[r.to] = true;
        }
    }
    require(std::all_of(connected.begin(), connected.begin() + count, [](bool x) { return x; }),
            "floating compact node");
    return count;
}

void validate(const Model& m) {
    const auto pcb = Exchange::conductivity(m);
    require(m.length > 2 * m.wall && m.width > 2 * m.wall && m.height > 2 * m.wall &&
                m.length <= 100 && m.width <= 100 && m.height <= 100 && positive(m.wall) &&
                positive(m.wall_k) && temperature(m.inlet_c) && temperature(m.wall_c) &&
                fraction(m.emissivity) && m.duct_k >= 0 && std::isfinite(m.duct_k),
            "invalid enclosure");
    require(positive(m.air.cp) && positive(m.air.rho) && positive(m.air.nu) && positive(m.air.k),
            "invalid fluid");
    for (auto v : {m.inlet, m.outlet}) {
        require(v.y >= m.wall && v.z >= m.wall && positive(v.width) && positive(v.height) &&
                    v.y + v.width <= m.width - m.wall && v.z + v.height <= m.height - m.wall &&
                    fraction(v.free_ratio) && v.loss_coefficient >= 0 && std::isfinite(v.loss_coefficient),
                "invalid opening");
    }
    if (!m.fan.empty()) {
        require(m.fan.size() >= 2 && m.fan.size() <= 128 && m.fan.front().flow_m3_s == 0 &&
                    m.fan.back().pressure_pa == 0, "fan curve must span shutoff to free flow");
        for (std::size_t i = 1; i < m.fan.size(); ++i) {
            require(positive(m.fan[i - 1].pressure_pa) && positive(m.fan[i].flow_m3_s) &&
                        m.fan[i].flow_m3_s > m.fan[i - 1].flow_m3_s &&
                        m.fan[i].pressure_pa <= m.fan[i - 1].pressure_pa, "invalid fan curve");
        }
    }
    const double top = m.pcb_z + pcb.thickness_m;
    require(m.pcb_loss_w >= 0 && std::isfinite(m.pcb_loss_w), "invalid board loss");
    require(m.pcb_x >= m.wall && m.pcb_y >= m.wall && m.pcb_z > m.wall &&
                positive(m.pcb_length) && positive(m.pcb_width) &&
                m.pcb_x + m.pcb_length <= m.length - m.wall &&
                m.pcb_y + m.pcb_width <= m.width - m.wall && top < m.height - m.wall &&
                !m.packages.empty() && m.packages.size() <= max_parts, "invalid populated board");
    std::set<std::string> refs;
    for (const auto& p : m.packages) {
        require(identifier(p.ref) && identifier(p.zone) && refs.insert(p.ref).second &&
                    positive(p.r_jb) && positive(p.r_jc) && p.power_w >= 0 && std::isfinite(p.power_w) &&
                    temperature(p.tj_max_c) && positive(p.w) && positive(p.l) && positive(p.h) &&
                    p.x >= m.pcb_x && p.y >= m.pcb_y && std::abs(p.z - top) < 1e-10 &&
                    p.x + p.w <= m.pcb_x + m.pcb_length && p.y + p.l <= m.pcb_y + m.pcb_width &&
                    p.pads.size() <= 8, "invalid package or loss mapping");
        network_size(p);
        double z = p.z + p.h;
        for (auto pad : p.pads) {
            require(positive(pad.thickness_m) && positive(pad.k), "invalid thermal pad");
            z += pad.thickness_m;
        }
        if (p.sink) {
            auto s = *p.sink;
            require(s.fins >= 1 && s.fins <= 16 && positive(s.fin_height) && positive(s.fin_thickness) &&
                        s.fins * s.fin_thickness < p.l && positive(s.base_thickness) && positive(s.k),
                    "invalid heatsink");
            z += s.base_thickness + s.fin_height;
        }
        require(z < m.height - m.wall, "package reaches wall");
        for (const auto& other : m.packages) {
            if (&other == &p) break;
            require(p.x >= other.x + other.w || other.x >= p.x + p.w ||
                        p.y >= other.y + other.l || other.y >= p.y + p.l, "overlapping packages");
        }
    }
}

template<class T>
T numeric(std::string_view s) {
    T value{};
    const auto end = s.data() + s.size();
    auto [ptr, error] = kr::from_chars_portable(s.data(), end, value);
    require(error == std::errc{} && ptr == end && std::isfinite(value), "invalid number");
    return value;
}

// A closed, nonrecursive grammar. Each call consumes the expected token at
// that position. No DTD, entities, CDATA, arbitrary instructions or includes.
// Processing instructions carry data outside the native geometry vocabulary.
class Xml {
    std::string_view input;
    bool instruction = false;
    int depth = 0, elements = 0;

    void space() {
        while (!input.empty() && detail::is_ascii_space(input.front())) input.remove_prefix(1);
    }
    void token(std::string_view t) {
        if (reading) {
            require(input.starts_with(t), "malformed or unsupported ECXML field");
            input.remove_prefix(t.size());
        } else {
            output += t;
        }
    }
    void line() {
        if (reading) space();
        else output.append("\n").append(2 * depth, ' ');
    }

public:
    bool reading;
    std::string output;
    explicit Xml(std::string_view data, bool read) : input(data), reading(read) {
        require(input.size() <= max_bytes, "ECXML byte limit");
        token("<?xml version=\"1.0\" encoding=\"UTF-8\"?>");
    }
    void begin(const std::string& tag) {
        line();
        require(++depth <= 12 && ++elements <= 24000, "ECXML nesting or element limit");
        instruction = tag.front() == '?';
        token("<" + tag + (instruction ? "" : ">"));
    }
    void end(const std::string& tag, bool leaf = false) {
        --depth;
        if (!leaf && !instruction) line();
        token(instruction ? "?>" : "</" + tag + ">");
        instruction = false;
    }
    template<class T>
    void field(const std::string& name, T& value) {
        if (instruction) token(" " + name + "=\"");
        else begin(name);
        if (reading) {
            const auto n = input.find(instruction ? '"' : '<');
            require(n > 0 && n <= 80, "invalid ECXML scalar length");
            const auto s = input.substr(0, n);
            if constexpr (std::is_same_v<T, std::string>) value = s;
            else value = numeric<T>(s);
            input.remove_prefix(n);
        } else if constexpr (std::is_same_v<T, std::string>) {
            output += value;
        } else {
            char buffer[64];
            auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
            output.append(buffer, result.ptr);
        }
        if (instruction) token("\"");
        else end(name, true);
    }
    template<class T>
    void fixed(const std::string& name, const T& expected) {
        auto actual = expected;
        field(name, actual);
        require(actual == expected, "inconsistent ECXML field or stale board");
    }
    void literal(const std::string& name, const std::string& expected) { fixed(name, expected); }
    bool next(const std::string& tag) {
        space();
        return input.starts_with("<" + tag + (tag.front() == '?' ? " " : ">"));
    }
    template<class T, class F>
    void list(const std::string& tag, std::vector<T>& items, std::size_t limit, F body) {
        for (std::size_t i = 0; reading ? next(tag) : i < items.size(); ++i) {
            require(i < limit, "ECXML collection limit");
            if (reading) items.emplace_back();
            begin(tag);
            body(items[i]);
            end(tag);
        }
    }
    void finish() {
        space();
        require(input.empty() && output.size() <= max_bytes, "ECXML trailing data or byte limit");
        output += '\n';
    }
};

void xyz(Xml& xml, const std::string& tag, double& x, double& y, double& z) {
    xml.begin(tag);
    xml.field("x", x);
    xml.field("y", y);
    xml.field("z", z);
    xml.end(tag);
}

void fixed_xyz(Xml& xml, const std::string& tag, double x, double y, double z) {
    xml.begin(tag);
    xml.fixed("x", x);
    xml.fixed("y", y);
    xml.fixed("z", z);
    xml.end(tag);
}

void material(Xml& xml, const std::string& name, double k, double epsilon, double kz = 0) {
    xml.begin("material");
    xml.literal("name", name);
    xml.fixed("surfaceEmissivity", epsilon);
    xml.begin("thermalConductivity");
    if (kz > 0) {
        fixed_xyz(xml, "orthotropic", k, k, kz);
    } else {
        xml.begin("isotropic");
        xml.fixed("conductivity", k);
        xml.end("isotropic");
    }
    xml.end("thermalConductivity");
    xml.end("material");
}

std::size_t metadata(Xml& xml, Model& m, const std::string& digest) {
    xml.begin("?kr-board");
    xml.fixed("sha256", digest);
    auto layers = m.layers.size(), devices = m.packages.size(), points = m.fan.size();
    xml.field("layers", layers);
    xml.field("devices", devices);
    xml.field("fanPoints", points);
    xml.field("kFR4", m.k_fr4);
    xml.field("kCu", m.k_cu);
    int vertical = m.vertical;
    xml.field("vertical", vertical);
    require(vertical == 0 || vertical == 1, "invalid board orientation");
    m.vertical = vertical != 0;
    xml.end("?kr-board");
    xml.begin("?kr-fluid");
    xml.field("rho", m.air.rho);
    xml.field("cp", m.air.cp);
    xml.field("nu", m.air.nu);
    xml.field("k", m.air.k);
    xml.field("inletC", m.inlet_c);
    xml.field("wallC", m.wall_c);
    xml.field("wallK", m.wall_k);
    xml.field("emissivity", m.emissivity);
    xml.field("ductK", m.duct_k);
    xml.end("?kr-fluid");
    xml.list("?kr-layer", m.layers, 128, [&](auto& layer) {
        xml.field("thickness", layer.thickness_m);
        xml.field("fill", layer.copper_fraction);
    });
    for (std::size_t i = 0; xml.reading ? xml.next("?kr-device") : i < m.packages.size(); ++i) {
        require(i < max_parts, "ECXML device limit");
        if (xml.reading) m.packages.emplace_back();
        auto& p = m.packages[i];
        xml.begin("?kr-device");
        xml.field("ref", p.ref);
        xml.field("zone", p.zone);
        xml.field("tjMaxC", p.tj_max_c);
        auto branches = p.branches.size();
        xml.field("branches", branches);
        xml.end("?kr-device");
        require(identifier(p.ref) && identifier(p.zone), "invalid package identifiers");
        xml.list("?kr-branch", p.branches, 32, [&](auto& r) {
            xml.field("from", r.from);
            xml.field("to", r.to);
            xml.field("resistance", r.kelvin_per_w);
        });
        require(branches == p.branches.size(), "missing compact branch");
        xml.list("?kr-pad", p.pads, 8, [&](auto& pad) {
            xml.field("thickness", pad.thickness_m);
            xml.field("k", pad.k);
        });
        if (xml.reading && xml.next("?kr-sink")) p.sink = Exchange::Sink{};
        if (p.sink) {
            auto& s = *p.sink;
            xml.begin("?kr-sink");
            xml.field("fins", s.fins);
            xml.field("height", s.fin_height);
            xml.field("thickness", s.fin_thickness);
            xml.field("base", s.base_thickness);
            xml.field("k", s.k);
            xml.end("?kr-sink");
            require(s.fins > 0 && s.fins <= 16, "ECXML fin limit");
        }
    }
    require(devices == m.packages.size() && layers == m.layers.size(), "incomplete ECXML inventory");
    return points;
}

void object(Xml& xml, const std::string& tag, const std::string& name) {
    xml.begin(tag);
    xml.literal("name", name);
    xml.literal("active", "true");
}

void package_geometry(Xml& xml, Package& p) {
    object(xml, "twoResistorModel", p.ref);
    xyz(xml, "location", p.x, p.y, p.z);
    xyz(xml, "size", p.w, p.l, p.h);
    xml.literal("material", "Package");
    xml.field("powerDissipation", p.power_w);
    xml.field("thetaJC", p.r_jc);
    xml.field("thetaJB", p.r_jb);
    xml.end("twoResistorModel");
    double z = p.z + p.h;
    auto block = [&](const std::string& name, double y, double length, double h, const std::string& mat) {
        object(xml, "solid3dBlock", name);
        fixed_xyz(xml, "location", p.x, y, z);
        fixed_xyz(xml, "size", p.w, length, h);
        xml.literal("material", mat);
        xml.fixed("powerDissipation", 0.0);
        xml.end("solid3dBlock");
    };
    for (std::size_t i = 0; i < p.pads.size(); ++i) {
        const auto name = p.ref + ".pad" + std::to_string(i);
        block(name, p.y, p.l, p.pads[i].thickness_m, name);
        z += p.pads[i].thickness_m;
    }
    if (!p.sink) return;
    const auto s = *p.sink;
    const auto mat = p.ref + ".sink";
    object(xml, "heatsink", mat);
    xml.begin("parts");
    block(p.ref + ".base", p.y, p.l, s.base_thickness, mat);
    z += s.base_thickness;
    for (int i = 0; i < s.fins; ++i) {
        const double y = p.y + (i + 0.5) * p.l / s.fins - 0.5 * s.fin_thickness;
        block(p.ref + ".fin" + std::to_string(i), y, s.fin_thickness, s.fin_height, mat);
    }
    xml.end("parts");
    xml.end("heatsink");
}

void exchange(Xml& xml, Model& m, const std::string& digest) {
    xml.begin("neutralXML");
    xml.literal("name", "Board enclosure");
    xml.literal("producer", "HyperRoute");
    const auto fan_points = metadata(xml, m, digest);
    const auto pcb = Exchange::conductivity(m);
    xml.begin("solutionDomain");
    fixed_xyz(xml, "location", 0, 0, 0);
    xyz(xml, "size", m.length, m.width, m.height);
    xml.end("solutionDomain");
    xml.begin("materials");
    material(xml, "PCB", pcb.k_xy_inplane, m.emissivity, pcb.k_z_throughplane);
    material(xml, "Wall", m.wall_k, m.emissivity);
    material(xml, "Package", 1.0, m.emissivity);
    for (const auto& p : m.packages) {
        for (std::size_t i = 0; i < p.pads.size(); ++i)
            material(xml, p.ref + ".pad" + std::to_string(i), p.pads[i].k, m.emissivity);
        if (p.sink) material(xml, p.ref + ".sink", p.sink->k, m.emissivity);
    }
    xml.end("materials");
    xml.begin("geometry");
    object(xml, "enclosure", "Chassis");
    fixed_xyz(xml, "location", 0, 0, 0);
    fixed_xyz(xml, "size", m.length, m.width, m.height);
    xml.literal("material", "Wall");
    xml.field("wallThickness", m.wall);
    xml.end("enclosure");
    object(xml, "printedCircuitBoard", "Board");
    xyz(xml, "location", m.pcb_x, m.pcb_y, m.pcb_z);
    xml.begin("size");
    xml.field("x", m.pcb_length);
    xml.field("y", m.pcb_width);
    xml.fixed("z", pcb.thickness_m);
    xml.end("size");
    xml.literal("plane", "+xy");
    xml.literal("material", "PCB");
    xml.end("printedCircuitBoard");
    object(xml, "source2dBlock", "BoardLoss");
    fixed_xyz(xml, "location", m.pcb_x, m.pcb_y, m.pcb_z);
    fixed_xyz(xml, "size", m.pcb_length, m.pcb_width, 0);
    xml.literal("plane", "+xy");
    xml.field("powerDissipation", m.pcb_loss_w);
    xml.end("source2dBlock");
    for (auto& p : m.packages) package_geometry(xml, p);
    auto vent = [&](Exchange::Vent& v, double x, const std::string& name) {
        object(xml, "grille", name);
        xml.begin("location");
        xml.fixed("x", x);
        xml.field("y", v.y);
        xml.field("z", v.z);
        xml.end("location");
        xml.begin("size");
        xml.fixed("x", m.wall);
        xml.field("y", v.width);
        xml.field("z", v.height);
        xml.end("size");
        xml.literal("plane", "+yz");
        xml.field("freeAreaRatio", v.free_ratio);
        xml.field("lossCoefficient", v.loss_coefficient);
        xml.end("grille");
    };
    vent(m.inlet, 0, "Inlet");
    vent(m.outlet, m.length - m.wall, "Outlet");
    if (xml.reading ? xml.next("rectangular2dFan") : !m.fan.empty()) {
        object(xml, "rectangular2dFan", "Supply");
        fixed_xyz(xml, "location", 0, m.inlet.y, m.inlet.z);
        fixed_xyz(xml, "size", m.wall, m.inlet.width, m.inlet.height);
        xml.literal("plane", "+yz");
        xml.begin("flowDefinition");
        xml.begin("fanCurve");
        xml.list("fanCurvePoint", m.fan, 128, [&](auto& pt) {
            xml.field("pressure", pt.pressure_pa);
            xml.field("volumeFlow", pt.flow_m3_s);
        });
        require(!m.fan.empty(), "empty fan curve");
        xml.end("fanCurve");
        xml.end("flowDefinition");
        xml.end("rectangular2dFan");
    }
    require(fan_points == m.fan.size(), "incomplete ECXML fan");
    xml.end("geometry");
    xml.end("neutralXML");
    xml.finish();
}

struct Film {
    double top, bottom, fluid;
};

std::vector<Film> import_table(const Model& m, Exchange::Format format, std::string_view data,
                               const std::string& digest) {
    require(!data.empty() && data.size() <= 65536, "invalid CFD table size");
    std::vector<Film> result(m.packages.size());
    std::vector<bool> mapped(m.packages.size());
    auto add = [&](std::string_view sha, std::string_view target, Film film) {
        require(sha == digest, "stale CFD board SHA-256");
        require(positive(film.top) && positive(film.bottom) && temperature(film.fluid),
                "invalid CFD film");
        bool found = false;
        for (std::size_t i = 0; i < m.packages.size(); ++i) {
            const auto& p = m.packages[i];
            if (target != p.ref && !(target.starts_with("zone:") && target.substr(5) == p.zone)) continue;
            require(!mapped[i], "duplicate CFD mapping");
            mapped[i] = found = true;
            result[i] = film;
        }
        require(found, "unknown CFD target");
    };
    if (format == Exchange::Format::json) {
        using Json = detail::JsonValue;
        using Kind = Json::Kind;
        Json root;
        std::string error;
        require(detail::StrictJsonParser(data).parse(root, error) && root.kind == Kind::Array,
                "expected JSON array of CFD rows");
        for (const auto& row : root.arr_val) {
            require(row.obj_val.size() == 5, "invalid CFD columns");
            auto get = [&](const char* key, Kind kind) -> const Json& {
                auto it = row.obj_val.find(key);
                require(it != row.obj_val.end() && it->second.kind == kind, "invalid CFD field");
                return it->second;
            };
            add(get("board_sha256", Kind::String).str_val, get("target", Kind::String).str_val,
                {get("h_conv_top", Kind::Number).num_val, get("h_conv_bot", Kind::Number).num_val,
                 get("T_fluid_ref", Kind::Number).num_val});
        }
    } else {
        auto line = [&]() {
            auto row = data.substr(0, data.find('\n'));
            data.remove_prefix(std::min(row.size() + 1, data.size()));
            if (row.ends_with('\r')) row.remove_suffix(1);
            return row;
        };
        require(format == Exchange::Format::csv &&
                    line() == "board_sha256,target,h_conv_top,h_conv_bot,T_fluid_ref", "invalid CFD header");
        while (!data.empty()) {
            auto row = line();
            std::array<std::string_view, 4> fields;
            for (auto& field : fields) {
                auto n = row.find(',');
                require(n != row.npos, "short CFD row");
                field = row.substr(0, n);
                row.remove_prefix(n + 1);
            }
            add(fields[0], fields[1], {numeric<double>(fields[2]), numeric<double>(fields[3]),
                                        numeric<double>(row)});
        }
    }
    require(std::find(mapped.begin(), mapped.end(), false) == mapped.end(), "incomplete CFD coverage");
    return result;
}

void operating_point(const Model& m, Exchange::Result& result) {
    if (m.fan.empty()) return;
    double impedance = m.duct_k;
    for (auto v : {m.inlet, m.outlet}) {
        const double area = v.width * v.height * v.free_ratio;
        if (area == 0) {
            result.pressure_pa = m.fan.front().pressure_pa;
            return;
        }
        impedance += 0.5 * m.air.rho * v.loss_coefficient / (area * area);
    }
    require(std::isfinite(impedance), "unresolved duct impedance");
    double lo = 0, hi = m.fan.back().flow_m3_s;
    for (int step = 0; step < 80; ++step) {
        const double q = lo + (hi - lo) / 2;
        const auto b = std::lower_bound(m.fan.begin() + 1, m.fan.end(), q,
            [](const auto& point, double flow) { return point.flow_m3_s < flow; });
        const auto& a = *(b - 1);
        const double t = (q - a.flow_m3_s) / (b->flow_m3_s - a.flow_m3_s);
        const double pressure = a.pressure_pa + t * (b->pressure_pa - a.pressure_pa);
        if (pressure > impedance * q * q) lo = q;
        else hi = q;
    }
    result.flow_m3_s = hi;
    result.flow_cfm = hi * 60 / (0.3048 * 0.3048 * 0.3048);
    result.pressure_pa = impedance * hi * hi;
    const double section = (m.width - 2 * m.wall) * (m.height - 2 * m.wall) -
                           m.pcb_width * Exchange::conductivity(m).thickness_m;
    result.velocity_m_s = hi / section;
    require(positive(result.velocity_m_s), "unresolved airflow");
}

double convection(const Model& m, double surface, double air, bool upper,
                  double length, double gap, double x, double speed) {
    const auto& a = m.air;
    const double pr = a.nu * a.rho * a.cp / a.k;
    const double beta = 1 / (273.15 + (air + surface) / 2);
    const double gr = 9.80665 * beta * std::abs(surface - air) * length * length * length / (a.nu * a.nu);
    const double ra = gr * pr;
    // Churchill-Chu vertical plate, or hot face up / down horizontal plate.
    const double vertical = 0.825 + 0.387 * std::pow(ra, 1.0 / 6) /
                            std::pow(1 + std::pow(0.492 / pr, 9.0 / 16), 8.0 / 27);
    const double horizontal = upper == (surface >= air)
        ? (ra < 1e7 ? 0.54 * std::pow(ra, 0.25) : 0.15 * std::cbrt(ra))
        : 0.27 * std::pow(ra, 0.25);
    // Limit buoyant circulation when the opposite wall cuts the boundary layer.
    const double nu = m.vertical ? vertical * vertical : horizontal;
    const double natural = a.k * std::max(1.0, nu * std::min(1.0, gap * nu / length)) / length;
    const double re = speed * x / a.nu;
    const double local = (re < 5e5 ? 0.332 * std::sqrt(re) : 0.0296 * std::pow(re, 0.8)) *
                         std::cbrt(pr);
    const double forced = a.k * local / x;
    return std::cbrt(natural * natural * natural + forced * forced * forced);
}

// Each row is a heat balance in watts. Directed terms are used only for
// advection. A fixed node is eliminated directly into the right-hand side.
using Temperatures = std::vector<double>;
struct Balance {
    std::vector<Temperatures> a;
    Temperatures b;

    explicit Balance(std::size_t n) : a(n, Temperatures(n)), b(n) {}
    void boundary(int i, double g, double t) {
        a[i][i] += g;
        b[i] += g * t;
    }
    void link(int i, int j, double g) {
        a[i][i] += g;
        a[j][j] += g;
        a[i][j] -= g;
        a[j][i] -= g;
    }
    double residual(const Temperatures& t) const {
        double worst = 0;
        for (std::size_t i = 0; i < b.size(); ++i) {
            double r = -b[i];
            for (std::size_t j = 0; j < b.size(); ++j) r += a[i][j] * t[j];
            require(std::isfinite(r), "non-finite heat balance");
            worst = std::max(worst, std::abs(r));
        }
        return worst;
    }
    Temperatures solve() {
        for (std::size_t i = 0; i < b.size(); ++i) {
            std::size_t pivot = i;
            for (std::size_t j = i + 1; j < b.size(); ++j)
                if (std::abs(a[j][i]) > std::abs(a[pivot][i])) pivot = j;
            std::swap(a[i], a[pivot]);
            std::swap(b[i], b[pivot]);
            require(positive(std::abs(a[i][i])), "singular thermal network");
            for (std::size_t j = i + 1; j < b.size(); ++j) {
                if (a[j][i] == 0) continue;
                const double scale = a[j][i] / a[i][i];
                for (std::size_t k = i + 1; k < b.size(); ++k) a[j][k] -= scale * a[i][k];
                b[j] -= scale * b[i];
            }
        }
        for (std::size_t i = b.size(); i-- > 0;) {
            for (std::size_t j = i + 1; j < b.size(); ++j) b[i] -= a[i][j] * b[j];
            b[i] /= a[i][i];
            require(temperature(b[i]), "temperature outside screening range");
        }
        return b;
    }
};

struct Nodes {
    int junction, board, casing, top, bottom, air;
    double tile, top_area, clearance;
};

Exchange::Result solve(const Model& m, const std::vector<Film>& imported) {
    Exchange::Result out;
    const bool external = !imported.empty();
    out.mode = external ? Exchange::Mode::imported_cfd_boundary_conditions
                        : Exchange::Mode::reduced_order_enclosure_prescreen;
    if (!external) operating_point(m, out);
    const auto pcb = Exchange::conductivity(m);
    const double capacity = out.flow_m3_s * m.air.rho * m.air.cp;
    out.input_w = m.pcb_loss_w;
    const double board_area = m.pcb_length * m.pcb_width;
    double unused = board_area;
    std::map<double, int> stations;
    for (const auto& p : m.packages) {
        out.input_w += p.power_w;
        unused -= p.w * p.l;
        if (!external) stations.emplace(capacity > 0 ? p.x + p.w / 2 : 0, 0);
    }
    int count = 0;
    for (auto& station : stations) station.second = count++;
    std::vector<Nodes> nodes;
    for (const auto& p : m.packages) {
        const int j = count;
        count += network_size(p);
        const int air = external ? -1 : stations.at(capacity > 0 ? p.x + p.w / 2 : 0);
        const int top = p.pads.empty() && !p.sink ? j + 2 : count++;
        const double area = p.w * p.l;
        double clearance = m.height - m.wall - p.z - p.h;
        for (auto pad : p.pads) clearance -= pad.thickness_m;
        double exposed = area;
        if (p.sink) {
            auto s = *p.sink;
            clearance -= s.base_thickness + s.fin_height;
            exposed += 2 * s.fins * s.fin_height * p.w;
        }
        nodes.push_back({j, j + 1, j + 2, top, count++, air,
                         area + std::max(0.0, unused) / m.packages.size(), exposed, clearance});
    }

    Balance solid(count);
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& p = m.packages[i];
        const auto& n = nodes[i];
        solid.b[n.junction] = p.power_w;
        solid.b[n.bottom] = m.pcb_loss_w * (n.tile / board_area);
        solid.link(n.junction, n.board, 1 / p.r_jb);
        solid.link(n.junction, n.casing, 1 / p.r_jc);
        for (auto r : p.branches)
            solid.link(n.junction + r.from, n.junction + r.to, 1 / r.kelvin_per_w);
        const double area = p.w * p.l;
        if (n.top != n.casing) {
            double path = 0;
            for (auto pad : p.pads) path += pad.thickness_m / pad.k;
            if (p.sink) path += p.sink->base_thickness / p.sink->k;
            solid.link(n.casing, n.top, area / path);
        }
        // Equivalent circular spreading annulus plus the through-plane path.
        const double spreading = std::log(n.tile / area) /
            (4 * std::numbers::pi * pcb.k_xy_inplane * pcb.thickness_m);
        solid.link(n.board, n.bottom, 1 / (spreading + pcb.thickness_m / (pcb.k_z_throughplane * n.tile)));
    }
    for (std::size_t i = 0; i < stations.size(); ++i) {
        if (i == 0) solid.boundary(0, capacity, m.inlet_c);
        else {
            solid.a[i][i] += capacity;
            solid.a[i][i - 1] -= capacity;
        }
    }

    Temperatures t(count, m.inlet_c);
    for (int iteration = 1; iteration <= 120; ++iteration) {
        auto system = solid;
        out.devices.clear();
        out.iterations = iteration;
        out.air_w = out.radiation_w = out.air_internal_c = 0;
        out.within_limits = true;
        if (!external && capacity == 0) {
            const double x = m.length - 2 * m.wall, y = m.width - 2 * m.wall, z = m.height - 2 * m.wall;
            const double wall_area = 2 * (x * y + y * z + z * x);
            const double wall_g = wall_area * convection(m, m.wall_c, t[0], false, z, y, x, 0);
            system.boundary(0, wall_g, m.wall_c);
            out.air_w = wall_g * (t[0] - m.wall_c);
        }
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto& p = m.packages[i];
            const auto& n = nodes[i];
            const double air = external ? imported[i].fluid : t[n.air];
            const double x = p.x - m.pcb_x + p.w / 2;
            const double ht = external ? imported[i].top :
                convection(m, t[n.top], air, true, std::sqrt(p.w * p.l), n.clearance, x, out.velocity_m_s);
            const double hb = external ? imported[i].bottom :
                convection(m, t[n.bottom], air, false, std::sqrt(n.tile), m.pcb_z - m.wall, x, out.velocity_m_s);
            auto surface = [&](int node, double area, double h) {
                if (external) {
                    system.boundary(node, area * h, air);
                    out.air_w += area * h * (t[node] - air);
                } else system.link(node, n.air, area * h);
                // Exact secant of Stefan-Boltzmann, including at equal temperatures.
                const double a = t[node] + 273.15, b = m.wall_c + 273.15;
                const double hr = m.emissivity * 5.670374419e-8 * (a + b) * (a * a + b * b);
                system.boundary(node, area * hr, m.wall_c);
                out.radiation_w += area * hr * (t[node] - m.wall_c);
                return h * (t[node] - air) + hr * (t[node] - m.wall_c);
            };
            const double top_flux = surface(n.top, n.top_area, ht);
            const double bottom_flux = surface(n.bottom, n.tile, hb);
            const double margin = p.tj_max_c - t[n.junction];
            out.within_limits &= margin >= 0;
            const double inlet = capacity > 0 ? (n.air == 0 ? m.inlet_c : t[n.air - 1]) : air;
            out.devices.push_back({p.ref, t[n.junction], t[n.board], t[n.top], air, margin,
                                   inlet, ht, hb, top_flux, bottom_flux});
            out.air_internal_c += air / nodes.size();
        }
        out.air_outlet_c = external ? out.air_internal_c : t[stations.size() - 1];
        if (capacity > 0) out.air_w = capacity * (out.air_outlet_c - m.inlet_c);
        out.imbalance_w = std::abs(out.input_w - out.air_w - out.radiation_w);
        out.max_residual_w = system.residual(t);
        if (out.max_residual_w < 1e-9 && out.imbalance_w < 1e-6) return out;
        auto next = system.solve();
        for (std::size_t j = 0; j < t.size(); ++j) t[j] += 0.65 * (next[j] - t[j]);
    }
    throw std::runtime_error("thermal coupling failed to converge");
}

}  // namespace

EcxmlThermalHandoff::EcxmlThermalHandoff(std::string_view board_bytes) {
    require(!board_bytes.empty(), "missing board bytes");
    digest_ = input_sha256(board_bytes);
}

EcxmlThermalHandoff::Conductivity EcxmlThermalHandoff::conductivity(const Model& m) {
    require(!m.layers.empty() && m.layers.size() <= 128 && positive(m.k_cu) && positive(m.k_fr4),
            "invalid stackup");
    double thickness = 0, parallel = 0, series = 0;
    for (auto layer : m.layers) {
        require(positive(layer.thickness_m) && fraction(layer.copper_fraction), "invalid layer");
        const double k = m.k_cu * layer.copper_fraction + m.k_fr4 * (1 - layer.copper_fraction);
        thickness += layer.thickness_m;
        parallel += layer.thickness_m * k;
        series += layer.thickness_m / k;
    }
    require(positive(parallel / thickness) && positive(thickness / series), "invalid conductivity");
    return {parallel / thickness, thickness / series, thickness};
}

std::string EcxmlThermalHandoff::export_ecxml(const Model& model) const {
    validate(model);
    auto copy = model;
    Xml xml({}, false);
    exchange(xml, copy, digest_);
    return std::move(xml.output);
}

EcxmlThermalHandoff::Model EcxmlThermalHandoff::parse_ecxml(std::string_view data) const {
    Model model;
    Xml xml(data, true);
    exchange(xml, model, digest_);
    validate(model);
    return model;
}

EcxmlThermalHandoff::Result EcxmlThermalHandoff::prescreen(const Model& model) const {
    validate(model);
    return solve(model, {});
}

EcxmlThermalHandoff::Result EcxmlThermalHandoff::solve_imported(
    const Model& model, Format format, std::string_view table) const {
    validate(model);
    return solve(model, import_table(model, format, table, digest_));
}

}  // namespace kr
