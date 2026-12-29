#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline sparse MoE and KV cache comparison (item 770).

Run ai_moe_kv_bench.py matrix.json --fixture observations.json --markdown table.md
or supply --driver PATH --model FILE [--llama-cli PATH] instead of --fixture.
JSON goes to stdout. Example matrix (rounds defaults to 3, slot to in_use):

  {"device":"StudyPC", "context":8192, "vram_budget_mb":12000,
   "arms":[{"name":"base","kv_type":"fp16"},
           {"name":"q8","kv_type":"q8_0","flash_attn":true,"n_cpu_moe":8,
            "idle_offload":true}]}

The first arm is the FP16 control. Use slot "exclusive" only after checking
the host timing protocol. A fixture maps each name to a list of observations,
warm-up first. Live mode invokes a trusted local telemetry driver once per
observation. It receives [llama-cli] followed by the llama.cpp flags as argv,
and {"arm":<arm>, "round":0, "schema_version":1} on stdin (0 is warm-up).
With no CLI path, the driver is itself an instrumented worker. It must use the
same private cases throughout, run cold and cached requests, perform requested
idle offload before sampling idle memory, and write one JSON object on stdout.

Return peak_gpu_vram_mb, kv_gpu_vram_mb, idle_gpu_vram_mb, peak_ram_mb,
cold_ttft_ms, cached_ttft_ms, decode_tok_per_sec, kv_cache_hit_rate in
[0,1], known_facts and refusals as nonempty maps of case ID to success boolean,
and unsupported_displayed as a count. A worker can wrap these in "telemetry".
Report slot "in_use" if the host became busy, even during warm-up.
llama.cpp timings.predicted_per_second can supply decode_tok_per_sec. Stock
CLI output alone lacks memory and holdout evidence. Never infer missing data.
This screen does not promote models or replace item 634 sealed qualification.
"""
from __future__ import annotations

import argparse
from dataclasses import asdict, dataclass
from itertools import combinations
import json
import math
from pathlib import Path
import re
from statistics import median
import subprocess
import sys


SCHEMA_VERSION = 1
MEMORY = ("peak_gpu_vram_mb", "kv_gpu_vram_mb", "idle_gpu_vram_mb", "peak_ram_mb")
TIMING = ("cold_ttft_ms", "cached_ttft_ms", "decode_tok_per_sec")
CASES = ("known_facts", "refusals")


@dataclass(frozen=True)
class Arm:
    name: str
    kv_type: str
    flash_attn: bool = False
    n_cpu_moe: int | str = 0
    idle_offload: bool = False

    def __post_init__(self):
        if not isinstance(self.name, str) or not re.fullmatch(r"[\w.+-]+", self.name):
            raise ValueError("invalid arm name")
        if self.kv_type not in ("fp16", "q8_0", "q4_0"):
            raise ValueError(f"{self.name}: unknown KV type")
        if type(self.flash_attn) is not bool or type(self.idle_offload) is not bool:
            raise ValueError("flash_attn and idle_offload must be booleans")
        if self.kv_type != "fp16" and not self.flash_attn:
            raise ValueError(f"{self.name}: {self.kv_type} V-cache requires FlashAttention")
        if self.n_cpu_moe != "all" and (type(self.n_cpu_moe) is not int or self.n_cpu_moe < 0):
            raise ValueError("n_cpu_moe must be a nonnegative layer count or 'all'")


def llama_args(arm, model, context):
    """Idle unloading is a driver action. Disabling KV offload changes active inference."""
    kv = "f16" if arm.kv_type == "fp16" else arm.kv_type
    args = ["--offline", "--model", str(model), "--gpu-layers", "all",
            "--seed", "0", "--temp", "0", "-c", str(context),
            "--cache-type-k", kv, "--cache-type-v", kv, "-fa", "on" if arm.flash_attn else "off"]
    if arm.n_cpu_moe == "all":
        args += ["-ot", r"blk\.[0-9]+\.ffn_.*_exps.*=CPU"]
    elif arm.n_cpu_moe:
        args += ["--n-cpu-moe", str(arm.n_cpu_moe)]
    return args


def live_runner(driver, model, llama_cli=None):
    """Return a subprocess runner for a local worker or CLI telemetry adapter."""
    for path in (driver, model, llama_cli):
        if path is not None and not path.is_file():
            raise ValueError(f"expected a local file: {path}")
    command = [str(driver.resolve())]
    if driver.suffix == ".py":
        command.insert(0, sys.executable)
    if llama_cli:
        command.append(str(llama_cli.resolve()))

    def run(arm, index, context):
        request = {"schema_version": SCHEMA_VERSION, "arm": asdict(arm), "round": index}
        child = subprocess.run(command + llama_args(arm, model.resolve(), context),
                               input=json.dumps(request), encoding="utf-8",
                               capture_output=True, timeout=600)
        if child.returncode:
            raise ValueError(f"{arm.name} driver exit {child.returncode}: {child.stderr.strip()}")
        return json.loads(child.stdout)
    return run


def parse_telemetry(packet):
    if not isinstance(packet, dict) or not isinstance(packet.get("telemetry", packet), dict):
        raise ValueError("expected a telemetry object")
    row = dict(packet.get("telemetry", packet))
    for obj in (packet, row):
        if obj.get("slot", "exclusive") not in ("exclusive", "in_use"):
            raise ValueError("invalid telemetry slot")
        if obj.get("slot") == "in_use":
            row["slot"] = "in_use"
    timings = row.get("timings", packet.get("timings"))
    if isinstance(timings, dict):
        row.setdefault("decode_tok_per_sec", timings.get("predicted_per_second"))
    for field in MEMORY + TIMING + ("kv_cache_hit_rate",):
        value = row.get(field)
        if type(value) not in (int, float) or not math.isfinite(value) or value < 0:
            raise ValueError(f"missing or invalid {field}")
        if value == 0 and field in TIMING + ("peak_gpu_vram_mb", "peak_ram_mb"):
            raise ValueError(f"{field} must be positive")
    if row["kv_cache_hit_rate"] > 1:
        raise ValueError("kv_cache_hit_rate exceeds 1")
    if max(row["kv_gpu_vram_mb"], row["idle_gpu_vram_mb"]) > row["peak_gpu_vram_mb"]:
        raise ValueError("KV or idle GPU memory exceeds peak")
    count = row.get("unsupported_displayed")
    if type(count) is not int or count < 0:
        raise ValueError("missing or invalid unsupported_displayed")
    for key in CASES:
        cases = row.get(key)
        if not isinstance(cases, dict) or not cases or not all(
                case and type(ok) is bool for case, ok in cases.items()):
            raise ValueError(f"missing or invalid {key}")
    return row


def _stats(values):
    lo, mid, hi = min(values), median(values), max(values)
    return {"min": lo, "median": mid, "max": hi, "range": [lo, hi], "spread": (hi - lo) / mid}


def _winner(left, right, field):
    a, b = left["timing"][field], right["timing"][field]
    if a["min"] <= b["max"] and b["min"] <= a["max"]:
        return "not resolved"
    higher = field == "decode_tok_per_sec"
    return left["name"] if (a["median"] > b["median"]) == higher else right["name"]


def _summarize(arm, samples, controls, budget, exclusive):
    # Count distinct failed cases, even when the same regression repeats.
    def losses(key):
        return len({case for sample, control in zip(samples, controls)
                    for case, ok in control[key].items() if ok and not sample[key][case]})

    row = asdict(arm)
    row.update({key: max(s[key] for s in samples) for key in MEMORY})
    row["kv_cache_hit_rate"] = median(s["kv_cache_hit_rate"] for s in samples)
    row["known_fact_regressions"] = losses("known_facts")
    row["refusal_regressions"] = losses("refusals")
    row["unsupported_displayed"] = sum(s["unsupported_displayed"] for s in samples)
    row["parity_passed"] = not (row["known_fact_regressions"] or row["refusal_regressions"]
                                or row["unsupported_displayed"])
    row["budget_passed"] = row["peak_gpu_vram_mb"] <= budget
    row["idle_passed"] = not arm.idle_offload or row["idle_gpu_vram_mb"] == 0
    row["status"] = ("PARITY_FAIL" if not row["parity_passed"] else
                     "IDLE_FAIL" if not row["idle_passed"] else
                     "OVER_BUDGET" if not row["budget_passed"] else "PASS")
    if exclusive:
        row["timing"] = {key: _stats([s[key] for s in samples]) for key in TIMING}
        row["tok_per_sec_per_gpu_mb"] = (
            row["timing"]["decode_tok_per_sec"]["median"] / row["peak_gpu_vram_mb"])
    return row


def run_matrix(matrix, runner, *, source="live"):
    """runner(arm, round_index, context) returns one complete observation."""
    arms = [Arm(**spec) for spec in matrix["arms"]]
    if len(arms) < 2 or len({a.name for a in arms}) != len(arms) or arms[0].kv_type != "fp16":
        raise ValueError("need distinct arms starting with an fp16 reference")
    rounds, slot = matrix.get("rounds", 3), matrix.get("slot", "in_use")
    if type(rounds) is not int or rounds < 3 or slot not in ("exclusive", "in_use"):
        raise ValueError("need at least 3 rounds and an exclusive or in_use slot")
    for key in ("context", "vram_budget_mb"):
        if type(matrix[key]) is not int or matrix[key] <= 0:
            raise ValueError(f"{key} must be a positive integer")
    device = matrix["device"]
    if not isinstance(device, str) or not re.fullmatch(r"[\w .()+/-]+", device):
        raise ValueError("invalid device label")

    samples = {arm.name: [] for arm in arms}
    order = []
    for index in range(rounds + 1):
        sequence = arms if index == 0 or index % 2 else arms[::-1]
        if index:
            order.append([arm.name for arm in sequence])
        for arm in sequence:
            sample = parse_telemetry(runner(arm, index, matrix["context"]))
            if sample.get("slot") == "in_use":
                slot = "in_use"
            if index:
                samples[arm.name].append(sample)

    controls = samples[arms[0].name]
    for name, rows in samples.items():
        for sample in rows:
            for key in CASES:
                if sample[key].keys() != controls[0][key].keys():
                    raise ValueError(f"{name}: mismatched {key} case IDs")
    exclusive = slot == "exclusive"
    budget = matrix["vram_budget_mb"]
    results = [_summarize(a, samples[a.name], controls, budget, exclusive) for a in arms]
    comparisons = []
    recommended = None
    if exclusive:
        for left, right in combinations(results, 2):
            comparisons.append({"arms": [left["name"], right["name"]],
                                **{key: _winner(left, right, key) for key in TIMING}})
        eligible = [r for r in results if r["status"] == "PASS"]
        if eligible:
            best = max(eligible, key=lambda r: r["tok_per_sec_per_gpu_mb"])
            recommended = best["name"]
            best["status"] = "RECOMMENDED"
    return {"schema_version": SCHEMA_VERSION, "source": source, "device": device,
            "reference": arms[0].name, "context": matrix["context"], "vram_budget_mb": budget,
            "slot": slot, "speed_claims": exclusive, "rounds": rounds, "order": order,
            "arms": results, "comparisons": comparisons, "recommended": recommended}


def render_markdown_table(report):
    lines = [f"## {report['device']} ({report['source']}, {report['slot']})", "",
             f"{report['rounds']} rounds after warm-up, {report['context']} tokens, "
             f"{report['vram_budget_mb']} MB budget. Item 634 vs {report['reference']}.", "",
             "| Arm | KV / FA | CPU MoE | GPU peak / KV / idle MB | RAM MB | Hit | "
             "Fact / refusal / unsupported | Status |",
             "|---|---|---:|---:|---:|---:|---:|---|"]
    for r in report["arms"]:
        idle = " (offload)" if r["idle_offload"] else ""
        lines.append(f"| {r['name']} | {r['kv_type']} / {'on' if r['flash_attn'] else 'off'} "
                     f"| {r['n_cpu_moe']} | {r['peak_gpu_vram_mb']} / {r['kv_gpu_vram_mb']} / "
                     f"{r['idle_gpu_vram_mb']}{idle} | {r['peak_ram_mb']} | {r['kv_cache_hit_rate']:.1%} "
                     f"| {r['known_fact_regressions']} / {r['refusal_regressions']} / "
                     f"{r['unsupported_displayed']} | **{r['status']}** |")
    if not report["speed_claims"]:
        return "\n".join(lines) + "\n\nSpeed claims withheld for in_use slot.\n"

    lines.extend(["", "Median [min..max] and spread. Efficiency is median tok/s per peak GPU MB.", "",
                  "| Arm | Cold TTFT ms | Cached TTFT ms | Decode tok/s | Efficiency |",
                  "|---|---:|---:|---:|---:|"])

    def cell(s):
        return f"{s['median']:.6g} [{s['min']:.6g}..{s['max']:.6g}] {s['spread']:.2%}"

    for r in report["arms"]:
        values = " | ".join(cell(r["timing"][key]) for key in TIMING)
        lines.append(f"| {r['name']} | {values} | {r['tok_per_sec_per_gpu_mb']:.6g} |")
    lines.extend(["", "| Faster arm | Cold TTFT | Cached TTFT | Decode |", "|---|---|---|---|"])
    for pair in report["comparisons"]:
        values = " | ".join(pair[key] for key in TIMING)
        lines.append(f"| {' vs '.join(pair['arms'])} | {values} |")
    return "\n".join(lines) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("matrix", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--fixture", type=Path)
    mode.add_argument("--driver", type=Path, help="instrumented worker or local CLI adapter")
    parser.add_argument("--model", type=Path)
    parser.add_argument("--llama-cli", type=Path)
    parser.add_argument("--markdown", type=Path)
    args = parser.parse_args(argv)
    try:
        matrix = json.loads(args.matrix.read_text(encoding="utf-8"))
        if args.fixture:
            if args.model or args.llama_cli:
                raise ValueError("fixture mode takes no model or CLI")
            observations = json.loads(args.fixture.read_text(encoding="utf-8"))

            def runner(arm, index, context):
                return observations[arm.name][index]
        else:
            if not args.model:
                raise ValueError("--driver requires --model")
            runner = live_runner(args.driver, args.model, args.llama_cli)
        report = run_matrix(matrix, runner, source="fixture" if args.fixture else "live")
        if args.markdown:
            args.markdown.write_bytes(render_markdown_table(report).encode("utf-8"))
        print(json.dumps(report, indent=2, sort_keys=True, allow_nan=False))
    except (LookupError, TypeError, ValueError, OverflowError, OSError, subprocess.TimeoutExpired) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
