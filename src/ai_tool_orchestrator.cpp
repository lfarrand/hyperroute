// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_tool_orchestrator.hpp"

#include "aperture_check.hpp"
#include "kr/ai_spatial_tools.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <exception>
#include <initializer_list>
#include <limits>
#include <queue>
#include <set>
#include <type_traits>

namespace kr::ai {
namespace {
using detail::plot_json_string;
using std::size_t;
using std::string;
using std::to_string;
using Action = SuggestedAction;
using Row = EngineeringEvidence;

struct Missing {
    string key, message;
    Action action = Action::SupplyBoardEvidence;
};

[[noreturn]] void missing_sheet() {
    throw Missing{"datasheet", "Add the indexed datasheet and page for this part.", Action::DropDatasheet};
}

void require(bool ok) {
    if (!ok) throw Missing{"board_evidence", "The selected board data is incomplete or ambiguous."};
}

string number(double x) {
    require(std::isfinite(x));
    char buffer[64];
    return {buffer, std::to_chars(buffer, buffer + sizeof(buffer), x).ptr};
}

// Board text never enters a grammar or a model message. Display only bounded
// identifiers. Reject brackets, control characters, markup and prose instead
// of stripping them and potentially aliasing another object's citation.
const string& label(const string& s) {
    require(!s.empty() && s.size() <= 128 &&
            s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                "0123456789_+-./@%~") == string::npos);
    return s;
}

const Pad& pin(const Board& b, size_t id, Row& row) {
    const auto& p = b.pads.at(id);
    require(p.ref.find('.') == string::npos && p.pin.find('.') == string::npos);
    row.citations.push_back("[" + label(p.ref) + ".pin" + label(p.pin) + "]");
    CitationTarget target{"pad", id, p.ref, p.pin};
    if (p.net >= 0) target.net = label(b.nets.at(p.net).name);
    target.position = p.pos;
    target.bounds = ai_spatial::pad_bounds(p);
    row.targets.push_back(std::move(target));
    return p;
}

// Each alternative is a complete typed JSON frame. Numeric IDs index trusted
// objects, never model-supplied measurements, circuit text, paths or edits.
struct Frame {
    string name, args;
    string json() const {
        return "{\"tool\":\"" + name + "\",\"args\":{" + args + "}}";
    }
};

string endpoints(PadPair pair) {
    return "\"from\":" + to_string(pair.first) + ",\"to\":" + to_string(pair.second);
}

string obstacle(Obstacle item) {
    static constexpr std::array names{"pad", "wire", "keepout"};
    return "{\"" + string(names.at(static_cast<size_t>(item.kind))) + "\":" + to_string(item.index) + "}";
}

Frame frame(const EngineeringCall& call) {
    return std::visit([]<class T>(const T& arg) -> Frame {
        if constexpr (std::is_same_v<T, Topology>)
            return {"query_net_topology", endpoints(arg.endpoints)};
        if constexpr (std::is_same_v<T, Distance>) {
            string args = endpoints(arg.endpoints);
            if (arg.return_pads) args += ",\"return\":{" + endpoints(*arg.return_pads) + "}";
            return {"measure_pad_distance", args};
        }
        if constexpr (std::is_same_v<T, TraceImpedance>)
            return {"compute_trace_impedance", "\"trace\":" + to_string(arg.trace)};
        if constexpr (std::is_same_v<T, Clearance>)
            return {"check_clearance", "\"a\":" + obstacle(arg.a) + ",\"b\":" + obstacle(arg.b) +
                    ",\"minimum_um\":" + number(arg.minimum_um)};
        if constexpr (std::is_same_v<T, NgspiceProbe>)
            return {"run_ngspice_probe", "\"circuit\":" + to_string(arg.circuit) +
                    ",\"max_steps\":" + to_string(arg.max_steps)};
        if constexpr (std::is_same_v<T, Datasheet>) {
            static constexpr std::array names{"pin", "abs_max", "thermal"};
            return {"extract_datasheet_table", "\"part\":" + to_string(arg.part) + ",\"table\":\"" +
                    names.at(static_cast<size_t>(arg.table)) + "\",\"row\":" + to_string(arg.row)};
        }
        if constexpr (std::is_same_v<T, Derating>)
            return {"check_bom_derating", "\"mission\":" + to_string(arg.mission)};
        if constexpr (std::is_same_v<T, DrcCopy>)
            return {"run_drc_copy", "\"edit\":" + to_string(arg.edit)};
    }, call);
}

// Breadth-first traversal of the logical netlist. Expand a net once and break
// ties by pad index. Never infer a short through an arbitrary component.
void execute(const EngineeringHost& h, Topology q, Row& row) {
    const auto& b = h.board;
    const auto [start, end] = q.endpoints;
    const size_t count = b.pads.size();
    require(start < count && end < count);
    std::vector<std::vector<size_t>> nets(b.nets.size()), links(count);
    for (size_t i = 0; i < count; ++i)
        if (b.pads[i].net >= 0) nets.at(b.pads[i].net).push_back(i);
    for (auto [a, z] : h.links) {
        links.at(a).push_back(z);
        links.at(z).push_back(a);
    }
    std::vector<size_t> parent(count, count);
    std::queue<size_t> pending;
    pending.push(start);
    parent[start] = start;
    while (!pending.empty() && parent[end] == count) {
        const auto here = pending.front();
        pending.pop();
        auto& peers = nets.at(b.pads[here].net);
        auto& adjacent = links[here];
        adjacent.insert(adjacent.end(), peers.begin(), peers.end());
        peers.clear();
        std::sort(adjacent.begin(), adjacent.end());
        for (auto next : adjacent) {
            if (parent[next] != count) continue;
            parent[next] = here;
            pending.push(next);
        }
    }
    require(parent[end] != count);
    std::vector<size_t> path;
    for (auto i = end; i != start; i = parent[i]) path.push_back(i);
    path.push_back(start);
    std::reverse(path.begin(), path.end());
    require(path.size() <= 128);
    for (auto i : path) {
        const auto& p = pin(b, i, row);
        row.facts.fields.emplace("net_" + to_string(row.citations.size()), label(b.nets.at(p.net).name));
    }
    row.facts.numbers["hops"] = {static_cast<double>(path.size() - 1), "1"};
}

void execute(const EngineeringHost& h, Distance q, Row& row) {
    const auto& b = h.board;
    const auto [from, to] = q.endpoints;
    const auto& a = pin(b, from, row);
    const auto& z = pin(b, to, row);
    auto& result = row.facts.numbers;
    auto delta = z.pos - a.pos;
    result["euclidean"] = {norm(delta) / 1000, "mm"};
    result["manhattan"] = {(std::abs(delta.x) + std::abs(delta.y)) / 1000, "mm"};
    if (!q.return_pads) return;
    const auto [back, end] = *q.return_pads;
    const auto& c = pin(b, back, row);
    const auto& d = pin(b, end, row);
    require(a.ref != z.ref && z.ref == c.ref && d.ref == a.ref && a.net != c.net);
    const auto supply = ai_spatial::routed_pad_length_um(b, from, to);
    const auto ret = ai_spatial::routed_pad_length_um(b, back, end);
    require(supply && ret);
    // Planar routed legs plus straight package closures, excluding barrel height.
    result["loop_perimeter"] = {(*supply + *ret + norm(c.pos - z.pos) + norm(a.pos - d.pos)) / 1000, "mm"};
}

void execute(const EngineeringHost& h, TraceImpedance q, Row& row) {
    const auto& t = h.traces.at(q.trace);
    const auto z = solve_impedance(t.geometry, t.width_um, t.gap_um);
    if (!z.ok || (t.gap_um && !z.z_diff_ohm))
        throw Missing{"stackup", "Check the layer stack and the impedance model's validity bounds."};
    row.targets.push_back({"trace", q.trace});
    row.citations.push_back("[trace:" + to_string(q.trace) + "]");
    row.facts.numbers["z0"] = {z.z0_ohm, "Ohm"};
    if (z.z_diff_ohm) row.facts.numbers["zdiff"] = {*z.z_diff_ohm, "Ohm"};
}

std::vector<LayerShape> shapes(const Board& b, Obstacle o, Row& row) {
    if (o.kind == Obstacle::Kind::Pad) return pin(b, o.index, row).copper;
    if (o.kind == Obstacle::Kind::Keepout) {
        const auto& k = b.keepouts.at(o.index);
        row.citations.push_back("[keepout:" + to_string(o.index) + "]");
        CitationTarget target{"keepout", o.index};
        target.bounds = k.shape.bbox();
        row.targets.push_back(std::move(target));
        return {{k.layer, k.shape}};
    }
    const auto& w = b.fixed_wires.at(o.index);
    require(w.width > 0 && std::isfinite(w.width) && !w.pts.empty());
    row.citations.push_back("[wire:" + to_string(o.index) + "]");
    CitationTarget target{"wire", o.index};
    if (w.net >= 0) target.net = label(b.nets.at(w.net).name);
    Box bounds;
    for (auto point : w.pts) bounds.add(point);
    target.bounds = bounds.inflated(w.width / 2);
    row.targets.push_back(std::move(target));
    std::vector<LayerShape> out;
    if (w.pts.size() == 1) out.push_back({w.layer, Shape::circle(w.pts.front(), w.width / 2)});
    for (size_t i = 1; i < w.pts.size(); ++i)
        out.push_back({w.layer, Shape::capsule(w.pts[i - 1], w.pts[i], w.width / 2)});
    return out;
}

void execute(const EngineeringHost& h, Clearance q, Row& row) {
    require(q.a != q.b && q.minimum_um >= 0 &&
            !(q.a.kind == Obstacle::Kind::Keepout && q.b.kind == Obstacle::Kind::Keepout));
    const auto a = shapes(h.board, q.a, row);
    const auto b = shapes(h.board, q.b, row);
    double gap = std::numeric_limits<double>::infinity();
    for (const auto& x : a)
        for (const auto& y : b)
            if (x.layer == -1 || y.layer == -1 || x.layer == y.layer)
                gap = std::min(gap, dist_shape_shape(x.shape, y.shape));
    require(std::isfinite(gap) && gap < 1e300);
    row.facts.numbers["clearance"] = {gap / 1000, "mm"};
    row.facts.numbers["required"] = {q.minimum_um / 1000, "mm"};
    row.facts.fields["status"] = gap > kZeroGap && gap >= q.minimum_um ? "pass" : "violation";
}

void execute(const EngineeringHost& h, NgspiceProbe q, Row& row) {
    if (!h.ngspice || !q.max_steps || q.max_steps > ai_reasoning::Budgets{}.max_spice_steps)
        throw Missing{"circuit", "Select a bounded offline circuit probe.", Action::RunProbe};
    auto result = h.ngspice(h.board, q);
    if (!result || !result->steps_used || result->steps_used > q.max_steps || result->numbers.empty())
        throw Missing{"converged_probe", "The circuit probe returned no verified result.", Action::RunProbe};
    row.targets.push_back({"circuit", q.circuit});
    row.citations.push_back("[circuit:" + to_string(q.circuit) + "]");
    row.facts.numbers = std::move(result->numbers);
}

void execute(const EngineeringHost& h, Datasheet q, Row& row) {
    if (!h.lookup) missing_sheet();
    const auto cell = h.lookup(q);
    if (!cell || cell->key.part != q.part || cell->key.table != q.table || cell->key.row != q.row ||
        !cell->page || !cell->file.ends_with(".pdf") || cell->file.find('/') != string::npos)
        missing_sheet();
    row.citations.push_back("[" + label(cell->file) + " p." + to_string(cell->page) + "]");
    CitationTarget target{"datasheet", q.part};
    target.file = cell->file;
    target.page = cell->page;
    row.targets.push_back(std::move(target));
    const auto& field = label(cell->field);
    if (auto* value = std::get_if<ai_reasoning::Quantity>(&cell->value))
        row.facts.numbers[field] = *value;
    else {
        if (q.table != Table::Pin) missing_sheet();
        row.facts.fields[field] = label(std::get<string>(cell->value));
    }
}

void execute(const EngineeringHost& h, Derating q, Row& row) {
    const auto& mission = h.missions.at(q.mission);
    const auto report = ComponentStressDeratingAnalyzer::analyze({&mission, 1}, h.policy);
    require(!report.parts.empty());
    const auto& part = report.parts.front();
    require(part.reference.find('.') == string::npos);
    for (const auto& reason : part.missing) {
        if (reason.starts_with("waveform") || reason.starts_with("incomplete_") || reason == "clamp_probe")
            throw Missing{reason, "Supply a complete operating waveform for this part.", Action::RunProbe};
        if (reason == "class_policy" || reason == "component_class")
            throw Missing{reason, "Select the component class and its derating policy."};
    }
    if (!part.missing.empty()) missing_sheet();
    row.citations.push_back("[" + label(part.reference) + "]");
    CitationTarget target{"component", q.mission, part.reference};
    Box bounds;
    for (const auto& pad : h.board.pads) {
        if (pad.ref != part.reference) continue;
        if (auto copper = ai_spatial::pad_bounds(pad)) bounds.add(*copper);
    }
    if (!bounds.empty()) target.bounds = bounds;
    row.targets.push_back(std::move(target));
    for (const auto& check : part.checks) {
        const auto& metric = check.metric;
        string unit;
        if (metric == "temperature_c") unit = "C";
        else if (metric == "voltage_v") unit = "V";
        else if (metric == "current_a") unit = "A";
        else if (metric == "power_w") unit = "W";
        else continue;
        row.facts.numbers[metric] = {check.measured, unit};
        row.facts.numbers[metric + "_rated"] = {check.rated, unit};
        row.facts.numbers[metric + "_derated"] = {check.derated, unit};
    }
    row.facts.fields["status"] = part.status == StressStatus::Pass ? "pass" :
        part.status == StressStatus::DeratingWarn ? "warning" : "violation";
}

void execute(const EngineeringHost& h, DrcCopy q, Row& row) {
    const Missing failure{"copy_drc", "Review the proposed edit and rerun DRC on a copy.", Action::ReviewEdit};
    if (!h.drc || !h.apply_edit) throw failure;
    auto copy = h.board;
    auto before = h.drc(copy);
    if (!before || !h.apply_edit(copy, q.edit)) throw failure;
    auto after = h.drc(copy);
    if (!after || std::find(before->begin(), before->end(), "") != before->end() ||
        std::find(after->begin(), after->end(), "") != after->end()) throw failure;
    // Equal counts can hide a new violation. Compare identities and multiplicities.
    std::sort(before->begin(), before->end());
    std::sort(after->begin(), after->end());
    bool safe = std::includes(before->begin(), before->end(), after->begin(), after->end());
    row.targets.push_back({"edit", q.edit});
    row.citations.push_back("[edit:" + to_string(q.edit) + "]");
    row.facts.fields["status"] = safe ? "no_regression" : "regression";
    row.facts.numbers["before"] = {static_cast<double>(before->size()), "1"};
    row.facts.numbers["after"] = {static_cast<double>(after->size()), "1"};
}

string final_frame(size_t count) {
    string frame = "{\"final\":{\"cite\":[";
    for (size_t i = 1; i <= count; ++i) {
        if (i > 1) frame += ',';
        frame += to_string(i);
    }
    return frame + "]}}";
}

bool mentions(const string& text, std::initializer_list<std::string_view> words) {
    return std::any_of(words.begin(), words.end(), [&](auto word) { return text.find(word) != string::npos; });
}

void prerequisites(const EngineeringQuestion& question, const EngineeringHost& host) {
    auto text = question.text;
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (question.requires_3d_em || mentions(text, {"palace", "openems", "pypeec", "3d em",
                                                  "3-d em", "3d electromagnetic", "full wave",
                                                  "full-wave", "fullwave", "far field", "far-field",
                                                  "radiation pattern", "radiated emissions"}))
        throw Missing{"3d_em", "A planar calculation cannot verify this field solution. Run a 3D EM cutout.",
                      Action::Run3dEmCutout};
    // Refuse a missing required page before decoding or running another tool.
    bool granted = false;
    for (const auto& grant : question.grants) {
        const auto* sheet = std::get_if<Datasheet>(&grant.call);
        if (!sheet || !grant.required) continue;
        if (!host.lookup || !host.lookup(*sheet)) missing_sheet();
        granted = true;
    }
    if (!granted && (question.requires_datasheet ||
        mentions(text, {"datasheet", "data sheet", "absolute maximum", "abs max", "abs-max", "abs_max"})))
        missing_sheet();
}

void verify(const Row& row) {
    require(!row.citations.empty() && (!row.facts.numbers.empty() || !row.facts.fields.empty()));
    for (const auto& [metric, quantity] : row.facts.numbers) {
        label(metric);
        label(quantity.unit);
        require(std::isfinite(quantity.value));
    }
}

// Emit an allowlist, then use byte equality against those same alternatives
// even if the sampler is faulty. No permissive JSON parser, duplicate keys,
// ignored suffixes or opportunity to cite a previous turn.
void drive(const EngineeringQuestion& q, const EngineeringHost& host,
           const EngineeringToolOrchestrator::Decode& decode, EngineeringAnswer& out,
           const ObserveTool& observe, std::stop_token stop) {
    prerequisites(q, host);
    require(decode && !q.grants.empty() && q.grants.size() <= 64 && q.text.size() <= 16384);
    std::vector<Frame> frames;
    std::set<string> unique;
    size_t required = 0;
    for (const auto& grant : q.grants) {
        frames.push_back(frame(grant.call));
        require(unique.insert(frames.back().json()).second);
        if (grant.required) ++required;
    }

    const size_t budget = std::min(q.max_steps, ai_reasoning::hard_step_limit);
    std::vector<bool> used(frames.size());
    std::vector<Row> records;
    string prompt = "Choose one listed JSON frame. Cite the verified results when complete.\nQuestion: " +
                    plot_json_string(q.text) + "\n";
    while (!stop.stop_requested() && out.steps < budget && required < budget - out.steps) {
        string grammar = "root ::= ";
        string options;
        auto allow = [&](const string& json) {
            if (!options.empty()) grammar += " | ";
            grammar += plot_json_string(json);
            options += json + "\n";
        };
        string final;
        if (!required && !records.empty()) {
            final = final_frame(records.size());
            allow(final);
        }
        std::vector<size_t> choices;
        for (size_t i = 0; i < frames.size(); ++i) {
            if (used[i] || budget - out.steps <= 1) continue;
            if (!q.grants[i].required && required + 1 >= budget - out.steps) continue;
            allow(frames[i].json());
            choices.push_back(i);
        }
        if (options.empty()) break;
        ++out.steps;
        const auto answer = decode(prompt + options, grammar + "\n");
        if (!final.empty() && answer == final) {
            out.evidence = std::move(records);
            out.abstained = false;
            return;
        }
        auto selected = std::find_if(choices.begin(), choices.end(),
                                     [&](size_t i) { return answer == frames[i].json(); });
        if (selected == choices.end())
            throw Missing{"verified_frame", "The response did not match an approved call or current citation."};
        const auto i = *selected;
        const auto& grant = q.grants[i];
        used[i] = true;
        if (grant.required) --required;
        Row row{i, frames[i].name, {}, {}};
        if (stop.stop_requested()) return;
        if (observe) observe(ToolStage::Start, frames[i].args, row);
        if (stop.stop_requested()) return;
        if (observe) observe(ToolStage::Progress, frames[i].args, row);
        if (stop.stop_requested()) return;
        std::visit([&](auto arg) { execute(host, arg, row); }, grant.call);
        if (stop.stop_requested()) return;
        verify(row);
        require(verified_targets(row, host, grant.call));
        if (observe && !stop.stop_requested()) observe(ToolStage::Complete, frames[i].args, row);
        // Never feed arbitrary net names, component values, comments, sheet
        // cells or adapter text back to the decoder. Only host IDs and numbers.
        prompt += "Verified " + to_string(records.size() + 1) + " " + answer + " <numbers>";
        for (const auto& entry : row.facts.numbers) prompt += " " + number(entry.second.value);
        prompt += " </numbers>\n";
        records.push_back(std::move(row));
    }
    throw Missing{"step_budget", "The step budget is too small to verify every required result."};
}
}  // namespace

