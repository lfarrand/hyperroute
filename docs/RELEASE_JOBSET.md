# Offline release jobsets (item 605)

Use the same jobset file for a local release and for CI. Start with the
[synthetic two-variant project](../tests/fixtures/release_jobset/kr_jobset.json).
It has one plated pad. The Lite assembly omits R1.

From the repository root, use KiCad 10.0.9 and a local HyperRoute build.
The second command needs only Python, the local tools and the pinned inputs.

```sh
python3 tools/release_jobset.py --run-jobset tests/fixtures/release_jobset/kr_jobset.json --router build/hyperroute --output out
python3 tools/release_jobset.py --verify-jobset tests/fixtures/release_jobset/kr_jobset.json --output out
```

Both commands print the manifest SHA-256 on success. A failed check returns 1.
An invalid command line returns 2. Use `KR_ROUTER` or put `hyperroute` on
the search path to omit `--router`.

## Prepare the inputs

Put `kr_jobset.json` beside the saved board and schematic. Use UTF-8 JSON
with unique keys. Use all the fields in the example. Unknown fields fail.

- Set `schema_version` to the integer 1. Set `release_id` to the approved
  directory name and `project` to the common file name without its extension.
- In `inputs`, map each local file name to the 64 lowercase hexadecimal
  digits of its SHA-256. Hash the original bytes. Include the board, root
  schematic, child sheets, project settings, rules and all required resources.
  Pin the project files with extensions `.kicad_pro`, `.kicad_dru`,
  `.kr_cset.json` and `.kr_waivers.json` when present.
- Use relative names separated by `/`. Each part starts with an ASCII letter,
  digit or underscore. The rest can also contain dots, plus signs, hyphens
  and tildes. A trailing dot, a device name or a linked input fails.
  Use local models and page templates. A leading `${KIPRJMOD}/` refers
  to the project directory. List additional resources in the profile.
- List the assembly names in `variants`. Use `base` for the default assembly.
  Each other name must match a saved board variant. The audit compares
  parts and fitted states with the schematic.
- Set `profile.name` to the HyperRoute fabrication profile. Use
  `profile.required_jobs` to require additional job kinds. List only
  nonessential audit checks in `profile.optional_audits`. An empty list
  makes every skipped board audit check a release failure. In the example
  the board has no V-cut, controlled impedance or typed input pins.
- In `profile.resources` and `profile.active_waivers`, list the names of
  pinned files. The jobset records the approved waiver files and their
  digests. It does not grant a waiver or clear an error. Review changes
  to the pins, rules, profile and waiver set before approving a new ID.

## Define the jobs

Each job has a unique `id`, a `kind`, a list of predecessor IDs in `needs`,
and an `output`. The output is a directory inside the archive except for
the final ZIP file name. Use separate output directories. The runner
rejects overlaps and names that differ only in case. Among ready jobs
it runs the lowest ID first. A missing job, a cycle or a failed job stops
the run. The archive must depend on every other job, directly or indirectly.

| Kind | Result and requirements |
| --- | --- |
| `resources` | Required. Check pinned bytes and local references before starting tools. Record the input digests. |
| `erc`, `drc` | Both required. Run KiCad error checks, including schematic parity for DRC. Check both the exit status and the JSON report. |
| `audit` | Required. Run the read-only board audit with the selected fabrication profile. Require a clean verdict and matching board digest. Record the assembly parts. |
| `bom`, `cpl`, `drawings` | Depend on the audit. Write fitted parts, positions or front and rear SVG assembly views with omitted parts marked. |
| `ipc2581`, `odbpp` | Export Revision C XML or an ODB++ directory with KiCad. These jobs check the output structure. |
| `step` | Export the board body without component models. |
| `gerber`, `drill`, `verify` | Use all three together. Plot copper, masks and outline. Export separate plated and non-plated metric drills. The verification job depends on both exports and compares them with a fresh plot of the pinned board. Only `fresh` passes. |
| `netlist_cert` | Depend on Gerber and drill. Pin `PROJECT.pins` with the complete independent [pin and tie rows](../README.md#gerber-certificate). Use metric coordinates in integer nm. The runner supplies files from this run and verifies the proof. An inconclusive result stops publication. |
| `external` | Also requires `argv`, an argument list. See the trust requirements below. |
| `archive_zip` | Required once. Give a single file name ending in `.zip`. |

For each selected BOM, CPL, drawing, IPC-2581 or ODB++ kind, give one job
per variant. Add the `variant` field to these jobs only. All other built-in
kinds run at most once. The Gerber and drill set covers the common bare board.

## Verify a release

The runner uses a private copy of the inputs. It normalizes generated
dates and line endings, sorts the ZIP entries and fixes the entry times
and permissions. Each result refers to the SHA-256 of the canonical
jobset and tool versions. The archive contains the payloads and
`jobset-manifest.json`. The release directory also holds a copy of the
manifest and `SHA256SUMS` for both files.

The runner checks the staged files and the current inputs before it renames
the directory to `OUTPUT/RELEASE_ID`. A repeat run can reuse that directory
only if the existing release verifies and has the same manifest digest.
Use a new ID for a revision. The runner never removes an old release.

The verifier reads the ZIP without extraction. It checks the input pins,
job results, file inventory, proof, assembly files, hashes and exact archive
bytes. Keep the approved digest separately. Pass it with
`--manifest-sha256 HEX` to detect replacement of the manifest and all
its checksums together. Checksums alone cannot authenticate the publisher.

## External jobs

By default the runner refuses all external jobs before starting any tool.
Use `--allow-external-job` only after reviewing every argument and program.
The runner records the executable digest, passes the arguments directly,
captures UTF-8 standard output
and marks the manifest `non_hermetic: true`. The command has the caller's
permissions. Use an isolated offline environment for trusted helpers.
Verification never starts an external job. The offline CI job disables
network access and traces the runner and its child processes for IP sockets.
