#!/bin/sh
#### JO added (2026-12-13, docs/resnet50_optimization.md §5.22, "_sp"): builds this vtalib for the simulator (as run_k2_test.sh) and
#### runs tests/k2_conv_test.cc's conv + pool cases with the pool by the ALU passes (EVTA_STORE_POOL=0) and in the STORE
#### (EVTA_STORE_POOL=1, sim_driver.cc RunStore spool) on the requantize / bias reset paths of the bitstreams (EVTA_REQUANT=1
#### EVTA_BIAS_RESET=1, K2 / O2): every hash must be the same, and EVTA_RES_CHECK=1 compares each with the CPU maxpool.
#### usage: vtalib-zcu102-systolic/tests/run_spool_test.sh   (SPOOL_TEST_BUILD=<dir> keeps the build; in the nestc-build container)
set -eu
H=$(cd "$(dirname "$0")" && pwd)
V=$(cd "$H/.." && pwd)
R=$(cd "$V/.." && pwd)
O=${SPOOL_TEST_BUILD:-$(mktemp -d)}
L=${LLVM_INC:-/usr/lib/llvm-8/include}
cd "$O"
cmake "$V" -DNESTC_EVTA_RUN_ON_ZCU102=OFF -DVTALIB_WITHOUT_NESTC=ON -DCMAKE_CXX_FLAGS="-I$L -I$R -w -DLLVM_DISABLE_ABI_BREAKING_CHECKS_ENFORCING=1" > cmake.log
nice make -j${JOBS:-2} VTABundle vta_runtime > make.log
${CXX:-c++} -std=c++14 -O1 -w -DLLVM_DISABLE_ABI_BREAKING_CHECKS_ENFORCING=1 -DNESTC_USE_VTASIM=1 -DPROFILE_ENABLE=0 -DVTALIB_ONLY=1 -I"$V/include" -I"$V/include/simulator" \
  -I"$V/include/simulator/vta" -I"$V/3rdparty/dlpack/include" -I"$V/3rdparty/dmlc-core/include" -I"$L" -I"$R" \
  "$H/k2_conv_test.cc" -o k2_conv_test libVTABundle.a libvta_runtime.a -lpthread
fail=0
for k2 in 0 1; do
  for o2 in 0 1; do
    for i in 100 101 102 103 104 105; do
      E="EVTA_REQUANT=1 EVTA_BIAS_RESET=1 EVTA_K2=$k2 EVTA_O2=$o2"
      env $E EVTA_STORE_POOL=0 ./k2_conv_test $i > a.txt 2> a.err
      env $E EVTA_STORE_POOL=1 ./k2_conv_test $i > b.txt 2> b.err
      env $E EVTA_STORE_POOL=1 EVTA_RES_CHECK=1 ./k2_conv_test $i > c.txt 2> c.err
      if cmp -s a.txt b.txt && grep -q " 0 of " c.txt; then r=same; else r=DIFF; fail=1; fi
      printf "K2 %s O2 %s %s %s | %s | %s\n" $k2 $o2 "$(cat b.txt)" $r "$(grep -o '[0-9]* of [0-9]* differ' c.txt | head -1)" \
        "$(grep -E 'store pooled' b.err | tr '\n' ' ')"
    done
  done
done
[ $fail = 0 ] && echo "RESULT: PASS" || { echo "RESULT: FAIL"; exit 1; }
