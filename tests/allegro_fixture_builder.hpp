// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Clean-room deterministic binary Allegro .brd fixture encoder for tests.
// Produces valid native binary .brd byte streams (little- or big-endian) as well
// as controlled negative/malformed binary mutations for refusal tests.

#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "kr/allegro_reader.hpp"

namespace krtest {

class AllegroBrdBuilder {
public:
    explicit AllegroBrdBuilder(bool big_endian = false) : be_(big_endian) {
        strings_.push_back('\0');  // offset 0 = ""
    }

    std::uint32_t add_string(const std::string& s) {
        if (s.empty()) return 0;
        auto it = str_offsets_.find(s);
        if (it != str_offsets_.end()) return it->second;
        const std::uint32_t off = static_cast<std::uint32_t>(strings_.size());
        strings_.append(s);
        strings_.push_back('\0');
        str_offsets_[s] = off;
        return off;
    }

    std::uint32_t alloc_id() { return next_id_++; }

    void add_record(std::uint32_t id, kr::AllegroRecordType type, std::uint16_t flags, std::string payload) {
        records_.push_back({id, static_cast<std::uint16_t>(type), flags, std::move(payload)});
    }

    void add_raw_record(std::uint32_t id, std::uint16_t raw_type, std::uint16_t flags, std::string payload) {
        records_.push_back({id, raw_type, flags, std::move(payload)});
    }

    // Little/big-endian primitive packers
    void put_u8(std::string& dst, std::uint8_t v) const { dst.push_back(static_cast<char>(v)); }
    void put_u16(std::string& dst, std::uint16_t v) const {
        if (be_) {
            dst.push_back(static_cast<char>((v >> 8) & 0xFFu));
            dst.push_back(static_cast<char>(v & 0xFFu));
        } else {
            dst.push_back(static_cast<char>(v & 0xFFu));
            dst.push_back(static_cast<char>((v >> 8) & 0xFFu));
        }
    }
    void put_u32(std::string& dst, std::uint32_t v) const {
        if (be_) {
            dst.push_back(static_cast<char>((v >> 24) & 0xFFu));
            dst.push_back(static_cast<char>((v >> 16) & 0xFFu));
            dst.push_back(static_cast<char>((v >> 8) & 0xFFu));
            dst.push_back(static_cast<char>(v & 0xFFu));
        } else {
            dst.push_back(static_cast<char>(v & 0xFFu));
            dst.push_back(static_cast<char>((v >> 8) & 0xFFu));
            dst.push_back(static_cast<char>((v >> 16) & 0xFFu));
            dst.push_back(static_cast<char>((v >> 24) & 0xFFu));
        }
    }
    void put_i32(std::string& dst, std::int32_t v) const { put_u32(dst, static_cast<std::uint32_t>(v)); }
    void put_i64(std::string& dst, std::int64_t v) const {
        const auto u = static_cast<std::uint64_t>(v);
        if (be_) {
            put_u32(dst, static_cast<std::uint32_t>(u >> 32));
            put_u32(dst, static_cast<std::uint32_t>(u & 0xFFFFFFFFu));
        } else {
            put_u32(dst, static_cast<std::uint32_t>(u & 0xFFFFFFFFu));
            put_u32(dst, static_cast<std::uint32_t>(u >> 32));
        }
    }

    struct HeaderFields {
        std::uint32_t magic = 0x00140E00u;  // Allegro 17.4
        std::uint32_t container_sig = kr::kAllegroContainerSignature;
        std::uint16_t format_minor = kr::kAllegroFormatMinor;
        std::uint8_t unit_code = static_cast<std::uint8_t>(kr::AllegroUnit::Mm);
        std::uint8_t accuracy = 4;
        std::uint32_t design_flags = kr::kAllegroDesignNone;
        std::int64_t origin_x_dbu = 0;
        std::int64_t origin_y_dbu = 0;
        std::string design_name;
        std::string banner = "Cadence Allegro PCB Designer 17.4";
        std::uint32_t head_stackup = 0;
        std::uint32_t head_padstack = 0;
        std::uint32_t head_comp_def = 0;
        std::uint32_t head_comp_inst = 0;
        std::uint32_t head_net = 0;
        std::uint32_t head_cset = 0;
        std::uint32_t head_shape = 0;
        std::uint32_t head_cline = 0;
        std::uint32_t head_via = 0;
        std::uint32_t head_prop = 0;
    };

