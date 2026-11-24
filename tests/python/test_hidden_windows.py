# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Windows tests for windowless subprocesses across tools/ and tools/hidden.py."""
import contextlib
import ctypes
from ctypes import wintypes as w
import io
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
HIDDEN_PY = os.path.join(TOOLS, "hidden.py")
sys.path.insert(0, TOOLS)

import ab_bench  # noqa: E402
import bench_history as bh  # noqa: E402
import check_release_zip as cz  # noqa: E402
import ipc_headless_check as hc  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import other_routers as orr  # noqa: E402
import tscircuit_bridge as tb  # noqa: E402

DETACHED_PROCESS = 0x00000008
CREATE_NEW_CONSOLE = 0x00000010
CREATE_NO_WINDOW = 0x08000000
STARTF_USESHOWWINDOW = 0x00000001
SW_HIDE = 0
CONSOLE_CLASSES = frozenset(("ConsoleWindowClass", "CASCADIA_HOSTING_WINDOW_CLASS"))


def console_python():
    """Path to a console-subsystem python.exe (never pythonw.exe)."""
    exe = sys.executable
    if exe.lower().endswith("pythonw.exe"):
        cand = exe[:-len("pythonw.exe")] + "python.exe"
        if os.path.isfile(cand):
            return cand
    return exe


def visible_console_windows():
    """{hwnd: (class_name, title)} of visible top-level console/Terminal windows."""
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    enum_proc_t = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    user32.EnumWindows.argtypes = [enum_proc_t, w.LPARAM]
    user32.EnumWindows.restype = w.BOOL
    user32.IsWindowVisible.argtypes = [w.HWND]
    user32.IsWindowVisible.restype = w.BOOL
    user32.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, ctypes.c_int]
    user32.GetClassNameW.restype = ctypes.c_int
    user32.GetWindowTextW.argtypes = [w.HWND, w.LPWSTR, ctypes.c_int]
    user32.GetWindowTextW.restype = ctypes.c_int

    found = {}
    cls_buf = ctypes.create_unicode_buffer(128)
    txt_buf = ctypes.create_unicode_buffer(256)

    @enum_proc_t
    def visit(hwnd, _lparam):
        if not hwnd or not user32.IsWindowVisible(hwnd):
            return True
        if user32.GetClassNameW(hwnd, cls_buf, len(cls_buf)) <= 0:
            return True
        cls = cls_buf.value
        if cls in CONSOLE_CLASSES:
            user32.GetWindowTextW(hwnd, txt_buf, len(txt_buf))
            found[int(hwnd)] = (cls, txt_buf.value)
        return True

    user32.EnumWindows(visit, 0)
    return found


