// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hr_format.hpp"
#include "kr/checkpoint.hpp"
#include "kr/input_sha256.hpp"
#include "native_records.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <system_error>

namespace kr {
namespace {
using namespace std::literals;
namespace fs = std::filesystem;
using View = std::string_view;
using U64 = std::uint64_t;
using I64 = std::int64_t;
constexpr auto sentinel = "HREND\0\r\n"sv;
constexpr std::array<View, 11> tags{
    "META", "STRT", "ORDR", "LYRS", "NETS", "FPRT", "TRKS", "VIAS", "ZONE", "GRPH", "RULE"};
constexpr std::size_t header_size = 32, prefix_size = header_size + tags.size() * 36, footer_size = 40;
constexpr std::size_t meta_size = 9 * 8;
constexpr I64 max_nm = (I64{1} << 60) - 1;

void require(bool ok, const char* reason) {
    if (!ok) throw HrError(reason);
}

std::uint32_t crc(View data) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (unsigned i = 0; i < t.size(); ++i) {
            unsigned n = i;
            for (int j = 0; j < 8; ++j) n = (n >> 1) ^ ((n & 1) ? 0x82f63b78u : 0u);
            t[i] = n;
        }
        return t;
    }();
    std::uint32_t v = 0xffffffffu;
    for (unsigned char c : data) v = table[(v ^ c) & 255] ^ (v >> 8);
    return ~v;
}

std::string digest(View data) {
    const auto hex = input_sha256(data);
    auto nibble = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    std::string out;
    for (std::size_t i = 0; i < hex.size(); i += 2)
        out += static_cast<char>(nibble(hex[i]) * 16 + nibble(hex[i + 1]));
    return out;
}

void put(std::string& out, U64 n, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i, n >>= 8) out += static_cast<char>(n & 255);
}

void var(std::string& out, U64 n) {
    while (n >= 128) {
        out += static_cast<char>((n & 127) | 128);
        n >>= 7;
    }
    out += static_cast<char>(n);
}

struct Cursor {
    View rest;

    View take(U64 n) {
        require(n <= rest.size(), "hr.truncated: incomplete field");
        auto bytes = rest.substr(0, static_cast<std::size_t>(n));
        rest.remove_prefix(bytes.size());
        return bytes;
    }
    U64 get(unsigned bytes = 1) {
        U64 value = 0;
        unsigned shift = 0;
        for (unsigned char c : take(bytes)) {
            value |= U64{c} << shift;
            shift += 8;
        }
        return value;
    }
    U64 number() {
        U64 value = 0;
        for (unsigned shift = 0; ; shift += 7) {
            const auto c = get();
            require(shift < 63 || c <= 1, "hr.varint: overflow");
            value |= (c & 127) << shift;
            if (c < 128) {
                require(!shift || c, "hr.varint: noncanonical");
                return value;
            }
        }
    }
};

void check_utf8(View s) {
    Cursor in{s};
    while (!in.rest.empty()) {
        const auto c = in.get();
        if (c && c < 128) continue;
        require(c >= 0xc2 && c <= 0xf4, "hr.utf8: NUL or invalid lead byte");
        const unsigned count = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        U64 point = c & (63u >> count);
        for (unsigned i = 0; i < count; ++i) {
            const auto next = in.get();
            require((next & 192) == 128, "hr.utf8: invalid continuation");
            point = (point << 6) + (next & 63);
        }
        require((count != 2 || point >= 0x800) && (count != 3 || point >= 0x10000) &&
                (point < 0xd800 || point > 0xdfff) && point <= 0x10ffff, "hr.utf8: invalid code point");
    }
}

