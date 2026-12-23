#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# The state of the Mac before and after a timed block: power, power mode, sleep, thermal state and load.
echo "time: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
echo "power: $(pmset -g batt | head -1)"
echo "battery: $(pmset -g batt | sed -n 2p | awk '{print $3, $4}')"
echo "powermode: $(pmset -g | awk '/powermode/{print $2}')"
echo "lowpowermode: $(pmset -g | awk '/lowpowermode/{print $2}')"
echo "sleep: $(pmset -g | awk '/^ sleep/{print $2}')"
echo "therm: $(pmset -g therm | tr '\n' ' ')"
echo "load: $(sysctl -n vm.loadavg)"
echo "uptime: $(uptime | sed 's/,.*//')"
echo "competing: $(ps -axo comm | grep -E -c '(hyperroute|clang|cc1plus|cmake|ninja|kicad|pcbnew|make)$')"
echo "top5: $(ps -axo pcpu,comm -r | sed -n 2,6p | awk '{n=split($2,a,"/"); printf "%s %s; ", $1, a[n]}')"
