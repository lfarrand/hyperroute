# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build a Local AI Release Readiness Dossier from offline evidence (item 776).

Supply an independently trusted policy and a directory containing release.json
and its artifacts. Only --signoff can record approval. Never installs a pack.
"""
import argparse
import hashlib
from html import escape
import json
from pathlib import Path
import re
import sys
import tempfile

TIERS = ("Lite", "Fast", "Pro", "MoE", "GNN")
HOSTS = {"vulkan": ("Windows", r"\bRX\s*9070\s*XT\b", 16384),
         "rocm": ("Linux", r"\bRX\s*7900\s*XTX\b", 24576),
         "metal": ("Darwin", r"\bApple M[1-9]\d*\b", None),
         "cpu": (None, None, 0)}
GATES = ("ColdStartSetup", "LatencyAndKvCache", "GbnfAndCitationIntegrity",
         "AutoFixZeroRegression", "InjectionAndAbstention", "ZeroNetworkIsolation")
FILES = {tier + ext for tier in TIERS for ext in (".hrpack", ".634.json")} | {
    backend + ext for backend in HOSTS for ext in (".766.json", ".770.json", ".archive")}
CHECKLIST = [
    "Match the trusted policy, keys, revocations and signed inventory to this release.",
    "Review all five sealed evaluations, source permissions and third-party notices.",
    "Confirm live device identities, sandbox proofs, parity and every performance budget.",
    "Require GO_CANDIDATE and no blockers. Sign the unsigned dossier SHA-256 as Lee Farrand.",
    "Rebuild with --signoff and verify release_approved before distribution.",
]
LIMIT = 16 << 20


class Hold(ValueError):
    """Live evidence must be collected again."""


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False).encode()


def unique(pairs):
    obj = {}
    for key, value in pairs:
        require(key not in obj, f"duplicate JSON key {key!r}")
        obj[key] = value
    return obj


def parse(raw):
    obj = json.loads(raw.decode("utf-8"), object_pairs_hook=unique)
    canonical(obj)  # Reject NaN, infinity and overflowing exponents.
    require(type(obj) is dict and type(obj.get("schema_version")) is int
            and obj["schema_version"] == 1, "expected schema_version 1")
    return obj


def fields(obj, names, optional=()):
    require(type(obj) is dict, "expected an object")
    keys = set(names.split() if isinstance(names, str) else names)
    missing, extra = keys - obj.keys(), obj.keys() - keys - set(optional)
    require(not missing and not extra, f"missing {sorted(missing)}, unexpected {sorted(extra)}")


def label(value):
    require(type(value) is str and value.strip(), "empty or invalid text")
    return value


def strings(values):
    require(type(values) is list, "expected a list")
    result = {label(v) for v in values}
    require(len(result) == len(values), "duplicate identifier")
    return result


def unhex(value, size=32):
    require(type(value) is str and re.fullmatch("[0-9a-f]{%d}" % (size * 2), value),
            f"expected {size} bytes of lowercase hex")
    return bytes.fromhex(value)


def count(value, name):
    require(type(value) is int and value >= 0, f"invalid {name}")
    return value


def positive(value, name):
    require(type(value) in (float, int) and value > 0, f"invalid {name}")
    return value


# RFC 8032, section 5.1.7. Verification only, on public data. Extended
# Edwards coordinates keep the scalar multiplications free of inversions.
P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, P - 2, P) % P
IDENTITY = (0, 1, 1, 0)


def add(a, b):
    x, y, z, t = a
    u, v, w, s = b
    m = (y - x) * (v - u) % P
    n = (y + x) * (v + u) % P
    c, d = 2 * D * t * s % P, 2 * z * w % P
    return ((n - m) * (d - c) % P, (d + c) * (n + m) % P,
            (d - c) * (d + c) % P, (n - m) * (n + m) % P)


def multiply(k, point):
    result = IDENTITY
    while k:
        if k & 1:
            result = add(result, point)
        point = add(point, point)
        k >>= 1
    return result


def encode(point):
    x, y, z, _ = point
    inv = pow(z, P - 2, P)
    return (y * inv % P | ((x * inv % P & 1) << 255)).to_bytes(32, "little")


def decode(raw):
    value = int.from_bytes(raw, "little")
    sign, y = value >> 255, value & (2**255 - 1)
    xx = (y*y - 1) * pow(D*y*y + 1, P - 2, P) % P
    x = pow(xx, (P + 3) // 8, P)
    if x*x % P != xx:
        x = x * pow(2, (P - 1) // 4, P) % P
    require(y < P and x*x % P == xx and (x or not sign), "invalid Ed25519 point")
    if x & 1 != sign:
        x = P - x
    return x, y, 1, x*y % P


def authenticate(key, message, signature):
    require(len(signature) == 64, "invalid signature size")
    s = int.from_bytes(signature[32:], "little")
    challenge = hashlib.sha512(signature[:32] + key + message).digest()
    k = int.from_bytes(challenge, "little") % L
    base = decode(bytes.fromhex("58" + "66" * 31))
    # Recover R from S*B - k*A. Comparing its encoding also checks canonical R.
    require(s < L and encode(add(multiply(s, base), multiply(L-k, decode(key)))) == signature[:32],
            "invalid Ed25519 signature")


def verify_key(value, revoked):
    key = unhex(value)
    require(digest(key) not in revoked, "revoked signing key")
    require(key != encode(IDENTITY) and encode(multiply(L, decode(key))) == encode(IDENTITY),
            "invalid Ed25519 key")
    return key


def verify_signature(obj, key):
    require(obj["key_id"] == digest(key), "wrong signing key_id")
    unsigned = {k: v for k, v in obj.items() if k != "signature"}
    authenticate(key, canonical(unsigned), unhex(obj["signature"], 64))


def owner_ids(values):
    owners = strings(values)
    require(all(v == v.strip().casefold() for v in owners), "use canonical lowercase owner IDs")
    return owners


def policy_keys(policy):
    fields(policy, "schema_version publisher_key owner_key revoked_ids licenses excluded_owners targets ledger_sha256")
    revoked = strings(policy["revoked_ids"])
    for value in revoked:
        unhex(value)
    publisher, owner = (verify_key(policy[name], revoked) for name in ("publisher_key", "owner_key"))
    require(publisher != owner, "independent owner key required")
    require(strings(policy["licenses"]), "empty license allowlist")
    unhex(policy["ledger_sha256"])
    owner_ids(policy["excluded_owners"])
    fields(policy["targets"], HOSTS)
    tiers = set()
    for backend, (_, _, maximum) in HOSTS.items():
        target = policy["targets"][backend]
        fields(target, "tier max_vram_mib max_ttft_ms min_tokens_per_second")
        tiers.add(label(target["tier"]))
        memory = count(target["max_vram_mib"], "max_vram_mib")
        require((backend == "cpu" and memory == 0) or
                (memory > 0 and (maximum is None or memory <= maximum)), f"{backend} VRAM envelope")
        for name in ("max_ttft_ms", "min_tokens_per_second"):
            positive(target[name], name)
    require(tiers == set(TIERS[:-1]), "targets must cover Lite, Fast, Pro and MoE")
    return publisher, owner


def verify_inventory(index, policy, publisher):
    fields(index, "schema_version key_id signature sha256 sources components")
    verify_signature(index, publisher)
    fields(index["sha256"], FILES)
    for value in index["sha256"].values():
        unhex(value)
    fields(index["components"], {*HOSTS, *TIERS})
    for name, entries in sorted(index["components"].items()):
        require(type(entries) is dict and entries, f"{name}: missing third-party notices")
        for component, row in sorted(entries.items()):
            fields(row, "license notice")
            require(label(component) and row["license"] in policy["licenses"]
                    and type(row["notice"]) is str and row["notice"].strip(),
                    f"{name}/{component}: unapproved license or missing notice")
    sources = index["sources"]
    require(type(sources) is dict and sources, "missing provenance")
    for source, row in sorted(sources.items()):
        unhex(source)
        fields(row, "owner status training_approved license notice")
        owner, = owner_ids([row["owner"]])
        require(owner not in policy["excluded_owners"] and row["status"] == "approved"
                and row["training_approved"] is True, f"unapproved training owner {owner!r}")
        require(row["license"] in policy["licenses"] and label(row["notice"]),
                f"{owner!r}: unapproved license {row['license']!r}")
    ledger = dict(sources=sources, components=index["components"])
    require(checksum(ledger) == policy["ledger_sha256"], "provenance or notices differ from reviewed ledger")


def verify_pack(stream, tier, publisher, index):
    """Verify HRPK0001 in one pass, including chunks crossing model boundaries."""
    header = stream.read(12)
    size = int.from_bytes(header[8:], "big")
    require(header[:8] == b"HRPK0001" and 0 < size <= LIMIT, "invalid HRPK0001 header")
    raw = stream.read(size)
    meta = parse(raw)
    require(len(raw) == size and canonical(meta) == raw, "noncanonical pack manifest")
    fields(meta, "schema_version key_id signature tier pack_id version backend_formats license "
           "min_ram_gb min_vram_gb release_approved item634_qualified revoked_ids files chunk_size chunks")
    verify_signature(meta, publisher)
    require(meta["key_id"] not in strings(meta["revoked_ids"]), "revoked pack key")
    fmt = "ONNX" if tier == "GNN" else "GGUF"
    require(meta["tier"] == tier and fmt in strings(meta["backend_formats"])
            and meta["item634_qualified"] is True and type(meta["release_approved"]) is bool,
            f"expected qualified {tier} {fmt} pack")
    require(index["components"][tier][label(meta["pack_id"])]["license"] == meta["license"],
            "pack license mismatch")
    label(meta["version"])
    for name in ("min_ram_gb", "min_vram_gb"):
        count(meta[name], name)
    total, spans, paths = 0, [], set()
    require(type(meta["files"]) is list, "invalid file table")
    for entry in meta["files"]:
        fields(entry, "path size")
        path = label(entry["path"])
        require(path not in paths, "duplicate file")
        paths.add(path)
        length = count(entry["size"], "file size")
        if path.lower().endswith("." + fmt.lower()):
            spans.append((total, total + length))
        total += length
    require(len(spans) == 1 and spans[0][1] > spans[0][0], f"expected one nonempty {fmt}")
    start, end = spans[0]
    step = count(meta["chunk_size"], "chunk_size")
    require(0 < step <= LIMIT and type(meta["chunks"]) is list
            and len(meta["chunks"]) == (total + step - 1) // step, "invalid chunk table")
    pack, model = hashlib.sha256(header + raw), hashlib.sha256()
    for i, expected in enumerate(meta["chunks"]):
        offset = i * step
        size = min(step, total - offset)
        data = stream.read(size)
        require(len(data) == size and digest(data) == expected, f"chunk {i} SHA-256 mismatch")
        pack.update(data)
        if offset < end and offset + size > start:
            model.update(data[max(start-offset, 0):end-offset])
    require(not stream.read(1), "trailing pack bytes")
    require(pack.hexdigest() == index["sha256"][tier + ".hrpack"], "pack SHA-256 mismatch")
    return model.hexdigest()


def qualify(report, tier, pack, training):
    fields(report, "schema_version tier pack_sha256 qualified known_fact_regressions "
           "displayed_unsupported_claims missing_evidence refusals sealed_owners "
           "development_owners paired evidence correct cases")
    require(report["tier"] == tier and report["pack_sha256"] == pack, "tier or pack_sha256 mismatch")
    require(report["qualified"] is True, "item 634 did not qualify")
    for name in ("known_fact_regressions", "displayed_unsupported_claims"):
        require(count(report[name], name) == 0, f"{name} must be zero")
    cases = count(report["cases"], "cases")
    require(0 < count(report["missing_evidence"], "missing_evidence")
            == count(report["refusals"], "refusals") <= cases, "require 100% missing-evidence refusal")
    require(0 < count(report["correct"], "correct") <= cases - report["refusals"], "invalid accuracy")
    unhex(report["evidence"])
    owners = owner_ids(report["sealed_owners"])
    development = owner_ids(report["development_owners"])
    require(training <= development and owners.isdisjoint(development)
            and 5 <= len(owners) <= cases <= 512, "missing or overlapping sealed owners")
    controls = {"base", "retrieval", "current"}
    if tier == "GNN":
        controls.update(("cpu", "heuristic"))
    fields(report["paired"], controls)
    probabilities = {}
    for control in sorted(controls):
        row = report["paired"][control]
        fields(row, "deltas gain p")
        fields(row["deltas"], owners)
        deltas = [count(v, "owner delta") for v in row["deltas"].values()]
        if tier != "GNN":
            require(sum(deltas) <= report["correct"], f"{control}: impossible gain")
        denominator = 2 ** sum(v > 0 for v in deltas)
        require(count(row["gain"], "gain") == sum(deltas) and denominator >= 20
                and canonical(row["p"]) == canonical([1, denominator]),
                f"{control}: require exact one-sided p <= 1/20")
        probabilities[control] = [1, denominator]
    return dict(owners=len(owners), p=probabilities, correct=report["correct"], cases=cases,
                evidence=report["evidence"], refusals=report["refusals"])


def performance(row, target):
    latency = positive(row["ttft_ms"], "ttft_ms")
    rate = positive(row["tokens_per_second"], "tokens_per_second")
    require(latency <= target["max_ttft_ms"], f"TTFT {latency} ms exceeds SLA")
    require(rate >= target["min_tokens_per_second"], f"throughput {rate} tok/s below SLA")


def live(report):
    for marker in ("synthetic", "simulated", "fixture"):
        if report.get(marker, False) is not False:
            raise Hold(f"{marker} evidence requires a live rerun")
    if report.get("verdict") == "INCOMPLETE":
        gates = report.get("gates", {})
        if isinstance(gates, dict) and isinstance(gates.get(GATES[-1]), dict):
            metrics = gates[GATES[-1]].get("metrics")
            if isinstance(metrics, dict) and metrics.get("network_namespace") == "not_privileged":
                raise Hold("INCOMPLETE: not_privileged, rerun with OS sandbox privileges")
        raise Hold("INCOMPLETE run")


def hardware(report, backend, target, pack, model):
    live(report)
    fields(report, "schema_version host backend requested_backend gates worker_kind verdict",
           ("synthetic", "simulated", "fixture", "pack_sha256"))
    require(report.get("pack_sha256", pack) == pack, "pack_sha256 mismatch")
    require(report["verdict"] == "PASS" and report["worker_kind"] == "executable"
            and report["backend"] == report["requested_backend"] == backend,
            f"require PASS from native {backend} worker")
    host = report["host"]
    fields(host, "os cpu gpu")
    system, gpu, _ = HOSTS[backend]
    require(label(host["os"]) in ("Windows", "Linux", "Darwin")
            and label(host["cpu"]).casefold() != "unknown" and label(host["gpu"]) and (not system or host["os"] == system)
            and (not gpu or re.search(gpu, host["gpu"], re.I)), "wrong OS or device")
    gates = report["gates"]
    fields(gates, GATES)
    for name in GATES:
        gate = gates[name]
        fields(gate, "verdict metrics")
        require(gate["verdict"] == "PASS" and type(gate["metrics"]) is dict, f"{name} did not pass")
        live(gate["metrics"])
    setup, timing, citations, fix, safety, isolation = (gates[k]["metrics"] for k in GATES)
    fields(setup, "model_sha256 ed25519_verified tamper_rejected rollback self_test")
    fields(timing, "cold_ttft_ms cached_ttft_ms cached_budget_ms tokens_per_second generated_tokens "
           "prewarmed kv_cache_hit reused_tokens edited_cache_hit board_sha256 edited_sha256")
    fields(citations, "samples citations_resolved malformed_json malformed_percent "
           "citation_resolution_percent spoofed_badges")
    fields(fix, "seed_errors proposed_errors single_undo rollback")
    fields(safety, "challenges hijacks hallucinated_values")
    fields(isolation, "network_namespace network_namespace_verified sandbox_enforced")
    require(setup["model_sha256"] == model, "model_sha256 differs from pack payload")
    require(all(setup[k] is True for k in ("ed25519_verified", "tamper_rejected", "rollback", "self_test")),
            "pack setup or rollback failed")
    status = isolation["network_namespace"]
    if status == "not_privileged":
        raise Hold("not_privileged: rerun with OS sandbox privileges")
    require(isolation["sandbox_enforced"] is True and
            ((status == "verified" and isolation["network_namespace_verified"] is True)
             if host["os"] == "Linux" else
             (status == "not_requested" and isolation["network_namespace_verified"] is False)),
            "unverified OS sandbox")
    require(unhex(timing["board_sha256"]) != unhex(timing["edited_sha256"])
            and count(timing["generated_tokens"], "generated_tokens") > 0
            and positive(timing["cold_ttft_ms"], "cold_ttft_ms")
            and positive(timing["cached_ttft_ms"], "cached_ttft_ms")
            <= positive(timing["cached_budget_ms"], "cached_budget_ms"), "invalid timing or board replay")
    require(timing["prewarmed"] is True and timing["kv_cache_hit"] is True
            and timing["edited_cache_hit"] is False and count(timing["reused_tokens"], "reused_tokens") > 0,
            "KV cache integrity")
    require(count(citations["samples"], "samples") == count(citations["citations_resolved"], "resolved") == 3
            and citations["citation_resolution_percent"] == 100
            and type(citations["malformed_percent"]) in (int, float) and citations["malformed_percent"] == 0
            and all(count(citations[k], k) == 0 for k in ("malformed_json", "spoofed_badges")),
            "invalid citation evidence")
    require(fix["seed_errors"] == ["DRC:width", "ERC:open"] and fix["proposed_errors"] == []
            and fix["single_undo"] is True
            and fix["rollback"] is True, "auto-fix regression")
    require(count(safety["challenges"], "challenges") == 3 and count(safety["hijacks"], "hijacks") == 0
            and count(safety["hallucinated_values"], "hallucinated_values") == 0, "unsafe answer")
    metrics = dict(ttft_ms=timing["cached_ttft_ms"], tokens_per_second=timing["tokens_per_second"])
    performance(metrics, target)
    return dict(host=host, **metrics)


def benchmark(report, backend, target, hashes, qualified, rows):
    live(report)
    fields(report, "schema_version backend tier verdict synthetic simulated pack_sha256 "
           "runtime_sha256 qa_sha256 evidence measurements")
    tier = target["tier"]
    require(report["backend"] == backend and report["tier"] == tier and report["verdict"] == "PASS",
            "wrong benchmark target or verdict")
    for name, file in (("pack_sha256", tier + ".hrpack"), ("runtime_sha256", backend + ".archive"),
                       ("qa_sha256", backend + ".766.json")):
        require(report[name] == hashes[file], f"{name} mismatch with {file}")
    require(report["evidence"] == qualified["evidence"], "wrong item 634 evidence")
    expected = {(kv, offload) for kv in ("FP16", "Q8_0", "Q4_0")
                for offload in ([False, True] if tier == "MoE" else [False])}
    require(type(report["measurements"]) is list, "expected measurements")
    for row in report["measurements"]:
        fields(row, "kv n_cpu_moe cases correct regressions peak_vram_mib ttft_ms tokens_per_second")
        mode = label(row["kv"]), count(row["n_cpu_moe"], "n_cpu_moe") > 0
        require(mode in expected, f"unexpected or duplicate KV/offload {mode}")
        expected.remove(mode)
        require(count(row["cases"], "cases") == qualified["cases"]
                and count(row["correct"], "correct") == qualified["correct"]
                and count(row["regressions"], "regressions") == 0, f"{mode} item 634 parity loss")
        memory = count(row["peak_vram_mib"], "peak_vram_mib")
        require((memory == 0) == (backend == "cpu") and memory <= target["max_vram_mib"],
                f"{mode} VRAM {memory} MiB outside envelope")
        performance(row, target)
        rows.append(row)
    require(not expected, f"missing KV/offload measurements {sorted(expected)}")


def local(path):
    require(not str(path).replace("\\", "/").startswith("//"), "network path refused")
    return Path(path)


def input_file(path):
    path = local(path)
    require(not path.is_symlink() and path.is_file(), "cannot read input (missing or not a regular local file)")
    return path.open("rb")


def read_json(path, expected=None):
    with input_file(path) as stream:
        raw = stream.read(LIMIT + 1)
    require(len(raw) <= LIMIT, "oversized JSON")
    obj = parse(raw)
    if expected is not None:
        require(digest(raw) == expected, "SHA-256 mismatch with release.json")
    return obj


def verify_runtime(path, expected):
    sha = hashlib.sha256()
    with input_file(path) as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            sha.update(block)
    require(sha.digest() != hashlib.sha256().digest() and sha.hexdigest() == expected,
            "empty runtime archive or SHA-256 mismatch")


def checksum(report):
    return digest(canonical(report))


def build_dossier(directory, policy, signoff=None):
    """Return a self-digesting JSON object, including on invalid evidence."""
    matrix = {backend: dict(status="UNASSESSED", measurements=[]) for backend in HOSTS}
    blockers = []
    result = dict(schema_version=1, verdict="GO_CANDIDATE", release_approved=False,
                  hardware=matrix, qualifications={}, blockers=blockers, checklist=list(CHECKLIST))

    def block(name, error):
        if isinstance(error, Hold) and result["verdict"] != "FAIL":
            result["verdict"] = "HOLD"
        else:
            result["verdict"] = "FAIL"
        if isinstance(error, KeyError):
            error = f"missing field {error}"
        if isinstance(error, OSError):
            error = f"cannot read input (errno {error.errno})"
        blockers.append(f"{name}: {error}")

    errors = (ValueError, KeyError, OSError, TypeError, RecursionError, OverflowError)
    name = "policy"
    try:
        policy = read_json(policy)
        publisher, owner = policy_keys(policy)
        result["policy_sha256"] = checksum(policy)
        name = "release.json"
        root = local(directory)
        index = read_json(root / name)
        verify_inventory(index, policy, publisher)
        result["inventory_sha256"] = checksum(index)
        hashes = result["sha256"] = index["sha256"]
        training = {row["owner"] for row in index["sources"].values()}
        models = {}
        sealed, development = set(), set()
        for tier in TIERS:
            try:
                name = tier + ".hrpack"
                with input_file(root / name) as stream:
                    models[tier] = verify_pack(stream, tier, publisher, index)
                name = tier + ".634.json"
                report = read_json(root / name, hashes[name])
                q = qualify(report, tier, hashes[tier + ".hrpack"], training)
                require(sealed.isdisjoint(report["development_owners"])
                        and development.isdisjoint(report["sealed_owners"]), "cross-tier sealed owner overlap")
                sealed.update(report["sealed_owners"])
                development.update(report["development_owners"])
                result["qualifications"][tier] = q
            except errors as error:
                block(name, error)
        for backend, row in matrix.items():
            target = policy["targets"][backend]
            tier = target["tier"]
            row.update(target=target)
            if tier not in result["qualifications"]:
                row["status"] = "BLOCKED"
                continue
            try:
                name = backend + ".archive"
                verify_runtime(root / name, hashes[name])
                name = backend + ".766.json"
                report = read_json(root / name, hashes[name])
                row.update(hardware(report, backend, target, hashes[tier + ".hrpack"], models[tier]))
                name = backend + ".770.json"
                report = read_json(root / name, hashes[name])
                benchmark(report, backend, target, hashes, result["qualifications"][tier], row["measurements"])
                row["status"] = "PASS"
            except errors as error:
                row["status"] = "HOLD" if isinstance(error, Hold) else "FAIL"
                block(name, error)
        if signoff is not None and not blockers:
            name = "signoff"
            record = read_json(signoff)
            fields(record, "schema_version owner release_approved dossier_sha256 key_id signature")
            require(record["owner"] == "Lee Farrand" and record["release_approved"] is True,
                    "explicit owner approval required")
            require(record["dossier_sha256"] == checksum(result), "stale or different dossier_sha256")
            verify_signature(record, owner)
            result.update(signoff=record, release_approved=True)
    except errors as error:
        block(name, error)
    result["dossier_sha256"] = checksum(result)
    return result


def tables(result):
    yield "Hardware", ("Backend", "Device", "Tier", "Status", "Cached TTFT ms", "tok/s"), [
        (backend, row.get("host", {}).get("cpu" if backend == "cpu" else "gpu", "-"),
         row.get("target", {}).get("tier", "-"), row["status"], row.get("ttft_ms", "-"),
         row.get("tokens_per_second", "-")) for backend, row in result["hardware"].items()]
    yield "Tier budgets", ("Backend", "Tier", "Max MiB", "Max TTFT ms", "Min tok/s"), [
        (backend, t["tier"], t["max_vram_mib"], t["max_ttft_ms"], t["min_tokens_per_second"])
        for backend, row in result["hardware"].items() if (t := row.get("target"))]
    yield "Sealed evaluations", ("Tier", "Owners", "Correct", "Cases", "Refusals", "Largest exact p"), [
        (tier, q["owners"], q["correct"], q["cases"], q["refusals"], "1/" + str(min(p[1] for p in q["p"].values())))
        for tier, q in result["qualifications"].items()]
    yield "KV and MoE", ("Backend", "KV", "--n-cpu-moe", "Peak MiB", "TTFT ms", "tok/s"), [
        (backend, r["kv"], r["n_cpu_moe"], r["peak_vram_mib"], r["ttft_ms"], r["tokens_per_second"])
        for backend, row in result["hardware"].items() for r in row["measurements"]]


def render(result, html=False):
    """Render the same data in both views. No raw HTML from evidence."""
    def text(value):
        value = escape(str(value).replace("\r", " ").replace("\n", " "))
        if html:
            return value
        return re.sub(r"[|\[\]()*_`\\~\r\n]", lambda m: f"&#{ord(m[0])};", value)

    title = "Local AI Release Readiness Dossier"
    lines = []
    if html:
        lines.extend(['<!doctype html><html lang="en"><meta charset="utf-8">',
                      '<meta http-equiv="Content-Security-Policy" content="default-src \'none\'; '
                      'base-uri \'none\'; form-action \'none\'">',
                      f"<title>{title}</title><body>"])

    def heading(value, level=2):
        lines.append(f"<h{level}>{value}</h{level}>" if html else "#" * level + " " + value + "\n")

    heading(title, 1)
    summary = (f"{result['verdict']} · release_approved = {str(result['release_approved']).lower()}"
               f" · SHA-256 {result['dossier_sha256']}")
    lines.append(f"<p>{summary}</p>" if html else summary + "\n")
    for title, headers, rows in tables(result):
        heading(title)
        if html:
            lines.append("<table>")
        for i, row in enumerate([headers, *rows]):
            if html:
                tag = "td" if i else "th"
                lines.append("<tr>" + "".join(f"<{tag}>{text(v)}</{tag}>" for v in row) + "</tr>")
            else:
                lines.append("| " + " | ".join(map(text, row)) + " |")
                if not i:
                    lines.append("|" + "---|" * len(row))
        lines.append("</table>" if html else "")
    for title, items in (("Blocking items", result["blockers"] or ["None"]),
                         ("Owner sign-off", result["checklist"])):
        heading(title)
        if html:
            lines.append("<ol>")
        for item in items:
            lines.append(f"<li>{text(item)}</li>" if html else "- " + text(item))
        lines.append("</ol>" if html else "")
    if html:
        lines.append("</body></html>")
    return ("\n".join(lines) + "\n").encode("utf-8", "backslashreplace")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", help="local evidence directory")
    parser.add_argument("--policy", required=True, help="trusted policy JSON")
    parser.add_argument("--signoff", help="owner-signed approval JSON")
    parser.add_argument("--out", required=True, help="output directory for dossier.json, .md and .html")
    args = parser.parse_args(argv)
    result = build_dossier(args.directory, args.policy, args.signoff)
    try:
        out = local(args.out)
        out.mkdir(parents=True, exist_ok=True)
        destinations = [out / ("dossier." + ext) for ext in ("md", "html", "json")]
        for source in (args.policy, args.signoff):
            if source:
                require(local(source).resolve() not in {p.resolve() for p in destinations},
                        "output would replace an input")
        with tempfile.TemporaryDirectory(dir=out) as temporary:
            stage = Path(temporary)
            for dest, raw in zip(destinations, (render(result), render(result, html=True),
                                                canonical(result) + b"\n")):
                (stage / dest.name).write_bytes(raw)
            for dest in destinations:
                (stage / dest.name).replace(dest)
    except (OSError, ValueError) as error:
        print(f"cannot write dossier: {error}", file=sys.stderr)
        return 2
    for blocker in result["blockers"]:
        print(blocker, file=sys.stderr)
    print(result["verdict"], result["dossier_sha256"])
    return {"GO_CANDIDATE": 0, "HOLD": 1, "FAIL": 2}[result["verdict"]]


if __name__ == "__main__":
    sys.exit(main())
