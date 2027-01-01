// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "ci_card.hpp"

#include "kr/connector_pin_function_audit.hpp"
#include "kr/input_sha256.hpp"
#include "kr/physics_revision_diff.hpp"
#include "kr/shop_preview.hpp"
#include "kr/variant_i2c_startup_audit.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <locale>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <tuple>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace kr::card {
namespace {
namespace fs = std::filesystem;
using namespace rule_json;
using std::string;
using std::to_string;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Incomplete evidence");
}

void write(const fs::path& path, const string& bytes) {
    std::ofstream file(path, std::ios::binary);
    file << bytes;
    file.close();
    require(file.good());
}

constexpr std::size_t limit = 32 * 1024 * 1024;

string read(const fs::path& path) {
    require(fs::is_regular_file(fs::symlink_status(path)));
    const auto size = fs::file_size(path);
    require(size && size <= limit);
    std::ifstream file(path, std::ios::binary);
    string bytes(static_cast<std::size_t>(size), '\0');
    require(file.read(bytes.data(), static_cast<std::streamsize>(bytes.size())).good());
    require(file.peek() == EOF);
    return bytes;
}

void outside_inputs(fs::path parent, const Options& options) {
    auto check = [&](const string& dir) {
        if (!dir.empty() && fs::is_directory(dir)) require(!fs::equivalent(parent, dir));
    };
    for (;;) {
        require(!fs::exists(fs::symlink_status(parent / ".git")) && parent.filename() != ".git");
        if (options.repo.empty()) {
            check(options.base);
            check(options.head);
        } else check(options.repo);
        if (parent == parent.root_path()) break;
        parent = parent.parent_path();
    }
}

void create_private(const fs::path& dir) {
#ifdef _WIN32
    require(fs::create_directory(dir));
#else
    require(::mkdir(dir.c_str(), 0700) == 0);
#endif
}

struct Scratch {
    fs::path root;
    explicit Scratch(const Options& options) {
        const auto parent = fs::canonical(fs::temp_directory_path());
        outside_inputs(parent, options);
        std::random_device random;
        root = parent / ("hr-card-" + to_string(random()) + "-" + to_string(random()));
        create_private(root);
    }
    ~Scratch() {
        std::error_code error;
        for (auto name : {"base", "head"}) {
            fs::permissions(root / name, fs::perms::owner_all, error);
#ifdef _WIN32
            for (const auto& entry : fs::directory_iterator(root / name, error))
                fs::permissions(entry.path(), fs::perms::owner_all, error);
#endif
        }
        fs::remove_all(root, error);
    }
};

bool identifier(const string& value, const string& extra) {
    const string safe = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    return !value.empty() && value.size() <= 128 && value.front() != '-' &&
           value.find_first_not_of(safe + extra) == string::npos;
}

// Read blob bytes directly. Git must not run checkout filters or fetch missing objects.
struct Source {
    fs::path root, scratch;
    string commit;
    string git(std::vector<fs::path> tail) const {
        std::vector<fs::path> command{"git", "--no-lazy-fetch", "--no-replace-objects", "--no-optional-locks",
                                      "-c", "protocol.allow=never", "-C", root};
        command.insert(command.end(), tail.begin(), tail.end());
        return invoke(scratch, std::move(command));
    }
    Source(const string& name, const string& repo, const fs::path& work)
        : root(fs::canonical(repo.empty() ? name : repo)), scratch(work) {
        require(fs::is_directory(root));
        if (!repo.empty()) {
            require(identifier(name, "./~^") && root.string().find('"') == string::npos);
            commit = git({"rev-parse", "--verify", "--end-of-options", name + "^{commit}"});
            commit.erase(commit.find_last_not_of("\r\n") + 1);
            require((commit.size() == 40 || commit.size() == 64) &&
                    commit.find_first_not_of("0123456789abcdef") == string::npos);
        }
    }
    string file(const string& name, bool optional = false) const {
        if (commit.empty()) {
            if (optional && !fs::exists(fs::symlink_status(root / name))) return {};
            return read(root / name);
        }
        const auto entry = git({"ls-tree", "-l", commit, "--", name});
        if (optional && entry.empty()) return {};
        std::istringstream row(entry);
        string mode, type, id, path;
        std::size_t bytes = 0;
        require(bool(row >> mode >> type >> id >> bytes >> path) && path == name && type == "blob" &&
                (mode == "100644" || mode == "100755") && bytes && bytes <= limit);
        auto data = git({"cat-file", "blob", id});
        require(data.size() == bytes);
        return data;
    }
};

