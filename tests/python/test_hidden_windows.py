# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Windows tests for windowless subprocesses across tools/ and tools/hidden.py."""
import os
import subprocess
import sys
import tempfile
import unittest

TOOLS = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "tools"))
PY = os.path.join(os.path.dirname(sys.executable), "python.exe")
HIDDEN = os.path.join(TOOLS, "hidden.py")
PROBE = "import ctypes, sys; sys.exit(11 if ctypes.windll.kernel32.GetConsoleWindow() else 0)"


@unittest.skipUnless(os.name == "nt", "Windows console and process-tree checks")
class HiddenWindows(unittest.TestCase):
    def driver(self, script, *, env=None, cwd=None):
        # A detached parent reproduces the agent shell. A file cannot hold a
        # pipe open after timeout. The outer job also bounds calls without a
        # timeout argument (run_router and hidden.py).
        sys.path.insert(0, TOOLS)
        try:
            import kicad_roundtrip as kr
        finally:
            sys.path.pop(0)
        setup = f"import sys; sys.path.insert(0, {TOOLS!r}); import kicad_roundtrip as kr\n"
        setup += "import ctypes, subprocess, os; assert not ctypes.windll.kernel32.GetConsoleWindow()\n"
        launcher = ("import subprocess, sys; sys.exit(subprocess.call(sys.argv[1:], "
                    "creationflags=8, timeout=12, stdin=sys.stdin, stdout=sys.stdout, stderr=sys.stderr))")
        env = dict(os.environ if env is None else env, PYTHONOPTIMIZE="")
        with tempfile.TemporaryFile() as log:
            with kr.windows_job_process([PY, "-c", launcher, PY, "-c", setup + script],
                                        stdin=subprocess.DEVNULL, stdout=log, stderr=log, env=env, cwd=cwd) as (p, kill):
                try:
                    rc = p.wait(timeout=15)
                finally:
                    kill()
            log.seek(0)
            output = log.read()
        self.assertEqual(rc, 0, output)
        return output

    def test_console_handle_from_detached_parent(self):
        child = [PY, "-c", PROBE]
        launcher = [PY, "-c", f"import subprocess, sys; sys.exit(subprocess.call({child!r}, timeout=5))"]
        cases = [
            f"assert kr.run_tree({child!r}, timeout=5)[0] == 0",
            f"assert kr.run_router({child!r})[0] == 0",
            f"import ab_bench; assert ab_bench.run_process({child!r}, timeout=5)[0] == 0",
            f"kr.run_hidden({child!r}, check=True, timeout=5)",
            f"kr.run_hidden({child!r}, capture_output=True, check=True, timeout=5)",
            f"import hidden; assert hidden.main({launcher!r}) == 0",
        ]
        for script in cases:
            with self.subTest(script=script):
                self.driver(script)

    def test_full_pipes_input_tail_encoding_and_status(self):
        # Both outputs exceed a pipe buffer before the child reads stdin.
        code = ("import os, sys; a=b'a'*200000; os.write(2,a+b'\\xff'); "
                "os.write(1,a+b'\\xf1'); assert sys.stdin.read()=='z'*200000; sys.exit(7)")
        args = [PY, "-c", code]
        tail = self.driver(
            "try:\n"
            f" kr.run_hidden({args!r}, input='z'*200000, encoding='latin1', "
            "stdout=subprocess.PIPE, check=True, timeout=5)\n"
            "except subprocess.CalledProcessError as e:\n"
            " assert (e.returncode, e.stdout, e.stderr) == (7, 'a'*200000+'ñ', None)\n"
            "else: raise AssertionError('lost exit status')"
        )
        self.assertEqual(tail, b"a" * 200000 + b"\xff")

    def test_timeout_after_launcher_exit_keeps_partial_capture(self):
        # An unnamed event will never signal. The outer deadline bounds failures.
        block = "import threading; threading.Event().wait(30)"
        launcher = ("import os, subprocess, sys; "
                    f"subprocess.Popen([sys.executable,'-c',{block!r}], stdout=sys.stdout); os.write(1,b'tail')")
        self.driver(
            "try:\n"
            f" kr.run_hidden({[PY, '-c', launcher]!r}, capture_output=True, text=True, timeout=1)\n"
            "except subprocess.TimeoutExpired as e: assert e.output == b'tail', e.output\n"
            "else: raise AssertionError('lost timeout')"
        )

    def test_forwarded_pipe_held_by_grandchild(self):
        block = "import threading; threading.Event().wait(30)"
        launcher = ("import subprocess, sys; "
                    f"subprocess.Popen([sys.executable, '-c', {block!r}], stdout=sys.stdout, stderr=sys.stderr); "
                    "print('tail')")
        args = [PY, "-c", launcher]
        self.assertEqual(self.driver(f"kr.run_hidden({args!r}, check=True)").strip(), b"tail")

    def test_shared_output_and_error_keep_write_order(self):
        code = "import os; os.write(1,b'first'); os.write(2,b'second'); os.write(1,b'last')"
        self.assertEqual(self.driver(f"sys.stderr=sys.stdout; kr.run_hidden({[PY, '-c', code]!r}, timeout=5)"),
                         b"firstsecondlast")

    def test_timeout_with_blocked_stdin(self):
        child = [PY, "-c", "import threading; threading.Event().wait(30)"]
        self.driver("try:\n"
                    f" kr.run_hidden({child!r}, input=b'x'*1000000, timeout=1)\n"
                    "except subprocess.TimeoutExpired: pass\n"
                    "else: raise AssertionError('lost timeout')")

    def test_wrapper_arguments_working_directory_and_environment(self):
        with tempfile.TemporaryDirectory() as d:
            env = dict(os.environ, HR_TEST="value", PATH=d + os.pathsep + os.environ["PATH"])
            args = ["a b", 'q"uote', "", "end\\"]
            code = f"import os, sys; assert sys.argv[1:] == {args!r}; assert os.getenv('HR_TEST') == 'value'"
            self.driver(f"import hidden; assert hidden.main({[PY, '-c', code, *args]!r}) == 0", env=env)
            code += f"; assert os.path.samefile(os.getcwd(), {d!r})"
            # Pass cwd and env to the API under test.
            self.driver(f"kr.run_hidden({[PY, '-c', code, *args]!r}, env=dict(os.environ, HR_TEST='value'), "
                        f"cwd={d!r}, check=True, timeout=5)")
            for suffix in (".bat", ".cmd"):
                path = os.path.join(d, "script" + suffix)
                with open(path, "w", encoding="ascii") as f:
                    f.write('@echo %~1\n@exit /b 8\n')
                script = "import hidden; assert hidden.main(['script', 'two words']) == 8"
                self.assertEqual(self.driver(script, cwd=d, env=env).strip(), b"two words")
                self.driver("import hidden; assert hidden.main(['script', 'a&b']) == 64", cwd=d, env=env)
                os.remove(path)


if __name__ == "__main__":
    unittest.main()
