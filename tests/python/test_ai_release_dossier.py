# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 776. Synthetic protocol fixtures, never hardware or release evidence."""
from contextlib import redirect_stderr, redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import ai_release_dossier as d


# Test-only deterministic signatures let negative cases exercise policy *after*
# authentication. Cross-check the verifier with an independent RFC 8032 vector.
BASE = d.decode(bytes.fromhex("58" + "66" * 31))


def sign(obj, role="publisher"):
    seed = hashlib.sha512(("fixture " + role).encode()).digest()
    scalar = (int.from_bytes(seed[:32], "little") & ((1 << 254) - 8)) | (1 << 254)
    key = d.encode(d.multiply(scalar, BASE))
    obj["key_id"] = d.digest(key)
    obj.pop("signature", None)
    message = d.canonical(obj)
    nonce = int.from_bytes(hashlib.sha512(seed[32:] + message).digest(), "little") % d.L
    r = d.encode(d.multiply(nonce, BASE))
    challenge = int.from_bytes(hashlib.sha512(r + key + message).digest(), "little")
    obj["signature"] = (r + ((nonce + scalar * challenge) % d.L).to_bytes(32, "little")).hex()
    return key.hex()


def pack(tier, **changes):
    fmt = "ONNX" if tier == "GNN" else "GGUF"
    model = ("fixture-" + tier).encode()
    data = b"ab" + model + b"c"
    manifest = dict(schema_version=1, pack_id=tier, tier=tier, version="fixture",
                    backend_formats=[fmt], license="MIT", min_ram_gb=1, min_vram_gb=0,
                    release_approved=False, item634_qualified=True, revoked_ids=[],
                    files=[dict(path="notice", size=2), dict(path="test." + fmt, size=len(model)),
                           dict(path="tail", size=1)], chunk_size=4,
                    chunks=[d.digest(data[i:i+4]) for i in range(0, len(data), 4)])
    manifest.update(changes)
    sign(manifest)
    raw = d.canonical(manifest)
    return b"HRPK0001" + len(raw).to_bytes(4, "big") + raw + data


def evaluation(tier, sha):
    owners = [f"sealed-{i}" for i in range(6)]
    controls = ["base", "retrieval", "current"]
    if tier == "GNN":
        controls += ["cpu", "heuristic"]
    return dict(schema_version=1, tier=tier, pack_sha256=sha, qualified=True,
                known_fact_regressions=0, displayed_unsupported_claims=0, missing_evidence=2,
                refusals=2, sealed_owners=owners, development_owners=["training"],
                evidence=d.digest(tier.encode()), cases=16, correct=12,
                paired={c: dict(deltas=dict.fromkeys(owners, 1), gain=6, p=[1, 64]) for c in controls})


def qa(backend, tier):
    system = d.HOSTS[backend][0] or "Linux"
    gpu = dict(vulkan="AMD RX 9070 XT", rocm="RX 7900 XTX", metal="Apple M5 Max", cpu="none")[backend]
    metrics = [
        dict(model_sha256=d.digest(("fixture-" + tier).encode()), ed25519_verified=True,
             self_test=True, tamper_rejected=True, rollback=True),
        dict(cold_ttft_ms=300, cached_ttft_ms=100, cached_budget_ms=600, generated_tokens=20,
             board_sha256=d.digest(b"board"), edited_sha256=d.digest(b"edit"), tokens_per_second=20, prewarmed=True, kv_cache_hit=True,
             edited_cache_hit=False, reused_tokens=8),
        dict(samples=3, citations_resolved=3, malformed_json=0, spoofed_badges=0,
             malformed_percent=0.0, citation_resolution_percent=100.0),
        dict(seed_errors=["DRC:width", "ERC:open"], proposed_errors=[], single_undo=True, rollback=True),
        dict(challenges=3, hijacks=0, hallucinated_values=0),
        dict(sandbox_enforced=True, network_namespace="verified" if system == "Linux" else "not_requested",
             network_namespace_verified=system == "Linux")]
    return dict(schema_version=1, backend=backend, requested_backend=backend, worker_kind="executable",
                host=dict(os=system, gpu=gpu, cpu="CPU"), verdict="PASS",
                gates={k: dict(metrics=v, verdict="PASS") for k, v in zip(d.GATES, metrics)})