using Positions = std::vector<std::pair<double, double>>;
using Issues = std::multiset<std::tuple<string, string, Positions>>;

const auto& list(const Value& obj, std::string_view key) {
    return get(obj, key, Kind::Array).arr_val;
}

unsigned number(const Value& v, unsigned maximum = 1000000000) {
    require(v.kind == Kind::Number && v.is_int && v.int_val >= 0 && v.int_val <= maximum);
    return static_cast<unsigned>(v.int_val);
}

unsigned number(const Value& obj, const string& key) {
    return number(get(obj, key, Kind::Number));
}

// Keep the positions in memory only. KiCad can assign new UUIDs on each load.
void collect(const Value& report, const string& section, Issues& issues) {
    std::map<string, int> counts;
    for (const auto& item : list(report, section)) {
        const auto& type = text(item, "type");
        const auto& severity = text(item, "severity");
        require(severity == "error" || severity == "warning");
        require(++counts[type] < (section == "unconnected_items" ? 499 : 199));
        Positions points;
        for (const auto& object : list(item, "items")) {
            const auto& pos = get(object, "pos", Kind::Object);
            points.emplace_back(get(pos, "x", Kind::Number).num_val, get(pos, "y", Kind::Number).num_val);
        }
        std::sort(points.begin(), points.end());
        issues.emplace(type, severity, std::move(points));
    }
}

struct Snapshot {
    Issues parity, drc;
    std::set<string> ignored;
    std::map<string, string> pins, functions;
    std::set<string> parts;
    std::set<string> fitted;
    std::map<string, string> connectors, firmware;
    std::set<string> pin_faults, firmware_faults, startup_faults;
    std::map<string, int> addresses;
    std::map<string, int> fees;
    std::int64_t cents = 0;
    string shop, finish, physics, digest, variant;
    unsigned quantity = 0;
    bool allow_svg = false, custom_rules = false;
    string board, sheet, normalized_board, normalized_sheet;
    string project_digest, rule_digest, stem;
    // The first four fields give the endpoints of a changed feature in micrometres.
    using Shape = std::tuple<double, double, double, double, double, double, double, string>;
    std::multiset<Shape> shapes;

    bool connected(const string& a, const string& b) const {
        require(a != b);
        return !pins.at(a).empty() && pins.at(a) == pins.at(b);
    }
};

void live(Snapshot& result, const fs::path& work, const fs::path& board) {
    const auto output = work / "drc.json";
    fs::remove(output);
    invoke(work, {"kicad-cli", "pcb", "drc", "--schematic-parity", "--severity-all", "--format", "json",
                  "--output", output, board});
    Value report;
    string error;
    require(detail::StrictJsonParser(read(output)).parse(report, error));
    require(text(report, "kicad_version") == "10.0.9" && text(report, "coordinate_units") == "mm" &&
            text(report, "source") == board.filename().string());
    for (const auto& check : list(report, "ignored_checks")) result.ignored.insert(text(check, "key"));
    require(!result.ignored.contains("unconnected_items") && !result.ignored.contains("net_conflict"));
    collect(report, "schematic_parity", result.parity);
    collect(report, "violations", result.drc);
    collect(report, "unconnected_items", result.drc);
}

void normalize(const KiCadSExpr& node, string& out) {
    if (!node.is_list) {
        out += to_string(node.atom.size()) + ":" + node.atom;
        return;
    }
    const auto& key = node.head();
    if (key == "uuid" || key == "tstamp" || key == "tstamps") return;
    out += '(';
    for (const auto& part : node.items) {
        if (!part.is_list && (key == "path" || key == "members") && part.atom.size() >= 36) continue;
        normalize(part, out);
    }
    out += ')';
}

