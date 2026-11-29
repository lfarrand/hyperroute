# SPDX-License-Identifier: AGPL-3.0-or-later
"""Stage current-generation labels and decode a standalone packet into writable search memory."""
import argparse
from pathlib import Path

from instrument import change


def prepare(tree):
    src = tree / "src"
    search = src / "router_search.cpp"
    change(search, """                f(label.g); u(label.parent); u(label.seen);
                uint32_t fields; std::memcpy(&fields,&label.dir,4); u(fields);""",
           """                if (label.seen == cx.search_gen) {
                    f(label.g); u(label.parent); u(label.seen);
                    uint32_t fields; std::memcpy(&fields,&label.dir,4); u(fields);
                } else {
                    // The first successful offer initialises all search-local fields.
                    // Term, goal, neck and target bits still describe the live net.
                    f(0.0f); u(-1); u(cx.search_gen ^ 1u);
                    u(uint32_t(label.flags & ~kFlagExpanded) << 8 | uint32_t(label.pad_) << 24);
                }""")
    kernel = src / "patch_kernel.hpp"
    change(kernel, "        if ((node.fields&0x1000u)", """        if (node.seen!=p->gen) { result[0]=0; result[1]=7; return; }
        if ((node.fields&0x1000u)""")
    change(kernel, "                        int ax=px-x", """                        if (prev.seen!=p->gen) return Stop(7);
                        int ax=px-x""")

    host = src / "patch_live.mm"
    change(host, "    id<MTLBuffer> previous;\n    plane_packet::Snapshot last;\n", "")
    change(host, """        const bool reuse=input[2]==1 && !metal.last.words.empty() && metal.last.words[1]==input[1] && metal.last.words[2]==0;
        if (!reuse) { metal.previous=nil; metal.last={}; }
        plane_packet::Snapshot current{input,{}};
        auto packed=plane_packet::encode(current,reuse ? &metal.last : nullptr);""",
           "        auto packed=plane_packet::encode(input);")
    change(host, "        auto snapshot=[metal.dev newBufferWithLength:4*input.size() options:MTLResourceStorageModeShared];\n", "")
    change(host, "!packet || !snapshot || !raw", "!packet || !raw")
    change(host, "(reuse ? metal.previous : packet)", "packet")
    change(host, "[unpack setBuffer:snapshot", "[unpack setBuffer:raw")
    change(host, """        auto copy=[command blitCommandEncoder];
        if (!copy) throw std::runtime_error("scratch blit unavailable");
        [copy copyFromBuffer:snapshot sourceOffset:0 toBuffer:raw destinationOffset:0 size:4*input.size()];
        [copy endEncoding];
""", "")
    change(host, """        if (std::memcmp(snapshot.contents,input.data(),4*input.size())!=0) throw std::runtime_error("device reconstruction differs");
        if (input[2]==0) { metal.last=std::move(current); metal.previous=snapshot; }
        else { metal.last={}; metal.previous=nil; }
""", "")
    # Specialise the previous encoder to independent packets. No tile identity map or dense host copy.
    header = src / "patch_plane_packet.hpp"
    change(header, "Snapshot& current, const Snapshot* previous", "const Words& src")
    change(header, "    const auto& src = current.words;\n", "")
    start = header.read_text().index("        if (key) {")
    end = header.read_text().index("        if (mode==literal) {", start)
    change(header, header.read_text()[start:end], "")
    change(header, "        const unsigned cold=mode==constant ? 0 : mode==literal ? span.length : distinct+(span.length*bits+31)/32;\n", "")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