@unittest.skipUnless(os.name == "nt", "Windows console window suppression")
class WindowlessLaunchTests(unittest.TestCase):
    SAMPLE_S = 0.025
    LIVE_SAMPLES = 8   # 8 * 25 ms = 200 ms sampled while child is confirmed live
    CASE_DEADLINE_S = 5.0

    def watch_from_detached_parent(self, build_cmd):
        """Start a DETACHED_PROCESS command (no console), wait for its console child/grandchild
        to report its GetConsoleWindow() over a loopback socket, sample visible top-level console
        windows every 25 ms while it runs, then release it.
        Returns (returncode, stdout, stderr, new_visible_windows, child_console_hwnd)."""
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen(1)
            port = listener.getsockname()[1]
            child_code = (
                "import ctypes, ctypes.wintypes as w, socket\n"
                "k32 = ctypes.WinDLL('kernel32')\n"
                "k32.GetConsoleWindow.restype = w.HWND\n"
                "cw = int(k32.GetConsoleWindow() or 0)\n"
                f"s = socket.create_connection(('127.0.0.1', {port}), timeout=3)\n"
                "s.sendall(f'{cw}\\n'.encode())\n"
                "s.settimeout(2)\n"
                "try: s.recv(1)\n"
                "except OSError: pass\n"
                "s.close()\n"
            )
            cmd = build_cmd(child_code)
            before = visible_console_windows()
            seen = {}

            def sample():
                for hwnd, info in visible_console_windows().items():
                    if hwnd not in before:
                        seen[hwnd] = info

            deadline = time.monotonic() + self.CASE_DEADLINE_S
            proc = subprocess.Popen(
                cmd,
                creationflags=DETACHED_PROCESS,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            peer = None
            child_hwnd = None
            try:
                listener.settimeout(self.SAMPLE_S)
                while peer is None and time.monotonic() < deadline:
                    sample()
                    if proc.poll() is not None:
                        break
                    try:
                        conn, _ = listener.accept()
                        peer = conn
                    except TimeoutError:
                        pass
                if peer is not None:
                    peer.settimeout(2.0)
                    buf = b""
                    while b"\n" not in buf and time.monotonic() < deadline:
                        chunk = peer.recv(64)
                        if not chunk:
                            break
                        buf += chunk
                    if buf.strip():
                        child_hwnd = int(buf.strip())
                    for _ in range(self.LIVE_SAMPLES):
                        sample()
                        if seen or child_hwnd or time.monotonic() >= deadline:
                            break
                        time.sleep(self.SAMPLE_S)
                    try:
                        peer.sendall(b"X")
                    except OSError:
                        pass
                    peer.close()
                    peer = None
                while proc.poll() is None and time.monotonic() < deadline:
                    sample()
                    time.sleep(self.SAMPLE_S)
                if proc.poll() is None:
                    proc.kill()
                    proc.communicate(timeout=2)
                    self.fail(f"detached helper timed out after {self.CASE_DEADLINE_S}s")
                sample()
                out, err = proc.communicate(timeout=2)
                return proc.returncode, out, err, seen, child_hwnd
            finally:
                if peer is not None:
                    peer.close()
                if proc.poll() is None:
                    proc.kill()
                    try:
                        proc.communicate(timeout=2)
                    except subprocess.TimeoutExpired:
                        pass

    def test_tools_helpers_open_no_console_window(self):
        py = console_python()
        cases = [
            ("kicad_roundtrip.run_tree",
             "import kicad_roundtrip as kr; rc, _, err = kr.run_tree(CMD, timeout=4); assert rc == 0, err"),
            ("kicad_roundtrip.run_router",
             "import kicad_roundtrip as kr; rc, err = kr.run_router(CMD); assert rc == 0, err"),
            ("ab_bench.run_process",
             "import ab_bench; rc, _, _, err = ab_bench.run_process(CMD, timeout=4); assert rc == 0, err"),
            ("other_routers.run",
             "import other_routers as orr; orr.run(CMD)"),
            ("kicad_roundtrip.run_hidden(unredirected)",
             "import kicad_roundtrip as kr; r = kr.run_hidden(CMD, timeout=4); assert r.returncode == 0"),
            ("kicad_roundtrip.run_hidden(captured)",
             "import kicad_roundtrip as kr; r = kr.run_hidden(CMD, capture_output=True, text=True, timeout=4); "
             "assert r.returncode == 0"),
        ]
        for label, call in cases:
            def make_cmd(child_code, call=call):
                driver = (
                    "import ctypes, ctypes.wintypes as w, sys\n"
                    "k32 = ctypes.WinDLL('kernel32')\n"
                    "k32.GetConsoleWindow.restype = w.HWND\n"
                    "assert not k32.GetConsoleWindow(), 'helper unexpectedly had a console'\n"
                    f"sys.path.insert(0, {TOOLS!r})\n"
                    f"CMD = [{py!r}, '-c', {child_code!r}]\n"
                    f"{call}\n"
                )
                return [py, "-c", driver]

            rc, out, err, seen, child_hwnd = self.watch_from_detached_parent(make_cmd)
            self.assertEqual(seen, {}, f"{label} opened visible console window(s): {seen}")
            self.assertEqual(child_hwnd, 0,
                             f"{label} allocated a non-headless console window HWND={hex(child_hwnd or 0)}")
            self.assertEqual(rc, 0, f"{label} failed ({rc}): {err or out}")

    def test_hidden_cli_opens_no_console_window(self):
        self.assertTrue(os.path.isfile(HIDDEN_PY), "tools/hidden.py is missing")
        py = console_python()

        def make_cmd(child_code):
            # Simulate `python tools/hidden.py ctest ...` started with no console: hidden.py's
            # direct child spawns a grandchild WITHOUT CREATE_NO_WINDOW, which must inherit
            # hidden.py's child's headless console and open no window.
            launcher = (
                "import subprocess, sys\n"
                f"rc = subprocess.call([{py!r}, '-c', {child_code!r}])\n"
                "sys.exit(rc)\n"
            )
            return [py, HIDDEN_PY, py, "-c", launcher]

        rc, out, err, seen, child_hwnd = self.watch_from_detached_parent(make_cmd)
        self.assertEqual(seen, {}, f"tools/hidden.py opened visible console window(s): {seen}")
        self.assertEqual(child_hwnd, 0,
                         f"tools/hidden.py grandchild allocated a non-headless console HWND={hex(child_hwnd or 0)}")
        self.assertEqual(rc, 0, f"tools/hidden.py exited with {rc}: {err or out}")


@unittest.skipUnless(os.name == "nt", "Windows console output and exit-code checks")
class OutputAndExitCodeTests(unittest.TestCase):
    def test_run_hidden_redirected_and_unredirected(self):
        py = console_python()
        snippet = "import sys; sys.stdout.write('out-1\\n'); sys.stderr.write('err-2\\n'); sys.exit(7)"

        # 1. Redirected (capture_output=True)
        done = kr.run_hidden([py, "-c", snippet], capture_output=True, text=True, timeout=5)
        self.assertEqual(done.returncode, 7)
        self.assertEqual(done.stdout, "out-1\n")
        self.assertEqual(done.stderr, "err-2\n")

        # 2. Unredirected (piped and forwarded to caller's sys.stdout / sys.stderr)
        out_buf, err_buf = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out_buf), contextlib.redirect_stderr(err_buf):
            done = kr.run_hidden([py, "-c", snippet], timeout=5)
        self.assertEqual(done.returncode, 7)
        self.assertIsNone(done.stdout)
        self.assertIsNone(done.stderr)
        self.assertEqual(out_buf.getvalue().replace("\r\n", "\n"), "out-1\n")
        self.assertEqual(err_buf.getvalue().replace("\r\n", "\n"), "err-2\n")

        # 3. Half-redirected: stdout captured via PIPE, stderr unredirected -> forwarded
        err_buf = io.StringIO()
        with contextlib.redirect_stderr(err_buf):
            done = kr.run_hidden([py, "-c", snippet], stdout=subprocess.PIPE, text=True, timeout=5)
        self.assertEqual(done.returncode, 7)
        self.assertEqual(done.stdout, "out-1\n")
        self.assertIsNone(done.stderr)
        self.assertEqual(err_buf.getvalue().replace("\r\n", "\n"), "err-2\n")

        # 4. Unredirected inside a DETACHED_PROCESS where sys.stdout and sys.stderr are None
        with tempfile.TemporaryDirectory() as d:
            marker = os.path.join(d, "rc.txt")
            detached_driver = (
                "import sys\n"
                f"sys.path.insert(0, {TOOLS!r})\n"
                "import kicad_roundtrip as kr\n"
                f"r = kr.run_hidden([{py!r}, '-c', {snippet!r}], timeout=5)\n"
                f"open({marker!r}, 'w').write(str(r.returncode))\n"
            )
            p = subprocess.Popen([py, "-c", detached_driver], creationflags=DETACHED_PROCESS)
            try:
                self.assertEqual(p.wait(timeout=5), 0)
            finally:
                if p.poll() is None:
                    p.kill()
                    p.wait()
            with open(marker, encoding="utf-8") as f:
                self.assertEqual(f.read(), "7")

    def test_hidden_py_preserves_output_on_real_console_and_pipes(self):
        self.assertTrue(os.path.isfile(HIDDEN_PY), "tools/hidden.py is missing")
        py = console_python()
        snippet = "import sys; print('hello-out'); print('hello-err', file=sys.stderr); sys.exit(5)"

        # Pipe-redirected caller
        p = subprocess.run([py, HIDDEN_PY, py, "-c", snippet], capture_output=True, text=True,
                           creationflags=CREATE_NO_WINDOW, timeout=5)
        self.assertEqual(p.returncode, 5)
        self.assertEqual(p.stdout.strip(), "hello-out")
        self.assertEqual(p.stderr.strip(), "hello-err")

        # Caller attached to an actual (hidden) Win32 console with NO stream redirection:
        # without pipe-and-forward, CREATE_NO_WINDOW sends the child's output to its own
        # headless console instead of the caller's console screen buffer.
        with tempfile.TemporaryDirectory() as d:
            out_json = os.path.join(d, "screen.json")
            console_host = (
                "import ctypes, ctypes.wintypes as w, json, subprocess, sys\n"
                f"rc = subprocess.call([{py!r}, {HIDDEN_PY!r}, {py!r}, '-c', {snippet!r}], timeout=5)\n"
                "k32 = ctypes.WinDLL('kernel32', use_last_error=True)\n"
                "k32.GetStdHandle.argtypes = [w.DWORD]\n"
                "k32.GetStdHandle.restype = w.HANDLE\n"
                "h = k32.GetStdHandle(w.DWORD(-11 & 0xFFFFFFFF))\n"
                "buf = ctypes.create_unicode_buffer(800)\n"
                "read = w.DWORD(0)\n"
                "k32.ReadConsoleOutputCharacterW.argtypes = [w.HANDLE, w.LPWSTR, w.DWORD, w._COORD, ctypes.POINTER(w.DWORD)]\n"
                "k32.ReadConsoleOutputCharacterW(h, buf, 800, w._COORD(0, 0), ctypes.byref(read))\n"
                f"open({out_json!r}, 'w', encoding='utf-8').write(json.dumps({{'rc': rc, 'screen': buf.value}}))\n"
            )
            si = subprocess.STARTUPINFO()
            si.dwFlags |= STARTF_USESHOWWINDOW
            si.wShowWindow = SW_HIDE
            host = subprocess.Popen([py, "-c", console_host], creationflags=CREATE_NEW_CONSOLE, startupinfo=si)
            try:
                self.assertEqual(host.wait(timeout=5), 0)
            finally:
                if host.poll() is None:
                    host.kill()
                    host.wait()
            with open(out_json, encoding="utf-8") as f:
                res = json.load(f)
            self.assertEqual(res["rc"], 5)
            self.assertIn("hello-out", res["screen"])
            self.assertIn("hello-err", res["screen"])

    def test_all_changed_entry_points_deliver_output_and_exit_code(self):
        py = console_python()

        # 1. kicad_roundtrip.run_tree
        rc, out, err = kr.run_tree(
            [py, "-c", "import sys; print('rt-out'); print('rt-err', file=sys.stderr); sys.exit(3)"],
            timeout=5,
        )
        self.assertEqual((rc, out.strip(), err.strip()), (3, "rt-out", "rt-err"))

        # 2. kicad_roundtrip.run_router
        seen = []
        router_code = (
            "import sys\n"
            "sys.stdout.write('ignored-stdout\\n')\n"
            "sys.stderr.write('{\"progress\": \"negotiate\", \"pass\": 1}\\nplain-err\\n')\n"
            "sys.exit(2)\n"
        )
        rc, err = kr.run_router([py, "-c", router_code], on_progress=seen.append)
        self.assertEqual(rc, 2)
        self.assertEqual(seen, [{"progress": "negotiate", "pass": 1}])
        self.assertEqual(err, "plain-err\n")

        # 3. kicad_roundtrip.popen_hidden (redirected to file, as ipc_headless_check uses it)
        with tempfile.TemporaryDirectory() as d:
            log_path = os.path.join(d, "proc.log")
            with open(log_path, "w", encoding="utf-8") as logf:
                with kr.popen_hidden(
                    [py, "-c", "import sys; print('p-out'); print('p-err', file=sys.stderr); sys.exit(4)"],
                    stdout=logf,
                    stderr=subprocess.STDOUT,
                ) as proc:
                    self.assertEqual(proc.wait(timeout=5), 4)
            with open(log_path, encoding="utf-8") as logf:
                logged = logf.read()
            self.assertIn("p-out", logged)
            self.assertIn("p-err", logged)

        # 4. ab_bench.run_process and ab_bench.collect_boards
        rc, wall_s, cpu_s, err_tail = ab_bench.run_process(
            [py, "-c", "import sys; sys.stderr.write('ab-stderr\\n'); sys.exit(2)"],
            timeout=5,
        )
        self.assertEqual(rc, 2)
        self.assertGreaterEqual(wall_s, 0.0)
        self.assertIsNotNone(cpu_s)
        self.assertEqual(err_tail.strip(), "ab-stderr")
        with tempfile.TemporaryDirectory() as d:
            pcb = os.path.join(d, "bad.kicad_pcb")
            open(pcb, "w").close()
            fake_rt = os.path.join(d, "kicad_roundtrip.py")
            with open(fake_rt, "w", encoding="utf-8") as f:
                f.write("import sys; sys.stderr.write('prep-err-msg\\n'); sys.exit(1)\n")
            with mock.patch.object(ab_bench, "HERE", d):
                with self.assertRaisesRegex(RuntimeError, "prep-err-msg"):
                    ab_bench.collect_boards(board_paths=[pcb], export_dir=os.path.join(d, "exp"))

        # 5. other_routers.run and other_routers.java_version
        self.assertEqual(orr.run([py, "-c", "print('orr-ok')"]).strip(), "orr-ok")
        with self.assertRaisesRegex(RuntimeError, "orr-boom"):
            orr.run([py, "-c", "import sys; sys.stderr.write('orr-boom\\n'); sys.exit(9)"])
        with tempfile.TemporaryDirectory() as d:
            fake_java = os.path.join(d, "fake_java.cmd")
            with open(fake_java, "w", encoding="ascii") as f:
                f.write('@echo openjdk version "21.0.4" 1>&2\r\n')
            self.assertEqual(orr.java_version(fake_java), 21)

        # 6. bench_history.kicad_version and kicad_roundtrip.drc (real run_hidden child, never real kicad-cli)
        with tempfile.TemporaryDirectory() as d:
            fake_cli_py = os.path.join(d, "fake_kicad_cli.py")
            with open(fake_cli_py, "w", encoding="utf-8") as f:
                f.write(
                    "import json, sys\n"
                    "args = sys.argv[1:]\n"
                    "if args == ['version']:\n"
                    "    print('10.0.8')\n"
                    "    sys.exit(0)\n"
                    "out = args[args.index('--output') + 1]\n"
                    "if 'bad' in args[-1]:\n"
                    "    sys.stderr.write('drc-bad-board\\n')\n"
                    "    sys.exit(2)\n"
                    "json.dump({'violations': [], 'unconnected_items': []}, open(out, 'w'))\n"
                )
            real_run_hidden = kr.run_hidden

            def redirect_kicad_cli(cmd, *a, **kw):
                if cmd and cmd[0] == "kicad-cli":
                    cmd = [py, fake_cli_py] + list(cmd[1:])
                return real_run_hidden(cmd, *a, **kw)

            with mock.patch.object(bh, "run_hidden", side_effect=redirect_kicad_cli), \
                    mock.patch.object(kr, "run_hidden", side_effect=redirect_kicad_cli):
                self.assertEqual(bh.kicad_version(), "10.0.8")
                res = kr.drc(os.path.join(d, "ok.kicad_pcb"))
                self.assertEqual((res["violations"], res["unconnected"]), (0, 0))
                with self.assertRaisesRegex(SystemExit, "drc-bad-board"):
                    kr.drc(os.path.join(d, "bad.kicad_pcb"))

        # 7. check_release_zip.run_binary (default runner)
        with tempfile.TemporaryDirectory() as d:
            zp = os.path.join(d, "test.zip")
            with zipfile.ZipFile(zp, "w") as zf:
                zf.writestr("ver.cmd", "@echo hyperroute 0.1.0\r\n")
            with zipfile.ZipFile(zp) as zf:
                out, problem = cz.run_binary(zf, "ver.cmd")
            self.assertIsNone(problem)
            self.assertEqual(out.strip(), "hyperroute 0.1.0")

        # 8. ipc_headless_check.run_action
        with tempfile.TemporaryDirectory() as d:
            fake_plugin = os.path.join(d, "plugin")
            out_dir = os.path.join(d, "out")
            os.makedirs(fake_plugin)
            os.makedirs(out_dir)
            with open(os.path.join(fake_plugin, "act.py"), "w", encoding="utf-8") as f:
                f.write("import sys; print('act-out'); print('act-err', file=sys.stderr); sys.exit(2)\n")
            with mock.patch.object(hc, "PLUGIN", fake_plugin):
                code, _, text = hc.run_action("act", "ipc:///sock", "router", py, out_dir)
            self.assertEqual(code, 2)
            self.assertIn("act-out", text)
            self.assertIn("act-err", text)

        # 9. tscircuit_bridge.route (default runner=run_hidden, unredirected!)
        with tempfile.TemporaryDirectory() as d:
            dsn_path = os.path.join(d, "b.dsn")
            ses_path = os.path.join(d, "b.ses")
            with open(dsn_path, "w", encoding="utf-8") as f:
                f.write(
                    "(pcb b (resolution um 10) (unit um) "
                    "(structure (layer F.Cu) (boundary (rect pcb 0 0 5000 5000)) (via V)) "
                    "(placement (component C (place U1 1000 1000 front 0) (place U2 3000 1000 front 0))) "
                    "(library (image C (pin P 1 0 0)) (padstack P (shape (circle F.Cu 400))) "
                    "(padstack V (shape (circle F.Cu 600)))) "
                    "(network (net A (pins U1-1 U2-1))))\n"
                )
            fake_node_py = os.path.join(d, "fake_node.py")
            with open(fake_node_py, "w", encoding="utf-8") as f:
                f.write(
                    "import json, sys\n"
                    "print('node-stdout-line')\n"
                    "print('node-stderr-line', file=sys.stderr)\n"
                    "json.dump({'solved': True, 'failed': False, 'traces': []}, open(sys.argv[4], 'w'))\n"
                )
            fake_node_cmd = os.path.join(d, "fake_node.cmd")
            with open(fake_node_cmd, "w", encoding="ascii") as f:
                f.write(f'@"{py}" "{fake_node_py}" %*\r\n')
            out_buf, err_buf = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out_buf), contextlib.redirect_stderr(err_buf):
                rc = tb.route(dsn_path, ses_path, d, 5.0, node=fake_node_cmd)
            self.assertEqual(rc, 0)
            self.assertIn("node-stdout-line", out_buf.getvalue())
            self.assertIn("node-stderr-line", err_buf.getvalue())


if __name__ == "__main__":
    unittest.main()