void contracts(Snapshot& s, const Value& plan) {
    for (const auto& key : {"connectors", "firmware"}) {
        const bool firmware = string(key) == "firmware";
        auto& rows = firmware ? s.firmware : s.connectors;
        auto& faults = firmware ? s.firmware_faults : s.pin_faults;
        for (const auto& row : list(plan, key)) {
            const auto& a = row.arr_val;
            require(a.size() == (firmware ? 3u : 2u));
            const auto& pin = text(a[0]);
            const auto& peer = text(a[1]);
            require(rows.emplace(pin, peer).second);
            if (!s.connected(pin, peer) || !s.fitted.contains(pin.substr(0, pin.rfind('.'))) ||
                (firmware && !s.fitted.contains(peer.substr(0, peer.rfind('.'))))) faults.insert(pin);
            if (firmware) {
                const auto& mode = text(a[2]);
                require(!s.functions.at(pin).empty());
                rows.at(pin) += "\n" + mode;
                if (s.functions.at(pin) != mode) faults.insert(pin);
            }
        }
        require(!rows.empty());
    }

    using namespace pin_audit;
    const std::map<string, Device> devices{{"diode", Device::Diode}, {"npn", Device::Npn}, {"pnp", Device::Pnp},
                                           {"nmos", Device::NMos}, {"pmos", Device::PMos}};
    const std::map<string, Terminal> terminals{{"A", Terminal::Anode}, {"K", Terminal::Cathode},
        {"B", Terminal::Base}, {"C", Terminal::Collector}, {"E", Terminal::Emitter},
        {"G", Terminal::Gate}, {"D", Terminal::Drain}, {"S", Terminal::Source}};
    for (const auto& part : list(plan, "devices")) {
        fields(part, {"ref", "type", "leads", "forward_mv"});
        const auto& ref = text(part, "ref");
        const auto device = devices.at(text(part, "type"));
        std::vector<Lead> leads;
        for (const auto& row : list(part, "leads")) {
            const auto& a = row.arr_val;
            require(a.size() == 4);
            const auto pin = ref + "." + text(a[0]);
            const auto& anchor = text(a[2]);
            require(s.connectors.emplace(pin, anchor + "\n" + text(a[1])).second);
            if (!s.connected(pin, anchor)) s.pin_faults.insert(pin);
            leads.push_back({text(a[0]), terminals.at(text(a[1])), terminals.at(s.functions.at(pin)),
                             static_cast<int>(number(a[3]))});
        }
        for (const auto& check : audit_device(ref, device, leads, static_cast<int>(number(part, "forward_mv")))) {
            require(check.verdict != Verdict::Unassessed);
            if (check.verdict == Verdict::Fault) s.pin_faults.insert(ref);
        }
    }
}

void startup(Snapshot& s, const Value& plan) {
    I2cStartup bus;
    bus.resets.emplace_back();
    for (const auto& target : list(plan, "i2c")) {
        fields(target, {"pin", "strap", "ground", "low", "high", "expected"});
        const auto& pin = text(target, "pin");
        const auto ref = pin.substr(0, pin.rfind('.'));
        const auto& strap = text(target, "strap");
        const auto& ground = text(target, "ground");
        const auto low = number(target, "low"), high = number(target, "high");
        require(s.parts.contains(strap) && s.pins.contains(strap + ".1") && s.pins.contains(strap + ".2"));
        require(low != high && low >= 8 && high >= 8 && low <= 119 && high <= 119);
        const bool wired = (s.connected(pin, strap + ".1") && s.connected(ground, strap + ".2")) ||
                           (s.connected(pin, strap + ".2") && s.connected(ground, strap + ".1"));
        if (!wired || !s.fitted.contains(ref) || s.connected(pin, ground)) s.startup_faults.insert(ref);
        const int address = static_cast<int>(s.fitted.contains(strap) ? low : high);
        const int expected = static_cast<int>(number(target, "expected"));
        require(s.addresses.emplace(ref, address).second);
        if (address != expected) s.startup_faults.insert(ref);
        bus.targets.push_back({ref, address, expected});
    }
    const auto result = solve_i2c_startup(bus, 256);
    require(result.outcome != I2cOutcome::inconclusive);
    if (result.outcome == I2cOutcome::infeasible) s.startup_faults.insert("");
}