// One deterministic candidate per four-byte hash. Matches may overlap their source.
std::string pack(View data) {
    std::vector<std::size_t> last(65536, View::npos);
    std::string out;
    std::size_t start = 0, i = 0;
    auto literals = [&] {
        while (start < i) {
            const auto n = std::min<std::size_t>(128, i - start);
            out += static_cast<char>(n - 1);
            out += data.substr(start, n);
            start += n;
        }
    };
    while (i + 4 <= data.size()) {
        auto& slot = last[(static_cast<std::uint32_t>(Cursor{data.substr(i)}.get(4)) * 2654435761u) >> 16];
        const auto prev = slot;
        slot = i;
        std::size_t n = 0;
        if (prev != View::npos && i - prev <= 65535)
            while (n < 131 && i + n < data.size() && data[prev + n] == data[i + n]) ++n;
        if (n < 4) {
            ++i;
            continue;
        }
        literals();
        out += static_cast<char>(128 + n - 4);
        put(out, i - prev, 2);
        i += n;
        start = i;
    }
    i = data.size();
    literals();
    return out;
}

std::string unpack(View bytes, U64 size) {
    Cursor in{bytes};
    std::string out;
    while (!in.rest.empty()) {
        const auto token = in.get();
        const auto n = (token & 127) + (token < 128 ? 1 : 4);
        require(n <= size - out.size(), "hr.lz: output overrun");
        if (token < 128) {
            out += in.take(n);
        } else {
            const auto distance = static_cast<std::size_t>(in.get(2));
            require(distance && distance <= out.size(), "hr.lz: invalid distance");
            for (U64 i = 0; i < n; ++i) out += out[out.size() - distance];
        }
    }
    require(out.size() == size, "hr.lz: short output");
    return out;
}

struct Entry {
    U64 flags, offset, stored, raw, checksum;
};
using Directory = std::array<Entry, tags.size()>;
using Streams = std::array<std::string, tags.size()>;

Directory directory(View prefix, U64 size, const HrReadLimits& limits) {
    require(size >= prefix_size + meta_size + footer_size && size <= limits.file_bytes,
            "hr.size: file outside limits");
    Cursor in{prefix};
    require(in.take(8) == hr_magic, "hr.magic: expected HRPCB");
    require(in.get(2) == 1, "hr.version: unsupported major");
    in.take(2);
    require(!(in.get(4) & 0xffff0000u), "hr.flags: unsupported required feature");
    require(in.get(8) == size, "hr.size: length mismatch");
    require(in.get(4) == tags.size(), "hr.directory: section count");
    require(in.get(4) == crc(prefix.substr(0, 28)), "hr.header: CRC32C mismatch");
    Directory entries{};
    U64 offset = prefix_size, remaining = limits.total_bytes;
    for (std::size_t i = 0; i < tags.size(); ++i) {
        require(in.take(4) == tags[i], "hr.directory: unexpected section");
        auto& e = entries[i];
        e = {in.get(4), in.get(8), in.get(8), in.get(8), in.get(4)};
        require(e.offset == offset && e.stored && e.stored <= size - footer_size - offset,
                "hr.directory: invalid extent");
        require(e.flags == 0 ? e.raw == e.stored : e.flags == 1 && e.stored < e.raw,
                "hr.directory: invalid encoding");
        require(e.raw <= remaining && e.raw <= limits.section_bytes, "hr.limit: section too large");
        offset += e.stored;
        remaining -= e.raw;
    }
    require(offset == size - footer_size, "hr.directory: trailing bytes");
    require(!entries[0].flags && entries[0].raw == meta_size, "hr.meta: invalid size");
    return entries;
}

HrInfo metadata(const Directory& dir, View prefix, U64 size, const HrReadLimits& limits) {
    Cursor in{prefix.substr(prefix_size, meta_size)};
    require(crc(in.rest) == dir[0].checksum, "hr.meta: CRC32C mismatch");
    HrInfo info{size, in.get(8), in.get(8), in.get(8), in.get(8), in.get(8),
                in.get(8), in.get(8), in.get(8), in.get(8)};
    require(info.board_bytes <= limits.board_bytes && info.entities <= limits.entities,
            "hr.limit: board too large");
    for (auto count : {info.layers, info.nets, info.footprints, info.segments, info.arcs, info.vias, info.zones})
        require(count <= info.entities, "hr.meta: invalid count");
    return info;
}

