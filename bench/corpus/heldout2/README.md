# Second sealed set (item 284)

Only Lee Farrand can open this set for item 225 and subsequent default decisions.
Follow the [item 134 protocol](../../../docs/BENCHMARKS.md#item-134-variant-matrix-and-sealed-evaluation).
Before access, log the frozen proposal, control and pass criteria.
Require one valid pair per board and zero new DRC violations.
Log each attempt, including failures. Do not use the set for development.
Retire the set if it informs development.

The [manifest](manifest.json) records the access rule in the first source entry.
It also records the original file paths, commits, SHA-256 values, rules and geometry.
[corpus.json](corpus.json) lists the inputs for the harness.
The 20 public designs and their project files retain their upstream MIT licenses.
See the [copyright notices](licences/NOTICES.md).

On 28 December 2026, KiCad 10.0.9 opened all 20 boards. No router ran.
The checks used names, repositories and hashes from the other corpora and benchmark records.
The geometry checks used the eight KiCad demos and the six public corpora.
For the first sealed set, the comparison used only its manifest.

Run `python tools/heldout_corpus.py check` from the repository root to verify both sets.
The check permits nine unchanged records that already named the first set at `930db4da9`.
No record can name a board from the second set.