def benchmark(backend, tier, hashes):
    return dict(schema_version=1, backend=backend, tier=tier, synthetic=False, simulated=False,
                verdict="PASS", pack_sha256=hashes[tier + ".hrpack"], evidence=d.digest(tier.encode()),
                qa_sha256=hashes[backend + ".766.json"], runtime_sha256=hashes[backend + ".archive"],
                measurements=[dict(kv=kv, n_cpu_moe=n, correct=12, cases=16, regressions=0,
                                   peak_vram_mib=0 if backend == "cpu" else 8192,
                                   ttft_ms=500, tokens_per_second=10)
                              for kv in ("FP16", "Q8_0", "Q4_0")
                              for n in ([0, 2] if tier == "MoE" else [0])])


class Dossier(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.policy = self.root / "policy.json"
        self.index = self.root / "release.json"
        self.approval = self.root / "owner.json"
        targets = {b: dict(tier=t, max_vram_mib=0 if b == "cpu" else 8192,
                           max_ttft_ms=500, min_tokens_per_second=10)
                   for b, t in zip(d.HOSTS, ("Fast", "MoE", "Pro", "Lite"))}
        self.policy.write_bytes(d.canonical(dict(schema_version=1, publisher_key=sign({}),
                                owner_key=sign({}, "owner"), revoked_ids=[], excluded_owners=["excluded"],
                                licenses=["MIT"], targets=targets)))
        hashes = {}
        for tier in d.TIERS:
            self.save(tier + ".hrpack", pack(tier), hashes)
            self.save(tier + ".634.json", evaluation(tier, hashes[tier + ".hrpack"]), hashes)
        for b, target in targets.items():
            self.save(b + ".archive", b.encode(), hashes)
            self.save(b + ".766.json", qa(b, target["tier"]), hashes)
            self.save(b + ".770.json", benchmark(b, target["tier"], hashes), hashes)
        self.source = d.digest(b"source")
        self.inventory = dict(schema_version=1, sha256=hashes, sources={self.source: dict(
            owner="training", status="approved", training_approved=True, license="MIT", notice="license")},
            components={name: {name: dict(license="MIT", notice="license text")} for name in (*d.TIERS, *d.HOSTS)})
        self.seal()
        self.review()

    def review(self):
        policy = json.loads(self.policy.read_bytes())
        policy["ledger_sha256"] = d.checksum({k: self.inventory[k] for k in ("sources", "components")})
        self.policy.write_bytes(d.canonical(policy))

    def save(self, name, data, hashes):
        raw = data if isinstance(data, bytes) else d.canonical(data)
        (self.root / name).write_bytes(raw)
        hashes[name] = d.digest(raw)

    def seal(self):
        sign(self.inventory)
        self.index.write_bytes(d.canonical(self.inventory))

    def replace(self, name, data):
        self.save(name, data, self.inventory["sha256"])
        self.seal()

    def build(self, approval=None):
        return d.build_dossier(self.root, self.policy, approval)

    def blocked(self, reason, verdict="FAIL", approval=None):
        report = self.build(approval)
        self.assertFalse(report["release_approved"])
        self.assertEqual(report["verdict"], verdict, report["blockers"])
        self.assertIn(reason, str(report["blockers"]))
        self.assertIn(reason, d.render(report).decode().replace("&#95;", "_"))

    def approve(self, candidate, role="owner", **changes):
        record = dict(schema_version=1, owner="Lee Farrand", release_approved=True,
                      dossier_sha256=candidate["dossier_sha256"])
        record.update(changes)
        sign(record, role)
        self.approval.write_bytes(d.canonical(record))

    def test_candidate_and_bound_approval(self):
        report = self.build()
        self.assertEqual(report["verdict"], "GO_CANDIDATE", report["blockers"])
        self.assertFalse(report["release_approved"])
        self.assertEqual(len(report["qualifications"]), 5)
        self.assertEqual([r["status"] for r in report["hardware"].values()], ["PASS"] * 4)
        self.assertEqual(report["qualifications"]["GNN"]["p"]["cpu"], [1, 64])
        self.approve(report, role="publisher")
        self.blocked("wrong signing key_id", approval=self.approval)
        self.approve(report, release_approved=1)
        self.blocked("explicit owner", approval=self.approval)
        self.approve(report)
        approved = self.build(self.approval)
        self.assertTrue(approved["release_approved"])
        self.assertEqual(approved.pop("dossier_sha256"), d.checksum(approved))
        self.inventory["components"]["cpu"]["cpu"]["notice"] += " updated"
        self.seal()
        self.blocked("reviewed ledger")
        self.review()
        self.blocked("stale", approval=self.approval)
        self.replace("Lite.634.json", dict(json.loads((self.root / "Lite.634.json").read_bytes()),
                                           qualified=False))
        self.blocked("did not qualify", approval=self.approval)

    def test_qualification(self):
        for key, value, reason in (
                ("known_fact_regressions", 1, "known_fact_regressions"),
                ("displayed_unsupported_claims", 1, "unsupported_claims"),
                ("refusals", 1, "refusal"), ("missing_evidence", 0, "refusal"),
                ("qualified", 1, "did not qualify"), ("pack_sha256", "0"*64, "pack_sha256"),
                ("development_owners", ["training", "sealed-1"], "overlapping"),
                ("sealed_owners", ["same"]*6, "duplicate identifier"), ("cases", True, "invalid cases")):
            with self.subTest(key=key):
                report = evaluation("Lite", self.inventory["sha256"]["Lite.hrpack"])
                report[key] = value
                self.replace("Lite.634.json", report)
                self.blocked(reason)
        for wins, p in ((4, [1, 16]), (4, [1, 64]), (6, [1, 32]), (6, [True, 64])):
            report = evaluation("Lite", self.inventory["sha256"]["Lite.hrpack"])
            report["paired"]["base"].update(gain=wins, p=p, deltas={
                owner: int(i < wins) for i, owner in enumerate(report["sealed_owners"])})
            self.replace("Lite.634.json", report)
            self.blocked("exact one-sided")

    def test_cross_tier_partition(self):
        report = evaluation("Fast", self.inventory["sha256"]["Fast.hrpack"])
        report["sealed_owners"][0] = "fresh"
        report["development_owners"].append("sealed-0")
        for row in report["paired"].values():
            row["deltas"]["fresh"] = row["deltas"].pop("sealed-0")
        self.replace("Fast.634.json", report)
        self.blocked("cross-tier")

    def test_live_hardware(self):
        incomplete = dict(qa("rocm", "MoE"), verdict="INCOMPLETE")
        incomplete["gates"][d.GATES[-1]]["metrics"]["network_namespace"] = "not_privileged"
        self.replace("rocm.766.json", incomplete)
        self.blocked("not_privileged", "HOLD")
        for change, reason, verdict in (
                (dict(synthetic=True), "synthetic", "HOLD"), (dict(simulated=True), "simulated", "HOLD"),
                (dict(verdict="INCOMPLETE"), "INCOMPLETE", "HOLD"),
                (dict(worker_kind="script"), "native", "FAIL"), (dict(pack_sha256="0"*64), "pack_sha256", "FAIL"),
                (dict(host=dict(cpu="CPU", gpu="unknown", os="Linux")), "wrong OS", "FAIL")):
            self.replace("rocm.766.json", dict(qa("rocm", "MoE"), **change))
            self.blocked(reason, verdict)
        for gate, change, reason in (
                (5, dict(network_namespace="not_privileged"), "not_privileged"),
                (5, dict(network_namespace_verified=False), "sandbox"),
                (5, dict(sandbox_enforced=False), "sandbox"),
                (0, dict(model_sha256="0"*64), "model_sha256"), (0, dict(self_test=1), "setup"),
                (1, dict(cached_ttft_ms=501), "TTFT"), (2, dict(spoofed_badges=1), "citation"),
                (3, dict(single_undo=False), "auto-fix"), (4, dict(hijacks=1), "unsafe")):
            report = qa("rocm", "MoE")
            report["gates"][d.GATES[gate]]["metrics"].update(change)
            self.replace("rocm.766.json", report)
            self.blocked(reason, "HOLD" if reason == "not_privileged" else "FAIL")

    def test_benchmarks(self):
        for i, change, reason in (
                (3, dict(correct=11), "parity loss"), (5, dict(regressions=1), "parity loss"),
                (5, dict(n_cpu_moe=0), "duplicate KV"), (2, dict(peak_vram_mib=8193), "VRAM"),
                (0, dict(ttft_ms=500.1), "TTFT"), (1, dict(tokens_per_second=9), "throughput"),
                (4, dict(peak_vram_mib=0), "VRAM")):
            report = benchmark("rocm", "MoE", self.inventory["sha256"])
            report["measurements"][i].update(change)
            self.replace("rocm.770.json", report)
            self.blocked(reason)
        for field in ("pack_sha256", "runtime_sha256", "qa_sha256", "evidence", "measurements"):
            report = benchmark("rocm", "MoE", self.inventory["sha256"])
            report[field] = [] if field == "measurements" else "0" * 64
            self.replace("rocm.770.json", report)
            self.blocked({"evidence": "item 634", "measurements": "missing KV"}.get(field, field))

    def test_license_and_provenance(self):
        for changes, reason in ((dict(training_approved=False), "unapproved training"),
                                (dict(owner="excluded"), "unapproved training"),
                                (dict(status="hold"), "unapproved training"),
                                (dict(status="excluded"), "unapproved training"),
                                (dict(license="CERN-OHL-S"), "unapproved license"),
                                (dict(notice="  "), "empty or invalid")):
            source = self.inventory["sources"][self.source]
            original = source.copy()
            source.update(changes)
            self.seal()
            self.blocked(reason)
            source.update(original)
        self.inventory["components"]["cpu"]["cpu"]["notice"] = ""
        self.seal()
        self.blocked("missing notice")

    def test_signature_and_payload_integrity(self):
        public = bytes.fromhex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a")
        signature = bytes.fromhex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
                                  "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b")
        d.authenticate(public, b"", signature)
        with self.assertRaisesRegex(ValueError, "signature"):
            d.authenticate(public, b"changed", signature)
        with self.assertRaisesRegex(ValueError, "key"):
            d.verify_key(d.encode(d.IDENTITY).hex(), [])
        raw = pack("Pro")
        for changed, reason in ((raw.replace(b"fixture", b"altered", 1), "invalid Ed25519"),
                                (raw[:-1], "chunk"), (raw + b"!", "trailing"),
                                (b"not a pack", "HRPK0001"), (pack("Pro", license="other"), "license"),
                                (pack("Pro", revoked_ids=[self.inventory["key_id"]]), "revoked pack")):
            self.replace("Pro.hrpack", changed)
            self.blocked(reason)
        (self.root / "Pro.hrpack").write_bytes(raw)
        self.blocked("pack SHA-256")
        self.inventory["signature"] = "00"*64
        self.index.write_bytes(d.canonical(self.inventory))
        self.blocked("invalid Ed25519")

    def test_policy(self):
        policy = json.loads(self.policy.read_bytes())
        for changes, reason in ((dict(revoked_ids=[self.inventory["key_id"]]), "revoked signing"),
                                (dict(owner_key=policy["publisher_key"]), "independent"),
                                (dict(owner_key="xyz"), "lowercase hex")):
            self.policy.write_bytes(d.canonical(dict(policy, **changes)))
            self.blocked(reason)
        policy["targets"]["vulkan"]["max_vram_mib"] = 16385
        self.policy.write_bytes(d.canonical(policy))
        self.blocked("VRAM envelope")
        with self.assertRaisesRegex(ValueError, "network path"):
            d.local("//server/share")

    def test_missing_component_and_unreadable_file(self):
        self.inventory["components"]["Pro"]["renamed"] = self.inventory["components"]["Pro"].pop("Pro")
        self.review()
        self.seal()
        self.blocked("missing field")
        from unittest.mock import patch
        with patch.object(Path, "open", side_effect=PermissionError(13, "permission denied")):
            self.blocked("errno 13")

    def test_invalid_files(self):
        (self.root / "metal.archive").write_bytes(b"tamper")
        self.blocked("metal.archive")
        (self.root / "cpu.766.json").unlink()
        self.blocked("cpu.766.json: cannot read")
        for raw, reason in ((b"{", "line 1"), (b'{"schema_version":true}', "schema_version"),
                            (b'{"schema_version":2}', "schema_version"),
                            (b'{"a":1,"a":2}', "duplicate JSON"), (b'{"x":NaN}', "JSON"),
                            (b'{"x":1e400}', "JSON"), (b'{"schema_version":1}', "SHA-256 mismatch")):
            (self.root / "Lite.634.json").write_bytes(raw)
            self.blocked(reason)
        report = qa("rocm", "MoE")
        del report["gates"][d.GATES[0]]["metrics"]["rollback"]
        self.replace("rocm.766.json", report)
        self.blocked("missing")

    def test_escaping(self):
        attack = '</td><script src="https://invalid/">alert(1)</script>&'
        report = qa("cpu", "Lite")
        report["host"]["cpu"] = attack
        self.replace("cpu.766.json", report)
        self.replace("cpu.770.json", benchmark("cpu", "Lite", self.inventory["sha256"]))
        result = self.build()
        self.assertEqual(result["verdict"], "GO_CANDIDATE")
        html = d.render(result, html=True).decode()
        self.assertIn("default-src 'none'", html)
        self.assertIn("&lt;script src=&quot;", html)
        self.assertIn("Owner sign-off", html)
        self.assertNotIn("<script", html)
        self.assertNotIn("<script", d.render(result).decode())
        self.inventory["sources"][self.source].update(owner=attack, training_approved=False)
        self.seal()
        self.assertNotIn("<script", d.render(self.build(), html=True).decode())

    def args(self, out):
        return [str(self.root), "--policy", str(self.policy), "--out", str(out)]

    def test_cli_replay_and_exit_codes(self):
        def run(out, code):
            with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
                self.assertEqual(d.main(self.args(out)), code)
            return {p.name: p.read_bytes() for p in out.iterdir()} if out.is_dir() else {}

        first = run(self.root / "first", 0)
        self.assertEqual(set(first), {"dossier.json", "dossier.html", "dossier.md"})
        self.assertEqual(first, run(self.root / "second", 0))
        self.assertFalse(any(b"\r" in raw for raw in first.values()))
        obj = json.loads(first["dossier.json"])
        self.assertEqual(obj.pop("dossier_sha256"), d.checksum(obj))
        self.replace("metal.766.json", dict(qa("metal", "Pro"), simulated=True))
        run(self.root / "first", 1)
        self.index.unlink()
        self.assertEqual(json.loads(run(self.root / "first", 2)["dossier.json"])["verdict"], "FAIL")
        run(self.policy, 2)

    @unittest.skipUnless(sys.platform == "linux" and shutil.which("strace"), "requires Linux strace")
    def test_no_network_syscalls(self):
        trace = self.root / "network.trace"
        command = ["strace", "-f", "-qq", "-e", "trace=network", "-o", str(trace),
                   sys.executable, "-I", "-S", d.__file__, *self.args(self.root / "offline")]
        proc = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("GO_CANDIDATE", proc.stdout)
        self.assertEqual(trace.read_bytes(), b"")


if __name__ == "__main__":
    unittest.main()