std::size_t section(View name) {
    if (name == "layers" || name == "setup" || name == "general") return 3;
    if (name == "net") return 4;
    if (name == "footprint" || name == "module") return 5;
    if (name == "segment" || name == "arc") return 6;
    if (name == "via") return 7;
    if (name == "zone") return 8;
    if (name.starts_with("gr_") || name == "dimension" || name == "image") return 9;
    return 10;
}

std::string meta(const KiCadPcb& pcb, U64 count) {
    std::string out;
    put(out, pcb.raw_text.size(), 8);
    put(out, count, 8);
    for (auto n : {pcb.layers.size(), pcb.nets.size(), pcb.footprints.size(), pcb.segments.size(),
                   pcb.arcs.size(), pcb.vias.size(), pcb.zones.size()}) put(out, n, 8);
    return out;
}

// Only canonical decimal tokens take the integer path. Retain trailing zeroes,
// exponents and negative zero exactly, even when two tokens denote the same value.
std::string decimal(I64 nm) {
    const auto magnitude = static_cast<U64>(nm < 0 ? -nm : nm);
    std::string out;
    if (nm < 0) out += '-';
    out += std::to_string(magnitude / 1000000);
    if (magnitude % 1000000) {
        out += '.';
        out += std::to_string(1000000 + magnitude % 1000000).substr(1);
        while (out.back() == '0') out.pop_back();
    }
    return out;
}

std::optional<I64> integer_nm(View s) {
    if (s.empty() || s.size() > 21) return {};
    const bool negative = s.front() == '-';
    if (negative) s.remove_prefix(1);
    if (s.empty() || s.front() == '.' || (s.size() > 1 && s.front() == '0' && s[1] != '.')) return {};
    I64 n = 0;
    int places = -1;
    for (char c : s) {
        if (c == '.' && places < 0) {
            places = 0;
            continue;
        }
        if (c < '0' || c > '9' || n > (max_nm - 9) / 10) return {};
        n = n * 10 + (c - '0');
        if (places >= 0 && ++places > 6) return {};
    }
    if ((negative && !n) || (places >= 0 && (!places || s.back() == '0'))) return {};
    for (int i = std::max(0, places); i < 6; ++i) {
        if (n > max_nm / 10) return {};
        n *= 10;
    }
    return negative ? -n : n;
}

std::optional<U64> scalar(View s) {
    if (s.empty()) return {};
    double value = 0;
    const auto end = s.data() + s.size();
    const auto res = kr::from_chars_double(s.data(), end, value);
    if (res.ec != std::errc{} || res.ptr != end || !std::isfinite(value)) return {};
    return std::bit_cast<U64>(value);
}

// Source net numbers are sparse. Named-only boards have synthetic IDs.
// Check identities against the decoded board, never against vector positions.
void check_references(const KiCadPcb& pcb) {
    std::map<int, View> nets;
    for (const auto& net : pcb.nets) nets.emplace(net.id, net.name);
    std::set<View> layers;
    for (const auto& layer : pcb.layers) layers.insert(layer.canonical_name);
    auto check_net = [&](const auto& item) {
        if (item.net_id <= 0) return;
        const auto it = nets.find(item.net_id);
        require(it != nets.end() && it->second == item.net_name, "hr.index: unknown net");
    };
    auto check_layer = [&](View layer) {
        require(layer.empty() || layers.contains(layer), "hr.index: unknown layer");
    };
    for (const auto& part : pcb.footprints) {
        for (const auto& pad : part.pads) {
            check_net(pad);
            for (const auto& name : pad.copper_layers) check_layer(name);
        }
    }
    for (const auto& track : pcb.segments) {
        check_net(track);
        check_layer(track.layer);
    }
    for (const auto& arc : pcb.arcs) {
        check_net(arc);
        check_layer(arc.layer);
    }
    for (const auto& via : pcb.vias) {
        check_net(via);
        check_layer(via.start_layer);
        check_layer(via.end_layer);
    }
    for (const auto& zone : pcb.zones) {
        check_net(zone);
        for (const auto& layer : zone.layers) check_layer(layer);
    }
}

