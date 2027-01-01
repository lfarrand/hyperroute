// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/circuit_crate.hpp"

#include "kr/ai_design_intent_contract.hpp"
#include "kr/em3d_blackbox_comp.hpp"
#include "kr/hw_fw_fpga_cosynth.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <charconv>
#include <future>
#include <stdexcept>
#include <initializer_list>

namespace kr::crate {
namespace {
using std::string;
using std::string_view;
using std::to_string;
using Int = std::int64_t;
constexpr std::size_t max_bytes = 64 << 20;
constexpr string_view magic = "HRCRATE1\n";

void require(bool ok, const char* why) {
    if (!ok) throw std::invalid_argument(why);
}

string_view take(string_view& text, char delimiter) {
    auto word = text.substr(0, text.find(delimiter));
    text.remove_prefix(word.size() + (word.size() < text.size()));
    return word;
}

bool digits(string_view s) {
    return !s.empty() && s.find_first_not_of("0123456789") == s.npos;
}

int number(string_view s, int maximum = 1000000) {
    int n = 0;
    require(digits(s) && (s.size() == 1 || s.front() != '0') &&
            std::from_chars(s.data(), s.data() + s.size(), n).ec == std::errc{} && n <= maximum,
            "Invalid crate integer");
    return n;
}

void name(string_view s) {
    require(!s.empty() && s.size() <= 128 && s.front() != '.' && s.back() != '.' &&
            s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == s.npos,
            "Invalid crate identifier");
}

struct Version {
    std::array<int, 3> core{};
    std::vector<string> pre;
    bool operator==(const Version&) const = default;

    bool operator<(const Version& b) const {
        if (core != b.core) return core < b.core;
        if (pre.empty() != b.pre.empty()) return b.pre.empty();
        for (std::size_t i = 0; i < std::min(pre.size(), b.pre.size()); ++i) {
            const auto& x = pre[i];
            const auto& y = b.pre[i];
            if (x == y) continue;
            if (digits(x) != digits(y)) return digits(x);
            if (digits(x) && x.size() != y.size()) return x.size() < y.size();
            return x < y;
        }
        return pre.size() < b.pre.size();
    }
};

Version version(string_view s) {
    Version v;
    require(s.size() <= 128, "Long crate version");
    auto identifiers = [&](string_view list, bool pre) {
        require(!list.empty() && list.back() != '.', "Missing version identifier");
        while (!list.empty()) {
            auto id = take(list, '.');
            name(id);
            require(id.find('_') == id.npos && !(pre && digits(id) && id.size() > 1 && id.front() == '0'),
                    "Invalid version identifier");
            if (pre) v.pre.emplace_back(id);
        }
    };
    bool build = s.find('+') != s.npos;
    auto main = take(s, '+');
    if (build) identifiers(s, false);
    bool prerelease = main.find('-') != main.npos;
    auto core = take(main, '-');
    if (prerelease) identifiers(main, true);
    v.core[0] = number(take(core, '.'));
    v.core[1] = number(take(core, '.'));
    v.core[2] = number(core);
    return v;
}

// A conjunction of comparators. A prerelease needs an explicit comparator
// with a prerelease on the same major.minor.patch tuple.
bool matches(const Version& v, string_view range) {
    require(!range.empty() && range.size() <= 512 && range.back() != ' ', "Invalid version range");
    bool ok = true, stable = v.pre.empty();
    while (!range.empty()) {
        auto term = take(range, ' ');
        auto op = term.substr(0, term.find_first_not_of("=^~<>"));
        Version lo = version(term.substr(op.size()));
        stable |= !lo.pre.empty() && lo.core == v.core;
        if (op == "^" || op == "~") {
            Version hi = lo;
            hi.pre.clear();
            std::size_t i = op == "~" ? 1 : lo.core[0] ? 0 : lo.core[1] ? 1 : 2;
            ++hi.core[i];
            while (++i < 3) hi.core[i] = 0;
            ok &= !(v < lo) && v < hi;
        } else if (op == ">=") ok &= !(v < lo);
        else if (op == "<=") ok &= !(lo < v);
        else if (op == ">") ok &= lo < v;
        else if (op == "<") ok &= v < lo;
        else {
            require(op.empty() || op == "=", "Unknown version operator");
            ok &= v == lo;
        }
    }
    return ok && stable;
}

// A single field order for the reader and writer. All metadata is ASCII.
// Only the payload after the manifest can contain arbitrary bytes.
struct Codec {
    bool reading;
    string_view input;
    string output;

