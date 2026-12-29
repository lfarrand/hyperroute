// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/hr_asset_format.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <system_error>
#include <unordered_map>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace kr::hr_asset {
namespace {
namespace fs = std::filesystem;
using View = std::string_view;
using U64 = std::uint64_t;
using U32 = std::uint32_t;
using namespace std::string_view_literals;
constexpr std::array magic{
    ""sv, "HRSCH\0\r\n"sv, "HRSYM\0\r\n"sv, "HRFP_\0\r\n"sv, "HRLIB\0\r\n"sv, "HRPRO\0\r\n"sv};
constexpr std::array suffix{""sv, ".hr_sch"sv, ".hr_sym"sv, ".hr_fp"sv, ".hr_lib"sv, ".hr_pro"sv};
constexpr auto sentinel = "HREND\0\r\n"sv;
constexpr auto hex = "0123456789abcdef"sv;

void check(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}
void spend(std::size_t& remaining, std::size_t amount) {
    check(amount <= remaining, "asset decoding limit exceeded");
    remaining -= amount;
}
struct Budget {
    HrAssetLimits limits;
    std::size_t strings = limits.max_strings, nodes = limits.max_nodes,
                expanded = limits.max_uncompressed_bytes;
};
// Fixed charges bound small-record amplification without depending on the host ABI.
constexpr std::size_t sequence_charge = 192, property_charge = 128;

U32 crc(View bytes) {
    static constexpr auto table = [] {
        std::array<U32, 256> t{};
        for (U32 i = 0; i < 256; ++i) {
            U32 x = i;
            for (int j = 0; j < 8; ++j)
                x = (x >> 1) ^ ((x & 1) ? 0x82f63b78u : 0u);
            t[i] = x;
        }
        return t;
    }();
    U32 x = 0xffffffffu;
    for (unsigned char b : bytes)
        x = table[(x ^ b) & 255] ^ (x >> 8);
    return ~x;
}
void fixed(std::string& s, U64 x, int width) {
    for (int i = 0; i < width; ++i) {
        s.push_back(static_cast<char>(x & 255));
        x >>= 8;
    }
}
void var(std::string& s, U64 x) {
    while (x >= 128) {
        s.push_back(static_cast<char>((x & 127) | 128));
        x >>= 7;
    }
    s.push_back(static_cast<char>(x));
}
struct Reader {
    View rest;
    View take(std::size_t n) {
        check(n <= rest.size(), "truncated asset");
        auto v = rest.substr(0, n);
        rest.remove_prefix(n);
        return v;
    }
    unsigned byte() { return static_cast<unsigned char>(take(1)[0]); }
    U64 get(int width) {
        U64 x = 0;
        for (int i = 0; i < width; ++i)
            x |= U64(byte()) << (8 * i);
        return x;
    }
    U64 number() {
        U64 x = 0;
        for (int shift = 0;; shift += 7) {
            unsigned b = byte();
            check(shift != 63 || b == 1, "varint overflow");
            x |= U64(b & 127) << shift;
            if (b < 128) {
                check(!shift || b, "overlong varint");
                return x;
            }
        }
    }
    std::size_t count(std::size_t cap) {
        auto n = number();
        check(n <= cap, "invalid asset count");
        return static_cast<std::size_t>(n);
    }
    void end() const { check(rest.empty(), "trailing record bytes"); }
};

void utf8(View s) {
    Reader in{s};
    while (!in.rest.empty()) {
        unsigned b = in.byte();
        check(b != 0, "NUL in asset string");
        if (b < 128)
            continue;
        check(b >= 194 && b <= 244, "invalid UTF-8 lead");
        int n = b < 224 ? 1 : b < 240 ? 2 : 3;
        unsigned cp = b & (63u >> n);
        for (int i = 0; i < n; ++i) {
            unsigned c = in.byte();
            check((c & 192) == 128, "invalid UTF-8 continuation");
            cp = (cp << 6) | (c & 63);
        }
        check((n != 2 || cp >= 2048) && (n != 3 || cp >= 65536) && cp <= 0x10ffff &&
                  (cp < 0xd800 || cp > 0xdfff),
              "invalid UTF-8 scalar");
    }
}
std::string digest(View s) {
    auto hash = input_sha256(s);
    std::string raw;
    for (std::size_t i = 0; i < 64; i += 2)
        raw.push_back(static_cast<char>(hex.find(hash[i]) * 16 + hex.find(hash[i + 1])));
    return raw;
}

// Single-candidate hash chain, 64 KiB history. Matches can overlap.
std::string compress_block(View s) {
    std::vector<std::size_t> last(65536, View::npos);
    std::string out;
    std::size_t start = 0;
    auto literals = [&](std::size_t end) {
        while (start < end) {
            auto n = std::min<std::size_t>(128, end - start);
            out.push_back(static_cast<char>(n - 1));
            out.append(s.substr(start, n));
            start += n;
        }
    };
    for (std::size_t i = 0; i + 4 <= s.size();) {
        auto hash = (static_cast<U32>(Reader{s.substr(i)}.get(4)) * 2654435761u) >> 16;
        auto prev = std::exchange(last[hash], i);
        if (prev == View::npos || i - prev > 65535 || s.substr(prev, 4) != s.substr(i, 4)) {
            ++i;
            continue;
        }
        literals(i);
        std::size_t n = 4;
        while (n < 131 && i + n < s.size() && s[prev + n] == s[i + n])
            ++n;
        out.push_back(static_cast<char>(128 + n - 4));
        fixed(out, i - prev, 2);
        i += n;
        start = i;
    }
    literals(s.size());
    return out;
}
std::string decompress(View compressed, std::size_t size) {
    Reader in{compressed};
    std::string out;
    while (!in.rest.empty()) {
        auto code = in.byte();
        auto n = (code & 127) + (code < 128 ? 1 : 4);
        check(n <= size - out.size(), "oversize LZ block");
        if (code < 128)
            out.append(in.take(n));
        else {
            auto distance = static_cast<std::size_t>(in.get(2));
            check(distance && distance <= out.size(), "invalid LZ distance");
            for (unsigned k = 0; k < n; ++k)
                out.push_back(out[out.size() - distance]);
        }
    }
    check(out.size() == size, "short LZ block");
    return out;
}

// Emit concrete syntax, including original whitespace and escape spellings.
template <class Emit> void scan(Kind kind, View text, Budget& budget, Emit emit) {
    utf8(text);
    bool json = kind == Kind::project;
    auto s = text;
    if (s.starts_with("\xef\xbb\xbf")) {
        spend(budget.nodes, 1);
        emit(3, s.substr(0, 3));
        s.remove_prefix(3);
    }
    constexpr auto ws = " \t\r\n"sv;
    auto punctuation = json ? "{}[],:"sv : "()"sv;
    std::vector<char> stack;
    bool root = false, head = false;
    while (!s.empty()) {
        spend(budget.nodes, 1);
        char c = s.front();
        std::size_t n = 1;
        unsigned type = 0;
        if (ws.find(c) != View::npos) {
            n = std::min(s.size(), s.find_first_not_of(ws));
            type = 3;
        } else if (!json && (c == ';' || c == '#')) {
            n = std::min(s.size(), s.find_first_of("\r\n"));
            type = 3;
        } else if (punctuation.find(c) != View::npos) {
            type = static_cast<unsigned>(4 + punctuation.find(c));
            check(!head, "missing document head");
            if (c == '(' || c == '{' || c == '[') {
                check(!stack.empty() || (!root && (!json || c == '{')), "invalid document root");
                head = !json && !root;
                root = true;
                check(stack.size() < budget.limits.max_depth, "tree depth exceeded");
                stack.push_back(c == '(' ? ')' : c == '{' ? '}' : ']');
            } else if (c == ')' || c == '}' || c == ']') {
                check(!stack.empty() && stack.back() == c, "unmatched delimiter");
                stack.pop_back();
            }
        } else {
            check(!stack.empty(), "text outside document");
            if (c == '"') {
                type = 2;
                while (n < s.size() && s[n] != '"') {
                    if (s[n] == '\\')
                        ++n;
                    ++n;
                }
                check(n < s.size(), "unterminated quoted token");
                ++n;
            } else {
                type = 1;
                while (n < s.size() && ws.find(s[n]) == View::npos &&
                       punctuation.find(s[n]) == View::npos && s[n] != '"')
                    ++n;
            }
            if (head) {
                auto name = s.substr(0, n);
                check(kind == Kind::schematic ? name == "kicad_sch"
                      : kind == Kind::symbol  ? name == "kicad_symbol_lib"
                                              : name == "footprint" || name == "module",
                      "wrong document head");
                head = false;
            }
        }
        emit(type, s.substr(0, n));
        s.remove_prefix(n);
    }
    check(root && stack.empty(), "missing or incomplete document");
    if (json) {
        if (text.starts_with("\xef\xbb\xbf"))
            text.remove_prefix(3);
        detail::JsonValue object;
        std::string error;
        if (!detail::StrictJsonParser(text).parse(object, error))
            throw std::runtime_error(error);
    }
}

struct Encoder {
    Budget& budget;
    std::string table, data;
    std::unordered_map<View, std::size_t> ids;
    explicit Encoder(Budget& b) : budget(b) {}
    std::size_t intern(View s) {
        spend(budget.expanded, s.size());
        check(s.size() <= budget.limits.max_string_bytes, "string too long");
        auto [it, added] = ids.emplace(s, ids.size());
        if (added) {
            spend(budget.strings, 1);
            utf8(s);
            var(table, s.size());
            table.append(s);
        }
        return it->second;
    }
    std::string strings() const {
        std::string s;
        var(s, ids.size());
        s += table;
        return s;
    }
    void tree(Kind kind, View text) {
        scan(kind, text, budget, [&](unsigned type, View token) {
            if (type >= 4) {
                spend(budget.expanded, 1);
                var(data, type);
            } else
                var(data, (U64(intern(token)) << 4) | type);
        });
    }
    void field(const std::string& s) { var(data, intern(s)); }
    void field(bool x) { var(data, x ? 1 : 0); }
    void field(int x) { field(static_cast<std::int64_t>(x)); }
    void field(std::int64_t x) { var(data, (static_cast<U64>(x) << 1) ^ (x < 0 ? ~U64{} : 0)); }
    void field(double x) {
        check(std::isfinite(x), "nonfinite field");
        fixed(data, std::bit_cast<U64>(x), 8);
    }
    template <class T> void enumeration(T value, T maximum) {
        check(static_cast<int>(value) >= 0 && value <= maximum, "invalid enum");
        var(data, static_cast<U64>(value));
    }
    template <class... T> void operator()(const T&... fields) { (field(fields), ...); }
    template <class T, class F> void sequence(const std::vector<T>& items, F f) {
        spend(budget.nodes, items.size());
        var(data, items.size());
        for (auto& item : items) {
            spend(budget.expanded, sequence_charge);
            f(item);
        }
    }
    void field(const Properties& items) {
        spend(budget.nodes, items.size());
        var(data, items.size());
        for (auto& [key, value] : items) {
            spend(budget.expanded, property_charge);
            (*this)(key, value);
        }
    }
};

struct Decoder {
    Budget& budget;
    Reader data;
    std::vector<View> strings;
    Decoder(Budget& b, View table, View payload) : budget(b), data{payload} {
        Reader r{table};
        auto n = r.count(std::min(budget.strings, table.size()));
        spend(budget.strings, n);
        for (std::size_t i = 0; i < n; ++i) {
            auto s = r.take(r.count(budget.limits.max_string_bytes));
            utf8(s);
            strings.push_back(s);
        }
        r.end();
    }
    View lookup(U64 id) {
        check(id < strings.size(), "invalid string index");
        auto s = strings[static_cast<std::size_t>(id)];
        spend(budget.expanded, s.size());
        return s;
    }
    std::string tree(Kind kind) {
        std::string text;
        auto original = data;
        auto punctuation = kind == Kind::project ? "{}[],:"sv : "()"sv;
        std::size_t remaining = budget.nodes;
        while (!data.rest.empty()) {
            spend(remaining, 1);
            auto code = data.number();
            if ((code & 15) >= 1 && (code & 15) <= 3)
                text.append(lookup(code >> 4));
            else {
                check(code >= 4 && code - 4 < punctuation.size(), "invalid tree opcode");
                spend(budget.expanded, 1);
                text.push_back(punctuation[static_cast<std::size_t>(code - 4)]);
            }
        }
        scan(kind, text, budget, [&](unsigned type, View token) {
            auto code = original.number();
            check((code & 15) == type &&
                      (type >= 4 || strings.at(static_cast<std::size_t>(code >> 4)) == token),
                  "incorrect tree token");
        });
        original.end();
        return text;
    }
    void field(std::string& x) { x = lookup(data.number()); }
    void field(bool& x) { x = data.count(1) != 0; }
    void field(std::int64_t& x) {
        auto v = data.number();
        auto mag = static_cast<std::int64_t>(v >> 1);
        x = (v & 1) ? -1 - mag : mag;
    }
    void field(int& x) {
        std::int64_t v;
        field(v);
        check(std::in_range<int>(v), "integer overflow");
        x = static_cast<int>(v);
    }
    void field(double& x) {
        x = std::bit_cast<double>(data.get(8));
        check(std::isfinite(x), "nonfinite field");
    }
    template <class T> void enumeration(T& value, T maximum) {
        value = static_cast<T>(data.count(static_cast<std::size_t>(maximum)));
    }
    template <class... T> void operator()(T&... fields) { (field(fields), ...); }
    std::size_t count() {
        auto n = data.count(data.rest.size());
        spend(budget.nodes, n);
        return n;
    }
    template <class T, class F> void sequence(std::vector<T>& items, F f) {
        auto n = count();
        for (std::size_t i = 0; i < n; ++i) {
            spend(budget.expanded, sequence_charge);
            f(items.emplace_back());
        }
    }
    void field(Properties& items) {
        auto n = count();
        for (std::size_t i = 0; i < n; ++i) {
            spend(budget.expanded, property_charge);
            std::string key, value;
            (*this)(key, value);
            check(items.empty() || items.rbegin()->first < key, "duplicate or unordered key");
            items.emplace_hint(items.end(), std::move(key), std::move(value));
        }
    }
};

// These field lists are shared by reader and writer. Do not serialize host padding.
template <class IO, class T> void symbol(IO& io, T& s) {
    io(s.lib_id, s.ref_prefix, s.default_value, s.default_footprint, s.description, s.is_power,
       s.power_scope, s.in_bom, s.on_board, s.exclude_from_sim, s.hide_pin_numbers, s.hide_pin_names,
       s.pin_names_offset_mm);
    io.sequence(s.rectangles, [&](auto& r) {
        io(r.start_x_mm, r.start_y_mm, r.end_x_mm, r.end_y_mm, r.stroke_width_mm, r.fill_type);
    });
    io.sequence(s.polylines, [&](auto& p) {
        io.sequence(p.pts_mm, [&](auto& point) { io(point.first, point.second); });
        io(p.stroke_width_mm, p.fill_type);
    });
    io.sequence(s.pins, [&](auto& p) {
        io(p.number, p.name, p.electrical_type, p.graphic_style, p.at_x_mm, p.at_y_mm, p.angle_deg,
           p.length_mm, p.hide, p.unit);
    });
    io(s.library_metadata);
}
template <class IO, class T> void footprint(IO& io, T& s) {
    io.enumeration(s.family, PackageFamily::PinHeader);
    io.enumeration(s.density, IpcDensity::Most);
    io(s.name, s.description, s.tags, s.reference_prefix);
    io.enumeration(s.polarity, PolarityStyle::CathodeAnode);
    auto dim = [&](auto& d) { io(d.nominal_nm, d.tol_nm); };
    dim(s.body_x_nm);
    dim(s.body_y_nm);
    io(s.body_diameter_nm, s.body_height_nm);
    dim(s.lead_span_x_nm);
    dim(s.lead_span_y_nm);
    dim(s.lead_length_nm);
    dim(s.lead_width_nm);
    dim(s.tab_width_nm);
    dim(s.tab_length_nm);
    io(s.pitch_nm, s.pitch_y_nm, s.pin_count, s.pins_x, s.pins_y, s.dual_row_dfn, s.ep_width_nm,
       s.ep_length_nm, s.ep_pad_name, s.target_paste_ratio, s.ball_diameter_nm, s.lead_diameter_nm,
       s.lead_spacing_nm, s.fab_tol_nm, s.place_tol_nm, s.solder_mask_margin_nm, s.min_mask_bridge_nm,
       s.solder_paste_margin_nm, s.silk_clearance_nm, s.silk_stroke_nm, s.fab_stroke_nm,
       s.courtyard_stroke_nm, s.courtyard_grid_nm);
}
template <class IO, class T> void device(IO& io, T& d) {
    io(d.symbol_uuid, d.component_uuid, d.package_uuid, d.device_uuid, d.part_uuid, d.manufacturer, d.mpn,
       d.pin_to_pad);
    std::set<View> seen;
    for (View id : {View(d.symbol_uuid), View(d.component_uuid), View(d.package_uuid), View(d.device_uuid),
                    View(d.part_uuid)}) {
        check(id.size() == 36 && id != "00000000-0000-0000-0000-000000000000" && seen.insert(id).second,
              "invalid or duplicate UUID");
        for (std::size_t i = 0; i < 36; ++i)
            check((i == 8 || i == 13 || i == 18 || i == 23) ? id[i] == '-' : hex.find(id[i]) != View::npos,
                  "noncanonical UUID");
    }
    check(!d.mpn.empty() && !d.manufacturer.empty() && !d.pin_to_pad.empty(), "incomplete part");
    for (auto& [pin, pad] : d.pin_to_pad)
        check(!pin.empty() && !pad.empty(), "missing pin or pad");
}
void check_identities(const HrLibrary& library) {
    std::map<View, std::size_t> layers;
    std::map<View, const HrDevice*> devices;
    for (const auto& [name, member] : library) {
        auto d = std::get_if<HrDevice>(&member);
        if (!d)
            continue;
        std::array<View, 5> ids{d->symbol_uuid, d->component_uuid, d->package_uuid, d->device_uuid,
                                d->part_uuid};
        for (std::size_t i = 0; i < ids.size(); ++i) {
            auto [it, added] = layers.emplace(ids[i], i);
            check(added || (it->second == i && i != 4), "UUID layer conflict or duplicate part");
        }
        const auto& first = *devices.emplace(d->device_uuid, d).first->second;
        check(first.component_uuid == d->component_uuid && first.package_uuid == d->package_uuid &&
                  first.symbol_uuid == d->symbol_uuid && first.pin_to_pad == d->pin_to_pad,
              "inconsistent device bindings");
    }
}
template <class IO, class T> void project(IO& io, T& p) {
    io(p.settings, p.netclasses, p.rules, p.variants, p.references);
    for (auto& [path, sha] : p.references) {
        check(sha.size() == 64 && sha.find_first_not_of(hex) == View::npos, "invalid project digest");
        check(!path.empty() && path.front() != '/' && path.find_first_of("\\:") == View::npos &&
                  ("/" + path + "/").find("/../") == View::npos && path.find("//") == View::npos &&
                  ("/" + path + "/").find("/./") == View::npos,
              "unsafe project path");
        check(path.ends_with(".hr") || path.ends_with(".hr_sch") || path.ends_with(".hr_sym") ||
                  path.ends_with(".hr_fp") || path.ends_with(".hr_lib"),
              "invalid project reference");
    }
}

struct Block {
    View tag;
    std::string data;
    std::size_t raw;
    U32 checksum;
    Block(View name, std::string bytes, bool compress)
        : tag(name), data(std::move(bytes)), raw(data.size()), checksum(crc(data)) {
        if (compress && raw >= 16) {
            auto smaller = compress_block(data);
            if (smaller.size() < raw)
                data = std::move(smaller);
        }
    }
};
View encode_member(Encoder& e, const auto& m) {
    using T = std::remove_cvref_t<decltype(m)>;
    if constexpr (std::is_same_v<T, SheetText>) {
        e.tree(Kind::schematic, m.text);
        return "TREE";
    } else if constexpr (std::is_same_v<T, SymbolText>) {
        e.tree(Kind::symbol, m.text);
        return "TREE";
    } else if constexpr (std::is_same_v<T, FootprintText>) {
        e.tree(Kind::footprint, m.text);
        return "TREE";
    } else if constexpr (std::is_same_v<T, SchematicLibSymbol>) {
        symbol(e, m);
        return "SYMS";
    } else if constexpr (std::is_same_v<T, FootprintSpec>) {
        footprint(e, m);
        return "FPRS";
    } else if constexpr (std::is_same_v<T, HrDevice>) {
        device(e, m);
        return "DEVS";
    } else if constexpr (std::is_same_v<T, HrProjectManifest>) {
        project(e, m);
        if (!m.project_json.empty())
            e.tree(Kind::project, m.project_json);
        return "PROJ";
    } else
        throw std::logic_error("nested library");
}
constexpr std::array member_tags{"SYMS"sv, "FPRS"sv, "SYMS"sv, "FPRS"sv, "DEVS"sv};
constexpr std::array asset_kinds{Kind::schematic, Kind::symbol,  Kind::footprint, Kind::symbol,
                                 Kind::footprint, Kind::library, Kind::project};
constexpr std::size_t header = 32, entry = 36, footer = 40;
void add_count(HrAssetInfo& info, View tag) {
    if (tag == "SYMS")
        ++info.symbols;
    if (tag == "FPRS")
        ++info.footprints;
    if (tag == "DEVS")
        ++info.devices;
}
std::string assemble(Kind kind, const std::vector<Block>& blocks, HrAssetLimits limits) {
    check(blocks.size() <= limits.max_sections && blocks.size() <= UINT32_MAX, "too many sections");
    auto offset = header + entry * blocks.size();
    auto remaining = limits.max_file_bytes;
    spend(remaining, offset + footer);
    for (auto& b : blocks) {
        check(b.raw <= limits.max_section_bytes, "section too large");
        spend(limits.max_uncompressed_bytes, b.raw);
        spend(remaining, b.data.size());
    }
    std::string out(magic[static_cast<unsigned>(kind)]);
    fixed(out, 1, 2);
    fixed(out, 0, 2);
    fixed(out, 0, 4);
    fixed(out, limits.max_file_bytes - remaining, 8);
    fixed(out, blocks.size(), 4);
    fixed(out, crc(out), 4);
    for (auto& b : blocks) {
        out += b.tag;
        fixed(out, b.raw != b.data.size(), 4);
        fixed(out, offset, 8);
        fixed(out, b.data.size(), 8);
        fixed(out, b.raw, 8);
        fixed(out, b.checksum, 4);
        offset += b.data.size();
    }
    for (auto& b : blocks)
        out += b.data;
    out += digest(out);
    out += sentinel;
    return out;
}

struct Section {
    std::string tag;
    std::size_t offset, stored, raw;
    U32 checksum;
    std::string unpack(View file) const {
        auto data = file.substr(offset, stored);
        auto bytes = stored == raw ? std::string(data) : decompress(data, raw);
        check(crc(bytes) == checksum, "section CRC mismatch");
        return bytes;
    }
};
struct Directory {
    HrAssetInfo info;
    std::vector<Section> sections;
};
template <class Fetch>
Directory inspect(std::size_t size, Fetch fetch, HrAssetLimits limits, bool summary) {
    check(size <= limits.max_file_bytes && size >= header + footer, "invalid file size");
    Directory dir;
    auto& info = dir.info;
    info.file_bytes = size;
    auto first = fetch(0, header);
    Reader h{first};
    info.kind = detect_hr_asset_kind({}, h.take(8));
    check(info.kind != Kind::unknown, "bad asset magic");
    info.major = static_cast<unsigned>(h.get(2));
    info.minor = static_cast<unsigned>(h.get(2));
    check(info.major == 1 && (h.get(4) & 0xffff0000u) == 0, "unsupported asset version or feature");
    check(h.get(8) == size, "wrong file length");
    auto n = static_cast<std::size_t>(h.get(4));
    check(h.get(4) == crc(View(first).substr(0, 28)), "header CRC mismatch");
    bool lib = info.kind == Kind::library;
    check(n <= limits.max_sections && n <= (size - header - footer) / entry && (lib ? n >= 2 : n == 3),
          "invalid section count");
    // META carries totals, so a summary needs just the first directory entry even for a large bundle.
    auto entries = summary ? 1 : n;
    auto directory = fetch(header, entries * entry);
    Reader r{directory};
    auto offset = header + n * entry;
    for (std::size_t i = 0; i < entries; ++i) {
        std::string tag(r.take(4));
        auto flags = r.get(4);
        check(flags <= 1 && r.get(8) == offset, "unsupported flags or misplaced section");
        auto stored = r.get(8), raw = r.get(8);
        check(stored > 0 && stored <= size - footer - offset && raw <= limits.max_section_bytes &&
                  raw <= limits.max_uncompressed_bytes - info.uncompressed_bytes &&
                  (flags ? stored < raw : stored == raw),
              "invalid section extent");
        if (i == 0)
            check(tag == "META" && !flags && raw == 32, "invalid metadata section");
        else if (i == 1)
            check(lib ? (tag == "INDX" && !flags) : tag == "STRT", "missing index or string table");
        else if (lib) {
            check(tag == "SYMS" || tag == "FPRS" || tag == "DEVS", "bad library section");
            add_count(info, tag);
        } else {
            check(info.kind == Kind::project
                      ? tag == "PROJ"
                      : tag == "TREE" || (tag == "SYMS" && info.kind == Kind::symbol) ||
                            (tag == "FPRS" && info.kind == Kind::footprint),
                  "wrong asset section");
        }
        dir.sections.push_back({tag, offset, static_cast<std::size_t>(stored),
                                static_cast<std::size_t>(raw), static_cast<U32>(r.get(4))});
        offset += static_cast<std::size_t>(stored);
        info.uncompressed_bytes += static_cast<std::size_t>(raw);
    }
    check(summary || offset == size - footer, "unexpected gap or trailing data");
    auto meta = fetch(dir.sections[0].offset, 32);
    check(crc(meta) == dir.sections[0].checksum, "metadata CRC mismatch");
    Reader m{meta};
    auto source = m.get(8);
    check(source <= limits.max_uncompressed_bytes, "oversize source");
    info.source_bytes = static_cast<std::size_t>(source);
    auto total = m.get(8), symbols = m.get(4), footprints = m.get(4), devices = m.get(4);
    check(m.get(4) == 0 && total >= 32 && total <= limits.max_uncompressed_bytes &&
              symbols + footprints + devices == (lib ? n - 2 : 0),
          "invalid metadata");
    check(summary || (total == info.uncompressed_bytes && symbols == info.symbols &&
                      footprints == info.footprints && devices == info.devices),
          "wrong metadata totals");
    info.uncompressed_bytes = static_cast<std::size_t>(total);
    info.symbols = static_cast<std::size_t>(symbols);
    info.footprints = static_cast<std::size_t>(footprints);
    info.devices = static_cast<std::size_t>(devices);
    auto end = fetch(size - footer, footer);
    check(View(end).substr(32) == sentinel, "missing sentinel");
    for (unsigned char c : View(end).substr(0, 32)) {
        info.sha256 += hex[c >> 4];
        info.sha256 += hex[c & 15];
    }
    return dir;
}
Directory directory_of(View s, HrAssetLimits limits, bool verify) {
    auto dir = inspect(s.size(), [&](auto pos, auto n) { return s.substr(pos, n); }, limits, false);
    if (verify)
        check(input_sha256(s.substr(0, s.size() - footer)) == dir.info.sha256, "asset SHA-256 mismatch");
    return dir;
}

struct IndexItem {
    std::string name;
    std::size_t type;
};
std::vector<IndexItem> index_of(View bytes, const Directory& dir, Budget& budget) {
    check(dir.info.kind == Kind::library, "expected library");
    auto& section = dir.sections[1];
    auto index = bytes.substr(section.offset, section.raw);
    check(crc(index) == section.checksum, "index CRC mismatch");
    Reader r{index};
    auto n = dir.sections.size() - 2;
    check(r.number() == n, "bad index size");
    spend(budget.nodes, n);
    std::vector<IndexItem> items;
    for (std::size_t i = 0; i < n; ++i) {
        auto name = r.take(r.count(budget.limits.max_string_bytes));
        utf8(name);
        spend(budget.expanded, name.size());
        check(!name.empty() && (items.empty() || items.back().name < name),
              "duplicate or unordered library member");
        auto type = r.count(member_tags.size() - 1);
        check(dir.sections[i + 2].tag == member_tags[type], "member type mismatch");
        items.push_back({std::string(name), type});
    }
    r.end();
    return items;
}
Member decode_member(View bytes, const Section& section, std::size_t type, Budget& budget) {
    auto raw = section.unpack(bytes);
    Reader r{raw};
    auto table = r.take(r.count(raw.size()));
    Decoder d(budget, table, r.rest);
    Member m;
    switch (type) {
    case 0:
        m = SymbolText{d.tree(Kind::symbol)};
        break;
    case 1:
        m = FootprintText{d.tree(Kind::footprint)};
        break;
    case 2:
        symbol(d, m.emplace<SchematicLibSymbol>());
        break;
    case 3:
        footprint(d, m.emplace<FootprintSpec>());
        break;
    case 4:
        device(d, m.emplace<HrDevice>());
        break;
    default:
        throw std::runtime_error("unknown member");
    }
    d.data.end();
    return m;
}
std::optional<Member> lookup(View bytes, View name, View tag, HrAssetLimits limits) {
    auto dir = directory_of(bytes, limits, true);
    Budget budget{limits};
    auto items = index_of(bytes, dir, budget);
    auto it = std::lower_bound(items.begin(), items.end(), name,
                               [](auto& item, View key) { return item.name < key; });
    if (it == items.end() || it->name != name || member_tags[it->type] != tag)
        return {};
    return decode_member(bytes, dir.sections[2 + static_cast<std::size_t>(it - items.begin())], it->type,
                         budget);
}
std::size_t text_size(const auto& value) {
    if constexpr (requires { value.text; })
        return value.text.size();
    else if constexpr (requires { value.project_json; })
        return value.project_json.size();
    else
        return 0;
}
std::size_t source_size(const Asset& asset) {
    if (auto lib = std::get_if<HrLibrary>(&asset)) {
        std::size_t total = 0;
        for (auto& item : *lib)
            total += std::visit([](auto& m) { return text_size(m); }, item.second);
        return total;
    }
    return std::visit([](auto& a) { return text_size(a); }, asset);
}
} // namespace

