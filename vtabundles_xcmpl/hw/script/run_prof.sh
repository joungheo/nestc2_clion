#!/bin/bash
# Run profiling bundles and keep each full output in <Dir>/<suffix>.log:
#   _prof  (default) built in ../build_prof  (-DNESTC_EVTA_PROFILE=ON -DBUNDLE_EXE_SUFFIX=_prof): per VTA run
#   _timed           built in ../build_timed (-DBUNDLE_TIMED=ON -DBUNDLE_EXE_SUFFIX=_timed): per statement,
#                    also <Dir>/timing.csv
# Executable, input and golden come from the "run <dir> <exe> <input> <golden>" lines of run_all.sh. Reloads the bitstream before each run.
# usage: sudo hw/script/run_prof.sh [-s _timed] [-n <runs, default 25>] [-l] [-r] [-t <threads>] Dir [Dir ...]     (or hw_<set>/script/run_prof.sh)
#        sudo hw/script/run_prof.sh [-s _timed] [all|hw_bundles]   (no Dir = every run line of run_all.sh)
# e.g.:  sudo hw_multievtax4/script/run_prof.sh -s _sysprof -n 25 -l -r MultiEVTAResnet18Test
#        sudo hw/script/run_prof.sh -s _systimed -r -t 4 Resnet18Test
#        (-s suffix: _prof _timed _sysprof _systimed _sys; -n runs; -l lockstep (multi-EVTA); -r chrt -f 10;
#         -t OMP_NUM_THREADS, default 1 or OMP_NUM_THREADS of the environment)
# One line per Dir (exit, golden check, total time) is also written to result/<suffix>_summary.txt, printed at the end.
#### JO added (2026-11-04): --help lists the options; the output and the summary start with the bitstream (name, date, md5,
#### EVTA count, clock and features read from the name, ../bininfo.sh) and the settings of this run.
#### JO added (2026-10-26): also in hw_multievtax2/ and hw_multievtax4/ (copied there by collect_hw_bundles.py):
#### build dirs build_<set>_prof / build_<set>_timed. An executable with several timed .cpp (one per EVTA or VTA
#### partition) prints one table each (header names the .cpp) and writes timing_<cpp>.csv each.
set -u
#### JO added (2026-10-29): files written here are not writable by group / others
umask 022
#### JO changed (2026-10-27): this script is in <hw dir>/script/ (the part of the hw dir in git); runs in the hw dir
#cd "$(dirname "$0")"
cd "$(dirname "$0")/.."; RUN_ALL=script/run_all.sh
#### JO added (2026-11-27): RUN_LIST=<file> (relative to the hw dir) takes the run lines from that file instead (ablation_mnv2.sh);
#### the bitstream lines are still read from it, so pass BIN= too
RUN_ALL=${RUN_LIST:-$RUN_ALL}
#### JO added: build dir prefix of this hw dir (hw/ -> ../build, hw_<set>/ -> ../build_<set>)
HWD=$(basename "$PWD"); BLD=../build${HWD#hw}
#### JO changed: bitstream from run_all.sh of this hw dir (hw/: single EVTA, hw_multievtax2/: 2 EVTAs)
#BIN=zcu102_1x16_i8w8a32_16_16_19_18.bin
#### JO changed (2026-10-26): run_all.sh has BIN=${BIN:-<file>} -> take <file>; BIN=<file> in the environment wins
#BIN=$(sed -n "s/^BIN=//p" run_all.sh)
#### JO changed (2026-10-28): after -s (below): -s _sys* takes SYS_BIN of run_all.sh (the systolic bitstream)
#BIN=${BIN:-$(sed -n 's/^BIN=\${BIN:-\(.*\)}$/\1/p; s/^BIN=\([^$].*\)$/\1/p' $RUN_ALL)}
#[ -f /lib/firmware/$BIN ] || { echo "bitstream /lib/firmware/$BIN not found"; exit 1; }
#### JO added (2026-11-04): --help / -h (anywhere in the arguments) prints the options and exits, no sudo needed
usage() {
  echo "usage: sudo $0 [options] [Dir ...|all]"
  echo "  Runs the bundles of the run lines of $RUN_ALL (no Dir or 'all' = every one), reloading the bitstream before each."
  #### JO added (2026-11-04): the bitstreams of this hw dir
  for v in BIN SYS_BIN; do d=$(sed -n 's/^'$v'=\${'$v':-\(.*\)}$/\1/p; s/^'$v'=\([^$].*\)$/\1/p' script/run_all.sh)
    [ -n "$d" ] && echo "  $v of script/run_all.sh: $d$([ -f /lib/firmware/$d ] || echo '  (not in /lib/firmware)')"; done
  [ -n "${BIN:-}" ] && echo "  BIN= in the environment: $BIN (used instead)"
  cat <<EOU
options:
  -s <suffix>   which build of the executables to run (default _prof):
                  _prof      ${BLD}_prof      EVTA time per EVTA call (VTA_SYNC events; prof_summary.py: per-conv ms, GOPS)
                  _timed     ${BLD}_timed     wall time per bundle statement (timing.csv; run_times.py: medians of runs 2..n)
                  _sysprof   ${BLD}_sysprof   as _prof, systolic vtalib (vtalib-zcu102-systolic), on SYS_BIN
                  _systimed  ${BLD}_systimed  as _timed, systolic vtalib, on SYS_BIN
                  _sys       ${BLD}_sys       systolic vtalib without timing, on SYS_BIN
                  _pcsys*    (any)            systolic vtalib executables cross-built on the host PC, on SYS_BIN
                -s _sys* and _pcsys* load SYS_BIN of $RUN_ALL, the others BIN of $RUN_ALL
  -n <runs>     inferences per executable (default 25): hw/ BUNDLE_RUNS, hw_<set>/ MULTI_RUNS per EVTA copy
  -l            lockstep: the multi-EVTA copies start every EVTA call together (MULTI_LOCKSTEP=1)
  -r            real time: chrt -f 10 (no other process takes a core from the EVTA polling threads)
  -t <threads>  OMP_NUM_THREADS of the executable (default 1, or OMP_NUM_THREADS of the environment)
  -h, --help    this text
environment:
  BIN=<file in /lib/firmware>   run on this bitstream instead of BIN / SYS_BIN of $RUN_ALL
  PROF_INPUT=<file>             input of every executable instead of the run line's image (e.g. an int8 <name>.i8)
  INPUT_UINT8=0                 the pre-made int8 input instead of the uint8 pixels (the default since 2026-12-17)
  INPUT_INT8=0                  float input (INPUT_UINT8=0 or INPUT_INT8=1: the main reads <name>.i8 of the image from \$INPUT_INT8_DIR, the image's
                                dir or <Dir>/i8 when there is one; make them with INPUT_INT8_SAVE=i8 in the Dir)
  EVTA_BIAS_RESET=0|1, EVTA_REQUANT=0|1 (override what the bitstream name turns on), EVTA_DUMP_CONV=<dir>,
  EVTA_RES_CHECK=1, EVTA_REPLAY=0, ... (docs/evta_user_manual.md); with sudo give them inside: sudo /bin/sh -c "X=1 $0 ..."
output: the start lists the bitstream, its features and the settings; <Dir>/<suffix>.log per executable;
  one line per executable in result/<suffix>_summary.txt (with the same header), printed at the end.
e.g.: sudo /bin/sh -c "hw_multievtax4/script/run_prof.sh -s _sysprof -n 25 -l -r MultiEVTAResnet18Test"
      sudo hw/script/run_prof.sh -s _systimed -r -t 4 Resnet18Test
EOU
}
for a in "$@"; do case $a in -h|--help) usage; exit 0;; esac; done
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
#### JO added (2026-10-26): one EVTA run at a time on the board (the same lock as run_all.sh): each run reloads the
#### PL, and two runs swap bitstreams under each other (SError, bus errors, mismatches)
exec 9>/tmp/evta_run.lock; flock -n 9 || { echo "another EVTA run is active (/tmp/evta_run.lock)"; exit 1; }
SUFFIX=_prof
#### JO changed (2026-10-29): -n <runs> (default 25) = inferences per executable, through BUNDLE_RUNS (timed_bundle.py
#### wrapper in the _prof and _timed builds) in hw/; in hw_<set>/ runs per EVTA copy (MULTI_RUNS, MultiEVTAResnet18Test)
# [ "${1:-}" = -s ] && { SUFFIX=$2; shift 2; }
RUNS=25
#### JO changed (2026-10-29): -l = MULTI_LOCKSTEP=1 (multi-EVTA _prof/_timed: the copies start every EVTA call together)
# while [ "${1:-}" = -s ] || [ "${1:-}" = -n ]; do
#   [ "$1" = -s ] && SUFFIX=$2 || RUNS=$2; shift 2
# done
#### JO changed (2026-10-29): -r = run the executable with SCHED_FIFO priority 10 (chrt -f 10): other processes do not take
#### a core from the EVTA polling threads (a late completion costs a 4 ms tick, CONFIG_HZ=250); the kernel still keeps
#### 5 % of the CPU for the others (sched_rt_runtime_us 950000)
RT=""
#### JO changed (2026-10-31): -t <threads> = OMP_NUM_THREADS of the executable, default 1 for every set (single EVTA too;
#### OMP_NUM_THREADS in the environment is the default instead): the multi-EVTA copies already fill the 4 cores, and the
#### single-EVTA numbers are then comparable with one copy of them; -t 4 for the CPU ops of a single EVTA on 4 cores
# while [ "${1:-}" = -s ] || [ "${1:-}" = -n ] || [ "${1:-}" = -l ] || [ "${1:-}" = -r ]; do
#   case $1 in -l) export MULTI_LOCKSTEP=1; shift;; -r) RT="chrt -f 10"; shift;; -s) SUFFIX=$2; shift 2;; *) RUNS=$2; shift 2;; esac
# done
OMP=${OMP_NUM_THREADS:-1}
# while [ "${1:-}" = -s ] || [ "${1:-}" = -n ] || [ "${1:-}" = -l ] || [ "${1:-}" = -r ] || [ "${1:-}" = -t ]; do
#   case $1 in -l) export MULTI_LOCKSTEP=1; shift;; -r) RT="chrt -f 10"; shift;; -s) SUFFIX=$2; shift 2;; -t) OMP=$2; shift 2;; *) RUNS=$2; shift 2;; esac
# done
#### JO added (2026-11-04): an unknown option is an error (it was taken as a Dir name)
# case "${1:-}" in -*) echo "unknown option $1"; usage; exit 1;; esac
#### JO changed (2026-11-10): options anywhere (also after the Dirs; "DeiTTest -s _timed" took -s as a Dir); a Dir that is not
#### in run_all.sh stops before any run and names the run lines that match it ignoring case (DeitTest -> DeiTTest)
DIRS=()
while [ $# -gt 0 ]; do
  case $1 in
    -l) export MULTI_LOCKSTEP=1; shift;; -r) RT="chrt -f 10"; shift;;
    -s|-n|-t) [ $# -ge 2 ] || { echo "$1 needs a value"; usage; exit 1; }
       case $1 in -s) SUFFIX=$2;; -t) OMP=$2;; *) RUNS=$2;; esac; shift 2;;
    -*) echo "unknown option $1"; usage; exit 1;;
    *) DIRS+=("$1"); shift;;
  esac
