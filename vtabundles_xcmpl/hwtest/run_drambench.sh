#!/bin/bash
# #### JO added (2026-12-14, docs/resnet50_optimization.md 5.24): DRAM throughput of the single EVTA's load / store DMAs with
# drambench.cpp (LOAD / STORE only runs, raw instructions): one HP port, two ports, load and store at once.
# usage (on the board): sudo hwtest/run_drambench.sh [case ...]      a case = the specs of one run joined by "+"
#   e.g. sudo hwtest/run_drambench.sh w:2048:16 s:2048:200 w:2048:24+s:2048:200        (default: the list below)
#   BIN=<file in /lib/firmware> (default: the single SYS_BIN of hw/script/run_all.sh), REPS=<runs per case, default 7>
# Needs an RTL DMA bitstream ("_dma2"); the "r" kind (STORE + residual read) a "_sr" one.
# #### JO added (2026-12-15): kinds "p" / "q" = "s" / "r" with the par bit and the out halves alternating (two store lanes, "_s2"). Builds drambench when missing.
set -u
cd "$(dirname "$0")"
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
BIN=${BIN:-$(sed -n 's/^SYS_BIN=${SYS_BIN:-\(vtahw[^}]*\)}.*/\1/p' ../hw/script/run_all.sh | tail -1)}
[ -f "/lib/firmware/$BIN" ] || { echo "bitstream /lib/firmware/$BIN not found (BIN=...)"; exit 1; }
[ -x drambench ] && [ drambench -nt drambench.cpp ] || clang++-8 -O2 -std=c++14 -w drambench.cpp -o drambench -lcma -lpthread || exit 1
../hw/script/load_bit.sh "$BIN" > /dev/null 2>&1 || { echo "load_bit.sh $BIN failed"; exit 1; }
exec 9>/tmp/evta_run.lock; flock -n 9 || { echo "another EVTA run is active (/tmp/evta_run.lock)"; exit 1; }
echo "bitstream: $(cat /tmp/evta_bitstream)"
CASES=${@:-w:1:250 w:2:250 w:2048:16 i:256:250 i:512:250 i:256x8:250 s:256:250 s:2048:250 r:2048:250 \
  w:2048:24+s:2048:200 i:256x8:240+s:2048:200 w:2048:24+r:2048:200 i:256x8:240+r:2048:200}
mkdir -p trace; cd trace   # libcma writes sds_trace_data.dat to the working directory
rc=0
for c in $CASES; do
  ../drambench -r ${REPS:-7} ${c//+/ } | grep "^DRAMBENCH" || rc=1
  [ $rc = 0 ] || { echo "stopped at $c: reload the bitstream before any other run"; break; }
done
exit $rc
