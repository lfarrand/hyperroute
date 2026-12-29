"""Fail closed on a wrong target or a non-reproducible arithmetic probe."""
import json
import platform
import os
import subprocess
import torch
from bases import ROOT

SEED = 1229626


def init():
    assert torch.version.hip and torch.cuda.is_available() and torch.cuda.device_count() == 1
    gpu = torch.cuda.get_device_properties(0)
    # HIP may use the generic marketing name. Join its UUID to the filtered HSA agent.
    uuid = "GPU-" + bytes.fromhex(str(gpu.uuid).replace("-", "")).decode("ascii")
    assert uuid == os.environ["ROCR_VISIBLE_DEVICES"] and gpu.gcnArchName.startswith("gfx1100")
    info = subprocess.check_output(["rocminfo"], text=True)
    assert uuid in info and "AMD Radeon RX 7900 XTX" in info and "gfx1103" not in info
    assert 23 * 2**30 < gpu.total_memory <= 24 * 2**30
    torch.use_deterministic_algorithms(True)
    torch.manual_seed(SEED)
    return gpu


def probe(dtype):
    torch.manual_seed(SEED)
    x = torch.randn((256, 256), device="cuda", dtype=dtype, requires_grad=True)
    y = (x @ x.T).float().square().mean()
    y.backward()
    assert y.isfinite() and x.grad.isfinite().all() and x.grad.norm() > 0
    return y.detach(), x.grad


if __name__ == "__main__":
    gpu = init()
    result = dict(kernel=platform.release(), torch=torch.__version__, hip=torch.version.hip,
                  rocminfo=subprocess.check_output(["dpkg-query", "-W", "-f=${Version}", "rocminfo"],
                                                   text=True),
                  gpu="AMD Radeon RX 7900 XTX", hip_name=gpu.name, uuid=os.environ["ROCR_VISIBLE_DEVICES"],
                  pci_bus=gpu.pci_bus_id, arch=gpu.gcnArchName, bytes=gpu.total_memory,
                  free_before=torch.cuda.mem_get_info()[0], seed=SEED)
    for dtype in (torch.float16, torch.bfloat16):
        a, b = probe(dtype), probe(dtype)
        assert all(torch.equal(x, y) for x, y in zip(a, b))
        result[str(dtype)] = dict(loss=a[0].item(), grad_norm=a[1].norm().item(), exact_repeat=True)
    print(result)
    (ROOT / "device.json").write_text(json.dumps(result))
