#!/bin/sh
#### JO added (2026-12-18, docs/evta_resource_shrink.md §6): whole bundles on the PC simulator with the weight buffer of a `_wc512`
#### bitstream (BRAM depth halved: entry e of a half lies in word e % 512). Builds this vtalib for the simulator, links the bundles
#### of vtabundles_xcmpl/hw/<Dir> against it and runs one image twice: full weight memory with a full-size bitstream name, and
#### EVTA_SIM_WGT_CUT=1 with a `_wc512` name (vtalib then uses 512 entries per half). Every EVTA conv dump must be the same and
#### the cut run must print no "EVTA_SIM_WGT_CUT conflict" (a read of an entry whose word another entry overwrote).
#### usage (in the nestc-build container): vtalib-zcu102-systolic/tests/run_wcut_sim.sh [<Dir> <main.cpp> <bundle.cpp>]...
####   no arguments = the ten models below. WCUT_SIM_BUILD=<dir> keeps the build (default vtabundles_xcmpl/build_wcsim).
#### It writes /tmp/evta_bitstream (the simulator vtalib reads the name like the board's).
set -u
H=$(cd "$(dirname "$0")" && pwd); V=$(cd "$H/.." && pwd); R=$(cd "$V/.." && pwd)
O=${WCUT_SIM_BUILD:-$R/vtabundles_xcmpl/build_wcsim}; L=${LLVM_INC:-/usr/lib/llvm-8/include}
N=vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp
S=403mhz_g580_bn_k2_o2pkh_grqa_rq.bin
CAT=$R/glow/tests/images/imagenet/cat_285.png
mkdir -p "$O" && cd "$O" || exit 1
cmake "$V" -DNESTC_EVTA_RUN_ON_ZCU102=OFF -DVTALIB_WITHOUT_NESTC=ON \
  -DCMAKE_CXX_FLAGS="-I$L -I$R -w -DLLVM_DISABLE_ABI_BREAKING_CHECKS_ENFORCING=1" > cmake.log 2>&1 || { echo "cmake failed: $O/cmake.log"; exit 1; }
nice make -j${JOBS:-8} VTABundle vta_runtime > make.log 2>&1 || { echo "make failed: $O/make.log"; exit 1; }
run() { # <Dir> <exe> full|cut <image>
  if [ $3 = cut ]; then echo ${N}_wc512_$S > /tmp/evta_bitstream; c=1; else echo ${N}_$S > /tmp/evta_bitstream; c=0; fi
  rm -rf "$O/dump_$2_$3"; mkdir -p "$O/dump_$2_$3"
  (cd "$R/vtabundles_xcmpl/hw/$1" && env OMP_NUM_THREADS=1 MULTI_RUNS=1 BUNDLE_RUNS=1 EVTA_SIM_WGT_CUT=$c EVTA_DUMP_CONV="$O/dump_$2_$3" \
     "$O/$2" "$4" > "$O/$2_$3.out" 2> "$O/$2_$3.err"; echo $? > "$O/$2_$3.rc")
  (cd "$O/dump_$2_$3" && md5sum * 2>/dev/null) > "$O/$2_$3.md5"; rm -rf "$O/dump_$2_$3"
}
fail=0
one() { # <Dir> <main.cpp> <bundle.cpp> [image]
  x=$(echo $1 | sed 's/Test$//'); img=${4:-$CAT}
  case $1 in Vgg16Cifar10*) img=${4:-$R/examples/bundles/vgg16_cifar10/cifar10/test/airplane/0001.png};; esac
  (cd "$R/vtabundles_xcmpl/hw/$1" && ${CXX:-clang++-8} -std=c++14 -O2 -w -fopenmp=libgomp -DLLVM_DISABLE_ABI_BREAKING_CHECKS_ENFORCING=1 \
     -DNESTC_USE_VTASIM=1 -DPROFILE_ENABLE=0 -DVTAMAIN -I. -I"$V/include" -I"$V/include/Bundle" -I"$V/include/simulator" \
     -I"$V/include/simulator/vta" -I"$V/3rdparty/dlpack/include" -I"$V/3rdparty/dmlc-core/include" -I"$L" -I"$R" \
     $2 $3 -o "$O/$x" "$O/libVTABundle.a" "$O/libvta_runtime.a" -lpng -lpthread -lz -ldl) > "$O/$x.mk.log" 2>&1 \
    || { echo "$1: build failed ($O/$x.mk.log)"; fail=1; return; }
  run $1 $x full "$img"; run $1 $x cut "$img"
  n=$(wc -l < "$O/${x}_full.md5"); k=$(grep -c "EVTA_SIM_WGT_CUT conflict" "$O/${x}_cut.err")
  if [ "$n" -gt 0 ] && cmp -s "$O/${x}_full.md5" "$O/${x}_cut.md5" && [ "$k" = 0 ] && [ "$(cat $O/${x}_cut.rc)" = 0 ]; then r=PASS; else r=FAIL; fail=1; fi
  echo "$1: $r, $n dump files, conflicts $k, $(grep -o 'Result: [0-9]* Confidence: [0-9.]*' "$O/${x}_cut.out" | head -1)"
}
if [ $# -ge 3 ]; then
  while [ $# -ge 3 ]; do one $1 $2 $3; shift 3; done
else
  one Resnet18Test resnet18EvalMain.cpp mxnet_exported_resnet18.cpp
  one Resnet50TvTest resnet50EvalMain.cpp resnet50.cpp
  one Resnet50Test resnet50EvalMain.cpp resnet50.cpp
  one TfResnet101Test resnet50EvalMain.cpp resnet50.cpp
  one MobileNetV2TfTest mobilenetv2Main.cpp mobilenetv2.cpp
  one MobileNetV2Test mobilenetv2Main.cpp mobilenetv2.cpp
  one TvGooglenetTest resnet50EvalMain.cpp resnet50.cpp
  one TvSqueezenet11Test resnet50EvalMain.cpp resnet50.cpp
  one Vgg16Cifar10Test vgg16EvalMain.cpp vgg16_cifar10.cpp
  one DeiTTest deitMain.cpp deit.cpp
fi
[ $fail = 0 ] && echo "RESULT: PASS" || { echo "RESULT: FAIL"; exit 1; }
