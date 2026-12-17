#!/bin/bash
#### JO added (2026-12-17, docs/evta_hw_versions.md §4.4): Resnet50 as an OLD commit made it: that commit's compiler, vtalib-systolic
#### and main, for measuring an old optimization step again (e.g. with a model that was not there then). The main tree stays as it
#### is: the commit is checked out in the worktree <tree>/../nestc_hwver/r50tv_steps (made on the first call, with the glow and
#### vta/vtalib submodules as worktrees of their repos and the untracked third-party dirs copied from the main tree); the compiler is
#### built in its Debug2_remote inside the nestc-build container (old_step_docker.sh; about 10 min per commit), the bundles of the
#### Caffe2 (c) and torchvision (t) Resnet50 are generated with the Resnet50Test command of that time (1-image profile), the
#### timed executables are cross-built into <tree>/../nestc_hwver/steps_out/<tag>_<c|t>/.
#### usage (PC):  old_step.sh <commit> <tag>
####   EXTRA="<model-compiler options>"  PROF=<profile .yaml[.gz] instead of the 1-image one>  MODELS="c t" (default) | c | t
#### then scp steps_out/<tag>_* to the board's /home/xilinx/JO/steps/ and run old_step_run.sh there.
set -e
C=$1; TAG=$2
T=$(cd "$(dirname "$0")/../.." && pwd); N=$(cd "$T/.." && pwd)/nestc_hwver/r50tv_steps
if [ ! -d "$N" ]; then
  mkdir -p "$(dirname "$N")"
  git -C "$T" worktree add --detach "$N" "$C"
  git -C "$T/glow" worktree add --detach "$N/glow" "$(git -C "$T" ls-tree "$C" glow | awk '{print $3}')"
  git -C "$T/vta/vtalib" worktree add --detach "$N/vta/vtalib" "$(git -C "$T" ls-tree "$C" vta/vtalib | awk '{print $3}')"
  for d in tests/googletest thirdparty/onnx thirdparty/fp16 tests/OutputCheck thirdparty/foxi tests/googlebenchmark thirdparty/pybind11 thirdparty/folly; do
    rsync -a --exclude .git "$T/glow/$d/" "$N/glow/$d/"; done
  for d in onnx_yaml-parser tvm vta/vtalib/3rdparty; do rsync -a --exclude .git "$T/$d/" "$N/$d/"; done
fi
cd "$N" && git checkout -f -q "$C" && git -C vta/vtalib checkout -f -q "$(git -C "$T" ls-tree "$C" vta/vtalib | awk '{print $3}')"
echo "== $TAG: $(git log -1 --format='%h %ad' --date=format:'%m-%d %H:%M') vtalib $(git -C vta/vtalib log -1 --format=%h)"
PATH=$HOME/bin_sudo_docker:$PATH docker exec -e "EXTRA=${EXTRA:-}" -e "PROF=${PROF:-}" -e "MODELS=${MODELS:-c t}" -e "T=$T" -e "N=$N" \
  -u ubuntu nestc-build "$T/utils/hwver/old_step_docker.sh" "$TAG"
