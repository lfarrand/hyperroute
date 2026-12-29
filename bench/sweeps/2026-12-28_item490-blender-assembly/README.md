# Item 490. Check the local assembly in Blender

On 2026-12-28, StudyPC used KiCad 10.0.9 and Blender 5.3.1.
The check used the exporter and test fixture in this revision.
[results.json](results.json) gives the full measurements and missing references.

| Input | Parts | Back | Missing | Largest Blender origin error (mm) | Exact object matrices after restore |
| --- | ---: | ---: | ---: | ---: | ---: |
| Fixture | 3 | 1 | 1 | 0.000000989 | 9/9 |
| StickHub | 94 | 57 | 94 | 0.000007199 | 96/96 |
| pic_programmer | 63 | 1 | 9 | 0.000009535 | 173/173 |
| complex_hierarchy | 68 | 0 | 0 | 0.000008953 | 206/206 |

The limit is 0.01 mm. The independent GLB reader measured at most
1.43 × 10⁻¹⁴ mm of origin error. All 484 world matrices returned exactly
in the files and in Blender. The check includes the bare board and model
children. The fixture has two resistors with the same mesh. R2 is on the
back at 90 degrees with an offset and a nonuniform scale. U1 has no mesh.
The two material groups on each resistor survived import.

## Repeat the check

Copy only the board files from the installed demos into an empty local
folder. Use `stickhub/StickHub.kicad_pcb`, `pic_programmer/pic_programmer.kicad_pcb`
and `complex_hierarchy/complex_hierarchy.kicad_pcb`. Keep the original file names.
Use the installed KiCad model library. In that folder, run these commands.

```sh
kicad-cli pcb export glb --no-dnp --subst-models -o StickHub.glb StickHub.kicad_pcb
kicad-cli pcb export glb --no-dnp --subst-models -o pic_programmer.glb pic_programmer.kicad_pcb
kicad-cli pcb export glb --no-dnp --subst-models -o complex_hierarchy.glb complex_hierarchy.kicad_pcb
```

These commands prepare inputs separately from the assembly export. KiCad
could not find the legacy and project models for StickHub in this setup.
This case checks the board and all empty placement nodes. The other two
demos check partial and complete model coverage. Local model libraries can
change the missing lists.

From this directory, run `python verify.py --inputs FOLDER --blender PROGRAM`.
Use the full path of a local Blender executable. Omit `--blender PROGRAM`
to run only the offline file checks. The script writes `results.json` in
the input folder. It creates the fixture in temporary storage.

The check decodes each saved GLB, compares its binary data, meshes and
material groups with the source, and multiplies the node transforms.
It reads the board positions in millimetres. Blender coordinates are
(X, −Y, thickness) on the front and (X, −Y, 0) on the back. The script
imports the assembled, separated and restored files into fresh scenes
in background mode with network access and automatic script execution
disabled. Separation is 7.5 mm outwards on each face. Restoration uses
the exported separated file. The check compares all 16 matrix entries
of each object with the first import and checks the input files byte for byte.
