// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/eagle_reader.hpp"

#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <set>
#include <stdexcept>

#include "kr/board_input.hpp"

namespace kr {
namespace {
using F = InputFact;
using S = InputState;
using View = std::string_view;

[[noreturn]] void invalid(const std::string& message) {
    throw std::invalid_argument("input.eagle: " + message);
}

constexpr View space = " \r\n\t";

void skip_space(View& in) {
    in.remove_prefix(std::min(in.size(), in.find_first_not_of(space)));
}

bool take(View& in, View token) {
    if (!in.starts_with(token)) return false;
    in.remove_prefix(token.size());
    return true;
}

void comments(View& in) {
    skip_space(in);
    while (take(in, "<!--")) {
        const auto end = in.find("--");
        if (end == View::npos || !in.substr(end).starts_with("-->")) invalid("Invalid XML comment");
        in.remove_prefix(end + 3);
        skip_space(in);
    }
}

View document(View in) {
    take(in, "\xef\xbb\xbf");
    skip_space(in);
    if (in.starts_with("<?xml") && in.size() > 5 && space.find(in[5]) != View::npos) {
        const auto end = in.find("?>");
        if (end == View::npos || in.substr(5, end - 5).find('<') != View::npos) invalid("Invalid XML declaration");
        in.remove_prefix(end + 2);
    }
    comments(in);
    return in;
}

// Only the five built-in XML references. There is no DTD, entity expansion,
// namespace, processing instruction, file or URL resolver in this grammar.
std::string decode(View value) {
    std::string result;
    while (!value.empty()) {
        const auto n = value.find('&');
        result.append(value.substr(0, n));
        if (n == View::npos) break;
        value.remove_prefix(n);
        if (take(value, "&amp;")) result += '&';
        else if (take(value, "&quot;")) result += '"';
        else if (take(value, "&lt;")) result += '<';
        else if (take(value, "&gt;")) result += '>';
        else if (take(value, "&apos;")) result += '\'';
        else invalid("Unsupported XML reference");
    }
    return result;
}

struct Node {
    View tag;
    std::map<View, std::string> attrs;
    std::vector<Node> children;

    std::string get(View key, const char* fallback = nullptr) const {
        if (auto it = attrs.find(key); it != attrs.end()) return it->second;
        if (fallback) return fallback;
        invalid(std::string(tag) + " needs " + std::string(key));
    }

    const Node* child(View name) const {
        const Node* found = nullptr;
        for (const auto& node : children) {
            if (node.tag != name) continue;
            if (found) invalid("Duplicate " + std::string(name));
            found = &node;
        }
        return found;
    }

