#!/bin/sh
#### JO added (2026-12-23): the ZCU102's power once per interval from its INA226 rail monitors (hwmon, read only, no sudo).
#### usage (board): hwtest/power_mon.sh [seconds, default 0 = until Ctrl-C] [interval s, default 1]
#### Columns in W: PL = the eight PL rails (VCCINT is the FPGA core: the SAVTA logic), PS = the ten PS rails (A53, DDR),
#### total = PL + PS. Not in it: what has no monitor (fan, 12 V converter losses, USB / Ethernet PHY rails behind other regulators).
#### Rail names by I2C bus / address from the ZCU102 board guide (UG1182): bus 3 = PS, bus 4 = PL.
N=${1:-0}; DT=${2:-1}
rail() { case $1 in
  3-0040) echo VCCPSINTFP;; 3-0041) echo VCCPSINTLP;; 3-0042) echo VCCPSAUX;; 3-0043) echo VCCPSPLL;; 3-0044) echo MGTRAVCC;;
  3-0045) echo MGTRAVTT;; 3-0046) echo VCCO_PSDDR;; 3-0047) echo VCCOPS;; 3-004a) echo VCCOPS3;; 3-004b) echo VCCPSDDRPLL;;
  4-0040) echo VCCINT;; 4-0041) echo VCCBRAM;; 4-0042) echo VCCAUX;; 4-0043) echo VCC1V2;; 4-0044) echo VCC3V3;;
  4-0045) echo VADJ_FMC;; 4-0046) echo MGTAVCC;; 4-0047) echo MGTAVTT;; esac; }
L=""
for h in /sys/class/hwmon/hwmon*; do [ "$(cat $h/name)" = ina226 ] || continue
  d=$(basename $(readlink -f $h/device)); L="$L $h:$d:$(rail $d)"; done
printf "%-8s %7s %7s %7s | %7s %7s %7s %7s\n" time total PL PS VCCINT VCCBRAM PSINTFP PSDDR
i=0
while [ $N -eq 0 ] || [ $i -lt $N ]; do
  for e in $L; do h=${e%%:*}; r=${e##*:}; d=${e#*:}; d=${d%%:*}
    echo "$d $r $(cat $h/in2_input 2>/dev/null || cat $h/in1_input) $(cat $h/curr1_input)"; done |
  awk -v t=$(date +%H:%M:%S) '{w = $3 * $4 / 1e6; if ($1 ~ /^4-/) pl += w; else ps += w; p[$2] = w}
    END {printf "%-8s %7.2f %7.2f %7.2f | %7.2f %7.2f %7.2f %7.2f\n", t, pl + ps, pl, ps, p["VCCINT"], p["VCCBRAM"], p["VCCPSINTFP"], p["VCCO_PSDDR"]}'
  i=$((i + 1)); sleep $DT
done
