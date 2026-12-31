# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Standalone M5 Max experiment. Only read development inputs and the two Fast exports."""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import resource
import statistics
import subprocess
import sys
import time

import mlx.core as mx
from transformers import AutoTokenizer

FILES = {"base": "parent/Fast/0-BF16.gguf", "r5": "r8/Fast/95-BF16.gguf"}
LENGTHS = (4096, 8192, 16384, 32768)
ARMS = {"A": (0, 0), "B": (0, 0), "C": (1024, 8),
        "small": (512, 4), "large": (2048, 16), "fit": (1024, 8)}
MIB = 2**20
HALF = mx.float16


def pack(x):
    """Q8_0 block payload, split arrays of codes and scales, no affine bias."""
    blocks = x.reshape(*x.shape[:-1], 4, 32).astype(mx.float32)
    d = mx.max(mx.abs(blocks), axis=-1, keepdims=True) / 127
    y = blocks * mx.where(d == 0, 0, 1.0 / d)
    codes = mx.sign(y) * mx.floor(mx.abs(y) + 0.5)
    return codes.astype(mx.int8), d.astype(HALF)


def unpack(pair):
    codes, scales = pair
    return (codes.astype(HALF) * scales).flatten(-2)


def join(a, b):
    return mx.concatenate([a, b], axis=3)


def zones(start, size, w, s):
    # Layout: own sinks, completed donor positions, own recent history + new.
    # A completed donor token may still be local for the first queries in a tile.
    lo = max(s, start - w)
    q = mx.arange(start, start + size)[:, None]
    hist = mx.arange(s, start)[None, :]
    own = mx.arange(lo, start + size)[None, :]
    return mx.concatenate([mx.ones((size, s), mx.bool_), hist <= q - w,
                           (own > q - w) & (own <= q)], axis=1)


def norm(x, scale):
    return mx.fast.rms_norm(x, scale, 1e-6)


class Fast:
    def __init__(self, path, arm):
        self.weights = {k[:-7]: v.astype(HALF) for k, v in mx.load(str(path)).items()}
        mx.eval(self.weights)
        self.arm = arm
        self.w, self.s = ARMS[arm]
        self.adapter = None

    def step(self, ids, pos, past):
        batch, n = ids.shape
        w, s = self.w, self.s
        if w:
            assert n <= w
        mixed = w and pos >= w and pos + n > w + s
        mask = zones(pos, n, w, s) if mixed else None
        h = self.weights["token_embd"][ids]
        state = []
        for i in range(36):
            def weight(name):
                return self.weights[f"blk.{i}.{name}"]

            x = norm(h, weight("attn_norm"))

            def heads(kind, count):
                a = (x @ weight("attn_" + kind).T).reshape(batch, n, count, 128)
                if kind == "v":
                    return a.transpose(0, 2, 1, 3)
                a = norm(a, weight("attn_" + kind + "_norm"))
                return mx.fast.rope(a.transpose(0, 2, 1, 3), 128, traditional=False,
                                    base=1000000.0, scale=1.0, offset=pos)

            q = heads("q", 32)
            new = mx.stack([heads("k", 8), heads("v", 8)])
            attn_mask = "causal" if n > 1 else None
            if self.arm == "B":
                pair = pack(new)
                if pos:
                    pair = tuple(join(a, b) for a, b in zip(past[i], pair))
                state.append(pair)
                kv = unpack(pair)
            else:
                local = join(past[i], new) if pos else new
                if w and i < 35 and pos + n > w + s:
                    state.append(join(local[:, :, :, :s], local[:, :, :, -w:]))
                    assert mixed
                    donor = past[35][:, :, :, s:]
                    if self.adapter is not None:
                        a, b = self.adapter[i]
                        donor = donor + (donor @ a) @ b
                    kv = join(join(local[:, :, :, :s], donor), local[:, :, :, s:])
                    attn_mask = mask
                else:
                    kv = local
                    state.append(local)
            out = mx.fast.scaled_dot_product_attention(
                q, kv[0], kv[1], scale=128**-0.5, mask=attn_mask)
            h = h + out.transpose(0, 2, 1, 3).reshape(batch, n, -1) @ weight("attn_output").T
            z = norm(h, weight("ffn_norm"))
            gate = z @ weight("ffn_gate").T
            h = h + ((gate * mx.sigmoid(gate)) * (z @ weight("ffn_up").T)) @ weight("ffn_down").T
        return norm(h, self.weights["output_norm"]), state

    def logits(self, out):
        return out @ self.weights["token_embd"].T