    const Node& require(View name) const {
        if (const auto* node = child(name)) return *node;
        invalid("Missing " + std::string(name));
    }
};

View xml_name(View& in) {
    const auto n = in.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-");
    if (!n || n == View::npos || n > 128) invalid("Invalid XML name or external declaration");
    const auto name = in.substr(0, n);
    in.remove_prefix(n);
    return name;
}

Node parse_node(View& in, InputBudget& budget, int depth = 0) {
    if (depth >= 48 || !take(in, "<")) invalid("Invalid XML element or depth");
    budget.expand(1, 1);
    Node node;
    node.tag = xml_name(in);
    while (true) {
        const auto before = in.size();
        skip_space(in);
        if (take(in, "/>")) return node;
        if (take(in, ">")) break;
        if (before == in.size()) invalid("Missing XML attribute separator");
        budget.expand(1, 1);
        const auto key = xml_name(in);
        skip_space(in);
        if (!take(in, "=")) invalid("Missing XML attribute value");
        skip_space(in);
        if (in.empty() || (in.front() != '"' && in.front() != '\'')) invalid("Missing XML quote");
        const char quote = in.front();
        in.remove_prefix(1);
        const auto end = in.find(quote);
        if (end == View::npos || end > 4096 || in.substr(0, end).find('<') != View::npos ||
            !node.attrs.emplace(key, decode(in.substr(0, end))).second)
            invalid("Invalid or duplicate XML attribute");
        in.remove_prefix(end + 1);
    }
    while (true) {
        comments(in);
        if (take(in, "</")) {
            if (xml_name(in) != node.tag) invalid("Mismatched XML tag");
            skip_space(in);
            if (!take(in, ">")) invalid("Missing XML end delimiter");
            return node;
        }
        if (in.starts_with('<')) {
            node.children.push_back(parse_node(in, budget, depth + 1));
        } else {
            const auto end = in.find('<');
            if (end == View::npos || (node.tag != "description" && node.tag != "text"))
                invalid("Unexpected XML text");
            (void)decode(in.substr(0, end));
            in.remove_prefix(end);
        }
    }
}

template <class T>
T number(View text) {
    T value{};
    auto [ptr, ec] = kr::from_chars_portable(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size() || !std::isfinite(value))
        invalid("Invalid number " + std::string(text));
    return value;
}

double length(View text, bool positive = true) {
    double scale = 1000;
    if (text.ends_with("mil")) {
        text.remove_suffix(3);
        scale = 25.4;
    } else if (text.ends_with("mm")) {
        text.remove_suffix(2);
    }
    const double um = number<double>(text) * scale;
    if (!valid_length_um(std::abs(um)) || (positive && um <= 0)) invalid("Invalid dimension");
    return um;
}

Vec2 point(const Node& node, View x = "x", View y = "y") {
    return {length(node.get(x), false), length(node.get(y), false)};
}

Transform transform(const Node& node) {
    const auto rot = node.get("rot", "R0");
    View token = rot;
    take(token, "S"); // Text orientation only.
    const bool mirror = take(token, "M");
    if (!take(token, "R")) invalid("Invalid rotation");
    const auto degrees = number<double>(token);
    if (std::abs(degrees) > 360) invalid("Rotation exceeds one turn");
    // EAGLE reflects the rotated object. Transform reflects first.
    return {point(node), mirror ? -degrees : degrees, mirror};
}

bool yes(const Node& node, View name, const char* fallback = "no") {
    const auto flag = node.get(name, fallback);
    if (flag != "yes" && flag != "no") invalid("Invalid " + std::string(name));
    return flag == "yes";
}

struct Reader {
    EagleInput input;
    Board& board = input.board;
    InputFacts& facts = board.input.emplace();
    InputBudget budget;
    std::map<std::pair<std::string, std::string>, int> pins;
    double edge = 0;

    void loss(F fact, const std::string& id, const std::string& message, S state = S::Unsupported) {
        if (facts.states[fact] != S::Unsupported) facts.states[fact] = state;
        facts.issues.push_back({fact, state, id, message});
    }

    void attributes(const Node& node, const std::string& id, std::initializer_list<View> allowed) {
        for (const auto& [key, value] : node.attrs)
            if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
                loss(F::Rules, id + "/@" + std::string(key), "Unsupported attribute");
    }

    void check(const Node& node, const std::string& id, std::initializer_list<View> allowed,
               std::initializer_list<View> children = {}) {
        attributes(node, id, allowed);
        for (const auto& child : node.children)
            if (std::find(children.begin(), children.end(), child.tag) == children.end())
                loss(F::Rules, id + "/" + std::string(child.tag), "Unsupported constraint");
    }

    void drawing_metadata(const Node& drawing) {
        check(drawing, "drawing", {}, {"settings", "grid", "layers", "board"});
        if (const auto* settings = drawing.child("settings")) {
            check(*settings, "drawing/settings", {}, {"setting"});
            for (const auto& item : settings->children)
                if (item.tag == "setting")
                    check(item, "drawing/settings/setting", {"alwaysvectorfont", "verticaltext"});
        }
        if (const auto* grid = drawing.child("grid"))
            check(*grid, "drawing/grid", {"distance", "unitdist", "unit", "style", "multiple", "display",
                                          "altdistance", "altunitdist", "altunit"});
    }

    int layer(int source) const {
        const auto it = input.layer_indices.find(source);
        if (it == input.layer_indices.end()) invalid("Unknown copper layer " + std::to_string(source));
        return it->second;
    }

