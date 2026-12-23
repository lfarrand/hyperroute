// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/via_protection.hpp"

namespace kr {

namespace {

struct Classified {
    ViaProtectionType type = ViaProtectionType::None;
    int faces = 0;  // 0 when the type has no side suffix
};

Classified classify(const ViaProtection& v) {
    using T = ViaProtectionType;
    const auto on = [](ViaFeature f) { return f == ViaFeature::Yes; };
    const auto count = [](bool front, bool back) { return (front ? 1 : 0) + (back ? 1 : 0); };
    const bool mask_front = on(v.tent_front) || on(v.cover_front);
    const bool mask_back = on(v.tent_back) || on(v.cover_back);
    const int masks = count(mask_front, mask_back);
    const int covers = count(on(v.cover_front), on(v.cover_back));
    const int plugs = count(on(v.plug_front), on(v.plug_back));

    if (on(v.capped)) return {on(v.filled) ? T::VII : T::Other, 0};
    // A filled hole has no room for a plug, so a plug does not change the type.
    if (on(v.filled)) return masks > 0 ? Classified{T::VI, masks} : Classified{T::V, 0};
    if (plugs > 0) {
        if (masks == 0) return {T::III, plugs};
        // Type IV needs a mask on each plugged face.
        const bool open_plug = (on(v.plug_front) && !mask_front) || (on(v.plug_back) && !mask_back);
        return open_plug ? Classified{T::Other, 0} : Classified{T::IV, plugs};
    }
    if (covers > 0) {
        // Type II puts a second mask on top of a tent.
        const bool cover_alone = (on(v.cover_front) && !on(v.tent_front)) || (on(v.cover_back) && !on(v.tent_back));
        return cover_alone ? Classified{T::Other, 0} : Classified{T::II, covers};
    }
    return masks > 0 ? Classified{T::I, masks} : Classified{};
}

}  // namespace

ViaProtection resolve_via_protection(const ViaProtection& via, const ViaProtection& board) {
    const auto pick = [](ViaFeature own, ViaFeature fallback) {
        return own == ViaFeature::FromBoard ? fallback : own;
    };
    return {pick(via.tent_front, board.tent_front),   pick(via.tent_back, board.tent_back),
            pick(via.cover_front, board.cover_front), pick(via.cover_back, board.cover_back),
            pick(via.plug_front, board.plug_front),   pick(via.plug_back, board.plug_back),
            pick(via.capped, board.capped),           pick(via.filled, board.filled)};
}

ViaProtectionType via_protection_type(const ViaProtection& resolved) {
    return classify(resolved).type;
}

const char* via_protection_type_name(ViaProtectionType type) {
    switch (type) {
        case ViaProtectionType::None: return "none";
        case ViaProtectionType::I: return "I";
        case ViaProtectionType::II: return "II";
        case ViaProtectionType::III: return "III";
        case ViaProtectionType::IV: return "IV";
        case ViaProtectionType::V: return "V";
        case ViaProtectionType::VI: return "VI";
        case ViaProtectionType::VII: return "VII";
        case ViaProtectionType::Other: return "other";
    }
    return "other";
}

std::string via_protection_label(const ViaProtection& resolved) {
    const Classified c = classify(resolved);
    std::string label = via_protection_type_name(c.type);
    if (c.faces > 0) label += c.faces == 1 ? "-a" : "-b";
    return label;
}

}  // namespace kr
