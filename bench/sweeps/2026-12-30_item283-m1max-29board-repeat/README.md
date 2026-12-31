# Item 283. Clean checkout on Apple M1 Max, 30 December 2026

**macOS arm64 M1 Max — deterministic cross-platform repeatability record (no wall-clock speed claim; never compare Mac seconds to PC seconds)**

At `2829a362f608ff4308aba81e9cd347aa33ee9af8`, strict replay of the [Mac record](results.json)
passed **29/29** boards. All 71 input hashes, 2,419 per-net results, expansion counts and full
session hashes repeated. A separate byte comparison of each pair of session files also passed.
KiCad 10.0.9 found **zero new DRC violations** on both passes. It scored 2,805/2,835 demo
connections and 3,924/4,688 KRT connections each time. Both passes used ordinary pages,
project rules, stripped pours and eight threads on an in-use Mac. This is a deterministic
repeatability record only (no speed claim).

## StudyPC comparison

The newest records at checkout were `pc/0038` and `krt-boards/0032` from `7684f177`
(Windows 11 x86-64, WSL2 Ubuntu 24.04, 16 threads). **Strict replay of those records
on macOS failed on all 29 exported DSN hashes.** All 42 source and project hashes matched.
The checker stops comparing a board after an input failure. We therefore compared the saved
round-trip files separately. All 29 session hashes, KiCad and router counts, and per-net maps
matched StudyPC. Expansion counts matched on 26 boards. All 29 expansion counts and sessions
match the [28 December reference](../2026-12-28_item553-conflict-replay/results.json) with capture off.

Both Mac passes wrote `(host_version "10.0.9")` in every DSN. For diagnosis only, substituting
Ubuntu's `10.0.9-10.0.9~ubuntu24.04.1` in memory reproduced 24 StudyPC hashes. On the other
five boards the current exporter also adds `HR_OUTLINE_V1` custom-pad constants. Comparing
with exports from `7684f177` showed one on `pic_programmer`, two on `StickHub`, 24 on
`orangecrab_ext_pll`, four on `rp2350_fpga_eensy_prePlane` and four on `tigard`. The earlier
exporter plus the Ubuntu version string reproduced all five hashes. Neither replay changed
any input or relaxed any check. This local run leaves the plan's CI proof open.

Each hash below covers the complete session on both Mac passes and matches the StudyPC record.
The first eight rows are demos. The remaining 21 are KRT boards.

