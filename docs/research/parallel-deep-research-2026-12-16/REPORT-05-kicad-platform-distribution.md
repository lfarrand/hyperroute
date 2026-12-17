# KiCad 10–11 Router Integration and Distribution Roadmap

## Executive Summary

**As of 16 December 2026.** The recommendations below are engineering judgments, not measured performance claims. Dates on living manuals are the access context, not necessarily their publication dates.

- **Treat KiCad 11 as imminent, not hypothetical:** KiCad 10 shipped on **20 March 2026**; 10.0.9 was announced on **12 December**. KiCad 11.0.0 RC1 was available by **16 December**, with final release dependent on critical issues. Start RC testing now. [5] [10] [6] (release-candidate announcement).
- **Use IPC, not SWIG, for the integration:** SWIG was deprecated in KiCad 9 and is planned for removal in 11; the official Python bindings say it has been removed. Keep a separate native command-line interface, and test a 10-compatible adapter and an 11 adapter against real hosts. [14] [3] (bindings repository).
- **Do not mistake headless IPC for a library:** KiCad 10 requires a running GUI for IPC; 11 adds `kicad-cli api-server`, but the server is still a KiCad process. A router that must operate without KiCad needs its own file-based path. [2] (API limitations).
- **Preserve projects, not just copper:** Board format versions are **20241229** for 9 and **20260206** for 10. Custom rules, project settings, net classes and stackup can change routing validity. Unknown constructs must be preserved or cause a safe refusal. [11] [37] (older-version export guidance).
- **Make KiCad the acceptance oracle:** Run baseline and candidate DRC with the same KiCad build, project, rule settings, variables and refill policy. `--exit-code-violations` returns **5** for violations, but an existing-violation project needs a carefully compared JSON baseline, not a simplistic zero-count check. [4] (KiCad 10 CLI).
- **Use PCM for discovery, with honest compatibility bounds:** Submit a schema-v2 package with `runtime: ipc`, tested version bounds, public source, a public ZIP and SHA-256. A native executable can be launched by the IPC plugin system, but a portable three-platform PCM bundle must be proved rather than assumed. [1] [1] [2] (add-on policy).
- **Earn installation trust separately on each OS:** Sign Windows binaries, notarize Developer ID-signed macOS releases, and test Linux portability on actual supported distributions. A signature is not a guarantee that Windows SmartScreen will immediately trust a new download. [21] [22] [23] (Microsoft signing guidance).
- **Publish a support matrix, not a promise of universal parity:** KiCad's API and rule model are growing. Feature-gate reads and writes, disclose unsupported constraints, and leave the input untouched on uncertainty. [2] [5] (2026 KiCad development summary).

## Release and File Compatibility

**Takeaway:** The transition window is already open. Run 10 and 11 tests in parallel, and regard a new major version as a file-semantics change as well as an API change.

The **2025–26 record** is different from earlier plans. KiCad 9 introduced the IPC API in 2025; its release announcement anticipated schematic support during the version-10 development cycle. The current developer documentation says plugin support in the schematic editor arrives in **11**, not 10. The earlier announcement is useful historical context, not a current compatibility guarantee. Jon Evans's FOSDEM 2025 talk describes the original IPC motivation and roadmap. [38] [2] [13]

KiCad's 1 December 2026 review targeted early 2027 for 11; the later RC1 announcement says release is soon unless testing finds critical issues. Neither statement is a final-release date. Pin exact builds in CI, including at least 10.0.9 and 11 RC1, then add the final release when available. Treat nightly as a moving target, not as a numbered promise. [5] [6] [10]

| Artifact | What is established | Router action |
|---|---|---|
| `.kicad_pcb` | KiCad's downgrade guidance identifies board format **20241229** for 9 and **20260206** for 10; later development changes use newer dated formats. | Version the parser, retain unknown subtrees and identifiers where safe, and refuse unsupported edits. Test semantic round trips, not only parse success. |
| `.kicad_pro` | Project settings and net-class context are separate from the board; the downgrade documentation treats project settings separately. | Copy and test the matching project, including variables and rule settings. Do not invent a universal project-format version from the board header. |
| `.kicad_dru` | Custom design rules live separately; KiCad 9 and 10 document `(version 1)`. A shared header does **not** prove identical accepted constraints. | Carry the file with the project, preserve unfamiliar rules, and validate with the target KiCad version. |