done
set -- "${DIRS[@]}"
ALLD=$(sed -n "s/^run \([^ ]*\) .*/\1/p" $RUN_ALL | uniq)
BAD=0
for D in "$@"; do
  case "$D" in all|hw_bundles) continue;; esac
  echo "$ALLD" | grep -qx -- "$D" && continue
  BAD=1; m=$(echo "$ALLD" | grep -ix -- "$D"); [ -n "$m" ] || m=$(echo "$ALLD" | grep -i -- "$D" | tr '\n' ' ')
  echo "$D: not a run line of $RUN_ALL${m:+ (did you mean: $m)}"
done
[ $BAD = 0 ] || exit 1
export OMP_NUM_THREADS=$OMP
#### JO changed (2026-10-29): hw_<set>/: MULTI_RUNS = runs per EVTA copy of the multi-EVTA mains (4 x for single_thread_main)
# [ "$HWD" = hw ] && export BUNDLE_RUNS=$RUNS || unset BUNDLE_RUNS
#if [ "$HWD" = hw ]; then export BUNDLE_RUNS=$RUNS; unset MULTI_RUNS; else export MULTI_RUNS=$RUNS; unset BUNDLE_RUNS; fi
#### JO changed (2026-11-26): BUNDLE_RUNS only for the builds with the timed_bundle.py wrapper (suffix with "timed" or "prof");
#### a hw/ executable of the generic main (MULTI_SINGLE: MobileNetV2, DeiT, since 11-26 Resnet18 / Resnet50 / VGG16 with the
#### systolic vtalib) called its bundle twice with BUNDLE_RUNS and no wrapper (_sys: one timed image); now MULTI_RUNS = runs as the
#### multi4 copy 0 (4 x runs inferences). The stock mains read neither.
case "$HWD:$SUFFIX" in
  hw:*timed*|hw:*prof*) export BUNDLE_RUNS=$RUNS; unset MULTI_RUNS;;
  *) export MULTI_RUNS=$RUNS; unset BUNDLE_RUNS;;
