"""Freeze validation choice for both bases before scoring synthetic test families."""
import json
from statistics import mean
from bases import ROOT, MODELS, sha

result = {}
for name in MODELS:
    folder = ROOT / "adapters" / name
    valid = json.loads((folder / "valid-cuda.json").read_text())
    scores = {k: (sum(a > b for a, b in v), mean(a-b for a, b in v)) for k, v in valid.items()}
    choice = max(("sft", "dpo"), key=lambda k: scores[k])
    result[name] = dict(choice=choice, valid_correct_and_mean_margin=scores,
                        adapter=sha(folder / choice / "adapter_model.safetensors"))
path = ROOT / "selection.json"
data = json.dumps(result, sort_keys=True)
if path.exists():
    assert path.read_text() == data
else:
    path.write_text(data)
    path.chmod(0o444)
print(data)
