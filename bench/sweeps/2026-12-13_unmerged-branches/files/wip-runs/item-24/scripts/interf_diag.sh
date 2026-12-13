#!/bin/bash
S=/tmp/i24/scripts; P=/tmp/i24/pcb-interf/interf_u.routed.kicad_pcb; ST=/tmp/i24/pcb-interf/interf_u.kicad_pcb
k=0
for extra in "--clearance-margin-um 2" "--grid-um 100" "--grid-um 100 --clearance-margin-um 2" "--grid-um 79.375"; do
  k=$((k+1)); T1_EXTRA="$extra" /usr/bin/python3 $S/t1_reroute.py $P $ST /tmp/i24/t1-interf-diag$k /PC-A4 /PC-A8 >> /tmp/i24/t1-interf-diag.jsonl 2>> /tmp/i24/t1-interf-diag.err
done
echo done