KiCad generally opens older files but an older major version generally cannot open a file saved by a newer one. KiCad 11 development adds export to older formats; this is an explicit conversion, not a guarantee that every newer object survives without loss. The downgrade developer guide describes separate handling for board, project and custom-rule formats and shows `kicad-cli project downgrade ... --target 10.0 --dry-run`; check that the installed 11 build actually exposes it, inspect diagnostics, and do not replace the original. [12] [11] [11] [5]

The **10 graphical rule editor** uses the existing textual custom-rule language; it is not permission to ignore the `.kicad_dru` file. KiCad 10 also introduced time-domain tuning. In the 11 development line, net chains can span parts and participate in net classes, DRC and length tuning; stackup has frequency-dependent dielectric models; microvia stacks are supported. The nightly PCB manual documents `microvia_aspect_ratio` and `microvia_stack_depth`: the latter is a maximum stack depth, with its own DRC check. These are examples, **not an exhaustive 9-to-11 rule diff**. [39] [12] [5] [37]

A router needs to distinguish board minima, effective net-class values, contextual custom-rule conditions and rule-area restrictions; a single global clearance or width is not an equivalent rule engine. In particular, validate clearance and hole interactions, widths and via geometry, layer restrictions, length/skew or time-domain requirements, zone connections and relevant exclusions. For a rule the router cannot evaluate, either constrain its edits to a defensible supported subset and run KiCad DRC, or refuse the operation with a clear diagnostic. DRC after routing is an essential backstop, not proof that every functional requirement, such as impedance or signal integrity, was optimized.

**Migration test:** clone a complete project; route only the copy; reopen it in the same host version; refill, run DRC and compare the result. Include fixtures for blind/buried and microvias, zones, locked items, net-class combinations, custom rules, arcs and unrecognized future syntax. Check unchanged object UUIDs and semantic properties. Never auto-upgrade a user's only source file.

## IPC API and Plugin Lifecycle

**Takeaway:** IPC provides a supported process boundary, but its method coverage and required host version must be tested independently of the Python package version.

The developer guide says KiCad 9/10 IPC communicates with a running GUI and has no IPC plotting/export; use `kicad-cli` separately for those tasks. KiCad 11 adds a headless API server and output capabilities. It does **not** turn KiCad into an embeddable standalone library. The 2026 development review describes broader 11 API coverage, including design rules, libraries, jobs and schematic-related objects, but does not promise complete parity for each operation. [2] [5]

| Capability | Evidence and engineering consequence |
|---|---|
| Board geometry and connectivity | The official binding exposes board items; 0.7.0 added item lookup, groups and connected-item/net queries, with some calls requiring 10.0.1. Test tracks, arc tracks, vias, pads, footprints and zones individually; don't equate an object class with complete writable-property coverage. [3] |
| Selection | Board API supports manipulating selection; resolve selection against stable identities and define behavior for an empty selection. Do not silently route the whole board. [16] |
| Commit and undo | `begin_commit`, `push_commit` and drop/cancel group changes into a single undoable operation. Test cancellation and failure paths as well as undo/redo. [17] |
| Zones | The API exposes zones and refill; KiCad 11 documentation describes optional per-zone selection. Refill may take a long time or return busy; wait for completion before verification. Confirm the exact signature on the chosen host/binding combination. [15] |
| Net classes, rules and stackup | Bindings added stackup wrappers in 0.8.0; official API reference marks retrieval of design rules with KiCad 11. Effective net-class queries and complete editable-rule coverage need method-level tests. Do not infer full rule support from the presence of one getter. [3] [16] |
| DRC | The cited IPC overview does not establish an equivalent complete DRC invocation/report contract for both releases. Use the documented CLI DRC path as the portable test harness; feature-detect any newer API method before relying on it. [2] [4] |

