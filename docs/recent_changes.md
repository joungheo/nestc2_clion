# 최근 변경 (두 PC와 보드가 서로 알아야 할 것)

호스트 PC 두 대(`ubun`: user `ubuntu`, `ubuntu2`: user `jerry`)와 보드가 같은 저장소로 일한다. 소스는 git으로 합쳐지지만
빌드한 것(model-compiler, 실행 파일, bitstream)은 git에 없다. 그래서 **다른 쪽이 무엇을 해야 하는지**를 여기에 적는다.

**쓰는 법**
- `git pull` 한 뒤 이 파일의 맨 위부터 지난번에 본 줄까지 읽는다.
- push할 때, 다른 PC나 보드가 무엇을 해야 하는 변경이면 **맨 위에** 항목을 하나 더한다(같은 commit에 넣는다).
  - 해야 할 일이 없는 변경(문서만, 측정 기록만)은 적지 않아도 된다.
- 항목 형식: `### <날짜 시각> <PC> <commit> — <한 줄 요약>`, 그 아래에
  - **바뀐 것**: 파일과 내용 한두 줄
  - **다른 쪽이 할 일**: 아래 중 해당하는 것
    - `pull`만
    - `model-compiler 다시 빌드` (`lib/`, `include/`, `tools/`, `cmake/`가 바뀜; 보드 `Debug2_remote`, PC `nestc-build` 각각)
    - `bundle 다시 생성` (컴파일러 출력이 바뀜: 어느 Dir인지)
    - `실행 파일 다시 빌드` (`vtalib-zcu102-systolic/`, `vta/vtalib`, `vtabundles_xcmpl/` CMake가 바뀜: 어느 build dir인지)
    - `bitstream` (새 판: 보드 경로 `bit/<dir>/`, `/lib/firmware` 파일 이름, 짝이 되는 vtalib commit)
- 항목은 짧게 쓴다: 바뀐 것은 한 가지에 한 줄, 다른 쪽이 할 일, 자세한 문서의 절 링크. 측정표와 설명은 주제 문서에 둔다
  (Resnet50은 [resnet50_optimization.md](resnet50_optimization.md), 명령과 변수는 [evta_user_manual.md](evta_user_manual.md)).
- 이 파일은 날짜 순서 하나로 둔다(주제별로 나누지 않는다): `git pull` 뒤에 "지난번에 본 줄까지"만 읽으면 되기 때문이다.
- 오래된 항목은 지우지 않고 [recent_changes_archive.md](recent_changes_archive.md)로 옮긴다(기본 bitstream이 두세 번 바뀌어
  그 항목의 "할 일"이 더는 맞지 않을 때).
- 지금 빌드된 것이 어느 commit인지는 파일 자체에 적혀 있다(2026-11-24부터, [evta_user_manual.md](evta_user_manual.md) §4.4 "빌드 흔적"):
  bundle `.cpp`의 둘째 줄 `// model-compiler:`, 실행 파일의 `NESTC_BUILD` 문자열(`run_prof.sh`가 실행마다 찍는다).

---

### 2026-12-26 ubuntu2 — conv schedule을 기본 판 `_cr_fr`에서 다시 찾음 (모양 8개), vtalib-systolic conv + pool 판단식

- **바뀐 것**
  - `include/Backends/VTA/VTASchedules.h`: single 목록의 모양 8개(conv0 포함). Resnet50Tv 9.97 → 9.67 ms, 결과 byte는 그대로.
  - `vtalib-zcu102-systolic/lib/Bundle/VTABundle.cpp` `convolution_wo_tr_pool`: `EVTA_SCHED`를 판단 앞에서 적용, pool을 STORE가 하는 판이면 pool 결과 칸을 세지 않음.
  - `vtabundles_xcmpl/gen_calib_bundle.sh`: `NORC=1`(`-vta-res-round-comp` 없이, TvResnet101 / 152 bundle용). `vtabundles_xcmpl/trace_runs.py` 새로.
- **다른 쪽이 할 일**
  - `model-compiler 다시 빌드`, `bundle 다시 생성`(Resnet50TvTest, Resnet18Test, Resnet50Test, TfResnet101Test, TfResnet152Test, TvResnet101Test, TvResnet152Test), `실행 파일 다시 빌드`(`build_pcsys`, `build_pcsysQ8`).
  - **bundle과 실행 파일을 함께 바꾼다.** 새 bundle(conv0 thread 2)을 그 전의 vtalib으로 빌드하면 conv0과 max pool이 따로 돌아 결과는 같고 느리다(Resnet50Tv 11.12 ms).
  - 보드(`hw/<Dir>/`)에는 새 실행 파일과 `.cpp`를 넣어 뒀다. 앞 단계의 것은 이름 끝 `S0`(예전 값), `S1`(모양 7개까지)이다. `*Eval_pcsys*`, `_pcsysWC`, multi4는 예전 값 그대로다.
- **자세히**: [savta_performance_analysis.md](savta_performance_analysis.md) §6 (명령은 §6.9).





