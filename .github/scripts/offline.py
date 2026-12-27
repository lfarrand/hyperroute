# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run from the repository root in a new Linux network namespace."""
import os
import re
import socket
import subprocess
import sys
import tempfile
from pathlib import Path


KICAD_LOOPBACK_PORTS = (4242, 4243)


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


def checked(command, *, viewer=False, loopback_ports=()):
    """Trace descendants too. A failed call is evidence even if the program ignores it."""
    print("Offline:", *command, flush=True)
    with tempfile.TemporaryDirectory() as folder:
        trace = Path(folder) / "calls"
        done = subprocess.run(["strace", "-f", "-qq", "--seccomp-bpf", "-v", "-s", "0",
                               "-e", "trace=connect,bind,sendto,sendmsg,sendmmsg", "-o", trace,
                               "--", *command])
        with trace.open(errors="replace") as calls:
            check_trace(calls, viewer=viewer, loopback_ports=loopback_ports)
        done.check_returncode()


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
    for suite in ("plugin", "ipc_plugin", "plugin_tabs", "route_preview", "pad_explain", "graphic_keepouts"):
        # Only the route preview test starts the editor for an undo replay.
        ports = (4242,) if suite == "route_preview" else ()
        checked([sys.executable, f"tests/python/test_{suite}.py"], loopback_ports=ports)


def main(build, host):
    if os.readlink("/proc/self/ns/net") == host or socket.if_nameindex() != [(1, "lo")]:
        raise RuntimeError("The tests need a private network namespace with loopback only")
    negative_control()
    router = build / "hyperroute"
    tests = build / "tests" / "kr_tests"
    os.environ.update(KR_ROUTER=str(router), HYPERROUTE_BIN=str(router), KR_REQUIRE_LIVE="1")
    checked([tests, "[golden]"])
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
    main(Path(sys.argv[1]).resolve(), sys.argv[2])
