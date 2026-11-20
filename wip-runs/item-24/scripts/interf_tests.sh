#!/bin/bash
S=/tmp/i24/scripts; P=/tmp/i24/pcb-interf/interf_u.routed.kicad_pcb; ST=/tmp/i24/pcb-interf/interf_u.kicad_pcb
/usr/bin/python3 $S/t1_reroute.py $P $ST /tmp/i24/t1-interf /DONE /MA15 /PC-A4 /PC-A8 /PC-A9 > /tmp/i24/t1-interf.jsonl 2> /tmp/i24/t1-interf.err
/usr/bin/python3 $S/t1_reroute.py $P $ST /tmp/i24/t1-interf --together /DONE /MA15 /PC-A4 /PC-A8 /PC-A9 > /tmp/i24/t1-interf-together.json 2>> /tmp/i24/t1-interf.err
/usr/bin/python3 $S/margin_drc.py $P /tmp/i24/margin-interf-10 0.010 > /tmp/i24/margin-interf-10.json 2>> /tmp/i24/t1-interf.err
/usr/bin/python3 $S/margin_drc.py $P /tmp/i24/margin-interf-0 0.0 > /tmp/i24/margin-interf-0.json 2>> /tmp/i24/t1-interf.err
echo done
