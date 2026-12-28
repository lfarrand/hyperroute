// SPDX-License-Identifier: AGPL-3.0-or-later
// Shared by GLSL and CUDA. Each invocation owns one result slot.
if (i >= data[0]) return;
uint base = 1u + 3u * i;
uint best = 0u;
uint winner = 1024u;
for (uint j = data[base]; j < data[base + 1u]; j += 2u) {
    uint token = data[j];
    uint weight = data[j + 1u];
    if (weight > best || (weight == best && token < winner)) {
        best = weight;
        winner = token;
    }
}
data[base + 2u] = winner;
