# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

NEST-C is ETRI's fork/extension of [Glow](https://github.com/pytorch/glow), aimed at generating optimized
code for NPUs. Glow itself is a **git submodule** (`glow/`), as are TVM (`tvm/`), the EVTA runtime
(`vta/vtalib/`) and `onnx_yaml-parser/`. NEST-C does not fork Glow's history — it **overlays** its own
sources, headers and CMake files on top of the pristine submodule at configure time. Understanding that
overlay is the single most important thing about this repo.

## Two host PCs and the board share this tree (read first)

Two host PCs (`ubun`, user `ubuntu`; `ubuntu2`, user `jerry`) and the board work on the same git `main`. Builds (model-compiler,
executables, bitstreams) are not in git. **After `git pull`, read the top of [docs/recent_changes.md](docs/recent_changes.md); when a
push needs the other side to act (rebuild model-compiler, regenerate bundles, rebuild executables, a new bitstream), add an entry at its
top in the same commit.** Keep an entry short (what changed, what the other side does, a link to the topic doc's section); the file stays one
date-ordered list and old entries move to [docs/recent_changes_archive.md](docs/recent_changes_archive.md) (2026-12-15). Every bundle `.cpp` (`// model-compiler:` line) and executable (`NESTC_BUILD` string, printed by `run_prof.sh`)
records the commit it was built from (2026-11-24, `docs/evta_user_manual.md` 4.4).

**Forked / background Claude sessions work in this same directory (2026-12-14).** Do not create a git worktree (no
`.claude/worktrees/`, no `EnterWorktree`, no `isolation: "worktree"`) for a fork, a background session or a subagent: work on `main`
in `/home/jerry/npuprg/nestc2_clion/nest-compiler` like the parent session (the build dirs, the containers' mounts, the board's tree and
the scripts all assume this path; a worktree's untracked results were left behind once). Sessions sharing the tree edit different files
and commit only their own files (`git add <paths>`, never `git add -A`).

## The overlay mechanism (read before editing anything)

The top-level [CMakeLists.txt](CMakeLists.txt) does three things before `add_subdirectory(glow)`:

1. **Copies `cmake/glow/` over `glow/`** (`copy_directory`). Every CMakeLists under `cmake/glow/` is a
   replacement for the Glow file at the same relative path.
   → **Never edit `glow/**/CMakeLists.txt` directly** — it is overwritten on the next cmake run. Edit
   `cmake/glow/...` instead. (`.gitmodules` marks the submodules `ignore = dirty` precisely because of this.)
2. **Deletes a handful of Glow headers** (`glow/tools/loader/Loader.h`, `glow/include/glow/Quantization/Base/Base.h`,
   `glow/include/glow/Base/Image.h`) so that NEST-C's versions under `include/` are picked up instead, and
   **copies** `include/glow/Optimizer/GraphOptimizer/FunctionPasses.def` into the submodule.
3. Puts `${NESTC_ROOT_DIR}/include` on the include path with `BEFORE`, so `include/glow/**` **shadows**
   the submodule's headers of the same name (`Graph.h`, `Nodes.h`, `Tensor.h`, `Type.h`, `Flags.h`,
   `Support.h`, the Partitioner and Runtime headers, …).

Consequently, NEST-C's `lib/` mirrors Glow's `lib/` only partially: the overlaid CMakeLists pull specific
NEST-C `.cpp` files into Glow's targets. E.g. [cmake/glow/lib/Graph/CMakeLists.txt](cmake/glow/lib/Graph/CMakeLists.txt)
builds the `Graph` library from Glow's `Hook.cpp`/`Node.cpp`/… plus `${NESTC_ROOT_DIR}/lib/Graph/Graph.cpp`
and `Nodes.cpp`. If you change a file under `lib/`, check the matching `cmake/glow/lib/.../CMakeLists.txt`
to see which target actually compiles it.

**Rule of thumb when a Glow file needs to change:** copy it into the NEST-C tree (`include/glow/...` or
`lib/...`), then wire it in via `cmake/glow/...`. Leave the submodule untouched.

## Backends

Backends live in `lib/Backends/` (sources) and `include/Backends/` (public headers), and are discovered by
the overlaid [FindBackends.cmake](cmake/glow/cmake/modules/FindBackends.cmake) /
[lib/Backends/CMakeLists.txt](cmake/glow/lib/Backends/CMakeLists.txt), which glob both Glow's and NEST-C's
backend directories. A directory `lib/Backends/Foo` is built unless `NESTC_WITH_FOO` is defined and OFF —
so a backend with **no** corresponding option (e.g. `Relay`) is always built.

| Backend | Purpose | Gate |
|---|---|---|
| `VTA` | EVTA NPU code generation (the flagship backend) | `NESTC_WITH_EVTA=ON` sets `NESTC_WITH_VTA` |
| `VTAInterpreter` | Reference/simulated EVTA execution, used for quantization profiling | implied by `NESTC_WITH_EVTA` |
| `Relay` | Lowers to TVM Relay (CPU/OpenCL/Mali/aarch64) | always on; needs `NESTC_WITH_TVM` (default ON) |

The partner backends (`Newton`, `Enlight`, `NMP`, `openedge`) are OFF by default and are not used in this
checkout — work here targets EVTA on ZCU102 only. Leave their sources in place (they cost nothing when OFF)
and do not enable them.

Each backend follows the Glow shape: `Foo.cpp` (`Backend` subclass: `isOpSupported`, `verify`, `compile`),
`FooFunction.cpp` (`CompiledFunction::execute`), `FooDeviceManager.cpp`, `FooSave.cpp` (bundle emission),
`FooNodes.cpp`, and `FooFactory.cpp` containing the `REGISTER_GLOW_BACKEND_FACTORY(FooFactory, Foo)` hook.
Backend-specific nodes/instructions go in `lib/Backends/Foo/ClassGen/Foo{SpecificNodes,SpecificInstrs}.h`;
[cmake/glow/tools/ClassGen/CMakeLists.txt](cmake/glow/tools/ClassGen/CMakeLists.txt) globs those into the
generated `NodeGenIncludes.h`/`InstrGenIncludes.h`, and `NodeGen`/`InstrGen` (built from
[tools/ClassGen/](tools/ClassGen/)) emit `AutoGenNodes.*` / `AutoGenInstr.*` into the build dir at build time.
`*SpecificNodesVerification.h` files are `configure_file`d into `${GLOW_BINARY_DIR}/glow/`.

## Compilation pipeline

ONNX/Caffe2 model → Glow importer → NEST-C graph optimizations → (optional) profile-guided quantization →
(optional) `NestPartitioner` splits the graph across backends → per-partition code generation → **bundle**
(`.cpp`/`.o` + `.weights.bin` + a generated `main.cpp` and `CMakeLists.txt`) built into a standalone executable.

Key tools, all built from `tools/loader/Loader.cpp` plus one driver
(see [cmake/glow/tools/loader/CMakeLists.txt](cmake/glow/tools/loader/CMakeLists.txt)):

- `image-classifier` — inference; also used with `-dump-profile=...` to produce quantization calibration YAML.
- `model-compiler` — emits a bundle for a single backend (`-backend=VTA -emit-bundle=<dir> -load-profile=...`).
- `model-partition-tuner` — the PartitionTuner: profiles per-node cost on each PU and emits partition plans
  and multi-backend bundles ([tools/loader/ModelPartitionTuner.cpp](tools/loader/ModelPartitionTuner.cpp)).
- `ccode-generator` — C/C++ code generator ([tools/loader/CCodeGenerator.cpp](tools/loader/CCodeGenerator.cpp)).
- `nestos-partitioner` — NestOS variant, links `HostManagerNestos`.

Partitioning logic lives in [lib/Partitioner/NestPartitioner.cpp](lib/Partitioner/NestPartitioner.cpp) and
is driven by a target-system description YAML (`tests/runtime_test/*DeviceConfigs.yaml`) listing each
processing unit, its backend name, id and supported/unsupported ops. See
[docs/nestc/NestPartitioner-kor.md](docs/nestc/NestPartitioner-kor.md) for the full `-exe-type` / `-profile-mode`
workflow (Korean).

## Build

Requires LLVM ≥ 7 (8 is what CI uses), protobuf, libpng, glog, gflags, and `fmt` built from source.
See [docs/nestc/install.md](docs/nestc/install.md). TVM needs environment variables set **before** cmake:

```bash
export TVM_HOME=<repo>/tvm
export PYTHONPATH=$TVM_HOME/python:$PYTHONPATH
export TVM_LIBRARY_PATH=<build>/tvm
```

### This checkout: building on the ZCU102 board itself

This tree lives **on a ZCU102** (aarch64, PYNQ 2.4 / Ubuntu 18.04, 4 cores, 3.9 GB RAM, **no swap**), synced
from CLion over remote.

- **Build in the existing `Debug2_remote/` with Make** (`Unix Makefiles`; it is the CLion remote profile's dir,
  Release despite the name). Do **not** create new build directories — a fresh configure+build runs out of
  memory. Use `make -j2 <target>` at most.
- Compiler: there is no `clang` symlink and `c++` points to g++ 7.3, so pass
  `-DCMAKE_C_COMPILER=clang-8 -DCMAKE_CXX_COMPILER=clang++-8` explicitly.
- LLVM is at **`/usr/lib/llvm-8`** — `docs/nestc/evta.md` and `.gitlab-ci.yml` say `/usr/lib/llvm-8.0`, which
  does not exist here. Use `-DLLVM_DIR=/usr/lib/llvm-8/lib/cmake/llvm`.
- Board run options: `-DNESTC_USE_VTASIM=OFF -DNESTC_EVTA_RUN_ON_ZCU102=ON` (vtalib then builds
  `lib/zcu102/pynq_driver.cc` against PYNQ's `/usr/lib/libcma.so`, plus `gomp`).
  `NESTC_EVTA_RUN_WITH_GENERIC_BUNDLE=OFF` uses the aarch64 ARM Compute Library path in `vta/vtalib/lib/acl`.
  Don't use `NESTC_USE_PRECOMPILED_EVTA_LIBRARY` here — its ZCU102 URL points at an `x86_sim` tarball.
- The ETRI S3 bucket `nestc-data-pub` **no longer exists** (`NoSuchBucket`), so every
  `NESTC_USE_PRECOMPILED_*` download fails; `aws` CLI is not installed either. Generate bundles locally.
- EVTA binaries mmap `/dev/mem` (`root:kmem`), so run them / `check_zcu102` with **sudo**, after loading
  the EVTA bitstream (`zcu102_1x16_i8w8a32_16_16_19_18.bit` from etri/nest-data).
- `make` re-runs cmake whenever a CMakeLists changes, and Glow puts `-DGLOW_BUILD_DATE=<today>` on every
  target — a cmake re-run on a new day recompiles all of Glow (~1 h at `-j2`).
  Even on the same day (or with `SOURCE_DATE_EPOCH` pinning the date), a re-run rewrites
  `glow/glow/{Node,Instr}GenIncludes.h` (`cmake/glow/tools/ClassGen/CMakeLists.txt`: `file(REMOVE)` + `file(APPEND)`),
  so NodeGen/InstrGen and everything including `AutoGenNodes.h` rebuild — most of Glow, ~1 h at `-j2`.

### EVTA on this board (verified 2026-09-29/30)

Overview of all EVTA work in date order with pointers to the detailed docs: [docs/evta_overview.md](docs/evta_overview.md);
the Resnet18 path step by step (why, how, every table, 134.8 -> 23.3 ms): [docs/resnet18_optimization.md](docs/resnet18_optimization.md); the code it changed (compiler, vtalib, HLS / RTL), feature by feature with before / after code (git diffs and Resnet18 bundles regenerated with one option off) and review notes: [docs/resnet18_code_review.md](docs/resnet18_code_review.md);
the same for Resnet50 (160.3 -> 21.9 ms; torchvision Resnet50Tv 21.28 ms on 2b, 4 EVTAs g2b 83.4 fps with the copies running on their own (multi main `MULTI_FREE` default 1 since 2026-12-09, `=0` the old barrier per inference: 80.6) and the multi4 bundles on the schedules searched on g2b (`VTASchedules.h` multi list, model-compiler `-vta-sched-multi`, passed by `gen_multi4_bundles.sh`; §6.3) = DPU S 79.92 + 4.4 % at the same 2,048 MAC / clock; 2026-12-10 the ALU writes its requantized int8 into acc too (`rq_acc`, Makefile `RQACC=1`, bitstreams `_rqa`, vtalib `EVTA_RQ_ACC`: a residual conv's requantize in acc in one ALU instruction instead of SHR / MAX / MIN, same bytes; [docs/evta_alu_rqacc.md](docs/evta_alu_rqacc.md)): multi4 `..._4evta_sa_amul_dw_rqa_2clka9_dma2_350mhz_g525_bn_hp333_rq.bin` (EVTA 350 / GEMM 525 MHz: the 360 / 495 placement kept, MMCM changed by `y219route/flow/retarget.tcl`) 89.2 fps = 729 GOPS = DPU S 653.6 GOPS + 11.6 % (since 2026-12-16 DPU S is counted with our bundle's 8.178 GOP like ours: 79.92 fps x 8.178; AMD's table uses 8.2 GOP = 655.3), goal 687 GOPS (105 %, = 84.0 fps) met (the first `_rqa` placement needed HP at 281.7 MHz: 84.8 fps; placer AltSpreadLogic_high kept 333); single `..._rqa_..._398mhz_g572_bn_k2_o2pkh_rq.bin` Resnet50Tv 17.22 ms (2b 18.80); both the SYS_BIN defaults since 2026-12-10) [docs/resnet50_optimization.md](docs/resnet50_optimization.md), VGG16 CIFAR-10 (16.1 -> 7.0 ms)
[docs/vgg16_optimization.md](docs/vgg16_optimization.md), MobileNetV2 (1048 -> 18.7 ms) [docs/mobilenetv2_optimization.md](docs/mobilenetv2_optimization.md);
how the whole stack works, for readers new to Glow / VTA (11 figures, entry: [docs/evta_stack_arch.md](docs/evta_stack_arch.md);
frontend / lowering / quantization [docs/evta_compiler_frontend.md](docs/evta_compiler_frontend.md), VTA backend
[docs/evta_compiler_backend.md](docs/evta_compiler_backend.md), runtime / driver [docs/evta_runtime_arch.md](docs/evta_runtime_arch.md); call → run → instruction → uop with the code and a board dump, and what a HAL command buffer would be: [docs/evta_insn_uop_guide.md](docs/evta_insn_uop_guide.md));
dataset accuracy of the five bundles on the board against the float ONNX (ImageNetV2 / CIFAR-10 10,000; until 2026-11-22 the CNNs were checked on one image + byte-identical dumps only; VGG16's input lacked the normalization its model needs; §6 2026-11-22: the first conv's bias lacked the -vta-round-shift term (Resnet50 44.66 -> 52.92 %), 200-image profiles in vta/bundles/<Dir>/calib/ made by vtabundles_xcmpl/gen_calib_bundle.sh, VGG16 normalized 29.27 -> 86.41 %, vtalib CPU relu rescale rounded); §9 2026-12-20: the fused residual add rounded twice and the second rounding was biased up after the relu, model-compiler `-vta-res-round-comp` (on for `Resnet50TvTest` / tvzoo in `gen_calib_bundle.sh`, bias values only, same time): ResNet50 / 101 / 152 ImageNet val 75.29 / 74.19 / 74.35 -> 75.56 / 75.02 / 75.01 %; 2026-12-21 §11: the weights' up / down rounding chosen by the layer output error (AdaRound, `imagenet_eval/adaround.py` on the PC's GPU `~/.venvs/torchgpu`, then `ONNX=<out.onnx> gen_calib_bundle.sh`; weights only, same time): 75.93 / 76.16 / 76.46 % (float -0.22 / -0.29 / -0.32 %p, DPU -0.1 / -0.8 / -2.18); `Resnet18Test` on the same val set 68.71 -> 69.96 % (float 70.68; `-vta-res-round-comp` + AdaRound with `WSCALE=max`, §11.0), then 70.43 % with its scales as Resnet50TvTest's (KL + pow2-mse, the `gen_calib_bundle.sh Resnet18Test` default since 2026-12-21 night, `OLDCFG=1` the old one; the `.cpp` shifts change, so the executables were rebuilt and every older executable with its weights moved to `hw/Resnet18Test/old_cfg/`); the scripts' code with review notes and risks (the weight scale rule duplicated from the compiler, the AdaRound model files outside git): [docs/evta_accuracy_code_review.md](docs/evta_accuracy_code_review.md); ResNet152 was 52 % until 15 calibration images with blown-up activations were dropped, `imagenet_eval/calib_trim.py`, `docs/evta_model_zoo.md` §6) and how to measure it: [docs/evta_accuracy.md](docs/evta_accuracy.md);
the conv schedule search after the DMA / load-ahead changes (`sched_search.py`, all shapes one candidate per run; MobileNetV2 15.29 -> 14.45, Resnet50 65.46 -> 64.18 ms; 2026-12-26 searched again on the default `_cr_fr` bitstream, 8 shapes in `VTASchedules.h`: Resnet50Tv 9.97 -> 9.67 ms = 103.4 fps, 846 GOPS, DPU S 129 %, TF ResNet101 / 152 18.40 / 25.99 ms = 115 / 120 %, Resnet18 3.98 ms, same bytes, no hardware change; a pick from conv-alone times must be checked by the whole-image time (a run with more instructions than the 512-deep command queues hands the next run over late); conv0 2 threads needs the vtalib-systolic of 2026-12-26 (`convolution_wo_tr_pool` counted the pooled area in acc although the STORE pools) and a `_sp` bitstream; `docs/savta_performance_analysis.md` §6): [docs/evta_sched_search.md](docs/evta_sched_search.md);
what is left in software / hardware, the order chosen on 2026-11-22 and the AMD DPU B4096 structure / peak / utilization against ours: [docs/evta_todo.md](docs/evta_todo.md);
the comparison with AMD's DPU on its own float models (torchvision ResNet-50 `Resnet50TvTest`, TF-slim MobileNetV2 `MobileNetV2TfTest`, ImageNet val 50,000 from HF
`ILSVRC/imagenet-1k`, one test set per Dir in `vtabundles_xcmpl/imagenet_eval/eval_sets.txt`; models, calibration, bitstreams, fps / utilization / accuracy): [docs/evta_dpu_compare.md](docs/evta_dpu_compare.md);
calibration with 200 images and the first-conv rounding bug found on the way (Resnet50 44.66 -> 52.92 %, commands): [docs/evta_calib_images.md](docs/evta_calib_images.md);
VGG16 CIFAR-10's missing input normalization (29.27 -> 86.41 %, folded into the conv0 copy, same time): [docs/evta_vgg16_input_norm.md](docs/evta_vgg16_input_norm.md);
the ALU extension 3 on the 4-EVTA bitstream (287.9k LUT did not fit; `ALUX_NOIMM=1` drops the imm ALU loop: 243.9k; per-block LUTs, options weighed, commands; §6 2026-11-23: only the MUL immediate the CNNs use, Makefile `ALUMUL=1` `_amul`, vtalib-systolic `VTAHasAluMul`: multi4 167.9k LUT, `..._4evta_sa_amul_400mhz_hp322_rq.bin` with the HP ports at 321.7 MHz (`flow/mmcm_hp_set.tcl`), MobileNetV2 per copy 19.23 -> 18.69, Resnet50 78.47 -> 77.99 ms; `ALUBC=1` `_bc` broadcast vector ops at II 1: single `..._sa_amul_bc_400mhz_rq2.bin` CNN times = `_alux3` (MobileNetV2 14.40 ms) at 45.0k LUT (multi4 `..._4evta_sa_amul_bc_400mhz_hp282_rq.bin` passes the board, HP 281.7 MHz, but no CNN gain: multi4 stays `_amul`); the first build was wrong (`DEPENDENCE inter false`), and `sim/run_cosim.sh` had run no random instructions since 11-14 (empty `VTA_ALUX_DIST`; fixed, `DEFS=` for other builds)): [docs/evta_multi4_alux3.md](docs/evta_multi4_alux3.md);
the depthwise window unit hardware report (multi4 `_amul_dw` and single `_alux3_dw` 387.5 MHz: what changed, every build step with its WNS, the software versions measured with, MobileNetV2Tf gain and the effect on the other models): [docs/evta_dw_hw_report.md](docs/evta_dw_hw_report.md);
MobileNetV2Tf from 487 ms to 11.6 ms on one EVTA and 291 fps on four (DPU S 270), paper style: every compiler option / runtime variable / bitstream feature switched on one by one and off one by one, measured alternating on the same day (`vtabundles_xcmpl/ablation_mnv2.sh`; 2026-11-27): [docs/mobilenetv2_evta_paper.md](docs/mobilenetv2_evta_paper.md); the code added for it (compiler, vtalib, the window unit RTL), function by function with before / after code (git diffs and the generated bundles of the ablation) and review notes: [docs/mobilenetv2_code_review.md](docs/mobilenetv2_code_review.md); the MobileNetV2Tf multi4 / single software and hardware record (11-25 to 27): [docs/mobilenetv2_optimize_sw_hw_allmodels.md](docs/mobilenetv2_optimize_sw_hw_allmodels.md);
where one image's time goes on SAVTA (ResNet50 load / store / compute overlap measured with `vtabundles_xcmpl/overlap_measure.sh` / `overlap_summary.py`, optional run trace `EVTA_TRACE`; the systolic GEMM figure; analyses added section by section): [docs/savta_performance_analysis.md](docs/savta_performance_analysis.md);
the latest times of the seven models per bitstream (§0 2026-12-04 / 05: single `_alux3_dma2`, p2c2 392, 2clk 278, `_w2u` 290 / 580, 2-clock baseline B 403 / 580, multi4 / multi3 fps; §1-6 2026-11-26 measured one way with `vtabundles_xcmpl/perf_record.sh`, use it to measure again): [docs/evta_perf_latest.md](docs/evta_perf_latest.md);
which bitstream pairs with which sources / vtalib and how to run an old one (2026-11-27: `build_info.txt` written by `make bin` and kept in the board's bitstream archive `/home/xilinx/JO/npuprg/bit/<dir>/`, git tags `hw-*` for the default bitstreams, saved executable sets `bit/exe_sets/` with `vtabundles_xcmpl/save_exe_set.sh` / `run_exe_set.sh`, an old vtalib in a worktree with `utils/hwver/old_vtalib.sh`): [docs/evta_hw_versions.md](docs/evta_hw_versions.md);
growing the GEMM to 2 / 4 / 8 x the MACs (2026-11-29: output channel blocks or pixels per step, DSP packing / 2 x clock / several arrays; the vtalib acc layout `EVTA_ACC_KMOD` checked on the board, per-model upper bounds `gemm_scale_est.py`, `gemm_sa_mx` OOC and simulation): [docs/evta_gemm_scaling.md](docs/evta_gemm_scaling.md);
the RTL DMA engines (2026-11-30 to 12-02: `rtl/load_dma.v` / `store_dma.v`, Makefile `DMA=1|2`, `VTA_FENCE_EDGE`; uop LOAD merging `EVTA_UOP_MERGE`; multi4 `_dma2` and the HP port AFI QoS `EVTA_AFI_QOS`, why VGG16 was slower on 4 EVTAs): [docs/evta_dma.md](docs/evta_dma.md), the code with review notes: [docs/evta_dma_code_review.md](docs/evta_dma_code_review.md);
the GEMM 4x on the single EVTA (2026-12-01/02, Makefile `GEMM=p2c2`: `gemm_sa_mx` two pixels per DSP x two arrays, acc / out in 4 banks, uop pixel-pair bit 62, vtalib `_p2c2` / `EVTA_P2C2`, bias 4 copies `biasRep4`, x clip and its emulation `EVTA_XCLIP_EMU`; every build with its WNS, the bias bank bug, board results: 333 MHz `..._sa_alux3_p2c2_dma2_333mhz_rq.bin`, Resnet18 22.92 -> 12.24 ms, DeiT 34.42 -> 39.00 ms; §10.7 depthwise uops in pixel order `EVTA_MXN_ROW`; §11 `GEMM=p2c2 DWU=1 ALUMUL=1` 391.7 MHz `..._sa_amul_dw_p2c2_dma2_392mhz_rq.bin`: Resnet18 11.05, MobileNetV2Tf 11.08 ms, DeiT 74.5 ms without the ALU extension): [docs/evta_fusion_gemm_design.md](docs/evta_fusion_gemm_design.md) §10-11; p2c2 on 3 EVTAs (multi4 tree `NUM_EVTA=3 VTA_EVTA_LO=1 VTA_HP_MAP=0,1,3`, 379.2 MHz; multi4 p2c2 does not fit the DSPs below row Y219): §12; the GEMM on its own faster clock with the BRAMs as the clock crossing (`GEMM=2clk`: `gemm_2clk` = `gemm_sa` + RTL uop loop expander `sa_uexp` at 2 x the EVTA clock; board 278.1 / 556.25 MHz, Resnet18 22.93 -> 18.76 ms vs `_alux3_dma2`, 7 models dumps identical; the three board bugs: insn bit-field packing, BRAM `Assume_Synchronous_Clk`, a missing multicycle; 12-04 wgt LOAD over two HP ports `LOAD2P=1` `_w2`, compute uop LOADs not waiting for the GEMMs `_w2u` 290 / 580 MHz; 12-05 `GEMM=2clka GFREQ=` the GEMM clock asynchronous to the EVTA clock through `gemm_2clka` (LUT RAM request / response rings, HLS acc latency `ACCLAT` 9): `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_rq.bin` 403.07 / 579.41 MHz, the 2-clock baseline, Resnet18 16.90, Resnet50Tv 42.28, MobileNetV2Tf 8.88 ms, dumps identical; 12-05 / 06 the bias / depthwise shift kept in acc across tiles `EVTA_BIAS_KEEP` §10.2, the conv schedules searched again on B and put in `VTASchedules.h`, B the single `SYS_BIN` default §10.4: Resnet18 16.53, Resnet50Tv 41.34, MobileNetV2Tf 8.40 ms; 12-07 multi4 `GEMM=2clka` §10.6: 309.8 / 445.2 MHz `..._4evta_sa_amul_dw_2clka9_dma2_310mhz_g445_hp333_rq.bin` by hand (retime, hold, row Y219: `y219route/flow/g2a_retime.tcl`, `hold_netreroute.tcl`, `mmcm_slow_s.tcl`), dumps identical, 4 copies Resnet18 182.9 -> 194.1 fps; the `reset_multicycle.xdc` `if` was dropped by XDC since 11-14 (fixed); request ring narrowing §10.7: rebuilt `..._4evta_sa_amul_dw_2clka9_dma2_360mhz_g495_bn_hp313_rq.bin` 360 / 495 MHz, 4 copies Resnet18 182.9 -> 215.4 fps; §10.8 32 x 16 GEMM `K2=1` (inp entries 256 bit, two 16 x 16 arrays, uop bit 61 kp / wgt2, vtalib `evtaK2` pairs input blocks): single `..._sa_amul_dw_2clka9_dma2_w2_363mhz_g522_k2_rq.bin` 363 / 522 MHz, dumps identical, Resnet18 16.54 -> 11.80, Resnet50Tv 41.34 -> 29.83 ms vs B; rebuilt at 403 / 580 with `G2ABN=1` (`..._403mhz_g580_bn_k2_rq.bin`, the single `SYS_BIN`): Resnet18 10.86, Resnet50Tv 27.85 ms): [docs/evta_gemm_2clk.md](docs/evta_gemm_2clk.md) (how the two clocks coexist, moving the ALU to the fast clock, the clock / performance tables), the 32 x 16 / 32 x 32 GEMM on that base (K2 input block pairs, O2 output block pairs by DSP packing = 2b, acc / out halves, the load's weight clip, builds and board results; was evta_gemm_2clk.md §10.5, §10.8-10.10): [docs/evta_gemm_32x32.md](docs/evta_gemm_32x32.md); its code with review notes: [docs/evta_gemm_2clk_code_review.md](docs/evta_gemm_2clk_code_review.md); the code after 2b (hardware weight clip, O2 halves in one instruction, DW2, rq_acc, MULTI_FREE, retarget.tcl, conv0 + pool / residual pairs, async runs `EVTA_ASYNC`, GEMM rq into acc `GRQA`, store on HP1 `STHP1`, inp over two ports `INP2P`) with review notes and the risks left: [docs/evta_2b_rqa_code_review.md](docs/evta_2b_rqa_code_review.md); the code after gsi (replay run chain `EVTA_CHAIN`, residual add in the store `STRES`, `EVTA_INP2`, `EVTA_ST_PP`, out pages `OPG`, bias in the first GEMM `BFOLD`, 1 x 1 weight ring `EVTA_WGT_PP`, the timing switches) with review notes: [docs/evta_overlap_code_review.md](docs/evta_overlap_code_review.md); the p2c2 code (also DWU in p2c2, `gemmMxnRow`, multi3) with review notes: [docs/evta_p2c2_code_review.md](docs/evta_p2c2_code_review.md);
the board's SSH exposure (about 1 M failed password logins from the internet 10-26 to 11-27, none got in as root; fail2ban since 2026-11-27, what is left to do): [docs/board_security.md](docs/board_security.md); the board's disk (92 %, what is large, what can go, one table to decide item by item): [docs/board_disk_usage.md](docs/board_disk_usage.md);
every command, script and option in one place, by kind of work (environment, bitstream, bundle generation with all `-vta-*` options and `VTA_FUSION_LOG`, board / cross build, runs, accuracy, runtime variables, vtalib and hardware tests; add a line there for a new script): [docs/evta_user_manual.md](docs/evta_user_manual.md).
Step by step from the compiler build to logs (cmake / make of Debug2_remote, VTASaverTest, image-classifier profile,
model-compiler with its options, collect_hw_bundles.py, vtabundles_xcmpl build dirs, run_all / run_prof, where the logs are and how to read them):
[docs/evta_walkthrough.md](docs/evta_walkthrough.md).
What ETRI changed from TVM VTA and what this work changed from ETRI (ISA, runtime, bundle library, compiler; the ETRI EVTA
HLS sources are not here, only its bitstream), and whether the output -> input buffer MOV of the NEST-C paper is worth adding
(measured upper bound: Resnet18 6 %, Resnet50 13 %): [docs/vta_to_evta_diff.md](docs/vta_to_evta_diff.md).
Survey of other compilers, runtimes / drivers, NPUs and cheaper FPGAs, and the direction (a stack for several accelerators; kept up to date):
[docs/npu_stack_survey.md](docs/npu_stack_survey.md). A product on KV260 with one model against Pi 5 + Hailo-8, Jetson Orin Nano Super and
the KV260 DPU (price, power, size, interfaces, published numbers, which advantages hold, why DeiT-tiny, NPU IP business models):
[docs/kv260_product_compare.md](docs/kv260_product_compare.md). Why a per-model FPGA NPU does not scale (NRE per customer, our bitstream costs, AMD's free DPU, Flex Logix /
Mipsology acquired), how NPU IP vendors earn (license + royalty, programmable HW + compiler) and the form that fits us:
[docs/npu_ip_business.md](docs/npu_ip_business.md). The plan for a unified runtime / driver that several open-source accelerators can use
(layers, IREE / MLIR / DRM accel comparison, HAL draft, stage plans and their order): [docs/unified_runtime_plan.md](docs/unified_runtime_plan.md).

- **ISA of the bitstream:** 256-bit instructions, but `memory_type` and `alu_opcode` are **2 bits**. Both
  `vta/vtalib/include/zcu102/vta/hw_spec.h` and `.../simulator/hw_spec.h` are set to that (`//#### JO`
  markers); with 3 bits every LOAD/STORE address is off by one bit (results 0, deadlocks). ALU `MUL` (4) and
  `VTA_MEM_ID_MOVE` (5) cannot be encoded, so BNN/XP-GEMM paths do not run on this bitstream. If a different
  bitstream is used, re-check the widths first (probes in `vtabundles_xcmpl/hwtest/rawtest*.cpp`).
- **Not cache-coherent.** vtalib option `NESTC_EVTA_COHERENT_ACCESSES` (default **OFF** →
  `-DVTA_COHERENT_ACCESSES=false`) makes the runtime flush/invalidate; ON hangs on this board. Generated
  bundles call `VTABufferFlush` / `VTABufferInvalidate` (new vtalib API) around the CPU-side transposes —
  emitted by `lib/Backends/VTA/VTASave.cpp`, so bundles generated before that change must be regenerated.
- **Reload the bitstream before every EVTA run** (by hand: `sudo vtabundles_xcmpl/hw/script/load_bit.sh <bin>`; `fpga_manager` firmware write, then
  `Xlnk().xlnk_reset()`): a hung run leaves the auto-restart EVTA blocks deadlocked and all later runs hang.
  The runtime pre-allocates 64 MB of the 128 MB CMA pool per command handle. Other users share this board.
  The run scripts (`run_all.sh`, `run_prof.sh`, `load_bit.sh`, `hwtest/*.sh`) write the loaded bitstream's name to
  `/tmp/evta_bitstream`; vtalib (`pynq_driver.cc` `CheckLoadedBitstream`) exits before touching EVTA i's registers if that bitstream
  has fewer EVTAs (`<n>evta` / `multi<n>` in the name, else 1), if the load failed or nothing was recorded since boot (`EVTA_NO_BIT_CHECK=1`
  skips it). A multi-EVTA executable on a single-EVTA bitstream is an AXI SError: kernel Oops, CMA fragmented, bitstream loads fail
  with ENOMEM until a reboot (2026-10-31).
- With `NESTC_EVTA_RUN_ON_ZCU102=ON`, `cmake/glow/CMakeLists.txt` skips `lib`/`tools`, so VTASaverTest /
  model-compiler are not built there: generate bundle sources in the simulator build (`Debug2_remote`) and
  build them for the board with the standalone CMake project in `vtabundles_xcmpl/` (not part of the NEST-C
  CMake; its build dirs are git-ignored; see its `README.md`:
  `build_sim_bundles.sh` (in `vtabundles_xcmpl/` since 2026-11-21; the old untracked `Debug2_remote/build_sim_bundles.sh` is deleted) → `collect_hw_bundles.py` → `make` in `build/` → `hw/script/run_all.sh`; of `hw/` and `hw_<set>/` only `script/` is in git).

### EVTA bitstreams (host PC, Vivado 2020.1 in docker)

The bitstream is synthesized on the x86 host PC, not on the board. The host PC powered off from overheating several times (2026-10-25 to 11-11, likely a failed AIO pump; records, causes and the
commands to watch the temperature: [docs/host_pc_shutdown.md](docs/host_pc_shutdown.md)); no all-core jobs (synthesis) until the cooler is fixed. Vivado 2020.1 does not install on the
host's Ubuntu 20.04, so it lives in the docker container **`vivado2020-build`** (ubuntu:18.04, user
`ubuntu`, `/tools/Xilinx` and the nest-compiler tree mounted at the same paths). Vivado is installed at
**`/tools/Xilinx/v2020.1/`** (Y2K22 HLS patch applied); `/tools/Xilinx/Vivado/2018.3` and `2020.2` on the host
are other versions (2020.2 has no `vivado_hls`). `pynq24-build`/`pynq27-build` do not have 2020.1.
Second host PC **`ubuntu2`** (2026-11-13; Ryzen 9 5950X 32 threads, 125 GB, user `jerry`, tree at `/home/jerry/npuprg/nestc2_clion/nest-compiler`,
so the `/home/ubuntu/...` paths in the docs become `/home/jerry/...`): the same container made by
[utils/docker_vivado2020/](utils/docker_vivado2020/) (`setup.sh` builds the image and runs the container with `/tools/Xilinx` and `$HOME`
mounted, `--network host`, `--init` (with `sleep` as PID 1 Vivado synthesis hangs after `synth_design`: its worker processes stay zombies), TZ KST; `install_vivado.sh <tar.gz> <y2k22_patch-1.2.zip>` checks the MD5, batch-installs Zynq UltraScale+ only
and applies the Y2K22 patch with the container's `python3`). Only 2020.1 is installed there; the license `~/.Xilinx/xilinx.lic` is `HOSTID=ANY`
(System Edition + HLS). Checked: HLS export and `synth_design` on xczu9eg. Passwordless sudo for `jerry`.
NEST-C simulator build on `ubuntu2` (2026-11-14; how it was done and what is left: [docs/host_pc_build.md](docs/host_pc_build.md)): container **`nestc-build`** from [utils/docker_nestc/](utils/docker_nestc/) (ubuntu:18.04 with the
board's versions, checked on the board: clang-8 8.0.0-3~ubuntu18.04.2, cmake 3.10.2, protobuf 3.0.0, glog 0.3.5, fmt 7.0.3 from source, python 3.6
numpy 1.19.5 / onnx 1.11.0); `configure.sh` configures `<tree>/Debug2_remote` with the board's options and makes model-compiler / image-classifier
(about 10 min at -j16; `make` of a bundle target 4-7 s against 106 s on the board). The model files come from the board's `Debug2_remote`
(the S3 download needs `aws`). Bundles generated there are byte-identical to the board's (cpp and weights of Resnet18 / 50, VGG16, MobileNetV2);
the vtalib simulator tests (`run_lut_conv_test.sh`) run there. EVTA timing still only on the board. `docker exec -it -u ubuntu nestc-build bash`.
The board executables are cross-built there too (2026-11-14): `utils/docker_nestc/sync_sysroot.sh` copies the board's headers / libraries
(`/usr/include`, `/usr/lib/aarch64-linux-gnu`, `/usr/lib/llvm-8`, gcc 7.3, `/usr/local`, `libcma.so`; 2.1 GB) to `~/zcu102_sysroot` (absolute
symlinks made relative), `zcu102_toolchain.cmake` = clang-8 `--target aarch64-linux-gnu` + binutils-aarch64-linux-gnu, llvm-8/lib searched after the
system dirs (else `-lgomp` is LLVM's libomp alias), `--hash-style=both` as the board's ld; then `vtabundles_xcmpl` cmake as usual
(`vtabundles_xcmpl/README.md`), scp the executable to the board. Same machine code as the board build (MobileNetV2: objects' `.text` identical,
same `NEEDED`, 0 differ, 18.00 ms both). A fresh build dir after a toolchain change (`cmake .` keeps the old `*_INIT` flags).

```bash
docker exec -it -u ubuntu vivado2020-build bash
source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh
cd <nest-compiler>/vta-hw-zcu102-single/hardware/xilinx
make ip && make bin                    # ~30 min; PROFILE=1 adds compute counters + AXI perf monitor
```

- Long jobs (bitstream builds, board runs; 2026-12-02): do not only wait for a background waiter's notification (a waiter can
  miss the end, e.g. a `pgrep -f` that matches itself). Once a job has run 1 hour 30 minutes, check it yourself every 30 minutes (log tail,
  `exit=` line, route `Intermediate Timing Summary` WNS, the processes in the container) and report; stop waiting when it has ended.
- Incremental place and route ignores the Y219 fence (2026-12-15, `docs/resnet50_optimization.md` §5.26): `read_checkpoint -incremental` + `phys_opt_design`
  put cells in / above the defective row although the pblock forbids it (a bitstream whose store lane hung on the board). `scripts/incr_impl.tcl` /
  `impl_var.tcl` (systolic tree) set `PROHIBIT` on the SLICE / BRAM / DSP sites from row Y219 up and print `CHK Y219 cells <n> nets <n>`: use a result
  (and a reference checkpoint) only when both are 0. Since 12-15 vtalib-systolic writes write QoS 0 to the store's HP ports on a single-EVTA bitstream
  (`EVTA_AFI_WQOS`, §5.25: Resnet50Tv 10.45 -> 10.32 ms on `_sp`). The store with two lanes (`ST2=1`, `_s2`, `store_dma2.v`, vtalib `EVTA_STORE2`) works
  (same bytes, STORE 5.33 -> 10.64 GB/s, 1.0-4.4 % at the same clock) but closes only at 378 / 544 MHz and costs 8.8k LUT: single `SYS_BIN` stays `_sp`. Since 12-15 vtalib-systolic also ends a run without waiting for its last STOREs and overlaps the next run's thread 0 weight / bias LOADs and
  reset with them (`EVTA_RUN_TAIL`, default 1 with chained runs; `cmd_queue.h` `TailSet` / `TailTake` / `DrainTail`, the tail in every replay key; §5.27):
  Resnet50Tv 10.32 -> 10.09 ms on `_sp`, same bytes, no hardware change. The same evening three more vtalib-systolic defaults (§5.28-5.30, same bytes, no hardware
  change, Resnet50Tv 10.09 -> 9.84 ms = 101.6 fps, 832 GOPS, DPU S 127 %): `EVTA_INPUT_PRE` (the next image's conv0 input packed while the current
  image's last runs run; the common main calls `VTAInputNextReady(1)`, a pre-wait hook in `cmd_queue.h` `WaitPending`; the hook must not allocate
  VTA buffers: it runs inside `VTABufferAlloc`'s wait), `EVTA_TAP_SKIP` (the packed conv0's all-zero kernel rows get no GEMM steps), `EVTA_FC_PAIR`
  (the EVTA fc with K2 + O2 paired steps, a quarter of the steps). model-compiler `-vta-conv0-rows=<R>` (R input rows per packed conv0 row) exists
  but is slower (input LOAD x 1.5, CPU pack x 3): default 0. 12-16 the run tail no longer depends on the out pages (§5.31): any conv run leaves its last STOREs
  (`EVTA_RUN_TAIL_ANY`), the next conv run overlaps thread 0's weight / bias LOADs with them and does its reset, GEMMs and input LOAD after them
  (`EVTA_RUN_TAIL_PRE`; the reset too only when it writes the other out page): MobileNetV2Tf 4.650 -> 4.614 ms, Resnet unchanged, with
  `EVTA_OUT_PAGE=0` Resnet50Tv 10.56 -> 10.41 ms; depthwise groups still wait for the STOREs inside a run (the ALU writes out page 0 only,
  bound -0.22 ms with an ALU `out_page` bit).
- Sources: [vta-hw-zcu102-single/](vta-hw-zcu102-single/) (vta-hw Xilinx flow with vtalib's 256-bit
  `hw_spec.h`, `zcu102` target in `config/`, `config/vta_config.json` = 16/16/19/18).
- Output: `build/hardware/xilinx/vivado/<CONF>[_prof]/export/vtahw_<CONF>[_prof].{bit,bin,hwh,xsa}` plus
  timing/utilization reports — check WNS >= 0 in `*.timing.rpt`. The `vtahw_` prefix keeps it apart from
  the etri bitstream of the same CONF in the board's `/lib/firmware`.
- Software: `vta/vtalib` for every set (`vtabundles_xcmpl -DBUNDLE_SET=single|multievtax2|multievtax4` sets
  buffers and queue size; `NESTC_EVTA_PROFILE_AXI_MONITOR=ON` for a `PROFILE=1` bitstream). The old copies
  `vtalib-zcu102-single/multi2/multi4` were removed 2026-10-29; `vtalib-zcu102-systolic` stays (systolic uop order).
- Multi-EVTA: [vta-hw-zcu102-multi2/](vta-hw-zcu102-multi2/) and [vta-hw-zcu102-multi4/](vta-hw-zcu102-multi4/)
  (`NUM_EVTA` 2 / 4, buffers 16/15/18/17 = vtalib `NESTC_EVTA_MULTI`): EVTA i registers at
  `0xA0000000 + i*0x10000`, data through `S_AXI_HP<i>_FPD`, perf monitor (`PROFILE=1`) at `0xA0050000 + i*0x10000`;
  Output `vtahw_<CONF>_<N>evta[_prof].bin`. On the board the
  HP1-3 port widths come from the boot image (AFIFM registers), not from the bitstream — check them if a
  multi-EVTA run returns zeros. `vtabundles_xcmpl/evta_hw/` is an older multi-EVTA flow (not built).
- Built 2026-10-20 at 333 MHz, all `_prof`: single WNS +0.054 ns, multi2 +0.004, multi4 +0.003 (BRAM 556/912).
- Default bitstreams of `vtabundles_xcmpl/hw*/script/run_all.sh` (2026-10-28, `docs/evta_systolic.md` §8 8)): 380 MHz HLS GEMM with the
  HP ports on a separate 333 MHz clock (single `..._16_16_19_18_380mhz`, multi2 `..._2evta_380mhz_hp333`, multi4 `..._4evta_380mhz`);
  `SYS_BIN` = systolic 400 MHz (single, multi4), used by `run_prof.sh -s _sys*` (executables built with `-DVTALIB=<vtalib-zcu102-systolic>`);
  since 2026-12-19 the single `SYS_BIN` is `_tcf` with compute and fetch in RTL (`CRTL=1 FRTL=1`, `_cr_fr`: `rtl/compute_rtl.v` + `alu_lane.v` one 16-lane ALU data path with a hazard stall, `rtl/fetch_rtl.v`; no HLS block left, `make bin` skips the HLS step with `CRTL=1 FRTL=1 DMA=2`) `..._st03j_sr_sp_wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin` (placed from scratch with placer EarlyBlockPlacement, md5 41d7fc3a: EVTA clock slack +0.049 ns, GEMM clock 0.000 (580 MHz is the end); the ExtraTimingOpt run of the same name, md5 9c2bfc1f, was used on the morning of 12-19; same clocks, same bytes, 15 models 0.2-2 % shorter, the `_wc512` executables as they are; LUT 59,354 -> 47,731 = DPU B4096 89 %, BRAM36 225.5, DSP 593; Resnet50Tv 9.97 ms = DPU S 125 %; `docs/evta_resource_shrink.md` §10-11, the code (WCUT, `axi_thin.v`, RTL compute / fetch, the placement and comparison scripts `scripts/place_variants.sh` / `timing_paths.tcl` / `write_bit.tcl` / `hwtest/bit_compare.sh`) with review notes: `docs/evta_resource_shrink_code_review.md`); 2026-12-18 evening to 12-19 it was `_wc512` with the data path's SmartConnects replaced by a thin connection (`THINC=2`, `_tcf`: `rtl/axi_thin.v` joins the four read masters on one read channel, two `axi_clock_converter`s, a 512-beat read FIFO per HP port on the EVTA clock side; `rtl/load_dma.v` `w_x1` / `w_row1` for timing) `..._st03j_sr_sp_wc512_tcf_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin` (placed incrementally, same clocks, same bytes, same times within 0.2 %, the `_wc512` executables as they are; LUT 69,535 -> 59,354 = DPU B4096 111 %, BRAM36 243; `THINC=1` `_tc` without the FIFOs: the inp LOAD's two ports no longer overlap, Resnet50Tv +1.7 %; where compute's 20.1k LUT are (two 16-lane ALU data paths): `docs/evta_resource_shrink.md` §7-8); 12-18 daytime the single `SYS_BIN` was `_st03j` with the weight buffer halved (`WCUT=1`, `_wc512`: BRAM depth 2048 -> 1024, the load / GEMM wrappers drop entry address bit 9, ISA unchanged) `..._st03j_sr_sp_wc512_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin` (placed incrementally from `_st03j`, same clocks, same bytes; BRAM36 303 -> 239 = below DPU B4096's 257, Resnet50Tv 9.88 -> 10.08 ms = DPU S 124 %, other models unchanged; executables need the vtalib-systolic of 2026-12-18 or later (`evtaWgtCap` reads `_wc<N>`; an older one computes wrong results without an error, so `run_prof.sh` refuses it); simulator check `EVTA_SIM_WGT_CUT=1`, `vtalib-zcu102-systolic/tests/run_wcut_sim.sh`; `docs/evta_resource_shrink.md` §6, `docs/resnet50_optimization.md` §5.37); the fastest version stays `_st03j` (`BIN=`);
  since 2026-12-16 to 12-18 the single `SYS_BIN` was `_sp` with the store on the load's two HP ports (`STALT=2`, `_st03j`: `store_dma_altx` alternates the write bursts over HP0 / HP3 through the write channels of the load's SmartConnect inputs, `sda_rjoin` joins the load's and the store's reads; no HP1, no `axi_smc2`) `..._2clka9_opg_bf_dma2_w2i_st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin` (placed incrementally from `_sp`, 403.1 / 579.4 MHz; HP ports 3 -> 2, LUT 70,290 -> 69,694, same bytes, Resnet50Tv 9.78 -> 9.73 ms = 102.8 fps, DPU S 129 %; `STALT=1` `_st03` with its own SmartConnect inputs cost +6.5k LUT; the GEMM clock tops out near 585 MHz and the EVTA clock 4 % lower costs under 1 %; `docs/resnet50_optimization.md` §5.33-5.36);
  since 2026-12-11 night single `SYS_BIN` is gsi + the residual add in the store (`STRES=1`, `_sr`: `store_dma.v` RES reads the residual on HP1 and adds / requantizes it per byte before the write; vtalib `EVTA_STORE_RES`, no residual LOAD / identity GEMM) `..._dma2_w2i_st1_sr_390mhz_g560_bn_k2_o2pkh_grqa_rq.bin` (390.0 / 560.5 MHz, placed incrementally from gsi: the full placement gave wrong lane-15 outputs; same bytes, throughput Resnet50Tv 15.06 -> 14.24, Resnet18 6.39 -> 5.25 ms; `docs/resnet50_optimization.md` §5.13; how it works with 4 figures (data path, the store DMA's two bursts and FIFOs, tile timeline, either path first): `docs/evta_store_residual_guide.md`; 12-12 vtalib `EVTA_INP2` (default on): an input block LOAD waits only for the GEMMs two blocks back (one more token per group; the inp halves alternate), Resnet50Tv 14.24 -> 13.48 ms, same bytes, §5.14); 12-12 vtalib `EVTA_ST_PP` (default 1): STORE ping-pong, each thread's acc part halved and the groups of a run alternating between the halves (1 x 1 convs where nF stays or KN >= 4 C), so the compute waits only for the STOREs two groups back, Resnet50Tv 13.48 -> 12.27 ms (DPU S 12.51), same bytes, §5.16; 12-12 out buffer with two pages (`OPG=1`, `_opg`: GEMM instruction `out_page` -> out half address bit DW-1, out halves 2 x 2048 entries, BRAM 287 -> 303; vtalib `EVTA_OUT_PAGE`: the groups alternate the out page, acc stays whole, so 3 x 3 convs overlap their STOREs too) `..._2clka9_opg_dma2_w2i_st1_sr_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin` (placer directive AltSpreadLogic_high, `scripts/impl_var.tcl`, 396.2 / 569.5 MHz; the default placement needed 378.2 / 543.8 MHz: `..._378mhz_g544_...`; the single `SYS_BIN` 12-12 evening): Resnet50Tv 12.27 -> 11.76 ms (DPU S 12.51), Resnet18 5.22 -> 4.97, MobileNetV2Tf 5.35 -> 5.09 ms, same bytes, §5.17; since 12-13 night the single `SYS_BIN` is `_bf` + the max pool in the store (`SPOOL=1`, `_sp`: `store_dma.v` POOL reads the conv tile and writes its 3 x 3 / 2 or 2 x 2 / 2 max pool, no ALU pool passes; vtalib `EVTA_STORE_POOL`) `..._2clka9_opg_bf_dma2_w2i_st1_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin` (placed incrementally from `_bf` with `scripts/incr_impl.tcl`: 403.1 / 579.4 MHz; eight placer directives from scratch gave at most 384 / 552): Resnet50Tv 11.11 -> 10.45 ms (DPU S 12.51), Resnet18 5.00 -> 4.42 ms, same bytes, `docs/resnet50_optimization.md` §5.22; 12-12 night to 12-13 it was `_opg` + the bias in the first GEMM of a 1 x 1 conv (`BFOLD=1`, `_bf`: GEMM `bias_add` / `bias_base`, no bias reset pass; vtalib `EVTA_BIAS_FOLD`) `..._2clka9_opg_bf_dma2_w2i_st1_sr_392mhz_g564_bn_k2_o2pkh_grqa_rq.bin` (placer AltSpreadLogic_medium, 392.5 / 564.3 MHz), with vtalib `EVTA_WGT_PP` (a large 1 x 1 conv's weights a pair of input blocks ahead into a 3-slot ring, overlapping the GEMMs; §5.19): Resnet50Tv 11.10 ms (DPU S 12.51), same bytes, §5.18-5.19; 12-11 day single `SYS_BIN` was `_rqa` + GEMM rq into acc (`GRQA=1`, `_grqa`) + store on HP1 (`STHP1=1`, `_st1`) + inp LOADs over two HP ports (`INP2P=1`, `_w2i`) `..._sa_amul_dw_rqa_2clka9_dma2_w2i_st1_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin` (395.6 / 568.8 MHz; same bytes, Resnet50Tv throughput 15.83 -> 15.15 ms; `docs/resnet50_optimization.md` §5.10; collect_hw_bundles.py now keeps a run_all.sh SYS_BIN block, it had rolled the single one back to B); 12-10 to 11 single `SYS_BIN` was 2b + ALU `rq_acc` `..._sa_amul_dw_rqa_2clka9_dma2_w2_398mhz_g572_bn_k2_o2pkh_rq.bin` (398.1 / 572.3 MHz); since 2026-12-10 multi4 `SYS_BIN` g2b + `rq_acc` `..._4evta_sa_amul_dw_rqa_2clka9_dma2_350mhz_g525_bn_hp333_rq.bin` (EVTA 350 / GEMM 525 / HP 333 MHz; `docs/evta_alu_rqacc.md`, same bytes as before); before them
  single `SYS_BIN` is the 32 x 32 GEMM 2b `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_o2pkh_rq.bin` (403 / 580 MHz, K2 + O2 + DSP packing, the load clips weights -128 -> -127; needs the vtalib-systolic of 2026-12-08 or later; Resnet18 8.93, Resnet50Tv 21.28, MobileNetV2Tf 7.11 ms with the vtalib of 2026-12-09 evening (both halves in one instruction, O2 kernels x 2, `docs/evta_gemm_32x32.md` §5; one O2 reset / bias reset uop for both halves `EVTA_O2_RESET`, §7); `docs/evta_gemm_32x32.md` §4) since 2026-12-08; before it the 32 x 16 GEMM `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_rq.bin` (403 / 580 MHz) from 2026-12-07 afternoon (the morning: `..._363mhz_g522_k2_rq.bin` (`docs/evta_gemm_32x32.md` §2; pairing needs a vtalib-systolic from the 12-07 commit on), multi4 `SYS_BIN` `..._4evta_sa_amul_dw_2clka9_dma2_360mhz_g495_bn_hp313_rq.bin` since 2026-12-07 (§10.7); before them single the 2-clock baseline B `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_rq.bin` 2026-12-06 (`docs/evta_gemm_2clk.md` §10.4; no ALU extension 3:
  DeiT with `BIN=..._sa_alux3_dma2_400mhz_rq.bin`; the conv schedules in `VTASchedules.h` were searched on it and are up to 27 % slower on the bitstreams without RTL DMA),
  before it the ALU extension 3 build `..._sa_alux3_400mhz_rq.bin` from 2026-11-22 (`docs/evta_isa_ext.md` §5.1-5.3: per bitstream the hardware / vtalib commit / compiler additions and timings; executables from before the ALU-extension vtalib run on it as on `_rq`; `bininfo.sh` prints `ALU-ext<k>`), the requantize build `..._sa_400mhz_rq.bin` 2026-11-04 to 11-21 (before: bias reset `..._sa_400mhz_bias.bin`, ALU imm II = 1 `..._alu1_epr.bin`), multi4 the ALU MUL immediate build `..._4evta_sa_amul_400mhz_hp322_rq.bin` (HP ports 321.7 MHz) since 2026-11-24 (depthwise window unit `_dw`, 2026-11-25, [docs/evta_dw_unit.md](docs/evta_dw_unit.md) §9: `..._4evta_sa_amul_dw_400mhz_hp304_rq.bin`, MobileNetV2Tf 4 copies 260.1 -> 287.4 fps (DPU S 270), vtalib-systolic `VTAHasDwUnit` / `EVTA_DWU`, the multi4 default 2026-11-26 to 12-01; since 2026-12-02 + RTL load / store `..._4evta_sa_amul_dw_dma2_396mhz_hp333_rq.bin` (395.8 MHz, HP 333 MHz; [docs/evta_dma.md](docs/evta_dma.md) §8: HP1 and HP2 share DDR controller port 4, so vtalib-systolic `pynq_driver.cc` `SetAfiQos` sets the HP AFI QoS 0,7,7,0 on a 3+ EVTA bitstream (`EVTA_AFI_QOS`); 4 copies VGG16 527 -> 590, MobileNetV2Tf 306 -> 340, Resnet50 64 -> 70 fps); multi4 builds use `VTA_CONTAIN=1` (pblock CONTAIN_ROUTING: row Y219 nets 549 -> 29)), the requantize build `..._4evta_sa_400mhz_rq.bin` 2026-11-04 to 11-23 (before: `..._4evta_sa_396mhz_rq.bin` at 395.8 MHz, bias reset `..._4evta_sa_400mhz_bias.bin`, ALU imm II = 1 `..._4evta_sa_400mhz_alu1.bin`, §7.15).
  The 333 MHz `vtahw_*_y219.bin` stay usable with `BIN=<file>`.
- Measuring (2026-10-29, `vtabundles_xcmpl/README.md`): `hw*/script/run_prof.sh -s _prof|_timed|_sysprof|_systimed|_pcsys*` (`_pcsys*`: PC cross builds, on SYS_BIN like `_sys*` since 2026-11-21; build dirs
  `build[_<set>]<suffix>`), `-n <runs>` (default 25), `-l` lockstep of the multi-EVTA copies, `-r` `chrt -f 10`, `-t <threads>`
  `OMP_NUM_THREADS` (default **1 for every set**, single EVTA too, since 2026-10-31; `-t 4` for 4 cores; `run_all.sh` the same).
  `_prof` = EVTA time per conv (`prof_summary.py` adds GOPS), `_timed` = wall time per statement.
  예) `cd vtabundles_xcmpl && sudo /bin/sh -c "hw_multievtax4/script/run_prof.sh -s _sysprof -n 25 -l -r MultiEVTAResnet18Test"`
- Resnet18 conv0 runs on EVTA (`VTA_RESNET18_WITH_SKIPQUANT0=OFF`, zero-filled to 16 channels, schedule 2 virtual threads 8x16
  in `include/Backends/VTA/VTASchedules.h`); `Resnet18PartitionTest` keeps conv0 float (`docs/evta_runtime_aot.md` §5.3).
  예) regenerate it in the simulator build: `cd Debug2_remote && cmake -DVTA_RESNET18_WITH_SKIPQUANT0=OFF . && ./build_sim_bundles.sh vtaMxnetResnet18Bundle`
  The PS register port (`M_AXI_HPM0`) runs on `pl_clk0` 100 MHz; at 333 MHz it missed timing.
- Activations between EVTA convs stay in the EVTA layout N{C/16}HW16 (2026-10-31, `VTASave.cpp` `findPackedActivations`,
  model-compiler `-vta-keep-layout`, default on): no transpose between layers, elemadd/relu as is, pools with the
  16-channel blocks as the batch; Resnet18 single 73.6 -> 56.4 ms, multi4 100 inferences 3.9 -> 2.8 s (`docs/evta_runtime_compare.md` §7.1).
- EVTA conv + elementadd + relu in one call (2026-10-31, `VTASave.cpp` `findResidualFusions`, model-compiler `-vta-fuse-residual`,
  default on; vtalib `convolution_wo_tr_res`, also in `vtalib-zcu102-systolic`): residual LOADed into inp, identity-weight GEMM, ALU
  ADD/SHR/MAX/MIN before the store, power-of-two scales only; bit-exact with the CPU path (`EVTA_RES_CHECK=1` compares at run time).
  Resnet18 (all 8 fused) single OMP 1 90.9 -> 67.1 ms, OMP 4 56.6 -> 50.2 ms, multi4 100 inferences 2.47 -> 1.85 s (§7.2).
- Max pool on the EVTA (2026-10-31, `-vta-evta-maxpool`, default on, vtalib `maxpool_evta`, `findEvtaMaxPools`): input >= 0 only
  (written by an EVTA conv with relu or a relu; LOAD pads with 0), output tiles with the input halo re-read, identity GEMM, one ALU MAX
  instruction per window position. Resnet18 single OMP 1 67.1 -> 52.5 ms, multi4 100 inferences 1.85 -> 1.47 s (§7.3).
- NHWC <-> EVTA layout transposes as 16-byte copies (2026-11-01, vtalib `CPUBundle_generic.cpp`, the file the board builds with
  `NESTC_EVTA_RUN_WITH_GENERIC_BUNDLE=ON`; conv0 `_zerofill` 6.8 -> 0.2 ms): Resnet18 single OMP 1 52.5 -> 46.9 ms, multi4 100 inferences
  1.47 -> 1.31 s; Conv4Test 4 EVTAs end-to-end 757 -> 316 ms (§7.4).
- VTA buffer pool (2026-11-01, vtalib `lib/zcu102/api.cc`): `VTABufferFree` keeps the buffer in a free list by size, `VTABufferAlloc`
  of the same size reuses it (no `cma_alloc` ioctl after the first run; up to `EVTA_BUF_POOL_MB`, default 32, `0` = off): Resnet18
  single OMP 1 46.9 -> 44.3 ms, multi4 100 inferences 1.29 -> 1.19 s (§7.5). Reused buffers keep their old contents.
- CPU fc (2026-11-01, vtalib `cpuFullyConnected`): kernel rows read in order, NEON sums per 8 rows x 64 outputs, prefetch, bit-identical:
  Resnet18 dense OMP 1 4.4 -> 0.74 ms, single OMP 1 44.3 -> 40.6 ms, multi4 100 inferences 1.19 -> ~1.1 s (§7.6). multi4 runs
  hung now and then (about once per 400 inferences per copy, only with 4 EVTAs at once): libcma's `cma_flush_cache` is a `dc civac`
  loop with no `dsb`, so the MMIO start could overtake the flush of the instructions; vtalib `VTAFlushCache` / `VTAInvalidateCache` now
  add `dsb sy` (2026-11-02, `EVTA_NO_DSB=1` leaves it out; 4000 per copy hang-free with no wait). The 5 us busy wait before each run used
  during the hunt (`EVTA_PRE_RUN_US`) is off by default again (§7.7). A timed-out run (`EVTA_RUN_TIMEOUT_MS`, default 5 s) dumps every EVTA's state and exits 5; the run scripts `xlnk_reset` after a
  failed bitstream load (the dead run's CMA stays allocated until then).
- fc on the EVTA (2026-11-02, `VTASave.cpp` `-vta-evta-fc`, default on; vtalib `fullyconnected_evta_packed`): weights and bias written in the
  EVTA layout at compile time, GEMM over chunks of half the wgt buffer, rounding as `std::round` with ALU MIN/MAX/ADD/SHR (ALU shift is
  -16..15), bit-exact; batch 1, offsets 0, power-of-two scale ratio, >= 8 output blocks per chunk, else the CPU fc. Resnet18 fc 0.74 -> 0.15 ms,
  single OMP 1 40.6 -> 39.9 ms, multi4 per copy 41.2 -> 40.6 ms (§7.8).
- Input preprocessing in the conv0 input copy (2026-11-02, `VTASave.cpp` `-vta-fuse-preprocess`, default on, `findInputPreprocess`; vtalib
  `preprocess_nhwc2vtaio_zerofill`): the float quantize, per-channel constant elemsub / elemdiv (a [C][256] table made at compile time) and
  an NCHW -> NHWC transpose before the zero-filled first conv, NEON 16 pixels at a time, bit-exact: 2.4 -> 0.37 ms, Resnet18 single OMP 1
  39.9 -> 37.1 ms, multi4 per copy 40.6 -> 37.6 ms (§7.9).
- Record / replay of EVTA calls (AOT stage 0, 2026-11-02, vtalib `cmd_queue.h` `ReplayBegin`, `EVTA_REPLAY=0` turns it off): the conv / maxpool / fc
  entries record their instructions and uops on the first call with the same scalar arguments (with a relocation table for the buffers) and
  later calls only run the copies; bit-exact, Resnet18 single OMP 1 37.1 -> 34.5 ms, multi4 per copy 37.6 -> 35.0 ms (`docs/evta_runtime_aot.md` §5.4).
- DRAM traffic between layers is cheap (2026-11-02, `docs/evta_runtime_compare.md` §7.11): `EVTA_REPLAY_LOG=2` prints per replayed run the
  GEMM / ALU iterations, DRAM bytes and time; `EVTA_MEMEXP=<mask>` shrinks the replayed inp / wgt / acc LOADs / STOREs (bits 0-3, results
  garbage). Resnet18 EVTA 32.18 ms, GEMM + ALU floor 25.9 ms, all activation traffic gone 29.82 ms (conv -> conv at most 1.05 ms of it).
- conv0 over a packed input (2026-11-02, `VTASave.cpp` `-vta-conv0-pack`, default on, `getConv0Pack`; vtalib `preprocess_conv0pack` /
  `conv0pack_nhwc2vtaio`): KH x KW / stride s over 3 channels as ceil(KH/s) x 1 / stride 1 over s * KW * 3 channels (s rows and the KW taps
  in the channels; Resnet18 conv0 4x1 over 115x112x48, schedule 2 / 16x16) instead of 7x7 over 16 zero-filled channels; the zero-filled
  path stays for shapes that do not fit. Every EVTA conv output byte-identical (`EVTA_DUMP_CONV=<dir>` dumps them); conv0 9.13 -> 3.64 ms;
  the input copy packs two padded rows at a time per thread. Resnet18 single OMP 1 34.5 -> 29.2 ms, multi4 per copy 35.0 -> 29.8 ms (§7.12).
- conv0 + maxpool in one EVTA call (2026-11-02, `VTASave.cpp` `-vta-fuse-pool`, default on, `findPoolFusions`; vtalib `convolution_wo_tr_pool`,
  `ConvPool`): conv tiles with the pool halo row / column recomputed, ALU MAX in acc in two passes, only the pooled area stored; byte-identical
  (`EVTA_DUMP_CONV` also dumps maxpool outputs; `EVTA_RES_CHECK=1`). conv0 + pool 4.83 -> 4.48 ms, single OMP 1 29.2 -> 28.8 ms (§7.13).
- Where the EVTA time goes (2026-11-02, §7.14; `EVTA_REPLAY_DUMP=<dir>` writes every recorded run's instructions and uops as text):
  Resnet18 26.47 ms = GEMM 18.85 + ALU 4.63 (the HLS `alu` loop is `II = 2`; bias ADD, SHR, clip MIN/MAX, relu, pool) + 2.99
  (conv0 tiles 1.08, about 60 us per run, load-bound 1x1 downsample convs).
- ALU ops with an immediate at II = 1 (2026-11-03, §7.15; `vta-hw-zcu102-systolic` `vta.cc` `alu()`, systolic builds only): one acc read
  and one write per step; bitstream `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_400mhz_alu1_epr.bin` (`Performance_ExplorePostRoutePhysOpt`,
  WNS +0.001 ns; ExtraTimingOpt missed by 0.126 ns), same executables and vtalib. Golden 30 PASS, layer dumps byte-identical;
  Resnet18 EVTA 26.42 -> 24.89 ms, single OMP 1 28.98 -> 27.32 ms. Use it with `BIN=<that file>` on `run_prof.sh -s _sys*`.
- Bias reset (2026-11-04, §7.16; systolic `sa_rmw.v` / `sa_ctrl.v`, ISA `VTAGemInsn.bias_reset`, vtalib `conv_kernel`): the conv bias is
  LOADed into acc before the reset GEMM and the reset writes it to the tile instead of 0 (no ALU ADD); only on a bitstream with `bias` in
  the name (`/tmp/evta_bitstream`; `EVTA_BIAS_RESET=0|1` overrides). Single `..._sa_400mhz_bias.bin` (WNS +0.000 ns): golden 30 PASS, dumps
  byte-identical, Resnet18 EVTA 24.89 -> 24.15 ms, single OMP 1 27.30 -> 26.59 ms. multi4 `..._4evta_sa_400mhz_bias.bin` (WNS +0.037 ns):
  probes 40/40, golden 3 PASS, dumps byte-identical, EVTA per copy 25.23-25.37 -> 24.49-24.62 ms.
- Requantize on the write to out (2026-11-04, §7.18; **fields, bitstream names, switches and how to run other models: [docs/evta_isa_ext.md](docs/evta_isa_ext.md)**):
  GEMM / ALU `rq_*` (en, round, shift, lo, hi; `rq_en = 0` = the low 8 bits as before) in `sa_rmw.v` S4-S6 and `vta.cc` `requant()`;
  vtalib `VTARequant`, used instead of the ALU SHR / MAX / MIN on a bitstream with `_rq` in the name (`EVTA_REQUANT=0|1` overrides; `_rq` also
  turns the bias reset on). Single `..._sa_400mhz_rq.bin` (WNS +0.039 ns): golden PASS, dumps byte-identical, Resnet18 EVTA 24.15 -> 23.05 ms,
  single OMP 1 26.61 -> 25.49 ms. multi4 `..._4evta_sa_400mhz_rq.bin` (placer `ExtraNetDelay_high`, post-route phys_opt, the one net
  left in row Y219 rerouted with `Y219RWRoute.java -Dtd=0`; WNS +0.002 ns; first a 395.8 MHz `..._396mhz_rq.bin`, `mmcm_set.tcl ... 11.875`):
  probes 40/40, golden 3 PASS, dumps byte-identical, EVTA per copy 24.49-24.62 -> 23.44-23.56 ms, busy union 583.8 -> 610.4 GOPS.
  vtalib instructions are zeroed now (`NextInsn`; the pad bits were uninitialized).
- ALU extension (2026-11-11, [docs/evta_isa_ext.md](docs/evta_isa_ext.md) §8, no bitstream yet): ALU `alu_op_ext` / `lut_en` (operations 4-11:
  MUL, SUB, CPY, LUT, LUTSET, RSUM, RMAX, CLZ), reference model `vtalib-zcu102-systolic/include/zcu102/vta/alu_ext_ref.h` (also in the vtalib
  simulator), integer layer norm / softmax as ALU programs (`vtalib-zcu102-systolic/tests/run_alu_ext_test.sh`). HLS `vta.cc` with
  `make ... SYSTOLIC=1 ALUX=1` (`_alux`): extended operations in the vector loop (II 2, depth 33, so a step must not read an entry written in
  the 17 steps before it; `alu_ext_ref.h` `hazards()`, `tests/hazard_dump.py` over `EVTA_REPLAY_DUMP`: no current model does). C simulation
  without vivado_hls: `vta-hw-zcu102-systolic/hardware/xilinx/sim/run_csim.sh` (random programs vs the reference model; `PROG=1` the layer
  norm / softmax programs). GEMM `lut_en` is reserved, done as an ALU pass (CPY + `rq_*` + `lut_en`). Code before it: tag `alux-step2-261111`.
  The pass is in vtalib-zcu102-systolic: `VTASetOutputLut(T)` around a plain conv (LUTSET once, an ALU CPY with lut_en per tile; `VTAAluLut`),
  checked byte for byte against the CPU table in the vtalib simulator (`vtalib-zcu102-systolic/tests/run_lut_conv_test.sh`, builds the simulator vtalib on the PC).
  Software side of steps 6 / 7 (2026-11-12, §8.10): vtalib-systolic `VTAHasAluExt()` (`_alux` in /tmp/evta_bitstream, always in the
  simulator, `EVTA_ALUX=0|1`), `layernorm_evta`, `softmax_evta` (return 0 without the extension: the bundle then calls the CPU function);
  VTASave `-vta-alu-output-lut` (GELU table as the fc1 output LUT, `findOutLutConvs`), `-vta-alu-layernorm` (both default on),
  `-vta-alu-softmax` (default off: integer softmax + quantize, `nestc_cpu::softmaxIntQ`). One bundle runs on both bitstreams (code under
  `#ifdef VTA_OUTPUT_LUT`; emit conditionals as one statement per line: `timed_bundle.py` wraps every statement line). The whole DeiT
  bundle links against the PC simulator vtalib (same result with and without the ALU paths; `EVTA_LN_CHECK` / `EVTA_SM_CHECK` /
  simulator `EVTA_ALU_HAZARD=17`); on today's `_rq` bitstream unchanged (281, 76.1 ms).
- CNN uses of the ALU extension (2026-11-14, `docs/evta_isa_ext.md` §8.12): VTASave `-vta-fuse-residual-norelu` (default on; MobileNetV2's
  10 residual adds without relu fused into the conv, the rq round 2 makes the sum exact, no rq: conv + CPU add) and `-vta-evta-avgpool`
  (default on; vtalib-systolic `avgpool_evta`: global pool by identity GEMM + one ALU ADD + one MUL with rq, `_alux` only, bit-exact).
  On `..._sa_alux_380mhz_rq.bin` (WNS +0.002 ns), OMP 1: MobileNetV2 19.22 -> 18.00, Resnet50 72.04 -> 71.20, Resnet18
  24.37 -> 24.16 ms, VGG16 unchanged; `EVTA_RES_CHECK` 0 differ. A NEON CPU avgpool is as fast but only for comparison
  (`NESTC_AVGPOOL_NEON=1`; CPU work goes to the EVTA).
- Conv epilogue (2026-11-14, [docs/evta_alux_epilogue.md](docs/evta_alux_epilogue.md)): VTASave `-vta-conv-epilogue` (default on) emits the
  elementwise chain after an EVTA conv (`findResidualFusions`, now a chain walker: one add, relus, in any order) as a program
  (`VTAEpilogue`: ADD / RQ / CLIP / SHL / LUT steps, `VTASetConvEpilogue` + `convolution_wo_tr`; both vtalibs have the API). vtalib-systolic
  `lowerEpilogue` reduces it to f1 -> add -> rq -> f2 (each unary part a clip, a shift + clip or one table) and runs it per tile before
  the STORE on what the bitstream has (GEMM / ALU rq, ALU LUT / CPY + lut_en), else the plain conv + `VTAEpilogueRef` on the CPU;
  `convolution_wo_tr_res` and `VTASetOutputLut` are programs too. `EVTA_EPI_CHECK=1` compares every fused call. The vtalib simulator now
  has the hardware's out buffer and GEMM `rq_*` (the `_rq` paths can be checked on the PC): `vtalib-zcu102-systolic/tests/run_epi_test.sh`.
  Board (alux 380 `_rq`): epi_conv_test 39/39 in all three modes, EVTA conv dumps of MobileNetV2 / Resnet18 / 50 / VGG16 byte-identical to
  the old executables (compare dumps without the `_CHECK` variables: their reference convs are dumped too), times unchanged.
  400 MHz `_alux`: `vivado.tcl` puts a multicycle 2 on the reset paths (`reset_multicycle.xdc`, `VTA_RESET_MC=0` off); still WNS -0.055 ns
  (ETO) from compute -> ALU LUT RAM / acc_mem BRAM paths, needs RTL / HLS registers (`docs/evta_isa_ext.md` end of §8.12).
  Registers added (2026-11-14, §8.13): `vta.cc` `alu_reg` on the vector loop uop / indices, operands, op result, requant; `sa_rmw.v`
  forward compare one stage earlier (RMW 3 -> 4 cycles, still forwards: no GEMM program rule); `vivado.tcl` an AXIS register slice after
  each command queue above 380 MHz (`VTA_QUEUE_RS`). ALU vector loop depth 33 -> 39: a step misses writes up to 16 steps back (cosim
  `VTA_ALUX_DIST`), the 17-step rule holds. `..._sa_alux_400mhz_rq.bin` (Explore, WNS +0.014 ns): ALU tests and dumps identical to 380 MHz,
  MobileNetV2 18.05 -> 17.56, Resnet18 24.10 -> 23.05, Resnet50 71.28 -> 68.82 ms.
  DeiT (2026-11-14/15): the EVTA layer norm was slower than the CPU (19.0 vs 8.0 ms); `layernorm_evta` replay + NEON input
  (`EVTA_LN_TIME=1` breakdown) 19.0 -> 9.65 ms, DeiT 84.84 -> 75.07 ms (no-ext CPU LN 76.05). `_alux2` (§8.14, code and circuits with
  figures: [docs/evta_alux_hw.md](docs/evta_alux_hw.md)): the extended ALU loop at II 1 over slots (one acc read per slot, broadcast src),
  fused MADD / MULSHR / SHRV / SHRR (ops 12-15), hazard rule 34 slots (`hazard_slots`, simulator `EVTA_ALU_SLOTS=34`); vtalib
  `VTAHasAluExt2` (`_alux2` in the name) uses the fused layer norm program (simulator: ~0.5x the ALU cycles). Board
  `..._sa_alux2_400mhz_rq.bin` (ETO WNS +0.026 ns, LUT +12.5k, FF +16.4k): ALU tests pass, CNN dumps identical, replay dumps 0
  hazards at 34 slots, DeiT 281/207/340, LN 340 -> ~200 us per call, DeiT OMP 1 76.14 -> 71.73 ms (CPU-LN bitstream 76.05), OMP 4 53.82.
  `_alux3` (2026-11-15, §8.15): ALU ops 16 SQACC (dst += src^2) / 17 LUTC (clamped LUT) via `alu_op_ext2` (a pad bit; `VTA_ALU_FULL_OP`),
  vtalib `VTAHasAluExt3` (`_alux<k>`, k >= 3; `VTAHasAluExt2` now k >= 2); layer norm sum x^2 by SQACC; `softmax_evta` kept buffers / replay /
  fused program (`EVTA_SM_TIME=1`); int8 input of both through inp + identity GEMM with the next LOAD overlapping the ALU (`AluInp`,
  `EVTA_ALU_INP=0` = int32 into acc). Board `..._sa_alux3_400mhz_rq.bin` (Explore WNS +0.022 ns): tests pass, CNN dumps identical, 0 hazards;
  DeiT built with `-vta-alu-softmax` (default still off: ImageNetV2 -0.35 %p) OMP 1 60.14 ms, OMP 4 51.12 ms (no-ext bitstream 53.29).
  `-vta-pack-rows` (2026-11-15, §8.16, VTASave `findPackedRows`, default on): DeiT's rows x C int8 tensors (residual stream, LN outputs,
  out-proj / fc2 outputs, the fc1 GELU-table output) kept in the EVTA layout; vtalib-systolic `layernorm_evta2` reads / writes VTA buffers
  in that layout (CPU fallback `nestc_cpu::layerNormI8Rows`), mixed-layout adds `nestc_cpu::elemaddRows`. Transposes 121 -> 25, CNN bundles
  unchanged; DeiT `_alux3` OMP 1 59.82 -> 49.93 ms, OMP 4 50.96 -> 47.43 ms, same results on every fallback.
  `-vta-evta-elemadd` (2026-11-15, §8.17, default on): an int8 add with all operands packed as the integer
  clip(round((a A + b B) >> N)) (VTASave `elemAddIntParams`: 15-bit A / B, `-vta-elemadd-precise` 22-bit), vtalib-systolic
  `elemadd_evta` (inp + identity GEMM, MUL + MADD with rq; 22-bit: A = Ah 2^7 + Al in two parts; CPU path `nestc_cpu::elemaddInt`,
  same bytes, `EVTA_EA_CHECK=1`): DeiT's 24 residual adds 4.36 -> 1.44 ms, OMP 1 49.85 -> 47.01 ms, OMP 4 47.38 -> 44.41 ms;
  ImageNetV2 60.20 % (22-bit 60.10 %, float elemadd 59.94 %, all within noise); CNN bundles unchanged.
  How the epilogue works end to end, for newcomers (7 figures): [docs/evta_epilogue_guide.md](docs/evta_epilogue_guide.md).
  `-vta-fuse-elemadd-mul` (2026-11-15, §8.18, default **off**): the same add as the out-proj / fc2 conv epilogue (new epilogue
  step MUL and the ADD multiplier d, `VTA_CONV_EPILOGUE 2`; vtalib-systolic residual GEMMed into acc Y above entry 2048, ALU MUL +
  MADD with rq): same bytes, `EVTA_EPI_CHECK` 0 differ, but DeiT OMP 1 47.04 -> 47.95 ms (the residual LOAD waits for the tile's
  GEMMs, 5 ALU passes between tiles; elemadd_evta overlaps its transfers).
  `EVTA_RES_PREFETCH=1` (2026-11-15, §8.19, default off): the epilogue residual LOADed into inp above entry 2048 with the tile's
  first input (single EVTA): same bytes, no gain (DeiT 47.91 -> 47.93, Resnet50 68.86 -> 69.85 ms); the fused add is slow from
  compute steps (the conv requantize as 3 ALU passes in acc, since rq writes only to out), not from the LOAD wait.
  `EVTA_LOAD_AHEAD` (2026-11-16, §8.21, default 2; vtalib-systolic `conv_kernel` `ConvAhead`): inside one EVTA run the next filter group /
  tile's first LOADs take the last GEMM tokens before (not the resets', which waited for the previous STORE), the epilogue residual goes
  above `INP_MEM_ENTRY` behind a token from the epilogue before, the inp half alternates across groups (odd input block counts: DeiT
  A x V was wrong without it, the simulator did not show it), the run's last tile ends as before; 2: a 1x1 conv's resident weights are not
  reLOADed. Dumps byte-identical; OMP 1: Resnet50 68.85 -> 65.41, MobileNetV2 17.29 -> 15.29, Resnet18 23.05 -> 22.55, DeiT 47.09 -> 46.23
  (fused add 48.13 -> 46.73, still behind: stays off) ms. Simulator `EVTA_SIM_TOKENS=1` prints the tokens a run leaves.
  How it works, with the code and 5 figures (queues / tokens, which token each LOAD takes, SRAM layout, the odd-block bug):
  [docs/evta_load_ahead_guide.md](docs/evta_load_ahead_guide.md).
  Attention `Div` table as the Q K^T output LUT (2026-11-16, §8.22, VTASave `findOutLutMatMuls` under `-vta-alu-output-lut`):
  `VTASetOutputLut` around `matmul_evta_qk`, heads written into the region's out (CPU table without the extended ALU); vtalib-systolic
  runs a table-only epilogue over a conv batch (`gConvBatch` was off with any epilogue: only the first head was computed), the table
  buffer relocated in replays. Same bytes; DeiT OMP 1 46.17 -> 44.21, OMP 4 43.58 -> 41.52 ms (lut8 2.25 -> 0).
  Last block on 2 rows (2026-11-16, `docs/deit_optimization.md` §6.7): `vtabundles_xcmpl/prune_rows_onnx.py` (`gen_deit_bundle.sh`
  `PRUNE_ROWS=1` default) computes only the rows the outputs read (backward row liveness over the ONNX graph, Slices inserted, Reshape / Gather
  fixed; the whole model's profile + Slice entries + the pruned model's new names); VTASave: shared layer-norm splats freed after the fused call,
  mixed-layout int8 adds as the integer elemadd (`elemaddRowsInt`), `matmulI8` rounds 2^-s scales half up as the EVTA. ImageNetV2 2,000 output
  hashes identical (`EVAL_HASH=1`); DeiT OMP 1 44.28 -> 41.07, OMP 4 41.73 -> 38.42 ms.
  A x V with V and the output in the EVTA layout (2026-11-16, §6.8, `findAttnKeepLayout` part 2, vtalib `matmul_evta_av` in both vtalibs): V read
  from the value conv's output (16 x 16 transposes into filter blocks), heads written into views of the out-proj conv's input; no NHWC / head
  transposes or slice copies. `EVTA_MATMUL_CHECK` 0 differ (the Q K^T check now applies the output LUT), 2,000 output hashes identical;
  DeiT OMP 1 41.00 -> 37.82, OMP 4 38.33 -> 36.46 ms.
  Patch embedding add as the patch conv's epilogue (2026-11-16, §6.9, VTASave `findEmbedFusions`, `-vta-fuse-embed`): conv -> transposes
  (identity on rows x C) -> rows of the token concat -> + position embedding becomes the conv epilogue (integer add, the constant's rows packed
  once) with the output in the EVTA layout, `nestc_cpu::embedRows` placing the rows; the first-conv path takes epilogues now. Bytes change
  (integer add); ImageNetV2 9,000 top-1 60.20 -> 60.13 %; OMP 1 37.79 -> 37.35 ms. add + layer norm in one run: not done (no gain).
  2026-11-17 (§6.10): `-vta-alu-softmax` on by default (`=0` for the float softmax); the DeiT accuracy record of every byte-changing step
  is the table in §6.10. A view of the first rows of a packed tensor (row slice) copies them out (`unpackRowsPart`) and the source stays
  packed: DeiT OMP 1 37.37 -> 37.03 ms. Research note: softmax as the Q K^T epilogue (§6.11). The board's root disk filling up (100 %) ends
  runs silently (logs cut, `/tmp/evta_bitstream` empty -> rc 3): delete dumps after use.
- conv + 2x2 max pool in one call (2026-11-17, `docs/vgg16_optimization.md` §3.7): `findPoolFusions` takes any EVTA conv with relu and a
  2x2 / 2 / 0 or 3x3 / 2 / 1 max pool (was the packed first conv + 3x3 only), the VTA path emits `convolution_wo_tr_pool`; vtalib-systolic
  `ConvPool.k` (2: no halo, two ALU MAX passes), `pickNF` counts the pooled area. `EVTA_RES_CHECK` 0 differ; VGG16 OMP 1 7.01 -> 6.75 ms.
  Before / after code with 5 figures: [docs/evta_conv_pool_guide.md](docs/evta_conv_pool_guide.md).
- Fusion finding rules in one place (2026-11-19, [docs/evta_fusion_rules.md](docs/evta_fusion_rules.md)): a fusion is a producer (VTASave
  `evtaGemmOf`: what the call computes, the conv path, not the IR class) and one tail its call does before the STORE (`evtaTails`: which
  producer takes the chain / mul-add / const-add / pool 3 / pool 2 / output LUT; `VTASaveContext::tailFree`; `IrSeq` the shared IR walk).
  The five bundles are byte-identical. `VTA_FUSION_LOG=1` on model-compiler lists every producer, its tail, and a tail op it does not fuse
  with the known reason (now: VGG16's last CPU pool, MobileNetV2's avgpool, DeiT's 24 adds with `-vta-fuse-elemadd-mul` off).
  Since 2026-11-20 it also lists every conv / fc / matmul left on the CPU with the EVTA condition it failed (`noteCpuGemm`, the reason
  from the deciding code: `getConvPath(I, &why)`, `saveEvtaFcPacked`; now only DeiT's six 2-row last-block attention matmuls, W < 7).
  Since 2026-11-21 the summary (counts, reasons counted) is printed by default and is the bundle `.cpp`'s top comment after the options
  (whatever the variable); `VTA_FUSION_LOG=0` prints nothing, any other value a line per instruction.
  Before / after code with 5 figures: [docs/evta_fusion_rules_guide.md](docs/evta_fusion_rules_guide.md).
- Other models (2026-11-05, `docs/evta_runtime_compare.md` §7.19): Resnet50 res2_0 residual fused (relu to a 2^q smaller scale), schedules of the
  Resnet50 / VGG16 shapes in `VTASchedules.h` (found with vtalib-systolic `EVTA_SCHED`), conv tiles below 7 x 7: the dummy-padded store
  used the wrong channel block with nVirtualThread 2 (fixed in both vtalibs) and the systolic vtalib's minimum tile is 1 on an `_sa_` bitstream
  (`EVTA_MIN_TILE`; the 7 x 7 minimum is for the HLS GEMM's acc hazard, `sa_rmw.v` forwards); EVTA fc for any chunk size (Resnet50
  2048 -> 1000; vtalib computes it on the CPU from the packed weights where the GEMM cannot, `fc_packed_cpu`). Single rq: Resnet50
  147.9 -> 83.4 ms, VGG16 15.5 -> 7.3 ms, Resnet18 25.4 ms; dumps and classifications unchanged. vtalib `conv_kernel` now leaves room
  for the bias entries in `nFilterinLoop` (thread 0's bias LOAD overwrote thread 1's first acc rows without the bias reset: VGG16 on the
  HLS bitstream and the simulator were wrong); simulator, HLS and systolic dumps identical.
- conv0 input copy overlapped with the conv (2026-11-06, §7.19 ⑥): VTASave emits `preprocess_conv0pack_stream`; the systolic vtalib
  (`InputStream`) runs the conv that reads it one EVTA run per tile row and its replay packs and flushes the next row's input while a run
  is running (pynq driver `RunStart` / `RunWait`, `cmd_queue.h` segment tag / hook; `EVTA_INPUT_STREAM=0` = all at once; vta/vtalib
  writes it at once). Dumps identical; Resnet50 83.4 -> 82.2 ms, Resnet18 25.4 -> 24.1 ms (single rq, OMP 1).
- multi4 Resnet50 / VGG16 (2026-11-06, §7.19 ⑦): `vta/multievta_bundles/MultiEVTAResnet50Test`, `MultiEVTAVgg16Cifar10Test` (common
  `multi_threads_main.cpp`, model in `multi_model.h`), copies generated with `vtabundles_xcmpl/gen_multi4_bundles.sh` (also Resnet18;
  these dirs are not in the NEST-C CMake on purpose: a cmake re-run in Debug2_remote rebuilds Glow). load_module's constant VTA buffers
  are shared by the copies (`VTAConstBufferAlloc`; Resnet50 x 4 does not fit the 128 MB CMA otherwise; `EVTA_CONST_SHARE=0`).
  vtalib-systolic `conv_kernel` leaves bias room when the last thread's bias would lie past the physical acc (multi buffers 2048 entries).
  copy 0 dumps = single EVTA; per copy with 4 at once, stream off -> on: Resnet18 25.9 -> 24.6 ms, Resnet50 87.1 -> 86.0 ms, VGG16 8.3 ms.
- MobileNetV2 (2026-11-07, `docs/evta_runtime_compare.md` §7.20; `vta/bundles/MobileNetV2Test`, TFLite QAT model as float ONNX,
  `vtabundles_xcmpl/gen_mobilenetv2_bundle.sh`): depthwise filters need per-channel scales (`-enable-channelwise-depthwise` in NEST-C
  `lib/Quantization/Quantization.cpp`; per tensor cat_285.png is 293 instead of 282), run as vtalib `cw_convolution` (NEON CPU, bit-exact
  with the Interpreter's rounding); `VTA.cpp` `-vta-pad-channels` (default on) widens 24-channel conv / add activations to 32 with zero
  weights so their convs run on the EVTA; `VTASave.cpp` `-vta-round-shift` (default **off**, on for MobileNetV2Test) rounds the EVTA conv
  shift (2^(shift-1) in the bias; truncating cost 0.906 -> 0.840 confidence); conv0 pack takes TF SAME asymmetric pads (vtalib `padEnd`).
  Single rq OMP 1 1048 -> 84.2 ms (`-t 4` 44.4 ms). 2026-11-08: depthwise reads / writes the EVTA layout (`findPackedActivations`,
  `cw_convolution` inPacked / outPacked; no transposes), a 1x1 conv over a 1x1 input as the EVTA fc (`saveEvtaConvAsFc`, logits),
  MobileNetV2 schedules in `VTASchedules.h` (vt 2 does not run with an odd number of output channel blocks): 43.2 ms (`-t 4` 22.5 ms);
  left: depthwise 22.8 ms on the CPU, EVTA 13.4 ms, elemadd 5.3 ms.
  Depthwise on the EVTA (2026-11-08, §7.21, `VTASave.cpp` `-vta-evta-depthwise`, default on (it only touches channelwise depthwise convs); vtalib-systolic
  `dw_convolution_evta`, `conv_kernel` `ConvDw`): diagonal 16 x 16 weights per tap, one input tile per block, per-channel shift by an ALU SHR
  with a vector operand, round half up; vta/vtalib does the same arithmetic on the CPU. `EVTA_RES_CHECK=1` 0 differ, 282 (0.944157);
  schedules under filterN 0 in `VTASchedules.h` (`EVTA_SCHED` key KN 0): OMP 1 43.2 -> 28.6 ms, but `-t 4` 22.5 -> 24.7 ms (small DMAs). The generated bundle `.cpp` starts with the values of the code-changing options (`-vta-*`, `-enable-channelwise[-depthwise]`, defaults
  included; `VTASave.cpp` `vtaOptionsComment`), so `head -14 <bundle>.cpp` shows how a bundle was made. The NEST-C `lib/Quantization/Base/Base.cpp`
  (int8 exponent floor -7) is only built with `NESTC_WITH_NMP`; this board uses Glow's.
- DeiT-tiny (2026-11-09, `docs/evta_runtime_compare.md` §7.22; `vta/bundles/DeiTTest`, `vtabundles_xcmpl/gen_deit_bundle.sh`, ONNX shapes folded
  by `vtabundles_xcmpl/fold_onnx.py` on the PC): VTASave generic CPU ops written into the bundle (`NESTC_CPU_OPS`: float matmul, copies, insert /
  extract, any transpose, layer norm / GELU pieces, softmax over rows; vtalib `softmax` is right for one row only), tensor views at their
  offsets, constants written once; an unhandled instruction stops with its name. The patch embedding runs as conv0 pack (1x1 over 768 channels;
  the limit is 1024 now). Board: 281 / 207 / 340 right, 3.77 s (OMP 1); the matmuls are still float on the CPU. The Glow graph hash of this
  model is unstable (the script patches the profile's hash and retries). Linear on the EVTA (2026-11-09, §7.23, `VTA.cpp` `-vta-matmul-conv`,
  default on): MatMul quantized to int8, a constant-rhs MatMul becomes a 1x1 conv over its rows as an H x W image (`matMulToConv`), the
  attention products an int8 NEON CPU matmul; VTASave writes a shared conv filter / bias once (a second copy shifted every later constant);
  erf / softmax of dequantized int8 by tables, vtalib quantize / dequantize / elemadd / elemdiv NEON (all bit-identical): 3.77 s -> 475 ms
  (OMP 1; EVTA 56 ms). Attention Q K^T / A V on the EVTA too (2026-11-09, §7.24, VTASave `-vta-evta-matmul`, default on; vtalib
  `matmul_evta`: the same 1x1 conv with both operands packed at run time, bias 2^(shift-1); `EVTA_MATMUL_CHECK=1` compares with the CPU):
  0 differ, 281 / 207 / 340, 146 -> 30 ms, 475 -> 359 ms (OMP 1).
  GELU / softmax / layer norm on the CPU (§7.25, bit-identical): runs of elementwise instructions from one int8 buffer to an int8
  value with one-valued constants become a 256-entry table made at the first run by the same code on a probe (`-vta-lut-elementwise`,
  `findLutRegions`, `nestc_cpu::lut8`), softmax of a dequantized int8 tensor reads the int8 (`findSoftmaxI8`), pow 2 = `square`,
  NEON vtalib `elemsub`: 359 -> 206 ms.
  2026-11-10 (§7.26, measured on systolic 400 MHz `_rq` from now on, `run_prof.sh -s _systimed`; `build_systimed` needed `cmake .`):
  matmul_evta NEON packing / kept buffers (`EVTA_MATMUL_TIME=1`), `VTA.cpp` `-vta-fold-matmul-bias` (Linear bias in the conv bias),
  Slice / Concat int8 in `isOpSupported` (attention transposes int8; vtalib `transpose` fast paths), `-vta-fuse-layernorm`
  (`findLayerNorms`, `nestc_cpu::layerNormI8`, bit-identical): 184.4 -> 137.2 ms.
  §7.27: `-vta-attn-keep-layout` (Q K^T from the query / key conv outputs kept in the EVTA layout: vtalib `matmul_evta_qk`,
  `VTABufferView`), `-vta-matmul-heads` (heads in one EVTA call: `matmul_evta_n`, conv batch `gConvBatch`), `-vta-cpu-approx`
  (softmax / layer norm reciprocal multiplies, off = bit-identical): 137.2 -> 123.5 ms.
  §7.28: DeiT schedules in `VTASchedules.h` (2 virtual threads; the transfers did not overlap the GEMM at all with 1),
  also for the attention matmuls (VTASave `matMulSchedArgs`); vtalibs: one thread when nVirtualThread does not divide the
  output channel blocks (13 blocks with 2 computed nothing, no error), matmul N padded for it (`matmulSched`):
  EVTA 55.8 -> 38.3 ms, 123.5 -> 107.4 ms (`-t 4` 91.9 -> 75.2 ms). `gen_deit_bundle.sh` always passes `-vta-round-shift`.
  `prof_summary.py` folds the runs of a streamed conv (else no `_sysprof` table for DeiT).
  Accuracy (2026-11-11, ImageNetV2 9,000 images, `docs/deit_optimization.md` §6.6; `vtabundles_xcmpl/imagenet_eval/`: the board
  `EVAL_LIST` mode, a PC fake-quant emulator): float 62.34 %; power-of-two int8 56.17 % -> 60.47 % with free activation scales whose
  EVTA ratios in * w / out are powers of two (`VTA.cpp` `-vta-pow2-ratio`, `gen_deit_bundle.sh` `QSCHEMA=symmetric` default) and the
  integer layer norm (default, `NESTC_LN_INT=0` = the int8 chain); 1 core 75.7 ms, `-t 4` 52.9 ms. No `rq_mul` / per-channel weights needed.
  The whole DeiT path (what changed, how much each step saved, where the time goes now, software and hardware next steps
  ordered against the overall plan): [docs/deit_optimization.md](docs/deit_optimization.md); the code it changed (compiler, vtalib, the ALU extension HLS), feature by feature with before / after code (git diffs and DeiT bundles regenerated with one option off) and review notes: [docs/deit_code_review.md](docs/deit_code_review.md).
  multi4 systolic (2026-11-10, §6.5): `vta/multievta_bundles/MultiEVTADeiTTest` (`gen_multi4_bundles.sh MultiEVTADeiTTest`; VTASave
  matmul calls now carry the copy's handle and idEVTA), 4 copies at once 106.6 ms each = 37.5 images/s (one copy 88.3 ms);
  the 18 ms per copy is mostly memory-bound CPU ops (layout transposes, quantize) sharing L2 / DDR.
- Longer conv DMAs (2026-11-10, `docs/evta_runtime_compare.md` §7.29; vtalib-zcu102-systolic `EVTA_CONV_BURST`, default on): 2D LOAD /
  STOREs with contiguous rows as one row, a 1x1 conv's weights of a thread in one LOAD (`gemmop_mxn` `wgt_kernel_factor_`), the
  kernels of a full-width tile in one STORE; dumps byte-identical, golden all PASS. Single rq OMP 1: DeiT 107.3 -> 88.5 ms (EVTA
  38.3 -> 19.4 ms, `-t 4` 55.7 ms), Resnet50 82.2 -> 69.6, MobileNetV2 24.3 -> 18.8, Resnet18 24.1 -> 23.3 ms. Not in vta/vtalib yet.
- The lab board's PL has a defective configuration row (tile row SLICE Y219, cells stuck at 0; `log/BOARD_TODO.md`
  2026-10-23/24). `vivado.tcl` on zcu102 fences the design below it by default (`VTA_BRAM_FENCE=y219|upper|none`).
  multi2 fits below it and works (2026-10-24); multi4 needs more BRAM than the rows below, so it crosses the row with
  no PIP inside it (PIPs in the row fail even without a stuck cell; the wires passing over it work): RapidWright flow
  in `vta-hw-zcu102-multi4/hardware/xilinx/scripts/y219route/README.md`, works at 333 MHz with register slices before the HP ports and one reset block per EVTA (2026-10-26).
- Speed (2026-10-26, `docs/evta_multi4_609gops_report.md`): ResConv10 (3x3, 7x7x512 -> 512) repeated on each EVTA,
  152.6 GOPS on one, **609.7 GOPS on four at once** (89 % of 4 x 170.7; EVTA time unchanged, no DDR contention).
  Measure multi-EVTA runs with `OMP_NUM_THREADS=1` (the default OpenMP teams oversubscribe the 4 cores).
- Clock and systolic work (2026-10-27, `docs/evta_systolic.md`, design `docs/evta_systolic_design.md`): `FREQ=<MHz>` on the
  `make` of the vta-hw copies overrides the PLL (default unchanged). multi4 at 380 MHz with the HP ports on their own 333 MHz
  clock passes the board: ResConv10 x 4 EVTAs **685.1 GOPS** (+12.4 %). [vta-hw-zcu102-systolic/](vta-hw-zcu102-systolic/) and
  [vtalib-zcu102-systolic/](vtalib-zcu102-systolic/) are single-EVTA copies for the systolic (weight-stationary) GEMM
  (RTL `gemm_sa`, `SYSTOLIC=1`); work on it is done on branch `systolic` and merged into main.

Useful options (full list at the top of [CMakeLists.txt](CMakeLists.txt) and per-backend CMakeLists):

- `NESTC_USE_VTASIM=ON` (default) builds against the x86 EVTA simulator; `OFF` targets a real board.
- `NESTC_EVTA_RUN_ON_ZCU102=ON` + `NESTC_USE_VTASIM=OFF` for ZCU102 hardware runs (see [docs/nestc/evta.md](docs/nestc/evta.md)).
- `NESTC_USE_PRECOMPILED_EVTA_LIBRARY=ON` fetches prebuilt `libVTABundle.a`/`libvta_runtime.a` from S3
  instead of building `vta/vtalib`; `NESTC_USE_PRECOMPILED_BUNDLE[_FROM_AWS]=ON` downloads generated
  bundle sources/calibration YAMLs instead of regenerating them (much faster, but hides codegen changes —
  turn it **off** when you are changing the VTA backend).
- `NESTC_EVTA_MULTI=ON` enables the multi-EVTA path (`vta/multievta_bundles`, `check_multievta`).
- `GLOW_VTA_FUSION` / `GLOW_VTA_INTERPRETER_FUSION` / `NESTC_EVTA_GRAPH_OPT` toggle VTA fusion and the
  VTAConv graph optimization; `NESTC_BNN=ON` switches to the binary-neural-net bundles only.

## Tests

Tests are registered through `add_nestc_test()` in [cmake/modules/NESTCTestSupport.cmake](cmake/modules/NESTCTestSupport.cmake),
which attaches a CTest **label** (`NESTC`, `ZCU102`, `MULTIEVTA`, …) and accumulates the
build dependencies into a global property. The `check_*` targets are just `ctest -L <LABEL>` plus those deps:

```bash
make -j2 check_nestc       # ctest -L NESTC   — the default suite
sudo make check_zcu102     # board-only tests (needs /dev/mem)
make -j2 check_multievta   # multi-EVTA
```

Running a single test — build its target, then filter by name (gtest binaries land in `<build>/tests/`):

```bash
cmake --build . --target VTASaverTest && ctest -R VTASaverTest --output-on-failure
./tests/VTASaverTest --gtest_filter='*Conv*'          # single gtest case
ctest -L NESTC -N                                      # list what would run
```

Bundle targets are named per model, e.g. `cmake --build . --target vtaMxnetResnet18Bundle`, and the resulting executable takes
an image path: `./vta/bundles/Resnet18Test/vtaMxnetResnet18Bundle glow/tests/images/imagenet/cat_285.png`.
`nestc_tests/*.txt` list the targets CI builds; [.gitlab-ci.yml](.gitlab-ci.yml) is the authoritative
reference for which option combinations are expected to build.

Note that most bundle tests **generate** their inputs at build time: a `image-classifier -dump-profile` run
produces the calibration YAML, then `model-compiler`/`model-partition-tuner` emits the bundle sources. A
change to the importer, optimizer or a backend therefore shows up as a bundle build failure, not just a
unit-test failure.

## Conventions

- C++14, no compiler extensions, position-independent code. There is no `.clang-format` at the NEST-C root;
  follow the one in the submodule (`glow/.clang-format`, LLVM style) for code under `lib/`, `include/`, `tools/`.
- Documentation and design docs under `docs/nestc/` are partly in Korean; the code and comments are English.
- **Docs under `docs/`: follow [docs/doc_writing_rules.md](docs/doc_writing_rules.md)** (2026-11-30): tables within the text width, long cells on several lines (`<br>`), units only in the header, the configuration first, a `<style>` line for cell borders, perf tables with op/clk (MAC), real 1-image ms, fps, GOPS and float -> int8 accuracy; optimization docs start with the three goals.
- **Names** (2026-12-23): the whole technology (compiler, kernel library, runtime, driver, hardware) is **Vertune** (벌튠); **SAVTA** is the
  hardware NPU IP only (bitstream, RTL, LUT / BRAM / DSP); ETRI's original is EVTA. Use these in docs, figures and replies. New files (figures, docs, scripts) are named `savta_*`, not `evta_*`
  (2026-12-24). Existing code identifiers, file names, options and environment variables stay EVTA; older docs are changed when they are edited ([docs/doc_writing_rules.md](docs/doc_writing_rules.md) §5).
- Commits are DCO-signed in this project's upstream CI (`check-dco`, currently commented out in
  [.gitlab-ci.yml](.gitlab-ci.yml)) — use `git commit -s`.
