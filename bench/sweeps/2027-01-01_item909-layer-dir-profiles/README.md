# Item 909 routing checks, 2027-01-01

## Default routes

The baseline was `cc7cdce8fad4ddb34684054ab7da03299c839f65`.
The candidate used the production sources in `8ec546649658cd50e16ff01265ea8b1073117171`.
The next two commits changed tests only.

The M1 Max was in use. Some runs overlapped. These checks make no speed claim.
Both Release builds used Apple Clang 21, ordinary pages and the default worker count.
Both builds used `-Wall -Wextra -Werror -ffp-contract=off`.

KiCad's bundled Python and KiCad CLI both reported 10.0.9.
The installed app had no demos. The eight demos came from KiCad tag `10.0.9`
(commit `dbb37d93a26b6d60541c95be4c5ef2bf992c1ab3`).
The other 21 boards came from `bench/corpus/krt`.
The benchmark used the project rules for each board. It set no router options.

[defaults.json](defaults.json) gives the common values for both builds.
Each DSN header reported 10.0.9. The DSN hash ignores only the directory in the PCB header.
The session hash includes all bytes. All 29 pairs had identical session hashes,
expansion counts, rule options and KiCad connection counts.
No board had a new DRC violation. Neither run reached the process limit.

## Explicit directions

The same KiCad round trip checked two boards with explicit settings.
The table gives track length in mm. It excludes vias.
Each segment counts once. Horizontal segments have zero change in Y.
Vertical segments have zero change in X. All other segments count as diagonal.

| Board | Layer | Preferred | Horizontal | Vertical | Diagonal | Preferred share |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| StickHub | F.Cu | H | 123.9642 | 24.1083 | 84.7503 | 53.24% |
| StickHub | B.Cu | V | 7.9633 | 210.8181 | 102.8852 | 65.54% |
| cap_chain | F.Cu | H | 24.6000 | 0 | 2.5456 | 90.62% |

StickHub used `--layer-dir F.Cu=H --layer-dir B.Cu=V --layer-direction-cost 3`.
KiCad reported zero violations and four open connections in both runs.
The default run had 36.5711 mm horizontal on F.Cu and 102.4883 mm vertical on B.Cu.

The cap_chain run used `--layer-dir F.Cu=H --router-profile cap.router.json`.
KiCad reported zero violations and zero open connections.
The profile file contained this object.

```json
{"via_weight":1.25,"off_axis_penalty":2,"directions":{"B.Cu":"V"}}
```
