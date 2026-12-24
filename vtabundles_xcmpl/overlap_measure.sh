#!/bin/sh
#### JO added (2026-12-24, docs/savta_performance_analysis.md 2): the run times of one model with only the load / only the store /
#### only the compute left in every replayed run (time-only runs: the results are wrong), for overlap_summary.py.
#### usage (board, in vtabundles_xcmpl, not as root: it calls sudo itself):
####   ./overlap_measure.sh <Dir> [exe suffix _pcsys] [out dir /tmp/overlap_<Dir>]
#### STREAM=1 keeps the conv0 input stream (conv0 as one run per tile row, bound by the CPU's packing; default 0: packed first,
#### one run). EXTRA="Li:EVTA_TIME_NO_LG=3 EVTA_MEMEXP=14 Lw:..." is not parsed: edit the list below for other variants.
#### About 35 s per variant. A pooling STORE (conv0 + max pool) is never shrunk (it hung the board once), so the L / C variants
#### of such a run still hold its store. Each variant ends in exit=1 (wrong result); the two "norm" runs must be exit=0.
D=${1:?Dir}; SUF=${2:-_pcsys}; OUT=${3:-/tmp/overlap_$D}
ST="EVTA_INPUT_STREAM=${STREAM:-0}"
mkdir -p $OUT
run() {   # name, variables
  sudo sh -c "env EVTA_ASYNC=0 EVTA_REPLAY_LOG=2 $ST $2 hw/script/run_prof.sh -s $SUF -n 5 $D" > $OUT/$1.out 2>&1
  grep EVTA_RUN hw/$D/${SUF#_}.log > $OUT/$1.log
  echo "$1: $(wc -l < $OUT/$1.log) runs, $(grep -o 'exit=[0-9]*' $OUT/$1.out | head -1), $(grep -o 'top-1 [0-9]*' $OUT/$1.out | head -1)"
}
run norm ""
run LS "EVTA_TIME_NO_LG=3"                    # load + store (GEMMs one step, no load <-> compute tokens)
run C  "EVTA_TIME_NO_LG=1 EVTA_MEMEXP=15"     # compute (all LOADs / STOREs one element)
run S  "EVTA_TIME_NO_LG=3 EVTA_MEMEXP=7"      # store (LOADs one element, GEMMs one step)
run L  "EVTA_TIME_NO_LG=3 EVTA_MEMEXP=8"      # load (STOREs one element, GEMMs one step)
run Li "EVTA_TIME_NO_LG=3 EVTA_MEMEXP=14"     # input LOADs only
run Lw "EVTA_TIME_NO_LG=3 EVTA_MEMEXP=13"     # weight LOADs only
run norm2 ""
echo "logs in $OUT; next: ./overlap_summary.py $OUT"