    void layers(const Node& list) {
        attributes(list, "drawing/layers", {});
        std::map<int, std::string> active;
        std::set<std::string> names;
        for (const auto& node : list.children) {
            if (node.tag != "layer") invalid("Invalid layer list");
            const auto id = number<int>(node.get("number"));
            auto name = node.get("name");
            check(node, "layer/" + name, {"number", "name", "color", "fill", "active", "visible"});
            if (id < 1 || id > 16 || !yes(node, "active", "yes")) continue;
            if (name.empty() || !names.insert(name).second || !active.emplace(id, name).second)
                invalid("Duplicate or empty copper layer");
        }
        for (const auto& [id, name] : active) {
            input.layer_indices[id] = static_cast<int>(board.layers.size());
            board.layers.push_back({name});
        }
        if (!active.contains(1) || !active.contains(16)) loss(F::Layers, "layers", "Missing outer copper", S::Absent);
    }

    void rules(const Node& pcb) {
        board.default_width = board.default_clearance = 0;
        if (const auto* ruleset = pcb.child("designrules")) {
            attributes(*ruleset, "designrules", {"name"});
            for (const auto& node : ruleset->children) {
                if (node.tag == "description") {
                    check(node, "designrules/description", {"language"});
                    continue;
                }
                if (node.tag != "param") {
                    loss(F::Rules, "designrules/" + std::string(node.tag), "Unsupported constraint");
                    continue;
                }
                const auto name = node.get("name"), value = node.get("value");
                check(node, "designrules/" + name, {"name", "value"});
                if (!input.parameters.emplace(name, value).second) invalid("Duplicate rule " + name);
                if (name == "msWidth") board.default_width = length(value);
                else if (name == "mdCopperDimension") edge = length(value);
                else if (name == "mdWireWire" || name == "mdWirePad" || name == "mdWireVia" ||
                         name == "mdSmdWire" || name == "mdPadPad" || name == "mdPadVia" ||
                         name == "mdViaVia" || name == "mdSmdPad" || name == "mdSmdVia" || name == "mdSmdSmd")
                    board.default_clearance = std::max(board.default_clearance, length(value));
                else if (name == "layerSetup") {
                    View stack = value;
                    bool match = take(stack, "(");
                    for (const auto& [id, index] : input.layer_indices) {
                        if (index > 0 && !take(stack, "*") && !take(stack, "+")) match = false;
                        if (!take(stack, std::to_string(id))) match = false;
                    }
                    if (!match || stack != ")") loss(F::Layers, name, "Layer setup differs from active copper");
                } else loss(F::Rules, "designrules/" + name, "Unsupported design rule");
            }
        }
        for (const auto* key : {"layerSetup", "msWidth", "mdWireWire", "mdWirePad", "mdWireVia",
                                "mdSmdWire", "mdCopperDimension"})
            if (!input.parameters.contains(key))
                loss(F::Rules, std::string("designrules/") + key, "Missing routing rule", S::Absent);
        if (const auto* classes = pcb.child("classes")) {
            for (const auto& item : classes->children) {
                const auto id = item.get("number");
                check(item, "class/" + id, {"number", "name", "width", "drill"});
                if (item.tag != "class" || id != "0" || length(item.get("width", "0"), false) != 0 ||
                    length(item.get("drill", "0"), false) != 0)
                    loss(F::Rules, "class/" + id, "Unsupported class rule");
            }
        }
    }

