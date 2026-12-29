"""Pinned Round 2 intake. No prompts, outcome labels or inference during screening."""

import json
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from bases import MODELS, REVISIONS, ROOT, sha

HOME = ROOT
SRC = HOME / "sources"
REPO = Path(__file__).resolve().parents[3]
PINS = ("train", "valid", "sealed")
OLD = HOME.parent / "ub5-v3"
RETIRED = {
    "siliconwitchery",
    "protocentral",
    "luminationlabs",
    "yamamotoworksdev",
    "swetland",
    "canbardo",
    "olimex",
    "greatscottgadgets",
    "shurik179",
    "glasgowembedded",
    "mjbots",
    "drandyhaas",
}
VALID = {
    "jvedder",
    "kononenko-k",
    "mage-control-systems-ltd",
    "theta-machines",
    "variegated-coffee",
    "flisboac",
}
SEALED = {
    "albertasat",
    "id8-engineering",
    "mawson-rovers",
    "metro94",
    "sedlak477",
    "spaceteam",
    "taroz",
    "ultimaterobotics",
}


def read(path):
    return json.loads(path.read_bytes())


def save(path, data):
    path.parent.mkdir(exist_ok=True, parents=True)
    path.write_text(json.dumps(data, sort_keys=True, indent=2, allow_nan=False) + "\n")


# Board files separately reviewed in mixed-format Tier A projects. Training only.
EXTRA = {
    "r2-openfasoc-tapeouts": "intel16/testsetup/src/dut/hw/ip/opentitan/ip/usbdev/pmod/dualpmod-kicad/dualpmod.kicad_pcb",
    "r2-atopile-compiler": "examples/esp32_minimal/layouts/esp32_minimal/esp32_minimal.kicad_pcb",
    "r2-polymorphic-blocks": "examples/CanAdapter/CanAdapter.kicad_pcb",
    "r2-skidl": "tests/examples/netlist_to_skidl/kicad_project/example_kicad_project.kicad_pcb",
    "r2-circuit-synth": "tests/kicad_to_python/04_esp32_c6_hierarchical/ESP32_C6_Dev_Board_reference/ESP32_C6_Dev_Board.kicad_pcb",
    "r2-codeyourpcb": "tests/fixtures/benchmark/stm32_breakout.kicad_pcb",
    "r2-kicad-evaltor": "examples/demo_circuit/esp_data_logger_board/esp_data_logger_board.kicad_pcb",
    "r2-pcb-inspector": "tests/golden_samples/kicad10_format/mixed_signal_board.kicad_pcb",
}


def inventory_rows():
    rows = []
    for src, expected in [
        ("neon", "93c24b443489f1e47b63d753dff3dd36a1b7f09a5dc050e749638a242b1cde5b"),
        ("codex", "43f87eb48f5269e84fe05c3214829e08dd6d14151b63d7fe21e295096c9b751a"),
    ]:
        file = ROOT / "manifests" / (src + ".json")
        assert sha(file) == expected
        rows.extend(read(file))
    result, reasons, repos = {}, {}, set()
    # Prefer Codex file-level scopes, one PCB per GitHub owner. Keep prior train owners in train.
    for row in reversed(rows):
        repo = row["url"].split("/tree/")[0].lower()
        owner = repo.split("/")[3]
        reason = None
        if row["redistributable_weights"] is not True:
            reason = "rights held or excluded"
        elif row["id"] == "r2-atopile-packages":
            reason = "duplicate owner"
        elif row["tier"] != "A" or (
            not row["format"].startswith("KiCad PCB") and row["id"] not in EXTRA
        ):
            reason = "outside verified Tier A PCB scope"
        elif owner in RETIRED:
            reason = "retired or benchmark owner"
        elif owner == "pmatecki97":
            reason = "conflicting Round 2 rights review"
        elif repo in repos:
            reason = "duplicate repository"
        elif owner == "antmicro" and row["id"] != "ov9281":
            reason = "reserved or duplicate antmicro"
        elif row["id"] in ("r2-pollen-ventouse", "r2-pionix-yak") or owner in result:
            reason = "duplicate owner"
        else:
            assert not row["training_approved"] and row["name"].lower() == "/".join(
                repo.split("/")[-2:]
            )
            part = (
                "valid" if owner in VALID else "sealed" if owner in SEALED else "train"
            )
            result[owner] = dict(row, owner=owner, part=part)
        repos.add(repo)
        reasons[row["id"]] = reason or "candidate"
    assert len(reasons) == len(rows) == 190
    return result, reasons


