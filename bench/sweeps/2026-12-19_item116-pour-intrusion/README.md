# Item 116. Foreign copper in the saved boards

21 December 2026. HyperRoute and KiCad 10.0.9 found no foreign copper in the saved fills on 18 power zone layers.
The eight demos have 16 such layers. Two of the 21 KRT boards have one each.
The other 19 boards have no applicable zone layer.

The [19 December result](https://github.com/lfarrand/hyperroute/blob/891fa3636a39d97b39d5d3eea83cf11651b74347/bench/sweeps/2026-12-19_item116-pour-intrusion/counts.json)
counted 6,204 objects inside zone outlines. That check included objects in clearance gaps.
The current audit uses the saved fill on each layer. It uses the outline only if that layer has no saved fill.
Neither count measures DRC violations.

| Suite | Saved board | Layers | Intrusions | Cuts |
|---|---|---:|---:|---:|
| Demo | ecc83-pp | 1 | 0 | 0 |
| Demo | interf_u | 1 | 0 | 0 |
| Demo | pic_programmer | 1 | 0 | 0 |
| Demo | StickHub | 5 | 0 | 0 |
| Demo | multichannel_mixer-unrouted | 2 | 0 | 0 |
| Demo | complex_hierarchy | 1 | 0 | 0 |
| Demo | kit-dev-coldfire-xilinx_5213 | 3 | 0 | 0 |
| Demo | video | 2 | 0 | 0 |
| KRT | cap_chain | 0 | 0 | 0 |
| KRT | esp_prog | 0 | 0 | 0 |
| KRT | fb_t2q_fresh | 0 | 0 | 0 |
| KRT | fb_t2q_human | 0 | 0 | 0 |
| KRT | fb_t2q_pairs | 0 | 0 | 0 |
| KRT | fb_t2q_pairs2 | 0 | 0 | 0 |
| KRT | flat_hierarchy | 1 | 0 | 0 |
| KRT | glasgow_revC | 0 | 0 | 0 |
| KRT | haasoscope_pro_max_test | 0 | 0 | 0 |
| KRT | lvds_converter_dualclk | 0 | 0 | 0 |
| KRT | orangecrab_ext_pll | 0 | 0 | 0 |
| KRT | qfn_csi_underpad_diff | 0 | 0 | 0 |
| KRT | qfn_diffpair_escape | 0 | 0 | 0 |
| KRT | qfn_interior_pads | 0 | 0 | 0 |
| KRT | qfn_underpad_coupling | 0 | 0 | 0 |
| KRT | rp2350_fpga_eensy_prePlane | 0 | 0 | 0 |
| KRT | sonde_u | 1 | 0 | 0 |
| KRT | splitflap_driver | 0 | 0 | 0 |
| KRT | tigard | 0 | 0 | 0 |
| KRT | ulx3s | 0 | 0 | 0 |
| KRT | watchy | 0 | 0 | 0 |

## Repeat the check

The check used Clang 18 on Ubuntu in WSL and KiCad 10.0.9.
The [record](counts.json) gives the Git blob ID of each input.
The Ubuntu demos and the two project files match the original Windows inputs after conversion from LF to CRLF.
Use copies for this conversion. Keep the 21 KRT files unchanged.

Build [counts.cpp](counts.cpp) as C++20 with the project include folder and the generated headers.
Link it to the same `kr_core` library as the command line program.
Run [replay.py](replay.py) with the KiCad 10.0.9 Python module.
Supply the program path, the demos folder and the KRT folder.

```text
python3 replay.py COUNTS_EXE KICAD_DEMOS KRT
```

The script verifies the input files and compares all 29 results with the record.
For each layer, KiCad separates the hole contours from the outer boundaries.
The script checks each foreign track, arc and via against that copper on its layer.

It splits each centerline at the boundaries and checks which intervals are inside the copper.
The [replay results](replay.txt) give the count, clearance contacts, cut flag and length difference for each layer.
The saved board check does not route, refill or change the boards.

## Controls

The [synthetic board](cutout.kicad_pcb) has an unfilled outline with a cutout.
Two tracks cross the pour. They give 8 mm of centerline inside the pour and set the cut flag.
One more track stays in the cutout. Another touches only the clearance band.

After KiCad refills a copy, the three separate copper regions include one island.
The saved fill has no intrusion. The copy without the two tracks also has no intrusion.

The replay also compares two refills at one X coordinate on each of three boards.
It removes the foreign objects inside the outline from the first copy and keeps them on the second.
The local width can include disconnected copper.

The DC comparison uses a different measurement. It estimates the minimum section on a path at 1 A.
It keeps the saved clearance gaps in both cases and uses the outline for the unfilled synthetic board.
These estimates have no physical validation.

| Board | Net | Pads | X (mm) | Width without / with (mm) | DC section without / with (mm²) |
|---|---|---|---:|---:|---:|
| ecc83-pp | GND | C1-2 to P3-2 | 135 | 39.781765 / 23.215475 | 0.079984147 / 0.079984147 |
| StickHub | +1V8 | C13-1 to C4-1 | 148.3 | 0.281428 / 0.281428 | 0.005404084 / 0.005404084 |
| cutout | GND | J1-1 to J2-1 | 3 | 4.000000 / 0.000000 | 0.070000000 / 0.000000000 |

At `5bae4e4c`, the 250 µm grid gave a false path across the two cuts on the synthetic board.
The audit now uses at least three cells across the narrowest track or arc that sets the cut flag.
Both cases use the same grid. The solver reports an error if the grid exceeds its cell limit.
