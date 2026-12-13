# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run serial profiles against a saved scalar reference. Completed rows are verified before resume."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from time import perf_counter

base = Path("D:/hr-gpu-item19-a6b3dc2")
sys.path.insert(0, str(base/"native-finite-pop-v1/src/tools"))
from ab_bench import session_hash


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    root = Path.cwd()
    inputs = base/"native-deferred-all29/src/inputs"
    manifest = json.loads((inputs/"input-manifest.json").read_text())["boards"]
    runs = [("ecc83-pp", "calls", 0), ("video", "light", 1), ("video", "calls", 1),
            ("video", "light", 2), ("video", "light", 3)]
    for board, arm, trial in runs:
        stem = root/f"{board}-{arm}-{trial}"
        exe = root/arm/"hyperroute.exe"
        module = exe.with_name("hr_gpu_hip.dll")
        ref = base/f"native-deferred-61f99a9/timings/{board}-1-cpu"
        reference = json.loads(ref.with_suffix(".json").read_text())
        dsn = inputs/f"ab/dsns/{board}.dsn"
        pin = dict(dsn=sha(dsn), binary=sha(exe), module=sha(module), rules=manifest[board]["project_rules"])
        if pin["dsn"] != manifest[board]["dsn_sha256"]:
            raise ValueError("DSN changed")
        checked = stem.with_suffix(".checked")
        metrics = ["connections", "connections_routed", "searches", "expansions"]
        if checked.exists():
            saved = json.loads(checked.read_text())
            if (saved["pin"] != pin or saved["session"] != session_hash(stem.with_suffix(".ses"))
                    or saved["raw"] != [sha(stem.with_suffix(ext)) for ext in (".tsv",".json",".log")]):
                raise ValueError("saved evidence changed")
            continue
        if stem.with_suffix(".log").exists():
            raise ValueError("uncommitted trial must be preserved separately before retry")
        env = {k:v for k,v in os.environ.items() if not k.startswith("HR_GPU_")}
        env.update(HR_GPU_ENGINE="hip", HR_TIMELINE=str(stem.with_suffix(".tsv")))
        cmd = [exe, "--input", dsn, "--output", stem.with_suffix(".ses"), "--report", stem.with_suffix(".json"),
               "--large-pages", "--threads", "1", *pin["rules"]]
        with stem.with_suffix(".log").open("x") as out:
            start = perf_counter()
            proc = subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, env=env)
            wall = perf_counter()-start
        if proc.returncode not in (0,2):
            raise RuntimeError(f"router exited {proc.returncode} on {stem}")
        rpt = json.loads(stem.with_suffix(".json").read_text())
        session = session_hash(stem.with_suffix(".ses"))
        assert session == session_hash(ref.with_suffix(".ses")) and all(rpt[k]==reference[k] for k in metrics)
        assert rpt["large_pages"]["status"]=="ok" and rpt["stopped_early"] is False
        trace = stem.with_suffix(".tsv").read_text().splitlines()
        header = trace[0].split("\t")
        assert header[-2:]==["0","0"] and trace[-1].startswith("emit\t")
        assert sum(int(t.split("\t")[-1]) for t in trace if t.startswith("stage\t"))==int(header[2])
        assert (arm=="calls")==any(t.startswith("edge\t") for t in trace)
        if arm=="calls":
            assert any("run_cli" in t for t in trace if t.startswith("symbol\t"))
        log = stem.with_suffix(".log").read_text()
        assert "AMD Radeon RX 9070 XT" in log
        launches,samples = map(int,re.search(r"native HIP device launches=(\d+) samples=(\d+).* complete=1",log).groups())
        assert launches==samples and (board!="video" or samples>0)
        row = dict(board=board, arm=arm, trial=trial, wall_s=wall, session=session, pin=pin,
                   raw=[sha(stem.with_suffix(ext)) for ext in (".tsv",".json",".log")], **{k:rpt[k] for k in metrics})
        checked.write_text(json.dumps(row)+"\n")
        print(board,arm,trial,round(wall,3),samples,session,flush=True)


if __name__=="__main__":
    main()
