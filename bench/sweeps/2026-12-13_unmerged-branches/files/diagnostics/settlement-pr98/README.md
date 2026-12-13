# PR 98 settlement-priority experiment

## Hypothesis recorded before dispatch

On ulx3s, try settling the conflicting net with the fewest already clean routed branches first. Break ties by the existing conflict count, then by the existing net order. Count actual branches, so repeating a reference to the same physical pad cannot raise this priority cost. Leave repair acceptance, work budgets, and pad deduplication unchanged.

I expect `FTDI_TXD` and `WIFI_GPIO26` to come back if this avoids the `BTN_L` endgame cascade. I also expect it to reopen the opportunities for `/flash/FLASH_MOSI` and `USB_FTDI_D-`, reaching at least 609/827 native without restoring the old conflicting `/usb/ANT_433MHz` route. If those second-chance recoveries fail, the two direct recoveries alone are short of the bar.

The #98 capture has nonzero endgame work on interf_u, pic_programmer, StickHub, coldfire and video, and on the four fb_t2q boards, haasoscope_pro_max_test, orangecrab_ext_pll, rp2350_fpga_eensy_prePlane, splitflap_driver, tigard, ulx3s and watchy. These are the most likely to change. Any board that enters conflict settlement could change even when its old endgame logged zero expansions. I expect already conflict-free boards to retain their sessions. In particular, inherited esp_prog DRC may remain even when this ordering has no effect there. That would still fail the requested zero-DRC bar.

The workflow runs the eight demos and the 21 KRT boards twice each for pinned main, #98 and this experiment. Require both repetitions to match by SES bytes, routed counts and expansions, ulx3s at or above 609/827 natively, no board below #98's routed counts, and zero route-induced KiCad findings on every board. Report expansions per board. Hosted wall time is excluded.
