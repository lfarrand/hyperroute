# First-seed input and return on one wire model

On 28 November 2026 all 48 sampled video commands round-tripped in both directions. The 24 full-tile commands used 626,676 input bytes and 349,796 return bytes. The 24 first-ring commands used 183,948 and 33,124 respectively. The comparison below uses occupied fixed result slots and 32-bit geometry masks for the original return. All figures exclude the separate diagnostic snapshot. [Per-command byte ledger](seed_combined_wire.csv)

| Arm | Phase | Original input B | Original occupied return B | Combined input B | Packed return B | Both directions B |
|---|---|---:|---:|---:|---:|---:|
| Full | Negotiation | 316,540 | 1,332,064 | 307,908 | 175,344 | 483,252 |
| Full | Second chance | 335,216 | 1,326,904 | 318,768 | 174,452 | 493,220 |
| Ring | Negotiation | 97,480 | 171,408 | 92,720 | 17,112 | 109,832 |
| Ring | Second chance | 99,136 | 149,736 | 91,228 | 16,012 | 107,240 |

Each arm starts with its own empty 1,024-slot content dictionary. Each command sends the 16 dictionary-control bytes, the original 16-byte wire header and the first 104 bytes of the search header. Q1 replaces the remaining 16 search-header bytes and every original seed-key word. It keeps the entire captured queue and the first excluded key when present. The receiver expands Q1 before interpreting any original offsets. The balance of the retained-field packet, including the separate bound command and its header, follows once. Reconstructing the original input and expanding it reproduced every original wire and dense capture. The retained dictionary sees only the sampled windows. [Queue format](seed_queue_codec.md) · [Retained-field policy](seed_field_reuse.md)

The return has a single 12-byte sparse header, variable-sized row bodies including their direction and literal directories, and one byte per proposed row of directed geometry requests. The first row occupies the low byte of its word. Up to three zero bytes complete the last word. Each call provides the input and return extents separately. This format needs no extra envelope or per-row offsets. The output decoder reproduced the archived rows, probes and geometry words for all 8,662 proposals and 24,549 offers. In full window 4,956 the wire included 480 rows, of which the host discarded 258 containing 1,058 offers. That command used 25,500 input and 24,392 return bytes. [Sparse row representation](seed_return_codec.md) · [Packed masks](seed_request_packing.md)

From this directory run `python3 -B seed_combined_wire.py | cmp - seed_combined_wire.csv` and `python3 -B -m unittest seed_combined_wire_test`. Tests include truncated inputs and returns, malformed queue headers, stale epochs, retry after rejection and nonzero padding. These offline byte counts do not supply native transfer or execution times. [Wire model](seed_combined_wire.py) · [Tests](seed_combined_wire_test.py)