### 2026-12-21 23:20 ubuntu2 — Resnet18Test의 scale 방식 변경: 실행 파일을 다시 빌드해야 한다 (ImageNet val 69.96 -> 70.43 %)
- **바뀐 것**: `gen_calib_bundle.sh Resnet18Test`의 기본이 KL + `-quantization-pow2-mse=2` + `-vta-res-round-comp`가 됐다(profile `..._calib_n200_b2048.yaml`). bundle `.cpp`의 shift 값이 바뀐다. 보드와 ubuntu2의 `hw/Resnet18Test/`는 새 `_pcsys` / `_pcsysWC` 실행 파일 + 새 weight이고, 그 전 실행 파일 전부와 그 weight는 `hw/Resnet18Test/old_cfg/`에 있다. [evta_accuracy.md](evta_accuracy.md) §11.0.
- **다른 쪽이 할 일**: `Resnet18Test` bundle을 다시 만들고(§11.0의 명령, AdaRound 모델 파일 포함) 실행 파일을 다시 빌드한다. 그 전 `.cpp`로 빌드한 실행 파일을 새 weight 파일과 같이 쓰면 오류 없이 틀린 결과가 나온다. 그 전 bundle이 필요하면 `OLDCFG=1`.

### 2026-12-21 20:30 ubuntu2 — ResNet50 / 101 / 152, Resnet18의 weight를 AdaRound로 (ImageNet val 75.93 / 76.16 / 76.46 / 69.96 %)
- **바뀐 것**: `imagenet_eval/adaround.py`(GPU; torchvision / TF-slim / MXNet 구조; 입력 / 평균 pool / fc의 int8도 흉내)가 weight의 올림 / 내림을 층 출력 오차로 정한 모델 파일(git 밖: `Debug2_remote/vta/bundles/<Dir>/resnet50_ada.onnx`, Resnet18은 `Resnet18Test/ada/mxnet_exported_resnet18.onnx`)을 만들고, `gen_calib_bundle.sh`가 `ONNX=<file>`로 그것을 받는다. weight 파일만 바뀐다(실행 파일, 시간 같음). 그 전 75.56 / 75.02 / 75.01 / 68.71 %. `Resnet18Test`는 `-vta-res-round-comp`도 켠 bundle이다. [evta_accuracy.md](evta_accuracy.md) §11, 코드 리뷰 [evta_accuracy_code_review.md](evta_accuracy_code_review.md).
- **다른 쪽이 할 일**: `Resnet50TvTest` / `TfResnet101Test` / `TfResnet152Test` / `Resnet18Test` bundle을 다시 만들 때 §11의 명령으로 AdaRound 모델 파일을 먼저 만든다(없이 만들면 오류 없이 그 전 정확도의 bundle이 된다). 보드의 `hw/<Dir>/*.weights.bin`은 새 것으로 바꿔 두었다. torch는 GPU 판을 쓴다(`~/.venvs/torchgpu`).

### 2026-12-20 23:40 ubuntu2 — residual 덧셈 반올림 보정 `-vta-res-round-comp`: ResNet50 / 101 / 152 정확도 +0.3 – 0.8 %p
- **바뀐 것**: `VTASave.cpp` `convRoundHalf`에 model-compiler 옵션 `-vta-res-round-comp`(기본 꺼짐)를 넣었고, `gen_calib_bundle.sh`가 `Resnet50TvTest`(tvzoo 모델 포함)에 넣는다. bias 값만 바뀐다(시간 같음). ImageNet val: ResNet50 75.29 → 75.56, ResNet101 74.19 → 75.02, ResNet152 74.35 → 75.01 %. [evta_accuracy.md](evta_accuracy.md) §9.
- **다른 쪽이 할 일**: model-compiler를 다시 빌드하고 `Resnet50TvTest`, `TfResnet101Test`, `TfResnet152Test` bundle을 다시 만든다(§9.3). 보드의 `hw/` 세 Dir은 새 `resnet50.weights.bin`으로 바꿔 두었다(Resnet50Tv는 실행 파일이 그대로, weight만 다름). multi4 bundle(`MultiEVTAResnet50TvTest`)은 그대로다.

### 2026-12-20 19:30 ubuntu2 — TfResnet152Test의 calibration 목록이 바뀜 (정확도 52 → 74 %)
- **바뀐 것**: TF-slim ResNet152의 int8 정확도가 52.16 %였다(ImageNet val 50,000장). calibration 그림 15장에서 block3의 값이 튀는 것이 원인이라, 그 그림을 뺀 목록 `vtabundles_xcmpl/imagenet_eval/calib_imagenetv2_200_tf152.txt`(185장)로 bundle을 다시 만들었다: 74.35 %, 26.31 ms. 새 스크립트 `imagenet_eval/calib_trim.py`, `layer_cmp.py`, `prep_imagenet_val.py vgg`. [evta_model_zoo.md](evta_model_zoo.md) §6.
- **다른 쪽이 할 일**: `TfResnet152Test` bundle을 쓰면 다시 만든다(§6.3의 `gen_tvzoo_bundle.sh gen TfResnet152Test <그 목록>`, collect, 빌드). 보드의 `hw/TfResnet152Test/`는 새 실행 파일(`_pcsysQ8`)과 weight로 바꿔 두었다. `TfResnet101Test`와 다른 Dir은 그대로다.

