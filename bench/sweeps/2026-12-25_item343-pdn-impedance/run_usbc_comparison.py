#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare 1-value vs 3-value decoupling capacitors on the USB-C test board (Item 343)."""
import json
import os
import subprocess
import sys
import tempfile


def canonical_key(mpn, mfr, val, fp, pkg):
    def norm(s):
        return " ".join(s.replace("|", "/").upper().split())
    return f"mpn={norm(mpn)}|mfr={norm(mfr)}|val={norm(val)}|fp={norm(fp)}|pkg={norm(pkg)}"


def make_cap_entry(val, fp, pkg, nom_f, esr_ohm, esl_h, rated_v, ref_name, dc_pts):
    return {
        "key": {
            "mpn": "",
            "manufacturer": "",
            "value": val,
            "footprint_name": fp,
            "package_hint": pkg,
        },
        "role": "capacitor",
        "not_found": False,
        "provenance": {
            "provider": "manufacturer_reference",
            "source_url": "",
            "datasheet_ref": ref_name,
            "excerpt": "DC bias capacitance at 3.3 V",
            "fetched_utc": "2026-12-25T00:00:00Z",
            "reviewed_by_manufacturer": False,
            "typical_vs_max_warning": True,
            "user_corrected": False,
            "read_method": "structured_field",
            "schema_version": 1,
        },
        "ratings": {
            "dc_resistance_ohm": {"value": esr_ohm, "qualification": "typical_only", "conditions": "1 MHz", "unit": "ohm"},
            "esl_h": {"value": esl_h, "qualification": "typical_only", "conditions": "AVX package table", "unit": "H"},
            "nominal_capacitance_f": {"value": nom_f, "qualification": "nominal", "conditions": "1 kHz", "unit": "F"},
            "rated_voltage_v": {"value": rated_v, "qualification": "exact_max", "conditions": "DC", "unit": "V"},
        },
        "dc_bias_capacitance": {
            "qualification": "typical_only",
            "source": ref_name + " DC bias curve",
            "conditions": "25 C, 1 kHz, 0.5 Vrms",
            "unit": "F",
            "points": [{"dc_voltage_v": v, "capacitance_f": c} for v, c in dc_pts],
        },
    }