For the interactive plugin, enable KiCad's API server, read the launch-provided `KICAD_API_SOCKET` and `KICAD_API_TOKEN`, and bind work to the correct open document. Unix-domain sockets are used on Linux/macOS and a named pipe on Windows. A second KiCad instance may use a different endpoint. If the token changes or the server disappears, cancel or restart the operation rather than applying a stale result to another board. [2] [2]

An appropriate transaction is: capture a snapshot and relevant selection; compute outside the GUI; verify that the board has not changed underneath the computation; begin a commit; apply only intended objects; validate outcomes; push one labeled commit or drop it on failure. Test what each host actually does when an exception, disconnect or timeout interrupts the transaction: an intended rollback is not a verified atomicity guarantee. Handle API-busy responses with bounded retry and cancellation rather than blocking the UI indefinitely. Protocol buffers and NNG are the underlying technology; KiCad's API policy says deprecated messages and fields remain supported for at least one major version after deprecation, not that new features exist on old servers. [7] [40] [7]

The official `kicad-python` repository distinguishes released bindings from development builds and recommends checking host compatibility. Version **0.7.0** was released on 17 April 2026 and **0.8.0** on 30 August; PyPI's dated history lists **0.9.3 on 1 December 2026**. Pin a tested dependency range and record both binding and KiCad versions. For 11-only features, a source build may be needed when the released binding does not expose them; pin its commit and submodule rather than installing an unspecified development head. [3] [18] [9]

SWIG was deprecated in 9. The developer page describes removal as the current plan for 11, while the official bindings repository describes the 11 removal more definitively. In practical terms, ship no 11 path that requires `pcbnew` SWIG. Maintain a 10 legacy adapter only if a concrete user need justifies it, and mark its end of support. [14] [3]

## Packaging and Discovery

**Takeaway:** Separate the *in-editor discovery and launch experience* from the native engine's cross-platform distribution, while making their version relationship explicit.

KiCad's add-on documentation defines a ZIP with `metadata.json` and content directories; the optional PCM icon is **64×64 pixels**. Schema **v2 is for KiCad 10+**; packages using only v1-recognized types can also be served to older KiCad. Use a unique reverse-DNS identifier and `type: plugin`; specify a tested minimum and, if 11 is not validated, an appropriate maximum. Set each plugin version's `runtime` to `ipc`: if omitted, KiCad assumes legacy SWIG. [1] [1] [1] [1]

Do not confuse two JSON contracts. PCM's `metadata.json` describes the package, versions and download. The IPC plugin's `plugin.json`, placed in a plugin subdirectory, registers actions and follows the separate API plugin schema. Repository metadata must contain a publicly accessible archive URL and its SHA-256; KiCad explicitly says the `download_*` fields belong in submitted repository metadata, not the copy inside the archive. Supply English descriptions, an issue-tracking source location, tested dependency information and a clear first-run diagnostic. [2] [1] [1] [1]

**Two workable architectures:**

1. A small Python IPC adapter calls an installed C++ engine. Declare and pin the Python dependencies, locate the engine without assuming a shell-specific `PATH`, and show the user the exact version and installation instructions if it is absent. This reduces the PCM archive's native-platform burden but introduces a two-install/version-mismatch failure mode.
2. An executable IPC plugin speaks the API directly or launches the engine. KiCad documents executable plugins with an arbitrary command line, as well as Python plugins. A bundled multi-architecture design is plausible, but the cited policy does not establish a universal per-platform binary-selection or permission-preservation mechanism. Prototype installation, update, permissions and launch on all three OSs before promising a single ZIP. [2]

For Python, KiCad creates a **per-plugin virtual environment**, installs declared dependencies in the background, and may delay toolbar appearance until setup succeeds. On Windows/macOS the bundled interpreter is used by default; Linux defaults to the first Python on `PATH`. Test offline or restricted-network failure, incompatible Python, permission errors, upgrading the dependency, and recreation of the environment. Since KiCad 10.0.1, plugin stdout/stderr is surfaced through the editor's warning system; document that route and the `KICAD_API` trace procedure rather than asking users to guess. [2] [2] [2]

