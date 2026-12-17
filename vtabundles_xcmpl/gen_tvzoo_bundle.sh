#!/bin/bash
#### JO added (2026-12-17, docs/evta_model_zoo.md): a torchvision classification model as an EVTA bundle in its own dir
#### (vta/bundles/Tv<Name>Test: CMakeLists.txt + links to Resnet50TvTest's mains), made like Resnet50TvTest:
####   1) export (PC, outside the container; needs ~/.venvs/onnxeval with torch / torchvision / onnx):
####        gen_tvzoo_bundle.sh export <torchvision name> <Dir> [input size, default 224]
####        -> Debug2_remote/vta/bundles/<Dir>/resnet50.onnx (export_tv_model.py; same input / output names as Resnet50TvTest)
####   2) profile + bundle (inside nestc-build, where Debug2_remote's tools run):
####        IMGDIR=<ImageNetV2 png dir> gen_tvzoo_bundle.sh gen <Dir> [image list | profile.yaml[.gz]] [model-compiler options]
####        default list imagenet_eval/calib_imagenetv2_200.txt, 2048 bins, KL + pow2 MSE 2 (gen_calib_bundle.sh Resnet50TvTest, OUT=<Dir>)
####   3) collect_hw_bundles.py <Dir>, cross build (vtabundles_xcmpl/CMakeLists.txt TVZOO list), run_prof.sh as any Dir
set -u
H=$(cd "$(dirname "$0")" && pwd); B=$(cd "$H/../Debug2_remote" && pwd)
case ${1:-} in
  export)
    O=$B/vta/bundles/$3; mkdir -p $O
    ${PY:-$HOME/.venvs/onnxeval/bin/python} $H/export_tv_model.py $2 $O/resnet50.onnx ${4:-224} ;;
  gen)
    D=$2; L=${3:-$H/imagenet_eval/calib_imagenetv2_200.txt}; shift; shift; [ $# -gt 0 ] && shift
    cd $H && OUT=$B/vta/bundles/$D BINS=${BINS:-2048} ./gen_calib_bundle.sh Resnet50TvTest $L "$@" 2>&1 | sed "s/^Resnet50TvTest/$D/" ;;
  *) sed -n 2,11p "$0"; exit 2 ;;
esac
