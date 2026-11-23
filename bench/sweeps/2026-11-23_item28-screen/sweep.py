import subprocess, sys, os
R = r"D:\hr-item28-2026-11-23"
exe = R + r"\b-branch\hyperroute.exe"
groups = {
 "g1": [("def", ""), ("order", "order"), ("twophase", "two-phase")],
 "g2": [("handoff2", "handoff=2"), ("handoff4", "handoff=4"), ("handoff8", "handoff=8")],
 "g3": [("tail4", "tail-partial=4"), ("tail8", "tail-partial=8"), ("big8", "big-partial=8"), ("big16", "big-partial=16")],
 "g4": [("spread", "spread"), ("decay", "decay"), ("soft", "soft-margin")],
}
g = sys.argv[1]
extra = groups[g] if g in groups else [tuple(x.split(":", 1)) for x in sys.argv[2:]]
cmd = [sys.executable, R + r"\src\tools\ab_bench.py"]
for name, cv in extra:
    a = exe + "::--profile-nets" + ((" --converge " + cv) if cv else "")
    cmd += ["--variant", name + "=" + a]
cmd += ["--demos", "--rounds", "1", "--out", R + r"\sweep\\" + g, "--json", R + r"\sweep\\" + g + ".json",
        "--timeout", "1500", "--machine", "Lee's PC, 9950X3D2, in use; counts only, groups run side by side"]
os.makedirs(R + r"\sweep", exist_ok=True)
with open(R + r"\sweep-" + g + ".out", "w") as o, open(R + r"\sweep-" + g + ".err", "w") as e:
    rc = subprocess.call(cmd, stdout=o, stderr=e)
open(R + r"\sweep-" + g + ".exit", "w").write(str(rc))