The official repository requires open-source packages, and code packages must satisfy its GPL-compatibility policy. **AGPL-3.0 is not an automatic rejection, but neither is acceptance established.** The FSF says GPLv3 and AGPLv3 code can be combined under their section-13 permissions while also noting that they are not strictly interchangeable licenses. Disclose the exact SPDX expression, all bundled dependencies and corresponding source, and ask KiCad maintainers to confirm the proposed package under their policy. GPLv2-only compatibility is a separate question. This is not legal advice. [1] [19] [20]

After a clean installation test, submit the metadata to `kicad/addons/metadata`, in a directory named for the identifier. The public-facing repository is generated; the documentation says not to submit its merge request there. If the plugin connects to a commercial service, KiCad asks publishers to contact the team first. A local open-source router need not be described as a commercial service merely because users might use it commercially. [1] [1]

## CLI Verification and Upgrade Workflow

**Takeaway:** Test the native CLI and the plugin as different entry points, but judge their resulting projects with the same version-pinned KiCad checks.

A minimal 10.x check on a copied, complete project is:

```sh
kicad-cli version --format about
kicad-cli pcb drc --format json --refill-zones \
  --exit-code-violations --output before.json work/board.kicad_pcb
# Run the router on the copy, preserving project and custom-rule files.
kicad-cli pcb drc --format json --refill-zones \
  --exit-code-violations --output after.json work/board.kicad_pcb
```

The KiCad 10 CLI manual documents `report` and `json`, explicit severity flags, `--all-track-errors`, optional schematic parity and variable overrides. With `--exit-code-violations`, **0 means no reported violations and 5 means violations**; treat other nonzero outcomes as infrastructure or command failures, not as clean boards. Check stderr, report existence and JSON parsing too. `--refill-zones` refills for the check but does **not** save the board unless `--save-board` is also used. Test on copies when saving. [4] [4] [4]

For the existing zero-new-DRC gate, compare pre- and post-route violations rather than asserting exit 0 if the input already contains violations. Define policy explicitly for error versus warning, exclusions, unconnected items and schematic parity. Use normalized violation type, involved item identifiers and location where the report supports them, preserving multiplicity: a count alone can hide one new violation offset by one removed violation. If an item was deliberately replaced and identity changes, map it carefully; ambiguous matching should fail closed or require human review. These comparison rules are engineering recommendations, not a claim that KiCad guarantees a stable JSON schema or canonical violation identity across releases.

Run each comparison within the **same** pinned KiCad version. Separately report 10-versus-11 changes, because new checks and different rules can change the baseline without a router regression. Include a clean board, a board with pre-existing DRC findings, one intentionally introduced clearance error, an unconnected-net case, zones with stale fills, a custom-rule failure and a malformed/missing project. Assert that each negative fixture really fails. Repeat on Windows, macOS and Linux, and test both plugin-generated and native-CLI-generated results.

`kicad-cli pcb upgrade` converts an older board to the current native format. It is not an in-place-safe downgrade mechanism; use copies and inspect the installed command's options. `jobset run` can automate predefined output jobs and `--stop-on-error` stops subsequent jobs after failure. For 11, exercise `kicad-cli api-server` separately from the 10 GUI-backed test; the nightly manual also lists commands beyond the 10 command set. Pin CI artifacts and capture `version --format about` alongside reports. [4] [4] [8]

A plugin test must additionally cover selection scope, one-step undo, cancellation, concurrent user edits, server restart, missing binary and zone-fill completion. A CLI test must cover output paths, a read-only input, non-ASCII paths, an absent `.kicad_dru`, unsupported format versions and useful nonzero error reporting. Neither entry point should overwrite an original board on a failed run.

## Native Distribution and Supply Chain

**Takeaway:** Choose one dependable direct-download path per operating system first; package-manager listings multiply reach only after the artifacts install and upgrade reliably.