    void field(string& s) {
        if (reading) {
            require(input.find('\n') <= 512, "Invalid crate field");
            s = take(input, '\n');
        } else output += s + "\n";
    }
    void field(int& value, int maximum = 1000000) {
        if (reading) value = number(take(input, '\n'), maximum);
        else {
            require(value >= 0 && value <= maximum, "Crate value outside bounds");
            output += to_string(value) + "\n";
        }
    }
    void field(bool& b) {
        int n = b;
        field(n, 1);
        b = n != 0;
    }
    void fields(auto&... values) { (field(values), ...); }
    int count(std::size_t size) {
        require(size <= 64, "Too many crate entries");
        int n = static_cast<int>(size);
        field(n, 64);
        return n;
    }
    void list(auto& entries, auto visit) {
        auto n = count(entries.size());
        entries.resize(static_cast<std::size_t>(n));
        for (auto& entry : entries) visit(entry);
    }

    void contract(Module& m) {
        fields(m.name, m.version);
        name(m.name);
        version(m.version);
        int n = count(m.dependencies.size());
        if (reading) {
            for (int i = 0; i < n; ++i) {
                string id, range;
                fields(id, range);
                require(m.dependencies.emplace(id, range).second, "Duplicate dependency");
            }
        }
        for (const auto& [id, range] : m.dependencies) {
            name(id);
            matches({}, range);
            if (!reading) output += id + "\n" + range + "\n";
        }
        list(m.supplies, [&](Supply& p) {
            fields(p.rail, p.low_mv, p.high_mv, p.continuous_ma, p.peak_ma);
            name(p.rail);
            require(p.low_mv > 0 && p.low_mv <= p.high_mv && p.continuous_ma <= p.peak_ma, "Invalid supply");
        });
        list(m.loads, [&](Load& p) {
            fields(p.rail, p.path, p.low_mv, p.high_mv, p.steady_ma, p.extra_inrush_ma, p.slew_ma_per_us, p.bounce_uv);
            name(p.rail);
            name(p.path);
            require(p.low_mv > 0 && p.low_mv <= p.high_mv, "Invalid load");
        });
        list(m.pads, [&](Pad& p) {
            fields(p.bus, p.ref, p.pin, p.driver, p.low_mv, p.high_mv, p.setup_ps, p.hold_ps,
                   p.skew_ps, p.capacitance_ff, p.fanout);
            name(p.bus);
            name(p.ref);
            name(p.pin);
            require(p.low_mv > 0 && p.low_mv <= p.high_mv, "Invalid I/O window");
        });
        auto& t = m.thermal;
        fields(t.ambient_mk, t.edge_mk, t.power_mw, t.self_mk_per_w, t.junction_mk, t.coupled_mk);
        auto& e = m.em;
        fields(e.near_uv_m, e.far_uv_m, e.near_limit_uv_m, e.far_limit_uv_m, e.keepaway_um, e.shield_db);
        auto& f = m.fab;
        fields(f.low_um, f.high_um, f.layers, f.trace_um, f.space_um, f.drill_um, f.width_um, f.depth_um, f.height_um);
        require(t.ambient_mk && t.edge_mk && t.junction_mk && f.low_um && f.low_um <= f.high_um &&
                f.layers && f.trace_um && f.space_um && f.drill_um && f.width_um && f.depth_um && f.height_um,
                "Incomplete thermal or fabrication contract");
    }