def board(tok):
    enc = lambda x: tok.encode(x, add_special_tokens=False)
    ids = enc("<|im_start|>user\nBoard database. Copy records literally, without units conversion.\n")
    records = {}
    filler = []
    for j in range(1600):
        filler.extend(enc(f"U{j//64+1} pin {j%64+1} NET_{j} GPIO{j%32} 3.3V via J{j%80+1}\n"))
    assert len(filler) > max(LENGTHS)
    spots = []
    for j, length in enumerate(LENGTHS):
        records[length] = []
        for k, pct in enumerate((5, 54, 96)):
            index = j * 3 + k
            label = f"PCB-{chr(65+index)}X"
            answer = (f"{(index*19+23)%64+1}|N{317+index*13}|AF{(index*7+2)%16}|"
                      f"{1800+index*35}mV|{3560+index*47}mV|{120+index*7},{805-index*9}")
            offset = length * pct // 100
            records[length].append((label, answer, offset))
            spots.append((offset, label, answer))
    for offset, label, answer in sorted(spots):
        assert offset > len(ids)
        ids.extend(filler[len(ids):offset])
        ids.extend(enc(f"\n{label} pin|net|alt|VDD|absolute max|DRC xy\n{answer}\n"))
    ids.extend(filler[len(ids):max(LENGTHS)])
    return ids, records


def query(tok, label):
    suffix = (f"\nCopy the exact data line for {label} (pin|net|alt|VDD|absolute max|DRC xy). "
              "Output only that line, no heading or explanation.<|im_end|>\n"
              "<|im_start|>assistant\n<think>\n\n</think>\n\n")
    return tok.encode(suffix, add_special_tokens=False)


def generate(net, cache, length, suffix, tok, steps=32):
    t = time.perf_counter()
    out, state = net.step(mx.array([suffix]), length, cache)
    token = mx.argmax(net.logits(out[:, -1])).item()
    first = time.perf_counter()
    tokens = [token]
    for i in range(steps):
        out, state = net.step(mx.array([[token]]), length + len(suffix) + i, state)
        token = mx.argmax(net.logits(out[:, -1])).item()
        tokens.append(token)
    end = time.perf_counter()
    text = tok.decode(tokens).split("<|im_end|>")[0].strip()
    return text, dict(ttft_ms=(first-t)*1000, response_ms=(end-t)*1000,
                      decode_tps=steps/(end-first))


def payload(cache):
    return sum(x.nbytes for part in cache for x in (part if isinstance(part, tuple) else [part]))


def run(net, tok, recall, stop):
    ids, records = board(tok)
    cache = []
    for pos in range(0, 2560, 512):
        warm, cache = net.step(mx.array([ids[pos:pos+512]]), pos, cache)
    mx.eval(warm, cache)
    generate(net, cache, 2560, query(tok, "PCB-AX"), tok, 2)
    del warm, cache
    mx.clear_cache()
    mx.reset_peak_memory()
    cache = []
    elapsed = 0
    rows = []
    for p in range(0, stop, 512):
        t = time.perf_counter()
        out, cache = net.step(mx.array([ids[p:p+512]]), p, cache)
        mx.eval(out, cache)
        elapsed += time.perf_counter() - t
        length = p + 512
        if length not in LENGTHS:
            continue
        assert mx.isfinite(out).all().item()
        data = dict(n=length, prefill_ms=elapsed*1000, prefill_tps=length/elapsed,
                    kv_mib=payload(cache)/MIB, mlx_live_mib=mx.get_active_memory()/MIB)
        probes = []
        for k in ([1, 0, 2] if recall == 3 else [recall]):
            label, answer, offset = records[length][k]
            suffix = query(tok, label)
            text, metrics = generate(net, cache, length, suffix, tok)
            if k == 1 or recall != 3:
                data.update(metrics, suffix_tokens=len(suffix))
            if recall is not None:
                probes.append(dict(position=k, offset=offset, target=answer, output=text,
                                   exact=text == answer))
        data.update(probes=probes, peak_rss_mib=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss/MIB,
                    peak_mlx_mib=mx.get_peak_memory()/MIB)
        rows.append(data)
        print(json.dumps(data), flush=True)
    return rows


