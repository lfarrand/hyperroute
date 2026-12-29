#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Read only the pinned hardware and grant evidence for the v4 local study."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import subprocess

R = Path.home() / "hr-ai-training/m5max"
M = R.parent / "m5max-v4"
S = M / "sources"
ROOT = Path(__file__).resolve().parents[3]
VERIFIER = "035be480f85707aac9e57741910a5406f0a83a66"
AUDITS = {"codex": "bba622607c975fdfc9d43417aeee773b005a2f0a",
          "neon": "32d9be5a5bd5311b76ee71b4ee26a79076cd3fb4"}
PRIOR = R.parent / "m5max-v3"
CANDIDATES = """cell-monitor benchrf motorboard twin-buck geomcu can485 chargebridge ov9281
pedalboard pan-tilt canbob sigmadsp g2 gnss bipolar pd-path umyo tinyhub
r2-dual-sync-buck r2-power-elec-lib r2-thunderscope r2-vmum-v6x r2-pollen-poulpe r2-pslab-v6
r2-open-lcc r2-owl-hardware r2-seven-hardware r2-quad-power-profiler r2-hestia-cubesat
r2-birds-x-cubesat r2-sts1-cobc r2-sirboard r2-openfasoc-tapeouts r2-atopile-compiler
r2-polymorphic-blocks r2-kicad-druid r2-skidl r2-codeyourpcb r2-kicad-evaltor
r2-pcb-inspector r2-circuit-synth""".split()


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def read(p):
    return json.loads(p.read_bytes())


def save(p, d):
    p.write_bytes(json.dumps(d, sort_keys=True, indent=2, allow_nan=False).encode()+b"\n")


def sha(b):
    return hashlib.sha256(b).hexdigest()


def pin(path, revision):
    return subprocess.check_output(["git", "show", revision+":"+path], cwd=ROOT)


def install(path, b):
    path.parent.mkdir(exist_ok=True, parents=True)
    if not path.exists():
        path.write_bytes(b)
        path.chmod(0o444)
    check(not path.is_symlink() and path.read_bytes() == b, "Changed file "+path.name)


def manifest():
    rows = {}
    for audit, rev in AUDITS.items():
        folder = "docs/research/ai-training-sources-round2-"+audit+"-2026-12-29"
        for row in json.loads(pin(folder+"/new_sources_manifest.json", rev)):
            if row["id"] in CANDIDATES:
                check(row["tier"] == "A" and row["redistributable_weights"] is True
                      and row["training_approved"] is False, "Audit")
                rows[row["id"]] = row
    check(set(rows) == set(CANDIDATES), "Incomplete manifest")
    return rows


EXTRA = {
    "r2-sirboard": ["Boards/Sensors/SirBlue/"+s+"/"+s+".kicad_pcb"
                    for s in ("BNO055", "DS3231M", "VL53L1X")],
    "r2-polymorphic-blocks": ["examples/"+s+"/"+s+".kicad_pcb"
                              for s in ("Datalogger", "CanAdapter", "EspProgrammer")],
    "r2-atopile-compiler": ["examples/esp32_minimal/layouts/esp32_minimal/esp32_minimal.kicad_pcb",
                            "examples/led_badge/layouts/badge/badge.kicad_pcb"],
    "r2-circuit-synth": ["tests/test_data/kicad9/resistor_divider/resistor_divider.kicad_pcb",
                         "tests/test_data/atomic_references/two_resistors/two_resistors.kicad_pcb",
                         "tests/kicad/simple_resistor/simple_resistor.kicad_pcb",
                         "tests/kicad_to_python/04_esp32_c6_hierarchical/"
                         "ESP32_C6_Dev_Board_generated_reference/ESP32_C6_Dev_Board_generated.kicad_pcb"],
    "r2-codeyourpcb": ["tests/fixtures/benchmark/"+s+".kicad_pcb"
                       for s in ("led_blink", "shift_driver", "stm32_breakout")],
    "r2-pcb-inspector": ["tests/golden_samples/"+s+"/"+s+".kicad_pcb"
                         for s in ("mixed_signal_board", "clean_board")],
}


def stage(row):
    key, rev = row["id"], row["revision"]
    url = row["url"].split("/tree/"+rev)[0]
    db = M/"trees"/key
    db.mkdir(parents=True, exist_ok=True)

    def git(*args, **kw):
        return subprocess.check_output(["git", "-C", db, *args], **kw)

    if not (db/"HEAD").exists():
        git("init", "--bare", "-q")
        git("remote", "add", "origin", url+".git")
        git("config", "remote.origin.promisor", "true")
        git("config", "remote.origin.partialclonefilter", "blob:none")
    check(git("remote", "get-url", "origin").decode().strip() == url+".git", "Wrong origin")
    if not (db/"FETCH_HEAD").exists() or not (db/"FETCH_HEAD").stat().st_size:
        git("fetch", "--depth=1", "--filter=blob:none", "-q", "origin", rev)
    check(git("rev-parse", rev+"^{commit}").decode().strip() == rev, "Wrong revision")
    paths = git("-c", "core.quotePath=false", "ls-tree", "-r", "--name-only", rev).decode().splitlines()
    notice = row["evidence_url"].split(rev+"/")[1]
    scope = row["scope"] or ""
    pcbs = [p for p in paths if p.endswith(".kicad_pcb")]
    save(db/"paths.json", paths)
    if "only. " in scope:
        boards = [scope.split("only. ")[1].split(" | ")[0]]
    elif key in ("r2-open-lcc", "r2-sts1-cobc"):
        boards = [p for p in pcbs if "/" not in p]
    elif key in EXTRA:
        boards = EXTRA[key]
    else:
        prefixes = scope.split(" (excluding")[0].replace(" and ", ", ").split(", ")
        boards = [p for p in pcbs if any(not d or p.startswith(d+"/") for d in prefixes)]
    check(0 < len(boards) <= 10, "Unexpected scope")
    print(key, notice, boards, flush=True)
    hashes = {}
    extra = ["gen/rpi_minimal/LICENSE.txt"] if key == "benchrf" else []
    if key == "r2-openfasoc-tapeouts":
        extra.append("intel16/testsetup/LICENSE")
    for p in [notice, *boards, *extra]:
        check(p in paths and ".." not in Path(p).parts and not p.startswith("/"), "Invalid "+p)
        obj = git("rev-parse", rev+":"+p).strip()
        raw = git("cat-file", "blob", obj)
        check(git("hash-object", "--stdin", input=raw).strip() == obj, "Blob mismatch")
        install(S/key/p, raw)
        hashes[p] = sha(raw)
    save(db/"meta.json", dict(url=url, revision=rev, files=hashes, boards=boards,
                              license=row["license"], notice=notice))


if __name__ == "__main__":
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(stage, manifest().values()))