    void files(Strings& files) {
        int n = count(files.size());
        require(n > 0, "Missing crate payload");
        if (reading) {
            struct Entry { string path, sha; int size{}; };
            std::vector<Entry> entries(static_cast<std::size_t>(n));
            for (auto& e : entries) {
                fields(e.path, e.sha);
                field(e.size, max_bytes);
            }
            for (const auto& e : entries) {
                auto size = static_cast<std::size_t>(e.size);
                require(size <= input.size() && input_sha256(input.substr(0, size)) == e.sha, "File digest mismatch");
                require(files.emplace(e.path, input.substr(0, size)).second, "Duplicate file");
                input.remove_prefix(size);
            }
            require(input.empty(), "Trailing crate bytes");
        } else {
            std::size_t total = 0;
            for (const auto& [path, bytes] : files) {
                name(path);
                require(bytes.size() <= max_bytes - total, "Large crate payload");
                total += bytes.size();
                output += path + "\n" + input_sha256(bytes) + "\n" + to_string(bytes.size()) + "\n";
                if (path.ends_with(".hremcomp")) import_hremcomp(bytes);
                if (path.ends_with(".hrintent.json")) ai_design::IntentContract::parse(bytes);
            }
            for (const auto& [path, bytes] : files) output += bytes;
        }
    }
};

string body(Module& m) {
    Codec writer{false, {}, string(magic)};
    writer.contract(m);
    writer.files(m.files);
    require(writer.output.size() <= max_bytes, "Large crate");
    return std::move(writer.output);
}
} // namespace

string pack(const Module& module, const EcoSeed& seed) {
    auto m = module;
    auto data = body(m);
    return data + eco_sign(seed, data);
}

Module unpack(string_view archive, const Strings& trusted_keys) {
    require(archive.starts_with(magic) && archive.size() > magic.size() + 128 &&
            archive.size() <= max_bytes + 128, "Invalid crate header");
    auto data = archive.substr(0, archive.size() - 128);
    auto input = data.substr(magic.size());
    auto id = input.substr(0, input.find('\n'));
    name(id);
    auto key = trusted_keys.find(string(id));
    require(key != trusted_keys.end() && eco_verify(key->second, data, archive.substr(data.size())),
            "Invalid crate signature");
    Module m;
    Codec reader{true, input, {}};
    reader.contract(m);
    reader.files(m.files);
    require(body(m) == data, "Noncanonical crate");
    return m;
}

namespace {
struct Candidate {
    Module module;
    Version v;
    string sha;
};
using Index = std::map<string, std::vector<Candidate>>;
using Selection = std::map<string, const Candidate*>;
using Ranges = std::map<string, std::vector<string>>;

bool acyclic(const Selection& chosen) {
    std::set<string> active, done;
    auto visit = [&](auto& self, const string& id) -> bool {
        if (done.contains(id) || !chosen.contains(id)) return true;
        if (!active.insert(id).second) return false;
        for (const auto& dep : chosen.at(id)->module.dependencies)
            if (!self(self, dep.first)) return false;
        active.erase(id);
        done.insert(id);
        return true;
    };
    for (const auto& entry : chosen)
        if (!visit(visit, entry.first)) return false;
    return true;
}

// Recheck earlier selections when a later choice adds a tighter constraint.
// Reject cycles on this branch only. An older version can remove an edge.
bool solve(const Index& index, const Ranges& ranges, Selection& chosen, unsigned& steps) {
    require(steps != 0, "Crate search limit");
    --steps;
    if (!acyclic(chosen)) return false;
    for (const auto& [id, c] : chosen)
        for (const auto& constraint : ranges.at(id))
            if (!matches(c->v, constraint)) return false;
    for (const auto& [id, constraints] : ranges) {
        if (chosen.contains(id)) continue;
        auto found = index.find(id);
        if (found == index.end()) return false;
        for (const auto& c : found->second) {
            Ranges next = ranges;
            for (const auto& [dep, constraint] : c.module.dependencies) next[dep].push_back(constraint);
            chosen[id] = &c;
            if (solve(index, next, chosen, steps)) return true;
            chosen.erase(id);
        }
        return false;
    }
    return true;
}

struct Resolution {
    Index index;
    Selection chosen;
    string lock = "HRLOCK1\n";