struct Encoder {
    View text;
    Streams data;
    std::map<View, U64> ids;
    std::array<I64, 3> previous{};
    std::size_t pos = 0, entities = 0;

    U64 intern(View s) {
        const auto [it, added] = ids.try_emplace(s, ids.size());
        if (added) {
            var(data[1], s.size());
            data[1] += s;
        }
        return it->second;
    }

    void gap(std::string& stream, std::size_t end) {
        require(pos <= end && end <= text.size(), "hr.board: inconsistent byte span");
        var(stream, intern(text.substr(pos, end - pos)));
    }

    void node(std::string& stream, const KiCadSExpr& item, unsigned axis) {
        ++entities;
        gap(stream, item.byte_start);
        pos = item.byte_start;
        require(pos < item.byte_end && item.byte_end <= text.size(), "hr.board: invalid record");
        if (item.is_list) {
            var(stream, 0);
            ++pos;
            const auto& h = item.head();
            const bool xy = h == "start" || h == "end" || h == "mid" || h == "xy" ||
                            h == "at" || h == "center" || h == "offset" || h == "size";
            for (std::size_t i = 0; i < item.items.size(); ++i)
                node(stream, item.items[i], xy && i > 0 && i <= 2 ? static_cast<unsigned>(i) : 0);
            gap(stream, item.byte_end - 1);
            var(stream, 1);
        } else {
            const View token = text.substr(pos, item.byte_end - pos);
            if (auto nm = integer_nm(token)) {
                var(stream, 2 + axis);
                const auto delta = *nm - previous[axis];
                previous[axis] = *nm;
                var(stream, delta < 0 ? static_cast<U64>(-delta) * 2 - 1 : static_cast<U64>(delta) * 2);
            } else if (auto bits = scalar(token)) {
                var(stream, 5);
                put(stream, *bits, 8);
                var(stream, intern(token));
            } else {
                var(stream, 6 + intern(token));
            }
        }
        pos = item.byte_end;
    }

    void encode(const KiCadPcb& pcb) {
        check_references(pcb);
        text = pcb.raw_text;
        check_utf8(text);
        const auto& root = pcb.root;
        require(root.is_list && root.head() == "kicad_pcb" && root.byte_end <= text.size(),
                "hr.board: expected parsed board");
        auto& order = data[2];
        var(order, intern(text.substr(0, root.byte_start)));
        pos = root.byte_start + 1;
        var(order, root.size());
        for (const auto& item : root.items) {
            const auto id = section(item.head());
            var(order, id);
            node(data[id], item, 0);
        }
        gap(order, root.byte_end - 1);
        var(order, intern(text.substr(root.byte_end)));
        data[0] = meta(pcb, entities);
        std::string count;
        var(count, ids.size());
        data[1].insert(0, count);
        for (std::size_t i = 3; i < data.size(); ++i) data[i] += '\0';  // end of stream
        const HrReadLimits limits;
        require(ids.size() <= limits.strings && entities <= limits.entities && text.size() <= limits.board_bytes,
                "hr.limit: board too large");
    }
};

struct Decoder {
    std::vector<View> strings;
    std::array<I64, 3> previous{};
    std::string text;
    U64 remaining, entities;

    View lookup(U64 id) const {
        require(id < strings.size(), "hr.index: string out of range");
        return strings[static_cast<std::size_t>(id)];
    }
    void append(View s) {
        require(s.size() <= remaining, "hr.limit: expanded text too large");
        remaining -= s.size();
        text += s;
    }

    int line = 1;
    bool bare = false;

    void gap(View s, bool eof = false) {
        append(s);
        if (s.empty()) return;
        bool comment = false;
        for (const char c : s) {
            if (c == '\n') {
                ++line;
                comment = false;
            } else if (!comment) {
                if (c == '#' && !bare) comment = true;
                else require(c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v',
                             "hr.gap: expected whitespace or comment");
            }
            bare = false;
        }
        require(!comment || eof, "hr.gap: missing end of comment");
    }

