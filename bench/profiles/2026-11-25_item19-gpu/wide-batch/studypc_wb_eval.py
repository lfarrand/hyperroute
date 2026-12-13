# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run guarded StudyPC CPU-wide-batch vs RX 9070 XT GPU-wide-batch evaluation + KiCad 10.0.8 DRC."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

STAGE = Path(r"D:\hr-gpu-item19-a6b3dc2\wb-gpu-stage")
EXE = STAGE / "build" / "hyperroute.exe"
DLL = STAGE / "build" / "hr_gpu_wb.dll"
MANIFEST = json.loads((STAGE / "inputs" / "input-manifest.json").read_bytes())["boards"]


def run_route(board, tag, threads, extra_env, large_pages=True, extra_args=()):
    out = STAGE / "runs" / board / tag
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    dsn = STAGE / "inputs" / board / f"{board}.dsn"
    stats_path = out / "gpu_stats.json"
    cmd = [
        str(EXE), "--input", str(dsn), "--output", str(out / f"{board}.ses"),
        "--report", str(out / f"{board}.json"), "--threads", str(threads),
        "--max-scratch-mb", "16384",
        *(["--large-pages"] if large_pages else []),
        *MANIFEST[board]["project_rules"],
        *extra_args,
    ]
    env = {k: v for k, v in os.environ.items() if not k.startswith("HR_")}
    env["PATH"] = r"C:\TheRock\10.3.0a20261126\windows-gfx120X\bin;" + env.get("PATH", "")
    env.update({k: str(v) for k, v in extra_env.items()})
    if "HR_GPU_WB_DLL" in env:
        env["HR_GPU_STATS_JSON"] = str(stats_path)
    p = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    (out / "run.log").write_text(p.stdout, encoding="utf-8")
    if p.returncode not in (0, 2):
        raise RuntimeError(f"{board}/{tag} failed rc={p.returncode}:\n{p.stdout[-1500:]}")
    rep = json.loads((out / f"{board}.json").read_bytes())
    sh = hashlib.sha256((out / f"{board}.ses").read_bytes().replace(b"\r\n", b"\n")).hexdigest()
    groups = {}
    for ph in rep["phases"]:
        k = "neg" if ph["phase"].startswith("negotiate ") else ph["phase"]
        groups[k] = groups.get(k, 0.0) + ph["seconds"]
    gpu = json.loads(stats_path.read_bytes()) if stats_path.exists() else None
    row = dict(
        board=board, tag=tag, threads=threads, large_pages=rep.get("large_pages"),
        routed=rep["connections_routed"], total=rep["connections"],
        exp=rep["expansions"], seconds=rep["seconds"],
        neg_s=groups.get("neg", 0.0), end_s=groups.get("endgame", 0.0),
        sc_s=groups.get("second chance", 0.0), cl_s=groups.get("cleanup", 0.0),
        static_s=groups.get("static build", 0.0),
        session=sh, gpu=gpu,
    )
    print(f"{board:10s} {tag:18s} t={threads:2d} routed={row['routed']:4d}/{row['total']:<4d} "
          f"s={row['seconds']:6.2f} (neg={row['neg_s']:5.2f} end={row['end_s']:5.2f} sc={row['sc_s']:5.2f} cl={row['cl_s']:4.2f}) "
          f"exp={row['exp']/1e6:7.2f}M ses={sh[:16]}", flush=True)
    if gpu:
        print(f"   GPU: {gpu['device']} batches={gpu['batches']} jobs={gpu['jobs_total']} "
              f"acc={gpu['gpu_accepted']} miss_fb={gpu['gpu_miss_fallback']} via_rej={gpu['gpu_via_reject']} other_fb={gpu['cpu_fallback_other']} | "
              f"init={gpu['init_ms']:.0f}ms sync={gpu['sync_ms']:.0f}ms own={gpu['own_upload_ms']:.0f}ms "
              f"up={gpu['batch_upload_ms']:.0f}ms kern={gpu['kernel_ms']:.0f}ms rd={gpu['readback_ms']:.0f}ms "
              f"prep={gpu['prep_ms']:.0f}ms fb={gpu['fallback_ms']:.0f}ms", flush=True)
    return row


