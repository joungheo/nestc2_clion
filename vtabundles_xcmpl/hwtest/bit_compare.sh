#!/bin/sh
#### JO added (2026-12-19, docs/evta_resource_shrink.md 11): a new single-EVTA bitstream against a reference one, on the board:
#### every single-EVTA model with the same executable on both, alternating: time of N runs (run_prof.sh THROUGHPUT), exit code,
#### top-1, and the md5 of all EVTA conv output dumps (EVTA_DUMP_CONV) of one run. The reference bitstream is loaded again at the end.
#### usage (board, in vtabundles_xcmpl):  sudo hwtest/bit_compare.sh <new.bin> <reference.bin> [runs (30)] [dump dir (/home/xilinx/JO/dc)]
####   MODELS="_pcsys Resnet50TvTest;_pcsysQ8 TvVgg16Test" for other models ("<build suffix> <Dir>" separated by ;)
#### output: one line per model: "<Dir> | new exit=.. <ms> top-1 .. | ref exit=.. <ms> top-1 .. | dump new <md5> n=<files> ref <md5> n=<files>"
#### The dump dir is emptied before each run and removed at the end (the dumps are 100s of MB; the root disk is small).
cd "$(dirname "$0")/.." || exit 1
NEW=$1; REF=$2; N=${3:-30}; DC=${4:-/home/xilinx/JO/dc}
[ -n "$NEW" ] && [ -n "$REF" ] || { sed -n '2,8p' "$0"; exit 1; }
for b in "$NEW" "$REF"; do [ -f /lib/firmware/$b ] || { echo "no /lib/firmware/$b"; exit 1; }; done
case "$DC" in /home/xilinx/JO/*|/tmp/*) ;; *) echo "dump dir must be under /home/xilinx/JO or /tmp"; exit 1;; esac
M=${MODELS:-_pcsys Resnet50TvTest;_pcsys Resnet18Test;_pcsys MobileNetV2TfTest;_pcsys Resnet50Test;_pcsys MobileNetV2Test;_pcsys Vgg16Cifar10Test;_pcsys DeiTTest;_pcsysQ8 TfResnet101Test;_pcsysQ8 TfResnet152Test;_pcsysQ8 TfInceptionV1Test;_pcsysQ8 TvGooglenetTest;_pcsysQ8 TvResnet101Test;_pcsysQ8 TvResnet152Test;_pcsysQ8 TvSqueezenet11Test;_pcsysQ8 TvVgg16Test}
echo "new $NEW"; echo "ref $REF"
OIFS=$IFS; IFS=';'
for x in $M; do
  IFS=$OIFS
  s=${x% *}; m=${x#* }
  for b in new ref; do
    [ $b = new ] && B=$NEW || B=$REF
    rm -rf "$DC"; mkdir -p "$DC"
    env BIN=$B EVTA_DUMP_CONV=$DC hw/script/run_prof.sh -s $s -n 1 $m > /tmp/bc_d.txt 2>&1
    eval "md_$b=\"$(cd "$DC" && cat $(ls | sort) 2>/dev/null | md5sum | cut -c1-12) n=$(ls "$DC" | wc -l)\""
    rm -f hw/$m/${s#_}.log
    env BIN=$B hw/script/run_prof.sh -s $s -n $N $m > /tmp/bc_t.txt 2>&1
    eval "t_$b=\"$(grep -o "exit=[0-9]*" /tmp/bc_t.txt | tail -1) $(grep -h THROUGHPUT hw/$m/${s#_}.log 2>/dev/null | tail -1 | grep -o "[0-9.]* ms per image") $(grep -o "top-1 [0-9]* ([0-9.]*)" /tmp/bc_t.txt | tail -1)\""
  done
  echo "$m | new $t_new | ref $t_ref | dump new $md_new ref $md_ref"
  IFS=';'
done
IFS=$OIFS
rm -rf "$DC"
hw/script/load_bit.sh $REF > /dev/null 2>&1; echo "loaded: $(cat /tmp/evta_bitstream)"; echo END