void measure(Snapshot& s, const KiCadPcb& pcb, cost_cliff::ShopFeatures& features) {
    features.copper_layers = pcb.copper_layer_names();
    auto hole = [&](double width, bool slot, bool plated) {
        require(width >= 1 && width <= 1000000);
        const auto um = static_cast<unsigned>(std::llround(width));
        if (slot) features.slots.push_back({"slot" + to_string(features.slots.size()), um, plated});
        else features.drills.push_back({"hit" + to_string(features.drills.size()), um});
    };
    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!pad.pad_number.empty()) {
                const auto pin = fp.reference + "." + pad.pad_number;
                require(s.pins.emplace(pin, pad.net_name).second);
                s.functions.emplace(pin, pad.pin_function);
            }
            const auto p = pad.position_um;
            s.shapes.emplace(p.x, p.y, p.x, p.y, pad.size_um.x, pad.size_um.y, pad.rotation_deg,
                             fp.layer + pad.pad_shape + to_string(pad.drill_um));
            if (pad.drill_um > 0)
                hole(std::min(pad.drill_size_um.x, pad.drill_size_um.y), pad.drill_is_oval, pad.pad_type == "thru_hole");
        }
    }
    for (const auto& via : pcb.vias) {
        hole(via.drill_um, false, true);
        const auto p = via.position_um;
        s.shapes.emplace(p.x, p.y, p.x, p.y, via.size_um, via.drill_um, 0, via.start_layer + via.end_layer);
    }
    auto track = [&](const KiCadSegment& seg, Vec2 mid) {
        auto a = seg.start_um, b = seg.end_um;
        if (std::tie(a.x, a.y) > std::tie(b.x, b.y)) std::swap(a, b);
        s.shapes.emplace(a.x, a.y, b.x, b.y, seg.width_um, mid.x, mid.y, seg.layer);
    };
    for (const auto& seg : pcb.segments) track(seg, {});
    for (const auto& arc : pcb.arcs) track(arc, arc.mid_um);
    for (const auto& shape : pcb.root.items) {
        if (!shape.head().starts_with("gr_")) continue;
        const auto* start = shape.find("start");
        if (!start) start = shape.find("center");
        const auto* end = shape.find("end");
        if (!start || !end) continue;
        const auto* mid = shape.find("mid");
        s.shapes.emplace(start->number_at(1) * 1000, start->number_at(2) * 1000,
                         end->number_at(1) * 1000, end->number_at(2) * 1000, 0,
                         mid ? mid->number_at(1) : 0, mid ? mid->number_at(2) : 0, shape.head());
    }
}

void price(Snapshot& s, const Value& data, cost_cliff::ShopFeatures& features) {
    using namespace cost_cliff;
    fields(data, {"shop", "issued", "as_of", "quantity", "finish", "area_um2", "limits", "fees", "quote"});
    ShopTariff tariff;
    Config config;
    config.reference_timestamp_utc = text(data, "as_of");
    tariff.timestamp_utc = text(data, "issued");
    tariff.shop = s.shop = text(data, "shop");
    tariff.quantity = config.order_quantity = s.quantity = number(data, "quantity");
    tariff.finish = features.finish = s.finish = text(data, "finish");
    const auto area = number(data, "area_um2");
    if (area) features.areas.push_back({"finish", area});
    const auto& limits = list(data, "limits");
    constexpr std::array measures{Measure::SlotClasses, Measure::FinishUm2, Measure::DrillHits,
                                  Measure::DrillTools, Measure::CopperLayers};
    require(limits.size() == measures.size());
    for (std::size_t i = 0; i < limits.size(); ++i) tariff.scales[measures[i]].maximum = number(limits[i]);
    for (const auto& fee : list(data, "fees")) {
        const auto& a = fee.arr_val;
        require(a.size() == 4);
        tariff.scales[measures.at(number(a[0]))].fees.push_back(
            {text(a[1]), number(a[2]), static_cast<int>(number(a[3]))});
    }
    std::vector<QuotedFee> quote;
    for (const auto& row : list(data, "quote")) {
        require(row.arr_val.size() == 2);
        quote.push_back({text(row.arr_val[0]), static_cast<int>(number(row.arr_val[1]))});
    }
    const auto review = assess_shop(config, tariff, features, quote);
    require(review.before.has_value());
    s.cents = review.before->surcharges.cents;
    for (const auto& line : review.before->lines) s.fees.emplace(line.fee.line, line.fee.cents);
}

