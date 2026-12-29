# BackplaneWorks source review, 29 December 2026

**Priority.** Check the drill tool before a Gerber certificate can connect two layers.
HyperRoute at `726009933` certified a connection when the manifest and tool gave opposite instructions.
[Phase BV](../../PLAN.md#595-check-the-plating-and-layer-span-of-each-drill-tool-before-certification) adds four independent checks.
This review makes no change to the checker.

## Scope and method

Parallel CLI `ultra` completed run `trun_a9856c03704240288e5b175a60ac62b8` on 29 December.
The archive contains the [prompt](PROMPT.txt) and [report](REPORT.md). Only the line ends of the report changed to LF.
The report includes the subjects of 316 commits. We checked each ID, UTC date and subject against the four GitHub comparison pages.

We compared the [27 December review](../backplane-2026-12-27/NOTES.md) with the
[public repository list](https://api.github.com/orgs/BackplaneWorks/repos?type=public&per_page=100).
We checked default branches, Git references, releases, issues, pull requests, manifests, notices, source files and tests.
The cutoff for Backplane was 08:09:39 UTC on 29 December. The dates below use UTC.

All seven repositories use `main`. The profile predates the previous review. We found no new public repository.

| Repository and source at the review commit | Commit date | Change from 27 December |
|---|---|---|
| [Backplane](https://github.com/BackplaneWorks/Backplane/tree/6db0f2fb6b1dc8a0e64dec6134deab43c5495162) `6db0f2fb6b1dc8a0e64dec6134deab43c5495162` | 2026-12-29 | [316 commits](https://github.com/BackplaneWorks/Backplane/compare/0abb90ee520ee911c5fe65c9c21f9053920980e1...6db0f2fb6b1dc8a0e64dec6134deab43c5495162) |
| [kicad-blood](https://github.com/BackplaneWorks/kicad-blood/tree/cddb648fec478bd137f0f3a4453f9aafdf4b298b) `cddb648fec478bd137f0f3a4453f9aafdf4b298b` | 2026-12-28 | [One commit](https://github.com/BackplaneWorks/kicad-blood/compare/6f6ee3b4562f21e2ffcaa7175d22b6e5a9e38fd0...cddb648fec478bd137f0f3a4453f9aafdf4b298b) |
| [Backplane_KiCad](https://github.com/BackplaneWorks/Backplane_KiCad/tree/516c414667ec7543190cbdde800dfd4179c9576f) `516c414667ec7543190cbdde800dfd4179c9576f` | 2026-11-17 | Same commit. The release uses another commit. |
| [Backplane_Enterprise](https://github.com/BackplaneWorks/Backplane_Enterprise/tree/42a447dcf5bb92db05a061c22272f6735e354ab1) `42a447dcf5bb92db05a061c22272f6735e354ab1` | 2026-12-07 | Same commit |
| [Backplane_KiCad_Library](https://github.com/BackplaneWorks/Backplane_KiCad_Library/tree/80e296356dcde21e5453b44bb4ea7aac811c0295) `80e296356dcde21e5453b44bb4ea7aac811c0295` | 2026-11-17 | Same commit and [v2026.11.17](https://github.com/BackplaneWorks/Backplane_KiCad_Library/releases/tag/v2026.11.17) |
| [kistack](https://github.com/BackplaneWorks/kistack/tree/58081a5bdfb6513918524bbd16a42a7d13b6b1ca) `58081a5bdfb6513918524bbd16a42a7d13b6b1ca` | 2026-12-22 | Same commit |
| [.github](https://github.com/BackplaneWorks/.github/tree/21dd51113f8f33b2f519aecbfc3af10587bc45ad) `21dd51113f8f33b2f519aecbfc3af10587bc45ad` | 2026-10-26 | Organization profile. No previous comparison ID. |

GitHub limits the comparison to 300 files. We compared the complete recursive Git trees at both ends by path and object ID.
We excluded directory records. Backplane added 94 files, removed 5 and changed 877. Blood added 351 and changed 562.

These counts cover final differences. They exclude changes that a later commit reversed.

We did not build or run upstream software. We copied no upstream code, boards, models, footprints or other assets.
We ran only an independent HyperRoute experiment and repository checks. We make no speed claim.

## Releases and changes

The [20 December comparison](../ai-pcb-layout-boards-2026-12-20/NOTES.md) covered an older application.
The [26 December review](../cpp-gui-roadmap-2026-12-26/NOTES.md) covered the desktop.
The 27 December review added items 506 to 517. The changes below supplement those records.

| Date | Direct evidence | Result |
|---|---|---|
| 17 Dec | [Regular fork release](https://github.com/BackplaneWorks/Backplane_KiCad/releases/tag/backplane-kicad-v10.99.0-bp.17.3) | `backplane-kicad-v10.99.0-bp.17.3` points to `b4f63751164b43e4bf4ee8a5dc11870609b915cf`. The release names KiCad `261e1b10f3e24282078273705a289f0c57aa6fd9`. The [older IPC description](https://github.com/BackplaneWorks/Backplane_KiCad/blob/516c414667ec7543190cbdde800dfd4179c9576f/BACKPLANE_IPC.md) describes 10.0.6. |
| 21 and 26 Dec | [Stable v0.17.3](https://github.com/BackplaneWorks/Backplane/releases/tag/v0.17.3) and [nightly v0.17.4-nightly.20261226.1](https://github.com/BackplaneWorks/Backplane/releases/tag/v0.17.4-nightly.20261226.1) | The stable tag resolves to `92bb84ca5cf2cba6e54f74b407d836082d895680`. The nightly resolves to `84f0dddd8638cbc6a8fcdb2b2b130896f20447b7`. Both predate this change set. |
| 27 and 28 Dec | [#3233](https://github.com/BackplaneWorks/Backplane/pull/3233), [#3244](https://github.com/BackplaneWorks/Backplane/pull/3244), [#3245](https://github.com/BackplaneWorks/Backplane/pull/3245), [#3246](https://github.com/BackplaneWorks/Backplane/pull/3246) | The viewer reads the board finish and mask color. Plot updates identify their source picture. Windows separates optional KiStack checks from edits. The editor adds events and a disk conflict check. STEP conversion keeps different opacity values separate. |
| 28 Dec | [#3264](https://github.com/BackplaneWorks/Backplane/pull/3264), [export code](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/host/src/files/export10.rs), [#3268](https://github.com/BackplaneWorks/Backplane/pull/3268) | The KiCad 10 export reports losses and display differences before confirmation. It writes a new copy. The editor also opens GerbView. The Windows change covers shell selection. |
| 28 Dec | [#3281](https://github.com/BackplaneWorks/Backplane/pull/3281), [system reader](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/host/src/kicad/system.rs), [assembly checks](https://github.com/BackplaneWorks/kicad-blood/blob/cddb648fec478bd137f0f3a4453f9aafdf4b298b/pkg/pcbnew/src/multiboard.blood) | The hub pairs `.kicad_mbsch` and `.kicad_mbasm` files. The desktop has a system page. The phone and web clients list boards. Blood has separate alignment and collision checks. |
| 29 Dec | [#3287](https://github.com/BackplaneWorks/Backplane/pull/3287), [desktop manifest](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/gpui/Cargo.toml), [installer](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/host/src/kicad/install.rs) | The [hub](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/host/Cargo.toml) and desktop specify `0.17.4`. The default build includes Blood. The installer sets `DEFAULT_BLOOD` to false. Users select Blood in Labs. |
| 29 Dec | [#3295](https://github.com/BackplaneWorks/Backplane/pull/3295), commit [667302a28](https://github.com/BackplaneWorks/Backplane/commit/667302a28fda8a449bad22833b1beb6f08a4d413) | The checker isolates a net tie to expose other paths. It now checks tool attributes and cuts. The parts check sums demand by stock identity across fitted rows. |
| 29 Dec | [Rule severity](https://github.com/BackplaneWorks/Backplane/commit/a89a248845b77e66d9cf5e7260dede2da8de6bd8), [class priority](https://github.com/BackplaneWorks/Backplane/commit/d9e1e3d8c3870f043f494a164c2ed9684f02f1d9), [position file](https://github.com/BackplaneWorks/Backplane/commit/c5fdccd1613ea5847fb6f782bb98dfa16711b574), [parts list](https://github.com/BackplaneWorks/Backplane/commit/d9ce356d01168c725db9ed5c992c136b874b6c57) | GitHub closed PRs #3182, #3181, #3243 and #3183 without a merge. Separate commits on `main` contain the changes. The [review](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/host/src/review/checks.rs) uses a 0.5 mm warning threshold for offsets from the pad group center. |

Blood uses the tag prefix `backplane-kicad-v10.99.0-`. Its releases are experimental.
[18.0](https://github.com/BackplaneWorks/kicad-blood/releases/tag/backplane-kicad-v10.99.0-bp.18.0) on 25 December used `6aed66a998e2799a4c43045d0a3c258142d1bec5`.
[18.1](https://github.com/BackplaneWorks/kicad-blood/releases/tag/backplane-kicad-v10.99.0-bp.18.1) on 27 December used `a12fecb71bf0404a6fb4df5086725e56eb098174`.
[18.2](https://github.com/BackplaneWorks/kicad-blood/releases/tag/backplane-kicad-v10.99.0-bp.18.2) on 29 December uses `e668ecac7a4797d290696c4b49f0efb694c9aef5`.

The [comparison](https://github.com/BackplaneWorks/kicad-blood/compare/cddb648fec478bd137f0f3a4453f9aafdf4b298b...e668ecac7a4797d290696c4b49f0efb694c9aef5) shows that the two branches diverge at `6f6ee3b456`.
The [main branch change](https://github.com/BackplaneWorks/kicad-blood/commit/cddb648fec478bd137f0f3a4453f9aafdf4b298b) includes board and schematic edits, imports, exports, IPC tests and [interactive routing](https://github.com/BackplaneWorks/kicad-blood/blob/cddb648fec478bd137f0f3a4453f9aafdf4b298b/pkg/pcbnew/ROUTER.md).
A change on this branch alone gives no evidence that the desktop includes it.

## Licenses and clean-room limits

We checked all 42 `Cargo.toml` files at the seven branch tips. We also checked the eight at the Blood pin.
The table separates project terms from vendor terms. A blank manifest field gives no extra permission.
Use only public behavior and independently written tests. Do not import upstream material.

| Source | Terms and limits |
|---|---|
| [Backplane](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/LICENSE), 23 manifests | MIT, i2cjak, 2026, for original code. Fifteen manifests give no separate license. These cover six hub crates, the hub, desktop, guard, voice, WASM, Gerber harness, IPC probe and two desktop stubs. The six hub crates are `bp-md`, `bp-bundled`, `bp-plat`, `bp-kicad-core`, `bp-prof` and `bp-placement`. |
| [Desktop vendors](https://github.com/BackplaneWorks/Backplane/tree/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/gpui/vendor), [hub vendor](https://github.com/BackplaneWorks/Backplane/tree/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/host/vendor), [Blood vendors](https://github.com/BackplaneWorks/kicad-blood/tree/cddb648fec478bd137f0f3a4453f9aafdf4b298b/gpui-app/vendor) | Both desktop trees list GPUI under Apache-2.0. Blade Graphics, Taffy, xim-ctext and zed-xim use MIT. xattr declares `MIT/Apache-2.0`. Backplane adds cosmic-text under MIT OR Apache-2.0 and ed25519-compact under MIT. |
| [Enterprise](https://github.com/BackplaneWorks/Backplane_Enterprise/blob/42a447dcf5bb92db05a061c22272f6735e354ab1/Cargo.toml), 11 manifests | The [root license](https://github.com/BackplaneWorks/Backplane_Enterprise/blob/42a447dcf5bb92db05a061c22272f6735e354ab1/LICENSE) and workspace specify MIT. All ten `bp-ent-` crates inherit it. They are api, bridges, codev, core, httplib, orders, push, relay, sectest and workspace. |
| [Regular KiCad fork](https://github.com/BackplaneWorks/Backplane_KiCad/blob/516c414667ec7543190cbdde800dfd4179c9576f/LICENSE.README) | GPL-3.0-or-later for the combined work. The notice lists Apache-2.0, Boost-1.0, ISC, MIT, BSD, BSD-2-Clause, BSD-3-Clause, GPL-2.0-or-later, Zlib and public domain exceptions. Demos use CC-BY-SA-4.0. The specified SPICE fixture uses CC0. |
| [Blood](https://github.com/BackplaneWorks/kicad-blood/blob/cddb648fec478bd137f0f3a4453f9aafdf4b298b/LICENSE.README), eight manifests | GPL-3.0-or-later covers the engine and original editor code. The editor and system interface give no separate Cargo license. Six vendor manifests appear above. Newstroke uses GPL-2.0-or-later with MIT and OFL-1.1 parts. Clipper2 uses Boost-1.0. FreeType uses FTL or GPL-2.0. Adobe Glyph List uses BSD-3-Clause. |
| [Library attribution](https://github.com/BackplaneWorks/Backplane_KiCad_Library/blob/80e296356dcde21e5453b44bb4ea7aac811c0295/LICENSES.md) | KiCad derivatives and STEP models use CC-BY-SA-4.0 with the [design exception](https://github.com/BackplaneWorks/Backplane_KiCad_Library/blob/80e296356dcde21e5453b44bb4ea7aac811c0295/3dmodels/LICENSE.md). The tool directory includes GPLv3, LGPLv2 and MIT texts. Roboto uses Apache-2.0. DejaVu retains its font notice. No general grant covers the custom holes, generator, integration material or artwork. Exclude all marks. |
| [KiStack](https://github.com/BackplaneWorks/kistack/blob/58081a5bdfb6513918524bbd16a42a7d13b6b1ca/LICENSE) and [bundled copy](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/deploy/kistack/LICENSE) | GitHub reports `NOASSERTION`. The text permits software use with retention of the copyright and permission notices. The American Embedded logo requires written permission. |
| [Organization profile](https://github.com/BackplaneWorks/.github/tree/21dd51113f8f33b2f519aecbfc3af10587bc45ad) | We found no public license for the profile artwork. |

The [distribution inventory](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/deploy/licenses/README.md) describes the components below.
The MIT grant does not establish the terms of a binary that links Blood.

| Component | Notice |
|---|---|
| AltiumSharp, GPUI 0.2.2 and Playwright Core | Apache-2.0. [QuickJS](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/host/cm-jail/quickjs/LICENSE) and [Dear ImGui](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/sexcrandr/third_party/imgui/LICENSE.txt) use MIT. |
| [STEP conversion](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/deploy/licenses/step2glb/NOTICE.md) | Open CASCADE 7.9.2 uses LGPL-2.1 with the Open CASCADE exception. This applies to the library. The notice gives relink instructions. |
| [Bun 1.4.4](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/deploy/licenses/bun/NOTICE.md) and CEF | Bun uses MIT. JavaScriptCore and WebKit include LGPL-2 and BSD files. TinyCC uses LGPL-2.1. CEF uses BSD-3-Clause. Chromium has separate credits. |
| Speech | Silero VAD uses MIT. The optional downloads use Apache-2.0 for sherpa-onnx, MIT for ONNX Runtime and CC-BY-4.0 for Parakeet. |
| Fonts and icons | JetBrains Mono and Noto Sans CJK JP use OFL-1.1. Spleen uses BSD-2-Clause. The CJK stroke font has OFL-1.1 and MIT terms. Lucide uses ISC with MIT for Feather. |
| [Provider marks](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/assets/providers/NOTICE.md) and [tool marks](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/assets/tools/NOTICE.md) | Simple Icons data use CC0-1.0. The notices also list MIT, CC-BY-SA-4.0, Apache-2.0, LGPL-2.1 and marks without an open grant. Trademark rights remain separate. |

**Limit.** The [release scripts](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/scripts/licenses.sh) generate platform notices for transitive crates.
We did not inspect each platform archive, runtime image, external tool or Chromium credit.
Exact terms for every delivered dependency remain unverified. This review grants no permission to redistribute them.

## Evidence and corrections to the report

| Evidence class | Source and finding | Limit |
|---|---|---|
| Directly verified primary-source fact | The [IPC guide](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/docs/kicad-ipc.md) specifies one headless server per project and a limit of two. It describes NNG, protobuf and runtime descriptors. | Without a descriptor the guide permits only Ping and GetVersion. The [edit contract](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/docs/kicad-edit.md) identifies changes outside rollback and uncertain results. Do not repeat an uncertain write. |
| Directly verified primary-source fact | The [grid router](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/host/src/kicad/kroute.rs) includes a relaxed flood after 200,000 steps. [#2954](https://github.com/BackplaneWorks/Backplane/pull/2954) and [#2957](https://api.github.com/repos/BackplaneWorks/Backplane/pulls/2957) both merged on 26 December. | The report quotes an old PR status. GitHub gives `bcd1366998393f6d26359c8b37547c4829c6ac33` for #2957. The change predates this review interval. The interval changed only comments in `kroute.rs` and a test condition in the placement crate root. |
| Directly verified primary-source fact | [Iso.lean](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/formal/gerber_iso/GerberIso/Iso.lean) adds isolation and bypass theorems. The [drill reader](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/host/src/kicad/gerber/excellon.rs) reads tool attributes. The [checker](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/native/host/src/kicad/gerber/iso_verify.rs) examines alternate paths. | The [proof description](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/docs/CERTIFIED_GERBER_NETLIST_BENCHMARK.md) excludes input conversion. The [other proofs](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/formal/lean-eda/README.md) use an intermediate model with pad rectangles and two chords per arc. |
| Directly verified primary-source fact | [Telemetry](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/docs/telemetry.md) uses an opt-out notice. The [29 December change](https://github.com/BackplaneWorks/Backplane/commit/659ee73675ea6f25560d2afa010756818c24ccb2) adds checks for release packages. | Exclude this feature. Item 286 requires offline operation. |
| Verified upstream claim | [Blood 18.2](https://github.com/BackplaneWorks/kicad-blood/releases/tag/backplane-kicad-v10.99.0-bp.18.2) reports a Windows DLL fault in 18.1. One of two references disappeared. A board update could then propose deletion. | The release reports new checks before updates. CLI exports can still omit a sheet, warn and exit successfully. Nested variables, legacy schematics and relative model paths have limits. |
| Verified upstream claim | [#3264](https://github.com/BackplaneWorks/Backplane/pull/3264) reports 57 of 57 nets on one three-sheet project with KiCad 10.0.8. | The PR excludes Mac and Windows application tests. No general 10.0.9 equivalence follows. |
| Verified upstream claim | [Placement #2830](https://github.com/BackplaneWorks/Backplane/pull/2830) reports 13.31 to 1.43 seconds for 300 generated parts. [#2837](https://github.com/BackplaneWorks/Backplane/pull/2837) compares path costs on 1,700 random boards. | The placement test excludes apply and DRC. Equal costs can give different paths. |
| Verified upstream claim | [#2957](https://github.com/BackplaneWorks/Backplane/pull/2957) reports identical tracks and vias in 162 runs. The straightening stage took 64.7 and 4.2 seconds. Total CPU time was 340 and 266 seconds. | The [17 November comparison](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/docs/kicad-route-bench.md) reports full completion on four of six cases with known targets. Some routes added DRC errors. |
| Verified upstream claim | The [Gerber benchmark](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/docs/CERTIFIED_GERBER_NETLIST_BENCHMARK.md) now lists 35 audited theorems and 14 witness files. It reports 12 of 12 synthetic cases, three of five real boards and 12 of 12 injected faults. | The previous review listed 33 audited theorems. These results do not prove the parser or Rust implementation correct. |
| Verified upstream claim | The [Blood matrix](https://github.com/BackplaneWorks/kicad-blood/blob/cddb648fec478bd137f0f3a4453f9aafdf4b298b/PARITY_MATRIX.md) reports 4,426 incremental moves and matching reports for 374 readable QA boards. The original and upgraded files gave 28,197 and 28,266 markers. | KiCad limits some lists to 499 and others to 199. Above-limit results remain unknown. The zone comparison matched 755/769 QA, 312/319 demo and 1,701/1,742 real fills by area. |
| Verified upstream claim | Blood reports 42 CPU solves and 334 RTX 5080 solves. The [simulation tasks](https://github.com/BackplaneWorks/Backplane/blob/6db0f2fb6b1dc8a0e64dec6134deab43c5495162/docs/kicad-sim-bench.md) scored 24/24. | The tasks include a correct refusal for a missing model. OpenCL field simulation gives no evidence of GPU board routing. |
| Third-party report | [Issue #3259](https://github.com/BackplaneWorks/Backplane/issues/3259), 28 December, reports a 0.5 mm bypass, a 1 mm hole across a 0.2 mm trace and demand of 15 against 12 units. | GitHub confirms the merge of #3295 on 29 December. We did not replay the upstream tests. |
| Third-party report | [Fork issue #56](https://github.com/BackplaneWorks/Backplane_KiCad/issues/56), 28 December, reports six small gaps and two overlaps near teardrops on Windows. DRC detected all eight. | The author compared 10.0.8 with `bp.17.3` on a private project. The cause remains open. |
| Third-party report | [#3305](https://github.com/BackplaneWorks/Backplane/issues/3305), 29 December, reports another KiCad download despite an installed 10.0.9. [Blood #1](https://github.com/BackplaneWorks/kicad-blood/pull/1) proposes a zero-precision fix. [KiStack #23](https://github.com/BackplaneWorks/kistack/pull/23) proposes a check with existing copper. | Both PRs opened on 27 December. Both remained open at review. |
| Unverified | Full platform parity, private benchmarks, uncapped DRC agreement, exact shipped dependencies and an independent speed or board quality comparison. | The report and source review cannot establish these claims. |

## Local experiment at 726009933

We compiled [the checker](../../../src/gerber_netlist_cert.cpp) and [exact geometry](../../../src/exact_geometry.cpp) with MinGW GCC 16.2.0, C++20 and `-ffp-contract=off`.
A temporary program called `certify_gerber_netlist` four times. It used no upstream inputs.

1. Draw the same 0.4 mm round track on two layers from (0, 0) to (4, 0) mm.
2. Put the first pin at the start on layer 1. Put the second pin at the end on layer 2.
3. Assign both pins to one net. Put a single 0.2 mm hole at (2, 0) mm.
4. Use metric decimal Excellon coordinates, tool 1 and `M30`. Omit the file function.
5. Set `TA.AperFunction` before the tool definition. Change only this attribute and the manifest type.

| Manifest | Tool attribute | Actual verdict | Required verdict |
|---|---|---|---|
| `pth` | `Plated,PTH,ComponentDrill` | `certified` | `certified` |
| `pth` | `NonPlated,NPTH,ComponentDrill` | `certified` | `inconclusive` |
| `npth` | `Plated,PTH,ComponentDrill` | `failed` (open) | `inconclusive` |
| `npth` | `NonPlated,NPTH,ComponentDrill` | `failed` (open) | `failed` (open) |

The `drills` function checks the file type and file function. It skips the tool attribute.
The manifest alone then controls the barrel. A contradictory input cannot establish either an open circuit or a connection.

The [unit tests](../../../tests/test_gerber_netlist_cert.cpp) cover separate file types, slots, missing end commands and an extra path around a net tie.
The [release manifest](../../../tools/release_manifest.py) and [freshness check](../../../tools/gerber_freshness.py) read tool attributes separately.
Neither tool supplies that decision to the exact checker. This experiment establishes a fault in the certificate path only.

The 14 tests in `[gerber-cert]` passed all 69 assertions. The four cases above are separate.
The test executable came from `0f631677a`. That commit and `726009933` have the same Git tree.

## Gap analysis

We checked all 594 item sections in the [plan](../../PLAN.md) at `72600993363e01877592ef65d08e041e4d0439c3`.
We also checked the Merge Train 26 log from `0f631677a` through `8997b0ba2d59cbd23b6d68ad3bfa20383103f59b` without a write.
The train includes worker IPC (`e11fe2305`), board checks (`7cccdeb5f`), native exports (`5c35ce2aa`), Blender (`ce2510a58`) and BGA trials (`5880920f2`).
It also covers GPU checks, memory estimates, local advice, search counts, rules and insulation.
These changes do not add the four checks below. The numbers in parentheses identify the ten proposals in the report.

| Finding | Decision | HyperRoute evidence or reason |
|---|---|---|
| Preserve unknown input bytes (1) | **Implemented** | Items 56, 65 and 400 preserve unchanged spans. |
| Fixed work limits and stable queue order (2) | **Implemented** | Items 8, 9 and 144 cover deterministic search and session checks. |
| Independent search order and worker reuse | **Planned** | Items 207 and 295 remain in progress. The train adds a private worker, cancellation, snapshots and editor events. |
| Spatial filter, exact geometry, nearest goal and relaxed reachability (3 to 5) | **Implemented** | Items 9, 10, 127, 130, 143 and 372. [The heuristic](../../../src/heuristic.hpp) checks source reachability. A reachable relaxed path gives no guarantee of a legal route. |
| Full clearance results after local edits (6) | **New** | **598**. [Save markers](../../../src/save_review_markers.cpp) detect stale results under 437. Item 470 locates errors. Neither maintains and checks all affected pairs after each edit. |
| Detect conversion loss and refuse unsafe versions (7) | **Implemented** | Items 136, 186, 198, 270 and 449 cover version checks, differences and loss of intent. |
| General fork project converter (7) | **Excluded** | Keep stock KiCad 10.0.9 as referee. No fork writer or automatic downgrade. |
| Complete schematic hierarchy (8) | **Implemented** | Items 400, 419, 422, 488 and 529. [Variant export](../../../tools/variant_fab_export.py) traverses child sheets and compares references. [The writer](../../../src/schematic_writer.cpp) rejects a missing child. |
| Shared stock and parts list identity (9) | **Implemented** | Items 199, 431, 433, 463 and 488. [Variant cost](../../../src/variant_cost.cpp) groups fitted references before it applies the board count and stock limit. The example requires 15 units. |
| Separate scenes, revision checks, plots and review markers (10) | **Implemented** | Items 412, 415, 417, 437, 451 to 454 and 470 cover source identity, stale views and selection. |
| Plating conflicts within one drill input | **New** | **595**. The local experiment separates this fault from items 270, 399, 506, 508 and 594. Item 594 concerns board edge clearance. |
| Physical nozzle contact | **New** | **596**. [Item 200](../../../src/pick_and_place_audit.cpp) compares the anchor. [Item 201](../../../src/tool_access_audit.cpp) checks vertical access. Neither checks the nozzle disk against a permitted contact area. |
| Connector fit between rigid board instances | **New** | **597**. [Item 457](../../../tools/cable_check.py) checks electrical paths. Items 443, 455 and [456](../../../src/plug_cable_transit.cpp) check the case, package and plug travel. None checks relative alignment and engagement. |
| Net-tie isolation, certificates, intervals and plot freshness | **Implemented** | Items 344 and 506 to 508. The local tie test includes a second bridge. Item 595 concerns a different input error. |
| Placement relations, floorplan approval and schematic preflight | **Implemented** | Items 46, 509, 511 and 512. The prior review already identified them. |
| Placement candidate reduction | **Planned** | Item 510 remains in progress. |
| Interactive copper changes, existing tracks, pairs and zone checks | **Implemented** | Items 6, 57, 365, 414, 425, 436, 448, 474 and 548. The fork issue reinforces the need for checks after refill. |
| Class priority, rule comparison and fabrication floors | **Implemented** | Items 65, 374, 398, 440 and 592 preserve and compare rule data. A fork IPC setter falls outside this scope. |
| Co-edit, undo, rollback limits and worktree selection | **Implemented** | Items 415, 483 and 516. Keep an uncertain write separate from a confirmed rollback. |
| SPICE, rigid-flex, field extraction, STEP and appearance | **Implemented** | Items 402 to 405, 442, 444, 513 to 515 and 517. These items do not imply parity with every upstream engine. |
| External field tools, GPU validation, native format output and Blender | **Planned** | Items 490, 536, 546, 560 and 561 remain in progress at the base. Train 26 advances 490, 536 and 546. |
| Agent suggestions and local queries | **Implemented** | Items 409, 434 and 441 keep advice separate from edits. Item 586 covers approved examples. |
| Local model advice | **Planned** | Items 587 to 589 cover these functions. Train 26 connects the selection inspector to item 587. |
| Private orders, cloud accounts, telemetry, mobile chat, remote terminals, unrestricted agent writes and branded assets | **Excluded** | These require external services, exceed local EDA scope or conflict with item 286 and the clean-room limit. |
| Unverified speed claims, direct solver ports and an upstream binary dependency | **Excluded** | No comparable benchmark or requirement justifies them. Keep the CPU verifier and stock KiCad checks. |