def environment():
    def cmd(*args):
        return subprocess.check_output(args, text=True).strip()

    kp = "/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3"
    info = cmd(kp, str(Path(__file__).resolve().parents[3]/"tools/bench.py"), "--check-env")
    procs = cmd("ps", "-eo", "comm=").splitlines()
    power = cmd("pmset", "-g", "batt").splitlines()[0]
    mode = re.search(r"\bpowermode\s+(\d+)", cmd("pmset", "-g"))[1]
    gpu = re.search(r"Total Number of Cores: (\d+)", cmd("system_profiler", "SPDisplaysDataType"))[1]
    assert "AC Power" in power and mode != "1"
    assert re.search("state=(nominal|fair), throttled=no", info)
    return dict(at=time.time(), check=info.replace(str(Path.home()), "~"), ac=power, mode=mode,
                therm=cmd("pmset", "-g", "therm"), gpu_cores=int(gpu),
                competitors=sorted({Path(x).name for x in procs if re.search(
                    r"(llama|python|clang|cmake|hyperroute|mlx|ninja|ffmpeg|caffeinate)", Path(x).name, re.I)}))


def interactive():
    if ctypes.CDLL(None).pthread_set_qos_class_self_np(0x21, 0):
        raise RuntimeError("Could not set QOS_CLASS_USER_INTERACTIVE")


def worker(root, model, arm, probe):
    mx.set_cache_limit(1024*MIB)
    interactive()
    tok = AutoTokenizer.from_pretrained(root/"models/Qwen3-4B", local_files_only=True)
    net = Fast(root/FILES[model], arm)
    if arm == "fit":
        train(net, tok)
    return run(net, tok, probe, max(LENGTHS))


def schedule(root, folder):
    folder.mkdir(parents=True, exist_ok=True)
    for model in ("r5", "base"):
        for r, order in enumerate(("ABC", "BCA", "CAB", ["small", "large", "fit"])):
            for arm in order:
                path = folder / f"{model}-{r}-{arm}.json"
                if path.exists():
                    continue
                before = environment()
                start = time.monotonic()
                wall = time.time()
                print(model, r, arm, flush=True)
                proc = subprocess.run([sys.executable, "-B", __file__, str(root), str(folder),
                                       "--worker", model, arm, str(r)], check=True,
                                      text=True, stdout=subprocess.PIPE)
                drift = abs(time.time() - wall - (time.monotonic() - start))
                after = environment()
                assert drift < 1 and before["mode"] == after["mode"]
                rows = [json.loads(line) for line in proc.stdout.splitlines()]
                assert [d["n"] for d in rows] == list(LENGTHS)
                path.write_text(json.dumps(dict(model=model, arm=arm, round=r, before=before,
                                               after=after, drift=drift, rows=rows)))


def train(net, tok):
    """Fit per-head LoRA residuals on a separate synthetic calibration stream."""
    import numpy as np

    calibration = "".join(
        f"Flight sensor X{i}: bus SPI{i%4}, reference {900+i*3} uV, IRQ pad {i%28}, "
        f"sample every {i*7+11} us.\n" for i in range(128))
    ids = tok.encode(calibration, add_special_tokens=False)[:2048]
    assert len(ids) == 2048
    width = net.w
    net.w = 0
    _, teacher = net.step(mx.array([ids]), 0, [])
    net.w = width
    mx.eval(teacher)
    # Closed-form reduced rank least squares on (target - donor).
    # Whiten X via QR, then retain the leading 8 right singular directions
    # of the projected residual. Nothing on this path reads evaluation rows.
    x = np.asarray(teacher[35], dtype=np.float32)
    q, r = np.linalg.qr(x)
    net.adapter = []
    for target in teacher[:35]:
        projected = q.swapaxes(-1, -2) @ (np.asarray(target, dtype=np.float32) - x)
        u, singular, vt = np.linalg.svd(projected, full_matrices=False)
        a = np.linalg.solve(r, u[..., :8] * singular[..., None, :8])
        net.adapter.append((mx.array(a, HALF), mx.array(vt[..., :8, :], HALF)))
    mx.eval(net.adapter)
    assert all(mx.isfinite(a).all().item() for a, _ in net.adapter)


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def prompt(row):
    first, rest = row["prompt"].split("\n", 1)
    if " | " in first:
        parts = first.split(" | ")[1].split()
        if "Netlist line " in first:
            first += f"\n{parts[0]} terminal 1={parts[1]}, terminal 2={parts[2]}"
        if "Raw sweep row " in first:
            first += "\n" + ", ".join(f"field {j}={v}" for j, v in enumerate(parts, 1))
    return first + "\n" + rest