| Board | KiCad routed | Nets | Mac expansions | StudyPC expansions | Session SHA-256 |
|---|---:|---:|---:|---:|---|
| `ecc83-pp` | 20/20 | 9 | 51,955 | 51,955 | `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056` |
| `interf_u` | 198/200 | 110 | 32,889,047 | 32,889,047 | `4eac340394912ca1fc47462b57f376296cb0957b4af1f48e257ad20cc7c6f6ff` |
| `pic_programmer` | 125/125 | 34 | 3,247,439 | 3,247,439 | `b322b8dbcba09e189d7fa123f7670eb469cb0aea5f526942b3150e0c61993107` |
| `StickHub` | 222/226 | 45 | 8,840,897 | 8,840,897 | `49109c462cdea6b306a6fde37a4fd788804256530d4a1bc13c5497bfe17396b8` |
| `multichannel_mixer-unrouted` | 160/160 | 63 | 4,342,918 | 4,342,918 | `624e8084bcdd8b091622f73e219ab0f8a8d9d0f4e342071849d03ab1663ed485` |
| `complex_hierarchy` | 112/112 | 50 | 1,029,658 | 1,029,658 | `14f6a629341c598c650bf44321674a20bbf0477847afe02422dd66e49c9abf12` |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 209 | 251,654,514 | 251,654,514 | `17f4e0bcff0ebc8f937d745b8807561e220ea5644ef366f02c1aaf47ff121390` |
| `video` | 1434/1458 | 371 | 1,003,230,893 | 1,003,230,893 | `355cc5450a1dc9926e320e912fff4fad2b31cf2dfa72fc722e4034d4146679cd` |
| `cap_chain` | 4/4 | 4 | 3,252 | 3,252 | `024ff4874f0030f0f054890a6edb29e4a9ba723dc0d5c72886469972311215a2` |
| `esp_prog` | 45/46 | 17 | 882,569 | 882,569 | `2af46792f43e7e1b599478d67b0254982ccab429274085b86cda5558aa73375c` |
| `fb_t2q_fresh` | 115/139 | 59 | 155,665,937 | 155,665,937 | `5e640224a63fd10a7ebbf4a651b32a50f17447823ca31a939ed2f6b078093d81` |
| `fb_t2q_human` | 118/139 | 59 | 127,439,869 | 127,439,869 | `f0aa971844284160bd9cf02d60dc3e23b6186e1d0bde45e0b66769ebab79a8f8` |
| `fb_t2q_pairs` | 115/139 | 59 | 155,665,937 | 155,665,937 | `89500748628d62e1b1bd109f2e3d4e151216dff6877850d75f01972c5803ff29` |
| `fb_t2q_pairs2` | 118/139 | 59 | 117,590,150 | 117,590,150 | `5c25823320491e6b679474251f72ec136157529ac364dfe3aedbfcd08596b3cd` |
| `flat_hierarchy` | 127/127 | 34 | 5,283,367 | 5,283,367 | `c98734013d5dfea28ef4faf7f3471f1c71438538b37153248cae20c7bec38729` |
| `glasgow_revC` | 739/811 | 226 | 233,218,779 | 229,017,623 | `43b00beb142b84aec5b15c74154e1460c69a4c1fdd0a9c7f58a9b14d6f4c7ad0` |
| `haasoscope_pro_max_test` | 336/544 | 228 | 2,046,280,318 | 2,043,978,323 | `ff710888e50cec55509869ceb05a91d4ac98cd5885fbc266e94577022d29b35f` |
| `lvds_converter_dualclk` | 54/54 | 14 | 1,547,820 | 1,547,820 | `8f4493e169730e9d9627551d21bb52fb9d9a0e260dc21c524ce62c7498c8a15a` |
| `orangecrab_ext_pll` | 542/735 | 154 | 220,780,953 | 220,168,196 | `8a41b844722e01f4c08e53fc6dbdfa3778823b4db996770377979dbafac74422` |
| `qfn_csi_underpad_diff` | 4/4 | 4 | 1,511,886 | 1,511,886 | `83f91e23ce3360f2491a458134218423978f507b4e5ad52cccdea36f43354edc` |
| `qfn_diffpair_escape` | 1/1 | 1 | 4 | 4 | `fc071c4d42d217e474475a4ed256bc1246602557e92465888d8aed587e6a9489` |
| `qfn_interior_pads` | 3/3 | 2 | 38 | 38 | `8dc7bf63837fe4a92a35c8a8beb6b98e4aa031ab8f50d8e3d7cb527765e9d4b9` |
| `qfn_underpad_coupling` | 0/0 | 0 | 0 | 0 | `36097d1896f2e6a71f23eb783390a9502bae3cda5d6c2d2fecb8ae4bf4db1770` |
| `rp2350_fpga_eensy_prePlane` | 179/227 | 74 | 98,788,999 | 98,788,999 | `edec6f97ff12070bef98831f73b9ee48655aa22f377a7e38fd5c460e2ab41410` |
| `sonde_u` | 66/66 | 26 | 1,221,785 | 1,221,785 | `314c0e8d05f116f32c562cfd750d039b8a2e46aa558ea1aedb876acf60fa2a1c` |
| `splitflap_driver` | 201/201 | 83 | 9,764,432 | 9,764,432 | `b2b6f69af4c7db18c74f09c47514a8746a9b785edde4765ea2dcbe35e41ca438` |
| `tigard` | 290/290 | 85 | 16,395,620 | 16,395,620 | `44731192382d98601652b55e49cd2f7bfec791805bd91e08b2e3643e5f5f979c` |
| `ulx3s` | 689/827 | 287 | 502,891,487 | 502,891,487 | `151d6b499988643bae34ba44378c1beb72552dec11bc9376f2813cf5ecbaa479` |
| `watchy` | 178/192 | 53 | 7,190,299 | 7,190,299 | `178cec1a3b3d28434b67c1b082b2ced017f5a45ab5017620cef128b036f79a49` |