def run_comparison(router_bin, usbc_path, out_json_path):
    with open(usbc_path, encoding="utf-8") as f:
        txt_three = f.read()
    # Original usb_c.kicad_pcb has 3 values on +3V3: C8 (10u 10V 0603), C2 & C4 (1u 10V 0402), C3 (100n 10V 0402).
    # One-value 1u variant: all four +3V3 capacitors set to 1u 10V.
    txt_one_1u = txt_three.replace('"10u 10V"', '"1u 10V"').replace('"100n 10V"', '"1u 10V"')
    # One-value 10u variant: all four +3V3 capacitors set to 10u 10V.
    txt_one_10u = txt_three.replace('"1u 10V"', '"10u 10V"').replace('"100n 10V"', '"10u 10V"')

    entries = {}
    for args in [
        ("10u 10V", "Capacitor_SMD:C_0603_1608Metric", "0603", 10e-6, 0.008, 0.87e-9, 10.0,
         "Murata GRM188R61A106ME69D (0603 10uF 10V X5R)", [(0.0, 10e-6), (3.3, 6.8e-6), (6.3, 3.5e-6)]),
        ("10u 10V", "Capacitor_SMD:C_0402_1005Metric", "0402", 10e-6, 0.012, 0.55e-9, 10.0,
         "Murata GRM155R61A106ME44D (0402 10uF 10V X5R)", [(0.0, 10e-6), (3.3, 3.6e-6), (6.3, 1.8e-6)]),
        ("1u 10V", "Capacitor_SMD:C_0402_1005Metric", "0402", 1e-6, 0.015, 0.55e-9, 10.0,
         "Murata GRM155R61A105KE15D (0402 1uF 10V X5R)", [(0.0, 1e-6), (3.3, 0.72e-6), (6.3, 0.42e-6)]),
        ("1u 10V", "Capacitor_SMD:C_0603_1608Metric", "0603", 1e-6, 0.014, 0.87e-9, 10.0,
         "Murata GRM188R61A105KA61D (0603 1uF 10V X5R)", [(0.0, 1e-6), (3.3, 0.85e-6), (6.3, 0.60e-6)]),
        ("100n 10V", "Capacitor_SMD:C_0402_1005Metric", "0402", 100e-9, 0.030, 0.55e-9, 10.0,
         "Murata GRM155R71A104KA01D (0402 100nF 10V X7R)", [(0.0, 100e-9), (3.3, 92e-9), (6.3, 80e-9)]),
    ]:
        e = make_cap_entry(*args)
        ck = canonical_key("", "", args[0], args[1], args[2])
        entries[ck] = e

    part_cache = {"schema_version": 1, "entries": entries}

    results = {}
    with tempfile.TemporaryDirectory(prefix="hr_usbc_pdn_") as td:
        cache_path = os.path.join(td, "parts.json")
        with open(cache_path, "w", encoding="utf-8") as f:
            json.dump(part_cache, f, indent=2)
        for label, pcb_txt, use_cache in [
            ("three_value_nominal", txt_three, False),
            ("one_value_1u_nominal", txt_one_1u, False),
            ("one_value_10u_nominal", txt_one_10u, False),
            ("three_value_dc_bias", txt_three, True),
            ("one_value_1u_dc_bias", txt_one_1u, True),
            ("one_value_10u_dc_bias", txt_one_10u, True),
        ]:
            pcb_path = os.path.join(td, f"{label}.kicad_pcb")
            audit_json = os.path.join(td, f"{label}.audit.json")
            with open(pcb_path, "w", encoding="utf-8") as f:
                f.write(pcb_txt)
            cmd = [
                router_bin,
                "--pcb-in", pcb_path,
                "--pdn-impedance",
                "--pdn-target", "+3V3=3.3:0.05:0.25",
                "--audit-json", audit_json,
            ]
            if use_cache:
                cmd.extend(["--part-data", cache_path])
            proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
            if proc.returncode not in (0, 2, 3) or not os.path.isfile(audit_json):
                raise RuntimeError(f"{label} failed (rc={proc.returncode}): {proc.stderr}\n{proc.stdout}")
            with open(audit_json, encoding="utf-8") as f:
                pdn = json.load(f)["pdn_impedance"]
            rail_3v3 = next(r for r in pdn["rails"] if r["rail_net"] == "+3V3")
            results[label] = rail_3v3
            print(f"=== {label} (caps={rail_3v3['fitted_capacitor_count']}, dc_bias={rail_3v3['dc_bias_capacitor_count']}, fmax={rail_3v3['max_freq_hz']/1e6:.1f} MHz, Z_target={rail_3v3['target_impedance_ohm']} ohm) ===")
            for c in rail_3v3["capacitors"]:
                print(f"  cap {c['reference']:3s}: nom={c['nominal_capacitance_f']*1e6:.3f}uF eff={c['effective_capacitance_f']*1e6:.3f}uF ({c['capacitance_source']}) esl={c['esl_nh']:.2f}nH mount={c['mount_l_nh']:.2f}nH")
            for p in rail_3v3["pins"]:
                anti = [pk for pk in p["peaks"] if pk["type"] == "parallel_antiresonance"]
                anti_str = ", ".join(f"{pk['freq_hz']/1e6:.2f}MHz:{pk['impedance_ohm']:.4f}ohm({pk['cause']})" for pk in anti)
                print(f"  pin {p['component_ref']}.{p['pad_number']:2s}: min={p['min_impedance_ohm']:.4f} max={p['max_impedance_ohm']:.4f}@{p['max_impedance_hz']/1e6:.2f}MHz |Z|@1M={p['impedance_at_1mhz_ohm']:.4f} @10M={p['impedance_at_10mhz_ohm']:.4f} @100M={p['impedance_at_100mhz_ohm']:.4f} anti=[{anti_str}]")

    if out_json_path:
        with open(out_json_path, "w", encoding="utf-8", newline="\n") as f:
            json.dump(results, f, indent=2)
            f.write("\n")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit("usage: run_usbc_comparison.py ROUTER_BIN USBC_PCB [OUT_JSON]")
    run_comparison(sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "")