    Resolution(const Catalog& catalog, unsigned threads) {
        const auto size = catalog.archives.size();
        require(threads && threads <= 64 && size && size <= 128 &&
                !catalog.roots.empty() && catalog.roots.size() <= size, "Invalid catalog size");
        Ranges ranges;
        for (const auto& [id, constraint] : catalog.roots) {
            name(id);
            matches({}, constraint);
            ranges[id].push_back(constraint);
            lock += "root " + id + " " + constraint + "\n";
        }
        std::vector<Candidate> candidates(size);
        auto worker = [&](std::size_t first) {
            for (auto i = first; i < size; i += threads) {
                auto& c = candidates[i];
                c.module = unpack(catalog.archives[i], catalog.trusted_keys);
                c.v = version(c.module.version);
                c.sha = input_sha256(catalog.archives[i]);
            }
        };
        std::vector<std::future<void>> tasks;
        for (unsigned i = 1; i < threads && i < size; ++i)
            tasks.push_back(std::async(std::launch::async, worker, i));
        worker(0);
        for (auto& task : tasks) task.get();
        for (auto& c : candidates) index[c.module.name].push_back(std::move(c));
        for (auto& [id, options] : index) {
            std::sort(options.begin(), options.end(), [](const Candidate& a, const Candidate& b) {
                return b.v < a.v;
            });
            for (std::size_t i = 1; i < options.size(); ++i)
                require(options[i - 1].v != options[i].v, "Ambiguous crate version");
        }
        unsigned steps = 100000;
        require(solve(index, ranges, chosen, steps), "Missing, incompatible or cyclic crate dependencies");
        for (const auto& [id, c] : chosen)
            lock += "crate " + id + " " + c->module.version + " " + c->sha + "\n";
    }
};
} // namespace

string resolve(const Catalog& catalog, unsigned threads) {
    return Resolution(catalog, threads).lock;
}

bool verify_lock(const Catalog& catalog, string_view lock) {
    return resolve(catalog) == lock;
}

bool Proof::passed() const {
    return !bounds.empty() && std::all_of(bounds.begin(), bounds.end(), [](const Bound& b) {
        return b.actual <= b.limit;
    });
}

namespace {
// Decide the negation of each linear inequality over an integer box.
// All coefficients of demand are nonnegative. Thus the simultaneous upper
// endpoint is a satisfying assignment for demand > capacity iff one exists.
// For an interval inclusion the two endpoints give separate obligations.
// At most 128 * 64 ports, with each input <= 10^6. Even the sum of the
// three products per return port is below 2.46 * 10^16.
void validate(const Board& b) {
    auto check = [](std::initializer_list<int> values) {
        for (int v : values) require(v >= 0 && v <= 1000000, "Invalid board boundary");
    };
    check({b.ambient_mk, b.edge_mk, b.coupling_mk_per_w, b.thickness_um, b.layers,
           b.trace_um, b.space_um, b.drill_um});
    require(b.ambient_mk && b.edge_mk && b.trace_um && b.space_um && b.drill_um &&
            (!b.firmware || b.power), "Incomplete board");
    for (const auto& [id, path] : b.returns) check({path.resistance_mohm, path.inductance_nh});
    for (const auto& [id, site] : b.sites)
        check({site.width_um, site.depth_um, site.height_um, site.keepaway_um, site.shield_db});
}

struct Group {
    std::set<string> members;
    string names() const {
        string result;
        for (const auto& id : members) {
            if (!result.empty()) result += ",";
            result += id;
        }
        return result;
    }
};

struct Rail {
    std::vector<std::pair<string, Supply>> sources;
    Group users;
    Int steady = 0, peak = 0;
};
struct Path {
    Group users;
    Int peak = 0, slew = 0;
};
struct Bus {
    std::vector<std::pair<string, Pad>> drivers, receivers;
    Group users;
    Int load = 0;
};

struct Checker {
    const Board& board;
    Proof& proof;
    std::map<string, Rail> rails;
    std::map<string, Path> paths;
    std::map<string, Bus> buses;
    std::map<SwapPad, string> owners;
    Int power = 0, near_field = 0, far_field = 0;
    Group all;

    Checker(const Board& b, Proof& p) : board(b), proof(p) {}

    void bound(const char* domain, const char* rule, const string& consumer, const string& providers,
               const string& resource, Int actual, Int limit) {
        proof.bounds.push_back({domain, rule, consumer, providers, resource, actual, limit});
    }

