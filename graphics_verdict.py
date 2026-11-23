# SPDX-License-Identifier: AGPL-3.0-or-later
"""Adjudicate complete measured KiCad witness multisets for the four step 15 arms."""
import json
from collections import Counter

from native_contacts import difference


def repaired(witness, view, arm, graphics, pad):
    rule, detail, items = json.loads(witness)
    # Mask grouping is (rule, aperture UUIDs, [(kind, net), ...]).
    if view == "aperture_net" and rule == "solder_mask_bridge" and isinstance(detail, list):
        ids = set(detail)
    else:
        ids = {item[1] for item in items if item[0] == "fixed"}
    if arm in {"graphics", "combined"} and rule in {"clearance", "shorting_items", "solder_mask_bridge"}:
        if graphics.intersection(ids):
            return True
    return arm in {"pad", "combined"} and rule in {"clearance", "hole_clearance"} and pad in ids


def adjudicate(sample, profiles, arm, graphics, pad):
    """One entire measured profile must match. Only the arm's named repairs may disappear."""
    if arm not in {"control", "pad", "graphics", "combined"} or not profiles:
        raise ValueError("unknown routing arm or absent matched controls")
    comparisons, matches = {}, []
    for name, ref in profiles.items():
        mismatches = {}
        for view in ("physical", "aperture_net"):
            for direction in ("only_left", "only_right"):
                expected = Counter({w: count for w, count in ref["views"][view][direction].items()
                                    if not repaired(w, view, arm, graphics, pad)})
                actual = Counter(sample["views"][view][direction])
                if expected != actual:
                    mismatches[view + "_" + direction] = difference(expected, actual)
        for uuid in graphics:
            expected = Counter() if arm in {"graphics", "combined"} else Counter(ref["contacts"][uuid])
            actual = Counter(sample["native_graphic_contacts"][uuid])
            if expected != actual:
                mismatches["contact_" + uuid] = difference(expected, actual)
        if arm == "control" and sample["copper_sha256"] != ref["copper_sha256"]:
            mismatches["copper_sha256"] = [ref["copper_sha256"], sample["copper_sha256"]]
        comparisons[name] = mismatches
        if not mismatches:
            matches.append(name)
    return {"matching_controls": matches, "differences": comparisons}


def native_contacts_on_graphics(board, targets, geometry):
    import pcbnew
    from native_contacts import key

    contacts = {}
    for fp in board.GetFootprints():
        for item in fp.GraphicalItems():
            uuid = item.m_Uuid.AsString()
            if uuid not in targets:
                continue
            layer = item.GetLayer()
            side = {pcbnew.B_Mask: pcbnew.B_Cu, pcbnew.F_Mask: pcbnew.F_Cu}.get(layer, layer)
            shape = item.GetEffectiveShape(layer)
            contact = Counter()
            for track in board.GetTracks():
                if track.IsOnLayer(side) and shape.Collide(track.GetEffectiveShape(side), 0):
                    contact[key(geometry[track.m_Uuid.AsString()])] += 1
            contacts[uuid] = dict(contact)
    if set(contacts) != targets:
        raise ValueError("unmatched target graphic")
    return contacts


def geometry_hash(geometry):
    import hashlib
    from native_contacts import key
    return hashlib.sha256(key(sorted(Counter(key(item) for item in geometry.values()).items())).encode()).hexdigest()