    void outline(const Node& plain) {
        using Point = std::pair<double, double>;
        std::map<Point, std::vector<Point>> links;
        std::size_t index = 0;
        for (const auto& node : plain.children) {
            const auto id = "plain/" + std::string(node.tag) + "/" + std::to_string(++index);
            if (node.tag != "wire" || node.get("layer", "") != "20" || node.attrs.contains("curve")) {
                loss(F::Geometry, id, "Unsupported board object");
                continue;
            }
            check(node, id, {"x1", "y1", "x2", "y2", "width", "layer"});
            const auto a = point(node, "x1", "y1"), b = point(node, "x2", "y2");
            links[{a.x, a.y}].emplace_back(b.x, b.y);
            links[{b.x, b.y}].emplace_back(a.x, a.y);
            // The router has a separate edge option. Keep this source floor
            // even if the caller sets that option to zero.
            if (edge > 0) {
                Keepout boundary;
                boundary.shape = Shape::capsule(a, b, edge);
                boundary.name = id;
                board.keepouts.push_back(std::move(boundary));
            }
        }
        if (links.size() < 3 || std::any_of(links.begin(), links.end(), [](const auto& entry) {
                return entry.second.size() != 2 || entry.second[0] == entry.second[1];
            })) {
            loss(F::Outline, "plain/20", "Missing or open outline", S::Unknown);
            return;
        }
        const auto first = links.begin()->first;
        Point current = first, previous = first;
        std::vector<Vec2> loop;
        do {
            loop.push_back({current.first, current.second});
            const auto& next = links.at(current);
            const auto step = next[0] == previous ? next[1] : next[0];
            previous = current;
            current = step;
        } while (current != first);
        if (loop.size() != links.size()) {
            loss(F::Outline, "plain/20", "Multiple outline loops");
            return;
        }
        const auto n = loop.size();
        budget.expand(n, n);
        for (std::size_t i = 0; i < n; ++i) {
            const auto back = loop[(i + n - 1) % n] - loop[i];
            const auto next = loop[(i + 1) % n] - loop[i];
            if (cross(back, next) == 0 && dot(back, next) > 0) {
                loss(F::Outline, "plain/20", "Overlapping outline segments");
                return;
            }
            for (std::size_t j = i + 2; j < n; ++j) {
                if ((j + 1) % n != i && segments_intersect(loop[i], loop[i + 1], loop[j], loop[(j + 1) % n])) {
                    loss(F::Outline, "plain/20", "Crossed outline");
                    return;
                }
            }
        }
        board.boundaries.push_back(std::move(loop));
    }

    void pad(const Node& node, const std::string& ref, EagleElement& part) {
        Pad result;
        result.ref = ref;
        result.pin = node.get("name");
        const auto id = ref + "/" + result.pin;
        if (result.pin.empty() || !pins.emplace(std::make_pair(ref, result.pin), static_cast<int>(board.pads.size())).second)
            invalid("Duplicate or empty pad " + id);
        const auto local = transform(node);
        result.pos = part.placement.apply(local.offset);
        if (!valid_length_um(std::abs(result.pos.x)) || !valid_length_um(std::abs(result.pos.y)))
            invalid("Pad outside coordinate range " + id);
        if (node.tag == "smd") {
            check(node, id, {"name", "x", "y", "dx", "dy", "layer", "rot", "roundness"});
            const double x = length(node.get("dx")) / 2, y = length(node.get("dy")) / 2;
            int source = number<int>(node.get("layer"));
            if (source != 1 && source != 16) invalid("Invalid SMD layer " + id);
            if (part.placement.mirror_x != local.mirror_x) source = 17 - source;
            if (node.get("roundness", "0") != "0") loss(F::Geometry, id, "Rounded SMD corners");
            const auto shape = local.apply(Shape::rect(-x, -y, x, y));
            result.copper.push_back({layer(source), part.placement.apply(shape)});
        } else {
            check(node, id, {"name", "x", "y", "diameter", "drill", "rot", "shape"});
            const double drill = length(node.get("drill"));
            part.drills_um[result.pin] = drill;
            const auto shape = node.get("shape", "round");
            if (!node.attrs.contains("diameter") || (shape != "round" && shape != "square")) {
                loss(F::Geometry, id, "Automatic diameter or unsupported pad shape");
            } else {
                const double d = length(node.get("diameter"));
                if (drill >= d) invalid("Invalid drill " + id);
                const auto copper = shape == "round" ? Shape::circle(result.pos, d / 2)
                    : part.placement.apply(local.apply(Shape::rect(-d / 2, -d / 2, d / 2, d / 2)));
                result.copper.push_back({-1, copper});
            }
        }
        board.pads.push_back(std::move(result));
    }

