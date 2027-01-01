# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run from the repository root in a new Linux network namespace."""
import os
import re
import socket
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


KICAD_LOOPBACK_PORTS = (4242, 4243)
EDITOR_TEST = "LiveKiCadRoutePreviewTest.test_editor_preview_cancel_discard_apply_and_undo"


class PreviewWithoutEditor(unittest.TestLoader):
    """Keep the default network rules for every preview except the real editor test."""

    def getTestCaseNames(self, testCaseClass):
        return [name for name in super().getTestCaseNames(testCaseClass)
                if f"{testCaseClass.__name__}.{name}" != EDITOR_TEST]


class NetworkUse(RuntimeError):
    """A traced process tried to use an IP address."""


def address_allowed(address, *, viewer=False, loopback_ports=()):
    """Allow only loopback addresses that the live viewer or KiCad pcbnew requires."""
    if 'sin_addr=inet_addr("127.0.0.1")' not in address:
        return False
    if viewer:
        return True
    return any(f"sin_port=htons({port})" in address for port in loopback_ports)


def check_trace(lines, *, viewer=False, loopback_ports=()):
    """Fail if any traced line records an unexpected IPv4 or IPv6 address."""
    for line in lines:
        # A sendmmsg call can have more than one destination.
        for address in re.findall(r"sa_family=AF_INET6?\b[^}]*", line):
            if address_allowed(address, viewer=viewer, loopback_ports=loopback_ports):
                continue
            raise NetworkUse(line.strip())


def checked(command, *, viewer=False, loopback_ports=(), no_sockets=False):
    """Trace descendants too. A failed call is evidence even if the program ignores it."""
    print("Offline:", *command, flush=True)
    with tempfile.TemporaryDirectory() as folder:
        trace = Path(folder) / "calls"
        events = "connect,bind,sendto,sendmsg,sendmmsg" + (",socket" if no_sockets else "")
        done = subprocess.run(["strace", "-f", "-qq", "--seccomp-bpf", "-v", "-s", "0",
                               "-e", "trace=" + events, "-o", trace,
                               "--", *command])
        with trace.open(errors="replace") as calls:
            for line in calls:
                if no_sockets and re.search(r"socket\(AF_INET6?\b", line):
                    raise NetworkUse(line.strip())
                check_trace([line], viewer=viewer, loopback_ports=loopback_ports)
        done.check_returncode()


def check_previews():
    # Import the preview suite inside the trace. Only the editor starts pcbnew.
    checked([sys.executable, __file__, "--preview-without-editor"])
    checked([sys.executable, "tests/python/test_route_preview.py", EDITOR_TEST],
            loopback_ports=(4242,))


def negative_control():
    # Only the grandchild connects. Its successful exit must not hide the call.
    with socket.socket() as server:
        server.bind(("127.0.0.1", 0))
        server.listen()
        port = server.getsockname()[1]
        client = f"import socket; socket.create_connection(('127.0.0.1', {port})).close()"
        try:
            checked([sys.executable, "-c", "import subprocess, sys; subprocess.run(sys.argv[1:], check=True)",
                     sys.executable, "-c", client])
        except NetworkUse as error:
            if "connect(" in str(error) and f"htons({port})" in str(error):
                print("Detected the child connection to the local fixture.", flush=True)
                return
            raise
        raise RuntimeError("The connection check missed the local fixture")


def check_plugin_suites():
    for suite in ("plugin", "ipc_plugin", "plugin_tabs", "pad_explain", "graphic_keepouts"):
        checked([sys.executable, f"tests/python/test_{suite}.py"])
    check_previews()


def main(build, host):
    if os.readlink("/proc/self/ns/net") == host or socket.if_nameindex() != [(1, "lo")]:
        raise RuntimeError("The tests need a private network namespace with loopback only")
    negative_control()
    checked([sys.executable, "tests/python/test_service_isolation.py", "OfflineServices"], no_sockets=True)
    checked([sys.executable, "tests/python/test_distributor_stock.py"], no_sockets=True)
    router = build / "hyperroute"
    tests = build / "tests" / "kr_tests"
    os.environ.update(KR_ROUTER=str(router), HYPERROUTE_BIN=str(router), KR_REQUIRE_LIVE="1")
    checked([tests, "[golden]"])
    checked([tests, "[msri]"], no_sockets=True)
    checked([tests, "[offline887]"], no_sockets=True)
    checked([tests, "[crate]"], no_sockets=True)
    checked([sys.executable, "tests/python/test_release_jobset.py"], no_sockets=True)
    checked([tests, "[live_view]"], viewer=True)
    checked([sys.executable, "tests/python/test_live_scene.py"], viewer=True)
    check_plugin_suites()
    with tempfile.TemporaryDirectory() as folder:
        checked([sys.executable, "tools/ipc_headless_check.py", "--router", router,
                 "--out", folder, "--json", Path(folder) / "result.json", "--max-seconds", "10",
                 "/usr/share/kicad/demos/pic_programmer/pic_programmer.kicad_pcb"],
                loopback_ports=KICAD_LOOPBACK_PORTS)
    checked([tests, "~[.]~[golden]~[live_view]"])


if __name__ == "__main__":
    if sys.argv[1:] == ["--preview-without-editor"]:
        sys.path.insert(0, str(Path("tests/python").resolve()))
        unittest.main(module="test_route_preview", argv=[sys.argv[0]], testLoader=PreviewWithoutEditor())
    else:
        main(Path(sys.argv[1]).resolve(), sys.argv[2])
