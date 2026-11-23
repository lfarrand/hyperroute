# Step 09: tracing `glasgow_revC`'s 967 "no legal grid terminal" pads (in progress)

Investigation of `glasgow_revC` (`bench/corpus/krt/glasgow_revC.kicad_pcb` + `glasgow_revC.kicad_pro`,
`main` at `9557422`), tracing the 967 "no legal grid terminal" notes and the historical `44/811`
routed count (`163/946` by the router's count, 0 vias, 1,348,095 expansions).

Status: work in progress. Initial static analysis of `glasgow_revC.kicad_pcb` and CI artifact
`45143482009` (`benchmark-krt-boards-hyperroute`) is complete; inspecting KiCad's exported
`glasgow_revC.dsn` from the canonical `9557422` baseline and building the representative
legal/illegal geometry fixture next.
