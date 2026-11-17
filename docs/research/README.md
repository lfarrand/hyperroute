# Research archive

Material handed over from an earlier Grok session (2026-11-16), kept **as received** for history.
It is reference material only — nothing here is built or shipped.

| Folder | Contents |
|--------|----------|
| `grok-handover/` | `HANDOVER_PACKAGE.md`, 33 research notes (GPU kernels, RDNA/LDS, backends, router surveys) and the original `kr-router/` + `kr-gpu/` skeleton. |
| `specctra-notes/` | Four short notes on KiCad's Specctra DSN layer order, via padstacks and via-type classification. |

## Status of this material (reviewed 2026-11-16)

- The `kr-router/` skeleton does **not** route. Its placeholder output step overwrites `--output`
  with a two-line comment file and reports success; device detection always reports an AMD GPU.
  It was superseded by the CPU router at the repo root and is not built.
- The GPU `wavefront.hpp` headers have never been compiled; known issues: Metal
  `thread_index_in_simdgroup` used as a global, wave64 shift-by-64 UB, HIP `*_sync` builtins
  needing `HIP_ENABLE_WARP_SYNC_BUILTINS`, two diverging copies.
- Several notes listed in `HANDOVER_PACKAGE.md` were never delivered (AVX, Vulkan, SPIR-V, Naga,
  ClusteredReduce, buried/blind/microvia detail).
- **Licence:** this folder is not covered by the repo's AGPL-3.0 licence. It is third-party
  material kept as received, for reference only. The Specctra notes contain reconstructed KiCad
  source snippets, which remain under KiCad's licence (GPL-3.0). The router implements the
  observed *file-format behaviour* independently and uses none of this code.
- Router surveys (licences, speed-up figures) are unverified summaries.