    void parts(const Node& pcb) {
        std::map<std::pair<std::string, std::string>, const Node*> packages;
        if (const auto* libraries = pcb.child("libraries")) {
            for (const auto& lib : libraries->children) {
                if (lib.tag != "library") invalid("Invalid library");
                const auto name = lib.get("name");
                const auto id = "library/" + name;
                check(lib, id, {"name", "urn"}, {"description", "packages"});
                for (const auto& child : lib.children)
                    if (child.tag == "description") check(child, id + "/description", {"language"});
                const auto& list = lib.require("packages");
                attributes(list, id + "/packages", {});
                for (const auto& pkg : list.children) {
                    if (pkg.tag != "package" ||
                        !packages.emplace(std::make_pair(name, pkg.get("name")), &pkg).second)
                        invalid("Invalid or duplicate package");
                }
            }
        }
        for (const auto& item : pcb.require("elements").children) {
            const auto ref = item.get("name");
            if (item.tag != "element" || ref.empty() || input.elements.contains(ref)) invalid("Invalid element " + ref);
            check(item, ref, {"name", "library", "package", "value", "x", "y", "rot", "locked", "smashed"});
            auto& part = input.elements[ref];
            part.library = item.get("library");
            part.package = item.get("package");
            part.placement = transform(item);
            const auto found = packages.find({part.library, part.package});
            if (found == packages.end()) {
                loss(F::Geometry, ref, "Missing local package " + part.library + "/" + part.package, S::Absent);
                continue;
            }
            const auto& objects = found->second->children;
            budget.expand(objects.size(), 1);
            attributes(*found->second, ref + "/package", {"name", "urn", "library_version", "library_locally_modified"});
            std::size_t index = 0;
            for (const auto& obj : objects) {
                ++index;
                if (obj.tag == "pad" || obj.tag == "smd") pad(obj, ref, part);
                else if (obj.tag == "description") check(obj, ref + "/package/description", {"language"});
                else
                    loss(F::Geometry, ref + "/" + std::string(obj.tag) + "/" + std::to_string(index),
                         "Unsupported package object");
            }
        }
    }

    void via(const Node& node, int net, const std::string& id) {
        check(node, id, {"x", "y", "extent", "diameter", "drill", "shape", "locked"});
        const auto span = node.get("extent");
        const auto sep = span.find('-');
        if (sep == std::string::npos) invalid("Invalid span " + id);
        ViaPadstack stack;
        stack.name = id;
        stack.top = stack.layer_from = layer(number<int>(span.substr(0, sep)));
        stack.bot = stack.layer_to = layer(number<int>(span.substr(sep + 1)));
        if (stack.top >= stack.bot) invalid("Invalid span " + id);
        const int last = static_cast<int>(board.layers.size()) - 1;
        if (stack.top != 0 || stack.bot != last) {
            stack.kind = stack.top == 0 || stack.bot == last ? ViaKind::Blind : ViaKind::Buried;
            // Partial-via search can reuse a padstack even when Net::via is -1.
            loss(F::Rules, id, "Missing drill pair rules for a partial via", S::Absent);
        }
        if (!node.attrs.contains("diameter") || node.get("shape", "round") != "round") {
            loss(F::Geometry, id, "Automatic diameter or unsupported via shape");
            return;
        }
        stack.drill = length(node.get("drill"));
        stack.diameter = length(node.get("diameter"));
        if (stack.drill >= stack.diameter) invalid("Invalid drill " + id);
        board.fixed_vias.push_back({net, static_cast<int>(board.vias.size()), point(node), stack.kind,
                                    stack.top, stack.bot, yes(node, "locked")});
        board.vias.push_back(std::move(stack));
    }

