"""Compare the private Pro run's two NF4 forward paths on synthetic inputs.

Use an isolated Python process with bitsandbytes 0.51.0 and gfx1100.
No weights, training rows, prompts or model outputs are needed.
"""

import json

import bitsandbytes as bnb
import bitsandbytes.backends.cuda.ops as ops
import torch


@torch.no_grad()
def check():
    assert bnb.__version__ == "0.51.0"
    assert torch.version.hip and torch.cuda.device_count() == 1
    assert torch.cuda.get_device_properties(0).gcnArchName.startswith("gfx1100")
    torch.use_deterministic_algorithms(True)
    torch.manual_seed(1229626)
    original = ops._gemm_4bit_custom_max_m
    rows = []
    try:
        for k, n in ((4096, 4096), (4096, 1024), (4096, 12288), (12288, 4096)):
            weight = torch.randn((n, k), device="cuda", dtype=torch.bfloat16) * 0.01
            packed, state = bnb.functional.quantize_4bit(weight, quant_type="nf4")
            dequant = bnb.functional.dequantize_4bit(packed, state)
            for m in (1, 2, 12, 128, 256, 512):
                x = torch.randn((m, k), device="cuda", dtype=torch.bfloat16)
                reference = torch.nn.functional.linear(x, dequant)
                ops._gemm_4bit_custom_max_m = original
                native = bnb.matmul_4bit(x, packed.t(), quant_state=state)
                ops._gemm_4bit_custom_max_m = 0
                fallback = bnb.matmul_4bit(x, packed.t(), quant_state=state)
                rows.append(
                    dict(
                        M=m,
                        K=k,
                        N=n,
                        default=float((reference - native).abs().max()),
                        fallback=float((reference - fallback).abs().max()),
                    )
                )
                assert torch.equal(reference, fallback)
    finally:
        ops._gemm_4bit_custom_max_m = original
    return rows


if __name__ == "__main__":
    print(json.dumps(check(), indent=2))
