// SPDX-License-Identifier: AGPL-3.0-or-later
// Entries use uint2(vertex ID, positive priority bits). Preserve duplicate pending keys.
bool earlier(uint2 a,uint2 b) { return a.y<b.y || (a.y==b.y && a.x<b.x); }

void enqueue(device uint2* heap,device uint& size,uint2 key) {
    uint child=size++;
    while (child) {
        uint parent=(child-1)/2;
        if (!earlier(key,heap[parent])) break;
        heap[child]=heap[parent];
        child=parent;
    }
    heap[child]=key;
}

void retire(device uint2* heap,device uint& size) {
    uint2 last=heap[--size];
    if (!size) return;
    uint parent=0;
    for (uint child=1;child<size;child=2*parent+1) {
        if (child+1<size && earlier(heap[child+1],heap[child])) ++child;
        if (!earlier(heap[child],last)) break;
        heap[parent]=heap[child]; parent=child;
    }
    heap[parent]=last;
}
