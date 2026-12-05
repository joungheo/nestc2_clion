#!/bin/sh
# Board: the inputs of runsim.py (docs/evta_runsim.md) for the models of single EVTA: every recorded run's instructions
# (EVTA_REPLAY_DUMP) and the measured time of every run (EVTA_REPLAY_LOG=2, EVTA_RUN lines), one inference set of
# hw/script/run_prof.sh -s _sys (4 inferences; the bitstream is SYS_BIN of run_all.sh unless BIN= is given).
#
#   cd vtabundles_xcmpl && sudo ../vtalib-zcu102-systolic/tests/runsim_capture.sh <out dir> [Dir ...]
#   -> <out dir>/<Dir>/rec_<r>_<s>.txt, <out dir>/<Dir>.runs     (about 20 MB for the seven models; delete after use)
#   then on the PC: python3 vtalib-zcu102-systolic/tests/runsim.py report <out dir>/<Dir> ...
#   CAP_SUFFIX=<suffix> (2026-12-04): run those executables instead of _sys (e.g. _pcsysuop, PC cross builds); the log is
#   hw/<Dir>/<suffix without _>.log
set -e
[ $# -ge 1 ] || { sed -n '2,9p' "$0"; exit 1; }
OUT=$(realpath -m "$1"); shift
[ $# -ge 1 ] || set -- Resnet18Test Resnet50Test Resnet50TvTest Vgg16Cifar10Test MobileNetV2Test MobileNetV2TfTest DeiTTest
mkdir -p "$OUT"
for D in "$@"; do
  rm -rf "${OUT:?}/$D"; mkdir -p "$OUT/$D"
  S=${CAP_SUFFIX:-_sys}
  EVTA_REPLAY_DUMP="$OUT/$D" EVTA_REPLAY_LOG=2 hw/script/run_prof.sh -s $S -n 1 "$D" > "$OUT/$D.prof" 2>&1 || true
  grep '^EVTA_RUN ' "hw/$D/${S#_}.log" > "$OUT/$D.runs" || true
  echo "$D: $(ls "$OUT/$D" | wc -l) recorded runs, $(wc -l < "$OUT/$D.runs") run times, $(grep -m1 RESULT "$OUT/$D.prof")"
done
chown -R --reference=. "$OUT"