    // Only the active chain is needed. A parent's vector grows only when
    // all its children have closed, so no pointer on the stack is invalidated.
    void node(Cursor& in, KiCadSExpr& root) {
        std::array<KiCadSExpr*, 512> stack;
        stack[0] = &root;
        unsigned depth = 0;
        do {
            gap(lookup(in.number()));
            const auto op = in.number();
            if (op == 1) {
                require(depth != 0, "hr.record: unexpected close");
                append(")");
                stack[depth--]->byte_end = text.size();
                bare = false;
                continue;
            }
            require(entities != 0, "hr.limit: entity count");
            --entities;
            auto& item = stack[depth]->items.emplace_back();
            const auto start = text.size();
            if (!op) {
                require(++depth < stack.size(), "hr.limit: nesting too deep");
                stack[depth] = &item;
                item.is_list = true;
                item.byte_start = start;
                item.line = line;
                bare = false;
                append("(");
                continue;
            }
            require(!bare, "hr.atom: missing separator");
            if (op <= 4) {
                auto& prev = previous[static_cast<std::size_t>(op - 2)];
                const auto n = in.number();
                require(n <= U64{4} * max_nm, "hr.number: delta overflow");
                prev += (n & 1) ? -1 - static_cast<I64>(n >> 1) : static_cast<I64>(n >> 1);
                require(prev >= -max_nm && prev <= max_nm, "hr.number: coordinate overflow");
                append(decimal(prev));
            } else if (op == 5) {
                const auto bits = in.get(8);
                const auto token = lookup(in.number());
                require(token.size() <= remaining && scalar(token) == bits, "hr.number: inconsistent binary64");
                append(token);
            } else {
                append(lookup(op - 6));
            }
            item = detail::native_atom(View(text).substr(start), line);
            item.byte_start = start;
            item.byte_end = text.size();
            bare = !item.quoted;
        } while (depth);
    }

    KiCadPcb decode(const Streams& data, const HrInfo& info, const HrReadLimits& limits, UnknownBoardToken policy) {
        remaining = info.board_bytes;
        entities = info.entities;
        Cursor table{data[1]};
        const auto count = table.number();
        require(count <= limits.strings && count <= table.rest.size(), "hr.limit: string count");
        for (U64 i = 0; i < count; ++i) {
            auto s = table.take(table.number());
            check_utf8(s);
            strings.push_back(s);
        }
        require(table.rest.empty(), "hr.strings: trailing data");
        std::array<Cursor, tags.size()> streams{};
        for (std::size_t i = 3; i < data.size(); ++i) streams[i].rest = data[i];
        Cursor order{data[2]};
        require(info.entities <= kicad_record_limit(static_cast<std::size_t>(info.board_bytes)) &&
                info.board_bytes <= static_cast<U64>(std::numeric_limits<int>::max() - 1),
                "hr.limit: native board too large");
        KiCadPcb board;
        auto& root = board.root;
        gap(lookup(order.number()));
        root.is_list = true;
        root.line = line;
        root.byte_start = text.size();
        append("(");
        const auto total = order.number();
        require(total <= entities && total <= order.rest.size(), "hr.limit: record count");
        for (U64 i = 0; i < total; ++i) {
            const auto id = order.number();
            require(id >= 3 && id < streams.size(), "hr.index: section out of range");
            node(streams[static_cast<std::size_t>(id)], root);
            require(id == section(root.items.back().head()), "hr.record: wrong section");
        }
        gap(lookup(order.number()));
        append(")");
        root.byte_end = text.size();
        bare = false;
        gap(lookup(order.number()), true);
        require(!entities && !remaining && order.rest.empty(), "hr.record: inconsistent length or count");
        for (std::size_t i = 3; i < streams.size(); ++i)
            require(streams[i].rest == "\0"sv, "hr.record: trailing data");
        board.raw_text = std::move(text);
        auto pcb = detail::board_from_records(std::move(board), policy);
        check_references(pcb);
        require(pcb.root.size() == total && meta(pcb, info.entities) == data[0], "hr.meta: board mismatch");
        return pcb;
    }
};