## Reproduce

Use an empty scratch folder `W`, an empty build folder `B` and the KiCad 10.0.9 application
contents folder `K`. Put the bundled demos in `$W/demos`. Run from the checkout root with
these variables exported. The two history commands should each exit 1 with only DSN failures.

```sh
export PATH="$K/MacOS:$PATH" KICAD_DEMOS_DIR="$W/demos" KR_NO_SWIG=0
export PY="$K/Frameworks/Python.framework/Versions/Current/bin/python3" R="$B/hyperroute"
kicad-cli version
"$PY" -c 'import pcbnew; print(pcbnew.GetBuildVersion())'
cmake -S . -B "$B" -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_GUI=OFF -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build "$B" --target hyperroute -j 8
for s in pc krt-boards; do
  code=0
  caffeinate -dims "$PY" tools/bench_history.py repeat --series "$s" --router "$R" --threads 8 \
    --out "$W/first" --json "$W/$s.json" > "$W/$s.log" 2>&1 || code=$?
  echo "$code" > "$W/$s.exit"
  test "$code" = 1 || exit 2
done
```

The first pass supplied the fresh record. We read scores and router counts from the run and route
JSON files, compared both DRC reports by violation signature, and used `kicad_roundtrip.py` to
hash inputs and sessions and score each net from the stripped and routed boards. The checked-in
record retains these replay fields and adds the comparisons. To reconstruct the replay input
from it, run the following in the checkout containing this sweep.

```sh
export SWEEP=bench/sweeps/2026-12-30_item283-m1max-29board-repeat
"$PY" - <<'PY'
import json, os
from pathlib import Path
data = json.loads((Path(os.environ["SWEEP"])/"results.json").read_text(encoding="utf-8"))
record = {k:data[k] for k in ("schema","label","commit","kicad","routers")}
record["label"] = "Item 283 M1 Max"
for row in record["routers"]["hyperroute"]:
    del row["repeat"], row["studypc"]
(Path(os.environ["W"])/"fresh.json").write_text(json.dumps(record,indent=1)+"\n")
PY
caffeinate -dims "$PY" tools/bench_repeat.py "$W/fresh.json" --router "$R" --out "$W/replay" --json "$W/repeat.json"
```

## One-byte checks

We changed one hex digit in the recorded input hash (`0` to `1`), then separately flipped
one bit of the copied board's first byte. Both strict checks exited 1 before routing, reported
`ecc83-pp: input hash mismatch for {kicad_demos}/ecc83/ecc83-pp.kicad_pcb` and wrote no session.
The record stores both complete messages, byte offsets, hashes and exit codes under `tamper`.

```sh
"$PY" - <<'PY'
from pathlib import Path
import json, os, shutil
w = Path(os.environ["W"])
data = (w/"fresh.json").read_bytes()
row = json.loads(data)["routers"]["hyperroute"][0]
key = row["command"][3]
assert row["board"] == "ecc83-pp" and key.startswith("{kicad_demos}/")
digest = row["inputs"][key].encode()
assert data.count(digest) == 1 and digest[0:1] == b"0"
bad = data.replace(digest, b"1"+digest[1:])
assert len(data)==len(bad) and sum(a!=b for a,b in zip(data,bad)) == 1
(w/"bad.json").write_bytes(bad)
shutil.copytree(w/"demos/ecc83", w/"altered/ecc83")
p = w/"altered/ecc83/ecc83-pp.kicad_pcb"
raw = p.read_bytes()
p.write_bytes(bytes([raw[0] ^ 1])+raw[1:])
PY
for case in bad fresh; do
  demos="$W/demos"
  if [ "$case" = fresh ]; then demos="$W/altered"; fi
  code=0
  "$PY" tools/bench_repeat.py "$W/$case.json" --router "$R" --boards ecc83-pp \
    --demos-dir "$demos" --out "$W/$case-rejected" --json "$W/$case-check.json" \
    > "$W/$case-check.log" 2>&1 || code=$?
  echo "$code" > "$W/$case-check.exit"
  test "$code" = 1 && grep 'ecc83-pp: input hash mismatch' "$W/$case-check.log" || exit 2
done
```