| Platform/channel | Recommended first release | Conditions and risks |
|---|---|---|
| Windows | Signed, timestamped x86-64 executable or installer; add ARM64 when built and tested. | Microsoft says EV certificates no longer confer an immediate SmartScreen bypass. Verify identity, reputation and actual first-download experience; do not promise warning-free installation. [21] |
| macOS | Developer ID-sign the executable/package, submit for notarization, and staple the ticket where applicable; test on Intel and Apple silicon. | Apple documents universal binaries and notarization. A universal binary is useful, but every bundled native component must also support the chosen architectures. [41] [22] |
| Linux | Provide a tested portable binary or AppImage for each supported architecture; publish distro requirements. | AppImage is a distribution format, not a compatibility guarantee. Build against an appropriate old baseline and bundle needed libraries; test actual target systems. [23] [24] |
| Package managers | Publish versioned immutable releases and checksums, then submit manifests/formulae as capacity permits. | Review and inclusion are controlled by each community; a direct download remains the fallback. [31] [32] |

For Windows, compare Azure Artifact Signing and the SignPath Foundation on eligibility, identity, ongoing cost and publisher presentation. Azure's offering was formerly Trusted Signing; identity validation and account eligibility are prerequisites. SignPath's free program requires an OSI-approved license and other project, security and signing-policy conditions; apply rather than assuming an AGPL label alone guarantees admission. Both routes need protected signing credentials and a documented release authorization process. Microsoft notes reputation accrual and changed EV behavior, so test the actual download rather than relying on an old certificate comparison. [26] [25] [42] [27]

Apple's notarization documentation explains the Developer ID and Apple scanning path. Use `notarytool`, not the retired `altool` submission path; retain notarization logs, verify signatures and test a quarantined download on a clean machine. The user needs an executable that starts successfully, not merely a signed archive. [22] [28] [43]

Linux has more than one plausible delivery model. An AppImage can bundle dependencies but still depends on architecture and system compatibility. A Flatpak sandbox may limit access to user project directories, IPC sockets or a separately installed executable; test the actual KiCad Flatpak/plugin combination and request only necessary permissions. A static musl binary can be an attractive CLI experiment, not an automatic solution for C++ dependencies, name resolution, plugins or every target system. Benchmark packaging effort and support outcomes before choosing it as the only Linux artifact. [23] [29] [30]

For reach, submit a WinGet manifest, a Homebrew formula or tap where eligible, a Scoop manifest, and an AUR `PKGBUILD` where a maintainer can keep it current. Homebrew's core acceptance policy is distinct from maintaining your own tap; do not promise inclusion. Scoop's contribution guidance calls for architecture-aware manifests and install/uninstall tests; the AUR distributes build recipes rather than official Arch binary packages. Keep URLs, versions, hashes and upgrade tests synchronized with releases. [31] [32] [33] [34]

Publish source corresponding to each release, license notices for bundled dependencies, checksums and an SPDX or CycloneDX software bill of materials. Generate signed build provenance and, where practical, an SBOM attestation; GitHub documents attestations for both build provenance and SBOMs. A signed provenance statement says what a build system asserts about an artifact—it is not proof that the source is safe. Independently rebuild unsigned artifacts and compare hashes before claiming reproducibility; signing and notarization can change final bytes, so specify which stage is compared. [35] [36]

## Synthesis

**Decision:** Ship a 10-compatible IPC integration and a standalone native CLI, with a separately tested 11 path. The core trade-off is between **coverage** (what the router understands), **safety** (what it can preserve and verify), and **reach** (what users can install). A wider advertised compatibility range is not worth silently dropping project rules; a fully bundled plugin is not worth broken launches on two platforms; and a signature does not replace a reproducible, inspectable build.

### Dated implementation checklist

