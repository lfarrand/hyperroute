# Item 102 agreement

Parts, regions and nets require exact matches. The next three columns test only
the switch decision. Other counts labelled non-switch nets correctly rejected.
Each fraction shows matches / labels. A cell with no labels shows n/a. Bootstrap counts
predictions only. No label tests them.

| Board | Split | Parts | Regions | Nets | Converter | Motor | Other | Bootstrap |
|---|---|---|---|---|---|---|---|---|
| complex_hierarchy | calibration | 11/12 | 2/3 | 2/3 | n/a | n/a | 3/3 | 0 |
| ecc83-pp | verification | 0/3 | 0/1 | 1/2 | n/a | n/a | 2/2 | 0 |
| interf_u | calibration | 4/4 | 1/2 | 3/3 | n/a | n/a | 3/3 | 0 |
| kit-dev-coldfire-xilinx_5213 | verification | 2/3 | 2/3 | 3/3 | n/a | n/a | 3/3 | 0 |
| multichannel_mixer-unrouted | verification | 5/5 | 5/5 | 2/3 | n/a | n/a | 3/3 | 0 |
| pic_programmer | calibration | 6/6 | 2/3 | 4/5 | 0/1 | n/a | 4/4 | 0 |
| StickHub | verification | 2/2 | 2/2 | 4/4 | n/a | n/a | 4/4 | 0 |
| video | verification | 8/13 | 1/3 | 2/3 | n/a | n/a | 3/3 | 0 |
| cap_chain | verification | n/a | n/a | n/a | n/a | n/a | n/a | 0 |
| esp_prog | calibration | 2/3 | 1/2 | 3/3 | n/a | n/a | 3/3 | 0 |
| fb_t2q_fresh | verification | 2/2 | 1/1 | 3/3 | n/a | n/a | 3/3 | 0 |
| fb_t2q_human | verification | 2/2 | 1/1 | 3/3 | n/a | n/a | 3/3 | 0 |
| fb_t2q_pairs | verification | 2/2 | 1/1 | 3/3 | n/a | n/a | 3/3 | 0 |
| fb_t2q_pairs2 | verification | 2/2 | 1/1 | 3/3 | n/a | n/a | 3/3 | 0 |
| flat_hierarchy | calibration | 5/6 | 0/3 | 5/5 | 1/1 | n/a | 4/4 | 0 |
| glasgow_revC | verification | 3/3 | 2/2 | 3/3 | n/a | n/a | 3/3 | 0 |
| haasoscope_pro_max_test | verification | 3/3 | 0/1 | 1/1 | n/a | n/a | 1/1 | 0 |
| lvds_converter_dualclk | verification | 3/3 | 0/1 | 6/6 | n/a | n/a | 6/6 | 0 |
| orangecrab_ext_pll | calibration | 4/9 | 2/5 | 1/4 | 0/3 | n/a | 1/1 | 0 |
| qfn_csi_underpad_diff | verification | n/a | n/a | 2/2 | n/a | n/a | 2/2 | 0 |
| qfn_diffpair_escape | verification | n/a | n/a | n/a | n/a | n/a | n/a | 0 |
| qfn_interior_pads | verification | n/a | n/a | n/a | n/a | n/a | n/a | 0 |
| qfn_underpad_coupling | verification | n/a | n/a | n/a | n/a | n/a | n/a | 0 |
| rp2350_fpga_eensy_prePlane | verification | 1/6 | 0/3 | 4/4 | 2/2 | n/a | 2/2 | 0 |
| sonde_u | calibration | 2/2 | 0/1 | 2/2 | n/a | n/a | 2/2 | 0 |
| splitflap_driver | calibration | 0/16 | 0/5 | 28/53 | n/a | 24/24 | 5/29 | 0 |
| tigard | verification | 3/5 | 1/3 | 2/3 | n/a | n/a | 3/3 | 0 |
| ulx3s | verification | 8/8 | 4/4 | 5/5 | 3/3 | n/a | 2/2 | 0 |
| watchy | verification | 3/4 | 2/3 | 2/3 | n/a | n/a | 3/3 | 0 |
| Item 47 sample | calibration | 2/19 | 1/7 | 31/56 | n/a | 24/24 | 8/32 | 0 |
| Item 47 sample | verification | 13/13 | 7/7 | 11/11 | 3/3 | n/a | 8/8 | 0 |
| All | calibration | 34/58 | 8/24 | 48/78 | 1/5 | 24/24 | 25/49 | 0 |
| All | verification | 49/66 | 23/35 | 49/54 | 5/5 | n/a | 49/49 | 0 |

## Labelled switch nodes

