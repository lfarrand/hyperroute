// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/semantic_merge_driver.hpp"

#include "aperture_check.hpp"
#include "ci_card.hpp"
#include "file_set.hpp"
#include "kr/copper_legalize.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/schematic_writer.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <chrono>
#include <future>
#include <cmath>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <thread>
#include <tuple>

namespace kr::merge {
namespace {
namespace fs = std::filesystem;
using Node = KiCadSExpr;
using Tree = std::vector<Node>;
using Strings = std::vector<std::string>;
using Set = std::set<std::string>;
using Map = std::map<std::string, std::string>;
using std::string;
using std::to_string;

struct Conflict { string path; };

string field(const Node& n, const string& name) {
    auto p = n.find(name);
    return p ? p->atom_at(1) : "";
}

string render(const Node& n) {
    if (!n.is_list) return n.quoted ? quote_kicad_string(n.atom) : n.atom;
    string s = "(";
    for (const auto& v : n.items) {
        if (s.size() != 1) s += ' ';
        s += render(v);
    }
    return s + ")";
}

Tree trees(const Design& d) {
    Tree t{parse_kicad_sexpr(d.primary)};
    if (!d.companion.empty()) t.push_back(parse_kicad_sexpr(d.companion));
    Set kinds;
    for (const auto& n : t) {
        if ((n.head() != "kicad_pcb" && n.head() != "kicad_sch") || !kinds.insert(n.head()).second)
            throw Conflict{"Expected one board or schematic per file."};
        if (n.find("sheet")) throw Conflict{"Supply a flat schematic."};
    }
    return t;
}

string reference(const Node& n) {
    for (auto p : n.find_all("property"))
        if (p->atom_at(1) == "Reference") return p->atom_at(2);
    return {};
}

struct Index {
    std::map<string, const Node*> ids;
    Map parts;
    Set allocated;
    explicit Index(const Tree& t) {
        for (const auto& root : t) {
            Set local;
            auto visit = [&](auto& self, const Node& n, const Node& owner) -> void {
                const auto id = field(n, "uuid");
                if (!id.empty()) {
                    if (!local.insert(id).second) throw Conflict{"Duplicate UUID " + id};
                    allocated.insert(id);
                    ids[root.head() + "/" + id] = &owner;
                }
                for (auto& child : n.items)
                    if (child.is_list) self(self, child, owner);
            };
            if (auto id = field(root, "uuid"); !id.empty()) {
                allocated.insert(id);
                local.insert(id);
            }
            Set refs;
            for (const auto& n : root.items) {
                if (!n.is_list) continue;
                visit(visit, n, n);
                if (n.head() != "symbol" && n.head() != "footprint") continue;
                const auto ref = reference(n);
                if (ref.empty() || ref.ends_with('?') || !refs.insert(ref).second)
                    throw Conflict{"Ambiguous reference " + ref};
                if (auto instances = n.find("instances")) {
                    for (auto project : instances->find_all("project"))
                        for (auto path : project->find_all("path"))
                            if (field(*path, "reference") != ref) throw Conflict{"Instance mismatch " + ref};
                }
                parts[ref] += root.head() + render(n);
            }
        }
        if (t.size() == 2) {
            const auto& sch = t[t[0].head() == "kicad_sch" ? 0 : 1];
            const auto& pcb = t[t[0].head() == "kicad_pcb" ? 0 : 1];
            Map symbols;
            for (auto p : sch.find_all("symbol"))
                if (field(*p, "on_board") != "no") symbols[reference(*p)] = field(*p, "uuid");
            for (auto p : pcb.find_all("footprint")) {
                auto i = symbols.find(reference(*p));
                if (i == symbols.end() || i->second.empty() || field(*p, "path") != "/" + i->second)
                    throw Conflict{"Symbol path mismatch " + reference(*p)};
                symbols.erase(i);
            }
            if (!symbols.empty()) throw Conflict{"Missing footprint " + symbols.begin()->first};
        }
    }
};

void rewrite(Node& n, const Map& ids, const Map& refs, const Map& nets) {
    const auto& h = n.head();
    for (std::size_t k = 1; k < n.size(); ++k) {
        auto& v = n.items[k];
        if (v.is_list) {
            rewrite(v, ids, refs, nets);
            continue;
        }
        auto& s = v.atom;
        if (h == "uuid" || h == "members" || h == "path" || h == "tstamp") {
            for (std::size_t i = 0; i < s.size();) {
                auto end = s.find('/', i);
                auto part = s.substr(i, end - i);
                if (ids.contains(part)) {
                    s.replace(i, part.size(), ids.at(part));
                    i += ids.at(part).size() + 1;
                } else i += part.size() + 1;
            }
        }
        if ((h == "reference" || (h == "property" && k == 2 && n.atom_at(1) == "Reference")) &&
            refs.contains(s)) s = refs.at(s);
        if (h == "net" && k == 1 && !v.quoted && nets.contains(s)) s = nets.at(s);
        if (h == "net" && v.quoted) {
            for (auto& [old, fresh] : refs)
                for (auto prefix : {"unconnected-(", "Net-("})
                    if (s.starts_with(prefix + old + "-")) s.replace(string(prefix).size(), old.size(), fresh);
        }
    }
}

Map net_codes(const Tree& t) {
    Map codes;
    for (auto& n : t) if (n.head() == "kicad_pcb")
        for (auto p : n.find_all("net"))
            if (p->size() == 3 && !codes.emplace(p->atom_at(1), p->atom_at(2)).second)
                throw Conflict{"Duplicate net code " + p->atom_at(1)};
    return codes;
}

void reconcile(const Tree& base, const Tree& a, Tree& b, Result& result) {
    const Index old(base), left(a), right(b);
    Map refs, ids, nets;
    for (auto& [ref, bytes] : right.parts) {
        if (old.parts.contains(ref) || !left.parts.contains(ref) || left.parts.at(ref) == bytes) continue;
        if (base.size() != 2) throw Conflict{"Supply the companion to allocate " + ref};
        auto prefix = ref.substr(0, ref.find_last_not_of("0123456789") + 1);
        if (prefix.empty() || prefix == ref) throw Conflict{"Cannot allocate " + ref};
        string next;
        for (unsigned i = 1; ; ++i) {
            next = prefix + to_string(i);
            if (!old.parts.contains(next) && !left.parts.contains(next) && !right.parts.contains(next) &&
                std::none_of(refs.begin(), refs.end(), [&](auto& pair) { return pair.second == next; })) break;
        }
        refs[ref] = next;
        result.reconciled.push_back(ref + " -> " + next);
    }
    Set used = left.allocated;
    used.insert(old.allocated.begin(), old.allocated.end());
    used.insert(right.allocated.begin(), right.allocated.end());
    for (auto& [key, owner] : right.ids) {
        const auto id = key.substr(key.find('/') + 1);
        if (old.allocated.contains(id) || !left.ids.contains(key) || ids.contains(id)) continue;
        if (!refs.contains(reference(*owner)) && render(*left.ids.at(key)) == render(*owner)) continue;
        string fresh;
        for (unsigned i = 0; ; ++i) {
            fresh = deterministic_schematic_uuid("merge-driver", id + "/" + to_string(i));
            if (used.insert(fresh).second) break;
        }
        ids[id] = fresh;
        result.reconciled.push_back(id + " -> " + fresh);
    }
    for (auto& n : b) rewrite(n, ids, refs, {});
    auto original = net_codes(base), l = net_codes(a), r = net_codes(b);
    unsigned next = 1;
    for (auto& [code, name] : r) {
        if (original.contains(code) || !l.contains(code) || l.at(code) == name) continue;
        while (original.contains(to_string(next)) || l.contains(to_string(next)) || r.contains(to_string(next))) ++next;
        nets[code] = to_string(next++);
        result.reconciled.push_back("net " + code + " -> " + nets[code]);
    }
    if (!nets.empty()) for (auto& n : b) rewrite(n, {}, {}, nets);
}

// A repeated field without an identity (for example polygon vertices)
// is one ordered value. Never align its elements by ordinal.
string key(const Node& parent, const Node& n) {
    if (auto id = field(n, "uuid"); !id.empty()) return n.head() + "/" + id;
    if (n.head() == "property" || parent.head() == "lib_symbols" ||
        (parent.head() == "kicad_pcb" && n.head() == "net"))
        return n.head() + "/" + render(n.items.at(1));
    return n.head();
}

struct Group {
    string bytes;
    std::vector<const Node*> members;
};
struct Fields {
    std::map<string, Group> values;
    Strings order;
    explicit Fields(const Node& n) {
        for (auto& child : n.items) {
            auto k = child.is_list ? key(n, child) : string{};
            if (!values.contains(k)) order.push_back(k);
            auto& g = values[k];
            if (!child.is_list && order.size() > 1) throw Conflict{"Mixed fields at " + n.head()};
            if (!g.bytes.empty()) g.bytes += " ";
            g.bytes += render(child);
            g.members.push_back(&child);
        }
    }
};

struct Edit {
    int side;
    string path;
};
struct Combine {
    std::vector<Edit> edits;
    const Set* selected = nullptr;
    string join(const Node& base, const Node& a, const Node& b, const string& path) {
        Fields old(base), left(a), right(b);
        string s = "(";
        Set done;
        for (auto fields : {&old, &left, &right}) for (auto& k : fields->order) {
            if (!done.insert(k).second) continue;
            auto& x = old.values[k];
            auto& y = left.values[k];
            auto& z = right.values[k];
            string current = path + "/" + (k.empty() ? "@value" : k);
            string value;
            if (y.bytes == z.bytes) value = y.bytes;
            else if (x.bytes == y.bytes || x.bytes == z.bytes) {
                const int side = x.bytes == z.bytes ? 1 : 2;
                edits.push_back({side, current});
                value = selected && !selected->contains(current) ? x.bytes : (side == 1 ? y.bytes : z.bytes);
            } else if (!k.empty() && x.members.size() == 1 && y.members.size() == 1 && z.members.size() == 1) {
                value = join(*x.members.front(), *y.members.front(), *z.members.front(), current);
            } else throw Conflict{current + (y.bytes.empty() || z.bytes.empty() ? " delete/modify" : " edit/edit")};
            if (!value.empty()) {
                if (s.size() != 1) s += path == base.head() ? "\n " : " ";
                s += value;
            }
        }
        return s + ")";
    }
    Design apply(const Tree& base, const Tree& a, const Tree& b) {
        Design d;
        for (std::size_t i = 0; i < base.size(); ++i)
            (i ? d.companion : d.primary) = join(base[i], a[i], b[i], base[i].head()) + "\n";
        return d;
    }
};

string read(const fs::path& path) {
    auto snapshot = detail::FileUpdate(path);
    if (!snapshot.original || snapshot.original->empty()) throw std::invalid_argument("Missing file " + path.string());
    return std::move(*snapshot.original);
}

struct Scratch {
    fs::path dir = fs::temp_directory_path() / ("hr-merge-" + to_string(std::random_device{}()));
    Scratch() {
        if (!fs::create_directory(dir)) throw std::runtime_error("Cannot create the check directory.");
#ifndef _WIN32
        fs::permissions(dir, fs::perms::owner_all);
#endif
    }
    ~Scratch() {
        std::error_code ec;
        // A KiCad helper on Windows can hold the redirected logs after the
        // main process exits. Remove the design copies before the logs.
        for (auto file : {"unit.kicad_pcb", "unit.kicad_sch", "unit.kicad_pro", "unit.kicad_dru",
                          "unit.kicad_prl", "drc.json", "erc.json"})
            fs::remove(dir / file, ec);
        for (int attempt = 0; attempt < 20; ++attempt) {
            fs::remove_all(dir, ec);
            if (!ec) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    }
    fs::path write(const string& ext, const string& bytes) const {
        auto path = dir / ("unit." + ext);
        std::ofstream file(path, std::ios::binary);
        file << bytes;
        file.close();
        if (!file) throw std::runtime_error("Cannot write the check file.");
        return path;
    }
};

struct Checks {
    Set issues, copper;
    std::multiset<string> libraries;
};

Checks verify(const Design& d, const Options& opt) {
    using namespace rule_json;
    auto t = trees(d);
    const Index index(t);
    Scratch work;
    if (!opt.project.empty()) work.write("kicad_pro", opt.project);
    if (!opt.rules.empty()) work.write("kicad_dru", opt.rules);
    Checks result;
    for (std::size_t i = 0; i < t.size(); ++i)
        work.write(t[i].head(), i ? d.companion : d.primary);
    auto list = [](const Value& v, const string& k) -> const auto& { return get(v, k, Kind::Array).arr_val; };
    for (auto& root : t) {
        const bool pcb = root.head() == "kicad_pcb";
        if (pcb) {
            // KiCad can discard an unanchored net on load. Its DRC then
            // cannot prove isolation between two such copper objects.
            Set anchors;
            for (auto fp : root.find_all("footprint"))
                for (auto pad : fp->find_all("pad")) anchors.insert(field(*pad, "net"));
            for (auto& part : root.items) {
                if (part.head() != "segment" && part.head() != "arc" && part.head() != "via") continue;
                auto net = field(part, "net");
                if (net.empty() || net == "0" || !anchors.contains(net))
                    throw Conflict{"Copper without a net terminal " + field(part, "uuid")};
            }
        }
        const string mode = pcb ? "drc" : "erc";
        const auto output = work.dir / (mode + ".json");
        const auto source = "unit." + root.head();
        std::vector<fs::path> cmd{"kicad-cli", pcb ? "pcb" : "sch", mode, "--format", "json", "--severity-all",
                                  "--output", output};
        if (pcb && t.size() == 2) cmd.emplace_back("--schematic-parity");
        if (pcb && root.find("zone")) cmd.emplace_back("--refill-zones");
        cmd.push_back(work.dir / source);
        card::invoke(work.dir, cmd);
        Value report;
        string error;
        if (!detail::StrictJsonParser(read(output)).parse(report, error) ||
            text(report, "kicad_version") != "10.0.9" || text(report, "source") != source)
            throw std::runtime_error("Check the KiCad 10.0.9 report. " + error);
        for (auto& entry : list(report, "ignored_checks")) {
            auto k = text(entry, "key");
            if (k == "clearance" || k == "shorting_items" || k == "tracks_crossing" ||
                k == "unconnected_items" || k == "net_conflict")
                throw Conflict{"Disabled check " + k};
        }
        auto collect = [&](const Value& v, const string& category) {
            for (auto& issue : list(v, category)) {
                const auto type = text(issue, "type");
                if (text(issue, "severity") == "warning" &&
                    (type == "lib_footprint_issues" || type == "lib_symbol_issues" || type == "footprint_link_issues")) {
                    result.libraries.insert(mode + "/" + type + "/" + text(issue, "description"));
                    continue;
                }
                Set ids;
                for (auto& item : list(issue, "items")) ids.insert(text(item, "uuid"));
                string tag = mode + "/" + category + "/" + type;
                for (auto& id : ids) tag += "/" + id;
                result.issues.insert(tag);
                if (pcb && (type == "clearance" || type == "shorting_items" || type == "tracks_crossing"))
                    result.copper.insert(ids.begin(), ids.end());
            }
        };
        if (pcb) {
            collect(report, "violations");
            collect(report, "unconnected_items");
            if (t.size() == 2) collect(report, "schematic_parity");
        } else {
            if (list(report, "sheets").size() != 1) throw Conflict{"Incomplete schematic check."};
            collect(list(report, "sheets").front(), "violations");
        }
    }
    if (opt.guarantees) for (auto& id : opt.guarantees(d)) result.issues.insert("contract/" + id);
    return result;
}

using cuts::Nm;
using cuts::Point;
Nm nm(double mm) {
    if (!std::isfinite(mm) || std::abs(mm) > 1000) throw Conflict{"Invalid copper dimension."};
    return std::llround(mm * 1e6);
}
Point point(const Node& n) { return {nm(n.number_at(1)), nm(n.number_at(2))}; }

string mm(Nm x) {
    auto a = std::abs(x);
    return (x < 0 ? "-" : "") + to_string(a / 1000000) + "." + to_string(1000000 + a % 1000000).substr(1);
}

// Pin every boundary joint. Only new segments and vias in the clash can
// move. Include the adjoining segment at each moving joint to keep contact.
Strings repair(string& bytes, const Set& hits, const Set& added, Nm gap, Result& result) {
    auto root = parse_kicad_sexpr(bytes);
    using Joint = std::pair<int, Point>;
    struct Part {
        Node* node;
        int net;
        Point a, b;
        bool via;
        Nm width;
        cuts::Mask mask;
    };
    std::vector<Part> parts;
    std::map<string, int> nets;
    std::map<string, cuts::Mask> layers;
    std::map<Joint, unsigned> degree;
    Set found;
    std::set<Joint> joints, fixed;
    Point low{1000000000, 1000000000}, high{-1000000000, -1000000000};
    for (auto& n : root.items) {
        const bool via = n.head() == "via";
        if (!via && n.head() != "segment") continue;
        auto id = field(n, "uuid");
        auto net = field(n, "net");
        auto start = n.find(via ? "at" : "start"), end = via ? start : n.find("end");
        if (!start || !end || net.empty() || net == "0") continue;
        auto number = nets.emplace(net, static_cast<int>(nets.size()) + 1).first->second;
        auto a = point(*start), b = point(*end);
        auto layer = field(n, "layer");
        if (layers.size() >= 63) return {};
        if (!via) layers.emplace(layer, cuts::Mask{1} << layers.size());
        const auto size = n.find(via ? "size" : "width");
        if (!size) return {};
        const auto width = nm(size->number_at(1));
        const bool movable = added.contains(id) && (!n.find("locked") || field(n, "locked") == "no");
        for (auto p : {a, b}) {
            if (!movable) fixed.emplace(number, p);
            if (!via) ++degree[{number, p}];
            if (hits.contains(id)) {
                found.insert(id);
                joints.emplace(number, p);
                auto r = (width + 1) / 2 + gap;
                low = {std::min(low.x, p.x - r), std::min(low.y, p.y - r)};
                high = {std::max(high.x, p.x + r), std::max(high.y, p.y + r)};
            }
        }
        parts.push_back({&n, number, a, b, via, width, via ? 0 : layers.at(layer)});
    }
    if (found != hits || layers.empty()) return {};
    result.copper_box_nm = {low.x, low.y, high.x, high.y};
    cuts::Layout layout;
    layout.layers = (cuts::Mask{1} << layers.size()) - 1;
    layout.clearance = gap;
    // The local model has no physical board edge. KiCad checks the real outline.
    constexpr Nm extent = 1000000000;
    layout.outline = {{-extent, -extent}, {extent, -extent}, {extent, extent}, {-extent, extent}};
    std::map<Joint, Point> moved;
    std::vector<Part*> wires;
    for (auto& part : parts) {
        auto [node, net, a, b, via, width, mask] = part;
        if (!joints.contains({net, a}) && !joints.contains({net, b})) continue;
        if (via) {
            layout.features.push_back({a, (width + 1) / 2, net, layout.layers, cuts::Kind::Via,
                                       fixed.contains({net, a}) || degree[{net, a}] < 2});
        } else {
            wires.push_back(&part);
            layout.wires.push_back({{a, b}, width, net, mask});
            for (auto p : {a, b})
                if (!joints.contains({net, p}) || fixed.contains({net, p}) || degree[{net, p}] < 2)
                    layout.features.push_back({p, 1, net, mask});
        }
    }
    RelaxRescueOptions options;
    options.trust_radius_nm = gap;
    const auto solved = legalize_copper(layout, options);
    if (!solved.certified) return {};
    for (std::size_t i = 0; i < wires.size(); ++i)
        for (std::size_t j = 0; j < 2; ++j)
            moved[{wires[i]->net, layout.wires[i].path[j]}] = solved.layout.wires[i].path[j];
    Strings changes;
    for (auto& part : parts) {
        bool changed = false;
        for (auto& v : part.node->items) {
            if (v.head() != "at" && v.head() != "start" && v.head() != "end") continue;
            const auto p = point(v);
            auto it = moved.find({part.net, p});
            if (it == moved.end() || p == it->second) continue;
            auto q = it->second;
            if (q.x < low.x || q.x > high.x || q.y < low.y || q.y > high.y) return {};
            v.items[1].atom = mm(q.x);
            v.items[2].atom = mm(q.y);
            changed = true;
        }
        if (changed) changes.push_back(field(*part.node, "uuid"));
    }
    if (!changes.empty()) {
        // Preserve the text of every object outside the repair.
        for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
            auto& n = *it->node;
            bytes.replace(n.byte_start, n.byte_end - n.byte_start, render(n));
        }
    }
    return changes;
}

// Deletion alone proves only inclusion minimality. Search by cardinality,
// with both branches represented, to prove the minimum even for nonmonotone
// rules. Common edits remain fixed. Match the same rule and object IDs.
Strings minimum(const Tree& base, const Tree& a, const Tree& b, const std::vector<Edit>& edits,
                const string& target, const Options& opt, bool swapped) {
    Strings witness;
    Set selected;
    auto search = [&](auto& self, std::size_t begin, std::size_t count, int mask) -> bool {
        if (!count) {
            if (mask != 3) return false;
            if (selected.size() == edits.size()) return true;
            Combine subset;
            subset.selected = &selected;
            auto d = subset.apply(base, a, b);
            try {
                if (target.starts_with("contract/")) {
                    const auto failed = opt.guarantees(d);
                    return std::find(failed.begin(), failed.end(), target.substr(9)) != failed.end();
                }
                return verify(d, opt).issues.contains(target);
            } catch (const Conflict&) {
                return false; // An incomplete symbol/footprint pair cannot witness this rule.
            }
        }
        for (auto i = begin; i + count <= edits.size(); ++i) {
            const auto& e = edits[i];
            selected.insert(e.path);
            witness.push_back(((e.side == 1) != swapped ? "ours/" : "theirs/") + e.path);
            if (self(self, i + 1, count - 1, mask | e.side)) return true;
            selected.erase(e.path);
            witness.pop_back();
        }
        return false;
    };
    if (std::none_of(edits.begin(), edits.end(), [](auto& e) { return e.side == 1; }) ||
        std::none_of(edits.begin(), edits.end(), [](auto& e) { return e.side == 2; })) return {};
    for (std::size_t k = 2; k <= edits.size(); ++k)
        if (search(search, 0, k, 0)) break;
    return witness;
}

string array_json(const Strings& values) {
    string s = "[";
    for (auto& value : values) {
        if (s.size() > 1) s += ",";
        s += detail::plot_json_string(value);
    }
    return s + "]";
}
} // namespace

Strings failures(const crate::Proof& proof) {
    Strings result;
    for (const auto& b : proof.bounds)
        if (b.actual > b.limit) result.push_back(b.domain + "/" + b.assumption + "/" + b.consumer + "/" + b.resource);
    return result;
}

string Result::json() const {
    string box = "null";
    if (copper_box_nm) {
        auto [x1, y1, x2, y2] = *copper_box_nm;
        box = "[" + to_string(x1) + "," + to_string(y1) + "," + to_string(x2) + "," + to_string(y2) + "]";
    }
    return "{\"status\":\"" + string(conflict.empty() ? "clean" : "conflict") +
           "\",\"conflict\":" + detail::plot_json_string(conflict) + ",\"witness\":" + array_json(witness) +
           ",\"copper_box_nm\":" + box + ",\"library_warnings\":" + array_json(library_warnings) +
           ",\"reconciled\":" + array_json(reconciled) + ",\"repaired\":" + array_json(repaired) + "}\n";
}

Result three_way(const Design& base, const Design& ours, const Design& theirs, const Options& opt) {
    Result result;
    if (!opt.threads || opt.threads > 1024) throw std::invalid_argument("Invalid thread count.");
    try {
        const bool swapped = std::tie(ours.primary, ours.companion) > std::tie(theirs.primary, theirs.companion);
        // Parse independent snapshots concurrently. Consume errors and
        // allocate names in canonical order, irrespective of completion.
        const auto mode = opt.threads > 1 ? std::launch::async : std::launch::deferred;
        auto second = std::async(mode, [&] { return trees(swapped ? ours : theirs); });
        auto old = trees(base), a = trees(swapped ? theirs : ours), b = second.get();
        if (old.size() != a.size() || old.size() != b.size()) throw Conflict{"Incomplete companion set."};
        for (std::size_t i = 0; i < old.size(); ++i)
            if (old[i].head() != a[i].head() || old[i].head() != b[i].head())
                throw Conflict{"Different file types."};
        reconcile(old, a, b, result);
        Combine combine;
        auto candidate = combine.apply(old, a, b);
        auto checked = verify(candidate, opt);
        if (checked.issues.empty() && checked.libraries.empty()) {
            result.output = std::move(candidate);
            return result;
        }
        auto left = verify(ours, opt), right = verify(theirs, opt);
        if (!left.issues.empty()) throw Conflict{"ours/" + *left.issues.begin()};
        if (!right.issues.empty()) throw Conflict{"theirs/" + *right.issues.begin()};
        auto library_check = [&](const Checks& c) {
            auto allowed = left.libraries;
            allowed.insert(right.libraries.begin(), right.libraries.end());
            for (auto& warning : c.libraries) {
                auto it = allowed.find(warning);
                if (it == allowed.end()) throw Conflict{warning};
                allowed.erase(it);
            }
        };
        library_check(checked);
        result.library_warnings.assign(checked.libraries.begin(), checked.libraries.end());
        if (!checked.copper.empty()) {
            Set added;
            const auto board = old.front().head() == "kicad_pcb" ? 0u : 1u;
            for (auto& e : combine.edits) {
                auto id = e.path.substr(e.path.rfind('/') + 1);
                if (e.path == "kicad_pcb/segment/" + id || e.path == "kicad_pcb/via/" + id)
                    added.insert(id);
            }
            for (auto& n : old.at(board).items) added.erase(field(n, "uuid"));
            Nm gap = 201000;
            if (!opt.project.empty()) {
                auto rules = parse_kicad_project_rules(opt.project);
                gap = std::max(gap, nm(rules.board_rules.min_clearance_um.value_or(0) / 1000.) + 1000);
                for (auto& net : rules.net_classes)
                    gap = std::max(gap, nm(net.clearance_um.value_or(0) / 1000.) + 1000);
            }
            auto trial = candidate;
            auto moved = repair(board ? trial.companion : trial.primary, checked.copper, added, gap, result);
            if (!moved.empty()) {
                auto after = verify(trial, opt);
                library_check(after);
                if (after.issues.empty()) {
                    result.repaired = std::move(moved);
                    result.output = std::move(trial);
                    return result;
                }
            }
        }
        if (!checked.issues.empty()) {
            result.conflict = *checked.issues.begin();
            result.witness = minimum(old, a, b, combine.edits, result.conflict, opt, swapped);
        } else result.output = std::move(candidate);
    } catch (const Conflict& conflict) {
        result.conflict = conflict.path;
    }
    return result;
}

int run(const Paths& files, const Paths& companion, const string& project, const string& report,
        unsigned threads, std::ostream& out, std::ostream& err) {
    try {
        Options opt;
        opt.threads = threads;
        const bool paired = !companion.base.empty() || !companion.ours.empty() ||
                            !companion.theirs.empty() || !companion.out.empty();
        std::vector<detail::FileUpdate> updates;
        std::vector<fs::path> inputs;
        for (auto p : {&files, &companion}) {
            if (p == &companion && !paired) break;
            if (p->base.empty() || p->ours.empty() || p->theirs.empty() || p->out.empty())
                throw std::invalid_argument("Supply all four paths for each file.");
            inputs.insert(inputs.end(), {p->base, p->ours, p->theirs});
            updates.emplace_back(p->out);
        }
        if (!report.empty()) updates.emplace_back(report);
        fs::path pro = project.empty() ? files.ours : project;
        pro.replace_extension(".kicad_pro");
        auto dru = fs::path(pro).replace_extension(".kicad_dru");
        if (!project.empty() && fs::path(project).extension() != ".kicad_pro")
            throw std::invalid_argument("Supply a .kicad_pro file.");
        if (!project.empty() || fs::exists(pro)) {
            opt.project = read(pro);
            rule_json::Value parsed;
            string error;
            if (!detail::StrictJsonParser(opt.project).parse(parsed, error) || parsed.kind != rule_json::Kind::Object)
                throw std::invalid_argument("Invalid project file. " + error);
        }
        if (fs::exists(dru)) opt.rules = read(dru);
        if (project.empty()) {
            for (auto& path : {files.base, files.theirs}) {
                for (auto ext : {".kicad_pro", ".kicad_dru"}) {
                    auto sidecar = fs::path(path).replace_extension(ext);
                    const auto& expected = ext == std::string_view(".kicad_pro") ? opt.project : opt.rules;
                    if (fs::exists(sidecar) ? read(sidecar) != expected : !expected.empty())
                        throw std::invalid_argument("Project rules differ. Supply --merge-project.");
                    inputs.push_back(sidecar);
                }
            }
        }
        inputs.insert(inputs.end(), {pro, dru});
        auto same = [](const fs::path& x, const fs::path& y) {
            return fs::weakly_canonical(fs::absolute(x)) == fs::weakly_canonical(fs::absolute(y)) ||
                   (fs::exists(x) && fs::exists(y) && fs::equivalent(x, y));
        };
        const std::size_t file_count = paired ? 6 : 3;
        for (std::size_t i = 0; i < updates.size(); ++i) {
            for (std::size_t j = 0; j < inputs.size(); ++j)
                if (same(updates[i].path, inputs[j]) && (j != i * 3 + 1 || j >= file_count))
                    throw std::invalid_argument("Separate the output and input paths.");
            inputs.push_back(updates[i].path);
        }
        auto load = [&](const string& x, const string& y) {
            return Design{read(x), paired ? read(y) : ""};
        };
        const auto result = three_way(load(files.base, companion.base), load(files.ours, companion.ours),
                                      load(files.theirs, companion.theirs), opt);
        const auto json = result.json();
        if (!report.empty()) updates.back().candidate = &json;
        if (result.conflict.empty()) {
            updates.front().candidate = &result.output.primary;
            if (paired) updates[1].candidate = &result.output.companion;
            detail::publish_files(updates, {});
        } else if (!report.empty()) detail::publish_files({&updates.back(), 1}, {});
        out << json;
        return result.conflict.empty() ? 0 : 1;
    } catch (const std::exception& e) {
        err << "Merge check failed. " << e.what() << '\n';
        return 2;
    }
}
} // namespace kr::merge
