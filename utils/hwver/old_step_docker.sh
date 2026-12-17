#!/bin/bash
#### JO added (2026-12-17): called by old_step.sh inside nestc-build: build the compiler of the checked-out commit, generate Caffe2 (c) and torchvision (t) Resnet50 bundles
# with the Resnet50Test CMake command of that time (1-image profile), cross build the timed executables. usage: old_step_docker.sh <tag>
TAG=$1
: "${T:?} ${N:?}"   # main tree, steps worktree (set by old_step.sh)
B=$N/Debug2_remote
export TVM_HOME=$N/tvm PYTHONPATH=$N/tvm/python TVM_LIBRARY_PATH=$B/tvm
mkdir -p $B && cd $B
if [ ! -f CMakeCache.txt ]; then
  cmake -G "Unix Makefiles" $N -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-8 -DCMAKE_CXX_COMPILER=clang++-8 -DLLVM_DIR=/usr/lib/llvm-8/lib/cmake/llvm \
    -DNESTC_WITH_EVTA=ON -DNESTC_EVTA_BUNDLE_TEST=ON -DGLOW_WITH_BUNDLES=ON -DNESTC_USE_VTASIM=ON -DNESTC_EVTA_RUN_ON_ZCU102=OFF -DNESTC_EVTA_RUN_WITH_GENERIC_BUNDLE=ON \
    -DNESTC_USE_PRECOMPILED_EVTA_LIBRARY=OFF -DNESTC_USE_PRECOMPILED_BUNDLE=OFF -DNESTC_USE_PRECOMPILED_BUNDLE_FROM_AWS=OFF -DVTA_RESNET18_WITH_SKIPQUANT0=OFF > cmake.log 2>&1 || { tail -20 cmake.log; exit 1; }
fi
make -j20 model-compiler image-classifier > make_$TAG.log 2>&1 || { grep -n "error" -A3 make_$TAG.log | head -30; echo "MAKE FAILED"; exit 1; }
for m in ${MODELS:-c t}; do
  O=$B/gen_${TAG}_$m; mkdir -p $O; cd $O
  if [ $m = c ]; then M=$T/Debug2_remote/vta/bundles/Resnet50Test/resnet50.onnx; else M=$T/Debug2_remote/vta/bundles/Resnet50TvTest/resnet50.onnx; fi
  if [ -n "${PROF:-}" ]; then zcat -f $PROF > $O/resnet50_calib_2.yaml; else
  $B/glow/bin/image-classifier $N/glow/tests/images/imagenet/cat_285.png -m=$M -model-input-name=gpu_0/data_0 -backend=VTAInterpreter \
    -image-layout=NCHW -compute-softmax -topk=5 -image-mode=0to1 -dump-profile=$O/resnet50_calib_2.yaml \
    -quantization-schema="symmetric_with_power2_scale" > prof.log 2>&1 || { echo "PROFILE FAILED $m"; tail -5 prof.log; exit 1; }
  fi
  $B/glow/bin/model-compiler -g -model=$M -keep-original-precision-for-nodes=SoftMax -backend=VTA -emit-bundle=$O -bundle-api=dynamic \
    -model-input=gpu_0/data_0,float,[1,3,224,224] -load-profile=$O/resnet50_calib_2.yaml -quantization-schema=symmetric_with_power2_scale ${EXTRA:-} \
    > gen.log 2>&1 || { echo "GEN FAILED $m"; tail -5 gen.log; exit 1; }
  echo "gen $TAG $m: $(grep -o '^  [a-zA-Z_0-9:]*(' resnet50.cpp | sort | uniq -c | sort -rn | grep -v 'VTABuffer\|free(\|malloc' | awk '{printf "%s%s ", $2, $1}')"
  X=$N/vtabundles_xcmpl; H=$X/hw/Resnet50Test; mkdir -p $H
  cp $O/resnet50.cpp $O/resnet50.h $O/resnet50.weights.bin $O/VTARuntime.h $N/vta/bundles/Resnet50Test/caffe2_resnet50Main.cpp $H/
  sed -i 's#include_directories(SYSTEM /usr/lib/llvm-8/include)#include_directories(SYSTEM ${CMAKE_SYSROOT}/usr/lib/llvm-8/include)#' $X/CMakeLists.txt
  D=$X/build_s_${TAG}_$m; rm -rf $D; mkdir -p $D; cd $D
  cmake -DCMAKE_TOOLCHAIN_FILE=$T/utils/docker_nestc/zcu102_toolchain.cmake -DBUNDLE_TIMED=ON -DBUNDLE_EXE_SUFFIX=_s_${TAG}_$m -DVTALIB=$N/vtalib-zcu102-systolic .. > cmake.log 2>&1 || { echo "XCMAKE FAILED"; tail -20 cmake.log; exit 1; }
  make -j16 vtaCaffe2Resnet50Bundle > make.log 2>&1 || { echo "XMAKE FAILED $m"; grep -n "error" -A3 make.log | head -30; exit 1; }
  mkdir -p $N/../steps_out/${TAG}_$m && cp $H/vtaCaffe2Resnet50Bundle_s_${TAG}_$m $H/resnet50.weights.bin $N/../steps_out/${TAG}_$m/ && echo "built ${TAG}_$m"
done
