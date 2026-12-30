# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""End-to-end wire, discovery, local engine and project boundary checks for item 785."""
import hashlib
import io
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "tests" / "fixtures"
sys.path.insert(0, str(ROOT / "tools"))
import hyperroute_mcp_server as mcp

SCRIPT = Path(mcp.__file__)
BOARD = "test.kicad_pcb"


@pytest.fixture
def project(tmp_path):
    return shutil.copytree(FIXTURES / "release_jobset", tmp_path / "board")


def request(method, params=None, ident=1):
    message = dict(jsonrpc="2.0", method=method)
    if ident is not None:
        message["id"] = ident
    if params is not None:
        message["params"] = params
    return mcp.canonical(message).encode() + b"\n"


def call(name, /, **args):
    return request("tools/call", dict(name=name, arguments=args))


def wire(project, data, *flags):
    output = io.BytesIO()
    mcp.main(["--project", str(project), *flags], io.BytesIO(data), output)
    return output.getvalue()


def body(project, name, /, **args):
    packet = json.loads(wire(project, call(name, **args)))["result"]
    assert not packet["isError"], packet
    assert packet["content"] == [dict(type="text", text=mcp.canonical(packet["structuredContent"]))]
    return packet["structuredContent"]


def frame(data):
    return f"Content-Length: {len(data)}\r\nContent-Type: application/json\r\n\r\n".encode() + data


def test_mixed_transport_and_utf8_lengths(project):
    init = request("initialize", dict(protocolVersion="2025-06-18", clientInfo={"name": "µ"}, capabilities={}), "λ")
    notice = request("notifications/initialized", {}, None)
    data = b"\n" + frame(init) + frame(notice) + request("ping", ident=0) + request("initialize", {"protocolVersion": "future"})
    raw = wire(project, data, "--compact", "--read-only")
    header, rest = raw.split(b"\r\n\r\n", 1)
    length = int(header.removeprefix(b"Content-Length: "))
    packet = json.loads(rest[:length])
    assert packet["id"] == "λ" and packet["jsonrpc"] == "2.0"
    assert packet["result"]["protocolVersion"] == "2025-06-18"
    assert packet["result"]["serverInfo"]["name"] == "hyperroute"
    assert packet["result"]["capabilities"] == {"tools": {}, "resources": {}}
    ping, fallback = map(json.loads, rest[length:].splitlines())
    assert ping == dict(jsonrpc="2.0", id=0, result={})
    assert fallback["result"]["protocolVersion"] == mcp.VERSIONS[0]


@pytest.mark.parametrize("bad, code", [
    (b"garbage", -32700), (b"\xff", -32700), (b'{"id":0,"id":1}', -32700),
    (b'{"x":NaN}', -32700), (b'{"x":1e999}', -32700), (b'[]', -32600),
    (request("ping", ident=True), -32600), (request("no-such-method"), -32601),
    (request("initialize", {}), -32602), (request("ping", []), -32602),
    (request("tools/list", {"cursor": "bad"}), -32602), (request("tools/call", {}), -32602),
    (request("tools/call", dict(name="read_pcb", arguments=3)), -32602), (call("unknown"), -32602),
    (request("resources/read"), -32602), (request("resources/read", dict(uri="file:///etc/hosts")), -32002),
])
def test_protocol_errors_recover(project, bad, code):
    err, ping = map(json.loads, wire(project, bad + b"\n" + request("ping")).splitlines())
    assert err["error"]["code"] == code
    assert err["jsonrpc"] == "2.0" and "result" not in err
    assert ping["result"] == {}


@pytest.mark.parametrize("raw", [b"Content-Length: -1\r\n", b"Content-Length: 9000000\n",
                                 b"Content-Length: 10\n\n{}", b"Content-Length: 2\nContent-Length: 2\n",
                                 b"Content-Length: 2\n" + b"Content-Type: x\n" * 16])
def test_invalid_frame(project, raw):
    result = wire(project, raw)
    assert result.startswith(b"Content-Length: ")
    assert json.loads(result.split(b"\r\n\r\n")[1])["error"]["code"] == -32700


def test_message_limit_and_missing_project(project):
    assert json.loads(wire(project, b"x" * (mcp.MAX_FRAME + 1)))["error"]["code"] == -32700
    with pytest.raises(SystemExit):
        wire(project / BOARD, b"")
    with pytest.raises(SystemExit):
        wire(project, b"", "--allow-writes", "--read-only")


