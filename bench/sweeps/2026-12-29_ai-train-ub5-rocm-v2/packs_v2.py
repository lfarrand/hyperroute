"""Publish only to the owner's private pack folder. No signing, sharing or activation."""
from importlib.metadata import version
from pathlib import Path
import re
import numpy as np
import onnxruntime as ort
import torch
from peft import PeftModel

from advisor import score
from bases import MODELS, inventory
from fit_v2 import load, encode
from graph_v2 import OUT, FILE
from intake import HOME, PART, ROOT, SRC, SPLITS, authorize, manifest, read, save, sha
from measure import advisor, graph_results
from package import PACKS, encode as serialize
from report import make, verify

HERE = Path(__file__).parent
ONNX = "hyperroute-tier2-guidance-onnx-v2"
PACK = ["hyperroute-circuit-advisor-qwen2.5-1.5b-rocm-v2", "hyperroute-circuit-advisor-qwen3-4b-rocm-v2"]


def notices(audit):
    lines = ["Private, inactive HyperRoute experiment. Release not approved.",
             "2026-12-29. Source and license inventory. Excluded projects contributed no data.",
             "Numeric pad positions, net assignments and passive values processed locally.",
             "Only training entries contributed gradients. Evaluation designs are listed for provenance."]
    for key, r in manifest().items():
        lines.append(f"\n{key} ({PART.get(key, 'excluded')}) | {r['name']} contributors | {r['license']}")
        lines.extend([r["url"], r["revision"], r["evidence_url"]])
        if key in audit:
            row = audit[key]
            grant = SRC/key/row["evidence"]
            assert sha(grant) == row["evidence_sha256"] and sha(SRC/key/row["path"]) == row["sha256"]
            lines.extend(s.strip() for s in grant.read_text().splitlines()
                         if re.match(r"(?i)^\s*Copyright\s+(?:\(c\)\s*)?\d", s))
    return "\n".join(lines)+"\n"


def publish():
    review = authorize()
    selection = read(HOME/"selection.json")
    opening = read(HOME/"opening.json")
    assert sha(HOME/"selection.json") == opening["selection"]
    assert all(sha(HERE/f) == d for f,d in opening["code"].items())
    assert all(sha(HOME/(f+".json")) == d for f,d in opening["development"].items())
    metrics = graph_results()
    assert sha(OUT/"a"/FILE) == metrics["sha256"] == opening["onnx"]
    runtime = {k:version(k) for k in ("torch","transformers","peft","numpy","onnx","onnxruntime")}
    report = dict(runtime=runtime, device=read(ROOT/"device.json"), tier2=metrics, partitions=PART,
                  release_approved=False, active=False, training_approved=True,
                  inventory_sha256=sha(HOME/"audit.json"), consent_sha256=sha(HOME/"authorization.json"),
                  opening_sha256=sha(HOME/"opening.json"), selection_sha256=opening["selection"],
                  preferred=selection["preferred"], tier3={m:advisor(m) for m in MODELS},
                  datasets={f:{p:sha(HOME/f/(p+".json")) for p in SPLITS} for f in ("graphs","examples")})
    terms = {"LICENSE":(ROOT/"models"/MODELS[1]/"LICENSE").read_bytes(),
             "CERN-OHL-P-2.0.txt":(SRC/"feather"/review["feather"]["evidence"]).read_bytes()}
    notice = notices(review)
    common = dict(campaign="v2", local_only=True, runtime=runtime, sources=review,
                  opening_sha256=report["opening_sha256"], datasets=report["datasets"])
    graph_card = """# PCB subset scoring v2

Inactive research model. Use the 85-node input layout in the vector, including the normalized
mean adjacency. Apply sigmoid to logit zero for subset completion and 1..n for conflict risk.
Ignore padded logits. Standardized pad shapes and routing rules limit transfer to real layouts.
Inspect per-family losses in the manifest. No production qualification or release approval.
"""
    report["packs"] = {ONNX:make(ONNX, dict(terms) | {
        FILE:(OUT/"a"/FILE).read_bytes(), "NOTICE":notice.encode(), "MODEL_CARD.md":graph_card.encode(),
        "verify_vectors.json":(OUT/"a/vectors.json").read_bytes()}, dict(common,evaluation=metrics))}
    for index, name in enumerate(MODELS):
        if not index and name != selection["preferred"]:
            continue
        decision = selection[name]
        choice = decision["choice"]
        folder = HOME/name
        lock = read(ROOT/"models"/(name+".lock"))
        rows = read(HOME/"examples/valid.json")
        preds = read(folder/"valid.json")[choice]
        vectors = [{k:rows[i][k] for k in ("prompt","chosen","rejected")} | {"gpu":preds[i]["logp"]}
                   for i in [0,2,3,12]]
        card = f"""# Circuit table advisor v2

Private offline PEFT {choice} adapter for Qwen/{name} revision {lock['revision']}.
Rank 8, alpha 16, query and value projections. Load the pinned BF16 base separately.
144 training prompts derived from three board families and 36 verified Item 633 cases.
The questions test inline node equality, nominal values, ordered citations and missing facts.
The validation choice was locked before scoring five separate human-designed families.
Item 634 verdict {report['tier3'][name]['item634']['action']}. See the manifest for errors.
Inactive research only. Do not rely on answers for electrical safety or release this adapter.
"""
        credit = f"Qwen/{name} contributors, Apache-2.0, {lock['revision']}. Base excluded.\n"
        credit += "HyperRoute Item 633, native-verified synthetic cases, Apache-2.0.\n"
        payload = {f:(folder/choice/f).read_bytes() for f in ("adapter_model.safetensors","adapter_config.json")}
        assert sha(folder/choice/"adapter_config.json") == decision["config"]
        report["packs"][PACK[index]] = make(PACK[index], terms | payload | {
            "NOTICE":(notice+credit).encode(), "MODEL_CARD.md":card.encode(), "verify_vectors.json":serialize(vectors)},
            dict(common,parent=lock,evaluation=report["tier3"][name]))
    save(HERE/"results.json", report)
    print(report["packs"])


@torch.inference_mode()
def check():
    pins = read(HERE/"results.json")["packs"]
    for name, ref in pins.items():
        assert verify(name, ref) == ref["bit_flips_rejected"]
        assert sha(PACKS/name/(name+".tar.gz")) == ref["archive_sha256"]
        folder = PACKS/name
        v = read(folder/"verify_vectors.json")
        if name == ONNX:
            session = ort.InferenceSession(str(folder/FILE), providers=["CPUExecutionProvider"])
            out, = session.run(None, {k:np.array(v[k],dtype="f") for k in ("nodes","adjacency")})
            assert np.array_equal(out, v["logits"])
        else:
            i = PACK.index(name)
            base, tok, _, lock = load(i,"cuda")
            assert read(folder/"manifest.json")["parent"] == lock
            model = PeftModel.from_pretrained(base, folder, local_files_only=True, device_map={"":"cuda"}).eval()
            assert [score(model,encode(tok,r),"cuda").tolist() for r in v] == [r["gpu"] for r in v]
            assert inventory(MODELS[i]) == lock["files"]
            del model, base
            torch.cuda.empty_cache()
        print(name, "verified, including tamper rejection and exact vector replay", flush=True)


if __name__ == "__main__":
    import sys
    if sys.argv[1:] == ["publish"]:
        publish()
    check()
