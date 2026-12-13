# PR 104: StickHub's loss, mask apertures that expose no net, and the expansion overruns

Hosted runs on `ubuntu-24.04` with KiCad 10.0.8. Every routed board was imported, checked with
`kicad-cli pcb drc` and counted by KiCad's connectivity. Counts and expansions do not depend on
the machine. No time here is a measurement of speed; none was taken on Lee's PC.

## Run 45344645741 (commit 0918fa0): isolation at 5e353a2

### KiCad's rule for a mask aperture that exposes no net (`45344645741/fixtures.json`)

Twenty hand-placed boards, judged by DRC alone. KiCad 10.0.8 agrees with
`checkMaskAperture` in `drc_test_provider_solder_mask.cpp`:

| case | solder_mask_bridge |
|---|---:|
| one net's track, or two tracks of one net, across a no-net B.Mask aperture | 0 |
| two nets on one aperture / three nets | 1 / 2 |
| two nets on two abutting apertures, or one net crossing both | 0 |
| tented via of net A inside + track of net B | 1 |
| tented via of net A 0.05 mm outside + track of net B | 0 |
| untented via of net A 0.05 mm outside (inside the 0.1 mm web) + track B / 0.2 mm outside | 1 / 0 |
| F.Mask aperture with two nets on B.Cu, or B.Mask with two nets on F.Cu | 0 |
| pad of net A 0.05 mm outside (inside the web) + track B / 0.2 mm outside / + track A | 1 / 0 / 0 |
| unfilled ring: two nets inside it, not touching the stroke / both crossing it | 0 / 1 |
| track 5 um short, zero mask-to-copper clearance | 0 |
| track 5 um short, 0.05 mm mask-to-copper clearance in a `.kicad_pro` | 0 (expected 1; the project file was probably not loaded: not evidence) |

So: an aperture that exposes no net may be claimed by exactly one net, each aperture on its own.

### StickHub's six connections (`45344645741/routes.json`)

| StickHub, router / KiCad | routed | new DRC |
|---|---|---:|
| main's binary on main's export | 231 / 224 | 0 |
| PR binary on main's export | 231 / 224, same 6,632,984 expansions | 0 |
| PR binary on PR export (5e353a2) | 225 / 218 | 0 |
| PR export without the LOGO1-4 apertures | 229 / 222 | 0 |
| PR export with only the LOGO1-4 apertures | 229 / 222 | 0 |
| PR export without any graphic | 228 / 221 | 1 bridge (/U3D+, /U4D+ on one edge aperture) |

The router change was neutral on all four gated boards (identical counts and expansions on
main's export). The loss came from the export. Main already blocked LOGO1-4, as bounding boxes
with copper clearance; 5e353a2 blocked only their outlines with mask clearance, and gave
single-owner treatment to the edge F.Mask apertures. Each change alone cost two connections;
together six. Opening the apertures is not legal either: StickHub-rules then had 3 to 16 new
`solder_mask_bridge` violations (e.g. /U6D- and GND both on LOGO3).

### The expansion overruns

- pic_programmer +8.4% and pic_programmer-rules +14.6%: the PR binary on main's export gives
  exactly the baselines (5,311,093 and 5,057,603). The PR export writes the board's F.Cu texts as
  glyph outlines instead of bounding boxes; 125/125 and 0 new DRC either way. Without those
  copper outlines the route has 7 new clearance violations and shorts, so they stay.
- StickHub-rules +96% at 5e353a2: the PR binary on main's export gives exactly 10,401,143. The
  extra search comes from the mask apertures (logos and edge apertures) at their real outlines.

## Run 45351018933: 5df8d9e (claimable apertures and the second pass) and its PR 100 tree ce25e6b

`45351018933/routes.json`. `base` is main's binary and export at 5e8046b.

| board (router / KiCad) | base | head 5df8d9e | combined ce25e6b |
|---|---|---|---|
| StickHub | 231/233, 224/226, 0 new | 228/233, 221/226, 0 new | same as head |
| StickHub-rules | 204/233, 197/226, 0 new | 227/233, 220/226, 0 new | same as head |
| pic_programmer | 125/125, 0 new | 125/125, 0 new | same |
| pic_programmer-rules | 125/125, 0 new | 125/125, 0 new | same |
| esp_prog | 52/52, 46/46, **6 new** | 51/52, 45/46, 0 new | 51/52, 45/46, 0 new |
| watchy | 167/200, 159/192, **6 new** | 164/200, 156/192, 0 new | same as head |
| ulx3s | 645/867, 609/827, **20 new** | 630/867, 594/827, 5 new | 644/867, 608/827, 0 new |

ulx3s's 5 at the head are BAT1 pad 1's own clearance, which PR 100's pad floors supply (the
combined tree has none). Not measured here: the head after 5df8d9e (b725f8c, de3d2eb).
