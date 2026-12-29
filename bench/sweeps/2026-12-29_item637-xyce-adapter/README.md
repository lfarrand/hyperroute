# Item 637. Serial Xyce reference, 29 December 2026

The four synthetic circuits in `tests/fixtures/item637/` passed on Linux x86-64.
The host ran the serial XyceNF Release 7.10.0 executable from the official
RHEL 8 RPM in a local directory. Only the child process used the solver.
The references were native-mna-1 and ngspice 45.2. The base was
`b7f9adda06d709ca598f9b64b46e2a98205ea105` (item 635).

| Circuit | Analysis | Accepted points | Result |
| --- | --- | ---: | --- |
| Inverting amplifier | Operating point | 1 | -0.999890 V for a 0.1 V input |
| PDN with 50 milliohm path | Decreasing DC load | 3 | 0.90 V at 2 A and 1.00 V at 0 A |
| RC filter | AC | 601 | 1591.49 Hz cutoff, within 0.5% of theory |
| Coupled PEX lines | Transient | 5706 | 1.430 mV peak at the quiet terminal |

The static and AC peak differences were below 1e-10 V. Item 635 compared
both full transient traces on the union of sample times. The maximum absolute
difference was 65.62 microvolts against native and 33.47 microvolts against
ngspice. Both met 1 mV RMS and 5 mV peak. The transient solver rejected
nine trial steps and reached the requested stop time. No linear solve failed.
The deck specifies the stop as `1.5e-9` so all three solvers give the same
binary64 endpoint. The comparator rejects even a one-bit interval difference.

The item 286 checker traced the adapter tests and their children with only
loopback in the network namespace. It detected no IP socket or connection.
The mock tests use a private PATH and check cleanup after success and failure.
The reference engines produced byte-identical JSON and HTML before and after
the change for all four circuits.

## Repeat the check

Put the serial `Xyce` and `ngspice` executables on PATH. From the repository
root, run these commands after the test build.

```sh
KR_TEST_XYCE=1 KR_TEST_NGSPICE=1 build-gcc/tests/kr_tests '[item637]'
for case in amp pdn rc; do
  build-gcc/hyperroute --spice "tests/fixtures/item637/$case.cir" \
    --spice-engine xyce --report "build-gcc/$case.json"
done
build-gcc/hyperroute --spice tests/fixtures/item637/pair.cir \
  --spice-pex tests/fixtures/item637/pair.spice --spice-engine xyce \
  --report build-gcc/pair.json
```

`results.json` retains the reports without the axis and sample arrays.
It adds the fixture names, platform, date, base commit and reference versions.