esac
#### JO added (2026-10-28): _sys* executables are built with vtalib-zcu102-systolic (weight-stationary uop order)
#### -> run them on the systolic bitstream SYS_BIN of run_all.sh; BIN=<file> in the environment still wins
#### JO changed (2026-11-21): also _pcsys* (systolic vtalib executables cross-built on the host PC, docs/evta_user_manual.md 4.2)
#V=BIN; case $SUFFIX in _sys*) V=SYS_BIN;; esac
V=BIN; case $SUFFIX in _sys*|_pcsys*) V=SYS_BIN;; esac
#### JO added (2026-11-04): where the bitstream came from (printed at the start)
[ -n "${BIN:-}" ] && BSRC="BIN= in the environment" || BSRC="$V of $RUN_ALL"
BIN=${BIN:-$(sed -n 's/^'$V'=\${'$V':-\(.*\)}$/\1/p; s/^'$V'=\([^$].*\)$/\1/p' $RUN_ALL)}
[ -n "$BIN" ] && [ -f /lib/firmware/$BIN ] || { echo "bitstream /lib/firmware/$BIN not found ($V in $RUN_ALL)"; exit 1; }
#### JO changed (2026-10-29): set per run line below
# LOG=${SUFFIX#_}.log
#### JO changed: no Dir / "all" / "hw_bundles" runs every bundle listed in run_all.sh
# [ $# -gt 0 ] || { echo "usage: sudo ./run_prof.sh [-s _timed] Dir [Dir ...]"; exit 1; }
if [ $# = 0 ] || [ "$1" = all ] || [ "$1" = hw_bundles ]; then
  set -- $(sed -n "s/^run \([^ ]*\) .*/\1/p" $RUN_ALL | uniq)
fi
#### JO changed (2026-10-27): summaries in result/
#SUM=${SUFFIX#_}_summary.txt; : > $SUM
#### JO changed (2026-10-27): + trace/ (sds_trace_data.dat of the Xlnk reset)
mkdir -p result trace; chown --reference=. result trace; SUM=result/${SUFFIX#_}_summary.txt; : > $SUM
#### JO added (2026-11-04): what this run is, at the start of the output and of the summary
. ../bininfo.sh
case $SUFFIX in
  _prof) SD="EVTA time per EVTA call (VTA_SYNC events), HLS vtalib";;  _timed) SD="wall time per bundle statement, HLS vtalib";;
  _sysprof) SD="EVTA time per EVTA call (VTA_SYNC events), systolic vtalib";;  _systimed) SD="wall time per bundle statement, systolic vtalib";;
  _sys) SD="no timing, systolic vtalib";;  _pcsys*) SD="systolic vtalib, cross-built on the host PC";;  *) SD="";; esac
