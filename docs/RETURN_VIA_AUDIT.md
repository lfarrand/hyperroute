# Return paths at signal layer changes

## Saved copper, 19 December 2026

The audit read the eight KiCad 10.0.9 demos and 21 KRT boards at commit
`154c28aa381d3dbdddc5c6eec5ed0110bb2949ea` on Windows (MinGW GCC 16.2.0).
It used the saved tracks, vias, pads and fills. It did not change the boards, fill zones
or run the router. These counts do not verify the output of a new routing run.

The audit reported 1,314 transitions. The nearest connected return was within 2.5 mm
for 14 transitions and beyond 2.5 mm for 416. For 752 transitions the local reference
copper was missing or ambiguous. For 132 transitions the stackup was missing or incomplete.

To repeat the check, use the demo paths in `tools/bench.py` and the native board files
in `bench/corpus/krt`. Read each file with `read_kicad_pcb_file`. Set
`SiAuditOptions::audit_all_signal_nets_for_ref_and_return` to true and keep the other
defaults. Call `audit_board_signal_integrity` with no project rules. Count each status
in `reference_transitions`. The JSON status for unavailable evidence is `unknown`.

The via column counts all via objects, including those on reference nets. The other
columns count transitions between consecutive signal contacts on a via stack or plated
pin. A shared continuous reference gives no row. A board with no rows has no reported
transition. This is not a pass for the board. See the [user guide](USER_GUIDE.md#check-the-return-path-at-a-signal-via)
for the capacitor identification and connection rules.

| Suite | Board | Stackup present | Vias | Pass | Fail | Unknown |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| demo | ecc83-pp | yes | 0 | 0 | 0 | 0 |
| demo | interf_u | yes | 84 | 0 | 0 | 81 |
| demo | pic_programmer | yes | 6 | 0 | 0 | 11 |
| demo | StickHub | yes | 87 | 8 | 1 | 18 |
| demo | multichannel_mixer-unrouted | no | 19 | 0 | 0 | 0 |
| demo | complex_hierarchy | yes | 0 | 0 | 0 | 0 |
| demo | kit-dev-coldfire-xilinx_5213 | yes | 253 | 2 | 38 | 130 |
| demo | video | yes | 808 | 4 | 377 | 319 |
| KRT | cap_chain | no | 0 | 0 | 0 | 0 |
| KRT | esp_prog | no | 0 | 0 | 0 | 0 |
| KRT | fb_t2q_fresh | yes | 9 | 0 | 0 | 9 |
| KRT | fb_t2q_human | yes | 119 | 0 | 0 | 97 |
| KRT | fb_t2q_pairs | yes | 9 | 0 | 0 | 9 |
| KRT | fb_t2q_pairs2 | yes | 11 | 0 | 0 | 11 |
| KRT | flat_hierarchy | yes | 0 | 0 | 0 | 0 |
| KRT | glasgow_revC | yes | 0 | 0 | 0 | 0 |
| KRT | haasoscope_pro_max_test | yes | 4 | 0 | 0 | 0 |
| KRT | lvds_converter_dualclk | yes | 0 | 0 | 0 | 0 |
| KRT | orangecrab_ext_pll | no | 136 | 0 | 0 | 132 |
| KRT | qfn_csi_underpad_diff | no | 0 | 0 | 0 | 0 |
| KRT | qfn_diffpair_escape | no | 0 | 0 | 0 | 0 |
| KRT | qfn_interior_pads | no | 0 | 0 | 0 | 0 |
| KRT | qfn_underpad_coupling | no | 0 | 0 | 0 | 0 |
| KRT | rp2350_fpga_eensy_prePlane | yes | 70 | 0 | 0 | 67 |
| KRT | sonde_u | yes | 0 | 0 | 0 | 0 |
| KRT | splitflap_driver | no | 0 | 0 | 0 | 0 |
| KRT | tigard | no | 0 | 0 | 0 | 0 |
| KRT | ulx3s | yes | 0 | 0 | 0 | 0 |
| KRT | watchy | yes | 0 | 0 | 0 | 0 |