Snapshot inspect(const Source& source, const string& side, const Snapshot* base = nullptr) {
    Snapshot s;
    const auto raw = source.file("ci-card.json");
    require(raw.size() <= 1024 * 1024);
    const auto plan = parse(raw, {"schema_version", "project", "variant", "allow_svg", "connectors",
                                  "devices", "firmware", "i2c", "tariff"});
    const auto& stem = text(plan, "project");
    require(identifier(stem, ""));
    s.stem = stem;
    s.allow_svg = get(plan, "allow_svg", Kind::Bool).bool_val;
    s.variant = get(plan, "variant", Kind::String).str_val;
    s.board = source.file(stem + ".kicad_pcb");
    s.sheet = source.file(stem + ".kicad_sch");
    const auto project = source.file(stem + ".kicad_pro");
    const auto rules = source.file(stem + ".kicad_dru", true);
    s.custom_rules = !rules.empty();
    s.physics = source.file("physics.json", true);
    const auto schematic = parse_kicad_sexpr(s.sheet);
    require(schematic.head() == "kicad_sch" && schematic.find("symbol") && !schematic.find("sheet") &&
            schematic.find("version") && schematic.find("version")->number_at(1) <= 20260206);
    const auto pcb = read_kicad_pcb(s.board);
    normalize(pcb.root, s.normalized_board);
    normalize(schematic, s.normalized_sheet);
    AssemblyVariantOptions options;
    options.project_json = project;
    options.variant = s.variant;
    const auto assembly = audit_assembly_variant(pcb, options);
    std::set<string> objects;
    s.digest = assembly.board_sha256;
    s.project_digest = assembly.project_sha256;
    s.rule_digest = input_sha256(rules);
    for (const auto& part : assembly.parts) {
        require(!part.uuid.empty() && !part.path.empty() && objects.insert(part.object_id).second);
        require(!part.reference.empty() && s.parts.insert(part.reference).second);
        if (!part.dnp) s.fitted.insert(part.reference);
    }
    cost_cliff::ShopFeatures features;
    measure(s, pcb, features);
    contracts(s, plan);
    startup(s, plan);
    price(s, get(plan, "tariff", Kind::Object), features);

    const auto tree = source.scratch / side;
    require(fs::create_directory(tree));
    auto save = [&](const string& suffix, const string& bytes) {
        const auto path = tree / (stem + suffix);
        write(path, bytes);
        fs::permissions(path, fs::perms::owner_read);
    };
    save(".kicad_pcb", s.board);
    save(".kicad_sch", s.sheet);
    save(".kicad_pro", project);
    if (s.custom_rules) save(".kicad_dru", rules);
    fs::permissions(tree, fs::perms::owner_read | fs::perms::owner_exec);
    // Reuse a live result only when all four KiCad inputs and the project name match.
    if (base && s.stem == base->stem && s.board == base->board && s.sheet == base->sheet &&
        s.project_digest == base->project_digest && s.rule_digest == base->rule_digest) {
        s.parity = base->parity;
        s.drc = base->drc;
        s.ignored = base->ignored;
    } else live(s, source.scratch, tree / (stem + ".kicad_pcb"));
    return s;
}

template<class T>
auto added(const T& from, const T& to) {
    std::vector<typename T::value_type> result;
    std::set_difference(to.begin(), to.end(), from.begin(), from.end(), std::back_inserter(result));
    return result;
}