def manifest():
    return inventory_rows()[0]


def git(k, *args):
    return subprocess.check_output(["git", "-C", HOME / "trees" / k, *args])


def fetch(key, row, path):
    assert path and ".." not in Path(path).parts and not Path(path).is_absolute()
    rev = row["revision"]
    oid = git(key, "rev-parse", f"{rev}:{path}").strip()
    data = git(key, "cat-file", "blob", oid)
    assert (
        subprocess.check_output(["git", "hash-object", "--stdin"], input=data).strip()
        == oid
    )
    target = SRC / key / path
    target.parent.mkdir(exist_ok=True, parents=True)
    if not target.exists():
        target.write_bytes(data)
        target.chmod(0o444)
    assert target.resolve() == target and target.read_bytes() == data
    return target


def collect(key):
    row = manifest()[key]
    rev = row["revision"]
    tree = HOME / "trees" / key
    tree.mkdir(parents=True, exist_ok=True)
    if not (tree / "HEAD").exists():
        git(key, "init", "--bare", "-q")
        git(
            key, "remote", "add", "origin", "https://github.com/" + row["name"] + ".git"
        )
        git(key, "config", "remote.origin.promisor", "true")
        git(key, "config", "remote.origin.partialclonefilter", "blob:none")
    git(
        key,
        "fetch",
        "--filter=blob:none",
        "--depth=1",
        "--no-tags",
        "-q",
        "origin",
        rev,
    )
    assert git(key, "rev-parse", "FETCH_HEAD").decode().strip() == rev
    paths = git(key, "ls-tree", "-r", "--name-only", "-z", rev).decode().split("\0")
    boards = [p for p in paths if p.endswith(".kicad_pcb")]
    notices = [
        p
        for p in paths
        if Path(p).name.lower().startswith(("license", "notice", "copying", "cern-ohl"))
    ]
    save(tree / "paths.json", {"boards": boards, "notices": notices})
    evidence = row["evidence_url"].split(rev + "/")[1]
    fetch(key, row, evidence)
    print(key, boards[:10], notices[:10], flush=True)


if __name__ == "__main__" and sys.argv[1] == "trees":
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(collect, manifest()))