    void connect(const Module& m) {
        all.members.insert(m.name);
        for (const auto& s : m.supplies) rails[s.rail].sources.emplace_back(m.name, s);
        for (const auto& l : m.loads) {
            auto& r = rails[l.rail];
            auto& path = paths[l.path];
            r.users.members.insert(m.name);
            path.users.members.insert(m.name);
            r.steady += l.steady_ma;
            r.peak += l.steady_ma + l.extra_inrush_ma;
            path.peak += l.steady_ma + l.extra_inrush_ma;
            path.slew += l.slew_ma_per_us;
        }
        for (const auto& p : m.pads) {
            auto [it, unique] = owners.emplace(SwapPad{p.ref, p.pin}, m.name);
            bound("signal", "pad-owner", m.name, it->second, p.ref + "/" + p.pin, !unique, 0);
            auto& bus = buses[p.bus];
            (p.driver ? bus.drivers : bus.receivers).emplace_back(m.name, p);
            if (!p.driver) bus.load += p.capacitance_ff;
            bus.users.members.insert(m.name);
        }
        power += m.thermal.power_mw;
        near_field += m.em.near_uv_m;
        far_field += m.em.far_uv_m;
    }

    void supplies() {
        if (board.power) {
            const auto& p = *board.power;
            auto report = power_tree::check(p.tree, p.intent);
            bound("power", "sequence", "board", all.names(), "tree",
                  report.verdict != power_tree::Verdict::VerifiedSafe, 0);
        }
        for (const auto& [net, r] : rails) {
            Group sources;
            for (const auto& source : r.sources) sources.members.insert(source.first);
            bound("power", "one-source", r.users.names(), sources.names(), net,
                  r.sources.empty() ? 1 : static_cast<Int>(r.sources.size()) - 1, 0);
            if (r.sources.size() != 1) continue;
            const auto& [id, s] = r.sources.front();
            bound("power", "steady-mA", id, r.users.names(), net, r.steady, s.continuous_ma);
            bound("power", "inrush-mA", id, r.users.names(), net, r.peak, s.peak_ma);
            if (board.power) {
                const auto& tree = board.power->tree.rails;
                auto it = std::find_if(tree.begin(), tree.end(), [&](const auto& x) { return x.net == net; });
                bound("power", "tree-rail", id, "board", net, it == tree.end(), 0);
                if (it != tree.end()) {
                    bound("power", "nominal-low-mV", id, "board", net, s.low_mv, it->nominal_mv);
                    bound("power", "nominal-high-mV", id, "board", net, it->nominal_mv, s.high_mv);
                }
            }
        }
    }

    void load(const string& id, const Load& l) {
        const auto& r = rails.at(l.rail);
        if (r.sources.size() == 1) {
            const auto& [source, s] = r.sources.front();
            bound("power", "low-mV", id, source, l.rail, l.low_mv, s.low_mv);
            bound("power", "high-mV", id, source, l.rail, s.high_mv, l.high_mv);
        }
        auto it = board.returns.find(l.path);
        const auto& p = paths.at(l.path);
        bound("power", "return", id, p.users.names(), l.path, it == board.returns.end(), 0);
        if (it != board.returns.end()) {
            // mA * milliohm and nH * mA/us both give microvolts.
            Int bounce = p.peak * it->second.resistance_mohm + p.slew * it->second.inductance_nh;
            bound("power", "bounce-uV", id, p.users.names(), l.path, bounce, l.bounce_uv);
        }
    }

    void signals() {
        cosynth::Proof native;
        if (board.firmware) {
            native = cosynth::prove(*board.firmware, *board.power);
            bound("signal", "handoff", all.names(), "board", board.firmware->sha256(),
                  native.verdict != cosynth::Verdict::Pass, 0);
        }
        for (const auto& [net, bus] : buses) {
            const auto peers = bus.users.names();
            bound("signal", "one-driver", peers, peers, net,
                  bus.drivers.empty() ? 1 : static_cast<Int>(bus.drivers.size()) - 1, 0);
            if (bus.drivers.size() != 1) continue;
            const auto& [driver, d] = bus.drivers.front();
            bound("signal", "fanout", driver, peers, net, static_cast<Int>(bus.receivers.size()), d.fanout);
            bound("signal", "load-fF", driver, peers, net, bus.load, d.capacitance_ff);
            for (const auto& [id, p] : bus.receivers) {
                bound("signal", "low-mV", id, driver, net, p.low_mv, d.low_mv);
                bound("signal", "high-mV", id, driver, net, d.high_mv, p.high_mv);
                bound("signal", "skew-ps", id, driver, net, d.skew_ps, p.skew_ps);
                bound("signal", "setup-ps", id, driver, net, p.setup_ps + d.skew_ps, d.setup_ps);
                bound("signal", "hold-ps", id, driver, net, p.hold_ps + d.skew_ps, d.hold_ps);
                for (const auto& frame : native.trace) {
                    auto it = frame.outputs.find({p.ref, p.pin});
                    if (it != frame.outputs.end())
                        bound("signal", "receiver-released", id, driver, net,
                              it->second != cosynth::Drive::Released, 0);
                }
            }
        }
    }

