#### JO added (2026-12-17, docs/evta_hw_versions.md §4.4): board side of old_step.sh. usage: sudo sh old_step_run.sh <cfg file>
#### executables in /home/xilinx/JO/steps/<tag>_<c|t>/; the default single bitstream is loaded again at the end.
#### <cfg file>: lines "tag bitstream-tail [VAR=x ...]"; both models (if built), the whole list twice
J=/home/xilinx/JO; X=$(cd "$(dirname "$0")/../../vtabundles_xcmpl" && pwd)
IMG=$X/../glow/tests/images/imagenet/cat_285.png
P=vtahw_zcu102_1x16_i8w8a32_16_16_19_18_
for r in 1 2; do while read TAG b E; do [ -z "$TAG" ] && continue; for m in c t; do
  [ -d $J/steps/${TAG}_$m ] || continue
  cd $J/steps/${TAG}_$m
  $X/hw/script/load_bit.sh $P$b.bin > load.log 2>&1
  env OMP_NUM_THREADS=1 BUNDLE_RUNS=8 $E timeout 300 ./vtaCaffe2Resnet50Bundle_s_${TAG}_$m $IMG > run.log 2>&1; rc=$?
  echo "$TAG $m $b [$E] rc=$rc $(grep -a "^run #[0-9]*: total" run.log | sed 's/run #\([0-9]*\): total \([0-9.]*\) ms.*/\2/' | tail -3 | tr '\n' ' ')| $(grep -a -i "result\|confidence" run.log | head -2 | tr '\n' ' ' | cut -c1-70)"
done; done < $1; done
$X/hw/script/load_bit.sh $(sed -n 's/^SYS_BIN=\${SYS_BIN:-\(.*\)}.*/\1/p' $X/hw/script/run_all.sh | head -1) > /dev/null 2>&1; cat /tmp/evta_bitstream | cut -c40-