### 2026-12-19 ubuntu2 — `_wc512_tcf_cr_fr`의 `.bin`을 같은 이름의 다른 배치로 바꿈(md5 `41d7fc3a`), 배치 / 분석 / 보드 비교 스크립트
- **바뀐 것:**
  - 보드 `/lib/firmware`와 보관 dir의 `..._wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`이 placer `EarlyBlockPlacement` 배치(md5 `41d7fc3a`, EVTA 클럭 여유 +0.049 ns, LUT 47,731)다. 오전의 파일(md5 `9c2bfc1f`, `ExtraTimingOpt` 배치, 여유 +0.009 ns)과 소스 / 출력 byte / 시간이 같다.
  - 새 스크립트: `vta-hw-zcu102-systolic/hardware/xilinx/scripts/place_variants.sh`(placer directive 여럿을 동시에), `timing_paths.tcl`(여유 분포와 가장 긴 경로), `write_bit.tcl`, `incr_impl.tcl`의 인자 둘(고정할 cell 패턴, 엄격한 목표), `vtabundles_xcmpl/hwtest/bit_compare.sh`(보드에서 두 bitstream을 15개 모델로 비교).
  - 보드 `/lib/firmware`의 398 MHz `_cr` 시험판 `.bin`은 지웠다.
- **다른 쪽이 할 일:** `pull`만. 이 `.bin`을 따로 복사해 둔 곳이 있으면 md5를 본다(`41d7fc3a`가 지금 것).
- 자세히: [evta_resource_shrink.md](evta_resource_shrink.md) §10.7, §11, 코드 리뷰 [evta_resource_shrink_code_review.md](evta_resource_shrink_code_review.md).

### 2026-12-19 ubuntu2 — single 기본 판을 `_wc512_tcf_cr_fr`로(`CRTL=1 FRTL=1`: compute와 fetch를 RTL로): LUT 59,354 → 47,856, 실행 파일 그대로
- **바뀐 것:**
  - 하드웨어(`vta-hw-zcu102-systolic`): `make ... CRTL=1`은 HLS compute 대신 `rtl/compute_rtl.v` + `alu_lane.v`를, `FRTL=1`은 HLS fetch 대신 `rtl/fetch_rtl.v`를 넣는다(`vivado.tcl`, `Makefile`). 둘 다 `THINC`가 필요하다. `CRTL=1 FRTL=1 DMA=2`이면 HLS 단계 없이 빌드된다. 두 옵션이 0(기본)인 회로는 전과 같다.
  - 결과: 클럭 403.07 / 579.4 MHz 그대로, 15개 모델의 conv 출력이 `_tcf`와 같고 시간은 0.3 – 4 % 짧다. BRAM36 243 → 225.5.
- **single `SYS_BIN` 기본이 `_wc512_tcf_cr_fr`로 바뀌었다**(`run_all.sh`, `collect_hw_bundles.py`). 보드 `/lib/firmware`에 `.bin`이 있다.
- **다른 쪽이 할 일:** `pull`만. vtalib과 실행 파일은 바뀌지 않았다(`_wc512`용으로 빌드한 것이 그대로 돈다).
- 자세히: [evta_resource_shrink.md](evta_resource_shrink.md) §10(RTL compute), §10.6 – 10.7(타이밍), §11(RTL fetch, 결과표).

### 2026-12-18 ubuntu2 — single 기본 판을 `_wc512_tcf`로(`THINC=2`: SmartConnect 대신 얇은 연결): LUT 69,535 → 59,354, 실행 파일 그대로
- **바뀐 것:**
  - 하드웨어(`vta-hw-zcu102-systolic`): `make ... THINC=1|2`는 데이터 경로의 SmartConnect 둘을 `rtl/axi_thin.v`(읽기 master 넷을 읽기 채널 하나로)와 `axi_clock_converter` 둘로 바꾼다. `2`는 포트마다 512 beat 읽기 FIFO를 더한다(`vivado.tcl`, `Makefile`). `THINC=0`(기본)의 회로는 전과 같다.
  - `rtl/load_dma.v`: writer의 줄 끝 / 명령 끝 비교에서 덧셈을 뺐다(`w_x1`, `w_row1`). 동작은 같고 모든 RTL DMA 판에 든다.
  - 결과: 클럭 403.07 / 579.4 MHz 그대로, 아홉 모델의 시간이 `_wc512`와 ±0.2 % 안, 일곱 모델 conv 출력이 같다. BRAM36 239 → 243.
- **single `SYS_BIN` 기본이 `_wc512_tcf`로 바뀌었다**(`run_all.sh`, `collect_hw_bundles.py`). 보드 `/lib/firmware`에 `.bin`이 있다.
- **다른 쪽이 할 일:** 없다. `_wc512`용으로 다시 빌드한 실행 파일(vtalib-systolic 12-18 이후)이 그대로 돈다. 아직 다시 빌드하지 않은 실행 파일은 아래 항목대로 빌드한다.
- 자세히: [evta_resource_shrink.md](evta_resource_shrink.md) §7(얇은 연결, 속도 손실의 까닭, FIFO), §8(compute의 LUT 구성).