def candidates(key, row):
    paths = read(HOME / "trees" / key / "paths.json")
    scope = row["scope"] or ""
    if row["id"] in EXTRA:
        assert row["part"] == "train"
        boards = [EXTRA[row["id"]]]
        if key == "szymontex":
            row["license"] = "MIT"
    elif key == "vul-os":
        boards = ["Boards/Microcontrollers/SirMighty/SirMighty.kicad_pcb"]
        row["license"] = "MIT"
    elif key == "cimos":
        boards = paths["boards"]
    elif key in {"variegated-coffee", "spaceteam", "albertasat"}:
        folder = "BIRDS-X-PCB" if key == "albertasat" else "."
        boards = sorted(b for b in paths["boards"] if str(Path(b).parent) == folder)[:1]
    elif scope.startswith("Design connectivity"):
        boards = [scope.split("only. ")[1].split(" | ")[0]]
    elif key == "mjbots":
        boards = ["hw/c1/moteus_c1.kicad_pcb", "hw/x1/moteus_x1.kicad_pcb"]
    elif key == "ajkumar-1907":
        boards = ["dual-active-bridge/dual-active-bridge.kicad_pcb"]
    elif key == "eevengers":
        boards = [
            p for p in paths["boards"] if p.startswith("Hardware/Thunderscope_Rev")
        ]
    else:
        boards = [p for p in paths["boards"] if str(Path(p).parent) == (scope or ".")]
    assert boards and set(boards) <= set(paths["boards"])
    evidence = row["evidence_url"].split(row["revision"] + "/")[1]
    notices = {
        p
        for p in paths["notices"]
        if any(Path(p).parent in Path(b).parents for b in boards)
    }
    assert evidence in notices and not any("Yeti" in b for b in boards)
    grants = {p: fetch(key, row, p) for p in sorted(notices)}
    text = grants[evidence].read_text().lower()
    if row["license"] == "Apache-2.0":
        assert "apache license" in text and "version 2.0" in text
    elif row["license"] == "BSD-3-Clause":
        assert "bsd 3-clause" in text and "redistribution and use" in text
    elif row["license"] == "CC-BY-4.0":
        assert "attribution 4.0" in text
    elif row["license"] == "MIT":
        assert "permission is hereby granted" in text
    else:
        assert row["license"].startswith("CERN-OHL-P-2.0") and "cern" in text
        assert "permissive" in text or "cern-ohl-p" in text
    if key == "idea-fasoc":
        assert "Apache License" in grants["intel16/testsetup/LICENSE"].read_text()
    if key == "gallicchio":
        grants["gen/rpi_minimal/LICENSE.txt"] = fetch(
            key, row, "gen/rpi_minimal/LICENSE.txt"
        )
        assert "permission is hereby granted" in grants["LICENSE"].read_text().lower()
    if key == "eevengers":
        assert (
            "CERN Open Hardware Licence Version 2 - Permissive"
            in grants["Hardware/LICENSE"].read_text()
        )
        row["license"] = "CERN-OHL-P-2.0"
    return [
        {
            "path": b,
            "repository": row["name"],
            "id": row["id"],
            "git_blob": git(key, "rev-parse", row["revision"] + ":" + b)
            .decode()
            .strip(),
            "evidence": evidence,
            "evidence_sha256": sha(grants[evidence]),
            "notices": {p: sha(f) for p, f in grants.items()},
            "owner": row["owner"],
            "revision": row["revision"],
            "license": row["license"],
            "part": row["part"],
            "sha256": sha(fetch(key, row, b)),
        }
        for b in boards
    ]


def exclusions():
    blocked, suites = {}, {}
    for collection in ("heldout", "heldout2"):
        refs = read(REPO / "bench/corpus" / collection / "manifest.json")
        for suite in refs["reference_suites_checked"] + [
            {"suite": collection, "boards": refs["boards"]}
        ]:
            name = suite["suite"]
            suites[name] = len(suite["boards"])
            for rec in suite["boards"]:
                for field in ("sha256", "project_sha256", "geometry_hash"):
                    if rec.get(field):
                        blocked[rec[field]] = name + "/" + rec["board"]
    prior = ROOT.parent / "ub5"
    for key, r in read(prior / "v2/audit.json").items():
        blocked[r["sha256"]] = blocked[r["geometry"]] = "prior/" + key
    for key, r in read(prior / "sources/review.json").items():
        for d in r["files"].values():
            blocked[d] = "prior/" + key
    import heldout_corpus as hc

    for pcb in (prior / "sources/glasgow").rglob("*.kicad_pcb"):
        assert sha(pcb) in blocked
        blocked[hc.fingerprint_file(pcb)["geometry_hash"]] = "prior/glasgow"
    for key, r in read(OLD / "audit.json").items():
        if r["part"] == "sealed":
            assert r["owner"] in RETIRED
            blocked[r["sha256"]] = blocked[r["geometry"]] = "v3/sealed/" + key
    return blocked, suites


