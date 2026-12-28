#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline zero-network verification and CLI inspection checks for EasyEDA Standard (Plan item 493)."""
import importlib.util
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIXTURE = ROOT / "tests" / "fixtures" / "easyeda" / "easyeda_std_review.json"
MANIFEST = ROOT / "tests" / "fixtures" / "easyeda" / "easyeda_std_review.manifest.json"
OFFLINE_SCRIPT = ROOT / ".github" / "scripts" / "offline.py"


def load_offline_module():
    spec = importlib.util.spec_from_file_location("hr_offline_item493", OFFLINE_SCRIPT)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def build_preload_tracer(out_dir: Path):
    """Compile a minimal Linux LD_PRELOAD interposer that counts and blocks AF_INET/AF_INET6 calls."""
    cc = shutil.which("gcc") or shutil.which("gcc-13") or shutil.which("clang") or shutil.which("cc")
    if not cc or not sys.platform.startswith("linux"):
        return None
    src = out_dir / "net_trace.c"
    so = out_dir / "libnet_trace.so"
    src.write_text(
        r"""#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/types.h>

static void log_event(const char* what) {
    const char* path = getenv("KR_NET_TRACE_LOG");
    if (!path || !*path) return;
    FILE* f = fopen(path, "a");
    if (f) {
        fprintf(f, "%s\n", what);
        fclose(f);
    }
}

int socket(int domain, int type, int protocol) {
    static int (*real_socket)(int, int, int) = NULL;
    if (!real_socket) real_socket = dlsym(RTLD_NEXT, "socket");
    if (domain == AF_INET || domain == AF_INET6) {
        log_event("socket:AF_INET");
    }
    return real_socket(domain, type, protocol);
}

int connect(int fd, const struct sockaddr* addr, socklen_t len) {
    static int (*real_connect)(int, const struct sockaddr*, socklen_t) = NULL;
    if (!real_connect) real_connect = dlsym(RTLD_NEXT, "connect");
    if (addr && (addr->sa_family == AF_INET || addr->sa_family == AF_INET6)) {
        log_event("connect:AF_INET");
        errno = EACCES;
        return -1;
    }
    return real_connect(fd, addr, len);
}

int getaddrinfo(const char* node, const char* service, const struct addrinfo* hints, struct addrinfo** res) {
    static int (*real_gai)(const char*, const char*, const struct addrinfo*, struct addrinfo**) = NULL;
    if (!real_gai) real_gai = dlsym(RTLD_NEXT, "getaddrinfo");
    log_event("getaddrinfo");
    return EAI_FAIL;
}
""",
        encoding="utf-8",
    )
    proc = subprocess.run([cc, "-shared", "-fPIC", "-O2", str(src), "-o", str(so), "-ldl"],
                          capture_output=True, text=True)
    return so if proc.returncode == 0 else None