| Board | Net | Reported role | Evidence |
|---|---|---|---|
| pic_programmer | Net-(D10-A) | digital_signal | default digital signal |
| flat_hierarchy | Net-(D10-A) | switching_node | topological inductor-to-switch bridge |
| orangecrab_ext_pll | Net-(L1-Pad1) | digital_signal | default digital signal |
| orangecrab_ext_pll | Net-(L2-Pad1) | digital_signal | default digital signal |
| orangecrab_ext_pll | Net-(L3-Pad1) | digital_signal | default digital signal |
| rp2350_fpga_eensy_prePlane | Net-(U7-SW) | switching_node | switching-node net name |
| rp2350_fpga_eensy_prePlane | Net-(U6-VREG_LX) | switching_node | switching-node net name |
| splitflap_driver | /OUT_A_PHASE_A | switching_node | switching-node net name |
| splitflap_driver | /OUT_A_PHASE_B | switching_node | switching-node net name |
| splitflap_driver | /OUT_A_PHASE_C | switching_node | switching-node net name |
| splitflap_driver | /OUT_A_PHASE_D | switching_node | switching-node net name |
| splitflap_driver | /OUT_B_PHASE_A | switching_node | switching-node net name |
| splitflap_driver | /OUT_B_PHASE_B | switching_node | switching-node net name |
| splitflap_driver | /OUT_B_PHASE_C | switching_node | switching-node net name |
| splitflap_driver | /OUT_B_PHASE_D | switching_node | switching-node net name |
| splitflap_driver | /OUT_C_PHASE_A | switching_node | switching-node net name |
| splitflap_driver | /OUT_C_PHASE_B | switching_node | switching-node net name |
| splitflap_driver | /OUT_C_PHASE_C | switching_node | switching-node net name |
| splitflap_driver | /OUT_C_PHASE_D | switching_node | switching-node net name |
| splitflap_driver | /OUT_D_PHASE_A | switching_node | switching-node net name |
| splitflap_driver | /OUT_D_PHASE_B | switching_node | switching-node net name |
| splitflap_driver | /OUT_D_PHASE_C | switching_node | switching-node net name |
| splitflap_driver | /OUT_D_PHASE_D | switching_node | switching-node net name |
| splitflap_driver | /OUT_E_PHASE_A | switching_node | switching-node net name |
| splitflap_driver | /OUT_E_PHASE_B | switching_node | switching-node net name |
| splitflap_driver | /OUT_E_PHASE_C | switching_node | switching-node net name |
| splitflap_driver | /OUT_E_PHASE_D | switching_node | switching-node net name |
| splitflap_driver | /OUT_F_PHASE_A | switching_node | switching-node net name |
| splitflap_driver | /OUT_F_PHASE_B | switching_node | switching-node net name |
| splitflap_driver | /OUT_F_PHASE_C | switching_node | switching-node net name |
| splitflap_driver | /OUT_F_PHASE_D | switching_node | switching-node net name |
| ulx3s | /power/L1 | switching_node | topological inductor-to-switch bridge |
| ulx3s | /power/L2 | switching_node | topological inductor-to-switch bridge |
| ulx3s | /power/L3 | switching_node | topological inductor-to-switch bridge |

## All disagreements

