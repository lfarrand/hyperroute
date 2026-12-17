# Item 99. Copper clearance

The reference is `main` at `5e76d9db`. The router source is `7d600f95`.
The PC was in use. These checks give no speed data.
The PC has an AMD Ryzen 9 9950X3D2 with 16 cores and 32 logical processors.

The Release build used MinGW GCC 16.2, C++20, `-O3 -DNDEBUG -ffp-contract=off` and static linkage.
The KiCad CLI and the KiCad Python module each gave version 10.0.9.

## Checks without a new board run

The 1,015 CTest cases outside the nine live Python groups passed.
The final focused run included the new pad case and the golden sessions.
All 24 cases passed 333 assertions.
MSVC 19.52 accepted the seven changed C++ source and test files with `/Zs /W4 /WX`.

[Coverage](coverage.json) lists the executable lines that this change adds to the four C++ sources and the two Python tools.
GCC used `--coverage` on the four sources with the CLI, route plan and clearance tests.
The filters were `[clearance_metrics],[clearance_scale],[reverse]`.
Coverage.py 7.18.0 ran `Table` and `CopperAuditHistory` in `tests/python/test_tools.py`.
The tests reached all 128 executable lines in this check.

## Replay of saved sessions

[The replay](archived-sessions.json) uses the KiCad 10.0.9 inputs and sessions from the
[open connection ledger](../2026-12-16_open-connection-ledger/README.md).
The SHA-256 of each session and each DSN body agrees with the ledger.
The DSN body excludes the first line because it contains the export path.

For each board, the check read the DSN and the session with `read_dsn` and `read_ses_file`.
It matched each wire by net and layer and each via by net and padstack.
It called `detail::clearance_metrics` on that copper with the project minimum clearance in micrometers.
The two output columns are ratios without units.

There are 28 boards with a measurable gap.
The session for `qfn_underpad_coupling` contains no tracks. Both fields are `null`.
The share is zero on `cap_chain` and `qfn_diffpair_escape`.
Session coordinates can differ from the coordinates in memory because the writer rounds them.
This replay does not establish session equality or new DRC results for the two builds.
