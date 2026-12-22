"""Give imported KiCad tracks stable identity and enumeration order before native DRC."""
import hashlib
import re
import uuid
from collections import Counter

# These are the top-level multiline records written by KiCad's native SaveBoard.
START = re.compile(rb"^\t\((?:segment|arc|via)(?=[\s)])", re.M)
BLOCK = re.compile(rb"^\t\((?:segment|arc|via)\r?\n.*?^\t\)\r?\n", re.M | re.S)
UUID = rb"[0-9a-fA-F]{8}-(?:[0-9a-fA-F]{4}-){3}[0-9a-fA-F]{12}"
ID = re.compile(rb'^(\t\t\(uuid ")(' + UUID + rb')("\)\r?$)', re.M)


def canonical_board(data):
    blocks = list(BLOCK.finditer(data))
    if len(blocks) != len(START.findall(data)):
        raise ValueError("unrecognized native route layout")
    counts = Counter()
    old_ids = set()
    stable = []
    for block in blocks:
        raw = block.group()
        fields = list(ID.finditer(raw))
        if len(fields) != 1:
            raise ValueError("native copper must have exactly one UUID")
        field, = fields
        old_ids.add(field[2].lower())
        without_id = raw[:field.start(2)] + raw[field.end(2):]
        key = hashlib.sha256(without_id.replace(b"\r\n", b"\n")).hexdigest()
        ordinal = counts[key]
        counts[key] += 1
        new = str(uuid.uuid5(uuid.NAMESPACE_URL, f"https://github.com/lfarrand/hyperroute/item40/{key}/{ordinal}")).encode()
        stable.append((new, raw[:field.start(2)] + new + raw[field.end(2):]))
    # A reference from a group or a rule would also need updating. These demos have none.
    all_ids = Counter(value.lower() for value in re.findall(UUID, data))
    if len(old_ids) != len(blocks) or any(all_ids[old] != 1 for old in old_ids):
        raise ValueError("native copper UUID is duplicated or referenced elsewhere")
    new_ids = {item[0] for item in stable}
    if len(new_ids) != len(blocks) or new_ids.intersection(all_ids.keys() - old_ids):
        raise ValueError("canonical copper UUID collision")
    ordered = iter(raw for _, raw in sorted(stable))
    return BLOCK.sub(lambda _: next(ordered), data)


def stabilize(path):
    data = canonical_board(path.read_bytes())
    path.write_bytes(data)
    return hashlib.sha256(data).hexdigest()
