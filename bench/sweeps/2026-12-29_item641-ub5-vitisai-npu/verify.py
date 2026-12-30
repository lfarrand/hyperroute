#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Verify this blocked Item 641 observation. Never starts an inference session."""

import argparse
import json
from pathlib import Path
import platform
import subprocess
import tempfile

BDF = "0000:c8:00.1"
EP = "VitisAIExecutionProvider"


def check(condition, message):
    if not condition:
        raise ValueError(message)


def xrt_report(directory, command, *options):
    path = Path(directory) / (command + ".json")
    subprocess.run(["xrt-smi", command, "--batch", *options, "-f", "JSON", "-o", path],
                   check=True, stdout=subprocess.DEVNULL, timeout=60)
    return json.loads(path.read_text())


def observe(binary):
    import onnxruntime as ort

    pci = Path("/sys/class/accel/accel0/device").resolve(strict=True)
    check(pci.name == BDF, f"unexpected accelerator at {pci}")
    with tempfile.TemporaryDirectory() as tmp:
        host = xrt_report(tmp, "examine")["system"]["host"]
        devices = xrt_report(tmp, "validate", "-d", BDF)["logical_devices"]
    device, = [d for d in host["devices"] if d["bdf"] == BDF]
    validation, = devices
    return {
        "kernel": platform.release(),
        "distribution": host["os"]["distribution"],
        "processor": host["os"]["processor"],
        "pci_id": ":".join((pci / field).read_text().strip().removeprefix("0x")
                           for field in ("vendor", "device")),
        "revision": (pci / "revision").read_text().strip(),
        "driver": (pci / "driver").resolve(strict=True).name,
        "srcversion": Path("/sys/module/amdxdna/srcversion").read_text().strip(),
        "firmware": (pci / "fw_version").read_text().strip(),
        "xrt": {"version": host["xrt"]["version"], "hash": host["xrt"]["hash"],
                "device": device, "validated_bdf": validation["device_id"],
                "tests": {t["name"]: t["status"] for t in validation["tests"]}},
        "hyperroute": json.loads(subprocess.check_output([binary, "--ai-npus"], timeout=30)),
        "python": platform.python_version(),
        "onnxruntime": ort.__version__,
        "available_providers": ort.get_available_providers(),
    }


def verify(data):
    obs = data["observation"]
    xrt = obs["xrt"]
    device = xrt["device"]
    check(device["bdf"] == xrt["validated_bdf"] == BDF and device["is_ready"] == "true",
          "XRT did not validate the expected device")
    check(xrt["tests"] == {"latency": "PASSED", "throughput": "PASSED"},
          "XRT validation incomplete")
    check(obs["pci_id"] == "1022:1502" and obs["driver"] == "amdxdna", "wrong device")
    check(device["firmware_version"] == obs["firmware"], "firmware mismatch")
    npu, = obs["hyperroute"]["npus"]
    expected = dict(hardware_id=BDF, pci_id=obs["pci_id"], architecture="xdna1",
                    accessible=True, driver=obs["driver"], driver_version=obs["srcversion"],
                    firmware_version=obs["firmware"], driver_status="ready", provider="none",
                    status="runtime_unavailable", qualified=False, fallback_reason="runtime_unavailable")
    check(all(npu[k] == v for k, v in expected.items()) and not any(npu["eligible"].values()),
          "unexpected HyperRoute discovery or qualification")
    providers = obs["available_providers"]
    check("CPUExecutionProvider" in providers and EP not in providers,
          "provider list changed, reassess support before inference")
    check(data["tier2"] == {"sessions": 0, "batches": 0, "ep_version": None,
                            "zero_cpu_fallback_proven": False, "parity": None,
                            "determinism": None}, "unexpected inference claim")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--live", metavar="HYPERROUTE", help="repeat AMD XRT and EP checks")
    args = parser.parse_args()
    data = json.loads(Path(__file__).with_name("results.json").read_text())
    verify(data)
    if args.live:
        current = observe(args.live)
        print(json.dumps(current, indent=2))
        verify({**data, "observation": current})
        check(current == data["observation"], "live observation changed")
        print(f"Blocked: {EP} absent. No inference attempted.")
        return 2
    print("Recorded evidence consistent. Tier 2 remains unqualified.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