def test_catalog_wire_budget_and_schema_identity(project):
    compact, full = [wire(project, request("tools/list"), *flags).rstrip(b"\n")
                     for flags in ([], ["--full-tool-list"])]
    assert full == wire(project, request("tools/list"), "--full-catalog").rstrip(b"\n")
    assert compact == mcp.canonical(json.loads(compact)).encode()
    # Conservative engineering guard for this ASCII catalog. Count punctuation separately.
    estimate = max((len(compact) + 2) // 3, len(re.findall(rb"\w+|[^\w\s]", compact)))
    assert estimate < 2800 and len(compact) < 9500
    print("compact/full bytes", len(compact), len(full), "compact estimate", estimate)
    try:
        import tiktoken
    except ImportError:
        pass
    else:
        encoder = tiktoken.get_encoding("o200k_base")
        counts = [len(encoder.encode(x.decode())) for x in (compact, full)]
        print("o200k_base compact/full", counts)
        assert counts[0] < 3000 and counts[0] < counts[1]
    visible, eager = [{t["name"]: t for t in json.loads(x)["result"]["tools"]} for x in (compact, full)]
    assert visible.keys() == {"read_pcb", "read_schematic", "get_checks", "verify_claims",
                              "board_summary_md", "list_tool_groups", "describe_tool", "invoke_tool"}
    groups = body(project, "list_tool_groups")
    assert groups["read_only"] and set(sum(groups["groups"].values(), [])) == eager.keys()
    assert set(groups["write_tools"]) == {"route", "place", "easyeda_import", "enclosure_code_mode", "release_jobset"}
    assert {"query_design", "spice", "emc_audit", "rf_audit", "studio_render", "order_file_check",
            "multiboard_check", "verify_jobset", "easyeda_inspect"} <= eager.keys()
    for name, tool in eager.items():
        descriptor = body(project, "describe_tool", name=name)
        assert descriptor.pop("project_sha256")[BOARD]
        assert descriptor == tool
        assert tool["annotations"]["readOnlyHint"] == (name not in groups["write_tools"] and name != "invoke_tool")
        assert tool["inputSchema"]["additionalProperties"] is False
        if name in visible:
            assert tool == visible[name]


def test_live_queries_resources_and_hashes(project):
    digest = hashlib.sha256((project / BOARD).read_bytes()).hexdigest()
    (project / ".hidden").write_text("ignored")
    (project / "reports").mkdir()
    (project / "reports" / "drc.json").write_text('{"violations":[]}')
    read = body(project, "read_pcb", board=BOARD)
    assert read["counts"]["footprints"] == 1 and read["outline"]["width_mm"] == 10
    assert ".hidden" not in read["project_sha256"]
    assert read["project_sha256"][BOARD] == digest
    assert read["project_sha256"]["reports/drc.json"] == hashlib.sha256(b'{"violations":[]}').hexdigest()
    assert read == body(project, "invoke_tool", name="read_pcb", arguments={"board": BOARD})
    assert body(project, "get_checks", drc_file="reports/drc.json")["drc_ran"]
    claims = [dict(type="pcb_layer", layer="F.Cu"), dict(type="pcb_layer", layer="In2.Cu")]
    assert body(project, "verify_claims", claims=claims)["summary"] == dict(total=2, confirmed=1, refuted=1, unknown=0)
    query = body(project, "invoke_tool", name="query_design", arguments=dict(path=["kicad_pcb", "footprint"]))
    assert query["operation"] == "query_design"
    assert body(project, "studio_render")["svg"].startswith("<svg")
    resources = json.loads(wire(project, request("resources/list")))["result"]["resources"]
    assert len(resources) == 2
    for resource in resources:
        payload = request("resources/read", {"uri": resource["uri"]})
        content, = json.loads(wire(project, payload))["result"]["contents"]
        assert content["uri"] == resource["uri"]
        if content["mimeType"] == "application/json":
            assert json.loads(content["text"])["project_sha256"] == read["project_sha256"]
        else:
            assert content["text"] == body(project, "board_summary_md")["markdown"]
            assert digest in content["text"]
    (project / BOARD).write_bytes((project / BOARD).read_bytes() + b"\n")
    assert body(project, "read_pcb")["project_sha256"][BOARD] != digest


def test_schematic(project):
    result = body(project, "read_schematic")
    if shutil.which("kicad-cli"):
        assert result["components"][0]["ref"] == "R1"
    else:
        assert result["status"] == "unavailable"
    (project / "test.kicad_sch").unlink()
    assert body(project, "read_schematic")["refusal_code"] == "no_schematic"


@pytest.mark.parametrize("name, args", [
    ("read_pcb", {"limit": True}), ("get_checks", {"limit": 501}), ("read_pcb", {"ref": "R", "net": "N"}),
    ("read_pcb", {"other": "file"}), ("read_schematic", {"net": "b\x00c"}),
    ("verify_claims", {"claims": []}), ("verify_claims", {"claims": [dict(type="pcb_pad", unknown=True)]}),
    ("verify_claims", {"claims": [dict(type="pcb_via", tol_mm=-1)]}),
    ("invoke_tool", {"name": "invoke_tool"}), ("query_design", {"file": "../x", "path": ["pcb"]}),
    ("get_checks", {"drc_file": "../x.json"}), ("read_pcb", {"board": "/etc/hosts"}),
    ("read_pcb", {"board": "a/../" + BOARD}), ("read_pcb", {"board": "C:\\x"}),
    ("read_pcb", {"board": ".private"}), ("read_pcb", {"board": "no.kicad_pcb"}),
    ("easyeda_inspect", {"source": BOARD}), ("spice", {"deck": "folder//deck.cir"}),
])
def test_reject_arguments(project, name, args):
    result = mcp.Server(project).call(name, args)
    assert result["isError"] and result["structuredContent"]["error"]["code"] in {"invalid_path", "invalid_arguments"}
    assert result["structuredContent"]["project_sha256"][BOARD]


def test_unknown_and_read_only(project):
    server = mcp.Server(project)
    for name, args in [("unknown", {}), ("describe_tool", {"name": "unknown"}), ("invoke_tool", {"name": "unknown"})]:
        assert server.call(name, args)["structuredContent"]["error"]["code"] == "unknown_tool"
    for name in body(project, "list_tool_groups")["write_tools"]:
        for key, args in [(name, {}), ("invoke_tool", {"name": name})]:
            response = server.call(key, args)
            assert response["isError"] and response["structuredContent"]["error"]["code"] == "read_only_blocked"
    assert not wire(project, request("tools/call", dict(name="place"), None), "--allow-writes")


def test_implicit_companions_and_symlinks(project):
    outside = project.parent / "outside.json"
    outside.write_text('{"secret":42}')
    for name, target in [("test.audit.json", outside), ("external", project.parent)]:
        link = project / name
        link.symlink_to(target)
        reply = mcp.Server(project, writes=True).call("read_pcb", {})
        assert reply["structuredContent"]["error"]["code"] == "invalid_path"
        assert "secret" not in str(reply)
        link.unlink()
    (project / "test.kicad_sch").write_text('(kicad_sch (version 20241229) (sheet (property "Sheetfile" "../out.kicad_sch")))')
    assert mcp.Server(project).call("read_pcb", {})["structuredContent"]["error"]["code"] == "invalid_path"
    (project / BOARD).unlink()
    err = json.loads(wire(project, request("resources/read", dict(uri="hyperroute://project/board-summary"))))
    assert err["error"]["code"] == -32002


def test_server_process_no_network(project, tmp_path):
    if not sys.platform.startswith("linux") or not shutil.which("strace"):
        pytest.skip("Linux strace is required for the socket trace")
    trace = tmp_path / "network.log"
    data = [request("initialize", {"protocolVersion": "2025-11-25"}),
            request("notifications/initialized", {}, None), request("ping"), request("tools/list"),
            request("resources/list"), request("resources/read", dict(uri="hyperroute://project/board-summary")),
            call("list_tool_groups"), call("describe_tool", name="route"), call("read_pcb"),
            call("read_schematic"), call("get_checks"), call("board_summary_md"),
            call("verify_claims", claims=[dict(type="pcb_layer", layer="F.Cu")]),
            call("invoke_tool", name="studio_render"), call("route")]
    run = subprocess.run(["strace", "-qq", "-f", "-e", "trace=network", "-e", "signal=none", "-o", trace,
                          sys.executable, "-BS", SCRIPT, "--project", project],
                         input=b"".join(data), capture_output=True, timeout=90, check=True)
    replies = [json.loads(line) for line in run.stdout.splitlines()]
    assert len(replies) == len(data) - 1
    assert all(not reply["result"].get("isError") for reply in replies[:-1])
    assert replies[-1]["result"]["structuredContent"]["error"]["code"] == "read_only_blocked"
    # Some versions of strace include local copyfile's sendfile in the network group.
    assert not [line for line in trace.read_text().splitlines() if "sendfile(" not in line]


def test_output_boundary_and_failures(project, monkeypatch):
    server = mcp.Server(project, writes=True)
    monkeypatch.setenv("PATH", "")
    for output in ["../move.kicad_pcb", BOARD, "sub/file.kicad_pcb", "x.txt", "C:\\a.kicad_pcb"]:
        assert server.call("place", dict(output=output))["structuredContent"]["error"]["code"] == "invalid_path"
    args = dict(output="new.kicad_pcb")
    assert server.call("place", args)["structuredContent"]["error"]["code"] == "engine_unavailable"
    assert not (project / args["output"]).exists()
    (project / "stack.json").write_text('{"boards":{"board":{"pcb":"../other.kicad_pcb"}}}')
    result = server.call("multiboard_check", {"manifest": "stack.json"})
    assert result["structuredContent"]["error"]["code"] == "invalid_path"
    (project / "bad.json").write_text("{}")
    result = server.call("release_jobset", dict(jobset="bad.json", output="release"))
    assert result["structuredContent"]["error"]["code"] == "engine_failed"
    assert not (project / "release").exists()
    monkeypatch.setattr(mcp, "HERE", project)
    result = server.call("easyeda_import", dict(source="bad.json", output="converted"))
    assert result["structuredContent"]["error"]["code"] == "engine_unavailable"


def test_native_adapters_and_new_artifacts(project, monkeypatch):
    """Check argument mapping and publication even on hosts without a native build."""
    calls = []

    def engine(argv, **kwargs):
        assert kwargs["check"] and kwargs["stdin"] == subprocess.DEVNULL
        assert kwargs["cwd"] != project and "shell" not in kwargs
        calls.append(argv)
        output = Path(argv[-1])
        if "--out" in argv:
            output.mkdir()
            (output / "import_cleanup_report.json").write_bytes(b'{"review":true}')
        elif output.suffix == ".json":
            output.write_bytes(b'{"result":42}')
        else:
            output.write_bytes(b"artifact")

    monkeypatch.setattr(mcp.subprocess, "run", engine)
    monkeypatch.setattr(mcp.shutil, "which", lambda name: "/bin/" + name)
    monkeypatch.setattr(mcp, "HERE", project.parent)
    (project.parent / "easyeda_to_kicad.py").touch()
    for name in ("a.dsn", "a.cir", "a.json", "a.cad"):
        (project / name).touch()
    for name, args, option in [
            ("spice", dict(deck="a.cir"), "--spice"), ("rf_audit", {}, "--audit-json"),
            ("emc_audit", {}, "--emc-json"), ("easyeda_inspect", dict(source="a.json"), "--cross-format-report"),
            ("route", dict(dsn="a.dsn", output="a.ses"), "--input"),
            ("enclosure_code_mode", dict(script="a.cad", output="a.step"), "--script"),
            ("easyeda_import", dict(source="a.json", output="converted"), "--out"),
            ("place", dict(board=BOARD, output="placed.kicad_pcb"), "--place")]:
        packet = json.loads(wire(project, call("invoke_tool", name=name, arguments=args), "--allow-writes"))["result"]
        assert not packet["isError"], packet
        assert option in calls[-1]
        result = packet["structuredContent"]
        if name == "easyeda_import":
            assert result["report"]["review"] and (project / "converted" / "import_cleanup_report.json").exists()
        elif "output" in args:
            assert (project / args["output"]).read_bytes() == b"artifact"
            assert result["output_sha256"][args["output"]] == hashlib.sha256(b"artifact").hexdigest()
        else:
            assert result["result"] == 42


def test_release_verification_and_assembly(project, monkeypatch):
    import multiboard_check
    monkeypatch.setattr(mcp, "program", lambda name: name)
    (project / "package").mkdir()
    assert body(project, "order_file_check", package="package")["verdict"] == "fail"
    (project / "stack.json").write_text('{"boards":{}}')
    monkeypatch.setattr(multiboard_check, "check", lambda data, root, router, checker: dict(status="unassessed"))
    assert body(project, "multiboard_check", manifest="stack.json")["status"] == "unassessed"

    def release(file, output, *, verify_only):
        assert file.name == "kr_jobset.json"
        if not verify_only:
            output.mkdir()
            (output / "release.zip").write_bytes(b"release")
        return hashlib.sha256((output / "release.zip").read_bytes()).hexdigest()

    monkeypatch.setattr(mcp.jobset, "release", release)
    packet = mcp.Server(project, writes=True).call("release_jobset", dict(jobset="kr_jobset.json", output="out"))
    digest = packet["structuredContent"]["report"]["manifest_sha256"]
    assert body(project, "verify_jobset", jobset="kr_jobset.json", folder="out")["manifest_sha256"] == digest


@pytest.mark.parametrize("directory", [True, False])
def test_empty_artifacts_are_refused(tmp_path, directory):
    source = tmp_path / "empty"
    source.mkdir() if directory else source.touch()
    with pytest.raises(mcp.Refusal):
        mcp.publish(source, tmp_path / "out")
    assert not (tmp_path / "out").exists()


@pytest.mark.skipif(not shutil.which("hyperroute"), reason="No native build on PATH")
def test_live_native_engines(project):
    (project / "op.cir").write_text("V1 x 0 1\nR1 x 0 1000\n.op\n.probe x\n")
    source = "easyeda_std_review.json"
    shutil.copyfile(FIXTURES / "easyeda" / source, project / source)
    for name, args in [("spice", dict(deck="op.cir")), ("emc_audit", {}), ("rf_audit", {}),
                       ("easyeda_inspect", dict(source=source))]:
        result = body(project, name, **args)
        assert result == body(project, name, **args)
        assert "hr-mcp-" not in str(result)
    assert result["format"] == "easyeda_std"
    shutil.copyfile(FIXTURES / "cross_format" / "dsn" / "hr_crossfmt_4l.dsn", project / "board.dsn")
    response = mcp.Server(project, writes=True).call("route", dict(dsn="board.dsn", output="routed.ses"))
    assert not response["isError"] and (project / "routed.ses").stat().st_size > 0


def test_snapshot_and_export_refuse_links(project, tmp_path, monkeypatch):
    expected = mcp.snapshot(project)
    monkeypatch.delattr(mcp.os, "fwalk", raising=False)
    assert mcp.snapshot(project, tmp_path / "portable") == expected
    with pytest.raises(mcp.Refusal):
        mcp.snapshot(project, project / "recursive")
    linked = tmp_path / "link"
    linked.symlink_to(project / BOARD)
    with pytest.raises(mcp.Refusal):
        mcp.publish(linked, tmp_path / "bad")
    result = mcp.Server(project, writes=True).call("route", dict(dsn=BOARD, output="new.ses"))
    assert result["structuredContent"]["error"]["code"] == "invalid_path"


def test_snapshot_rejects_project_change(project, tmp_path, monkeypatch):
    original = mcp.os.walk

    def fail(path, onerror):
        return original(tmp_path / "missing", onerror=onerror)

    monkeypatch.delattr(mcp.os, "fwalk", raising=False)
    monkeypatch.setattr(mcp.os, "walk", fail)
    assert mcp.Server(project).call("read_pcb", {})["isError"]


@pytest.mark.skipif(not shutil.which("hyperroute"), reason="No native build on PATH")
def test_live_place_and_verified_jobset(project):
    server = mcp.Server(project, writes=True)
    result = server.call("place", dict(output="placed.kicad_pcb"))
    assert not result["isError"]
    assert body(project, "read_pcb", board="placed.kicad_pcb")["counts"]["footprints"] == 1
    if not shutil.which("kicad-cli") or subprocess.check_output(["kicad-cli", "version"]).strip() != b"10.0.9":
        pytest.skip("The release fixture requires KiCad 10.0.9")
    result = server.call("release_jobset", dict(jobset="kr_jobset.json", output="out"))
    assert not result["isError"], result
    digest = result["structuredContent"]["report"]["manifest_sha256"]
    assert body(project, "verify_jobset", jobset="kr_jobset.json", folder="out")["manifest_sha256"] == digest
    (project / "out" / "R-1" / "release.zip").write_bytes(b"changed")
    failed = server.call("verify_jobset", dict(jobset="kr_jobset.json", folder="out"))
    assert failed["isError"]


def test_digest_and_permission_stability_across_wire_modes(project):
    args = call("list_tool_groups")
    reply = json.loads(wire(project, args, "--full-tool-list", "--allow-writes"))
    assert reply["result"]["structuredContent"]["read_only"] is False
    raw = wire(project, frame(args), "--allow-writes")
    assert json.loads(raw.split(b"\r\n\r\n")[1]) == reply


def test_changed_inputs_block_publication(project, monkeypatch):
    def concurrent_edit(name, args, folder, output):
        output.write_bytes(b"old output")
        (project / BOARD).write_bytes(b"new revision")
        return {}

    monkeypatch.setattr(mcp, "execute", concurrent_edit)
    result = mcp.Server(project, writes=True).call("place", dict(output="new.kicad_pcb"))
    assert result["structuredContent"]["error"]["code"] == "stale_project"
    assert not (project / "new.kicad_pcb").exists()


if __name__ == "__main__":
    raise SystemExit(pytest.main([__file__]))