    void boundaries(const Module& m) {
        const auto& id = m.name;
        const auto& t = m.thermal;
        const auto& e = m.em;
        const auto& f = m.fab;
        const auto peers = all.names();
        auto local = [&](const char* domain, const char* rule, Int actual, Int limit) {
            bound(domain, rule, id, "board", id, actual, limit);
        };
        local("thermal", "ambient-mK", board.ambient_mk, t.ambient_mk);
        local("thermal", "edge-mK", board.edge_mk, t.edge_mk);
        // Keep microkelvins through the comparison. No division or rounding.
        const Int coupling = (power - t.power_mw) * board.coupling_mk_per_w;
        const Int junction = 1000LL * std::max(board.ambient_mk, board.edge_mk) +
                             Int{t.power_mw} * t.self_mk_per_w + coupling;
        bound("thermal", "coupling-uK", id, peers, "copper", coupling, 1000LL * t.coupled_mk);
        bound("thermal", "junction-uK", id, peers, "copper", junction, 1000LL * t.junction_mk);
        bound("em", "near-uV/m", id, peers, "field", near_field - e.near_uv_m, e.near_limit_uv_m);
        bound("em", "far-uV/m", id, peers, "field", far_field - e.far_uv_m, e.far_limit_uv_m);
        local("fab", "thickness-low-um", f.low_um, board.thickness_um);
        local("fab", "thickness-high-um", board.thickness_um, f.high_um);
        local("fab", "layers", f.layers, board.layers);
        local("fab", "trace-um", f.trace_um, board.trace_um);
        local("fab", "space-um", f.space_um, board.space_um);
        local("fab", "drill-um", f.drill_um, board.drill_um);
        auto it = board.sites.find(id);
        local("fab", "site", it == board.sites.end(), 0);
        if (it != board.sites.end()) {
            const auto& s = it->second;
            local("em", "keepaway-um", e.keepaway_um, s.keepaway_um);
            local("em", "shield-dB", e.shield_db, s.shield_db);
            local("fab", "width-um", f.width_um, s.width_um);
            local("fab", "depth-um", f.depth_um, s.depth_um);
            local("fab", "height-um", f.height_um, s.height_um);
        }
        for (const auto& [path, bytes] : m.files) {
            if (!path.ends_with(".hrintent.json")) continue;
            auto intent = ai_design::IntentContract::parse(bytes);
            bool sequence = false;
            for (const auto& [pin, req] : intent.pins()) {
                using enum ai_design::Metric;
                if (req.metric == MinClearanceNm)
                    bound("fab", "intent-space-nm", id, "board", pin, req.limit, 1000LL * board.space_um);
                sequence |= req.metric == MinSequenceUs;
            }
            if (sequence) {
                bool ok = board.power && power_tree::check(board.power->tree, intent).verdict ==
                                         power_tree::Verdict::VerifiedSafe;
                bound("power", "intent-sequence", id, "board", path, !ok, 0);
            }
        }
    }
};
} // namespace

Proof prove(const Catalog& catalog, string_view lock, const Board& board, unsigned threads) {
    Resolution resolved(catalog, threads);
    require(resolved.lock == lock, "Incorrect hr.lock");
    validate(board);
    Proof result{resolved.lock, {}};
    Checker check(board, result);
    for (const auto& entry : resolved.chosen) check.connect(entry.second->module);
    check.supplies();
    check.signals();
    for (const auto& [id, c] : resolved.chosen) {
        for (const auto& l : c->module.loads) check.load(id, l);
        check.boundaries(c->module);
    }
    return result;
}

bool replay(const Catalog& catalog, const Board& board, const Proof& proof) {
    return proof.passed() && prove(catalog, proof.lock, board) == proof;
}

} // namespace kr::crate