def native(root, model, kind, texts, digest):
    """Independent check with Round 5's existing batch chat worker and actual ggml KV."""
    exe = root/"build/batch-worker"
    env = {k: os.environ[k] for k in ("HOME", "PATH", "TMPDIR") if k in os.environ}
    with subprocess.Popen([str(exe), "--chat-user"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, text=True, cwd=exe.parent, env=env) as proc:
        def call(op, num, event, **kwargs):
            req = dict(op=op, id=str(num), protocol_version=1, **kwargs)
            print(json.dumps(req, separators=(",", ":")), file=proc.stdin, flush=True)
            resp = json.loads(proc.stdout.readline())
            assert resp["id"] == str(num) and resp["event"] == event, resp
            return resp

        try:
            cap = call("probe_capabilities", 1, "capabilities")
            assert cap["sandbox_enforced"] and cap["llamacpp"] and not cap["fixture"]
            loaded = call("load_model", 2, "loaded", pack_path=str((root/FILES[model]).resolve()),
                          sha256=digest, backend="metal", context_size=2048, kv_slots=1,
                          kv_type=kind, flash_attn=True, n_cpu_moe=0)
            assert loaded["kv_type"] == kind and loaded["backend"] == "metal" and loaded["flash_attn"]
            pred = []
            for i, text in enumerate(texts, 3):
                answer = call("infer_stream", i, "token", prompt=text, max_tokens=1, seed=0,
                              board_sha256=hashlib.sha256(text.encode()).hexdigest(),
                              grammar="root ::= [A-E]", temperature=0)
                done = json.loads(proc.stdout.readline())
                assert done["id"] == str(i) and done["event"] == "done"
                assert not done["kv_cache_hit"] and done["generated_tokens"] == 1
                assert len(answer["token"]) == 1
                pred.append("ABCDE".index(answer["token"]))
            call("shutdown", len(texts)+3, "shutdown")
            assert proc.wait(timeout=15) == 0
            return pred
        finally:
            if proc.poll() is None:
                proc.kill()


def compare(pred, gold, references):
    def losses(ref):
        return [i for i, (p, t, r) in enumerate(zip(pred, gold, ref)) if r == t != p]

    assert len(gold) == len(pred) == 312 and gold.count(4) == 24
    return dict(choices=sum(a == b for a, b in zip(gold[:216], pred[:216])),
                fields=sum(a == b for a, b in zip(gold[216:], pred[216:])),
                abstain=sum(a == b == 4 for a, b in zip(gold, pred)),
                guesses=sum(a == 4 != b for a, b in zip(gold, pred)),
                wrong_non_unknown=sum(a != b and b != 4 for a, b in zip(gold, pred)),
                losses={k: losses(v) for k, v in references.items()},
                prediction_sha256=hashlib.sha256(bytes(pred)).hexdigest())


def dev(root, folder, model):
    mx.set_cache_limit(1024*MIB)
    tok = AutoTokenizer.from_pretrained(root/"models/Qwen3-4B", local_files_only=True)
    rows = json.loads((root/"val.json").read_text()) + json.loads((root/"dev.json").read_text())
    texts = [prompt(row) for row in rows]
    gold = [row["good"] for row in rows]
    ids = [tok.apply_chat_template([dict(role="user", content=t)], add_generation_prompt=True,
                                   enable_thinking=False, return_dict=False) for t in texts]
    longest = max(map(len, ids))
    assert longest < 512
    choices = [tok.encode(c, add_special_tokens=False) for c in "ABCDE"]
    assert all(len(x) == 1 for x in choices)
    labels = mx.array([x[0] for x in choices])
    digest = sha(root/FILES[model])
    predictions = {}
    for kind in ("f16", "q8_0"):
        predictions[kind] = native(root, model, kind, texts, digest)
        print(model, kind, compare(predictions[kind], gold, {}), flush=True)
    net = Fast(root/FILES[model], "A")
    for arm, (net.w, net.s) in ARMS.items():
        net.arm = arm
        order = sorted(range(len(ids)), key=lambda i: len(ids[i]))
        pred = [None]*len(ids)
        for p in range(0, len(ids), 12):
            group = order[p:p+12]
            lens = [len(ids[i]) for i in group]
            padded = mx.array([ids[i] + [0]*(max(lens)-len(ids[i])) for i in group])
            out, _ = net.step(padded, 0, [])
            last = out[mx.arange(len(group)), mx.array(lens)-1]
            logits = last @ net.weights["token_embd"][labels].T
            assert mx.isfinite(logits).all().item()
            for i, a in zip(group, mx.argmax(logits, axis=1).tolist()):
                pred[i] = a
        predictions[arm] = pred
        print(model, arm, compare(pred, gold, {}), flush=True)
    assert all(predictions[a] == predictions["A"] for a in ("C", "small", "large", "fit"))
    refs = {k: predictions[k] for k in ("A", "B", "f16", "q8_0")}
    scores = {k: compare(v, gold, refs) for k, v in predictions.items()}
    result = dict(model_sha256=digest, worker_sha256=sha(root/"build/batch-worker"),
                  longest=longest, scores=scores,
                  input_sha256={k: sha(root/k) for k in ("val.json", "dev.json")})
    (folder/f"dev-{model}.json").write_text(json.dumps(result))


def build_slot_worker(root, sdk, folder):
    """Build a disposable HyperRoute worker with batched prefill and direct synthetic IDs."""
    here = Path(__file__).resolve().parents[3]
    build = root/"build"
    source = (here/"src/ai_native_worker_main.cpp").read_text()
    start = source.index("        int size = llama_tokenize(")
    end = source.index("        require(size > 0", start)
    source = "#include <sstream>\n" + source[:start] + """
        std::istringstream input(text);
        int size = 0;
        int token;
        while (input >> token) {
            require(size < context && token >= 0 && token < llama_vocab_n_tokens(vocab), "invalid_token");
            prompt[size++] = token;
        }
        require(input.eof(), "invalid_token");
""" + source[end:]
    for old, new in [("cp.n_ubatch = 1;", "cp.n_batch = cp.n_ubatch = 512;"),
                     ("pos - i, 128,", "pos - i, 512,")]:
        assert source.count(old) == 1
        source = source.replace(old, new)
    exe = folder.resolve()/"slot-worker"
    obj = build/"CMakeFiles/hyperroute-ai-worker.dir/src"
    cmd = ["/usr/bin/c++", "-DKR_HAS_LLAMACPP", "-DKR_HAS_LLAMACPP_MTMD",
           "-std=c++20", "-O3", "-DNDEBUG", "-I", here/"include", "-I", here/"src",
           "-isystem", sdk/"include", "-x", "c++", "-", "-x", "none",
           *[obj/f"ai_{part}.cpp.o" for part in ("kv_offload_manager", "kv_quant_planner",
                                                "moe_offload_planner")],
           build/"libkr_ai_native.a", build/"libkr_worker_io.a",
           "-L", sdk/"lib", "-lllama", "-lggml", "-lggml-base", "-lmtmd",
           "-framework", "Metal", "-framework", "Accelerate", f"-Wl,-rpath,{sdk}/lib",
           "-o", exe]
    subprocess.run(cmd, text=True, input=source, check=True)
    return exe


def slot_run(root, exe, tok, kind, digest, position):
    ids, records = board(tok)
    rows = []
    with subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, text=True, cwd=exe.parent) as proc:
        seq = 0

        def request(op, expected="done", **kwargs):
            nonlocal seq
            seq += 1
            msg = json.dumps(dict(op=op, id=str(seq), protocol_version=1, **kwargs))
            t = time.perf_counter()
            print(msg, file=proc.stdin, flush=True)
            tokens = []
            while True:
                obj = json.loads(proc.stdout.readline())
                now = time.perf_counter()
                assert obj["id"] == str(seq)
                if obj["event"] != "token":
                    assert obj["event"] == expected, obj
                    break
                if not tokens:
                    first = now
                tokens.append(obj["token"])
                last = now
            obj["ms"] = (now-t)*1000
            if tokens:
                obj.update(text="".join(tokens).strip(), ttft=(first-t)*1000,
                           tps=(obj["generated_tokens"]-1)/(last-first) if last > first else 0)
            return obj

        try:
            cap = request("probe_capabilities", "capabilities")
            assert cap["sandbox_enforced"] and cap["llamacpp"] and not cap["fixture"]
            reply = request("load_model", "loaded", pack_path=str((root/FILES["r5"]).resolve()),
                            sha256=digest, backend="metal", context_size=33792, kv_slots=1,
                            kv_type=kind, flash_attn=True, n_cpu_moe=0)
            assert reply["kv_type"] == kind and reply["backend"] == "metal" and reply["flash_attn"]
            for length in (1024, *LENGTHS):
                label, target, _ = records[max(4096, length)][position]
                prefix = " ".join(map(str, ids[:length]))
                key = hashlib.sha256(prefix.encode()).hexdigest()
                warm = request("prewarm_board", board_sha256=key, prefix_text=prefix, slot_id=0)
                assert warm["prewarmed"]
                suffix = " ".join(map(str, query(tok, label)))

                def infer():
                    answer = request("infer_stream", board_sha256=key, prompt=suffix,
                                     max_tokens=72, temperature=0, seed=0)
                    assert answer["kv_cache_hit"] and answer["prewarmed"]
                    assert answer["reused_tokens"] == length
                    return answer

                reply = infer()
                if length == 1024:
                    continue
                row = dict(n=length, reused=reply["reused_tokens"], prefill_ms=warm["ms"],
                           prefill_tps=1000*length/warm["ms"], ttft_ms=reply["ttft"],
                           decode_tps=reply["tps"], response_ms=reply["ms"],
                           generated=reply["generated_tokens"], output=reply["text"],
                           exact=reply["text"] == target, line_found=target in reply["text"].splitlines())
                if length == 4096 and position == 0:
                    evict = request("evict_kv", board_sha256=key, storage="nvme", slot_id=0)
                    assert evict["kv_residency"] == "nvme" and evict["snapshot_bytes"] > 0
                    restored = request("restore_kv", board_sha256=key, storage="nvme", slot_id=0)
                    assert restored["prewarmed"]
                    row.update(snapshot_bytes=evict["snapshot_bytes"],
                               restore_match=infer()["text"] == reply["text"])
                rows.append(row)
            request("shutdown", "shutdown")
            assert proc.wait(timeout=15) == 0
        finally:
            if proc.poll() is None:
                proc.kill()
    return rows