- **Immediately, December 2026:** Freeze a 10.0.9 and 11 RC1 test matrix; preserve complete project copies; run the baseline/candidate JSON DRC harness. Record the precise KiCad and binding versions. Start with a clean installation on each platform. [10] [6] [4]
- **Before the 11 final release, whenever it occurs:** Remove any dependency on SWIG from the 11 path; verify GUI IPC, headless server lifecycle, rules/stackup capability and undo on the release candidate. If final 11 arrives first, publish a compatibility warning and cap the PCM version until the tests pass. Do not call an untested nightly-compatible build stable. [14] [2] [1]
- **First 2027 release after validation:** Submit the PCM metadata, publish signed/notarized native downloads with checksums and installation instructions, and supply a minimal reproducible bug-report template. Test offline first run and upgrade/uninstall paths. [1] [1] [22]
- **Subsequent 2027 releases:** Expand to manager channels and additional rules only after the representative fixtures pass. Recheck 11 point releases and evolving nightly APIs, review dependency provenance and update the published compatibility matrix. [7] [31]

### Ranked recommendations

| Rank | Action | Why / cheapest useful experiment | Principal risk or condition |
|---:|---|---|---|
| 1 | Gate 11 support on RC and final-host tests | Run one representative project end-to-end now. | Release may precede adaptation; cap advertised support. |
| 2 | Preserve whole projects and fail closed | Round-trip a board with `.kicad_pro` and `.kicad_dru`. | Unknown rule or object can invalidate safe routing. |
| 3 | Compare version-pinned before/after KiCad DRC | Introduce one deliberate new violation and prove detection. | Matching and exclusions can mask a regression. |
| 4 | Replace SWIG with version-gated IPC | Launch, edit and undo one track on 10 and 11. | API methods differ by host and binding version. |
| 5 | Separate plugin and engine contracts | Test missing engine and version mismatch on a clean install. | Two installations may frustrate users. |
| 6 | Submit a truthful PCM package | Validate metadata, install ZIP and check hash. | Native multi-platform packaging and review are not assured. |
| 7 | Sign Windows and notarize macOS releases | Download and run on clean machines. | Cost, eligibility and reputation still affect friction. |
| 8 | Choose a tested Linux baseline | Run binary/AppImage on oldest supported target and Flatpak KiCad. | ABI and sandbox assumptions differ by distribution. |
| 9 | Publish provenance, SBOM and rebuild instructions | Rebuild one unsigned release independently. | Attestation is not a security or reproducibility proof. |
| 10 | Add package-manager channels incrementally | Submit one manifest with automated version/hash update. | External acceptance and ongoing maintenance. |

### Searched for and not established

- An exhaustive authoritative **9 → 10 → 11** field-by-field diff for `.kicad_pcb`, `.kicad_pro` and `.kicad_dru`, including a complete per-version rule-constraint inventory.
- A complete, versioned IPC capability matrix proving every board item/property, all design-rule and net-class operations, DRC invocation, zone behavior and stackup writes for both 10 and 11.
- A documented, tested official PCM recipe proving that one archive automatically selects native executables for every Windows, macOS and Linux architecture and preserves all necessary execution permissions.
- An explicit KiCad repository ruling accepting this particular **AGPL-3.0** plugin and its bundled dependencies, or guaranteed inclusion in any package manager.
- A stable cross-version JSON DRC identity/schema guarantee, a final KiCad 11 release date as of this report, and measured user-acquisition or installation-success rates for the proposed channels. These omissions should remain visible in release notes and the test plan.

## References