class EasyEdaOfflineTests(unittest.TestCase):
    def test_reader_sources_contain_no_network_headers_or_process_spawns(self):
        forbidden = (
            "sys/socket.h",
            "winsock",
            "netdb.h",
            "curl/",
            "winhttp",
            "wininet",
            "popen(",
            "system(",
        )
        for rel in ("include/kr/easyeda_reader.hpp", "src/easyeda_reader.cpp"):
            text = (ROOT / rel).read_text(encoding="utf-8")
            for tok in forbidden:
                self.assertNotIn(tok, text, f"{rel} must not reference {tok}")

    def test_cli_cross_format_report_and_inspection_only_refusal(self):
        router = os.environ.get("KR_ROUTER")
        if not router or not Path(router).is_file():
            self.skipTest("KR_ROUTER binary not set")
        manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory() as tmp:
            rep_path = Path(tmp) / "easyeda_report.json"
            ses_path = Path(tmp) / "should_not_exist.ses"

            # Inspection without --output succeeds and reports exact losses.
            proc = subprocess.run(
                [router, "--input", str(FIXTURE), "--cross-format-report", str(rep_path)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr)
            rep = json.loads(rep_path.read_text(encoding="utf-8"))
            self.assertEqual(rep["format"], "easyeda_std")
            self.assertTrue(rep["operation_allowed"]["inspect"])
            self.assertFalse(rep["operation_allowed"]["route"])
            self.assertFalse(rep["routing"]["routed"])
            self.assertEqual(rep["ses_eligibility"]["refusal_code"], "ses.inspection_only")
            self.assertEqual(rep["counts"]["components"], len(manifest["components"]))
            self.assertEqual(rep["counts"]["pads"], len(manifest["pads"]))
            loss_cats = {item["category"] for item in rep["expected_losses"]}
            self.assertIn("unknown_shapes", loss_cats)
            self.assertIn("unresolved_parts", loss_cats)
            self.assertIn("rules", loss_cats)

            # Requesting --output on an incomplete EasyEDA board must fail and write no .ses.
            proc_out = subprocess.run(
                [router, "--input", str(FIXTURE), "--cross-format-report", str(rep_path),
                 "--output", str(ses_path)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(proc_out.returncode, 0)
            self.assertIn("ses.inspection_only", proc_out.stderr)
            self.assertFalse(ses_path.exists())

    def test_zero_network_attempts_traced_on_linux(self):
        if not sys.platform.startswith("linux"):
            self.skipTest("Syscall/LD_PRELOAD network trace check runs on Linux")
        router = os.environ.get("KR_ROUTER")
        kr_tests = os.environ.get("KR_TESTS")
        if not router or not kr_tests:
            self.skipTest("KR_ROUTER and KR_TESTS must be set")

        strace = shutil.which("strace")
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            rep_path = tmp_dir / "trace_report.json"

            if strace:
                offline = load_offline_module()
                # Positive control: confirm strace catches an attempted connection.
                with socket.socket() as srv:
                    srv.bind(("127.0.0.1", 0))
                    srv.listen()
                    port = srv.getsockname()[1]
                    probe = f"import socket; socket.create_connection(('127.0.0.1', {port})).close()"
                    with self.assertRaises(offline.NetworkUse):
                        offline.checked([sys.executable, "-c", probe])
                # EasyEDA C++ suite and CLI run must produce zero IP network syscalls.
                offline.checked([kr_tests, "[easyeda]"])
                offline.checked([router, "--input", str(FIXTURE), "--cross-format-report", str(rep_path)])
                self.assertTrue(rep_path.is_file())
                return

            # Fallback on Linux hosts without strace (e.g. minimal WSL): LD_PRELOAD + optional unshare --net.
            preload_so = build_preload_tracer(tmp_dir)
            self.assertIsNotNone(preload_so, "Could not compile LD_PRELOAD network tracer on Linux")
            trace_log = tmp_dir / "net_attempts.log"

            def run_traced(cmd):
                if trace_log.exists():
                    trace_log.unlink()
                env = os.environ.copy()
                env["LD_PRELOAD"] = str(preload_so)
                env["KR_NET_TRACE_LOG"] = str(trace_log)
                return subprocess.run(cmd, env=env, capture_output=True, text=True, check=False)

            # Negative control: confirm tracer catches a real connect() attempt.
            ctrl = run_traced([sys.executable, "-c",
                               "import socket\n"
                               "try:\n"
                               "  socket.create_connection(('127.0.0.1', 9), timeout=1)\n"
                               "except OSError:\n"
                               "  pass\n"])
            self.assertEqual(ctrl.returncode, 0, msg=ctrl.stderr)
            self.assertTrue(trace_log.exists(), "Tracer missed negative-control network call")
            self.assertGreater(len(trace_log.read_text(encoding="utf-8").splitlines()), 0)

            # Traced EasyEDA C++ tests: zero network attempts!
            t_proc = run_traced([kr_tests, "[easyeda]"])
            self.assertEqual(t_proc.returncode, 0, msg=t_proc.stdout + t_proc.stderr)
            logged = trace_log.read_text(encoding="utf-8").splitlines() if trace_log.exists() else []
            self.assertEqual(logged, [], f"Unexpected network attempts in kr_tests [easyeda]: {logged}")

            # Traced CLI cross-format inspection of fixture containing remote URL: zero network attempts!
            c_proc = run_traced([router, "--input", str(FIXTURE), "--cross-format-report", str(rep_path)])
            self.assertEqual(c_proc.returncode, 0, msg=c_proc.stderr)
            logged_cli = trace_log.read_text(encoding="utf-8").splitlines() if trace_log.exists() else []
            self.assertEqual(logged_cli, [], f"Unexpected network attempts in CLI EasyEDA load: {logged_cli}")
            self.assertTrue(rep_path.is_file())


if __name__ == "__main__":
    unittest.main()
