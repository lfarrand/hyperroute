# SPDX-License-Identifier: AGPL-3.0-or-later
"""Add a batch provenance sidecar to an isolated weighted capture build."""
from pathlib import Path
import sys


def insert(path, anchor, addition):
    source = path.read_text()
    if source.count(anchor) != 1:
        raise ValueError(f"expected one {anchor!r} in {path}")
    path.write_text(source.replace(anchor, anchor + addition))


src = Path(sys.argv[1]) / "src"
insert(src / "router_internal.hpp", "    void allocate_edge_cache();", "\n    unsigned capture_batch_ = 0;")
insert(src / "router_negotiate.cpp", "    const bool several = batch.size() > 1;", "\n    ++capture_batch_;")
insert(src / "forward_live.inc", "    ++samples;", '''
    std::ofstream batches("weighted-batches.tsv", std::ios::app);
    batches << samples << '\\t' << phase_open_.name << '\\t' << capture_batch_
            << '\\t' << net << '\\t' << cx.concurrent << '\\n';
    batches.close();
    if (!batches) throw std::runtime_error("failed to write weighted batch metadata");
''')