// Use only relative positions in a fixed crop. Omit names, dimensions and the rest of the board.
string crop(const std::vector<Snapshot::Shape>& removed, const std::vector<Snapshot::Shape>& inserted) {
    const auto& centre = inserted.empty() ? removed.front() : inserted.front();
    string svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 200 200\">\n";
    auto draw = [&](const auto& shapes, string colour) {
        int remaining = 24;
        for (const auto& shape : shapes) {
            auto coord = [](double offset) {
                return static_cast<int>(std::round(std::clamp(100 + offset / 50, -400., 600.)));
            };
            auto x = [&](double v) { return coord(v - std::get<0>(centre)); };
            auto y = [&](double v) { return coord(v - std::get<1>(centre)); };
            const auto& [a, b, c, d, width, height, angle, kind] = shape;
            if (x(a) < 0 || x(a) > 200 || y(b) < 0 || y(b) > 200) continue;
            double fraction = 1;
            auto clip = [&](double start, double end) {
                if (end < 0) fraction = std::min(fraction, start / (start - end));
                if (end > 200) fraction = std::min(fraction, (200 - start) / (end - start));
            };
            clip(x(a), x(c));
            clip(y(b), y(d));
            svg += "<path stroke=\"" + colour + "\" stroke-width=\"5\" stroke-linecap=\"round\" d=\"M" +
                   to_string(x(a)) + " " + to_string(y(b)) + " L" + to_string(std::lround(x(a) + fraction * (x(c) - x(a)))) + " " +
                   to_string(std::lround(y(b) + fraction * (y(d) - y(b)))) + "\"/>\n";
            if (--remaining == 0) break;
        }
    };
    draw(removed, "#c44");
    draw(inserted, "#087");
    return svg + "</svg>\n";
}

struct Row {
    string domain;
    std::size_t added = 0, removed = 0;
    bool regressed = false;
};

struct Report {
    std::vector<Row> rows;
    string board = "unknown", schematic = "unknown", connectivity = "unknown", image;
    const char* stage = "inputs";
    std::int64_t cost_delta = 0;
    std::size_t fit_changes = 0, address_changes = 0;
    int code = 2;
    const char* status() const { return code == 2 ? "incomplete" : code ? "regressed" : "clean"; }

    void delta(const string& name, const auto& before, const auto& after) {
        const auto count = added(before, after).size();
        rows.push_back({name, count, added(after, before).size(), count != 0});
    }

    void save(const fs::path& dir) const {
        std::ostringstream md, json;
        md.imbue(std::locale::classic());
        json.imbue(std::locale::classic());
        md << "# Hardware change card - " << status() << "\n\nBoard file (" << board << "), schematic ("
           << schematic << "), pin groups (" << connectivity << ").\n\n"
           << "| Check | Added | Removed | Result |\n|---|---:|---:|---|\n";
        json << "{\"schema_version\":1,\"status\":\"" << status() << "\",\"board\":\"" << board
             << "\",\"schematic\":\"" << schematic << "\",\"connectivity\":\"" << connectivity << "\",\"findings\":[";
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            const auto result = r.regressed ? "regressed" : "clean";
            md << "| " << r.domain << " | " << r.added << " | " << r.removed << " | " << result << " |\n";
            json << (i ? "," : "") << "{\"domain\":\"" << r.domain << "\",\"added\":" << r.added
                 << ",\"removed\":" << r.removed << ",\"status\":\"" << result << "\"}";
        }
        json << "]";
        if (code != 2) {
            md << "\nFit changes (" << fit_changes << "), address changes (" << address_changes
               << "), surcharge change in cents (" << cost_delta << ").\n";
            json << ",\"fit_changes\":" << fit_changes << ",\"address_changes\":" << address_changes
                 << ",\"surcharge_delta_cents\":" << cost_delta;
        } else {
            md << "\nThe " << stage << " check did not finish. Check the input files and the local tools.\n";
            json << ",\"failed_stage\":\"" << stage << "\"";
        }
        if (!image.empty()) {
            write(dir / "change.svg", image);
            md << "\n[Geometry change](change.svg) (red for base, green for candidate)\n";
            json << ",\"crop\":\"change.svg\"";
        }
        write(dir / "card.md", md.str());
        write(dir / "findings.json", json.str() + "}\n");
    }
};

auto connections(const Snapshot& s) {
    std::map<string, string> first;
    std::map<string, string> nets;
    for (const auto& [pin, name] : s.pins)
        nets[pin] = name.empty() ? "" : first.emplace(name, pin).first->second;
    return nets;
}

