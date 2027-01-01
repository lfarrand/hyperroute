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

## Release a recipient package (item 893)

Use the C++ API in [export_redaction.hpp](../include/kr/export_redaction.hpp).
Supply the approved design, profile, disclosure manifest and exact private
job bytes. Use the saved `.hrjob` or release jobset as the job input.
The profile selects the recipient files. The job digest identifies the source.

1. Select a profile with `kr::disclosure::profile`. Set the allowed layers
   and formats. Mark secret groups and polygons. Use integer micrometres.
   Supply a body polygon for each ungrouped part in a spatial BOM check.
2. Call `release_jobset`. Keep the source, policy and alias ledger private.
   A failed check throws before the function returns a package.
3. Call `verify_jobset` with the returned files and the original inputs.
   Stop if `zero_leakage_verified` is false. Keep failure reports private.
4. Save the SHA-256 of the approved `jobset-manifest.json` in a trusted
   location. Do not take this digest from the received package.
5. Call `release_jobset.recipient_archive(files, job, trusted)` in Python.
   Pass the file bytes, the original job bytes and the saved digest.
   Send only the returned ZIP. The full fabrication archive contains private data.

The certificate binds the normalized design records, policy, disclosure
rules, job and each public file. SHA-256 detects changes against a trusted
digest. It does not authenticate the sender. The check covers the supplied
records. It cannot find a secret that the design owner did not identify.

### Exchange limits

Use normalized records in board coordinates. Use a positive X axis to
the right and a positive Y axis down. Close each polygon implicitly.
A protected area removes the entire feature on contact. The board edge
can surround the area. The release fails if a public contour matches a
secret polygon. The check includes reversed rings and extra points on
straight edges. Treat a rejected package as private.

STEP contains 3D wire outlines. IDX contains a baseline in nanometres.
IPC-2581 contains a subset of revision C with layer contours. Use these
files for design exchange. Keep the complete fabrication job separate.
The writers do not copy arbitrary STEP or XML files.

By default, the thermal file contains only the approved outline data.
For native ECXML, supply the original board bytes and the matching
ECXML in `Design::thermal`. Set `public_conductivity_mw_per_mk` to the
approved bulk conductivity in milliwatts per metre kelvin. Use a
rectangular board with its low corner at the origin. Match each public
package to a part body and a `Body` feature with the same height.
The writer keeps public package loads and the two thermal resistances.
It removes the detailed stack, private names, branches, pads and sinks.
The native reader requires at least one public package.

The verifier compares plain ASCII output with case and space removed.
It decodes percent escapes, numeric XML references, JSON Unicode escapes
and STEP hex escapes in the private rules. It rejects escape sequences
in the output. A short secret can match a file name, tag or digest.
Review the policy if the check rejects a package.

## Output Job and Drawing Studio

Build the GUI, `hyperroute` and `kr_hrjob`. Use Python 3 and KiCad 10.0.9.
Keep the renderer beside the GUI. Use a saved KiCad PCB and its schematic.

1. Put `kr_release.json` beside the PCB. Copy only `schema_version`, `release_id`, `inputs` and
   `profile` from the jobset example above. Set the input pins for your project.
   Set `required_jobs` to the required output kinds. Use `sheets` for associative drawings.
   Use `assembly_pdf` and `assembly_html` for the 3D files.
   The runner requires each mandatory assembly output for every selected variant.
2. Open the PCB. Open **Order File Check & Approval Gate**. Select **Output Job and Drawing Studio**.
   Select **Base** or a board variant. Select its outputs. Repeat for each assembly.
   Select both Gerber and NC drill for a common bare board. The runner checks all plot layers.
3. Select a sheet. Use **Zoom** to inspect dimensions, tool counts, stack sections and fit marks.
   Enter the title and any new instructions. Select **Apply notes**.
   The job and the drawing have separate undo histories.
4. Select **Save job**. Keep `PROJECT.hrjob`, `kr_release.json` and `kr_drawing.json` under version control.
   Use the [drawing template](FAB_DRAWINGS.md) for datum bindings, callouts, tolerances and sheet size.
   Select **Reload from disk** after an external template edit. This discards unsaved job and note edits.
5. Set **Release runner** to the trusted local copy of `tools/release_jobset.py`.
   Set **Output directory**. For a comparison, enter the path to the previous order approval manifest.
   Select **Save and run**. Inspect each change in the order panel. Approve the required files.
   Select **Export Approved Package**. The generated release ZIP is a review copy.
   The order manifest records approval separately.

The preview follows staged PCB edits. It checks a clean board on disk once per second.
Save or reload the PCB before release. Update the input pins after a design change.
Use a new release ID for changed inputs. The runner hashes the recipe, policy and template.
It renders each sheet from a private copy of the current inputs. It refuses blocked drawings.
It checks the pins again before publication. A changed or missing source stops the run.

The recipe uses schema version 1. Each row has a unique local ID. Use an empty string for
the base variant. Reserve the name `base`. Use an empty layer list for full plots.
Use the local file name rules above for variant names. Use KiCad fit flags.
The runner refuses an affirmative free-text DNP property. It cannot resolve an informal override.
The runner supports `gerber`, `nc-drill`, `ipc-2581`, `odb++`, `bom`, `cpl`, `drawings`,
`assembly-pdf` and `assembly-html`. The runner supplies the release checks and ZIP job.
Use the original jobset format for STEP, netlist certification or external jobs.

```json
{"schema_version":1,"outputs":[
  {"id":"parts","format":"bom","variants":["","Lite"],"layers":[]},
  {"id":"place","format":"cpl","variants":["","Lite"],"layers":[]},
  {"id":"paper","format":"drawings","variants":["Lite"],"layers":[]},
  {"id":"views","format":"assembly-pdf","variants":["Lite"],"layers":[]},
  {"id":"orbit","format":"assembly-html","variants":["Lite"],"layers":[]}
]}
```

Run the same recipe from the command line. Use a new directory for `--review-dir`.
Omit this option to write only the release.

```sh
python3 tools/release_jobset.py --run-jobset PROJECT.hrjob --output out --router build/hyperroute --renderer build/kr_hrjob --review-dir review
python3 tools/release_jobset.py --verify-jobset PROJECT.hrjob --output out
```

The PDF contains top, bottom and isometric views. It includes the scene as `scene.json`.
Open the HTML file locally to rotate, zoom or separate the parts. Neither file needs a network connection.
The package shapes use the pad envelope and a height of 1.5 mm.
The board uses a thickness of 1.6 mm if the file has no thickness.
Use the views for assembly review only. They cannot certify mechanical fit.
