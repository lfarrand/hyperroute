# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Step 3 of local onboarding. Export text only, never modify client settings.

The health check uses the same isolated interpreter and read-only stdio command
as the exported blocks. Run it off the UI thread since discovery hashes the
selected project's regular files. No listener or loopback service is needed.
"""
import json
import math
import os
from pathlib import Path
import subprocess
import sys


_SERVER = Path(__file__).resolve().parents[2] / "tools" / "hyperroute_mcp_server.py"
_VERSION = "2025-11-25"
_PROBE = "list_tool_groups"
CLIENTS = ("claude_desktop", "vscode", "cursor", "codex", "stdio")


def local_path(value):
    """Reject URIs, UNC/device shares, environment substitutions and controls
    before any filesystem access, and check the resolved path again.
    """
    def check(name):
        normalized = name.replace("\\", "/")
        tail = normalized[2:] if os.name == "nt" and normalized[1:3] == ":/" else normalized
        if (not name.strip() or ":" in tail or "//" in normalized or "$" in name
                or "%" in name or not name.isprintable()):
            raise ValueError("Expected a local filesystem path")

    check(os.fspath(value))
    if not Path(value).is_absolute():
        raise ValueError("Use an absolute path")
    path = Path(value).resolve(strict=True)
    check(str(path))
    return path


def _command(project):
    root = local_path(project)
    server = local_path(_SERVER)
    python = local_path(sys.executable)
    if root == root.parent or not root.is_dir() or not server.is_file() or not python.is_file():
        raise ValueError("Missing local project, Python interpreter or MCP server")
    return [str(python), "-I", "-S", "-B", str(server), "--project", str(root),
            "--compact", "--read-only"]


def export_config(client, project):
    """Produce one complete JSON block or a Codex TOML table, without shell quoting."""
    if client not in CLIENTS:
        raise ValueError("Unknown stdio client")
    command, *args = _command(project)
    if client == "codex":
        # For printable strings, JSON basic strings are also TOML basic strings.
        return ("[mcp_servers.hyperroute]\ncommand = " + json.dumps(command, ensure_ascii=False)
                + "\nargs = " + json.dumps(args, ensure_ascii=False) + "\n")
    entry = dict(command=command, args=args)
    if client == "vscode":
        block = {"servers": {"hyperroute": dict(entry, type="stdio")}}
    elif client == "stdio":
        block = dict(entry, type="stdio")
    else:
        block = {"mcpServers": {"hyperroute": entry}}
    return json.dumps(block, ensure_ascii=False, sort_keys=True, indent=2) + "\n"


def discovery_budget(frame):
    """Count the entire UTF-8 tools/list reply excluding its newline delimiter."""
    size = len(frame)
    words = len(frame.split())
    estimate = max((size + 3) // 4, words)
    if not size or estimate >= 2000:
        raise ValueError("Compact discovery must use fewer than 2,000 estimated tokens")
    return dict(bytes=size, words=words, tokens=estimate)


def _unique(pairs):
    result = dict(pairs)
    if len(result) != len(pairs):
        raise ValueError("Duplicate MCP field")
    return result


def _result(line, number):
    reply = json.loads(line.decode("utf-8"), object_pairs_hook=_unique)
    if (not isinstance(reply, dict) or reply.keys() != {"jsonrpc", "id", "result"}
            or reply["jsonrpc"] != "2.0" or type(reply["id"]) is not int
            or reply["id"] != number or not isinstance(reply["result"], dict)):
        raise ValueError("Unexpected MCP response")
    return reply["result"]


def health_check(project, *, timeout=10):
    """Pipeline three fixed, read-only requests. EOF ends the local server.

    subprocess.run owns the pipes and waits for exit, including kill and reap
    on timeout. Never return project hashes or diagnostics to the wizard.
    """
    if not math.isfinite(timeout) or timeout <= 0:
        raise ValueError("Expected a positive timeout")
    requests = [
        dict(id=1, method="initialize", params=dict(
            protocolVersion=_VERSION, capabilities={},
            clientInfo=dict(name="hyperroute-onboarding", version="1"))),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/list"),
        dict(id=3, method="tools/call", params=dict(name=_PROBE, arguments={})),
    ]
    data = "".join(json.dumps(dict(req, jsonrpc="2.0")) + "\n" for req in requests)
    env = {k: os.environ[k] for k in ("SystemRoot", "WINDIR") if k in os.environ}
    proc = subprocess.run(_command(project), input=data.encode(), capture_output=True,
                          timeout=timeout, check=True, env=env, close_fds=True,
                          creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    lines = proc.stdout.split(b"\n")
    if len(lines) != 4 or lines[-1]:
        raise ValueError("Incomplete or extra MCP frames")
    hello, listing, probe = (_result(lines[i], i + 1) for i in range(3))
    if (hello.get("protocolVersion") != _VERSION
            or not isinstance(hello.get("serverInfo"), dict)
            or hello["serverInfo"].get("name") != "hyperroute"
            or not isinstance(hello.get("capabilities"), dict)
            or not isinstance(hello["capabilities"].get("tools"), dict)):
        raise ValueError("Invalid HyperRoute MCP handshake")
    budget = discovery_budget(lines[1])
    tools = listing.get("tools")
    if (not isinstance(tools, list) or "nextCursor" in listing
            or not all(isinstance(t, dict) and isinstance(t.get("name"), str)
                       and t["name"] and isinstance(t.get("inputSchema"), dict)
                       and t["inputSchema"].get("type") == "object" for t in tools)):
        raise ValueError("Malformed compact tool manifest")
    catalog = {t["name"]: t for t in tools}
    hints = catalog.get(_PROBE, {}).get("annotations")
    if (len(catalog) != len(tools) or not isinstance(hints, dict)
            or hints.get("readOnlyHint") is not True or hints.get("openWorldHint") is not False):
        raise ValueError("Missing or unsafe discovery probe")
    result = probe.get("structuredContent")
    if (probe.get("isError") is not False or not isinstance(result, dict)
            or result.get("read_only") is not True or not isinstance(result.get("groups"), dict)
            or not result["groups"]):
        raise ValueError("Read-only MCP probe failed")
    return dict(transport="stdio", read_only=True, protocol=_VERSION, probe=_PROBE,
                tools=sorted(catalog), discovery=budget)


if __name__ == "__main__":
    # Return only the count. The wizard must never copy a diagnostic.
    print(health_check(sys.argv[1])["discovery"]["tokens"])