    void signals(const Node& list) {
        std::set<std::string> names;
        for (const auto& signal : list.children) {
            const int ni = static_cast<int>(board.nets.size());
            auto& net = board.nets.emplace_back();
            net.name = signal.get("name");
            if (signal.tag != "signal" || net.name.empty() || !names.insert(net.name).second)
                invalid("Invalid signal " + net.name);
            net.width = net.min_width = board.default_width;
            net.clearance = board.default_clearance;
            attributes(signal, net.name, {"name", "class"});
            if (signal.get("class", "0") != "0")
                loss(F::Rules, net.name, "Unsupported signal constraint");
            std::size_t index = 0;
            for (const auto& obj : signal.children) {
                const auto id = net.name + "/" + std::string(obj.tag) + "/" + std::to_string(++index);
                if (obj.tag == "contactref") {
                    check(obj, id, {"element", "pad"});
                    const auto ref = obj.get("element"), name = obj.get("pad");
                    const auto it = pins.find({ref, name});
                    if (it == pins.end() || board.pads.at(static_cast<std::size_t>(it->second)).net != -1) {
                        loss(F::Nets, id, "Missing or duplicate contact " + ref + "/" + name, S::Unknown);
                        continue;
                    }
                    board.pads[static_cast<std::size_t>(it->second)].net = ni;
                    net.pads.push_back(it->second);
                } else if (obj.tag == "wire") {
                    check(obj, id, {"x1", "y1", "x2", "y2", "layer", "width", "locked", "curve"});
                    if (obj.attrs.contains("curve")) {
                        loss(F::Geometry, id, "Curved wire");
                        continue;
                    }
                    board.fixed_wires.push_back({ni, layer(number<int>(obj.get("layer"))), length(obj.get("width")),
                                                 {point(obj, "x1", "y1"), point(obj, "x2", "y2")}, yes(obj, "locked")});
                } else if (obj.tag == "via") {
                    via(obj, ni, id);
                } else if (obj.tag == "polygon") {
                    Plane plane;
                    plane.net = ni;
                    plane.layer = layer(number<int>(obj.get("layer")));
                    for (const auto& v : obj.children) {
                        if (v.tag == "vertex") plane.outline.push_back(point(v));
                        if (v.tag != "vertex" || v.attrs.contains("curve")) loss(F::Geometry, id, "Unsupported vertex");
                    }
                    board.planes.push_back(std::move(plane));
                    loss(F::Fills, id, "Polygon boundary has no actual fill", S::Unknown);
                    loss(F::Rules, id, "Cannot apply polygon pour constraints");
                } else loss(F::Geometry, id, "Unsupported signal object");
            }
        }
    }
};
}  // namespace

bool is_eagle_xml(View bytes) {
    try {
        const auto root = document(bytes);
        return root.starts_with("<eagle") && root.size() > 6 && View(" \t\r\n/>").find(root[6]) != View::npos;
    } catch (const std::invalid_argument&) {
        return false;
    }
}

EagleInput read_eagle_input(View bytes, std::string source, InputBudget budget) {
    budget.member(bytes.size(), bytes.size());
    if (!is_eagle_xml(bytes) || std::any_of(bytes.begin(), bytes.end(), [](unsigned char ch) {
            return ch < 32 && ch != '\n' && ch != '\r' && ch != '\t';
        })) invalid("Expected an EAGLE XML board");
    auto in = document(bytes);
    const auto root = parse_node(in, budget);
    comments(in);
    if (!in.empty()) invalid("Trailing XML data");
    const auto& drawing = root.require("drawing");
    const auto& pcb = drawing.require("board");
    if (drawing.child("schematic") || drawing.child("library")) invalid("Mixed EAGLE document types");

    Reader reader;
    reader.budget = budget;
    reader.input.version = root.get("version");
    reader.board.name = source;
    reader.board.resolution_unit = "mm";
    reader.board.resolution_value = 1000000;
    reader.facts.source = {std::move(source), input_sha256(bytes), "eagle_xml"};
    reader.facts.unit = "mm";
    reader.facts.precision_um = 0.001;
    for (auto fact : {F::Units, F::Layers, F::Geometry, F::Outline, F::Nets, F::Spans, F::Locks, F::Rules, F::Fills})
        reader.facts.states[fact] = S::Supplied;
    reader.loss(F::Materials, "board", "Missing thermal properties", S::Absent);
    reader.attributes(root, "eagle", {"version"});
    reader.drawing_metadata(drawing);
    reader.attributes(pcb, "board", {});
    for (const auto& node : root.children)
        if (node.tag != "drawing") reader.loss(F::Rules, "eagle/" + std::string(node.tag), "Unsupported section");
    for (const auto& node : pcb.children) {
        if (node.tag != "plain" && node.tag != "libraries" && node.tag != "elements" && node.tag != "signals" &&
            node.tag != "designrules" && node.tag != "classes" && node.tag != "description")
            reader.loss(F::Rules, "board/" + std::string(node.tag), "Unsupported board section");
        else if (node.tag == "description")
            reader.check(node, "board/description", {"language"});
        else if (node.tag != "designrules")
            reader.attributes(node, std::string(node.tag), {});
    }
    reader.layers(drawing.require("layers"));
    reader.rules(pcb);
    reader.outline(pcb.require("plain"));
    reader.parts(pcb);
    reader.signals(pcb.require("signals"));
    return std::move(reader.input);
}

}  // namespace kr