1. *KiCad Addons | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/addons/index.html
2. *For Add-on Developers | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/apis-and-binding/ipc-api/for-addon-developers/index.html
3. *KiCad / KiCad Source Code / KiCad API Python Bindings · GitLab*. https://gitlab.com/kicad/code/kicad-python
4. *Table of Contents*. https://docs.kicad.org/10.0/en/cli/cli.html
5. *2026 End of Year Fund Drive: The Year Our Contributors Doubled*. https://www.kicad.org/blog/2026/12/2026-End-of-Year-Fund-Drive-The-Year-Our-Contributors-Doubled/
6. *KiCad Version 11.0.0 Release Candidate 1 Available*. https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available/
7. *KiCad IPC API | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/apis-and-binding/ipc-api/
8. *Table of Contents*. https://docs.kicad.org/master/en/cli/cli.html
9. *kicad-python · PyPI*. https://pypi.org/project/kicad-python/
10. *KiCad 10.0.9 Release*. https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release/
11. *Maintaining Export for Older Versions | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/components/older-version-export
12. *Table of Contents*. https://docs.kicad.org/10.0/en/introduction/introduction.html
13. *FOSDEM 2025 - Bringing a new API to KiCad*. https://archive.fosdem.org/2025/schedule/event/fosdem-2025-6802-bringing-a-new-api-to-kicad
14. *PCB Python Bindings | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/apis-and-binding/pcbnew/index.html
15. *Board ¶*. https://docs.kicad.org/kicad-python/board.html
16. *Board - kicad-python documentation*. https://docs.kicad.org/kicad-python-main/board.html
17. *Board ¶*. https://docs.kicad.org/kicad-python-0.7.1/board.html
18. *kicad-python · PyPI*. https://pypi.org/project/kicad-python/0.9.3/
19. *Frequently Asked Questions about the GNU Licenses - GNU Project - Free Software Foundation*. https://www.gnu.org/licenses/gpl-faq.html
20. *Various Licenses and Comments about Them - GNU Project - Free Software Foundation*. https://www.gnu.org/licenses/license-list.en.html
21. *SmartScreen reputation for Windows app developers - Windows apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/smartscreen-reputation
22. *Notarizing macOS software before distribution | Apple Developer Documentation*. https://developer.apple.com/documentation/security/notarizing_macos_software_before_distribution
23. *Best practices — AppImage documentation*. https://docs.appimage.org/reference/best-practices.html
24. *Concepts — AppImage documentation*. https://docs.appimage.org/introduction/concepts.html
25. *SignPath Foundation*. https://signpath.org/terms
26. *Sign your MSIX package - end-to-end guide - MSIX | Microsoft Learn*. https://learn.microsoft.com/windows/msix/package/sign-msix-package-guide
27. *Current status of Windows app distribution features - Windows apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/distribution-feature-status
28. *Notarizing macOS software before distribution | Apple Developer Documentation*. https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution?changes=latest_m_3
29. *Sandbox Permissions*. https://docs.flatpak.org/en/latest/sandbox-permissions.html
30. *musl libc - Getting started*. https://wiki.musl-libc.org/getting-started.html
31. *Submit your manifest to the repository | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/package-manager/package/repository
32. *Homebrew Documentation: Acceptable Formulae*. https://docs.brew.sh/Acceptable-Formulae
33. *.github/.github/CONTRIBUTING.md at main · ScoopInstaller/.github · GitHub*. https://github.com/ScoopInstaller/.github/blob/main/.github/CONTRIBUTING.md
34. *AUR submission guidelines - ArchWiki*. https://wiki.archlinux.org/title/AUR_submission_guidelines
35. *Using artifact attestations to establish provenance for builds - GitHub Docs*. https://docs.github.com/en/actions/how-tos/secure-your-work/use-artifact-attestations/use-artifact-attestations
36. *Using artifact attestations to establish provenance for builds*. https://docs.github.com/en/actions/security-guides/using-artifact-attestations-to-establish-provenance-for-builds
37. *Table of Contents*. https://docs.kicad.org/master/en/pcbnew/pcbnew.html
38. *Version 9.0.0 Released | KiCad*. https://www.kicad.org/blog/2025/02/Version-9.0.0-Released
39. *Version 10.0.0 Released*. https://www.kicad.org/blog/2026/03/Version-10.0.0-Released
40. *FOSDEM 2025 - KiCad API*. https://archive.fosdem.org/2025/events/attachments/fosdem-2025-6802-bringing-a-new-api-to-kicad/slides/238398/FOSDEM_20_KttZDiP.pdf
41. *Building a universal macOS binary | Apple Developer Documentation*. https://developer.apple.com/documentation/apple-silicon/building-a-universal-macos-binary
42. *Origin Verification | SignPath*. https://about.signpath.io/documentation/origin-verification
43. *Customizing the notarization workflow | Apple Developer Documentation*. https://developer.apple.com/documentation/security/notarizing_your_app_before_distribution/customizing_the_notarization_workflow?language=objc