View extension(Kind kind) {
    return suffix.at(static_cast<unsigned>(kind));
}
Kind detect_hr_asset_kind(const fs::path& path, View prefix) {
    Kind expected = Kind::unknown;
    for (unsigned i = 1; i < magic.size(); ++i)
        if (path.extension() == suffix[i])
            expected = static_cast<Kind>(i);
    if (prefix.empty())
        return expected;
    for (unsigned i = 1; i < magic.size(); ++i)
        if (prefix.starts_with(magic[i])) {
            auto kind = static_cast<Kind>(i);
            check(expected == Kind::unknown || expected == kind, "asset extension disagrees with magic");
            return kind;
        }
    return Kind::unknown;
}

Asset import_text(Kind kind, std::string text) {
    switch (kind) {
    case Kind::schematic:
        return SheetText{std::move(text)};
    case Kind::symbol:
        return SymbolText{std::move(text)};
    case Kind::footprint:
        return FootprintText{std::move(text)};
    case Kind::project: {
        HrProjectManifest m;
        m.project_json = std::move(text);
        check(!m.project_json.empty(), "empty project");
        return m;
    }
    default:
        throw std::invalid_argument("unsupported text format");
    }
}
View export_text(const Asset& a) {
    if (auto s = std::get_if<SheetText>(&a))
        return s->text;
    if (auto s = std::get_if<SymbolText>(&a))
        return s->text;
    if (auto s = std::get_if<FootprintText>(&a))
        return s->text;
    if (auto s = std::get_if<HrProjectManifest>(&a); s && !s->project_json.empty())
        return s->project_json;
    throw std::invalid_argument("asset has no original text");
}
std::string encode_hr_asset(const Asset& asset, bool compress, HrAssetLimits limits) {
    Budget budget{limits};
    HrAssetInfo info;
    info.kind = asset_kinds.at(asset.index());
    std::vector<Block> blocks;
    blocks.emplace_back("META", "", false);
    if (auto lib = std::get_if<HrLibrary>(&asset)) {
        spend(budget.nodes, lib->size());
        check(limits.max_sections >= 2 && lib->size() <= limits.max_sections - 2, "too many members");
        check_identities(*lib);
        std::string index;
        var(index, lib->size());
        for (auto& [name, m] : *lib) {
            check(!name.empty() && name.size() <= limits.max_string_bytes, "invalid library name");
            utf8(name);
            spend(budget.expanded, name.size());
            var(index, name.size());
            index += name;
            var(index, m.index());
        }
        blocks.emplace_back("INDX", std::move(index), false);
        for (auto& item : *lib) {
            auto& m = item.second;
            Encoder e(budget);
            std::visit([&](auto& value) { encode_member(e, value); }, m);
            auto table = e.strings();
            std::string raw;
            var(raw, table.size());
            raw += table;
            raw += e.data;
            auto tag = member_tags[m.index()];
            add_count(info, tag);
            blocks.emplace_back(tag, std::move(raw), compress);
        }
    } else {
        Encoder e(budget);
        auto tag = std::visit([&](auto& value) { return encode_member(e, value); }, asset);
        blocks.emplace_back("STRT", e.strings(), compress);
        blocks.emplace_back(tag, std::move(e.data), compress);
    }
    std::string meta;
    fixed(meta, source_size(asset), 8);
    U64 total = 32;
    for (auto& block : blocks)
        total += block.raw;
    fixed(meta, total, 8);
    fixed(meta, info.symbols, 4);
    fixed(meta, info.footprints, 4);
    fixed(meta, info.devices, 4);
    fixed(meta, 0, 4);
    blocks[0] = Block("META", std::move(meta), false);
    return assemble(info.kind, blocks, limits);
}