def slot(root, folder, sdk):
    interactive()
    exe = build_slot_worker(root, sdk, folder)
    digest = sha(root/FILES["r5"])
    tok = AutoTokenizer.from_pretrained(root/"models/Qwen3-4B", local_files_only=True)
    for r, order in enumerate(("AB", "BA", "AB")):
        for arm in order:
            path = folder/f"slot-{r}-{arm}.json"
            if path.exists():
                continue
            before = environment()
            wall, mono = time.time(), time.monotonic()
            print("Slot-0", r, arm, flush=True)
            data = slot_run(root, exe, tok, "f16" if arm == "A" else "q8_0", digest, r)
            drift = abs(time.time() - wall - (time.monotonic() - mono))
            after = environment()
            assert drift < 1 and before["mode"] == after["mode"]
            path.write_text(json.dumps(dict(arm=arm, round=r, rows=data, before=before, after=after,
                                            drift=drift, libllama=sha(sdk/"lib/libllama.dylib"))))


def self_check(root):
    """Independent mask oracle, Q8_0 signed blocks and collision checks."""
    import numpy as np

    with mx.stream(mx.cpu):
        for w, s in [(512, 4), (1024, 8), (2048, 16)]:
            for p, n in [(w, 512), (w+512, 512), (3*w, 1), (3*w+46, 1), (5*w, 46)]:
                m = np.asarray(zones(p, n, w, s))
                lo = max(s, p-w)
                indices = np.r_[0:p, lo:p+n]
                ownership = np.r_[np.ones(s), np.zeros(p-s), np.ones(p+n-lo)]
                for j in range(n):
                    use = m[j]
                    order = indices[use]
                    assert np.array_equal(order, np.arange(p+j+1))
                    assert np.array_equal(ownership[use], (order < s) | (order > p+j-w))
        v = mx.array([0.0]*32 + [-127., 127., -0.5, 0.5]*24, HALF).reshape(1, 128)
        pair = pack(v)
        assert sum(x.nbytes for x in pair) == 136
        assert unpack(pair).tolist()[0] == [0.0]*32 + [-127., 127., -1., 1.]*24
    tok = AutoTokenizer.from_pretrained(root/"models/Qwen3-4B", local_files_only=True)
    ids, records = board(tok)
    for n, probes in records.items():
        for label, answer, offset in probes:
            assert tok.decode(ids[:n]).count(label) == 1
            assert tok.decode(ids[offset:offset+100]).count(answer) == 1
            assert len(query(tok, label)) == 46
            assert len(tok.encode(answer, add_special_tokens=False)) <= 33
    target = "12|N1|AF2|1900mV|3050mV|4,8"
    assert field_hits("heading\n" + target, target) == [1]*6
    assert field_hits("12|N2|AF2|19", target) == [1, 0, 1, 0, 0, 0]
    assert field_hits("", target) == [0]*6
    print("Mask, Q8_0, field scoring and synthetic record checks passed.")


