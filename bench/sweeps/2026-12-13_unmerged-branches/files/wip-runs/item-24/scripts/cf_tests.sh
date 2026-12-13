#!/bin/bash
S=/tmp/i24/scripts; B=kit-dev-coldfire-xilinx_5213; P=/tmp/i24/pcb-coldfire/$B.routed.kicad_pcb; ST=/tmp/i24/pcb-coldfire/$B.kicad_pcb
mapfile -t NETS < /tmp/i24/cf-nets.txt
/usr/bin/python3 $S/t1_reroute.py $P $ST /tmp/i24/t1-cf "${NETS[@]}" > /tmp/i24/t1-cf.jsonl 2> /tmp/i24/t1-cf.err
/usr/bin/python3 $S/t1_reroute.py $P $ST /tmp/i24/t1-cf --together "${NETS[@]}" > /tmp/i24/t1-cf-together.json 2>> /tmp/i24/t1-cf.err
/usr/bin/python3 $S/margin_drc.py $P /tmp/i24/margin-cf-10 0.010 > /tmp/i24/margin-cf-10.json 2>> /tmp/i24/t1-cf.err
/usr/bin/python3 $S/e_reroute.py /tmp/i24/hr-coldfire/$B.routed.kicad_pcb /tmp/i24/hr-coldfire/$B.kicad_pcb /tmp/i24/e-cf /tmp/i24/e-cf-spec.json > /tmp/i24/e-cf.jsonl 2> /tmp/i24/e-cf.err
echo done
