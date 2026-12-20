"""Run the pinned historical diagnostic on an isolated worker. Requires a new output folder."""
import argparse
import hashlib
import json
import subprocess
from pathlib import Path

import kicad_roundtrip as kr


def file_digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def capture(source, binary, out):
    out.mkdir(parents=True, exist_ok=False)
    board, dsn = kr.prepare(str(source), str(out))
    manifest = {"board": source.stem, "source_sha256": file_digest(source), "dsn_sha256": file_digest(Path(dsn)),
                "rules_sha256": {}, "kicad_package": subprocess.check_output(
                    ["dpkg-query", "-W", "-f=${Version}", "kicad-demos"], text=True)}
    for ext in (".kicad_pro", ".kicad_dru"):
        source_rule, copied_rule = source.with_suffix(ext), Path(board).with_suffix(ext)
        expected = file_digest(source_rule) if source_rule.exists() else None
        if (file_digest(copied_rule) if copied_rule.exists() else None) != expected:
            raise ValueError(f"prepared {ext} differs from the installed demo")
        manifest["rules_sha256"][ext] = expected
    (out / "input-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    _, cmd = kr.router_command(str(binary), dsn, str(out / (source.stem + ".ses")),
                               str(out / (source.stem + ".route.json")), kr.project_rules(str(source)),
                               ["--explain-unrouted"])
    code = subprocess.run(cmd, timeout=1800).returncode
    if code not in (0, 2):
        raise RuntimeError(f"historical router exited {code}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "binary", "out"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    capture(args.source, args.binary, args.out)