### 2026-12-18 ubuntu2 — single 기본 판을 weight 버퍼 512 entry 판 `_wc512`로(`WCUT=1`): BRAM 303 → 239, 실행 파일 다시 빌드
- **바뀐 것:**
  - 하드웨어(`vta-hw-zcu102-systolic`): `make ... WCUT=1`은 weight BRAM 깊이를 절반으로 한다(`gen_load_dma_bd.py`, `gen_gemm_2clk_bd.py`의 wrapper가 entry 주소 bit 9를 뺌, `vivado.tcl`, `Makefile`). 명령어 형식과 HLS IP는 그대로다. `WCUT=0`(기본)의 회로는 전과 같다.
  - vtalib-systolic: `evtaWgtCap()`이 bitstream 이름의 `_wc<N>`을 읽는다. EVTA fc와 예전 conv 함수 셋이 그 값을 따른다. 시뮬레이터에 `EVTA_SIM_WGT_CUT=1`, 검증 스크립트 `tests/run_wcut_sim.sh`.
  - 결과: 클럭 403.07 / 579.4 MHz 그대로, Resnet50Tv 9.88 → 10.08 ms(DPU S의 124 %), 일곱 모델 conv 출력이 `_st03j`와 같다.
- **single `SYS_BIN` 기본이 `_wc512`로 바뀌었다**(`run_all.sh`, `collect_hw_bundles.py`). 가장 빠른 판은 `BIN=..._st03j_sr_sp_403mhz_...`로 준다.
- **다른 쪽이 할 일:** single의 systolic 실행 파일(`_sys*`, `_pcsys*`)을 **모두 다시 빌드**한다. 그 전 실행 파일은 `_wc512`에서 오류 없이 틀린 결과를 내므로 `run_prof.sh`가 돌리지 않는다("built with a vtalib older than the _wc bitstreams"). ubuntu2의 `build_pcsys`, `build_pcsysQ8`은 다시 빌드해 보드에 올렸다. 보드의 `build_sys*`와 ubun의 빌드는 아직이다.
- 자세히: [evta_resource_shrink.md](evta_resource_shrink.md) §6.

### 2026-12-18 ubuntu2 — 다른 모델(ResNet101 / 152, Inception v1, SqueezeNet)을 EVTA 1개에서: 컴파일러 규칙 다섯 개, vtalib `maxpool_evta2`
- **바뀐 것:**
  - 컴파일러(`VTASave.cpp`, `VTA.cpp`, `GraphOptimizer.cpp`): residual 합치기 조건, shortcut max pool 옮기기, 채널 concat을 EVTA layout으로, 네 방향 pad가 다른 max pool을 EVTA로, 16의 배수가 아닌 출력 채널 채우기. `-sink-relu-below-concat`의 기본이 꺼짐으로 바뀌었다.
  - vtalib 두 벌: `maxpool_evta2`(pad 넷). vtalib-systolic: `EVTA_WGT_CAP`(weight 버퍼를 일부만 쓰는 시험용).
  - 새 Dir `vta/bundles/{Tv,Tf}*Test` 10개, `vtabundles_xcmpl/export_tv_model.py`, `export_tfslim_model.py`, `gen_tvzoo_bundle.sh`; `gen_calib_bundle.sh`에 `SIZE=`.
  - 결과: TF-slim ResNet101 18.63 ms(DPU S의 114 %), ResNet152 26.17 ms(119 %). 기존 Resnet50Tv / MobileNetV2Tf bundle은 다시 만들어도 같다.
- **다른 쪽이 할 일:** `git pull` + `git submodule update vta/vtalib`. `model-compiler`와 `image-classifier` 다시 빌드. 실행 파일 다시 빌드(새 bundle은 `maxpool_evta2`를 부른다). concat이 있는 모델은 profile도 다시 만든다(relu 옵션의 기본이 바뀜).
- 자세히: [evta_model_zoo.md](evta_model_zoo.md), 자원 비교와 weight 버퍼 시험은 [evta_resource_shrink.md](evta_resource_shrink.md), 옵션은 [evta_user_manual.md](evta_user_manual.md).

### 2026-12-17 ubuntu2 — 가장 빠른 single 판을 기록(tag `hw-single-best-st03j-261217`)
- **바뀐 것:** 지금의 single 기본 판(`_st03j` 403 / 580 MHz, Resnet50Tv 9.88 ms = DPU S의 127 %)을 자원을 줄이기 전의 성능 기준으로 묶어 두었다: git tag, 보드 보관 dir(`k_incr.dcp` 포함), 실행 파일 세트 `exe_261217_best_st03j`.
- **다른 쪽이 할 일:** `git fetch --tags`. 이 판의 bitstream / 보관 dir / 실행 파일 세트는 지우지 않는다.
- **자세히:** [evta_hw_versions.md](evta_hw_versions.md) §3.1

### 2026-12-17 ubuntu2 — 공통 main의 기본 입력이 uint8
- **바뀐 것:** 공통 main 15개: `INPUT_UINT8`을 주지 않아도 uint8 입력(화소 → int8 변환이 재는 시간에 듦, DPU 벤치마크와 같은 범위)이다. Resnet50Tv 기본 9.88 ms(전의 기본 9.74). 출력은 같다.
- **다른 쪽이 할 일:** 실행 파일을 다시 빌드하면 기본 값이 0.3–1.4 % 느리게 나온다(변환 시간이 든 것). 전의 값과 비교하려면 `INPUT_UINT8=0`(미리 만든 `.i8`)으로 잰다. `INPUT_INT8=0|1`, `INPUT_PIPELINE`, `EVAL_LIST`를 주면 전과 같다.
- **자세히:** [evta_dpu_compare.md](evta_dpu_compare.md) §6.13