    std::string build(const HeaderFields& hf) {
        const std::uint32_t name_s = add_string(hf.design_name);
        const std::uint32_t banner_s = add_string(hf.banner);

        std::string data_blob;
        std::string dir_blob;
        dir_blob.reserve(records_.size() * 16u);
        for (const auto& rec : records_) {
            const std::uint32_t off = static_cast<std::uint32_t>(data_blob.size());
            const std::uint32_t sz = static_cast<std::uint32_t>(rec.payload.size());
            data_blob.append(rec.payload);
            put_u32(dir_blob, rec.id);
            put_u16(dir_blob, rec.type);
            put_u16(dir_blob, rec.flags);
            put_u32(dir_blob, off);
            put_u32(dir_blob, sz);
        }

        const std::uint32_t str_off = static_cast<std::uint32_t>(kr::kAllegroHeaderBytes);
        const std::uint32_t str_sz = static_cast<std::uint32_t>(strings_.size());
        const std::uint32_t dir_off = str_off + str_sz;
        const std::uint32_t dir_cnt = static_cast<std::uint32_t>(records_.size());
        const std::uint32_t data_off = dir_off + static_cast<std::uint32_t>(dir_blob.size());
        const std::uint32_t data_sz = static_cast<std::uint32_t>(data_blob.size());
        const std::uint32_t total_sz = data_off + data_sz;

        std::string hdr;
        hdr.reserve(kr::kAllegroHeaderBytes);
        put_u32(hdr, hf.magic);
        put_u32(hdr, hf.container_sig);
        put_u16(hdr, hf.format_minor);
        put_u8(hdr, hf.unit_code);
        put_u8(hdr, hf.accuracy);
        put_u32(hdr, hf.design_flags);
        put_i64(hdr, hf.origin_x_dbu);
        put_i64(hdr, hf.origin_y_dbu);
        put_u32(hdr, name_s);
        put_u32(hdr, banner_s);
        put_u32(hdr, str_off);
        put_u32(hdr, str_sz);
        put_u32(hdr, dir_off);
        put_u32(hdr, dir_cnt);
        put_u32(hdr, data_off);
        put_u32(hdr, data_sz);
        put_u32(hdr, hf.head_stackup);
        put_u32(hdr, hf.head_padstack);
        put_u32(hdr, hf.head_comp_def);
        put_u32(hdr, hf.head_comp_inst);
        put_u32(hdr, hf.head_net);
        put_u32(hdr, hf.head_cset);
        put_u32(hdr, hf.head_shape);
        put_u32(hdr, hf.head_cline);
        put_u32(hdr, hf.head_via);
        put_u32(hdr, hf.head_prop);
        put_u32(hdr, total_sz);
        put_u32(hdr, 0u);

        std::string out;
        out.reserve(total_sz);
        out.append(hdr);
        out.append(strings_);
        out.append(dir_blob);
        out.append(data_blob);
        return out;
    }

private:
    struct Record {
        std::uint32_t id;
        std::uint16_t type;
        std::uint16_t flags;
        std::string payload;
    };

