# SPDX-License-Identifier: AGPL-3.0-or-later
"""Timed block: the CPU path against the Metal price module, on DSN files that KiCad 10.0.9 exported.

Usage: python3 run.py REPO WORK

WORK holds `build-native/` (a Release build with -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=metal), the two
wrappers `hr-cpu` and `hr-metal`, `state.sh` and `kdsns/` (the exported boards). README.md gives each step.
"""
import os
import subprocess
import sys

R, N = sys.argv[1], sys.argv[2]
machine = "MacBook Pro (Mac17,6), Apple M5 Max (18 cores, 40-core GPU), 128 GB, macOS 27.3"
cmd = ["caffeinate", "-i", "-s", sys.executable, os.path.join(R, "tools/ab_bench.py"),
       "--variant", "cpu=" + os.path.join(N, "hr-cpu"), "--variant", "metal=" + os.path.join(N, "hr-metal"),
       "--dsn-dir", os.path.join(N, "kdsns"),
       "--idle", "--warmup", "1", "--rounds", "3", "--require-identical", "--timeout", "3600",
       "--out", os.path.join(N, "ab"), "--json", os.path.join(N, "ab.json"), "--machine", machine]
with open(os.path.join(N, "state-before.txt"), "w") as f:
    subprocess.run([os.path.join(N, "state.sh")], stdout=f)
with open(os.path.join(N, "ab.out"), "w") as out, open(os.path.join(N, "ab.err"), "w") as err:
    rc = subprocess.run(cmd, stdout=out, stderr=err).returncode
with open(os.path.join(N, "state-after.txt"), "w") as f:
    subprocess.run([os.path.join(N, "state.sh")], stdout=f)
sys.exit(rc)