### 2026-12-16 저녁 ubuntu2 — uint8 입력(`INPUT_UINT8=1`): DPU와 같은 범위로 재기
- **바뀐 것:** vtalib-systolic `VTAInputU8Table` / `VTASetInputU8` / `preprocess_conv0pack_rows_u8`(uint8 화소를 3 × 256 표로 int8로 바꾸며 conv0 입력을 묶음), 공통 main 15개에 `INPUT_UINT8=1`. 기본 동작(미리 만든 int8 입력)은 그대로다. Resnet50Tv 9.74(int8) / 9.88(uint8) / 10.54(float) ms, 출력 byte 같음. DPU S와의 비교는 uint8 값(127 %)으로 한다.
- **다른 쪽이 할 일:** `INPUT_UINT8`을 쓰려면 실행 파일을 다시 빌드한다(`collect_hw_bundles.py`로 `hw/<Dir>/multi_threads_main.cpp`도 새로). 보드에는 `_pcsysU8` 셋(Resnet50Tv, Resnet18, MobileNetV2Tf)이 있다.
- **자세히:** [evta_dpu_compare.md](evta_dpu_compare.md) §6.13, §7

### 2026-12-16 오후 ubuntu2 — single 기본 bitstream을 mux판 `_st03j`로(HP 포트 3 → 2, LUT −596, 403 / 580 MHz 그대로)
- **바뀐 것:** `STALT=2`: store가 load의 SmartConnect 입력을 같이 쓴다(`store_dma_altx` + `sda_rjoin`, `store_dma_altj_bd`). `run_all.sh` / `collect_hw_bundles.py`의 single `SYS_BIN` = `..._opg_bf_dma2_w2i_st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`. 출력은 `_sp`와 같고 Resnet50Tv 9.78 → 9.73, MobileNetV2Tf 4.55 → 4.44 ms([resnet50_optimization.md](resnet50_optimization.md) §5.34–5.36, 그림 `docs/figs/r50_hw_*.svg`).
- **다른 쪽이 할 일:** `bitstream`: 보드 `/lib/firmware`에 이미 있다(보관 `bit/evta_single_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_k2_bn_o2pkh_grqa_403MHz_g580_261216/`). 짝이 되는 vtalib은 `dd68f77` 이후다(HP0의 쓰기 QoS 0). 그 전 실행 파일은 그대로 돌고 `EVTA_AFI_WQOS=0,0,7,0`을 주면 시간도 같다. bundle과 컴파일러는 그대로. `_sp` 판은 `BIN=..._st1_sr_sp_403mhz_...`로 쓴다.

### 2026-12-16 ubuntu2 — run 끝 STORE 겹치기를 out page와 상관없는 규칙으로(`EVTA_RUN_TAIL_ANY`, `EVTA_RUN_TAIL_PRE`, vtalib 기본)
- **바뀐 것:** vtalib-systolic `conv_kernel`: 어느 conv run이든 끝 STORE를 넘기고, 다음 run은 weight / bias LOAD를 그 STORE와 겹친다(reset / GEMM / 입력 LOAD는 STORE 뒤; 다른 out page면 reset까지). 결과는 같고 MobileNetV2Tf 4.650 → 4.614 ms, Resnet은 그대로([resnet50_optimization.md](resnet50_optimization.md) §5.31).
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir). bundle과 bitstream은 그대로.

### 2026-12-15 저녁 ubuntu2 — conv0 입력 미리 묶기(`EVTA_INPUT_PRE`), 0인 탭 건너뛰기(`EVTA_TAP_SKIP`), fc 짝 step(`EVTA_FC_PAIR`), 이 파일 정리
- **바뀐 것**(모두 vtalib-systolic 기본, bitstream과 bundle은 그대로, 결과 같음. Resnet50Tv 10.09 → 9.84 ms):
  - 다음 장의 conv0 입력을 앞 장의 끝과 겹쳐 묶는다. 공통 main이 `VTAInputNextReady(1)`을 부른다([resnet50_optimization.md](resnet50_optimization.md) §5.28).
  - conv0에서 weight가 모두 0인 kernel 줄의 GEMM step을 뺀다(§5.29).
  - EVTA fc를 32 × 32 GEMM의 짝 step으로 돌린다(§5.30).
  - 컴파일러 옵션 `-vta-conv0-rows=<R>`(기본 0, 쓰지 않음: 더 느림, §5.29). 기본 bundle은 byte까지 같다.
  - 이 파일: 2026-12-10까지의 항목을 [recent_changes_archive.md](recent_changes_archive.md)로 옮겼다. 새 항목은 짧게 쓴다(맨 위 규칙).
- **다른 쪽이 할 일:**
  - 실행 파일을 다시 빌드한다(vtalib-systolic과 `multi_threads_main.cpp`가 바뀜). `hw*/<Dir>/multi_threads_main.cpp`는 `collect_hw_bundles.py`로 다시 가져온다.
  - model-compiler는 `-vta-conv0-rows`를 쓸 때만 다시 빌드한다. bundle은 다시 만들지 않아도 된다.
- 끄는 변수와 검사는 [evta_user_manual.md](evta_user_manual.md)의 런타임 변수 표, 코드와 위험은 [evta_overlap_code_review.md](evta_overlap_code_review.md) §17–19.

