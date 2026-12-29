# Check a board stack (item 614)

Save the board and its project in the assembly folder. Build `hyperroute` and
`kr_multiboard`. Run this command in the source folder.

```sh
python3 tools/multiboard_check.py kr_multiboard.json --router build/hyperroute --checker build/kr_multiboard > stack.json
```

The tool reads local files. It does not change a board or route. Exit code 0 means
pass, 1 means fail and 2 means unassessed. Use the Python command for a complete
check. The native program processes only the resolved geometry and pin rows.

## Version 1 manifest

This example has two boards. Each has one fitted two-pin connector. Replace the two
revision strings with the lower-case SHA-256 digests of the saved board files.
Use the actual dimensions and net names for your parts.

```json
{
  "schema_version": 1, "units": "mm", "clearance_mm": 0.25, "root": "base",
  "rails": {"V": 3.3},
  "boards": {
    "base": {
      "pcb": "base.kicad_pcb", "revision": "BASE_DIGEST", "variant": "",
      "transform": [[0,0,0],[1,0,0],[0,1,0],[0,0,1]],
      "solids": {
        "pcb": [{"min": [-5,-5,-1], "max": [5,5,0]}],
        "J1": [{"min": [-1,-1,0], "max": [1,1,4], "mating": true}]
      }
    },
    "card": {
      "pcb": "card.kicad_pcb", "revision": "CARD_DIGEST", "variant": "",
      "solids": {
        "pcb": [{"min": [-5,-5,0], "max": [5,5,1]}],
        "J2": [{"min": [-1,-1,-4], "max": [1,1,0], "mating": true}]
      }
    }
  },
  "mates": {
    "stack": {
      "kind": "mezzanine", "engagement_mm": [1,3], "seat_mm": 2,
      "lateral_mm": 0.1, "angular_deg": 1, "mapping": "direct",
      "a": {
        "board": "base", "ref": "J1", "origin": [0,0,4], "axis": [0,0,1],
        "key": [0,1,0], "pin1": [0,1,0],
        "pins": [{"pad":"1","role":"supply","rail":"V"},{"pad":"2","role":"ground"}]
      },
      "b": {
        "board": "card", "ref": "J2", "origin": [0,0,-4], "axis": [0,0,-1],
        "key": [0,1,0], "pin1": [0,1,0],
        "pins": [{"pad":"1","role":"supply","rail":"V"},{"pad":"2","role":"ground"}]
      }
    }
  }
}
```

Use unique instance and mate IDs. Use letters A to Z or a to z, digits, underscores
and hyphens for IDs, references and pad numbers. Use a relative board path.
Repeat a board path with different IDs to install more than one copy.
Use the empty variant name for the base assembly.

## Position and engagement

Use the XY plane of each board as its local datum. Give a transform as the
world position of the origin followed by the world directions of the local X,
Y and Z axes. Use a right-handed set of perpendicular unit vectors. Give the
root a transform. Give another board a transform to set a fixed spacer height,
or omit its transform to calculate its position from a mate.

Give each connector tip origin in board coordinates at zero engagement.
The unit axis points out of the connector. The key and pin 1 reference directions
are unit vectors in its face. Use a common physical pin 1 reference after the
intended mapping. The two axes must oppose each other. The two keys and the two
pin 1 references must agree. Angular limits are in degrees and must be below 90.

The engagement is the projection of tip A minus tip B on axis A. The lateral
offset is the length of the perpendicular component. The interval includes
both limits. A fixed `seat_mm` also sets the target engagement. The example
gives 4 + 4 − 2 = 6 mm between board datums. To test a spacer, set the second
transform to its installed position and omit `seat_mm`. An interval alone
cannot locate a free board unless its limits are equal. The checker tests every
mate against the final positions, including each connector in a closed loop.

- Use `mezzanine` for parallel boards with the mating axis normal to both.
- Use `coplanar` for a common datum plane with the mating axis in that plane.
- Use `right_angle` or `card_edge` for perpendicular boards with the mating
  axis normal to one board and parallel to the other.

## Solids and pins

Supply all solids in board coordinates. Use the reserved name `pcb` for board
material and a footprint reference for each fitted part. The tool removes
parts that the selected assembly omits. Each solid is a box with opposite
corners `min` and `max`, or a closed convex shell with `vertices` and `faces`.
Each vertex is an XYZ triple. Each face lists zero-based vertex indices in
counterclockwise order as seen from outside. Split a nonconvex body into
convex solids. Split the contact volume from the housing. Set `mating` to
true only on contact volumes. Only two such volumes on the same mate can
touch or overlap. The tool cannot verify supplied dimensions against a part
number, drawing or model.

List every numbered copper pad once in physical row order. Use the
[cable pin roles and voltage limits](USER_GUIDE.md#check-a-cable-between-assemblies).
Use `direct` for corresponding positions, `mirrored_row` to reverse the
receiving row or `explicit_table` with a complete bijection such as
`"table":{"1":"B","2":"A"}` from A pad to B pad. A reversed pin 1 direction
also reverses the receiving positions for the short check. A failed fit gives
a possible electrical path only. The tool does not test copper continuity.
By default the two pad nets must have the same name. To match local names,
give a board a `signals` map such as `{"LOCAL_3V3":"VCC"}`. Local net
connectivity always uses the original pad net and instance.

## Read the report

Check `pose_valid` before using the mate measurements. Inspect `findings` for
mechanical and pin errors. Inspect `electrical.findings` for paths through
pins and local nets. The electrical check lists limits it could not check
under `not_checked` for each pin. A missing role prevents a pass.

The closest pair and each clearance failure give both instance paths, the
face indices, the signed gap and the margin after the clearance limit.
The final path number is the zero-based index in that reference’s solid list. A negative gap gives the minimum separation
movement. Contact fails even at a zero clearance limit. In the example
the nearest unrestricted gap is 2 mm and the margin is 1.75 mm.
Missing geometry, a free board, an unsupported transform or incompatible
units give `unassessed`. Correct the input before you use the result.