def board_text(key, path):
    import re

    text = path.read_text()
    if key == "i2cjak":
        # 10.99 moved the pose to a transform. Accept only the reviewed unit-scale form.
        pattern = (
            r"\(transform\s+\(translate ([-.0-9]+) ([-.0-9]+)\)"
            r"\s+\(rotate ([-.0-9]+)\)\s+\(scale 1 1\)\s*\)"
        )
        text, n = re.subn(pattern, r"(at \1 \2 \3)", text)
        assert n == 1138 and "(transform" not in text
    return text


def audit():
    import heldout_corpus as hc
    from prepare import extract, layout

    blocked, suites = exclusions()
    signatures, accepted, rejected = {}, {}, []
    with ThreadPoolExecutor(6) as pool:
        jobs = {k: pool.submit(candidates, k, v) for k, v in manifest().items()}
        for key, job in jobs.items():
            for record in job.result():
                try:
                    path = SRC / key / record["path"]
                    if record["id"] in EXTRA:
                        import re

                        assert not re.search(
                            "copyright|all rights reserved|proprietary|license",
                            path.read_text(),
                            re.IGNORECASE,
                        )
                    fp = hc.extract_board_geometry(
                        board_text(key, path), sha256=sha(path), board_name=key
                    )
                    assert fp["sha256"] == record["sha256"]
                    record["geometry"] = fp["geometry_hash"]
                    for field in ("sha256", "geometry"):
                        if record[field] in blocked:
                            raise ValueError(
                                field + " overlap " + blocked[record[field]]
                            )
                    if key in accepted:
                        raise ValueError("already selected owner")
                    for prev, other in signatures.items():
                        if hc.compare_fingerprints(fp, other)[0] != "distinct":
                            raise ValueError("geometry overlap " + prev)
                    board, _pins, groups, pads, _values = extract(key, record)
                    if len(layout(board, groups, pads)[1]) < 5:
                        raise ValueError("fewer than five inter-part nets")
                    record["interpart"] = len(layout(board, groups, pads)[1])
                    signatures[key] = fp
                    accepted[key] = record
                    print(key, "clear", flush=True)
                except (AssertionError, ValueError, KeyError, IndexError) as error:
                    reason = type(error).__name__ + " " + str(error)[:160]
                    if key == "cimos":
                        reason = (
                            "DRC fixture, two supply nets and unannotated references"
                        )
                    rejected.append(dict(key=key, reason=reason, **record))
                    print(key, reason, flush=True)
    previous = read(OLD / "audit.json")
    for old in previous.values():
        for record in accepted.values():
            if old["owner"] == record["owner"] or any(
                old[k] == record[k] for k in ("sha256", "geometry")
            ):
                assert record["part"] == old["part"] != "sealed"
    for k in ("owner", "repository", "git_blob", "sha256", "geometry"):
        assert len({v[k] for v in accepted.values()}) == len(accepted)
    save(
        HOME / "screen.json",
        {"suites": suites, "rejected": rejected, "review": inventory_rows()[1]},
    )
    save(HOME / "audit.json", accepted)


def partitions():
    if not (HOME / "audit.json").exists():
        return {}
    return {k: r["part"] for k, r in read(HOME / "audit.json").items()}


PART = partitions()
SPLITS = {p: [k for k, v in PART.items() if v == p] for p in PINS}