### 2026-12-15 ubuntu2 — run 끝 STORE를 다음 run과 겹치기(`EVTA_RUN_TAIL`, vtalib 기본), STORE 포트의 쓰기 QoS 0(vtalib 기본), STORE lane 둘 `_s2`(기본 판 아님), 배치 스크립트의 불량 행 금지
- **바뀐 것:**
  - vtalib-systolic `cmd_queue.h` / `VTABundle.cpp`: run이 마지막 STORE를 기다리지 않고 끝나고 다음 run의 thread 0 weight / bias LOAD와 reset이 그 STORE와 겹친다(`EVTA_RUN_TAIL`, 기본 1, chain이 켜진 EVTA 1개 판). bitstream과 bundle은 그대로, 결과 같음, Resnet50Tv 10.32 → 10.09 ms([resnet50_optimization.md](resnet50_optimization.md) §5.27). 보드에는 새 실행 파일을 `_pcsysT`로 넣어 두었다(여섯 모델과 Eval 셋; `_pcsysO`는 그 전 것).
  - vtalib-systolic `pynq_driver.cc` `SetAfiQos`: EVTA 1개인 판에서 HP1 / HP3의 쓰기 QoS를 0으로 쓴다(`EVTA_AFI_WQOS`). bitstream과 bundle은 그대로, Resnet50Tv 10.45 → 10.32 ms([resnet50_optimization.md](resnet50_optimization.md) §5.25).
  - RTL `store_dma2.v`(Makefile `ST2=1`, `_s2`), vtalib `EVTA_STORE2`: STORE lane 둘. 같은 클럭에서 1.0–4.4 % 빠르지만 클럭이 378 / 544 MHz까지만 맞아 single `SYS_BIN`은 `_sp` 그대로다(§5.26). `store_dma.v`의 token 비교 수정은 `ST2=0`인 다음 빌드부터 들어간다.
  - `scripts/incr_impl.tcl`, `impl_var.tcl`: 불량 행 Y219부터 위의 site 금지, 끝에 `CHK Y219 cells / nets`. incremental 배치가 pblock을 넘겨 셀을 놓는 것을 막는다.
  - `hwtest/drambench.cpp`: 종류 `p` / `q`, `DRAMBENCH_CHK=1`.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir; 전 실행 파일도 맞게 돌고 쓰기 QoS만 7로 남는다). 보드의 `_pcsysO`는 Resnet50Tv, Resnet18, MobileNetV2Tf 셋만 새로 넣었다. 보드에서 `hwtest/drambench`를 쓰려면 다시 빌드한다(`run_drambench.sh`가 한다). incremental로 bitstream을 만들 때는 `CHK Y219` 줄이 0 / 0인지 본다.

### 2026-12-13 밤 ubuntu2 — single 기본 판 `_sp`(max pool을 STORE에서, 403 / 580 MHz)
- **바뀐 것:** RTL `store_dma.v` `POOL`(Makefile `SPOOL=1`, `_sp`): STORE가 conv tile을 읽어 3 × 3 / 2, 2 × 2 / 2 max pool. vtalib-systolic `VTASetStorePool`, `evtaStorePool`(`EVTA_STORE_POOL`, 판 이름 `_sp_`이면 1): conv + pool의 ALU 패스 없음. single `SYS_BIN`(`run_all.sh`, `collect_hw_bundles.py`) = `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st1_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`(`_bf` 392 판에서 incremental 배치, 403.1 / 579.4 MHz; archive `bit/evta_single_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st1_sr_sp_k2_bn_o2pkh_grqa_403MHz_g580_261213/`). 출력 byte 같음, Resnet50Tv 11.11 → 10.45 ms([resnet50_optimization.md](resnet50_optimization.md) §5.22).
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir; c7d8cbf 이전 실행 파일은 `_sp` 판에서도 ALU pool로 맞게 돈다). 보드의 `_pcsysO` 7개 모델, Eval 3개, Resnet50Tv `_pcsystimed`는 이미 새로 넣음. `bitstream`: 위 판(보드 `/lib/firmware`에 있음).

### 2026-12-12 밤 ubuntu2 — single 기본 판 `_opg_bf`(392 MHz), weight를 GEMM과 겹쳐 받기(`EVTA_WGT_PP`, 기본 1)
- **바뀐 것:** single `SYS_BIN`(`run_all.sh`, `collect_hw_bundles.py`) = `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st1_sr_392mhz_g564_bn_k2_o2pkh_grqa_rq.bin`(bias를 첫 GEMM에, 392.5 / 564.3 MHz; archive `bit/evta_single_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_392MHz_g564_261212/`). RTL은 앞 commit 그대로(`tag_ra` 포함). vtalib-systolic `conv_kernel` `wgtAlt`(`EVTA_WGT_PP`, `EVTA_WGT_PP_Q`), `tests/k2_conv_test.cc`에 Resnet50 1×1 꼴 넷. 출력은 그대로(7개 모델 dump, 300장 hash). Resnet50Tv 11.76 → 11.10 ms. 문서 [resnet50_optimization.md](resnet50_optimization.md) §5.18–5.19.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir). 보드의 `_pcsysO` 7개 모델, Eval 3개, Resnet50Tv `_pcsystimed`는 이미 새로 넣음. `bitstream`: 위 판(보드 `/lib/firmware`에 있음).