Asset decode_hr_asset(View bytes, HrAssetLimits limits) {
    auto dir = directory_of(bytes, limits, true);
    Budget budget{limits};
    Asset a;
    if (dir.info.kind == Kind::library) {
        auto index = index_of(bytes, dir, budget);
        auto& lib = a.emplace<HrLibrary>();
        for (std::size_t i = 0; i < index.size(); ++i)
            lib.emplace_hint(lib.end(), std::move(index[i].name),
                             decode_member(bytes, dir.sections[i + 2], index[i].type, budget));
        check_identities(lib);
    } else {
        auto table = dir.sections[1].unpack(bytes);
        auto& section = dir.sections[2];
        auto payload = section.unpack(bytes);
        Decoder d(budget, table, payload);
        if (section.tag == "TREE")
            a = import_text(dir.info.kind, d.tree(dir.info.kind));
        else if (section.tag == "SYMS")
            symbol(d, a.emplace<SchematicLibSymbol>());
        else if (section.tag == "FPRS")
            footprint(d, a.emplace<FootprintSpec>());
        else {
            auto& p = a.emplace<HrProjectManifest>();
            project(d, p);
            if (!d.data.rest.empty())
                p.project_json = d.tree(Kind::project);
        }
        d.data.end();
    }
    check(source_size(a) == dir.info.source_bytes, "wrong source length");
    return a;
}
void verify_hr_asset_bytes(View bytes, HrAssetLimits limits) {
    (void)decode_hr_asset(bytes, limits);
}
HrAssetInfo inspect_hr_asset_bytes(View bytes, HrAssetLimits limits) {
    return inspect(bytes.size(), [&](auto pos, auto n) { return bytes.substr(pos, n); }, limits, true).info;
}
std::vector<std::string> list_hr_library_members(View bytes, HrAssetLimits limits) {
    auto dir = directory_of(bytes, limits, false);
    Budget b{limits};
    std::vector<std::string> names;
    for (auto& item : index_of(bytes, dir, b))
        names.push_back(std::move(item.name));
    return names;
}
std::optional<Member> find_hr_library_symbol(View bytes, View name, HrAssetLimits limits) {
    return lookup(bytes, name, "SYMS", limits);
}
std::optional<Member> find_hr_library_footprint(View bytes, View name, HrAssetLimits limits) {
    return lookup(bytes, name, "FPRS", limits);
}
std::optional<HrDevice> find_hr_library_device(View bytes, View name, HrAssetLimits limits) {
    auto m = lookup(bytes, name, "DEVS", limits);
    if (!m)
        return {};
    return std::get<HrDevice>(std::move(*m));
}

