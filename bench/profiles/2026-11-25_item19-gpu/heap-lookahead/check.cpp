// SPDX-License-Identifier: AGPL-3.0-or-later
#include "observe.hpp"
#include <iostream>

// A frozen heap containing an expanded node, a duplicate, a changed label, and another layer.
int main() {
    using namespace kr;
    using namespace detail;
    struct Node { float g{}; int parent=-1; uint8_t flags{}, dir{}, since_via{}; };
    std::vector<Node> nodes(32);
    nodes[6].flags=1;
    RadixHeap heap;
    for (auto [f,n]: {std::pair{1,6},{2,5},{2,5},{3,27},{4,9}}) heap.push(heap_key(float(f),n));
    lookahead::Window window;
    auto pop=[&](int f,int n){window.observe(heap,nodes,heap_key(float(f),n),0,1,4,4);};
    pop(0,0);
    if (heap.size()!=5) throw std::runtime_error("sampling consumed live heap");
    pop(2,5);
    nodes[27].parent=14;
    pop(3,27);
    pop(9,9);  // Changed priority only.
    pop(7,4);  // Newly discovered next to the anchor.
    pop(8,16); // Same xy as the anchor on the other layer, outside the candidate stencils.
    auto& c=lookahead::totals[0];
    if (c.samples!=1 || c.issued[0]!=3 || c.observed[0]!=5 || c.spatial_hits[0]!=4 ||
        c.node_hits[0][0]!=3 || c.label_hits[0][0]!=1)
        throw std::runtime_error("wrong lookahead credit");
    lookahead::Window next_window;
    next_window.observe(heap,nodes,heap_key(7,4),0,1,4,4);
    if(c.observed[0]!=5) throw std::runtime_error("sample crossed a window boundary");
    std::cout<<"Checked duplicate, stale, changed label/key, layer and window boundary.\n";
}
