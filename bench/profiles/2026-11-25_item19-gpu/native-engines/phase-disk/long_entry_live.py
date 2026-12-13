# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use the native Metal result in one qualifying live negotiation window per graph-size band."""
import argparse
from pathlib import Path
import shutil
from long_entry_capture import prepare as capture
from instrument import change


def prepare(tree):
    capture(tree, remaining=True)
    here = Path(__file__).resolve().parent
    src = tree / "src"
    for name in ("entry_metal.hpp", "entry_metal.mm"):
        shutil.copyfile(here / name, src / name)
    root = src / "entry-indexed"
    index = root / "native-engines/indexed-search"
    index.mkdir(parents=True)
    for name in ("batch.hpp", "layout.hpp"):
        shutil.copyfile(here.parent / "indexed-search" / name, index / name)
    (root / "forward-batches").mkdir()
    shutil.copyfile(here.parents[1] / "forward-batches/window.hpp", root / "forward-batches/window.hpp")
    change(index / "batch.hpp", "        Job j = load(file);", """        add_job(load(file));
    }

    void add_job(Job j) {""")
    cmake = tree / "CMakeLists.txt"
    with cmake.open("a") as out:
        out.write("""
target_sources(kr_core PRIVATE src/entry_metal.mm)
set_property(TARGET kr_core PROPERTY OBJCXX_STANDARD 20)
set_source_files_properties(src/entry_metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc;-ffp-contract=off"
    COMPILE_DEFINITIONS "HR_INDEXED_PRIVATE_ROOT;HR_INDEXED_PACKED_MIN;HR_INDEXED_LAZY_STATE;HR_INDEXED_SEED_LIST")
""")
    search = src / "router_search.cpp"
    change(search, '#include "live_queue_trace.hpp"', '#include "live_queue_trace.hpp"\n#include "entry_metal.hpp"')
    p = src / "forward_live.inc"
    text = p.read_text().replace("cells > 65536 && cells <= 131072 ? 2u : 0u", """cells > 65536 && cells <= 131072 ? 2u :
    cells > 131072 && cells <= 262144 ? 4u : cells > 262144 && cells <= 524288 ? 8u : 0u""")
    text = text[:text.index("    ++forward_calls_;")] + text[text.index("    words.reserve"):]
    text = text[:text.index("\n}\nauto compare_gpu=")] + """
    const auto answer = entry_search::solve(words);
    auto global = [&](uint32_t c) {
        if (c >= static_cast<uint32_t>(fw*fh*nl_)) throw std::logic_error("invalid Metal node");
        return static_cast<int>(idx(c/(fw*fh), rx0+c%fw, ry0+(c/fw)%fh));
    };
    for (uint64_t key : answer.accepted_keys) {
        accepted.accepted((key & 0xffffffff00000000ull) | static_cast<uint32_t>(global(uint32_t(key))));
    }
    cx.expansions += static_cast<long long>(answer.accepted_keys.size());
    cx.met_edge = answer.edge;
    path.clear();
    for (auto it=answer.reversed_path.rbegin(); it!=answer.reversed_path.rend(); ++it) path.push_back(global(*it));
    ++forward_calls_;
    ++forward_done_;
    forward_expansions_ += answer.accepted_keys.size();
    std::fprintf(stderr, "hr_entry_metal %u %zu %zu %d %zu\\n", ordinal, words.size()*sizeof(uint32_t),
                 answer.accepted_keys.size(), int(cx.met_edge), path.size());
    return !path.empty();
}
"""
    # Leave CPU search and all remaining windows on the original path.
    start, end = text.index("std::vector<uint32_t> reply;"), text.index("if (eligible) {")
    p.write_text(text[:start] + "std::vector<uint32_t> words;\n" + text[text.index("auto local=",start):end] + text[end:])
    data = search.read_text()
    start = data.index("        if (verify_gpu) {")
    end = data.index("        accepted.accepted(top);", start)
    search.write_text(data[:start]+data[end:])
    change(search, "            compare_gpu(true);\n", "")
    change(search, "    compare_gpu(false);\n", "")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    prepare(parser.parse_args().tree)