#[ "$HWD" = hw ] && RD="$RUNS inferences per executable (BUNDLE_RUNS)" || RD="$RUNS runs per EVTA copy (MULTI_RUNS)"
[ -n "${BUNDLE_RUNS:-}" ] && RD="$RUNS inferences per executable (BUNDLE_RUNS)" || RD="$RUNS runs per EVTA copy (MULTI_RUNS; a generic main alone: 4 x $RUNS)"
{ echo "== run_prof.sh $HWD $(date '+%F %T')"
  echo "  bitstream from $BSRC"; bin_info $BIN
  #### JO changed (2026-11-24): _pcsys* executables are copied from the PC into <Dir>/, there is no build dir on the board
  #echo "  build     : -s $SUFFIX = ${BLD}$SUFFIX ($SD)"
  case $SUFFIX in _pcsys*) echo "  build     : -s $SUFFIX = <Dir>/*$SUFFIX copied from the PC (no build dir here; $SD)";;
    *) echo "  build     : -s $SUFFIX = ${BLD}$SUFFIX ($SD)";; esac
  echo "  runs      : $RD"
  echo "  lockstep  : $([ -n "${MULTI_LOCKSTEP:-}" ] && echo on '(-l)' || echo off)   real time: $([ -n "$RT" ] && echo "$RT (-r)" || echo off)   OMP_NUM_THREADS: $OMP"
  echo "  Dirs      : $*"
  echo "  logs      : <Dir>/${SUFFIX#_}.log (or ${SUFFIX#_}_<exe>.log), summary $SUM"
  # the systolic vtalib orders the uops for gemm_sa: an HLS bitstream with _sys* executables (or the reverse) gives wrong results
  case "$SUFFIX:$BIN" in _sys*:*_sa_*|_pcsys*:*_sa_*|_prof:*|_timed:*) ;; *) echo "  WARNING   : -s $SUFFIX executables on a bitstream without _sa_ (systolic vtalib on an HLS GEMM)";; esac
  case "$SUFFIX:$BIN" in _prof:*_sa_*|_timed:*_sa_*) echo "  WARNING   : -s $SUFFIX executables on a systolic (_sa_) bitstream (HLS vtalib on gemm_sa)";; esac
} | tee -a $SUM
echo

