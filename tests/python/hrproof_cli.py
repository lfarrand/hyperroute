# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Check the standalone kernel with real compiler output and damaged certificates."""

import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def encode(value):
    return json.dumps(value, separators=(",", ":"), sort_keys=True).encode("ascii")


def seal(proof):
    return encode({"proof": proof, "sha256": hashlib.sha256(encode(proof)).hexdigest()})


def main():
    tests, verify = sys.argv[1:]
    src = Path(__file__).resolve().parents[2] / "src"
    lines = sum(len((src / f).read_bytes().splitlines())
                for f in ("hrproof_verify_main.cpp", "hrproof_wide.hpp"))
    if lines >= 2000:
        raise AssertionError(f"Kernel size is {lines} lines")
    output = subprocess.check_output([tests, "[hrproof-files]"])
    files = [line for line in output.splitlines() if line.startswith(b'{"proof":')]
    if len(files) != 6:
        raise AssertionError(output)
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "trial.hrproof"

        def run(data, reason="", version=1):
            path.write_bytes(data)
            start = time.perf_counter()
            p = subprocess.run([verify, path], capture_output=True, timeout=5)
            elapsed = time.perf_counter() - start
            if reason:
                if p.returncode != 1 or reason.encode() not in p.stderr:
                    raise AssertionError((reason, p.returncode, p.stdout, p.stderr))
            elif p.returncode or elapsed >= 1 or f"Valid hrproof {version}".encode() not in p.stdout:
                raise AssertionError((elapsed, p.returncode, p.stdout, p.stderr))
            return elapsed

        for data in files:
            obj = json.loads(data)
            if seal(obj["proof"]) != data:
                raise AssertionError("Noncanonical JSON or incorrect SHA-256")
            print(obj["sha256"], f"{run(data):.6f} s")

        # The spatial kernel checks the geometry even after a new digest.
        output = subprocess.check_output([tests, "[spatial-files]"])
        spatial = [line for line in output.splitlines() if line.startswith(b'{"proof":')]
        boards = [line[4:] for line in output.splitlines() if line.startswith(b"PCB ")]
        if len(spatial) != 13 or len(boards) != 6:
            raise AssertionError(output)
        for data in spatial:
            value = json.loads(data)
            if seal(value["proof"]) != data:
                raise AssertionError("Noncanonical spatial file")
            print(value["sha256"], f"{run(data, version=2):.6f} s")
        run(spatial[0][:-66] + b"0" * 64 + b'"}', "SHA-256 mismatch")
        model = json.loads(spatial[0])["proof"]

        def corrupt(field, change, reason, original=model):
            altered = copy.deepcopy(original)
            change(altered[field])
            run(seal(altered), reason)

        def edit(column, amount):
            def change(rows):
                rows[0][0][column] += amount
            return change

        corrupt("witnesses", edit(0, 1), "witness index")
        corrupt("witnesses", edit(1, 10000000), "normal")
        corrupt("witnesses", edit(4, 1), "copper projection")
        corrupt("witnesses", edit(5, 1), "event projection")
        corrupt("witnesses", lambda ws: ws.pop(), "Expected")
        corrupt("witnesses", lambda ws: ws.append(ws[0]), "Expected")
        corrupt("event", lambda e: e.__setitem__(1, 0), "Invalid volume")
        corrupt("channels", lambda c: c.append(c[0]), "channel net")
        corrupt("copper", lambda c: c[0].__setitem__(9, -1), "Invalid solid")
        corrupt("copper", lambda c: c[0].__setitem__(3, -(2**63)), "coordinate")
        # A barrel is one nanometer outside the limit. Move it to contact.
        via = next(json.loads(data)["proof"] for data in spatial if b"4099999" in data)

        def move(copper):
            barrel = next(c for c in copper if c[7] == 300000 and c[9] == 1600000)
            barrel[3] += 1
            barrel[5] += 1

        corrupt("copper", move, "copper projection", via)
        # Update the witness and the digest too. Contact still fails.
        move(via["copper"])
        via["witnesses"][-1][0][4] += 1
        run(seal(via), "No strict")
        move(via["copper"])
        via["witnesses"][-1][0][4] += 1
        run(seal(via), "No strict")
        # A zero normal has valid projections but gives no strict inequality.
        corrupt("witnesses", lambda ws: ws.__setitem__(0, [[w[0], 0, 0, 0, 0, 0] for w in ws[0]]),
                "No strict")
        if os.environ.get("KR_REQUIRE_LIVE") == "1":
            for i, board in enumerate(boards):
                pcb = Path(tmp) / f"channels{i}.kicad_pcb"
                pcb.write_bytes(board)
                report = pcb.with_suffix(".json")
                subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json",
                                "--output", report, pcb], check=True)
                results = json.loads(report.read_bytes())
                if results["violations"] or results["unconnected_items"]:
                    raise AssertionError(results)

        golden = "ca6568f98059b7af00dc2c105a7bbc01b81d5957d47f8788bf20589cc8aee6e4"
        if json.loads(files[0])["sha256"] != golden:
            raise AssertionError("The slotted board digest changed")
        proof = json.loads(files[0])["proof"]
        run(files[0] + b"\n", "envelope")
        run(b"X" * (1024 * 1024 + 1), "exceeds")
        run(files[0][:-66] + b"0" * 64 + b'"}', "SHA-256 mismatch")
        run(files[0].replace(b"4030000", b"4030001", 1), "SHA-256 mismatch")

        def damage(key, row, column, value, reason, source=proof):
            modified = copy.deepcopy(source)
            modified[key][row][column] = value
            run(seal(modified), reason)

        pair = proof["pairs"][0]
        damage("pairs", 0, 2, pair[2] + 1, "coordinate outside")
        damage("pairs", 0, 3, pair[3] + 1, "plane normal")
        damage("pairs", 0, 11, pair[11] + 1, "separation plane")
        damage("pairs", 0, 12, pair[12] + 1, "incorrect clearance")
        damage("pairs", 0, 15, pair[15] + 1, "gradient exceeds")
        damage("pairs", 0, 17, pair[17] + 1, "terminal potential")
        damage("pairs", 0, 18, pair[18] - 1, "terminal potential")
        damage("pairs", 0, 19, pair[19] + 1, "margin mismatch")
        damage("pairs", 0, 2, -(2**63), "coordinate outside")
        damage("pairs", 0, 14, 2**63, "canonical integer")
        damage("copper", 0, 3, 4_000_001, "separation plane")
        damage("components", 0, 2, 1, "Csnub short HV/LV domains merge")
        damage("components", 0, 3, 2, "Invalid component")
        damage("barriers", 0, 2, 7_940_001, "clearance below limit")
        damage("barriers", 0, 3, pair[19] + 1, "creepage below limit")
        damage("slots", 0, 2, 8_000_000, "slot width")
        damage("cases", 1, 0, [0, 0], "Csnub open HV/LV incorrect barrier")
        near = json.loads(files[-1])["proof"]
        damage("barriers", 0, 2, 940_001, "Csnub short HV/LV clearance", near)
        damage("barriers", 0, 3, 940_001, "Csnub short HV/LV creepage", near)
        run(seal(dict(proof, pairs=proof["pairs"][:-1])), "missing witness")
        run(seal(dict(proof, cases=proof["cases"][:-1])), "fault case")
        run(seal(dict(proof, tolerance=[-1, 0, 0, 0])), "Tolerance out of range")
        run(seal(dict(proof, version=2)), "Expected")
        run(seal(dict(proof, nets=["HV", "HV"])), "duplicate name")
        run(seal(dict(proof, barriers=[])), "Missing nets")
        run(seal(dict(proof, slots=proof["slots"] * 2)), "Slot envelopes")
        run(seal(dict(proof, copper=proof["copper"][:-1])), "Domain without copper")
        run(seal(dict(proof, slots=proof["slots"] * 17)), "Too many entries")
        run(seal(dict(proof, board=[0, 0, 0, 0])), "Board dimension")


if __name__ == "__main__":
    main()