def field_hits(output, target):
    # Score a data line even if a header was echoed. Never join fragments
    # from different lines. Count a coordinate pair as one field.
    expected = target.split("|")
    assert len(expected) == 6
    lines = [line.split("|") for line in output.splitlines() if "|" in line]
    candidate = lines[-1] if lines else []
    return [int(i < len(candidate) and candidate[i] == value) for i, value in enumerate(expected)]


def retrieval(root, folder):
    """Functional control. Retrieve by exact identifier without access to target values."""
    mx.set_cache_limit(1024*MIB)
    tok = AutoTokenizer.from_pretrained(root/"models/Qwen3-4B", local_files_only=True)
    ids, records = board(tok)
    net = Fast(root/FILES["r5"], "B")
    rows = []
    for n, probes in records.items():
        lines = tok.decode(ids[:n]).splitlines()
        for pos, (label, target, _) in enumerate(probes):
            hits = [i for i, line in enumerate(lines) if line.startswith(label+" ")]
            assert len(hits) == 1
            i = hits[0]
            chunk = "\n".join(lines[max(0, i-2):i+4])
            prefix = tok.encode("<|im_start|>user\nBoard database. Copy records literally, "
                                "without units conversion.\n"+chunk, add_special_tokens=False)
            assert len(prefix) < 512
            _, cache = net.step(mx.array([prefix]), 0, [])
            text, _ = generate(net, cache, len(prefix), query(tok, label), tok)
            rows.append(dict(n=n, position=pos, prefix_tokens=len(prefix),
                             exact=text == target, output=text, field_hits=field_hits(text, target)))
    (folder/"retrieval.json").write_text(json.dumps(rows))