EngineeringAnswer EngineeringToolOrchestrator::measure_distance(const Board& board, Distance query) {
    EngineeringQuestion question{"Measure pad distance", {{query}}, 2};
    return run(question, EngineeringHost{board}, [&, first = true](auto, auto) mutable {
        return std::exchange(first, false) ? frame(query).json() : final_frame(1);
    });
}

EngineeringAnswer EngineeringToolOrchestrator::run(const EngineeringQuestion& q, const EngineeringHost& host,
                                                    const Decode& decode, const ObserveTool& observe, std::stop_token stop) {
    EngineeringAnswer out;
    try {
        drive(q, host, decode, out, observe, stop);
    } catch (const Missing& m) {
        out.missing_evidence = m.key;
        out.explanation = m.message;
        out.suggested_actions.push_back(m.action);
    } catch (const std::exception&) {
        out.missing_evidence = "tool_result";
        out.explanation = "The selected item or offline tool result could not be verified.";
        out.suggested_actions.push_back(Action::SupplyBoardEvidence);
    }
    return out;
}

string EngineeringAnswer::json() const {
    static constexpr std::array actions{"drop_datasheet", "run_3d_em_cutout", "supply_board_evidence",
                                        "run_probe", "review_edit"};
    string out = "{\"steps\":" + to_string(steps) + ",\"abstained\":";
    out += abstained ? "true" : "false";
    out += ",\"missing_evidence\":" + plot_json_string(missing_evidence) +
           ",\"explanation\":" + plot_json_string(explanation) + ",\"suggested_actions\":[";
    for (size_t i = 0; i < suggested_actions.size(); ++i) {
        if (i) out += ',';
        out += plot_json_string(actions.at(static_cast<size_t>(suggested_actions[i])));
    }
    out += "],\"buttons\":[";
    auto button = [&](const char* id, const char* title) {
        if (out.back() != '[') out += ',';
        out += "{\"id\":" + plot_json_string(id) + ",\"label\":" + plot_json_string(title) + "}";
    };
    for (auto action : suggested_actions) {
        switch (action) {
        case Action::DropDatasheet: button("attach_datasheet", "Attach datasheet"); break;
        case Action::Run3dEmCutout:
            button("run_palace", "Run Palace 3D EM cutout");
            button("run_openems", "Run openEMS");
            button("run_pypeec", "Run PyPEEC");
            break;
        case Action::SupplyBoardEvidence: button("select_board", "Select board data"); break;
        case Action::RunProbe: button("run_probe", "Run circuit probe"); break;
        case Action::ReviewEdit: button("review_edit", "Review edit"); break;
        }
    }
    out += "],\"evidence\":[";
    for (size_t i = 0; i < evidence.size(); ++i) {
        const auto& row = evidence[i];
        if (i) out += ',';
        out += "{\"grant\":" + to_string(row.grant) + ",\"tool\":" + plot_json_string(row.tool) +
               ",\"citations\":[";
        for (size_t j = 0; j < row.citations.size(); ++j) {
            if (j) out += ',';
            out += plot_json_string(row.citations[j]);
        }
        out += "],\"targets\":[";
        for (size_t j = 0; j < row.targets.size(); ++j) {
            const auto& t = row.targets[j];
            if (j) out += ',';
            out += "{\"citation\":" + plot_json_string(row.citations.at(j)) +
                   ",\"kind\":" + plot_json_string(t.kind) + ",\"index\":" + to_string(t.index);
            if (!t.ref.empty()) out += ",\"ref\":" + plot_json_string(t.ref);
            if (!t.pin.empty()) out += ",\"pin\":" + plot_json_string(t.pin);
            if (!t.net.empty()) out += ",\"net\":" + plot_json_string(t.net);
            if (t.page) out += ",\"file\":" + plot_json_string(t.file) + ",\"page\":" + to_string(t.page);
            if (t.position) out += ",\"x_um\":" + number(t.position->x) + ",\"y_um\":" + number(t.position->y);
            if (t.bounds) {
                const auto& b = *t.bounds;
                out += ",\"bbox_um\":[" + number(b.x0) + "," + number(b.y0) + "," +
                       number(b.x1) + "," + number(b.y1) + "]";
            }
            out += '}';
        }
        out += "],\"numbers\":{";
        for (const auto& [key, value] : row.facts.numbers) {
            if (out.back() != '{') out += ',';
            out += plot_json_string(key) + ":{\"value\":" + number(value.value) +
                   ",\"unit\":" + plot_json_string(value.unit) + "}";
        }
        out += "},\"fields\":{";
        for (const auto& [key, value] : row.facts.fields) {
            if (out.back() != '{') out += ',';
            out += plot_json_string(key) + ":" + plot_json_string(value);
        }
        out += "}}";
    }
    return out + "]}";
}

}  // namespace kr::ai