### 2026-12-12 저녁 ubuntu2 — single 기본 판을 396 MHz `_opg`로, bias를 첫 GEMM에(`BFOLD=1`, `_bf`, 시험 중)
- **바뀐 것:** single `SYS_BIN`(`run_all.sh`, `collect_hw_bundles.py`) = `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin`(같은 netlist를 배치 지시어 `AltSpreadLogic_high`로, 396.2 / 569.5 MHz; archive `bit/evta_single_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_396MHz_g569_261212/`). 출력은 그대로(7개 모델 dump, 300장 hash), Resnet50Tv 12.13 → 11.76 ms. bias 합치기: ISA `bias_add` / `bias_base`, HLS `VTA_BFOLD`, RTL `sa_uexp` / `sa_ctrl` / `gemm_sa` / `sa_rmw` / `gemm_2clka`(BF / NR / RAI, 기본 0이라 다른 판은 그대로), Makefile `BFOLD=1`, vtalib `VTASetBiasAdd` / `EVTA_BIAS_FOLD`(`_bf_` 판에서만), 시간 측정용 `EVTA_TIME_NO_BRESET`. `_bf` 판은 아직 timing이 맞지 않아 없음. 문서 [resnet50_optimization.md](resnet50_optimization.md) §5.17–5.18.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir). 보드의 `_pcsysO` 7개 모델, Eval 3개, Resnet50Tv `_pcsystimed`는 이미 새로 넣음. `bitstream`: 위 판(보드 `/lib/firmware`에 있음).

### 2026-12-12 낮 ubuntu2 — out 버퍼 두 page(`OPG=1`, `_opg` 판, `EVTA_OUT_PAGE`)
- **바뀐 것:** ISA `VTAGemInsn.out_page`(pad 비트, hw_spec.h 세 벌). HLS `vta.cc` / `vta.h`(`VTA_OPG`), RTL `sa_uexp` / `sa_ctrl` / `gemm_sa` / `sa_rmw` / `gemm_2clka` / `gen_gemm_2clk_bd.py`(+ 다시 만든 `gemm_2clk_bd.v`), Makefile `OPG=1`, `hls.tcl`, `vivado.tcl`, tb `run_g2sys.sh` `OPG=1`. vtalib-systolic `VTASetOutPage`(보드 / 시뮬레이터 queue, 시뮬레이터 out 두 page), `conv_kernel` `evtaOutPage`. `utils/hwver/bit_readme.py`에 `_opg`. 출력은 그대로(7개 모델 dump, 300장 hash). 새 판에서 Resnet50Tv 12.13 ms(`_sr` 판 12.27). 문서 [resnet50_optimization.md](resnet50_optimization.md) §5.17.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir; 이름에 `_opg`가 없는 판에서는 동작이 같음). 보드의 `_pcsysO` 7개 모델, Eval 3개, Resnet50Tv `_pcsystimed`는 이미 새로 넣음. `bitstream`: `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_378mhz_g544_bn_k2_o2pkh_grqa_rq.bin`, archive `bit/evta_single_amul_dw_rqa_2clka9_opg_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_378MHz_g544_261212/`(single `SYS_BIN`도 이 판으로: `run_all.sh`, `collect_hw_bundles.py`).

### 2026-12-12 아침 ubuntu2 — STORE ping-pong(`EVTA_ST_PP`, 기본 1)
- **바뀐 것:** vtalib-systolic `VTABundle.cpp` `conv_kernel`(`accBase`: 각 thread의 acc 몫을 반으로 나눠 group이 번갈아 씀, store token을 두 group 뒤에 받음 `gAhead.st`; nF 고르기를 `baseNF` / `adjNF`로 묶음). 시간만 재는 `EVTA_TIME_STORE_NOWAIT` / `EVTA_TIME_INP2_ANY`도 같이 들어감. 하드웨어는 그대로. 출력은 그대로(7개 모델 dump, 300장 hash). `_sr` 판 Resnet50Tv 13.49 → 12.27, Resnet50 13.46 → 12.21, MobileNetV2Tf 5.71 → 5.35 ms. `EVTA_ST_PP=0`이면 전처럼. 문서 [resnet50_optimization.md](resnet50_optimization.md) §5.15–5.16.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir; PC `build_pcsysO` 등). 보드의 7개 모델 `_pcsysO`, Eval 3개, Resnet50Tv `_pcsystimed`는 이미 새로 넣음.

### 2026-12-12 새벽 ubuntu2 — 입력 LOAD를 한 블록 더 앞서(`EVTA_INP2`, 기본 켬)
- **바뀐 것:** vtalib-systolic `VTABundle.cpp` `conv_kernel`(`inp2`: group reset 뒤 compute token 하나 더, 마지막 블록 뒤 LOAD 쪽이 거둠). 하드웨어는 그대로. 출력은 그대로(7개 모델 dump, 300장 hash). `_sr` 판 Resnet50Tv 14.24 → 13.48, MobileNetV2Tf 5.86 → 5.71 ms. `EVTA_INP2=0`이면 전처럼. 문서 [resnet50_optimization.md](resnet50_optimization.md) §5.14.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir; PC `build_pcsysO` 등). 보드의 `_pcsysO` / `_pcsystimed`(Resnet50Tv)는 이미 새로 넣음.

