# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Generate small qualification models locally. Do not distribute the output."""
from pathlib import Path


def graph(path, op="MatMul", *, mixed=False):
    from onnx import TensorProto, helper as h

    def tensor(name, columns):
        return h.make_tensor_value_info(name, TensorProto.FLOAT, ["nodes", columns])

    nodes = [h.make_node(op, ["edges", "features"], ["neighbors"]),
             h.make_node("Relu", ["neighbors"], ["embedding"]),
             h.make_node("MatMul", ["embedding", "weights"], ["scores"])]
    model = h.make_model(h.make_graph(
        nodes, "neighbors", [tensor("edges", "nodes"), tensor("features", 2)],
        [tensor("embedding", 2), tensor("scores", 1)],
        [h.make_tensor("weights", TensorProto.FLOAT, [2, 1], [0.5, -0.25])]),
        opset_imports=[h.make_opsetid("", 17)], ir_version=9)
    if mixed:
        model.graph.node.append(h.make_node("Det", ["edges"], ["determinant"]))
        model.graph.output.append(h.make_tensor_value_info("determinant", TensorProto.FLOAT, []))
    path.write_bytes(model.SerializeToString(deterministic=True))


def language(path):
    """Fit a one-block Llama readout to the four item 587 training sentences."""
    import gguf
    import numpy as np

    corpus = ("divider alone check the upper resistor",
              "divider example compare the upper resistor",
              "selection alone inspect selected pins",
              "selection example review selected pins")
    space = "\u2581"
    words = sorted(set(" ".join(corpus).split()))
    pieces = sorted(set("".join(words) + space) |
                    {space + w[:i] for w in words for i in range(1, len(w) + 1)})
    tokens = ["<unk>", "<s>", "</s>"] + ["<0x%02X>" % n for n in range(256)] + pieces
    writer = gguf.GGUFWriter(path, "llama")
    width = 64
    writer.add_name("Local circuit fixture")
    writer.add_file_type(0)
    writer.add_context_length(128)
    writer.add_embedding_length(width)
    writer.add_block_count(1)
    writer.add_feed_forward_length(width)
    writer.add_head_count(1)
    writer.add_layer_norm_rms_eps(1e-5)
    writer.add_tokenizer_model("llama")
    writer.add_token_list(tokens)
    writer.add_token_types([2, 3, 3] + [6] * 256 + [1] * len(pieces))
    writer.add_token_scores([float(len(t)) for t in tokens])
    writer.add_bos_token_id(1)
    writer.add_eos_token_id(2)
    writer.add_unk_token_id(0)
    writer.add_add_bos_token(True)
    rng = np.random.default_rng(621)
    emb = rng.standard_normal((len(tokens), width))
    gate, up, down = rng.standard_normal((3, width, width)) / width ** 0.5

    def norm(x):
        return x / np.sqrt((x * x).mean(axis=-1, keepdims=True) + 1e-5)

    # Zero queries and keys give uniform causal attention. Fit the next word
    # after each two-word prompt and after each subsequent word, including EOS.
    states, labels = [], []
    for sentence in corpus:
        ids = [1] + [tokens.index(space + w) for w in sentence.split()] + [2]
        for i in range(3, len(ids)):
            x = emb[ids[i - 1]] + norm(emb[ids[:i]]).mean(axis=0)
            g = gate @ norm(x)
            states.append(norm(x + down @ (g / (1 + np.exp(-g)) * (up @ norm(x)))))
            labels.append(ids[i])
    readout = np.linalg.lstsq(states, np.eye(len(tokens))[labels], rcond=None)[0].T
    tensors = {"token_embd": emb, "output_norm": np.ones(width), "output": readout,
               "blk.0.attn_norm": np.ones(width), "blk.0.ffn_norm": np.ones(width),
               "blk.0.attn_q": np.zeros((width, width)), "blk.0.attn_k": np.zeros((width, width)),
               "blk.0.attn_v": np.eye(width), "blk.0.attn_output": np.eye(width),
               "blk.0.ffn_gate": gate, "blk.0.ffn_down": down, "blk.0.ffn_up": up}
    for name, values in tensors.items():
        writer.add_tensor(name + ".weight", np.ascontiguousarray(values, dtype=np.float32))
    writer.write_header_to_file()
    writer.write_kv_data_to_file()
    writer.write_tensors_to_file()
    writer.close()


if __name__ == "__main__":
    graph(Path("graph.onnx"))
    language(Path("advice.gguf"))