for D in "$@"; do
  #### JO changed: a Dir can have several run lines (multi-EVTA: threaded + single-thread executable)
  # line=$(grep -E "^run $D " run_all.sh) || { echo "$D: not in run_all.sh"; continue; }
  grep -qE "^run $D " $RUN_ALL || { echo "$D: not in $RUN_ALL"; continue; }
  while read -r line <&3; do
  eval "set -- $line"     # -> run dir exe input golden
  EXE=$3$SUFFIX; IN=$4; GOLD=$5
  #### JO added (2026-11-25): PROF_INPUT=<file> instead of the run line's image (an int8 input <name>.i8 made with INPUT_INT8_SAVE,
  #### docs/evta_dpu_compare.md 6.10); the golden output is not compared then
  [ -n "${PROF_INPUT:-}" ] && { IN=$PROF_INPUT; GOLD=""; }
  #### JO added (2026-11-24): PROF_EXE=<name> runs only that executable of a Dir with several run lines (sched_search.py on multi4)
  [ -n "${PROF_EXE:-}" ] && [ "$3" != "$PROF_EXE" ] && continue
  #### JO added (2026-10-29): a Dir with several run lines (multi-EVTA: threaded + single-thread executable) gets one log
  #### per executable, <suffix>_<exe>.log; with one shared <suffix>.log the second executable overwrote the first
  LOG=${SUFFIX#_}.log
  [ $(grep -cE "^run $D " $RUN_ALL) -gt 1 ] && LOG=${SUFFIX#_}_$3.log
  echo "================ $D ($EXE)"
  #### JO changed: also record it in the summary
  # [ -x $D/$EXE ] || { echo "$D/$EXE not built (cd ../build${SUFFIX} && make $3)"; continue; }
  #### JO changed (2026-11-24): the hint for _pcsys* (cross-built on the PC, docs/evta_user_manual.md 4.2)
  BH="cd ${BLD}${SUFFIX} && make $3"; case $SUFFIX in _pcsys*) BH="cross-build $3 on the PC with BUNDLE_EXE_SUFFIX=$SUFFIX, scp it to $D/";; esac
  [ -x $D/$EXE ] || { echo "$D/$EXE not built ($BH)"
                      printf "%-30s %-34s NOT BUILT\n" $D $EXE >> $SUM; continue; }
  #### JO added (2026-12-18, docs/evta_resource_shrink.md 6): a "_wc<N>" bitstream (half-depth weight buffer) needs a vtalib-systolic
  #### that reads the size from the name (its mark: the string EVTA_WGT_CUT_LOG); an older executable would use all 1024 entries
  #### of a half and return wrong results with rc 0, so it is not run. EVTA_NO_WC_CHECK=1 runs it anyway.
  case $BIN in *_wc[0-9]*)
    if [ -z "${EVTA_NO_WC_CHECK:-}" ] && ! grep -a -q EVTA_WGT_CUT_LOG $D/$EXE; then
      echo "$D/$EXE: built with a vtalib older than the _wc bitstreams (2026-12-18): rebuild it, or run it with BIN=<a bitstream without _wc>"
      printf "%-30s %-34s OLD VTALIB (rebuild for a _wc bitstream)\n" $D $EXE >> $SUM; continue
    fi;; esac
  #### JO added (2026-11-24): who built the executable and its bundle, from which commits (../bininfo.sh exe_info), also in the summary
  XI=$(exe_info $D/$EXE $BIN); echo "$XI"
  #### JO changed (2026-11-01): record the loaded bitstream in /tmp/evta_bitstream (vtalib's pynq_driver.cc checks the
  #### EVTA count of its name before mapping the registers: a missing EVTA is an SError, not a clean error)
  # echo 0 > /sys/class/fpga_manager/fpga0/flags; echo $BIN > /sys/class/fpga_manager/fpga0/firmware
  echo 0 > /sys/class/fpga_manager/fpga0/flags
  if for i in $(seq 24); do echo $BIN > /sys/class/fpga_manager/fpga0/firmware 2>/dev/null && break; [ $i = 1 ] && ( mkdir -p /tmp/xlnk_trace && cd /tmp/xlnk_trace && python3 -c "from pynq import Xlnk; Xlnk().xlnk_reset()" 2>/dev/null ); sleep 5; false; done; then echo $BIN > /tmp/evta_bitstream
  else echo "FAILED $BIN" > /tmp/evta_bitstream; echo "bitstream $BIN: load failed"; fi
  #### JO changed (2026-10-27): in trace/ (libcma.so writes sds_trace_data.dat to the working dir)
  #python3 -c "from pynq import Xlnk; Xlnk().xlnk_reset()" 2>/dev/null
  ( cd trace && python3 -c "from pynq import Xlnk; Xlnk().xlnk_reset()" 2>/dev/null )
  #### JO changed: keep exit code and golden result for the summary
  # ( cd $D && rm -f output.bin && timeout 300 ./$EXE $IN > $LOG 2>&1; echo "exit=$? (124 = timeout)" )
  # [ -n "$GOLD" ] && [ -f $D/output.bin ] && { cmp -s $D/output.bin $D/$GOLD && echo "RESULT: PASS" || echo "RESULT: MISMATCH"; }
  #### JO changed (2026-10-29): + $RT (-r)
  # ( cd $D && rm -f output.bin && timeout 300 ./$EXE $IN > $LOG 2>&1 ); rc=$?
  ( cd $D && rm -f output.bin && timeout -k 10 300 $RT ./$EXE $IN > $LOG 2>&1 ); rc=$?
  echo "exit=$rc (124 = timeout)"
  res="no golden"
  [ -n "$GOLD" ] && { [ -f $D/output.bin ] && cmp -s $D/output.bin $D/$GOLD && res=PASS || res=MISMATCH; }
  echo "RESULT: $res"
  chown -R --reference=. $D
  grep -E "event buffer full|total_time|^run [0-9]+ \(" $D/$LOG
  sed -n "/^==== timing/,\$p" $D/$LOG
  echo "  VTA events: $(grep -c '^VTA_SYNC' $D/$LOG)   full log: $D/$LOG"
  #### JO added (2026-10-29): _prof logs: runs, VTA time per run and GOPS (ops from the bundle .cpp; ../prof_summary.py)
  #### JO changed (2026-10-29): <log>.sum owned like the Dir (run_prof.sh runs as root), group/others read only
  # ps=""; grep -q '^VTA_SYNC' $D/$LOG && { python3 ../prof_summary.py $D $D/$LOG > $D/$LOG.sum 2>&1; cat $D/$LOG.sum; ps=$(tail -1 $D/$LOG.sum); }
  #### JO changed (2026-10-31): SUM: lines of prof_summary.py; one -> on the summary line, several (multi-EVTA) -> a line each below it
  # ps=""; grep -q 'VTA_SYNC' $D/$LOG && { python3 ../prof_summary.py $D $D/$LOG > $D/$LOG.sum 2>&1; chown --reference=$D $D/$LOG.sum
  #                                         chmod 644 $D/$LOG.sum; cat $D/$LOG.sum; ps=$(tail -1 $D/$LOG.sum); }
  ps=""; more=""
  if grep -q 'VTA_SYNC' $D/$LOG; then
    python3 ../prof_summary.py $D $D/$LOG > $D/$LOG.sum 2>&1; chown --reference=$D $D/$LOG.sum; chmod 644 $D/$LOG.sum
    grep -v '^SUM: ' $D/$LOG.sum
    if [ "$(grep -c '^SUM: ' $D/$LOG.sum)" = 1 ]; then ps=$(sed -n 's/^SUM: //p' $D/$LOG.sum)
    else more=$(sed -n 's/^SUM: /    /p' $D/$LOG.sum); fi
  fi
  # summary: total of the last run (_timed) or the VTA total_time line (_prof)
  #### JO changed: a partitioned bundle prints one timing table per VTA partition .cpp -> sum the last run of each
  # t=$(grep -E "^run #[0-9]+: total" $D/$LOG | tail -1 | sed "s/, statements.*//"); [ -n "$t" ] || t=$(grep -m1 total_time $D/$LOG)
  #### JO changed: several tables are also the per-EVTA copies of a multi-EVTA run (concurrent): list each
  # t=$(awk '/^==== timing/ {n++} /^run #[0-9]+: total/ {r[n]=$2; ms[n]=$4}
  #          END {if (n == 1) print "run " r[1] " total " ms[1] " ms";
  #               else if (n > 1) {for (i = 1; i <= n; i++) s += ms[i]; printf "%d timed partitions: sum %.3f ms (CPU .o partitions not timed)\n", n, s}}' $D/$LOG)
  t=$(awk '/^==== timing/ {n++} /^run #[0-9]+: total/ {r[n]=$2; ms[n]=$4}
           END {if (n == 1) print "run " r[1] " total " ms[1] " ms";
                else if (n > 1) {l = ""; for (i = 1; i <= n; i++) {s += ms[i]; l = l (i > 1 ? " / " : "") ms[i]}
                                 printf "%d timed .cpp, last run: %s ms (sum %.3f)\n", n, l, s}}' $D/$LOG)
  #### JO added: VTA partitions run one after another (sum = the run), multi-EVTA copies at once (max = the run)
  [ -n "$t" ] || t=$(grep -m1 total_time $D/$LOG)
  [ -n "$ps" ] && t="$t; $ps"
  #### JO added (2026-10-29): _timed with one table: EVTA calls / CPU conv/fc of the last run (timed_bundle.py summary)
  [ "$(grep -c '^==== timing' $D/$LOG)" = 1 ] && { e=$(grep '^run #[0-9]* ops:' $D/$LOG | tail -1 | sed 's/^run #[0-9]* ops: //; s/; whole run.*//')
                                                 [ -n "$e" ] && t="$t; $e"; }
  #### JO added (2026-10-31): _timed: whole-run ms of every run (timing csv), then the median of runs 2..n and its GOPS
  #### (../run_times.py); the per-run line goes to the output, the medians to the summary
  if grep -q 'per statement and run:' $D/$LOG; then
    python3 ../run_times.py $D $D/$LOG > $D/$LOG.runs 2>&1; chown --reference=$D $D/$LOG.runs; chmod 644 $D/$LOG.runs
    #### JO changed (2026-10-31): SUM: lines; one -> on the summary line, several (multi-EVTA copies) -> a line each below it
    # cat $D/$LOG.runs; a=$(tail -1 $D/$LOG.runs); [ -n "$a" ] && t="$t; $a"
    grep -v '^SUM: ' $D/$LOG.runs
    if [ "$(grep -c '^SUM: ' $D/$LOG.runs)" = 1 ]; then t="$t; $(sed -n 's/^SUM: //p' $D/$LOG.runs)"
    else more=$(sed -n 's/^SUM: /    /p' $D/$LOG.runs); fi
  fi
  #### JO added (2026-12-22): executables without timing code (_sys / _pcsys*): GOPS = the main's THROUGHPUT fps x the
  #### ops of one inference from the bundle .cpp (../fps_gops.py; nothing rebuilt, the .cpp beside the executable is read)
  if ! grep -q 'per statement and run:\|VTA_SYNC' $D/$LOG && grep -q '^THROUGHPUT ' $D/$LOG; then
    g=$(python3 ../fps_gops.py $D $D/$LOG 2>/dev/null | sed -n 's/^SUM: //p'); [ -n "$g" ] && { echo "  $g"; t="$t; $g"; }
  fi
  #### JO changed: executable column, end of the per-line loop
  # printf "%-30s exit=%-3s %-10s %s\n" $D $rc "$res" "$t" >> $SUM
  #### JO changed (2026-10-31): + omp=<OMP_NUM_THREADS>
  # printf "%-30s %-34s exit=%-3s %-10s %s\n" $D $EXE $rc "$res" "$t" >> $SUM
  #### JO added (2026-11-22): the class of this image (top-1 and its confidence, or logit for DeiT) and the dataset accuracy
  #### recorded for the Dir in script/accuracy.txt (run_prof.sh runs one image: a dataset accuracy is measured elsewhere,
  #### e.g. imagenet_eval/eval_board.sh)
  cls=$(awk '/^Result: [0-9]+$/ {c=$2} /^Confidence: / {p=$2} /Result: [0-9]+ Confidence: / {for (i = 1; i < NF; i++) {if ($i == "Result:") c=$(i+1); if ($i == "Confidence:") p=$(i+1)}; sub(",", "", p)}
             /^ *top1: / {c=$2; p="logit " $3} END {if (c != "") printf "top-1 %s (%s)", c, p}' $D/$LOG)
  acc=$(awk -v d=$D '$1 == d {$1 = ""; sub(/^ /, ""); print; exit}' script/accuracy.txt 2>/dev/null)
  [ -n "$cls" ] && t="$t; $cls"
  [ -n "$acc" ] && t="$t; accuracy: $acc"
  #### JO added (2026-11-25): the input the main used (int8 <name>.i8 or float, the main's "Input:" line; docs/evta_dpu_compare.md 6.10)
  inp=$(sed -n 's/^Input: \(uint8\|int8\|float\) \([^ ]*\).*/\1 \2/p' $D/$LOG | head -1)
  [ -n "$inp" ] && t="$t; input $inp"
  printf "%-30s %-34s exit=%-3s omp=%-2s %-10s %s\n" $D $EXE $rc $OMP "$res" "$t" >> $SUM
  [ -n "$more" ] && echo "$more" >> $SUM
  echo "$XI" | sed 's/^  /    /' >> $SUM
  done 3< <(grep -E "^run $D " $RUN_ALL)
done
echo; echo "== summary ($SUM)"; cat $SUM
chown --reference=. $SUM