    bool be_;
    std::uint32_t next_id_ = 1;
    std::string strings_;
    std::unordered_map<std::string, std::uint32_t> str_offsets_;
    std::vector<Record> records_;
};

// High-level serializer from a kr::AllegroBoard specification into a clean-room
// native Allegro binary .brd stream for deterministic fixture generation.
inline std::string encode_allegro_brd(const kr::AllegroBoard& spec) {
    AllegroBrdBuilder b(spec.big_endian);
    const std::string uname = spec.unit_name.empty() ? kr::allegro_unit_name(spec.unit) : spec.unit_name;
    double scale = 1.0;
    for (std::uint8_t i = 0; i < spec.accuracy; ++i) scale *= 10.0;
    const double dbu_to_um = kr::unit_to_um(uname) / scale;
    auto to_dbu = [&](double um) -> std::int64_t {
        return static_cast<std::int64_t>(std::llround(um / dbu_to_um));
    };
    auto to_rel_dbu = [&](double abs_um, double orig_um) -> std::int64_t {
        return to_dbu(abs_um - orig_um);
    };

    auto encode_props = [&](const std::vector<kr::AllegroProperty>& props) -> std::uint32_t {
        std::uint32_t head = 0;
        for (std::size_t i = props.size(); i-- > 0;) {
            const std::uint32_t id = b.alloc_id();
            std::string p;
            b.put_u32(p, head);
            b.put_u32(p, b.add_string(props[i].key));
            b.put_u32(p, b.add_string(props[i].value));
            b.add_record(id, kr::AllegroRecordType::Property, kr::kAllegroFlagNone, std::move(p));
            head = id;
        }
        return head;
    };

    AllegroBrdBuilder::HeaderFields hf;
    hf.magic = spec.revision_magic ? spec.revision_magic : 0x00140E00u;
    hf.unit_code = static_cast<std::uint8_t>(spec.unit == kr::AllegroUnit::Unknown ? kr::AllegroUnit::Mm : spec.unit);
    hf.accuracy = spec.accuracy;
    hf.design_flags = spec.y_down ? kr::kAllegroDesignYDown : kr::kAllegroDesignNone;
    hf.origin_x_dbu = to_dbu(spec.origin_um.x);
    hf.origin_y_dbu = to_dbu(spec.origin_um.y);
    hf.design_name = spec.design_name;
    if (!spec.banner.empty()) hf.banner = spec.banner;

    // 1. Stackup plies
    for (std::size_t i = spec.stackup.size(); i-- > 0;) {
        const auto& ply = spec.stackup[i];
        const std::uint32_t id = b.alloc_id();
        std::string p;
        b.put_u32(p, hf.head_stackup);
        b.put_u32(p, b.add_string(ply.name));
        b.put_u8(p, static_cast<std::uint8_t>(ply.kind));
        b.put_u8(p, 0);
        b.put_u8(p, 0);
        b.put_u8(p, 0);
        b.put_i64(p, to_dbu(ply.thickness_um));
        b.put_u32(p, static_cast<std::uint32_t>(std::llround(ply.er * 1000.0)));
        b.put_u32(p, static_cast<std::uint32_t>(std::llround(ply.conductivity_s_m / 1000.0)));
        b.put_u32(p, b.add_string(ply.material));
        const std::uint16_t flags = ply.inverted_plane ? kr::kAllegroFlagInvertedPlane : kr::kAllegroFlagNone;
        b.add_record(id, kr::AllegroRecordType::LayerPly, flags, std::move(p));
        hf.head_stackup = id;
    }

    // 2. Constraints
    std::map<std::string, std::uint32_t> cset_ids;
    for (std::size_t i = spec.constraints.size(); i-- > 0;) {
        const auto& cs = spec.constraints[i];
        const std::uint32_t id = b.alloc_id();
        std::string p;
        b.put_u32(p, hf.head_cset);
        b.put_u8(p, static_cast<std::uint8_t>(cs.kind));
        b.put_u8(p, 0);
        b.put_u8(p, 0);
        b.put_u8(p, 0);
        b.put_u32(p, b.add_string(cs.name));
        b.put_u32(p, b.add_string(cs.target_class));
        b.put_i64(p, to_dbu(cs.min_width_um));
        b.put_i64(p, to_dbu(cs.opt_width_um));
        b.put_i64(p, to_dbu(cs.min_clearance_um));
        b.put_i64(p, to_dbu(cs.plane_clearance_um));
        b.put_u32(p, b.add_string(cs.external_ref));
        const std::uint16_t flags = cs.supported ? kr::kAllegroFlagNone : kr::kAllegroFlagUnsupportedRule;
        b.add_record(id, kr::AllegroRecordType::ConstraintSet, flags, std::move(p));
        cset_ids[cs.name] = id;
        hf.head_cset = id;
    }

    // 3. Padstacks
    std::map<std::string, std::uint32_t> ps_ids;
    for (std::size_t i = spec.padstacks.size(); i-- > 0;) {
        const auto& ps = spec.padstacks[i];
        std::uint32_t first_layer = 0;
        for (std::size_t j = ps.layers.size(); j-- > 0;) {
            const auto& pl = ps.layers[j];
            const std::uint32_t pl_id = b.alloc_id();
            std::string lp;
            b.put_u32(lp, first_layer);
            b.put_i32(lp, pl.copper_layer);
            b.put_u32(lp, b.add_string(pl.layer_name));
            b.put_u8(lp, static_cast<std::uint8_t>(pl.regular.figure));
            b.put_u8(lp, 0);
            b.put_u8(lp, 0);
            b.put_u8(lp, 0);
            b.put_i64(lp, to_dbu(pl.regular.width_um));
            b.put_i64(lp, to_dbu(pl.regular.height_um));
            b.put_i64(lp, to_dbu(pl.regular.offset_um.x));
            b.put_i64(lp, to_dbu(pl.regular.offset_um.y));
            b.put_u8(lp, static_cast<std::uint8_t>(pl.thermal.figure));
            b.put_u8(lp, static_cast<std::uint8_t>(pl.thermal.spoke_count));
            b.put_u8(lp, 0);
            b.put_u8(lp, 0);
            b.put_i64(lp, to_dbu(pl.thermal.width_um));
            b.put_i64(lp, to_dbu(pl.thermal.height_um));
            b.put_i64(lp, to_dbu(pl.thermal.spoke_width_um));
            b.put_u8(lp, static_cast<std::uint8_t>(pl.antipad.figure));
            b.put_u8(lp, 0);
            b.put_u8(lp, 0);
            b.put_u8(lp, 0);
            b.put_i64(lp, to_dbu(pl.antipad.width_um));
            b.put_i64(lp, to_dbu(pl.antipad.height_um));
            b.put_i64(lp, to_dbu(pl.antipad.offset_um.x));
            b.put_i64(lp, to_dbu(pl.antipad.offset_um.y));
            b.put_u32(lp, static_cast<std::uint32_t>(pl.regular.polygon_um.size()));
            for (const auto& pt : pl.regular.polygon_um) {
                b.put_i64(lp, to_dbu(pt.x));
                b.put_i64(lp, to_dbu(pt.y));
            }
            b.add_record(pl_id, kr::AllegroRecordType::PadstackLayer, kr::kAllegroFlagNone, std::move(lp));
            first_layer = pl_id;
        }
        const std::uint32_t id = b.alloc_id();
        std::string p;
        b.put_u32(p, hf.head_padstack);
        b.put_u32(p, b.add_string(ps.name));
        b.put_u8(p, static_cast<std::uint8_t>(ps.plating));
        b.put_u8(p, static_cast<std::uint8_t>(ps.hole_shape));
        b.put_u8(p, ps.is_via ? 1u : 0u);
        b.put_u8(p, static_cast<std::uint8_t>(ps.via_kind));
        b.put_i64(p, to_dbu(ps.drill_width_um));
        b.put_i64(p, to_dbu(ps.drill_height_um));
        b.put_i32(p, static_cast<std::int32_t>(std::llround(ps.slot_rotation_deg * 1000.0)));
        b.put_i32(p, ps.start_layer);
        b.put_i32(p, ps.end_layer);
        b.put_u32(p, first_layer);
        b.add_record(id, kr::AllegroRecordType::Padstack, kr::kAllegroFlagNone, std::move(p));
        ps_ids[ps.name] = id;
        hf.head_padstack = id;
    }

    // 4. Component definitions
    std::map<std::string, std::uint32_t> def_ids;
    for (std::size_t i = spec.comp_defs.size(); i-- > 0;) {
        const auto& def = spec.comp_defs[i];
        const std::uint32_t fp = encode_props(def.properties);
        const std::uint32_t id = b.alloc_id();
        std::string p;
        b.put_u32(p, hf.head_comp_def);
        b.put_u32(p, b.add_string(def.package));
        b.put_u32(p, b.add_string(def.device_type));
        b.put_u32(p, b.add_string(def.value));
        b.put_u32(p, fp);
        b.add_record(id, kr::AllegroRecordType::CompDef, kr::kAllegroFlagNone, std::move(p));
        def_ids[def.package] = id;
        hf.head_comp_def = id;
    }

    // 5. Nets
    std::map<std::string, std::uint32_t> net_ids;
    for (std::size_t i = spec.nets.size(); i-- > 0;) {
        const auto& net = spec.nets[i];
        const std::uint32_t fp = encode_props(net.properties);
        const std::uint32_t id = b.alloc_id();
        std::string p;
        b.put_u32(p, hf.head_net);
        b.put_u32(p, b.add_string(net.name));
        b.put_u32(p, b.add_string(net.net_class));
        b.put_u32(p, net.physical_cset.empty() ? 0u : cset_ids[net.physical_cset]);
        b.put_u32(p, net.spacing_cset.empty() ? 0u : cset_ids[net.spacing_cset]);
        b.put_u32(p, fp);
        const std::uint16_t flags = net.fixed ? kr::kAllegroFlagFixed : kr::kAllegroFlagNone;
        b.add_record(id, kr::AllegroRecordType::Net, flags, std::move(p));
        net_ids[net.name] = id;
        hf.head_net = id;
    }

    // 6. Components and pins
    for (std::size_t i = spec.components.size(); i-- > 0;) {
        const auto& comp = spec.components[i];
        std::uint32_t first_pin = 0;
        for (std::size_t j = spec.pins.size(); j-- > 0;) {
            const auto& pin = spec.pins[j];
            if (pin.refdes != comp.refdes) continue;
            const std::uint32_t pid = b.alloc_id();
            std::string pp;
            b.put_u32(pp, first_pin);
            b.put_u32(pp, b.add_string(pin.pin_number));
            b.put_u32(pp, ps_ids[pin.padstack_name]);
            b.put_u32(pp, pin.net_name.empty() ? 0u : net_ids[pin.net_name]);
            b.put_i64(pp, to_rel_dbu(pin.pos_um.x, spec.origin_um.x));
            b.put_i64(pp, to_rel_dbu(pin.pos_um.y, spec.origin_um.y));
            b.put_i32(pp, static_cast<std::int32_t>(std::llround(pin.rotation_deg * 1000.0)));
            const std::uint16_t pflags = pin.fixed ? kr::kAllegroFlagFixed : kr::kAllegroFlagNone;
            b.add_record(pid, kr::AllegroRecordType::PinInst, pflags, std::move(pp));
            first_pin = pid;
        }
        const std::uint32_t fp = encode_props(comp.properties);
        const std::uint32_t id = b.alloc_id();
        std::string p;
        b.put_u32(p, hf.head_comp_inst);
        b.put_u32(p, b.add_string(comp.refdes));
        b.put_u32(p, def_ids.count(comp.package) ? def_ids[comp.package] : 0u);
        b.put_i64(p, to_rel_dbu(comp.pos_um.x, spec.origin_um.x));
        b.put_i64(p, to_rel_dbu(comp.pos_um.y, spec.origin_um.y));
        b.put_i32(p, static_cast<std::int32_t>(std::llround(comp.rotation_deg * 1000.0)));
        b.put_u32(p, first_pin);
        b.put_u32(p, fp);
        std::uint16_t cflags = kr::kAllegroFlagNone;
        if (comp.fixed) cflags |= kr::kAllegroFlagFixed;
        if (comp.mirrored) cflags |= kr::kAllegroFlagMirrored;
        if (!comp.fitted) cflags |= kr::kAllegroFlagUnfitted;
        b.add_record(id, kr::AllegroRecordType::CompInst, cflags, std::move(p));
        hf.head_comp_inst = id;
    }

    // 7. Shapes and voids
    for (std::size_t i = spec.shapes.size(); i-- > 0;) {
        const auto& sh = spec.shapes[i];
        std::uint32_t first_void = 0;
        for (std::size_t j = sh.voids.size(); j-- > 0;) {
            const auto& v = sh.voids[j];
            const std::uint32_t vid = b.alloc_id();
            std::string vp;
            b.put_u32(vp, first_void);
            b.put_u32(vp, static_cast<std::uint32_t>(v.outline_um.size()));
            for (const auto& pt : v.outline_um) {
                b.put_i64(vp, to_rel_dbu(pt.x, spec.origin_um.x));
                b.put_i64(vp, to_rel_dbu(pt.y, spec.origin_um.y));
            }
            b.add_record(vid, kr::AllegroRecordType::ShapeVoid, kr::kAllegroFlagNone, std::move(vp));
            first_void = vid;
        }
        const std::uint32_t id = b.alloc_id();
        std::string p;
        b.put_u32(p, hf.head_shape);
        b.put_u8(p, static_cast<std::uint8_t>(sh.role));
        b.put_u8(p, 0);
        b.put_u8(p, 0);
        b.put_u8(p, 0);
        b.put_i32(p, sh.copper_layer);
        b.put_u32(p, sh.net_name.empty() ? 0u : net_ids[sh.net_name]);
        b.put_i64(p, to_dbu(sh.clearance_um));
        b.put_u32(p, first_void);
        b.put_u32(p, static_cast<std::uint32_t>(sh.outline_um.size()));
        for (const auto& pt : sh.outline_um) {
            b.put_i64(p, to_rel_dbu(pt.x, spec.origin_um.x));
            b.put_i64(p, to_rel_dbu(pt.y, spec.origin_um.y));
        }
        std::uint16_t sflags = kr::kAllegroFlagNone;
        if (sh.fixed) sflags |= kr::kAllegroFlagFixed;
        if (!sh.filled) sflags |= kr::kAllegroFlagUnfilled;
        b.add_record(id, kr::AllegroRecordType::Shape, sflags, std::move(p));
        hf.head_shape = id;
    }

    // 8. Routed CLINE segments / arcs (one Cline per segment group by cline_id or per segment)
    for (std::size_t i = spec.segments.size(); i-- > 0;) {
        const auto& seg = spec.segments[i];
        const std::uint32_t sid = b.alloc_id();
        std::string sp;
        b.put_u32(sp, 0u);
        b.put_i32(sp, seg.copper_layer);
        b.put_i64(sp, to_dbu(seg.width_um));
        b.put_i64(sp, to_rel_dbu(seg.start_um.x, spec.origin_um.x));
        b.put_i64(sp, to_rel_dbu(seg.start_um.y, spec.origin_um.y));
        b.put_i64(sp, to_rel_dbu(seg.end_um.x, spec.origin_um.x));
        b.put_i64(sp, to_rel_dbu(seg.end_um.y, spec.origin_um.y));
        std::uint16_t sflags = seg.fixed ? kr::kAllegroFlagFixed : kr::kAllegroFlagNone;
        if (seg.is_arc) {
            b.put_i64(sp, to_rel_dbu(seg.center_um.x, spec.origin_um.x));
            b.put_i64(sp, to_rel_dbu(seg.center_um.y, spec.origin_um.y));
            if (seg.clockwise) sflags |= kr::kAllegroFlagClockwise;
            b.add_record(sid, kr::AllegroRecordType::ArcSeg, sflags, std::move(sp));
        } else {
            b.add_record(sid, kr::AllegroRecordType::ClineSeg, sflags, std::move(sp));
        }

        const std::uint32_t cid = b.alloc_id();
        std::string cp;
        b.put_u32(cp, hf.head_cline);
        b.put_u32(cp, seg.net_name.empty() ? 0u : net_ids[seg.net_name]);
        b.put_u32(cp, sid);
        b.put_u32(cp, 0u);
        b.add_record(cid, kr::AllegroRecordType::Cline, seg.fixed ? kr::kAllegroFlagFixed : kr::kAllegroFlagNone,
                     std::move(cp));
        hf.head_cline = cid;
    }

    // 9. Placed vias
    for (std::size_t i = spec.vias.size(); i-- > 0;) {
        const auto& v = spec.vias[i];
        const std::uint32_t id = b.alloc_id();
        std::string p;
        b.put_u32(p, hf.head_via);
        b.put_u32(p, v.net_name.empty() ? 0u : net_ids[v.net_name]);
        b.put_u32(p, ps_ids[v.padstack_name]);
        b.put_i64(p, to_rel_dbu(v.pos_um.x, spec.origin_um.x));
        b.put_i64(p, to_rel_dbu(v.pos_um.y, spec.origin_um.y));
        b.put_i32(p, v.start_layer);
        b.put_i32(p, v.end_layer);
        b.add_record(id, kr::AllegroRecordType::ViaInst, v.fixed ? kr::kAllegroFlagFixed : kr::kAllegroFlagNone,
                     std::move(p));
        hf.head_via = id;
    }

    // 10. Board-level properties
    hf.head_prop = encode_props(spec.properties);
    return b.build(hf);
}

// Canonical asymmetric 4-layer native Allegro v17.4 test board specification:
// - 4 copper layers + 3 distinct dielectric plies (asymmetric thicknesses)
// - Asymmetric per-layer pad/thermal/antipad padstacks
// - Blind via (TOP..GND_PLANE), buried via (GND_PLANE..IN2_SIG), through via (TOP..BOTTOM)
// - Plated oval slot (J1-3) and unplated rectangular mounting slot (H1-1, DNP)
// - Ground plane on GND_PLANE with an explicit interior void
// - Protected FIXED routed track (SIG_LOCKED) plus a routed circular arc (GND)
// - High-speed class rules + default physical/spacing rules
inline kr::AllegroBoard make_asymmetric_multilayer_allegro_spec(bool big_endian = false) {
    kr::AllegroBoard s;
    s.revision_magic = 0x00140E00u;  // Allegro 17.4
    s.big_endian = big_endian;
    s.design_name = "allegro_multilayer_demo";
    s.banner = "Cadence Allegro PCB Designer 17.4-2019";
    s.unit = kr::AllegroUnit::Mm;
    s.unit_name = "mm";
    s.accuracy = 4;  // 0.0001 mm = 0.1 um
    s.origin_um = {1000.0, 500.0};

    s.stackup = {
        {0, "TOP", kr::AllegroPlyKind::Conductor, 0, 35.0, 0.0, 58000000.0, "COPPER", false},
        {0, "PREPREG_1", kr::AllegroPlyKind::Dielectric, -1, 120.0, 4.10, 0.0, "FR4_2116", false},
        {0, "GND_PLANE", kr::AllegroPlyKind::Plane, 1, 17.5, 0.0, 58000000.0, "COPPER", false},
        {0, "CORE_MID", kr::AllegroPlyKind::Dielectric, -1, 760.0, 4.40, 0.0, "FR4_CORE", false},
        {0, "IN2_SIG", kr::AllegroPlyKind::Conductor, 2, 17.5, 0.0, 58000000.0, "COPPER", false},
        {0, "PREPREG_2", kr::AllegroPlyKind::Dielectric, -1, 210.0, 4.25, 0.0, "FR4_7628", false},
        {0, "BOTTOM", kr::AllegroPlyKind::Conductor, 3, 35.0, 0.0, 58000000.0, "COPPER", false},
    };

    s.constraints = {
        {0, kr::AllegroConstraintKind::Physical, "DEFAULT_PHYS", "", 180.0, 200.0, 0.0, 0.0, "", true},
        {0, kr::AllegroConstraintKind::Spacing, "DEFAULT_SPC", "", 0.0, 0.0, 180.0, 250.0, "", true},
        {0, kr::AllegroConstraintKind::Physical, "HS_PHYS", "HIGH_SPEED", 220.0, 250.0, 0.0, 0.0, "", true},
        {0, kr::AllegroConstraintKind::Spacing, "HS_SPC", "HIGH_SPEED", 0.0, 0.0, 220.0, 300.0, "", true},
    };

    // Padstacks
    {
        kr::AllegroPadstack ps;
        ps.name = "SMD_TOP_ASYM";
        ps.plating = kr::AllegroDrillPlating::None;
        ps.hole_shape = kr::AllegroHoleShape::None;
        kr::AllegroPadLayer pl;
        pl.copper_layer = 0;
        pl.layer_name = "TOP";
        pl.regular = {kr::AllegroPadFigure::Rect, 900.0, 600.0, {50.0, 0.0}, 0.0, 0, {}};
        ps.layers.push_back(pl);
        s.padstacks.push_back(ps);
    }
    {
        kr::AllegroPadstack ps;
        ps.name = "SMD_BOT_OBLONG";
        kr::AllegroPadLayer pl;
        pl.copper_layer = 3;
        pl.layer_name = "BOTTOM";
        pl.regular = {kr::AllegroPadFigure::Oblong, 1000.0, 600.0, {0.0, 0.0}, 0.0, 0, {}};
        ps.layers.push_back(pl);
        s.padstacks.push_back(ps);
    }
    {
        kr::AllegroPadstack ps;
        ps.name = "TH_ASYM_PAD";
        ps.plating = kr::AllegroDrillPlating::Plated;
        ps.hole_shape = kr::AllegroHoleShape::Circle;
        ps.drill_width_um = 600.0;
        ps.drill_height_um = 600.0;
        ps.start_layer = 0;
        ps.end_layer = 3;
        ps.layers = {
            {0, 0, "TOP",
             {kr::AllegroPadFigure::Circle, 1200.0, 1200.0, {}, 0.0, 0, {}},
             {kr::AllegroPadFigure::Circle, 1400.0, 1400.0, {}, 250.0, 4, {}},
             {kr::AllegroPadFigure::Circle, 1600.0, 1600.0, {}, 0.0, 0, {}}},
            {0, 1, "GND_PLANE",
             {kr::AllegroPadFigure::Circle, 1000.0, 1000.0, {}, 0.0, 0, {}},
             {kr::AllegroPadFigure::Circle, 1300.0, 1300.0, {}, 200.0, 4, {}},
             {kr::AllegroPadFigure::Circle, 1800.0, 1800.0, {}, 0.0, 0, {}}},
            {0, 2, "IN2_SIG",
             {kr::AllegroPadFigure::Octagon, 1100.0, 1100.0, {}, 0.0, 0, {}},
             {},
             {kr::AllegroPadFigure::Circle, 1700.0, 1700.0, {}, 0.0, 0, {}}},
            {0, 3, "BOTTOM",
             {kr::AllegroPadFigure::Rect, 1300.0, 1100.0, {}, 0.0, 0, {}},
             {},
             {kr::AllegroPadFigure::Circle, 1600.0, 1600.0, {}, 0.0, 0, {}}},
        };
        s.padstacks.push_back(ps);
    }
    {
        kr::AllegroPadstack ps;
        ps.name = "SLOT_PLATED_OVAL";
        ps.plating = kr::AllegroDrillPlating::Plated;
        ps.hole_shape = kr::AllegroHoleShape::OvalSlot;
        ps.drill_width_um = 1600.0;
        ps.drill_height_um = 700.0;
        ps.slot_rotation_deg = 0.0;
        ps.start_layer = 0;
        ps.end_layer = 3;
        ps.layers = {
            {0, 0, "TOP",
             {kr::AllegroPadFigure::Oblong, 2200.0, 1300.0, {}, 0.0, 0, {}},
             {},
             {kr::AllegroPadFigure::Oblong, 2600.0, 1700.0, {}, 0.0, 0, {}}},
            {0, 1, "GND_PLANE",
             {},
             {},
             {kr::AllegroPadFigure::Oblong, 2600.0, 1700.0, {}, 0.0, 0, {}}},
            {0, 3, "BOTTOM",
             {kr::AllegroPadFigure::Oblong, 2200.0, 1300.0, {}, 0.0, 0, {}},
             {},
             {kr::AllegroPadFigure::Oblong, 2600.0, 1700.0, {}, 0.0, 0, {}}},
        };
        s.padstacks.push_back(ps);
    }
    {
        kr::AllegroPadstack ps;
        ps.name = "NPTH_MOUNT_SLOT";
        ps.plating = kr::AllegroDrillPlating::Unplated;
        ps.hole_shape = kr::AllegroHoleShape::RectSlot;
        ps.drill_width_um = 2000.0;
        ps.drill_height_um = 1000.0;
        ps.slot_rotation_deg = 90.0;
        ps.start_layer = 0;
        ps.end_layer = 3;
        s.padstacks.push_back(ps);
    }
    {
        kr::AllegroPadstack ps;
        ps.name = "VIA_THRU";
        ps.plating = kr::AllegroDrillPlating::Plated;
        ps.hole_shape = kr::AllegroHoleShape::Circle;
        ps.drill_width_um = 250.0;
        ps.drill_height_um = 250.0;
        ps.start_layer = 0;
        ps.end_layer = 3;
        ps.is_via = true;
        ps.via_kind = kr::ViaKind::Through;
        for (int l = 0; l < 4; ++l) {
            kr::AllegroPadLayer pl;
            pl.copper_layer = l;
            pl.regular = {kr::AllegroPadFigure::Circle, 550.0, 550.0, {}, 0.0, 0, {}};
            if (l == 1) pl.antipad = {kr::AllegroPadFigure::Circle, 900.0, 900.0, {}, 0.0, 0, {}};
            ps.layers.push_back(pl);
        }
        s.padstacks.push_back(ps);
    }
    {
        kr::AllegroPadstack ps;
        ps.name = "VIA_BLIND_T_G";
        ps.plating = kr::AllegroDrillPlating::Plated;
        ps.hole_shape = kr::AllegroHoleShape::Circle;
        ps.drill_width_um = 150.0;
        ps.drill_height_um = 150.0;
        ps.start_layer = 0;
        ps.end_layer = 1;
        ps.is_via = true;
        ps.via_kind = kr::ViaKind::Blind;
        for (int l = 0; l <= 1; ++l) {
            kr::AllegroPadLayer pl;
            pl.copper_layer = l;
            pl.regular = {kr::AllegroPadFigure::Circle, 350.0, 350.0, {}, 0.0, 0, {}};
            ps.layers.push_back(pl);
        }
        s.padstacks.push_back(ps);
    }
    {
        kr::AllegroPadstack ps;
        ps.name = "VIA_BURIED_1_2";
        ps.plating = kr::AllegroDrillPlating::Plated;
        ps.hole_shape = kr::AllegroHoleShape::Circle;
        ps.drill_width_um = 150.0;
        ps.drill_height_um = 150.0;
        ps.start_layer = 1;
        ps.end_layer = 2;
        ps.is_via = true;
        ps.via_kind = kr::ViaKind::Buried;
        for (int l = 1; l <= 2; ++l) {
            kr::AllegroPadLayer pl;
            pl.copper_layer = l;
            pl.regular = {kr::AllegroPadFigure::Circle, 350.0, 350.0, {}, 0.0, 0, {}};
            ps.layers.push_back(pl);
        }
        s.padstacks.push_back(ps);
    }

    // Component definitions
    s.comp_defs = {
        {0, "QFN_DEMO", "MCU_4L", "HR-MCU1", {{0, "POWER_W", "0.45"}}},
        {0, "CONN_SLOT", "HEADER_3P", "SLOT_HDR", {}},
        {0, "MECH_SLOT", "MOUNT_NPTH", "NPTH_SLOT", {}},
    };

    // Nets
    s.nets = {
        {0, "SIG_A", "HIGH_SPEED", 0, 0, "HS_PHYS", "HS_SPC", 0, 0, 0, false, {}},
        {0, "SIG_B", "", 0, 0, "DEFAULT_PHYS", "DEFAULT_SPC", 0, 0, 0, false, {}},
        {0, "SIG_LOCKED", "", 0, 0, "DEFAULT_PHYS", "DEFAULT_SPC", 0, 0, 0, true, {}},
        {0, "GND", "", 0, 0, "DEFAULT_PHYS", "DEFAULT_SPC", 0, 0, 0, false, {}},
    };

    // Components (board coordinates include origin {1000, 500})
    s.components = {
        {0, 0, "U1", "QFN_DEMO", "MCU_4L", "HR-MCU1", {5000.0, 4500.0}, 0.0, false, true, true, {}},
        {0, 0, "J1", "CONN_SLOT", "HEADER_3P", "SLOT_HDR", {17000.0, 4500.0}, 0.0, true, true, false, {}},
        {0, 0, "H1", "MECH_SLOT", "MOUNT_NPTH", "NPTH_SLOT", {11000.0, 13000.0}, 0.0, false, false, false, {}},
    };

    // Pins
    s.pins = {
        {0, 0, 0, 0, "U1", "1", "SMD_TOP_ASYM", "SIG_A", {5000.0, 4500.0}, 0.0, true},
        {0, 0, 0, 0, "U1", "2", "SMD_TOP_ASYM", "SIG_LOCKED", {5000.0, 7500.0}, 0.0, true},
        {0, 0, 0, 0, "U1", "3", "SMD_TOP_ASYM", "SIG_B", {5000.0, 10500.0}, 0.0, true},
        {0, 0, 0, 0, "U1", "4", "TH_ASYM_PAD", "GND", {8000.0, 4500.0}, 0.0, true},
        {0, 0, 0, 0, "J1", "1", "SMD_BOT_OBLONG", "SIG_A", {17000.0, 4500.0}, 0.0, false},
        {0, 0, 0, 0, "J1", "2", "SMD_TOP_ASYM", "SIG_LOCKED", {17000.0, 7500.0}, 0.0, false},
        {0, 0, 0, 0, "J1", "3", "SLOT_PLATED_OVAL", "SIG_B", {17000.0, 10500.0}, 0.0, false},
        {0, 0, 0, 0, "H1", "1", "NPTH_MOUNT_SLOT", "", {11000.0, 13000.0}, 0.0, false},
    };

    // Shapes: board outline, GND plane with interior void, inner-layer via keepout
    s.shapes = {
        {0, kr::AllegroShapeRole::BoardOutline, -1, 0, "", 0.0, true, true,
         {{1000.0, 500.0}, {21000.0, 500.0}, {21000.0, 15500.0}, {1000.0, 15500.0}}, {}},
        {0, kr::AllegroShapeRole::Plane, 1, 0, "GND", 300.0, true, false,
         {{2000.0, 1500.0}, {20000.0, 1500.0}, {20000.0, 14500.0}, {2000.0, 14500.0}},
         {{0, {{10000.0, 6000.0}, {12500.0, 6000.0}, {12500.0, 9000.0}, {10000.0, 9000.0}}}}},
        {0, kr::AllegroShapeRole::KeepoutVia, 2, 0, "", 0.0, true, false,
         {{13000.0, 2000.0}, {14500.0, 2000.0}, {14500.0, 3200.0}, {13000.0, 3200.0}}, {}},
    };

    // Protected FIXED routed track for SIG_LOCKED (connects U1-2 to J1-2 on TOP) + fixed arc on GND
    s.segments = {
        {0, 1, 0, "SIG_LOCKED", 0, 220.0, {5000.0, 7500.0}, {17000.0, 7500.0}, false, {}, false, true},
        {0, 2, 0, "GND", 0, 200.0, {8000.0, 4500.0}, {8000.0, 6100.0}, true, {7200.0, 5300.0}, false, true},
    };

    // Placed blind via (TOP..GND_PLANE) and buried via (GND_PLANE..IN2_SIG) on GND
    s.vias = {
        {0, 0, 0, "GND", "VIA_BLIND_T_G", {8000.0, 6100.0}, 0, 1, kr::ViaKind::Blind, true},
        {0, 0, 0, "GND", "VIA_BURIED_1_2", {9000.0, 6100.0}, 1, 2, kr::ViaKind::Buried, false},
    };

    return s;
}

}  // namespace krtest