| Board | Label | Expected | Reported |
|---|---|---|---|
| complex_hierarchy | part U101 | power | unclassified |
| complex_hierarchy | region supply | power U101 U102 | unclassified |
| complex_hierarchy | net /ampli_ht_horizontal/Vpil_0_3,3V | analog_or_rf | power_rail |
| ecc83-pp | part U1 | analog_rf | digital |
| ecc83-pp | part R1 | analog_rf | digital |
| ecc83-pp | part R2 | analog_rf | digital |
| ecc83-pp | region amplifier | analog_rf R1 R2 U1 | digital R1 R2 U1 |
| ecc83-pp | net Net-(U1A-G) | analog_or_rf | digital_signal |
| interf_u | region bus | digital U1 U2 U3 | digital U1 U3 / digital U2 |
| kit-dev-coldfire-xilinx_5213 | part U102 | digital | power |
| kit-dev-coldfire-xilinx_5213 | region cpu | digital U102 | power U102 |
| multichannel_mixer-unrouted | net /CH1/OUT | analog_or_rf | digital_signal |
| pic_programmer | region programmer | digital U1 U2 | digital U1 / digital U2 |
| pic_programmer | net Net-(D10-A) | switching_node | digital_signal |
| video | part U11 | digital | mixed |
| video | part U1 | digital | mixed |
| video | part U20 | analog_rf | power |
| video | part L1 | analog_rf | power |
| video | part L6 | analog_rf | power |
| video | region pci | digital U1 U11 | mixed U1 U11 |
| video | region modulator | analog_rf L1 L6 U20 | power L1 L6 U20 |
| video | net /modul/CHROM | analog_or_rf | digital_signal |
| esp_prog | part U2 | power | digital |
| esp_prog | region supply | power U2 | digital U2 |
| flat_hierarchy | part U2 | digital | power |
| flat_hierarchy | region boost | power D10 L1 U4 | power D10 L1 U2 U3 U4 |
| flat_hierarchy | region linear | power U3 | power D10 L1 U2 U3 U4 |
| flat_hierarchy | region programmer | digital U1 U2 | power D10 L1 U2 U3 U4 / digital U1 |
| haasoscope_pro_max_test | region logic | digital U1 U2 U3 | digital U3 / digital U1 / digital U2 |
| lvds_converter_dualclk | region receiver | digital IC2 IC3 IC4 | digital IC2 IC3 / digital IC4 |
| orangecrab_ext_pll | part U1 | power | digital |
| orangecrab_ext_pll | part L1 | power | digital |
| orangecrab_ext_pll | part U2 | power | digital |
| orangecrab_ext_pll | part L2 | power | digital |
| orangecrab_ext_pll | part U5 | power | digital |
| orangecrab_ext_pll | region core | power L1 U1 | digital L1 L2 U1 U2 |
| orangecrab_ext_pll | region io | power L2 U2 | digital L1 L2 U1 U2 |
| orangecrab_ext_pll | region charger | power U5 | digital U5 |
| orangecrab_ext_pll | net Net-(L1-Pad1) | switching_node | digital_signal |
| orangecrab_ext_pll | net Net-(L2-Pad1) | switching_node | digital_signal |
| orangecrab_ext_pll | net Net-(L3-Pad1) | switching_node | digital_signal |
| rp2350_fpga_eensy_prePlane | part U7 | power | mixed |
| rp2350_fpga_eensy_prePlane | part L2 | power | mixed |
| rp2350_fpga_eensy_prePlane | part L1 | power | mixed |
| rp2350_fpga_eensy_prePlane | part U6 | digital | mixed |
| rp2350_fpga_eensy_prePlane | part U1 | digital | mixed |
| rp2350_fpga_eensy_prePlane | region regulator | power L2 U7 | mixed L2 U7 |
| rp2350_fpga_eensy_prePlane | region coreSupply | power L1 | mixed L1 U1 U6 |
| rp2350_fpga_eensy_prePlane | region logic | digital U1 U2 U6 | mixed L1 U1 U6 / digital U2 |
| sonde_u | region buffers | digital U1 U2 | digital U1 / digital U2 |
| splitflap_driver | part U2 | power | mixed |
| splitflap_driver | part U6 | power | mixed |
| splitflap_driver | part J3 | power | mixed |
| splitflap_driver | part J5 | power | mixed |
| splitflap_driver | part J6 | power | mixed |
| splitflap_driver | part U8 | power | mixed |
| splitflap_driver | part U10 | power | mixed |
| splitflap_driver | part J7 | power | mixed |
| splitflap_driver | part J12 | power | mixed |
| splitflap_driver | part J13 | power | mixed |
| splitflap_driver | part U1 | digital | mixed |
| splitflap_driver | part U5 | digital | mixed |
| splitflap_driver | part U7 | digital | mixed |
| splitflap_driver | part U9 | digital | mixed |
| splitflap_driver | part U4 | digital | mixed |
| splitflap_driver | part U3 | digital | mixed |
| splitflap_driver | region motorABC | power J3 J5 J6 U2 U6 | mixed J3 U1 U2 / mixed J5 J6 U5 U6 |
| splitflap_driver | region motorDEF | power J12 J13 J7 U10 U8 | mixed J13 U10 U7 / mixed J12 J7 U8 U9 |
| splitflap_driver | region shift | digital U1 U5 U7 U9 | mixed J3 U1 U2 / mixed J13 U10 U7 / mixed J5 J6 U5 U6 / mixed J12 J7 U8 U9 |
| splitflap_driver | region sensors | digital U4 | mixed U3 U4 |
| splitflap_driver | region buffer | digital U3 | mixed U3 U4 |
| splitflap_driver | net /LATCH_IN | control_or_enable | digital_signal |
| splitflap_driver | net /MOTOR_A_PHASE_A | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_A_PHASE_B | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_A_PHASE_C | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_A_PHASE_D | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_B_PHASE_A | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_B_PHASE_B | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_B_PHASE_C | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_B_PHASE_D | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_C_PHASE_A | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_C_PHASE_B | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_C_PHASE_C | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_C_PHASE_D | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_D_PHASE_A | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_D_PHASE_B | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_D_PHASE_C | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_D_PHASE_D | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_E_PHASE_A | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_E_PHASE_B | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_E_PHASE_C | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_E_PHASE_D | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_F_PHASE_A | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_F_PHASE_B | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_F_PHASE_C | control_or_enable | switching_node |
| splitflap_driver | net /MOTOR_F_PHASE_D | control_or_enable | switching_node |
| tigard | part U1 | power | unclassified |
| tigard | part U2 | power | unclassified |
| tigard | region supplies | power U1 U2 | unclassified |
| tigard | region bus | digital U5 U6 | digital U5 / digital U6 |
| tigard | net /EECLK | clock_or_high_speed | digital_signal |
| watchy | part U3 | power | digital |
| watchy | region charger | power J1 U3 | digital U3 / power J1 |
| watchy | net Net-(AE1-FEED) | analog_or_rf | digital_signal |
