# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the actual editor pipes and compare with separate one-shot processes."""

from contextlib import contextmanager
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def message(**fields):
    return json.dumps(fields).encode() + b"\n"


@contextmanager
def editor(router, timeout=300000):
    with subprocess.Popen([router, "session", str(timeout)], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, bufsize=0) as engine:
        try:
            yield engine
        finally:
            if engine.poll() is None:
                engine.kill()


def check(router):
    source = (Path(__file__).parents[1] / "fixtures/bypass/alternate.dsn").read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory() as folder, editor(router) as engine:
        directory = Path(folder)
        for i in range(20):
            dsn = source if i // 5 % 2 == 0 else source.replace("16000 -8500", "17000 -8500")
            nets = ([], [], ["/SIG"], ["/GND"], ["/VCC"])[i % 5]
            clearance = 260 if i % 5 == 4 else 0
            (directory / "board.dsn").write_bytes(dsn.encode())
            args = [router, "--input", "board.dsn", "--output", "board.ses", "--report", "report.json",
                    "--min-clearance-um", str(clearance)]
            if nets:
                args.extend(["--only-nets", ",".join(nets)])
            fresh = subprocess.run(args, cwd=folder, stdout=subprocess.PIPE, check=False, timeout=10)
            assert fresh.returncode in (0, 2), fresh.stdout
            report = json.loads((directory / "report.json").read_bytes())
            engine.stdin.write(message(cmd="route", dsn=dsn, only_nets=nets, min_clearance_um=clearance))
            reply = json.loads(engine.stdout.readline())
            assert reply["ok"], reply
            assert reply["ses"].encode() == (directory / "board.ses").read_bytes(), i
            assert reply["report"] == {k: report[k] for k in ("connections", "connections_routed", "expansions")}, i
        engine.stdin.write(message(cmd="route", dsn=source) + message(cmd="cancel"))
        assert json.loads(engine.stdout.readline()) == {"ok": False, "error": "cancelled"}
        assert json.loads(engine.stdout.readline()) == {"ok": True, "cmd": "cancel"}
        engine.stdin.write(message(cmd="shutdown"))
        assert json.loads(engine.stdout.readline()) == {"ok": True, "cmd": "shutdown"}
        assert engine.wait(timeout=5) == 0

    # Leave the pipes open with an incomplete line. No reader can block exit.
    with editor(router, 100) as engine:
        engine.stdin.write(b'{"cmd":')
        assert engine.wait(timeout=5) == 0
        assert engine.stdout.read() == b""
    with editor(router) as engine:
        engine.stdin.write(message(cmd="route", dsn=source))
        engine.stdin.close()
        assert engine.wait(timeout=5) == 0
    with editor(router) as engine:
        engine.stdout.close()
        try:
            engine.stdin.write(message(cmd="cancel"))
        except BrokenPipeError:
            # The engine can detect the closed output before the write.
            pass
        rc = engine.wait(timeout=5)
        assert rc == 0, f"expected clean exit after closed stdout, got {rc}"


if __name__ == "__main__":
    router_arg = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("KR_ROUTER", "")
    assert router_arg, "Pass router path as argv[1] or set KR_ROUTER"
    check(str(Path(router_arg).resolve()))
