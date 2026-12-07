#!/bin/sh
#### JO added (2026-12-07, 32 x 16 GEMM, docs/evta_gemm_2clk.md §10.8): builds this vtalib for the simulator (as run_epi_test.sh)
#### and runs tests/k2_conv_test.cc with EVTA_K2=0 and EVTA_K2=1 (input blocks in pairs): every case's output hash must be the
#### same. usage: vtalib-zcu102-systolic/tests/run_k2_test.sh   (K2_TEST_BUILD=<dir> keeps the build; run where llvm-8 headers
#### are, e.g. the nestc-build container)
set -eu
H=$(cd "$(dirname "$0")" && pwd)
V=$(cd "$H/.." && pwd)
R=$(cd "$V/.." && pwd)
O=${K2_TEST_BUILD:-$(mktemp -d)}
L=${LLVM_INC:-/usr/lib/llvm-8/include}
cd "$O"
cmake "$V" -DNESTC_EVTA_RUN_ON_ZCU102=OFF -DVTALIB_WITHOUT_NESTC=ON -DCMAKE_CXX_FLAGS="-I$L -I$R -w -DLLVM_DISABLE_ABI_BREAKING_CHECKS_ENFORCING=1" > cmake.log
nice make -j${JOBS:-2} VTABundle vta_runtime > make.log
${CXX:-c++} -std=c++14 -O1 -w -DLLVM_DISABLE_ABI_BREAKING_CHECKS_ENFORCING=1 -DNESTC_USE_VTASIM=1 -DPROFILE_ENABLE=0 -DVTALIB_ONLY=1 -I"$V/include" -I"$V/include/simulator" \
  -I"$V/include/simulator/vta" -I"$V/3rdparty/dlpack/include" -I"$V/3rdparty/dmlc-core/include" -I"$L" -I"$R" \
  "$H/k2_conv_test.cc" -o k2_conv_test libVTABundle.a libvta_runtime.a -lpthread
EVTA_K2=0 ./k2_conv_test > k0.txt 2> k0.err
EVTA_K2=1 ./k2_conv_test > k1.txt 2> k1.err
cat k1.txt k1.err
if cmp -s k0.txt k1.txt; then echo "RESULT: PASS (all hashes the same)"; else echo "RESULT: FAIL"; diff k0.txt k1.txt; exit 1; fi