### 2026-12-11 밤 ubuntu2 — residual을 STORE에서 더하기(`STRES`, `_sr`), single 새 기본 판
- **바뀐 것:** RTL `store_dma.v`(`RES`: write burst마다 residual을 read 채널로 읽어 byte마다 shift / round / clip 뒤 씀), `store_dma_bd.v`(read 채널 연결), Makefile `STRES=1`, `vivado.tcl`. vtalib-systolic `VTASetStoreResidual` / `EVTA_STORE_RES`(`cmd_queue.h` STORE의 pad 비트와 relocation, `VTABundle.cpp` `storeRes`, 시뮬레이터). `run_all.sh` / `collect_hw_bundles.py`의 single `SYS_BIN`. 출력은 그대로(7개 모델 dump, 300장 hash). Resnet50Tv 15.06 → 14.24, Resnet18 6.39 → 5.25 ms. 문서 [resnet50_optimization.md](resnet50_optimization.md) §5.13.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir; PC `build_pcsysO` 등). `bitstream`: 보드 `bit/evta_single_amul_dw_rqa_2clka9_dma2_w2i_st1_sr_k2_bn_o2pkh_grqa_390MHz_g560_261211/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_dma2_w2i_st1_sr_390mhz_g560_bn_k2_o2pkh_grqa_rq.bin`(이미 넣음), 짝 vtalib은 이 commit 이후(그 전 vtalib은 이 판에서 gsi처럼 돈다).

### 2026-12-11 저녁 ubuntu2 — run을 이어 넣기(`EVTA_CHAIN`, EVTA 1개 판에서 기본 켬)
- **바뀐 것:** vtalib-systolic `cmd_queue.h`(`ChainFormat`: 기록하는 run에서 FINISH를 빼고 첫 LOAD가 run 자신의 token을 기다리게 함; `RunReplay`가 run을 기다리지 않고 이어 넣음; `WaitPending`이 FINISH 하나짜리 run으로 기다림), `pynq_driver.cc` / `driver.h`(`VTADeviceChainStart`, `VTADeviceChainFence`). 하드웨어는 그대로. 출력은 그대로(7개 모델 dump, 300장 출력 hash). gsi Resnet50Tv 15.15 → 15.04, MobileNetV2Tf 5.96 → 5.84 ms. `EVTA_CHAIN=0`이면 전처럼. 문서 [resnet50_optimization.md](resnet50_optimization.md) §5.12.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir; PC `build_pcsysO` 등).

### 2026-12-11 ubuntu2 — single 새 기본 gsi(GEMM rq into acc `_grqa` + store HP1 `_st1` + inp 두 포트 `_w2i`), conv + pool / residual 짝, async run
- **바뀐 것:**
  - 하드웨어(`vta-hw-zcu102-systolic`): `sa_rmw.v` / `gemm_sa.v` / `gemm_2clka.v` GRQA(GEMM rq round 3이 rq한 int8을 acc에도 씀, Makefile `GRQA=1`), `vivado.tcl` / `load_dma.v` STHP1(store가 HP1, `STHP1=1`)과 INP2P(inp LOAD를 HP0 / HP3에 번갈아, `INP2P=1`), tb 두 개.
  - vtalib-systolic: `EVTA_POOL_PAIR`(conv + pool의 K2 / O2 짝), `EVTA_RES_PAIR`(residual 짝), `EVTA_GEMM_RQA`(`_grqa` 판에서 1×1 conv requantize를 GEMM에서), `EVTA_ASYNC`(run을 기다리지 않고 다음 호출로, `cmd_queue.h` / `api.cc`), 참조 모델 / 시뮬레이터, `k2_conv_test`.
  - 컴파일러: `VTASchedules.h` Resnet conv0 pack 타일 1, 8, 28 → 1, 28, 28(multi4 목록은 그대로), `VTASave.cpp` pool 타일 크기 검사.
  - `collect_hw_bundles.py`가 있는 `run_all.sh`의 `SYS_BIN` 줄들을 그대로 둔다(전에는 틀의 옛 값 B로 되돌렸다). `bit_readme.py` 이름 조각 `st1`, `w2i`, `grqa`.
  - 출력은 그대로(7개 모델 dump 1,267개 같음). Resnet50Tv single THROUGHPUT 17.21 → 15.15 ms. 문서 [resnet50_optimization.md](resnet50_optimization.md) §5.10, 코드 리뷰 [evta_2b_rqa_code_review.md](evta_2b_rqa_code_review.md).
- **다른 쪽이 할 일:**
  - `model-compiler 다시 빌드`.
  - `bundle 다시 생성`: single `Resnet50TvTest`, `Resnet50Test`, `Resnet18Test`(conv0 schedule; `collect_hw_bundles.py`).
  - `실행 파일 다시 빌드`: vtalib-systolic을 쓰는 build dir(PC `build_pcsysO` 등).
  - `bitstream`: `bit/evta_single_amul_dw_rqa_2clka9_dma2_w2i_st1_k2_bn_o2pkh_grqa_396MHz_g569_261211/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_dma2_w2i_st1_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin`(395.6 / 568.8 MHz). **single `SYS_BIN` 기본을 이 판으로 바꿨다**(`hw/script/run_all.sh`). multi4는 그대로.

---

2026-12-10까지의 항목은 [recent_changes_archive.md](recent_changes_archive.md)로 옮겼다.