std::string read_prefix(const fs::path& path, U64& size, bool full, const HrReadLimits& limits) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    require(file && file.tellg() >= 0, "hr.io: cannot open board");
    size = static_cast<U64>(file.tellg());
    require(size <= limits.file_bytes && (full || size >= prefix_size + meta_size + footer_size),
            "hr.size: outside limits");
    std::string bytes(full ? static_cast<std::size_t>(size) : prefix_size + meta_size, '\0');
    file.seekg(0);
    require(static_cast<bool>(file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))),
            "hr.io: short read");
    if (full) require(file.peek() == std::char_traits<char>::eof() && !file.bad(), "hr.io: file changed");
    return bytes;
}
}  // namespace

std::string detail::read_native_bytes(const fs::path& path) {
    U64 size = 0;
    return read_prefix(path, size, true, {});
}

HrInfo inspect_hr_bytes(View bytes, HrReadLimits limits) {
    return metadata(directory(bytes, bytes.size(), limits), bytes, bytes.size(), limits);
}

HrInfo inspect_hr_file(const fs::path& path, HrReadLimits limits) {
    U64 size = 0;
    const auto prefix = read_prefix(path, size, false, limits);
    return metadata(directory(prefix, size, limits), prefix, size, limits);
}

KiCadPcb read_hr_bytes(View bytes, HrReadLimits limits, UnknownBoardToken policy) {
    const auto entries = directory(bytes, bytes.size(), limits);
    const auto info = metadata(entries, bytes, bytes.size(), limits);
    require(bytes.ends_with(sentinel), "hr.footer: sentinel mismatch");
    const auto body = bytes.size() - footer_size;
    require(bytes.substr(body, 32) == digest(bytes.substr(0, body)), "hr.footer: SHA-256 mismatch");
    Streams data;
    data[0] = bytes.substr(prefix_size, meta_size);
    for (std::size_t i = 1; i < tags.size(); ++i) {
        const auto& e = entries[i];
        const auto src = bytes.substr(static_cast<std::size_t>(e.offset), static_cast<std::size_t>(e.stored));
        if (e.flags) data[i] = unpack(src, e.raw);
        else data[i] = src;
        require(crc(data[i]) == e.checksum, "hr.section: CRC32C mismatch");
    }
    return Decoder{}.decode(data, info, limits, policy);
}

KiCadPcb read_hr_file(const fs::path& path, HrReadLimits limits, UnknownBoardToken policy) {
    U64 size = 0;
    return read_hr_bytes(read_prefix(path, size, true, limits), limits, policy);
}

std::string write_hr_bytes(const KiCadPcb& pcb, HrWriteOptions options) {
    Encoder encoder;
    encoder.encode(pcb);
    std::string entries, payload;
    for (std::size_t i = 0; i < tags.size(); ++i) {
        const auto& raw = encoder.data[i];
        const auto packed = options.compress && i && raw.size() > 16 ? pack(raw) : std::string{};
        const bool compressed = !packed.empty() && packed.size() < raw.size();
        const auto& stored = compressed ? packed : raw;
        entries += tags[i];
        put(entries, compressed ? 1 : 0, 4);
        put(entries, prefix_size + payload.size(), 8);
        put(entries, stored.size(), 8);
        put(entries, raw.size(), 8);
        put(entries, crc(raw), 4);
        payload += stored;
    }
    std::string out(hr_magic);
    put(out, 1, 2);
    put(out, 0, 2);
    put(out, 0, 4);
    put(out, prefix_size + payload.size() + footer_size, 8);
    put(out, tags.size(), 4);
    put(out, crc(out), 4);
    out += entries;
    out += payload;
    out += digest(out);
    out += sentinel;
    inspect_hr_bytes(out);
    return out;
}

void write_hr_file(const fs::path& path, const KiCadPcb& pcb, HrWriteOptions options) {
    const auto bytes = write_hr_bytes(pcb, options);
    std::string error;
    if (!write_file_atomic(path, bytes, &error, nullptr, true)) throw HrError("hr.io: " + error);
}
}  // namespace kr
