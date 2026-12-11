#!/bin/sh
#### JO added (2026-12-07, 32 x 32 GEMM, docs/evta_gemm_2clk.md §10.9): builds this vtalib for the simulator (as run_k2_test.sh)
#### and runs tests/k2_conv_test.cc with EVTA_O2=0 / 1 (output-pair steps, kernels in the two acc / wgt halves) and EVTA_K2=0 / 1:
#### every case's output hash must be the same in all four. usage: vtalib-zcu102-systolic/tests/run_o2_test.sh
#### (O2_TEST_BUILD=<dir> keeps the build; run where llvm-8 headers are, e.g. the nestc-build container)
set -eu
H=$(cd "$(dirname "$0")" && pwd)
V=$(cd "$H/.." && pwd)
R=$(cd "$V/.." && pwd)
O=${O2_TEST_BUILD:-$(mktemp -d)}
L=${LLVM_INC:-/usr/lib/llvm-8/include}
cd "$O"
cmake "$V" -DNESTC_EVTA_RUN_ON_ZCU102=OFF -DVTALIB_WITHOUT_NESTC=ON -DCMAKE_CXX_FLAGS="-I$L -I$R -w -DLLVM_DISABLE_ABI_BREAKING_CHECKS_ENFORCING=1" > cmake.log
nice make -j${JOBS:-2} VTABundle vta_runtime > make.log
${CXX:-c++} -std=c++14 -O1 -w -DLLVM_DISABLE_ABI_BREAKING_CHECKS_ENFORCING=1 -DNESTC_USE_VTASIM=1 -DPROFILE_ENABLE=0 -DVTALIB_ONLY=1 -I"$V/include" -I"$V/include/simulator" \
  -I"$V/include/simulator/vta" -I"$V/3rdparty/dlpack/include" -I"$V/3rdparty/dmlc-core/include" -I"$L" -I"$R" \
  "$H/k2_conv_test.cc" -o k2_conv_test libVTABundle.a libvta_runtime.a -lpthread
st=0
for k in 0 1; do
  EVTA_K2=$k EVTA_O2=0 ./k2_conv_test > k${k}o0.txt 2> k${k}o0.err
  EVTA_K2=$k EVTA_O2=1 ./k2_conv_test > k${k}o1.txt 2> k${k}o1.err
done
cat k1o1.txt k1o1.err
#### JO changed (2026-12-11): without the simulator's "uop buffer overflowed" warnings (they land between the lines of stdout)
for f in k0o0 k0o1 k1o0 k1o1; do grep -v "^warning:" $f.txt > $f.cmp; done
for f in k0o1 k1o0 k1o1; do
  if ! cmp -s k0o0.cmp $f.cmp; then echo "differ: k0o0 vs $f"; diff k0o0.cmp $f.cmp | head; st=1; fi
done
if [ $st = 0 ]; then echo "RESULT: PASS (all hashes the same)"; else echo "RESULT: FAIL"; exit 1; fi