def stats(values):
    low, high, mid = min(values), max(values), statistics.median(values)
    assert mid > 0
    return dict(min=low, median=mid, max=high, range=[low, high], spread=(high-low)/mid)


def collect(folder):
    def read(name):
        return json.loads((folder/f"{name}.json").read_text())

    def summarize(blocks, arm, native=False):
        rows = []
        for index, n in enumerate(LENGTHS):
            samples = [b["rows"][index] for b in blocks]
            assert all(r["n"] == n for r in samples)
            row = dict(n=n)
            if not native:
                w, s = ARMS[arm]
                expected = (n + 35*min(n, w+s))*4096 if w else 36*n*(2176 if arm == "B" else 4096)
                assert all(r["kv_mib"]*MIB == expected for r in samples)
                probes = [p for r in samples for p in r["probes"]]
                assert sorted(p["position"] for p in probes) == [0, 1, 2]
                for probe in probes:
                    probe["field_hits"] = field_hits(probe["output"], probe["target"])
                row["field_totals"] = [sum(p["field_hits"][i] for p in probes) for i in range(6)]
                row.update(kv_mib=samples[0]["kv_mib"], peak_rss_mib=max(r["peak_rss_mib"] for r in samples),
                           peak_mlx_mib=max(r["peak_mlx_mib"] for r in samples),
                           exact=[int(p["exact"]) for p in sorted(probes, key=lambda p: p["position"])])
            else:
                assert all(r["reused"] == n for r in samples)
                row.update(exact=[int(r["exact"]) for r in samples],
                           line_found=[int(r["line_found"]) for r in samples])
            if len(samples) == 3:
                row["observations"] = {k: stats([r[k] for r in samples]) for k in
                                       ("prefill_ms", "prefill_tps", "ttft_ms", "response_ms", "decode_tps")}
            rows.append(row)
        return rows

    report = dict(status="in use", speed_claim=False, release_approved=False,
                  mlx=mx.__version__, harness_sha256=sha(Path(__file__)),
                  source="2829a362f608ff4308aba81e9cd347aa33ee9af8",
                  donor=35, window_sink=ARMS, development={}, summary={}, blocks=[],
                  field_order=["pin", "net", "alt", "supply", "absolute_max", "drc_xy"])
    for model in FILES:
        report["development"][model] = read("dev-"+model)
        table = report["summary"][model] = {}
        for arm in ARMS:
            blocks = [read(f"{model}-{r}-{arm}") for r in (range(3) if arm in "ABC" else [3])]
            table[arm] = summarize(blocks, arm)
            report["blocks"].extend(blocks)
        for arm, rows in table.items():
            for ref in ("A", "B"):
                for row, baseline in zip(rows, table[ref]):
                    row["lost_vs_"+ref] = sum(a and not b for a, b in zip(baseline["exact"], row["exact"]))
    # No automatic approval. Every candidate must first preserve all exact
    # records and every development answer that the reference got right.
    report["failed_candidates"] = [
        arm for arm in ("C", "small", "large", "fit")
        if any(sum(sum(r["exact"]) for r in report["summary"][m][arm]) < 12 or
               report["development"][m]["scores"][arm]["losses"]["A"] or
               report["development"][m]["scores"][arm]["losses"]["B"]
               for m in FILES)
    ]
    report["decision"] = "NO-GO" if len(report["failed_candidates"]) == 4 else "review needed"
    report["retrieval_r5_q8"] = read("retrieval")
    assert len(report["retrieval_r5_q8"]) == 12
    report["summary"]["slot"] = {}
    for arm in "AB":
        blocks = [read(f"slot-{r}-{arm}") for r in range(3)]
        report["summary"]["slot"][arm] = summarize(blocks, arm, True)
        report["blocks"].extend(blocks)
    report["blocks"].sort(key=lambda b: b["before"]["at"])
    assert all(a["after"]["at"] <= b["before"]["at"]
               for a, b in zip(report["blocks"], report["blocks"][1:]))
    data = json.dumps(report, ensure_ascii=True, indent=2, allow_nan=False) + "\n"
    assert str(Path.home()) not in data
    (folder/"results.json").write_text(data)


def main():
    if not __debug__:
        sys.exit("Run without -O to enforce all checks.")
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--worker", nargs=3)
    parser.add_argument("--dev", choices=FILES)
    parser.add_argument("--slot", type=Path)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--collect", action="store_true")
    parser.add_argument("--retrieve", action="store_true")
    args = parser.parse_args()
    if args.collect:
        return collect(args.folder)
    if args.check:
        return self_check(args.root)
    args.folder.mkdir(parents=True, exist_ok=True)
    if args.retrieve:
        return retrieval(args.root, args.folder)
    if args.slot:
        return slot(args.root, args.folder, args.slot)
    if args.dev:
        return dev(args.root, args.folder, args.dev)
    if args.worker:
        model, arm, probe = args.worker
        worker(args.root, model, arm, int(probe))
    else:
        schedule(args.root, args.folder)


if __name__ == "__main__":
    main()