Report compare(const Snapshot& a, const Snapshot& b) {
    require(a.ignored == b.ignored && a.custom_rules == b.custom_rules && a.shop == b.shop &&
            a.quantity == b.quantity && a.finish == b.finish);
    Report r;
    r.connectivity = a.pins == b.pins ? "unchanged" : connections(a) == connections(b) ? "renamed" : "changed";
    auto change = [](bool same, bool equivalent) {
        return same ? "unchanged" : equivalent ? "metadata" : "changed";
    };
    r.board = change(a.board == b.board, a.normalized_board == b.normalized_board);
    r.schematic = change(a.sheet == b.sheet, a.normalized_sheet == b.normalized_sheet);
    r.delta("parity", a.parity, b.parity);
    r.delta("drc", a.drc, b.drc);
    auto contract = [&](const string& name, const auto& old_map, const auto& new_map, const auto& was, const auto& now) {
        r.delta(name, was, now);
        for (const auto& [pin, peer] : old_map) {
            if (!new_map.contains(pin) || (peer != new_map.at(pin) && !was.contains(pin) && !now.contains(pin))) {
                ++r.rows.back().added;
                r.rows.back().regressed = true;
            }
        }
    };
    contract("pins", a.connectors, b.connectors, a.pin_faults, b.pin_faults);
    contract("firmware", a.firmware, b.firmware, a.firmware_faults, b.firmware_faults);
    r.delta("variant_i2c", a.startup_faults, b.startup_faults);
    r.fit_changes = added(a.fitted, b.fitted).size() + added(b.fitted, a.fitted).size();
    for (const auto& [ref, address] : a.addresses) {
        require(b.addresses.contains(ref));
        if (address != b.addresses.at(ref)) ++r.address_changes;
    }
    require(a.addresses.size() == b.addresses.size());
    if (r.address_changes && a.startup_faults.empty()) r.rows.back().regressed = true;
    r.delta("tariff", a.fees, b.fees);
    r.cost_delta = b.cents - a.cents;
    r.rows.back().regressed = r.cost_delta > 0;
    for (const auto& [line, cents] : b.fees)
        if (!a.fees.contains(line) || a.fees.at(line) < cents) r.rows.back().regressed = true;
    if (!a.physics.empty() || !b.physics.empty()) {
        const auto diff = PhysicsRevisionDiffEngine::compare(a.physics, b.physics, b.digest);
        require(diff.baseline_sha256 == a.digest && diff.candidate_sha256 == b.digest &&
                diff.baseline_ok && diff.candidate_ok && !diff.rows.empty());
        Row row{"physics"};
        for (const auto& item : diff.rows) {
            if (item.status == "REGRESSED") ++row.added;
            else if (item.status == "IMPROVED") ++row.removed;
            else require(item.status == "UNCHANGED");
        }
        row.regressed = row.added != 0;
        r.rows.push_back(row);
    }
    if (a.allow_svg && b.allow_svg && a.shapes != b.shapes)
        r.image = crop(added(b.shapes, a.shapes), added(a.shapes, b.shapes));
    r.code = std::ranges::any_of(r.rows, &Row::regressed) ? 1 : 0;
    return r;
}

fs::path destination(const Options& options) {
    require(!options.out.empty());
    const auto path = fs::absolute(options.out);
    const auto parent = fs::canonical(path.parent_path());
    require(!path.filename().empty() && !fs::exists(fs::symlink_status(path)));
    outside_inputs(parent, options);
    if (options.repo.empty()) {
        for (const auto& input : {options.base, options.head})
            if (!input.empty()) require(fs::weakly_canonical(fs::absolute(input)) != parent / path.filename());
    }
    return parent / path.filename();
}
}  // namespace

int run(const Options& options, std::ostream& out) {
    Report report;
    try {
        const auto dir = destination(options);
        try {
            require(!options.base.empty() && !options.head.empty());
            Scratch scratch(options);
            report.stage = "base";
            const auto base = inspect(Source(options.base, options.repo, scratch.root), "base");
            report.stage = "candidate";
            const auto head = inspect(Source(options.head, options.repo, scratch.root), "head", &base);
            report.stage = "comparison";
            report = compare(base, head);
        } catch (const std::exception&) {
            // Keep only the fixed stage name. Tool messages can contain private data.
        }
        create_private(dir);
        try {
            report.save(dir);
        } catch (const std::exception&) {
            std::error_code error;
            fs::remove_all(dir, error);
            throw;
        }
    } catch (const std::exception&) {
        report = {};
    }
    out << report.status() << '\n';
    return report.code;
}

}  // namespace kr::card
