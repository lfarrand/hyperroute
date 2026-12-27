# HR2D version 1

A packet describes one board or one set of sheet instances at one source revision.
The desktop uses `kr::scene2d::encode` and `decode`. The live page includes `HR2D.decode(Uint8Array)`.
The packet supplies only display data. The native design supplies the geometry for edits and clearance checks.
The live router still uses its JSON snapshots for route progress.

## Packet layout

All words contain 32 unsigned bits in little-endian order, except for the signed coordinates.
The tables follow the 14 header words without gaps.
The complete packet must fit in 64 MiB.

| Words | Meaning |
| --- | --- |
| 0 to 3 | ASCII `HR2D`, version 1, view (0 for a board, 1 for sheets), unit (1 for nanometers) |
| 4 to 6 | Low and high words of the source revision, then positive curve tolerance in nanometers |
| 7 to 10 | Counts of instances, objects, layers and primitives |
| 11 to 13 | Coordinate count, text byte count and image byte count |

All indices start at zero. The value `0xffffffff` indicates an absent parent or sheet instance.
Each parent precedes its children. An object and its parent must belong to the same instance.
A board has no sheet instances. A sheet packet has one root at index zero.

| Table in packet order | Record in word order | Limit |
| --- | --- | --- |
| Instances | Path length in bytes, parent instance | 4096 |
| Objects | ID length in bytes, instance, parent object | 262144 |
| Layers | ID length in bytes, opacity (0 to 255), five exclusive ends in the primitive table | 1 to 1024 |
| Primitives | Object index, shape, first coordinate index, coordinate count, label or image byte count | 262144 |
| Coordinates | Signed integers in the order of the primitives | 8388608 |
| Text | UTF-8 bytes for paths, object IDs, layer IDs and labels in table order | 8 MiB |
| Images | RGBA8 bytes in row order for each image in primitive order | 32 MiB |

Each string contains 1 to 65536 bytes without a NUL. Each path and each layer ID must be unique.
Object IDs must be unique within each instance or the board.
The coordinate and byte ranges must use all data exactly once.
Only labels and images have a nonzero payload length.

## Geometry and layers

Layer order runs from back to front. The first layer starts at primitive zero.
Each subsequent layer starts at the end of the previous layer.
The five ends separate zone polygons, other shapes, holes, labels and images.

A hole uses a polygon or circle. Its object index identifies the owner of the cutout.
The other shapes use codes 0 to 4.

| Shape | Coordinates in order |
| --- | --- |
| 0 Polygon | Three or more x,y pairs with implicit closure |
| 1 Circle | Center x,y and radius |
| 2 Rounded rectangle | Center x,y, width, height, corner radius and angle |
| 3 Line | Start x,y, end x,y and stroke width |
| 4 Arc | Start x,y, intermediate x,y, end x,y and stroke width |
| 5 Label | Origin x,y, text height and angle |
| 6 Image | Upper left x,y, width, height, pixel columns and pixel rows |

Lengths use nanometers. The x axis points right and the y axis points down.
Angles increase clockwise in units of 0.001 degree.
Widths, heights, circle radii and pixel counts must be positive.
The corner radius can range from zero to half the shorter side.

Both `paint` functions check the complete packet before the first draw call.
The layer callback draws on a transparent surface at full opacity.
The desktop callback returns the surface to the compositor. The browser supplies a Canvas context.
The compositor applies the layer opacity once to the complete surface.

## Checks

The [C++ test](../tests/test_scene_2d.cpp) supplies packets to the [browser test](../tests/scene_2d.mjs).
CTest runs the browser reader when Node is available.
For an offline pixel check, run `node tests/scene_2d.mjs build/tests/kr_tests scene.html`.
Open the local file in a browser. Check for `PASS` and the packet counts.