def authorize(enroll=False):
    import local_certification as cert

    owner = read(HOME / "authorization.json")
    assert (
        owner["owner"] == "Lee Farrand <lee@leefarrand.com>"
        and owner["date"] == "2026-12-29"
    )
    assert (
        owner["models"]
        == REVISIONS
        == {m: read(ROOT / "models" / (m + ".lock"))["revision"] for m in MODELS}
    )
    assert owner["training_approved"] is True and owner["release_approved"] is False
    assert (
        owner["audit_sha256"] == sha(HOME / "audit.json")
        and owner["partitions"] == PART
    )
    assert (
        owner["screen_sha256"] == sha(HOME / "screen.json")
        and owner["synthetic_max_percent"] == 15
    )
    rows = read(HOME / "audit.json")
    groups = [{rows[k]["owner"] for k in SPLITS[p]} for p in PINS]
    assert len(set.union(*groups)) == sum(map(len, groups))
    assert len(groups[0]) >= 15 and len(groups[1]) == 6 and len(groups[2]) == 8
    projects = {k: SRC / k for k in rows} | {n: ROOT / "models" / n for n in MODELS}
    projects["item633"] = ROOT / "circuits"
    for key, project in projects.items():
        ledger = cert.Ledger(
            cert.cm.CircuitMemory(HOME / "item625", project, allow_write=["v4-local"])
        )
        rights = json.dumps([key, sha(HOME / "authorization.json"), "no release"])
        training = key not in PART or PART[key] == "train"
        if enroll and not ledger.audit():
            ledger.grant(
                rows[key]["owner"] if key in rows else key,
                rights,
                training=training,
                capture=True,
                use=True,
                evaluation=True,
            )
        grant = ledger.audit()[-1]["grant"]
        assert cert.permits(grant, "capture", "use", "evaluation")
        assert grant["training"] == training and grant["rights"] == cert.digest(rights)
        assert (
            grant["family"]
            == cert.family_id(rows[key]["owner"] if key in rows else key)
            and not grant["recipients"]
        )
    return rows


if __name__ == "__main__" and sys.argv[1] == "audit":
    assert not (HOME / "authorization.json").exists()
    audit()
if __name__ == "__main__" and sys.argv[1] == "enroll":
    print("Checked private grants", sorted(authorize(True)))


def verify_table(row):
    """Reconstruct the gold answer directly from visible evidence, including ordered labels."""
    table = {}
    for line in row["prompt"].splitlines()[1:5]:
        label, pin, node, *value = line.split()
        table[pin] = (label.strip("[]"), node, " ".join(value))
    assert len(table) == 4 and list(table) == row["rows"]
    query = row["query"]
    if any(p not in table for p in query):
        expected = "UNKNOWN"
    elif len(query) == 1:
        label, _, value = table[query[0]]
        if not value:
            expected = "UNKNOWN"
        else:
            expected = f"{value} [{label}]"
    else:
        (l1, a, _), (l2, b, _) = (table[p] for p in query)
        expected = ("SAME" if a == b else "DIFFERENT") + f" [{l1},{l2}]"
        if row["task"] == "trace":
            expected = f"verify_claims({l1},{l2})\n" + expected
        elif row["task"] == "review":
            expected = (
                "BLOCK shared node" if a == b else "OK distinct nodes"
            ) + f" [{l1},{l2}]"
        elif row["task"] == "hop":
            start = query[1]
            hits = [
                p for p, (_, node, v) in table.items() if p != start and node == b and v
            ]
            assert hits == [query[0]]
            expected = table[hits[0]][2] + f" [{l1},{l2}]"
    assert row["chosen"] == expected and row["unknown"] == (expected == "UNKNOWN")
    assert row["rejected"] != expected


def normalize(ref, raw):
    """Only unambiguous single-token values that the strict C++ bridge can verify."""
    import re

    match = re.fullmatch(r"(\d+(?:\.\d+)?)([Rkmunp]?)(\d*)([FH]?)", raw)
    if not match:
        return None
    number, prefix, fraction, unit = match.groups()
    expected = {"R": "ohm", "L": "H", "C": "F"}[ref[0]]
    if unit and unit != expected or (prefix == "R" and expected != "ohm"):
        return None
    if fraction:
        if "." in number or not prefix:
            return None
        number += "." + fraction
    return number + " " + ("" if prefix == "R" else prefix) + expected
