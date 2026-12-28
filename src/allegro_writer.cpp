// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "native_copper_writer_internal.hpp"

#include <algorithm>
#include <map>

#include "kr/allegro_reader.hpp"

namespace kr::native_copper {

// The ALGR directory points into the payload by relative offset. Extend the
// directory and prepend new list heads. No original object or link is edited.
std::string append_allegro(std::string_view bytes, const AllegroInput& in, const RouteResult& route) {
    const auto& rec = in.records;
    const auto field = [&](std::size_t at) { return get32(bytes, at, rec.big_endian); };
    const auto append = [&](std::string& dest, std::uint64_t value, unsigned count = 4) {
        append_integer(dest, value, count, rec.big_endian);
    };
    const std::size_t dir = field(48), count = field(52);
    const std::size_t data = field(56), size = field(60);
    native_require(allegro_revision_name(rec.revision_magic) && field(12) <= kAllegroDesignYDown &&
                       field(40) == kAllegroHeaderBytes && dir == kAllegroHeaderBytes + field(44) &&
                       dir + 16 * count == data && data + size == bytes.size() && field(104) == bytes.size() &&
                       field(108) == 0,
                   "native.unsupported_section");
    using Type = AllegroRecordType;
    static const std::map<Type, unsigned> sizes{
        {Type::ArcSeg, 64},         {Type::Cline, 16},         {Type::ClineSeg, 48}, {Type::CompInst, 40},
        {Type::CompDef, 20},        {Type::LayerPly, 32},      {Type::Net, 24},      {Type::Padstack, 44},
        {Type::PadstackLayer, 116}, {Type::Shape, 32},         {Type::ShapeVoid, 8}, {Type::PinInst, 36},
        {Type::ViaInst, 36},        {Type::ConstraintSet, 52}, {Type::Property, 12}};
    std::uint32_t last = 0;
    std::size_t offset = 0;
    for (std::size_t i = dir; i < data; i += 16) {
        last = std::max(last, field(i));
        const auto tag = field(i + 4);
        const auto flags = rec.big_endian ? tag & 0xffff : tag >> 16;
        const auto type = static_cast<Type>(rec.big_endian ? tag >> 16 : tag & 0xffff);
        unsigned allowed = 0;
        if (type == Type::Cline || type == Type::ClineSeg || type == Type::ViaInst || type == Type::Net ||
            type == Type::PinInst || type == Type::Shape)
            allowed = kAllegroFlagFixed;
        if (type == Type::CompInst) allowed = kAllegroFlagFixed | kAllegroFlagMirrored | kAllegroFlagUnfitted;
        if (type == Type::ArcSeg) allowed = kAllegroFlagFixed | kAllegroFlagClockwise;
        if (type == Type::LayerPly) allowed = kAllegroFlagInvertedPlane;
        native_require(sizes.contains(type) && (flags & ~allowed) == 0 && field(i + 8) == offset);
        std::size_t length = sizes.at(type);
        if (type == Type::PadstackLayer || type == Type::Shape || type == Type::ShapeVoid)
            length += std::size_t{16} * field(data + offset + length - 4);
        native_require(length == field(i + 12));
        offset += length;
    }
    native_require(offset == size, "native.unsupported_section");
    std::map<std::string, std::uint32_t> nets, vias;
    for (const auto& n : rec.nets) native_require(nets.emplace(n.name, n.object_id).second);
    for (const auto& v : rec.padstacks)
        if (v.is_via) native_require(vias.emplace(v.name, v.object_id).second);
    std::string directory, payload;
    auto object = [&](Type type, unsigned flags = 0) {
        native_require(last < UINT32_MAX && size + payload.size() <= UINT32_MAX);
        append(directory, ++last);
        append(directory, static_cast<unsigned>(type), 2);
        append(directory, flags, 2);
        append(directory, size + payload.size());
        append(directory, sizes.at(type));
        return last;
    };
    auto length = [&](double v) { append(payload, native_units(v, rec.dbu_to_um, 9e15), 8); };
    auto point = [&](Vec2 p) {
        length(p.x - rec.origin_um.x);
        length((rec.y_down ? -p.y : p.y) - rec.origin_um.y);
    };
    auto cline = field(92), via = field(96);
    visit_native(
        in.board, route,
        [&](std::size_t i, const NativeSegment& s) {
            const auto id = object(s.arc ? Type::ArcSeg : Type::ClineSeg,
                                   s.arc && (rec.y_down != s.clockwise) ? unsigned(kAllegroFlagClockwise) : 0u);
            append(payload, 0);
            append(payload, s.layer);
            length(s.width);
            point(s.start);
            point(s.end);
            if (s.arc) point(s.center);
            const auto previous = cline;
            cline = object(Type::Cline);
            append(payload, previous);
            append(payload, nets.at(in.board.nets[i].name));
            append(payload, id);
            append(payload, 0);
        },
        [&](std::size_t i, const RoutedVia& v, const ViaPadstack& vp) {
            const auto id = object(Type::ViaInst);
            append(payload, via);
            via = id;
            append(payload, nets.at(in.board.nets[i].name));
            append(payload, vias.at(vp.name));
            point(v.pos);
            append(payload, vp.top);
            append(payload, vp.bot);
        });
    std::string out(bytes.substr(0, data));
    out += directory;
    out.append(bytes.substr(data));
    out += payload;
    const auto set_field = [&](std::size_t at, std::size_t value) { put32(out, at, value, rec.big_endian); };
    set_field(52, count + directory.size() / 16);
    set_field(56, data + directory.size());
    set_field(60, size + payload.size());
    set_field(92, cline);
    set_field(96, via);
    set_field(104, out.size());
    return out;
}

}  // namespace kr::native_copper