def check_kicad(board, tag):
    ki_py = Path(r"C:\Program Files\KiCad\10.0\bin\python.exe")
    code = f"""
import json, shutil, sys
from pathlib import Path
from tempfile import TemporaryDirectory
sys.path.insert(0, r"{STAGE / 'tools'}")
import kicad_roundtrip as kicad
inputs = Path(r"{STAGE / 'inputs' / board}")
out = Path(r"{STAGE / 'runs' / board / tag}")
pcb = inputs / "{board}.kicad_pcb"
ses = out / "{board}.ses"
rep = json.loads((out / "{board}.json").read_bytes())
with TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    stripped = tmp / pcb.name
    shutil.copyfile(pcb, stripped)
    kicad.copy_project_rules(str(pcb), str(stripped))
    routed = tmp / "routed.kicad_pcb"
    kicad.import_ses(str(stripped), str(ses), str(routed))
    before = kicad.drc(str(stripped))
    after = kicad.drc(str(routed))
    new = kicad.new_violations(after, before)
    score, off = kicad.scored(str(stripped), str(routed), False, False, rep)
    res = dict(new_violations=len(new), score=score, copper=kicad.copper_stats(str(routed)))
    (out / "kicad.json").write_text(json.dumps(res, indent=2))
    print("KICAD_RESULT:", json.dumps(res))
"""
    env = dict(os.environ)
    env["PATH"] = r"C:\Program Files\KiCad\10.0\bin;" + env.get("PATH", "")
    p = subprocess.run([str(ki_py), "-c", code], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if p.returncode != 0:
        raise RuntimeError(f"KiCad check failed for {board}/{tag}:\n{p.stdout[-1500:]}")
    for line in p.stdout.splitlines():
        if line.startswith("KICAD_RESULT:"):
            res = json.loads(line.split("KICAD_RESULT:", 1)[1].strip())
            print(f"   KiCad 10.0.8 [{board}/{tag}]: new_drc={res['new_violations']} score={res['score']} copper={res['copper']}", flush=True)
            return res
    raise RuntimeError(f"No KICAD_RESULT in:\n{p.stdout[-1000:]}")


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "smoke"
    base_env = {"HR_JACOBI_WAVES": "2", "HR_JACOBI_MODE": "self", "HR_JACOBI_SPLIT": "hash",
                "HR_BATCH_SC": "1", "HR_BATCH_CLEANUP": "1"}
    gpu_env = dict(base_env, HR_GPU_WB_DLL=str(DLL))
    results = []
    if mode == "smoke":
        r_cpu = run_route("interf_u", "cpu_wb_t16", 16, base_env)
        r_g1 = run_route("interf_u", "gpu_wb_1", 16, gpu_env)
        r_g2 = run_route("interf_u", "gpu_wb_2", 16, gpu_env)
        assert r_g1["session"] == r_g2["session"], f"GPU non-deterministic: {r_g1['session']} vs {r_g2['session']}"
        print("PASS: interf_u GPU wide-batch is 100% byte-deterministic across runs!", flush=True)
        k_cpu = check_kicad("interf_u", "cpu_wb_t16")
        k_gpu = check_kicad("interf_u", "gpu_wb_1")
        assert k_cpu["new_violations"] == 0 and k_gpu["new_violations"] == 0, "DRC VIOLATION!"
        results = [r_cpu, r_g1, r_g2]
    elif mode == "video":
        r_c16 = run_route("video", "cpu_wb_t16", 16, base_env)
        r_c32 = run_route("video", "cpu_wb_t32", 32, base_env)
        r_g1 = run_route("video", "gpu_wb_rx9070xt_1", 16, gpu_env)
        r_g2 = run_route("video", "gpu_wb_rx9070xt_2", 16, gpu_env)
        assert r_g1["session"] == r_g2["session"], f"video GPU non-deterministic: {r_g1['session']} vs {r_g2['session']}"
        print("PASS: video GPU wide-batch is 100% byte-deterministic across runs!", flush=True)
        check_kicad("video", "cpu_wb_t16")
        check_kicad("video", "gpu_wb_rx9070xt_1")
        results = [r_c16, r_c32, r_g1, r_g2]
    elif mode == "v4b":
        dll = str(DLL)
        base = {"HR_JACOBI_MODE": "self", "HR_JACOBI_SPLIT": "hash", "HR_BATCH_SC": "1", "HR_BATCH_CLEANUP": "1"}
        arms = [
            ("v4b_k2_def_cpu", dict(base, HR_JACOBI_WAVES="2"), ()),
            ("v4b_k4_max14_cpu", dict(base, HR_JACOBI_WAVES="4"), ("--max-iterations", "14")),
            ("v4b_k4_def_cpu", dict(base, HR_JACOBI_WAVES="4"), ()),
            ("v4b_k4_max14_het_hw10", dict(base, HR_JACOBI_WAVES="4", HR_GPU_WB_DLL=dll, HR_GPU_HETERO="1",
                                           HR_GPU_HW="1.0", HR_GPU_BAND_W="12", HR_GPU_MAX_ROUNDS="400",
                                           HR_GPU_MAX_EXP="120000", HR_GPU_MAX_WIN="400000",
                                           HR_GPU_MAX_HPWL="1000", HR_GPU_MAX_PADS="8"), ("--max-iterations", "14")),
            ("v4b_k4_max14_het_hw135", dict(base, HR_JACOBI_WAVES="4", HR_GPU_WB_DLL=dll, HR_GPU_HETERO="1",
                                            HR_GPU_HW="1.35", HR_GPU_BAND_W="8", HR_GPU_MAX_ROUNDS="350",
                                            HR_GPU_MAX_EXP="120000", HR_GPU_MAX_WIN="500000",
                                            HR_GPU_MAX_HPWL="1200", HR_GPU_MAX_PADS="10"), ("--max-iterations", "14")),
        ]
        for tag, env, args in arms:
            r = run_route("video", tag, 16, env, extra_args=args)
            r["kicad"] = check_kicad("video", tag)
            results.append(r)
    elif mode == "interleaved_video":
        # 3 interleaved trials (shuffled order per trial) of:
        #   scalar_1t:         canonical 1T scalar control
        #   wb_cpu_t24:        Jacobi K=4 CO_POWER=4 MIN_NETS=16 max-iter 14 + batched SC (par forbid) + cleanup (24T)
        #   wb_hetero_rx9070xt: same wide-batch + concurrent RX 9070 XT (gfx1201) GPU solver (hw=1.35)
        dll = str(DLL)
        wb_env = {"HR_JACOBI_WAVES": "4", "HR_JACOBI_MODE": "self", "HR_JACOBI_SPLIT": "hash",
                  "HR_JACOBI_CO_POWER": "4", "HR_JACOBI_MIN_NETS": "16",
                  "HR_BATCH_SC": "1", "HR_BATCH_CLEANUP": "1"}
        het_env = dict(wb_env, HR_GPU_WB_DLL=dll, HR_GPU_HETERO="1",
                       HR_GPU_HW="1.35", HR_GPU_BAND_W="8", HR_GPU_MAX_ROUNDS="350",
                       HR_GPU_MAX_EXP="120000", HR_GPU_MAX_WIN="500000",
                       HR_GPU_MAX_HPWL="1200", HR_GPU_MAX_PADS="10")
        arms = {
            "scalar_1t": (1, {}, ()),
            "wb_cpu_t24": (24, wb_env, ("--max-iterations", "14")),
            "wb_hetero_rx9070xt": (24, het_env, ("--max-iterations", "14")),
        }
        # Latin-square interleaved order (no fixed order!)
        schedule = [
            ("r1", ["wb_cpu_t24", "wb_hetero_rx9070xt", "scalar_1t"]),
            ("r2", ["wb_hetero_rx9070xt", "scalar_1t", "wb_cpu_t24"]),
            ("r3", ["scalar_1t", "wb_cpu_t24", "wb_hetero_rx9070xt"]),
        ]
        kicad_done = {}
        for rnd, order in schedule:
            for arm in order:
                # Guard before each trial: abort if another router/harness appears
                chk = subprocess.run(
                    ["powershell", "-NoProfile", "-Command",
                     "Get-CimInstance Win32_Process | Where-Object { $_.Name -match 'hyperroute|kicad|wpr' -or $_.CommandLine -match 'pair\\.py|repeat\\.py' } | Select-Object -ExpandProperty ProcessId"],
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
                )
                if chk.stdout.strip():
                    raise RuntimeError(f"Foreign process active before {rnd}_{arm}: {chk.stdout.strip()}")
                th, env, args = arms[arm]
                tag = f"ab_{rnd}_{arm}"
                r = run_route("video", tag, th, env, extra_args=args)
                r["arm"] = arm
                r["round"] = rnd
                r["neg_plus_sc_s"] = r["neg_s"] + r["sc_s"]
                if arm not in kicad_done:
                    kicad_done[arm] = check_kicad("video", tag)
                r["kicad"] = kicad_done[arm]
                results.append(r)
                (STAGE / f"eval_{mode}.partial.json").write_text(json.dumps(results, indent=2))
        # Verify byte-determinism across all 3 trials of every arm
        for arm in arms:
            shs = [r["session"] for r in results if r["arm"] == arm]
            assert len(set(shs)) == 1, f"Non-deterministic {arm}: {shs}"
        print("PASS: All 3 arms 100% byte-deterministic across all 3 interleaved trials!", flush=True)
    elif mode == "all29_wb_cpu":
        # 3 trials per board on ALL 29 boards (8 KiCad demos + 21 KRT boards) on StudyPC,
        # checking live host ownership before every board and verifying byte-determinism across all 3 trials!
        all29_inputs = Path(r"D:\hr-gpu-item19-a6b3dc2\native-deferred-all29\src\inputs")
        all29_manifest = json.loads((all29_inputs / "input-manifest.json").read_bytes())["boards"]
        wb_env = {"HR_JACOBI_WAVES": "4", "HR_JACOBI_MODE": "self", "HR_JACOBI_SPLIT": "hash",
                  "HR_JACOBI_CO_POWER": "4", "HR_JACOBI_MIN_NETS": "16",
                  "HR_BATCH_SC": "1", "HR_BATCH_CLEANUP": "1"}
        boards = sorted(all29_manifest.keys())
        for rnd in ("r1", "r2", "r3"):
            for b in boards:
                chk = subprocess.run(
                    ["powershell", "-NoProfile", "-Command",
                     "Get-CimInstance Win32_Process | Where-Object { $_.Name -match 'hyperroute|kicad|wpr' -or $_.CommandLine -match 'pair\\.py|repeat\\.py' } | Select-Object -ExpandProperty ProcessId"],
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
                )
                if chk.stdout.strip():
                    raise RuntimeError(f"Foreign process active before {rnd}/{b}: {chk.stdout.strip()}")
                dsn = all29_inputs / "ab" / "dsns" / f"{b}.dsn"
                out = STAGE / "runs" / "all29" / rnd / b
                if out.exists(): shutil.rmtree(out)
                out.mkdir(parents=True)
                cmd = [
                    str(EXE), "--input", str(dsn), "--output", str(out / f"{b}.ses"),
                    "--report", str(out / f"{b}.json"), "--threads", "24",
                    "--max-scratch-mb", "16384", "--large-pages", "--max-iterations", "14",
                    *all29_manifest[b]["project_rules"],
                ]
                env = {k: v for k, v in os.environ.items() if not k.startswith("HR_")}
                env.update(wb_env)
                p = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                if p.returncode not in (0, 2):
                    raise RuntimeError(f"all29 {rnd}/{b} failed rc={p.returncode}:\n{p.stdout[-800:]}")
                rep = json.loads((out / f"{b}.json").read_bytes())
                sh = hashlib.sha256((out / f"{b}.ses").read_bytes().replace(b"\r\n", b"\n")).hexdigest()
                groups = {}
                for ph in rep["phases"]:
                    k = "neg" if ph["phase"].startswith("negotiate ") else ph["phase"]
                    groups[k] = groups.get(k, 0.0) + ph["seconds"]
                row = dict(
                    board=b, round=rnd, threads=24, large_pages=rep.get("large_pages"),
                    routed=rep["connections_routed"], total=rep["connections"], iterations=rep["iterations"],
                    exp=rep["expansions"], seconds=rep["seconds"],
                    neg_s=groups.get("neg", 0.0), end_s=groups.get("endgame", 0.0),
                    sc_s=groups.get("second chance", 0.0), cl_s=groups.get("cleanup", 0.0),
                    neg_plus_sc_s=groups.get("neg", 0.0) + groups.get("second chance", 0.0),
                    session=sh,
                )
                print(f"[{rnd}] {b:30s} {row['routed']:4d}/{row['total']:<4d} s={row['seconds']:6.2f} (neg={row['neg_s']:5.2f} sc={row['sc_s']:5.2f} sum={row['neg_plus_sc_s']:5.2f} end={row['end_s']:5.2f} cl={row['cl_s']:4.2f}) ses={sh[:12]}", flush=True)
                results.append(row)
            (STAGE / f"eval_{mode}.partial.json").write_text(json.dumps(results, indent=2))
        # Verify byte-determinism across all 3 trials for every single board!
        for b in boards:
            shs = [r["session"] for r in results if r["board"] == b]
            assert len(set(shs)) == 1, f"Non-deterministic {b}: {shs}"
        print("PASS: ALL 29 BOARDS 100% BYTE-DETERMINISTIC ACROSS ALL 3 STUDYPC TRIALS!", flush=True)
    elif mode == "gamer":
        # Benchmark GAMER-style alternating coalesced X/Y+Diag/Z sweeps on RX 9070 XT (gfx1201):
        # 1) interf_u determinism + KiCad 10.0.8 DRC smoke (2 runs)
        # 2) video GPU-primary (max_sweeps=8, 12) + concurrent heterogeneous (max_sweeps=8)
        dll = str(DLL)
        base = {"HR_JACOBI_WAVES": "4", "HR_JACOBI_MODE": "self", "HR_JACOBI_SPLIT": "hash",
                "HR_JACOBI_CO_POWER": "4", "HR_JACOBI_MIN_NETS": "16",
                "HR_BATCH_SC": "1", "HR_BATCH_CLEANUP": "1"}
        g_smoke = dict(base, HR_GPU_WB_DLL=dll, HR_GPU_SOLVER="gamer", HR_GPU_MAX_ROUNDS="10", HR_GPU_MAX_WIN="1000000")
        s1 = run_route("interf_u", "gamer_smoke_1", 24, g_smoke, extra_args=("--max-iterations", "14"))
        s2 = run_route("interf_u", "gamer_smoke_2", 24, g_smoke, extra_args=("--max-iterations", "14"))
        assert s1["session"] == s2["session"], f"GAMER non-deterministic on interf_u: {s1['session']} vs {s2['session']}"
        print("PASS: interf_u GAMER RX 9070 XT is 100% BYTE-DETERMINISTIC!", flush=True)
        s1["kicad"] = check_kicad("interf_u", "gamer_smoke_1")
        assert s1["kicad"]["new_violations"] == 0, "GAMER DRC VIOLATION on interf_u!"
        results.extend([s1, s2])

        v_arms = [
            ("gamer_pure_s8", dict(base, HR_GPU_WB_DLL=dll, HR_GPU_SOLVER="gamer", HR_GPU_HETERO="0",
                                   HR_GPU_MAX_ROUNDS="8", HR_GPU_MAX_WIN="1000000")),
            ("gamer_pure_s12", dict(base, HR_GPU_WB_DLL=dll, HR_GPU_SOLVER="gamer", HR_GPU_HETERO="0",
                                    HR_GPU_MAX_ROUNDS="12", HR_GPU_MAX_WIN="1000000")),
            ("gamer_het_s8", dict(base, HR_GPU_WB_DLL=dll, HR_GPU_SOLVER="gamer", HR_GPU_HETERO="1",
                                  HR_GPU_MAX_ROUNDS="8", HR_GPU_MAX_WIN="500000",
                                  HR_GPU_MAX_HPWL="1200", HR_GPU_MAX_PADS="10")),
            ("gamer_het_s8_r2", dict(base, HR_GPU_WB_DLL=dll, HR_GPU_SOLVER="gamer", HR_GPU_HETERO="1",
                                     HR_GPU_MAX_ROUNDS="8", HR_GPU_MAX_WIN="500000",
                                     HR_GPU_MAX_HPWL="1200", HR_GPU_MAX_PADS="10")),
        ]
        for tag, env in v_arms:
            r = run_route("video", tag, 24, env, extra_args=("--max-iterations", "14"))
            if tag != "gamer_het_s8_r2":
                r["kicad"] = check_kicad("video", tag)
            results.append(r)
        assert results[-1]["session"] == results[-2]["session"], "GAMER hetero video non-deterministic!"
        print("PASS: video GAMER RX 9070 XT hetero is 100% BYTE-DETERMINISTIC!", flush=True)
    (STAGE / f"eval_{mode}.json").write_text(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
