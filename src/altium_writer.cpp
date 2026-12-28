// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "native_copper_writer_internal.hpp"

#include <algorithm>
#include <bit>
#include <map>
#include <numbers>
#include <set>

#include "kr/board_input.hpp"

namespace kr::native_copper {

// The reader validates stream bounds. Also prove ownership before repacking:
// no two chains may share a sector, and no hidden allocation may disappear.
constexpr std::uint32_t cfb_end = 0xfffffffeu;
constexpr std::uint32_t cfb_free = 0xffffffffu;
constexpr std::uint32_t cfb_fat = 0xfffffffdu;

void check_compact_cfb(std::string_view b, const AltiumCfbArchive& a) {
    constexpr auto unsupported = "native.unsupported_section";
    const auto sector = a.sector_size;
    const std::size_t fat = get32(b, 76);
    const auto count = b.size() / sector - 1;
    native_require(b.size() % sector == 0 && count <= sector / 4 && fat < count &&
                       get32(b, 56) == 4096 && get32(b, 44) == 1 && get32(b, 68) == cfb_end &&
                       get32(b, 72) == 0 && b.substr(80, 432) == std::string(432, '\xff'),
                   unsupported);
    const auto table = b.substr((fat + 1) * sector, sector);
    native_require(get32(table, fat * 4) == cfb_fat, unsupported);
    std::set<std::size_t> claimed{fat};
    auto chain = [&](std::uint32_t id) {
        std::string contents;
        while (id != cfb_end) {
            native_require(id < count && claimed.insert(id).second, unsupported);
            contents.append(b.substr((id + 1) * sector, sector));
            id = get32(table, id * 4);
        }
        return contents;
    };
    const auto dir = chain(get32(b, 48));
    const auto mini_fat = chain(get32(b, 60));
    native_require(!dir.empty() && dir[66] == 5 && get32(b, 64) == mini_fat.size() / sector &&
                       get32(b, 40) == (a.major_version == 4 ? dir.size() / sector : 0),
                   unsupported);
    const std::size_t used = get32(dir, 120);
    native_require(used % 64 == 0 && used / 64 <= mini_fat.size() / 4 &&
                       chain(get32(dir, 116)).size() / sector == (used + sector - 1) / sector,
                   unsupported);
    std::set<std::uint32_t> mini;
    std::size_t entries = 0;
    for (std::size_t at = 0; at < dir.size(); at += 128) {
        const auto type = dir[at + 66];
        if (!type) {
            native_require(dir.substr(at, 128) == std::string(128, '\0'), unsupported);
            continue;
        }
        ++entries;
        native_require((type == 1 || type == 2 || (at == 0 && type == 5)) &&
                           dir.substr(at + 80, 36) == std::string(36, '\0') && get32(dir, at + 124) == 0,
                       unsupported);
        if (type != 2) continue;
        auto id = get32(dir, at + 116);
        const std::size_t length = get32(dir, at + 120);
        if (length >= 4096) {
            native_require(chain(id).size() / sector == (length + sector - 1) / sector, unsupported);
            continue;
        }
        for (std::size_t j = 0; j < length; j += 64) {
            native_require(id < used / 64 && mini.insert(id).second, unsupported);
            id = get32(mini_fat, id * 4);
        }
        native_require(id == cfb_end, unsupported);
    }
    native_require(entries == a.entries.size() + 1 && claimed.size() == count && mini.size() == used / 64,
                   unsupported);
    for (std::size_t i = count; i < sector / 4; ++i)
        native_require(get32(table, i * 4) == cfb_free, unsupported);
    for (std::size_t i = used / 64; i < mini_fat.size() / 4; ++i)
        native_require(get32(mini_fat, i * 4) == cfb_free, unsupported);
    static const std::set<std::string> sections{"Board6",
                                                "Nets6",
                                                "Components6",
                                                "Classes6",
                                                "Rules6",
                                                "Pads6",
                                                "Regions6",
                                                "Polygons6",
                                                "Tracks6",
                                                "Vias6",
                                                "Arcs6",
                                                "FileVersionInfo",
                                                "UniqueIDPrimitiveInformation"};
    std::set<std::string> paths;
    for (const auto& e : a.entries) {
        native_require(paths.insert(e.path).second, unsupported);
        if (e.path == "FileHeader" && !e.is_storage) continue;
        const auto slash = e.path.find('/');
        const auto name = e.path.substr(0, slash);
        native_require(sections.contains(name) && a.streams.contains(name + "/Data") &&
                           (e.is_storage ? slash == std::string::npos
                                         : e.path == name + "/Data" || (e.path == name + "/Header" && e.size == 4)),
                       unsupported);
    }
}

// CFB siblings sort first by UTF-16 length and then by upper-case name.
// Split at the median and colour only the deepest non-root level red.
std::string pack_compact_cfb(std::string_view header, const AltiumCfbArchive& archive) {
    const auto sector = archive.sector_size;
    std::string directory, mini, links, fat(sector, '\xff');
    std::string out(header.substr(0, sector));
    auto store = [&](const std::string& data) {
        if (data.empty()) return std::size_t{cfb_end};
        const auto first = out.size() / sector - 1;
        const auto count = (data.size() + sector - 1) / sector;
        native_require(first + count < sector / 4, "native.capacity"); // leave room for the FAT
        for (std::size_t i = 0; i < count; ++i)
            put32(fat, (first + i) * 4, i + 1 == count ? cfb_end : first + i + 1);
        out += data;
        out.resize((first + count + 1) * sector);
        return first;
    };
    std::map<std::string, std::vector<std::string>> children;
    std::map<std::string, std::size_t> ids;
    auto entry = [&](const std::string& path, char type, std::size_t start, std::size_t length) {
        auto name = path.substr(path.rfind('/') + 1);
        const auto at = directory.size();
        ids[path] = at / 128;
        directory.resize(at + 128);
        for (std::size_t i = 0; i < name.size(); ++i) directory[at + i * 2] = name[i];
        directory[at + 64] = static_cast<char>(2 * (name.size() + 1));
        directory[at + 66] = type;
        directory[at + 67] = 1;
        directory.replace(at + 68, 12, 12, '\xff');
        put32(directory, at + 116, start);
        put32(directory, at + 120, length);
    };
    const std::string root = "Root Entry";
    entry(root, 5, 0, 0);
    for (const auto& [path, content] : archive.streams) {
        const auto slash = path.find('/');
        const auto parent = slash == std::string::npos ? root : path.substr(0, slash);
        if (!ids.contains(parent)) {
            entry(parent, 1, 0, 0);
            children[root].push_back(parent);
        }
        children[parent].push_back(path);
        if (content.size() >= 4096) {
            entry(path, 2, store(content), content.size());
            continue;
        }
        const auto first = mini.size() / 64;
        const auto count = (content.size() + 63) / 64;
        links.resize((first + count) * 4);
        entry(path, 2, count ? first : cfb_end, content.size());
        for (std::size_t i = 0; i < count; ++i) put32(links, (first + i) * 4, i + 1 == count ? cfb_end : first + i + 1);
        mini += content;
        mini.resize((first + count) * 64);
    }
    for (auto& [parent, names] : children) {
        std::sort(names.begin(), names.end(), [](const auto& x, const auto& y) {
            if (x.size() != y.size()) return x.size() < y.size();
            auto upper = [](char c) { return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : int(c); };
            return std::lexicographical_compare(x.begin(), x.end(), y.begin(), y.end(),
                                                [&](char a, char b) { return upper(a) < upper(b); });
        });
        auto build = [&](auto&& self, std::size_t lo, std::size_t hi, int depth) -> std::size_t {
            if (lo == hi) return cfb_free;
            const auto mid = (lo + hi) / 2;
            const auto id = ids.at(names[mid]);
            if (depth && depth + 1 == static_cast<int>(std::bit_width(names.size()))) directory[id * 128 + 67] = 0;
            put32(directory, id * 128 + 68, self(self, lo, mid, depth + 1));
            put32(directory, id * 128 + 72, self(self, mid + 1, hi, depth + 1));
            return id;
        };
        put32(directory, ids.at(parent) * 128 + 76, build(build, 0, names.size(), 0));
    }
    put32(directory, 116, store(mini));
    put32(directory, 120, mini.size());
    links.resize((links.size() + sector - 1) / sector * sector, '\xff');
    put32(out, 64, links.size() / sector);
    const auto mini_fat = store(links);
    const auto dir = store(directory);
    const auto table = out.size() / sector - 1;
    put32(out, 40, archive.major_version == 4 ? table - dir : 0);
    put32(out, 48, dir);
    put32(out, 60, mini_fat);
    put32(out, 76, table);
    put32(fat, table * 4, cfb_fat);
    return out + fat;
}

std::string append_altium(std::string_view bytes, const BoardInput& in, const RouteResult& route) {
    auto archive = read_altium_cfb(bytes);
    check_compact_cfb(bytes, archive);
    auto& streams = archive.streams;
    const auto& rec = std::get<AltiumBoard>(in.records);
    native_require(rec.file_header == "PCB 6.0 Binary File" && rec.file_version == "6.21",
                   "native.unsupported_section");
    std::map<std::string, std::size_t> nets;
    for (std::size_t i = 0; i < rec.nets.size(); ++i)
        native_require(i <= INT16_MAX && nets.emplace(rec.nets[i].name, i).second);
    auto layer = [&](int index) {
        const auto& name = rec.copper_layers.at(index);
        if (name == "TopLayer") return 1;
        if (name == "BottomLayer") return 32;
        for (int j = 2; j <= 31; ++j)
            if (name == "MidLayer" + std::to_string(j - 1)) return j;
        throw std::invalid_argument("native.unsupported_layer");
    };
    for (const auto& [kind, size] : std::map<std::string, unsigned>{{"Tracks6", 33}, {"Arcs6", 45}, {"Vias6", 31}}) {
        const auto data = streams.find(kind + "/Data");
        if (data == streams.end()) continue;
        native_require(streams.contains(kind + "/Header"));
        for (std::size_t at = 0; at < data->second.size(); at += size + 5)
            native_require(get32(data->second, at + 1) == size &&
                           (get32(data->second, at + 6) & 0xffffu & ~0x24u) == 0);
    }
    auto record = [&](std::size_t i, const std::string& kind, int type, int size, int plane) -> std::string& {
        auto& header = streams[kind + "/Header"];
        if (header.empty()) header.resize(4);
        put32(header, 0, get32(header, 0) + 1);
        auto& out = streams[kind + "/Data"];
        append_integer(out, type, 1);
        append_integer(out, size);
        append_integer(out, plane, 1);
        append_integer(out, 4, 2); // unlocked
        append_integer(out, nets.at(in.board.nets[i].name), 2);
        append_integer(out, 0, 2);
        append_integer(out, 0xffff, 2); // no component
        append_integer(out, 0xffff, 2); // no polygon
        append_integer(out, 0, 2);
        return out;
    };
    auto length = [](std::string& out, double value) { append_integer(out, native_units(value, 0.00254, INT32_MAX)); };
    auto point = [&](std::string& out, Vec2 p) {
        length(out, p.x + rec.origin_um.x);
        length(out, p.y + rec.origin_um.y);
    };
    visit_native(
        in.board, route,
        [&](std::size_t i, const NativeSegment& s) {
            if (s.arc) {
                auto& out = record(i, "Arcs6", 1, 45, layer(s.layer));
                point(out, s.center);
                length(out, s.radius);
                auto angle = [&](Vec2 p) {
                    const auto d = p - s.center;
                    double degrees = std::atan2(d.y, d.x) * 180 / std::numbers::pi;
                    if (degrees < 0) degrees += 360;
                    append_integer(out, std::bit_cast<std::uint64_t>(degrees), 8);
                };
                angle(s.clockwise ? s.end : s.start);
                angle(s.clockwise ? s.start : s.end);
                length(out, s.width);
            } else {
                auto& out = record(i, "Tracks6", 4, 33, layer(s.layer));
                point(out, s.start);
                point(out, s.end);
                length(out, s.width);
            }
        },
        [&](std::size_t i, const RoutedVia& v, const ViaPadstack& vp) {
            auto& out = record(i, "Vias6", 3, 31, 74);
            point(out, v.pos);
            length(out, vp.diameter);
            length(out, vp.drill);
            append_integer(out, layer(vp.top), 1);
            append_integer(out, layer(vp.bot), 1);
        });
    if (std::all_of(route.nets.begin(), route.nets.end(),
                    [](const NetRoute& n) { return n.wires.empty() && n.arcs.empty() && n.vias.empty(); }))
        return std::string(bytes);
    auto out = pack_compact_cfb(bytes, archive);
    native_require(read_altium_cfb(out).streams == streams, "native.readback_mismatch");
    return out;
}

}  // namespace kr::native_copper
