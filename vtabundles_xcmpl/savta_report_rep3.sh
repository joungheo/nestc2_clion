#!/bin/sh
#### JO added (2026-12-26, docs/vertune_m1_test_report.md): the three ResNet models of the test report on the board,
#### the tested executables (S0: the conv schedules before the 2026-12-26 search), 30 images per run, <rounds> rounds
#### with the models alternating. One line per run: time, round, Dir, suffix, exit code, ms per image, fps, GOPS, top-1.
#### usage (board, any directory):  ./savta_report_rep3.sh [rounds=10] > rep3_<name>.log
####   IMGS=<n>  images per run (default 30; the first one of a run is not timed, so IMGS=1 times one image)
####   RENV="<VAR=value ...>"  environment of the runs. Latency of one image: RENV="EVTA_INPUT_PRE=0" (the next image's
####   input is not prepared during the current image, so every image is processed on its own from input to result)
cd "$(dirname "$0")" || exit 1
N=${1:-10}
IMGS=${IMGS:-30}
echo "# $(date '+%Y-%m-%d %H:%M:%S') bit $(cat /tmp/evta_bitstream 2>/dev/null) imgs $IMGS env [$RENV]"
r=1
while [ $r -le $N ]; do
  for m in "Resnet50TvTest _pcsysS0" "TfResnet101Test _pcsysQ8S0" "TfResnet152Test _pcsysQ8S0"; do
    set -- $m
    o=$(sudo /bin/sh -c "env $RENV hw/script/run_prof.sh -s $2 -n $((IMGS + 1)) $1" 2>&1)
    echo "$(date +%H:%M:%S) r$r $1 $2 $(echo "$o" | grep -a -o 'exit=[0-9]*' | head -1) $(echo "$o" | grep -a -o '[0-9.]* ms per image, [0-9.]* fps, [0-9.]* GOPS ([0-9.]* GOP)' | head -1) $(echo "$o" | grep -a -o 'top-1 [0-9]* ([0-9.]*)' | head -1)"
  done
  r=$((r + 1))
done
echo "# end $(date '+%H:%M:%S')"