namespace {
struct File {
    std::ifstream stream;
    std::size_t size;
    File(const fs::path& path, const HrAssetLimits& limits)
        : stream(path, std::ios::binary | std::ios::ate) {
        auto length = static_cast<std::streamoff>(stream.tellg());
        check(length >= 0 && static_cast<U64>(length) <= limits.max_file_bytes,
              "cannot open asset or file too large");
        size = static_cast<std::size_t>(length);
    }
    std::string read(std::size_t pos, std::size_t n) {
        std::string data(n, '\0');
        stream.seekg(static_cast<std::streamoff>(pos));
        check(bool(stream.read(data.data(), static_cast<std::streamsize>(n))), "short file read");
        return data;
    }
};
} // namespace
HrAssetInfo inspect_hr_asset_file(const fs::path& path, HrAssetLimits limits) {
    File file(path, limits);
    auto info = inspect(file.size, [&](auto pos, auto n) { return file.read(pos, n); }, limits, true).info;
    detect_hr_asset_kind(path, magic[static_cast<unsigned>(info.kind)]);
    return info;
}
std::string read_bytes(const fs::path& path, HrAssetLimits limits) {
    File file(path, limits);
    return file.read(0, file.size);
}
Asset read_hr_asset_file(const fs::path& path, HrAssetLimits limits) {
    auto bytes = read_bytes(path, limits);
    detect_hr_asset_kind(path, bytes);
    return decode_hr_asset(bytes, limits);
}
void write_atomic(const fs::path& path, View bytes) {
    static std::atomic<unsigned> counter{};
    auto tmp = path;
#ifdef _WIN32
    tmp += ".tmp." + std::to_string(GetCurrentProcessId()) + "." + std::to_string(counter++);
    auto fail = [](const char* what) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), what);
    };
    HANDLE file =
        CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        fail("create temporary file");
    try {
        while (!bytes.empty()) {
            DWORD n = 0;
            DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1u << 20));
            if (!WriteFile(file, bytes.data(), chunk, &n, nullptr))
                fail("write temporary file");
            check(n == chunk, "short file write");
            bytes.remove_prefix(n);
        }
        if (!FlushFileBuffers(file))
            fail("flush temporary file");
        if (!CloseHandle(std::exchange(file, INVALID_HANDLE_VALUE)))
            fail("close temporary file");
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            fail("replace destination");
    } catch (...) {
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
        DeleteFileW(tmp.c_str());
        throw;
    }
#else
    tmp += ".tmp." + std::to_string(getpid()) + "." + std::to_string(counter++);
    auto fail = [](const char* what) { throw std::system_error(errno, std::generic_category(), what); };
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        fail("create temporary file");
    try {
        while (!bytes.empty()) {
            auto n = ::write(fd, bytes.data(), bytes.size());
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0)
                fail("write temporary file");
            check(n != 0, "short file write");
            bytes.remove_prefix(static_cast<std::size_t>(n));
        }
        if (::fsync(fd) != 0)
            fail("flush temporary file");
        if (::close(std::exchange(fd, -1)) != 0)
            fail("close temporary file");
        if (::rename(tmp.c_str(), path.c_str()) != 0)
            fail("replace destination");
    } catch (...) {
        if (fd >= 0)
            ::close(fd);
        ::unlink(tmp.c_str());
        throw;
    }
#endif
}
void write_hr_asset_file(const fs::path& path, const Asset& asset, bool compress, HrAssetLimits limits) {
    auto bytes = encode_hr_asset(asset, compress, limits);
    detect_hr_asset_kind(path, bytes);
    write_atomic(path, bytes);
}
} // namespace kr::hr_asset
