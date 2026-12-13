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
- 오래된 항목은 지우지 않는다. 자세한 내용은 항목에서 다른 문서로 링크한다.
- 지금 빌드된 것이 어느 commit인지는 파일 자체에 적혀 있다(2026-11-24부터, [evta_user_manual.md](evta_user_manual.md) §4.4 "빌드 흔적"):
  bundle `.cpp`의 둘째 줄 `// model-compiler:`, 실행 파일의 `NESTC_BUILD` 문자열(`run_prof.sh`가 실행마다 찍는다).

---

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

### 2026-12-10 오전 ubuntu2 — ALU가 rq 결과를 acc에도(`rq_acc`, 판 `_rqa`), single / multi4 새 bitstream
- **바뀐 것:** ISA `VTAAluInsn.rq_acc`(빈 bit 하나, `hw_spec.h` 4벌), HLS `vta.cc` `VTA_RQ_ACC`(Makefile `RQACC=1`, `hls.tcl`), vtalib-systolic `VTARequantAcc` / `evtaRqAcc`(`_rqa` 판에서 conv requantize를 ALU 명령 하나로, `EVTA_RQ_ACC=0|1`), 참조 모델 / 시뮬레이터, `bit_readme.py`의 `rqa`, `run_csim.sh RQACC=1`, `run_epi_test.sh` 두 방식 더함. multi4 Y219 흐름: `place_d.tcl` `VTA_INCR_REF`(incremental). 출력은 기본판과 같다. Resnet50Tv multi4 83.2 → 84.8 fps(693 GOPS), single 18.80 → 17.22 ms. 문서 [evta_alu_rqacc.md](evta_alu_rqacc.md).
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir; `_rqa`가 아닌 판에서는 전과 같다). `bitstream`: `bit/evta_single_amul_dw_rqa_2clka9_dma2_w2_k2_bn_o2pkh_398MHz_g572_261210/`, `bit/evta_multi4_amul_dw_rqa_2clka9_dma2_360MHz_g495_bn_hp282_261210/`(둘 다 `/lib/firmware`에 있음).
  - 12-10 낮: 같은 회로를 배치만 바꿔 HP 333 MHz로 맞춘 `bit/evta_multi4_amul_dw_rqa_2clka9_dma2_360MHz_g495_bn_hp333_261210/`(`/lib/firmware`에 있음)이 multi4 `SYS_BIN`이었다(Resnet50Tv 4개 86.4 fps = 706 GOPS).
  - 12-10 저녁: 그 배치 그대로 EVTA 350 / GEMM 525 MHz로 바꾼 `bit/evta_multi4_amul_dw_rqa_2clka9_dma2_350MHz_g525_bn_hp333_261210/`(`/lib/firmware`에 있음, `y219route/flow/retarget.tcl`)이 multi4 `SYS_BIN`이다(Resnet50Tv 89.2 fps = 729 GOPS). **`SYS_BIN` 기본을 이 두 판으로 바꿨다**(`hw/script/run_all.sh`, `hw_multievtax4/script/run_all.sh`).

### 2026-12-10 새벽 ubuntu2 — multi4 bundle만 쓰는 conv schedule 목록(`-vta-sched-multi`)
- **바뀐 것:** `VTASchedules.h` 끝에 multi-EVTA 목록(g2b에서 4개 동시로 찾은 Resnet50 모양 8개), `VTASave.cpp` 옵션 `-vta-sched-multi`(켜면 그 목록을 먼저 씀; bundle 머리 주석에 찍힘). `gen_multi4_bundles.sh`가 이 옵션을 넘기고(`SCHED_MULTI=0`이면 안 넘김), `MultiEVTAResnet50Test` 줄을 single처럼 200장 profile + `-vta-round-shift`로 고침. single bundle은 그대로. Resnet50Tv 4개 동시 81.9 → 83.4 fps, dump 같음([resnet50_optimization.md](resnet50_optimization.md) §6.3).
- **다른 쪽이 할 일:** `model-compiler 다시 빌드`. `bundle 다시 생성`: `gen_multi4_bundles.sh MultiEVTAResnet50TvTest MultiEVTAResnet50Test MultiEVTAResnet18Test` → `collect_hw_bundles.py --set multievtax4 <Dir>`(weights는 같고 conv 호출의 schedule만 바뀜). `실행 파일 다시 빌드`(multi4 build dir).

### 2026-12-09 밤 ubuntu2 — multi main: copy들이 각자 도는 것이 기본(`MULTI_FREE=1`)
- **바뀐 것:** `multi_threads_main.cpp`(공통본 15개)의 `MULTI_FREE` 기본값 0 → 1. 추론마다 barrier로 함께 출발하던 것을 하지 않는다(DPU multi thread 측정과 같음). `MULTI_FREE=0`이면 전처럼. 출력은 그대로. multi4 g2b 4개 동시: Resnet50Tv 80.6 → 81.6, VGG16 608 → 652 fps 등([evta_perf_latest.md](evta_perf_latest.md) §0, [resnet50_optimization.md](resnet50_optimization.md) §6.2). 12-09 전의 multi4 숫자는 barrier 값이다.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(multi4 build dir: 보드 `build_multievtax4_sys*`, PC의 `hw_multievtax4/<Dir>/multi_threads_main.cpp`는 `collect_hw_bundles.py --set multievtax4`로 다시 복사해야 바뀐다).

### 2026-12-09 밤 ubuntu2 — O2 reset / bias reset을 두 반쪽에 uop 하나로
- **바뀐 것:** vtalib-systolic `VTAUopPushResetO2`, `VTABundle.cpp` `reset_acc` / `bias_reset_acc`가 2b 판에서 O2 bit를 단 uop 하나로 두 acc 반쪽을 reset(`EVTA_O2_RESET=0`이면 전처럼 반쪽마다 uop 하나). 하드웨어는 그대로. 시뮬레이터에 bias reset(`VTAGemInsn.bias_reset`)과 O2 reset. 출력은 그대로(2b, d1 판 7개 모델 dump 같음). Resnet50Tv 21.79 → 21.28 ms. 문서 `evta_gemm_32x32.md` §7.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir; PC `build_pcsysO`는 이 commit의 판).

### 2026-12-09 저녁 ubuntu2 — depthwise 채널 블록 둘을 한 step에(DW2), 시험판 bitstream
- **바뀐 것:** systolic RTL `gemm_sa` `DW2`(두 번째 창 장치), `sa_ctrl` `tag_op_e` / `tag_op_e3`, Makefile `DW2=1`(`_dw2`), `vivado.tcl`, tb `DWP`. vtalib-systolic `VTAUopPushDwO2`, `conv_kernel`의 depthwise 블록 짝(홀수 블록, 짝이 없을 때만 thread 1개; `EVTA_DW2`, `EVTA_DW2_VT1`, `EVTA_DW2_LOG`), 시뮬레이터 DW2. `_dw2`가 없는 판에서는 전과 같다. 문서 `evta_gemm_32x32.md` §6.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir). `bitstream`: 시험판 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_o2pkh_dw2_373MHz_g537_261209/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clka9_dma2_w2_373mhz_g537_bn_k2_o2pkh_dw2_rq.bin`(373 / 537 MHz; `SYS_BIN`은 2b 그대로).

### 2026-12-09 ubuntu2 — vtalib O2: 두 반쪽을 명령 하나로, 커널 수 2배
- **바뀐 것:** vtalib-systolic `VTABundle.cpp`: 2b 판에서 reset / bias reset / 잔차 GEMM / ALU를 두 acc 반쪽에 명령 하나로(`HalfSpec`, `EVTA_O2_MERGE`), O2에서 thread의 커널 수를 반쪽 용량의 2배까지(`EVTA_O2_NF2`). 출력은 그대로(7개 모델 dump 같음). Resnet50Tv 22.84 → 21.82 ms. 문서 `evta_gemm_32x32.md` §5(run 시간 분해 포함), 모델 문서의 2b 값.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir; PC `build_pcsysO`는 이 commit의 판).

### 2026-12-08 밤 ubuntu2 — single `SYS_BIN`을 32 × 32 GEMM 2b 403 / 580(`_o2pkh`)으로
- **바뀐 것:**
  - systolic RTL: `load_dma` `WCLIP`(weight −128 → −127, `PK=1`일 때), `sa_rmw` `OREG`, `sa_ctrl` 다음 cycle tready 레지스터, BD out 쓰기 레지스터(O2에서만). Makefile 이름 `_o2pkh`.
  - vtalib-systolic: `_o2pkh`에서는 소프트웨어 weight clip 없음; `wclipBuf` 8 byte 단위, 상수 weight buffer 전체 clip(`VTAMarkWgtClipped`).
  - `run_all.sh` single `SYS_BIN` = `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_o2pkh_rq.bin`. 태그 `hw-single-o2pkh-261208`.
  - 보드 `/lib/firmware`에서 2b 시험판 셋(`..._348mhz_g501_bn_k2_o2pk_rq.bin`, `..._364mhz_g523_bn_k2_o2pk_rq.bin`, `..._396mhz_g570_bn_k2_o2pkh_rq.bin`)을 지웠다(364 판은 `bit/` 보관 dir에 남음).
- **다른 쪽이 할 일:**
  - `실행 파일 다시 빌드`: vtalib-systolic을 쓰는 모든 build dir. 이 commit 전의 vtalib으로 새 `SYS_BIN`을 쓰면 O2가 꺼진 채 돈다(출력은 맞음, 느림; `_o2` 판정은 12-08 commit부터).
  - `bitstream`: 보드 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_o2pkh_403MHz_g580_261208/`, `/lib/firmware`에 같은 이름.

### 2026-12-08 ubuntu2 — 32 × 32 GEMM 2b(`O2=1 PK=1`, 364 / 523 MHz), vtalib O2 / weight clip
- **바뀐 것:**
  - systolic RTL: `sa_ctrl` / `gemm_sa` / `sa_uexp` / `gemm_2clka` / `gen_gemm_2clk_bd.py` 파라미터 `O2`, `PK`(기본 0은 그대로), `sa_array_pk` `SPLIT`; Makefile `O2=1 PK=1`(`_o2pk`), `vivado.tcl`(acc / out을 RTL 안에, store `st_out`). 시험 `run_gemm_sa_o2.sh`, `run_gemm_2clka.sh` / `run_g2sys.sh`의 `O2` / `PK`.
  - vtalib-systolic: `VTAUopPushO2`, `evtaO2`(`_o2`, `EVTA_O2`), `conv_kernel` O2(짝 (f, f + nP), 반쪽마다 bias 재사용, 짝수 nF `EVTA_O2_EVEN`); weight −128 → −127(`_o2pk` 또는 `EVTA_WCLIP=1`: `cmd_queue.h` `ClipWgt` / replay, `wclipBuf`); 시뮬레이터 O2; `tests/run_o2_test.sh`.
  - `utils/hwver/bit_readme.py` 이름 조각 `_o2` / `_o2pk`. 문서 `evta_gemm_2clk.md` §10.9–10.10, 코드 리뷰 §12, 모델 문서들(결과 섹션, DPU 비교의 클럭당 MAC 기준).
- **다른 쪽이 할 일:**
  - `실행 파일 다시 빌드`: vtalib-systolic을 쓰는 모든 build dir(이 commit부터 `_o2pk` 판에서 O2와 weight clip이 켜진다; 다른 판은 출력 그대로, 7개 모델 dump 같음). PC `build_pcsysO`가 이 commit의 판이다.
  - `bitstream`(시험판, `SYS_BIN` 아님): 보드 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_o2pk_364MHz_g523_261208/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clka9_dma2_w2_364mhz_g523_bn_k2_o2pk_rq.bin`. Resnet18 9.88 ms(K2 기본 10.87), MobileNetV2Tf 7.74 ms(7.40).

### 2026-12-07 ubuntu2 — single k2를 403 / 580으로, single `SYS_BIN` 교체, 32 × 32 설계
- **바뀐 것:**
  - systolic tree: Makefile `G2ABN=1`(`_bn`, multi4와 같게), `vivado.tcl` `CONFIG.BN`; `sa_array.v` `gcr` max_fanout; `gen_gemm_2clk_bd.py`(→ `gemm_2clk_bd.v`) K2 inp `cascade_height 1`; `sa_dw.v` 곱 2단(지연 그대로).
  - single 기본 `SYS_BIN` = `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_rq.bin`(Resnet18 10.86 ms).
  - 문서: `evta_gemm_2clk.md` §10.8(다시 빌드, k2 판 schedule 탐색: 바꿀 것 없음), §10.9(32 × 32 설계).
- **다른 쪽이 할 일:**
  - `bitstream`: 보드 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_403MHz_g580_261207/`, `/lib/firmware`에 같은 이름. 실행 파일은 `8465730` 이후 vtalib-systolic(보드 `hw/<Dir>/*_pcsys`, PC `build_pcsys`).
  - 예전 RTL로 만든 판에는 영향 없다(`sa_dw` 지연, `sa_array` 동작 같음).

### 2026-12-07 ubuntu2 — 32 × 16 GEMM (`K2`), multi4 g2b 판, single k2 판
- **바뀐 것:**
  - RTL `sa_ctrl` / `gemm_sa` / `sa_uexp` / `gemm_2clka` / `gemm_2clk_bd`(`gen_gemm_2clk_bd.py`) 파라미터 `K2`(기본 0 = 그대로), systolic Makefile `K2=1`(`_k2`), `vivado.tcl`.
  - vtalib-systolic: `VTAUopPushK2`, `evtaK2`(`_k2` 판에서만 짝, `EVTA_K2=0|1`), `conv_kernel` 입력 블록 짝, 시뮬레이터 inp 위 반쪽 / 짝 step, 시뮬레이터 `Push`가 uop의 남는 bit를 0으로.
  - 시험 `rtl/tb/run_gemm_sa_k2.sh`, `run_gemm_2clka.sh K2=`, `vtalib-zcu102-systolic/tests/run_k2_test.sh`. `g2a_retime.tcl` single도.
- **다른 쪽이 할 일:**
  - `실행 파일 다시 빌드`: vtalib-systolic이 바뀌었다. `_k2`가 아닌 판에서는 예전과 같다(짝 없음). 보드 `hw/<Dir>/*_pcsysk2`가 이 vtalib의 single 실행 파일이다.
  - `bitstream`: 보드 `bit/evta_multi4_amul_dw_2clka9_dma2_360MHz_g495_bn_261207/`(`/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_2clka9_dma2_360mhz_g495_bn_hp313_rq.bin`, 기존 multi4 실행 파일), `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_363MHz_g522_261207/`(`/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clka9_dma2_w2_363mhz_g522_k2_rq.bin`, `_pcsysk2`).
  - **기본 판이 바뀌었다(`run_all.sh` `SYS_BIN`):** single은 k2 판, multi4는 g2b 판. 그 전 판은 `BIN=`으로 준다. single `_sys*` / `_pcsys*` 실행 파일은 이 commit의 vtalib-systolic로 다시 빌드해야 짝 짓기가 켜진다(옛 실행 파일도 돌지만 짝이 없어 B보다 느리다: Resnet18 18.10 ms, B 16.54 ms). multi4 실행 파일은 그대로 돈다. tag `hw-single-k2-261207`, `hw-multi4-g2b-261207`.

### 2026-12-07 ubuntu2 — multi4 `GEMM=2clka`, reset multicycle XDC 버그 고침, multi4 2clka 판
- **바뀐 것:**
  - `vta-hw-zcu102-multi4`: Makefile / `hls.tcl` / `vivado.tcl` / `vta.cc`에 `GEMM=2clka ACCLAT= GFREQ=`(systolic tree와 같게).
  - 두 tree의 `vivado.tcl`: `reset_multicycle.xdc`의 `if`를 XDC가 버려 reset 경로 multicycle이 없었다(systolic 11-14부터, multi4 11-22부터). 고침. 예전 bitstream은 더 엄하게 잰 것이라 그대로 써도 된다.
  - `y219route/flow/`: `g2a_retime.tcl`, `hold_netreroute.tcl`, `mmcm_slow_s.tcl`.
  - vtalib-systolic `EVTA_SCHED_LOG=2`(호출마다 conv 모양을 stderr에), `tests/gemm32_est.py`.
- **다른 쪽이 할 일:**
  - `bitstream`: 보드 `bit/evta_multi4_amul_dw_2clka9_dma2_310MHz_g445_261207/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_2clka9_dma2_310mhz_g445_hp333_rq.bin`. 기존 multi4 `_pcsys*` 실행 파일 그대로 돈다. multi4 기본(`SYS_BIN`)은 바꾸지 않았다.
  - 그 밖에는 `pull`만. 다음 hardware 빌드부터 reset multicycle이 들어가 timing이 달라진다([evta_gemm_2clk.md](evta_gemm_2clk.md) §10.6).

### 2026-12-06 ubuntu2 — B 판에서 찾은 conv schedule을 `VTASchedules.h`에, single `SYS_BIN` 기본을 B로
- **바뀐 것:** `include/Backends/VTA/VTASchedules.h` 22개 모양(Resnet18 / 50 / 50Tv, MobileNetV2 / Tf, VGG16)의 schedule. `vtabundles_xcmpl/hw/script/run_all.sh`와 `collect_hw_bundles.py`의 single `SYS_BIN` = `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clka9_dma2_w2_403mhz_g580_rq.bin`(B, 예전 `..._sa_alux3_400mhz_rq.bin`). 결과 byte 같음, B에서 2–3 % 빠름. RTL DMA 없는 판에서는 최대 27 % 느림. DeiT는 B에 ALU 확장 3이 없어 `BIN=..._sa_alux3_dma2_400mhz_rq.bin`으로 잰다([evta_gemm_2clk.md](evta_gemm_2clk.md) §10.4).
- **다른 쪽이 할 일:**
  - `model-compiler 다시 빌드`(보드 `Debug2_remote`, PC `nestc-build`).
  - `bundle 다시 생성`: Resnet18Test, Resnet50Test, Resnet50TvTest, MobileNetV2Test, MobileNetV2TfTest, Vgg16Cifar10Test(`gen_calib_bundle.sh <Dir> <지금 profile>`, weights는 그대로). ubuntu2 `hw/<Dir>`과 보드 `hw/<Dir>`의 `.cpp`는 이미 바꿨다. multi4 bundle과 MobileNetV2ValTest는 아직이다.
  - `실행 파일 다시 빌드`: 위 Dir의 systolic build dir(보드 `build_sys*`, PC `build_pc*sys*`). 보드 `hw/<Dir>/*_pcsyssch`가 새 schedule + `EVTA_BIAS_KEEP`의 실행 파일이다.

### 2026-12-05 ubuntu2 — vtalib-systolic: conv tile마다 bias / depthwise shift 다시 LOAD하지 않기(`EVTA_BIAS_KEEP`)
- **바뀐 것:** `vtalib-zcu102-systolic/lib/Bundle/VTABundle.cpp` `conv_kernel`: 앞 tile이 같은 bias / shift 행을 같은 acc entry에 두었으면 LOAD를 넣지 않는다. 결과 byte 같음, B 판 MobileNetV2Tf 8.81 → 8.66 ms([evta_gemm_2clk.md](evta_gemm_2clk.md) §10.2).
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(vtalib-systolic을 쓰는 build dir: 보드 `build_sys*`, PC `build_pc*sys*`). 다시 빌드하지 않아도 결과는 같다(시간만 조금 느림).

### 2026-12-05 ubuntu2 — 2-clock GEMM 기준판 B: EVTA 403 / GEMM 580 MHz 비동기(`GEMM=2clka`), wgt LOAD HP 2개(`LOAD2P=1`)
- **바뀐 것:** 새 RTL `gemm_2clka.v`(두 클럭 다리), `load_dma.v` `WP2`(+ `load_dma2p_bd.v`), `vta.cc` `VTA_ACC_LAT` / uop LOAD가 겹치지 않으면 GEMM을 기다리지 않음, systolic Makefile `GEMM=2clka GFREQ= ACCLAT=`, `LOAD2P=1`, `vivado.tcl` `VTA_GEMM_ASYNC` / `VTA_INCR_DCP`, `bit_readme.py` 이름 조각. 시험 `rtl/tb/run_gemm_2clka.sh`, `run_g2sys.sh ASYNC=1`. [evta_gemm_2clk.md](evta_gemm_2clk.md) §9.2, §9.4, §10.1.
- **다른 쪽이 할 일:**
  - `pull`만(vtalib, 컴파일러 변경 없음; 2clk 판의 실행 파일 그대로).
  - `bitstream`(기본 아님, `BIN=`; 2-clock 기준판): `bit/evta_single_amul_dw_2clka9_dma2_w2_403MHz_g580_261205/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clka9_dma2_w2_403mhz_g580_rq.bin`(md5 fbb797bc; Resnet18 16.90, Resnet50Tv 42.28, VGG16 4.56, MobileNetV2Tf 8.88, DeiT 75.64 ms; 7개 모델 dump가 2clk 판과 같음). 전 기준판 U `bit/evta_single_amul_dw_2clk_dma2_w2u_290MHz_261204/`.

### 2026-12-04 ubuntu2 — multi4 2-clock GEMM bitstream 262.5 / 525 MHz, bitstream 보관 dir README 스크립트
- **바뀐 것:** multi4 tree Makefile / `hls.tcl` / `vivado.tcl` `GEMM=2clk`(EVTA마다 `gemm_2clk_bd`, `pll_clk` 둘째 출력). 새 `utils/hwver/bit_readme.py`: 보관 dir의 `README.md`(사람이 쓰는 위 부분 + 파일 / md5 / 이름 풀이 / build_info / WNS / 자원). [evta_gemm_2clk.md](evta_gemm_2clk.md) §8, [evta_hw_versions.md](evta_hw_versions.md) §2.
- **다른 쪽이 할 일:**
  - `pull`만(vtalib 변경 없음; multi4 실행 파일 그대로).
  - `bitstream`(기본 아님, `BIN=`): `bit/evta_multi4_amul_dw_2clk_dma2_263MHz_261203/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_2clk_dma2_263mhz_rq.bin`(7개 모델 dump가 EVTA 4개 모두 같음).
  - bitstream을 보관할 때 `python3 utils/hwver/bit_readme.py <dir> --title ... --what ...`로 README를 쓴다.

### 2026-12-03 ubuntu2 — 2-clock GEMM(`GEMM=2clk`) single bitstream 278 / 556 MHz, multi3 p2c2 379 MHz, vtalib-systolic AFI QoS
- **바뀐 것:** 새 RTL `gemm_2clk.v`, `sa_uexp.v`, `gemm_2clk_bd.v`(생성기 `gen_gemm_2clk_bd.py`), `vta.cc` `VTA_GEMM_2CLK`, systolic Makefile / `hls.tcl` / `vivado.tcl` `GEMM=2clk`(BRAM 두 클럭, multicycle). multi4 tree: p2c2(`GEMM=p2c2`), `VTA_EVTA_LO`, `VTA_HP_MAP`. vtalib-systolic `pynq_driver.cc` `SetAfiQos`: 0,7,7,0은 EVTA 4개일 때만. 시험 `rtl/tb/run_g2sys.sh`, `run_gemm_2clk.sh`, `run_sa_uexp.sh`. [evta_gemm_2clk.md](evta_gemm_2clk.md) §3–7, [evta_fusion_gemm_design.md](evta_fusion_gemm_design.md) §12.
- **다른 쪽이 할 일:**
  - `실행 파일 다시 빌드`: systolic vtalib을 쓰는 build dir(EVTA 3개 bitstream에서만 동작이 바뀐다; 옛 실행 파일은 `EVTA_AFI_QOS=7,7,7,7`).
  - `bitstream`(둘 다 기본 아님, `BIN=`): `bit/evta_single_amul_dw_2clk_dma2_278MHz_261203/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clk_dma2_278mhz_rq.bin`(Resnet18 18.76, Resnet50 49.60, MobileNetV2Tf 11.13 ms); `bit/evta_multi3_amul_p2c2_dma2_379MHz_261203/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_15_18_17_3evta_sa_amul_p2c2_dma2_379mhz_hp333_rq.bin`(multi4 실행 파일을 `MULTI_MASK=7`로).

### 2026-12-02 ubuntu2 — `_amul_dw_p2c2` bitstream 391.7 MHz(DWU + GEMM 4배), vtalib-systolic depthwise uop 픽셀 순서, 2-clock GEMM OOC
- **바뀐 것:** vtalib-systolic `VTABundle.cpp` `gemmMxnRow`: `_p2c2`에서 큰 tile의 depthwise uop를 픽셀 순서로(픽셀 쌍이 됨; `EVTA_MXN_ROW=0` = 옛 순서). MobileNetV2Tf 12.37 ms(`_alux3_p2c2`, 전 13.51). RTL `gemm_sa_mx.v` `DWU`, `sa_dw.v` `D`, `vta.cc`, Makefile `GEMM=p2c2 DWU=1`. 새 `rtl/syn/ooc_gemm_2clk.*`. [evta_fusion_gemm_design.md](evta_fusion_gemm_design.md) §10.7, §11, [evta_gemm_2clk.md](evta_gemm_2clk.md).
- **다른 쪽이 할 일:**
  - `실행 파일 다시 빌드`: systolic vtalib을 쓰는 build dir(`_p2c2` bitstream에서만 동작이 바뀐다).
  - `bitstream`: 보드 `bit/evta_single_amul_dw_p2c2_dma2_392MHz_261202/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_p2c2_dma2_392mhz_rq.bin`(기본 아님, `BIN=`). Resnet18 11.05, Resnet50 38.38, MobileNetV2Tf 11.08 ms, DeiT 74.53 ms(ALU 확장 없음).

### 2026-12-02 ubuntu2 — GEMM 4배(`GEMM=p2c2`) single bitstream 333 MHz, vtalib-systolic 픽셀 쌍 / bias 4벌, 코드 리뷰 문서 2개
- **바뀐 것:** HLS `vta.cc` `VTA_SA_MX`, RTL `gemm_sa_mx.v` / `sa_ctrl_px.v` / `sa_rmw.v`(`BFWD`) / 새 `sa_mem_mx.v`, `gemm_sa_mx_bd.v`, Makefile `GEMM=p2c2`, `vivado.tcl`. vtalib-systolic: `uop_kernel.h` `PairPixels`(uop bit 62), `VTABundle.cpp` `evtaP2c2` / `biasRep4` / KS % 4 == 2, `cmd_queue.h` `XclipEmu`(`EVTA_XCLIP_EMU`). 이름에 `_p2c2`가 없는 bitstream에서는 동작이 그대로다(uop의 쓰지 않는 bit를 0으로 채운 것만 다름). 설계와 빌드 기록 [evta_fusion_gemm_design.md](evta_fusion_gemm_design.md) §10, 코드 [evta_p2c2_code_review.md](evta_p2c2_code_review.md), [evta_dma_code_review.md](evta_dma_code_review.md).
- **다른 쪽이 할 일:**
  - `실행 파일 다시 빌드`: `_p2c2` bitstream을 쓰려면 single `build_pcsysuop` 등을 이 commit으로. 옛 실행 파일은 그 bitstream에서 bias reset 결과가 틀린다.
  - `bitstream`: 보드 `bit/evta_single_alux3_p2c2_dma2_333MHz_261202/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_alux3_p2c2_dma2_333mhz_rq.bin`(기본 아님, `BIN=`). 버그가 있던 `..._p2c2_dma2_300mhz_rq.bin`은 지웠다.

### 2026-12-02 ubuntu2 — multi4 기본 bitstream을 `_dma2`(RTL load / store, 395.8 MHz)로, vtalib-systolic HP 포트 AFI QoS
- **바뀐 것:** `vtalib-zcu102-systolic/lib/zcu102/pynq_driver.cc` `SetAfiQos`: EVTA 3개 이상인 bitstream에서 HP0 / HP3의 AFI QoS를 0으로 둔다(HP1 / HP2 = 7, `EVTA_AFI_QOS=<4 값>|keep`). HP1과 HP2가 DDR 포트 하나를 같이 써서, `_dma2`의 EVTA 1 / 2가 굶었다(VGG16 4 copy 484 → 590 fps). `hw_multievtax4/script/run_all.sh` `SYS_BIN`, `collect_hw_bundles.py`를 새 판으로 바꿨다([evta_dma.md](evta_dma.md) §8).
- **다른 쪽이 할 일:**
  - `실행 파일 다시 빌드`: multi4의 `build_pc_m4_sysuop` 등. QoS가 없는 실행 파일은 이 판에서 VGG16이 느리다. single EVTA 실행 파일은 다시 빌드하지 않아도 된다.
  - `bitstream`: 보드 `bit/evta_multi4_amul_dw_dma2_396MHz_261201/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_dma2_396mhz_hp333_rq.bin`. 짝이 되는 vtalib는 이 commit부터다.

### 2026-12-01 ubuntu2 — vtalib-systolic `EVTA_UOP_MERGE`(이어지는 uop LOAD 합치기), runsim RTL DMA 매개변수
- **바뀐 것:** `vtalib-zcu102-systolic/include/zcu102/cmd_queue.h` `EmitUopLoad`: 같은 run의 바로 앞 uop LOAD와 SRAM · DRAM이 이어지는 uop LOAD를 합친다(DeiT 1장 5,202 → 155번). 7개 모델 dump 동일, `_dma2`에서 DeiT −1.75, Resnet50 −1.04, MobileNetV2Tf −0.44 ms(`EVTA_UOP_MERGE=0` = 전과 같음). `runsim.py` `dma_row` / `bw_dma`, `runsim_params_dma.json`([evta_dma.md](evta_dma.md) §6–7).
- **다른 쪽이 할 일:** `실행 파일 다시 빌드` (systolic vtalib을 쓰는 build dir: 보드 `build_sys*`, PC `build_pc*sys*`).

### 2026-12-01 ubuntu2 — RTL store 모듈, bitstream `..._sa_alux3_dma2_400mhz_rq.bin` (load + store RTL)
- **바뀐 것:** `vta-hw-zcu102-systolic/hardware/xilinx/rtl/store_dma.v`(+ `store_dma_bd.v`, `gen_store_dma_bd.py`, testbench `rtl/tb/tb_store_dma.sv`): 쓰기 응답을 기다리지 않고 다음 행을 쓴다, s2g token은 응답이 다 온 뒤. Makefile `DMA=2`(load + store, `_dma2`), `vivado.tcl` `VTA_RTL_STORE`, `VTA_FENCE_EDGE=1`(pblock 맨 윗줄 SLICE Y218 비움: 없으면 `DMA=2` 배선 실패), `VTA_DMA_MAXOUT`. 보드 1장 ms(`_alux3` → `_dma2`): Resnet50 59.29 → 54.75, VGG16 6.66 → 4.98, MobileNetV2Tf 12.86 → 11.77, DeiT 34.38 → 33.72, Resnet18 22.14 → 21.64, dump 7개 모델 동일([evta_dma.md](evta_dma.md) §5).
- **다른 쪽이 할 일:** `bitstream` 새 판(기본은 아직 `_alux3`): 보드 `bit/evta_single_alux3_dma2_400MHz_261201/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_alux3_dma2_400mhz_rq.bin`. 같은 실행 파일로 `BIN=`.

### 2026-12-01 ubuntu2 — RTL load 모듈(DMA 엔진) bitstream `..._sa_alux3_dma_400mhz_rq.bin`
- **바뀐 것:** `vta-hw-zcu102-systolic/hardware/xilinx/rtl/load_dma.v`(+ `load_dma_bd.v`, `gen_load_dma_bd.py`, testbench `rtl/tb/tb_load_dma.sv`), Makefile `DMA=1`, `vivado.tcl` `VTA_RTL_LOAD`. 명령·결과는 `_alux3`와 같고 DMA 행을 앞서 요청한다. 보드 1장 ms: Resnet50 59.29 → 55.23, VGG16 6.66 → 5.05, MobileNetV2Tf 12.86 → 12.19, DeiT 34.48 → 34.71([evta_dma.md](evta_dma.md)).
- **다른 쪽이 할 일:** `bitstream` 새 판(기본은 아직 `_alux3` 그대로): 보드 `bit/evta_single_alux3_dma_400MHz_261130/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_alux3_dma_400mhz_rq.bin`. 같은 실행 파일로 `BIN=`을 주면 된다(vtalib 짝: ed70d4c 이후).

### 2026-11-30 ubuntu2 — vtalib-systolic `EVTA_WGT_CHUNK`(1×1 conv weight를 입력 블록 묶음으로), run 비용 모델 runsim
- **바뀐 것:** `vtalib-zcu102-systolic/lib/Bundle/VTABundle.cpp`: 한 번에 다 못 읽는 1×1 conv의 weight를 입력 블록 q개씩(8 KB 행) 읽는다(Resnet50 conv5의 add가 붙은 1×1: 256 B 행 8,192개 → 8 KB 행). 7개 모델 conv dump byte 동일, Resnet50 / Resnet50Tv 62.26 → 59.29 / 61.69 → 58.71 ms, 나머지 같음. `EVTA_WGT_CHUNK=0`이면 예전. 같은 파일에 `EVTA_ACC_KMOD`(기본 0, 결과·시간 같음)도 들어간다. 새 비용 모델 `vtalib-zcu102-systolic/tests/runsim.py`([evta_runsim.md](evta_runsim.md)).
- **다른 쪽이 할 일:** `실행 파일 다시 빌드` (systolic vtalib을 쓰는 build dir: 보드 `build_sys*`, `build_multievtax4_sys*`, PC `build_pc*`)

### 2026-11-27 ubuntu2 — 하드웨어 판 관리: `build_info.txt`(make bin), tag `hw-*`, 보관 dir 실행 파일 세트, `old_vtalib.sh`
- **바뀐 것:**
  - 네 하드웨어 트리(systolic, multi4, single, multi2)의 Makefile이 `utils/hwver/build_info.sh`를 부른다. HLS / Vivado 시작 때 소스 commit stamp를 남기고, `.bin` 옆에 `<이름>.build_info.txt`를 쓴다.
  - 기본 판의 소스에 annotated tag `hw-*` 7개를 붙였다.
  - 보드 보관 dir `/home/xilinx/JO/npuprg/bit/`의 주요 판 8개에 `build_info.txt`를 채워 넣었다. 새로 만든 판 5개에는 `README.md`도 썼다.
  - 시험한 실행 파일 세트 3개를 저장했다(`bit/exe_sets/`, `vtabundles_xcmpl/save_exe_set.sh` / `run_exe_set.sh`).
  - 예전 vtalib로 빌드하는 `utils/hwver/old_vtalib.sh`를 넣었다.
  - 11-25 / 26 판(`evta_*_dw_*`)은 실수로 `/lib/firmware/bit/`에 두었던 것을 보관 dir로 복사했다. `/lib/firmware/bit/`는 같은 내용의 사본으로 남아 있다.
  - 자세히: [evta_hw_versions.md](evta_hw_versions.md).
- **다른 쪽이 할 일:** `pull`, `git fetch --tags`.
  - bitstream을 새로 만들면 `build_info.txt`를 보관 dir에 같이 둔다.
  - 기본 판을 바꾸면 tag를 붙이고 [evta_hw_versions.md](evta_hw_versions.md) §3에 줄을 더한다.

### 2026-11-27 ubun 24ac3ef1, 6c862f40, 392d1a8 — 공통 main `INPUT_PIPELINE=1|2`(입력 quantize를 EVTA 연산과 겹침), vtalib-systolic `VTASetWaitWork`
- **바뀐 것:** 공통 main `multi_threads_main.cpp`(15곳 같은 파일), `vtalib-zcu102-systolic`(`VTAInputInt8.h` `VTAInputQuantizeRows` / `VTASetWaitWork`,
  `pynq_driver.cc` `RunWait`이 기다리는 동안 그 일을 함, `sim_driver.cc` 빈 판, `CPUBundle_generic.cpp` NCHW quantize를 `vld3q_s8`로: 1.47 → 0.64 ms, 같은 바이트).
  옵션을 켜지 않으면 동작은 전과 같다. [mobilenetv2_optimize_sw_hw_allmodels.md](mobilenetv2_optimize_sw_hw_allmodels.md) §10.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(systolic vtalib의 build dir; PC cross build도). **`vtabundles_xcmpl/hw*/<Dir>/multi_threads_main.cpp`는 git 밖 사본이다**:
  빌드는 그 사본을 쓰므로 git의 `vta/bundles/Resnet18Test/multi_threads_main.cpp`를 복사한 뒤 빌드한다(보드는 공통본 14곳을 복사했고 MobileNetV2Tf `_sys` 세 개를
  다시 빌드했다; 다른 Dir은 아직).

### 2026-11-26 ubun (이 commit) — `perf_record.sh`: lock을 기다리고 새 로그만 읽음, 문서 GOPS
- **바뀐 것:** `vtabundles_xcmpl/perf_record.sh`. 다른 EVTA 실행이 `/tmp/evta_run.lock`을 잡고 있으면 `run_prof.sh` / `load_bit.sh`가 바로 끝나는데,
  전에는 남아 있던 옛 로그를 새 결과처럼 읽었다. 이제 30초마다 다시 시도하고(`LOCK_WAIT`, 기본 1800 s) 그 실행이 쓴 로그만 읽는다(없으면 `no new log`).
  보드 공유 `build_sys`, `build_multievtax4_sys`는 `38e3da6`으로 다시 빌드해 두었다.
- **다른 쪽이 할 일:** `pull`만.

### 2026-11-26 ubun (이 commit) — vtalib-systolic: 1×1 conv weight를 한 번에 LOAD (MobileNetV2 7×7 project conv)
- **바뀐 것:** `vtalib-zcu102-systolic/lib/Bundle/VTABundle.cpp` `conv_kernel`. 1×1 conv에서 thread의 weight가 wgt 몫에 안 들어가면 filter 묶음을 줄여 들어가게 한다.
  residual add가 있어도 마지막 thread의 weight가 identity entry(1023) 아래에서 끝나면 weight 한 번 LOAD 길을 쓴다. `EVTA_WGT_FIT=0` = 전과 같음.
  6개 모델 copy 0 conv dump가 켜고 끈 것끼리 바이트까지 같다. multi4 4개 동시: MobileNetV2Tf 286.4 → 294.7, MobileNetV2 278.9 → 288.0, Resnet50 57.35 → 58.9 fps,
  Resnet18 / VGG16 / DeiT 같음([mobilenetv2_optimize_sw_hw_allmodels.md](mobilenetv2_optimize_sw_hw_allmodels.md) §7).
- **다른 쪽이 할 일:** systolic 실행 파일 다시 빌드(`build_systimed`, `build_sys*`, `build_multievtax4_sys*`, PC `_pcsys*`). bundle은 그대로.

### 2026-11-26 ubuntu2 (`70a02e0`, `8f3bda0`, `b580636`, 이 commit) — 보드 bundle 다시 생성, 범용 main, 새 single `_dw` bitstream, 최신 성능 기록
- **바뀐 것:**
  - 보드에서 bundle 다시 생성(지금 컴파일러, invalidate 빼기): single Resnet18 / Resnet50 / Resnet50Tv / VGG16 / MobileNetV2, multi4 같은 다섯 + DeiT.
    옛 multi4 Resnet50(torchvision이 남아 있었다)과 MobileNetV2(다른 profile)는 이제 single과 같은 weights. 옛 것: 보드 `~/JO/ubuntu2_wt/old_bundles_261126/`.
  - `vtabundles_xcmpl/CMakeLists.txt`: systolic vtalib이면 single Resnet18 / 50 / 50Tv / VGG16도 범용 main(int8 입력). multi4 Resnet18 / 50 / 50Tv / VGG16 / DeiT의
    `multi_threads_main.cpp`를 범용 판으로(`MultiEVTAResnet18Test/multi_model.h` 새로).
  - `run_prof.sh`: `hw/`의 `_sys` 범용 main이 1장만 재던 것을 고침. `perf_record.sh` 새로. `bininfo.sh` `_dw`, `_hp<MHz>`.
  - bitstream: single `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_alux3_dw_387mhz_rq.bin`(`bit/evta_single_alux3_dw_387MHz_261126/`, vtalib 818a73c 이후). single 기본은 그대로.
  - [evta_perf_latest.md](evta_perf_latest.md).
- **다른 쪽이 할 일:**
  - `pull`. 보드의 systolic 실행 파일(`build_sys*`, `build_multievtax4_sys*`의 모델 7개)은 다시 빌드해 두었다. `i8/` 입력도 만들어 두었다.
  - PC cross build(`_pcsys*`)를 쓰면 `실행 파일 다시 빌드`(main이 바뀐 Dir)와, 보드의 새 bundle을 PC `hw*/<Dir>`로 가져오기.

### 2026-11-26 ubuntu2 (이 commit) — multi4 `SYS_BIN` 기본 = `..._4evta_sa_amul_dw_400mhz_hp304_rq.bin`
- **바뀐 것:** `vtabundles_xcmpl/hw_multievtax4/script/run_all.sh`, `collect_hw_bundles.py`(다음 collect가 옛 이름을 되쓰지 않게). 전 기본 `..._amul_400mhz_hp322_rq.bin`은 `BIN=`으로.
- **다른 쪽이 할 일:** `pull`만(bitstream은 보드 `/lib/firmware`에 있다). 818a73c 전 vtalib으로 만든 실행 파일도 이 판에서 돈다(창 모드 없이, `_amul`과 같은 결과).
  창 모드를 쓰려면 systolic 실행 파일을 818a73c 이후로 다시 빌드한다. HP 클럭이 322 → 304 MHz라 DMA가 많은 모델(Resnet50)은 조금 느릴 수 있다(재지 않음).

### 2026-11-25 ubuntu2 (이 commit, "depthwise window unit") — depthwise 창 장치 `_dw`: multi4 MobileNetV2Tf 260.1 → 287.4 fps
- **바뀐 것:** ISA(`dw_win`, uop `dw` / `emit`), `vta-hw-zcu102-systolic` / `-multi4` HLS·RTL(`sa_dw.v`, Makefile `DWU=1`), multi4 `place_d.tcl` / `run_flow.sh`
  `VTA_CONTAIN=1`, `vtalib-zcu102-systolic`(`dw_convolution_evta` 창 판, `VTAHasDwUnit`, `EVTA_DWU`, `VTABufferFreeHook`, 시뮬레이터). bundle / 컴파일러는 그대로.
  [evta_dw_unit.md](evta_dw_unit.md) §9.
- **다른 쪽이 할 일:**
  - `실행 파일 다시 빌드`(systolic vtalib의 build dir 모두; 새 vtalib이 없으면 `_dw` bitstream에서도 대각 GEMM으로 돈다). `_dw`가 없는 bitstream에서는 출력·시간 그대로.
  - `bitstream`: 보드에 이미 있다. multi4 `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_400mhz_hp304_rq.bin`
    (`bit/evta_multi4_amul_dw_400MHz_261125/`), single `..._16_16_19_18_sa_alux3_dw_375mhz_rq.bin`(`bit/evta_single_alux3_dw_375MHz_261125/`).
    `SYS_BIN` 기본은 아직 `_amul`이다. 쓰려면 `BIN=<파일>`.
  - multi4 bitstream을 새로 빌드할 때는 `VTA_CONTAIN=1`을 붙인다(`y219route/README.md`).

### 2026-11-25 ubun 1cdf422d — vtalib-systolic: 호출마다 CPU 시간을 줄임 (MobileNetV2Tf multi4 257.5 → 262.2 fps)
- **바뀐 것:** `vtalib-zcu102-systolic/include/zcu102/cmd_queue.h`(buffer 조합마다 명령 사본 `EVTA_REPLAY_VARIANTS`, 다음 replay 짐작), `lib/zcu102/api.cc`(buffer pool을 thread마다;
  `EVTA_BUF_POOL_SHARED=1`이면 전처럼). 출력 바이트는 같다. [mobilenetv2_optimize_sw_hw_allmodels.md](mobilenetv2_optimize_sw_hw_allmodels.md) §6.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(systolic vtalib의 build dir; PC cross build도). 보드의 MobileNetV2Tf `_sys` / `_systimed` 네 build dir은 다시 빌드했다.

### 2026-11-25 ubun 9680e43f — int8 입력이 기본(`.i8`이 없거나 맞지 않으면 float), `EVTA_CALL_TIME`
- **바뀐 것:** 공통 main `multi_threads_main.cpp`(10곳), `vtalib-zcu102-systolic`(`VTASetInputInt8(d, data, hasFloat)`, `cmd_queue.h` `CallTimes`, `api.cc`),
  `run_prof.sh`(summary에 `input int8 / float`). main은 그림 `<이름>.png`의 `<이름>.i8`을 `$INPUT_INT8_DIR`, 그림의 dir, 실행 Dir의 `i8/`에서 찾는다.
  [mobilenetv2_optimize_sw_hw_allmodels.md](mobilenetv2_optimize_sw_hw_allmodels.md) §3.4, 사용법은 [evta_user_manual.md](evta_user_manual.md) 환경 변수 표.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(systolic vtalib의 build dir; PC cross build도). `.i8`이 없는 Dir은 전처럼 float로 돈다(로그 `Input: float`).
  보드 `hw/MobileNetV2TfTest/i8/`, `hw_multievtax4/MultiEVTAMobileNetV2TfTest/i8/`에는 `cat_285.i8`을 만들어 두었다. 같은 그림으로 float를 재려면 `INPUT_INT8=0`.

### 2026-11-25 19:00 ubun (보드) — MobileNetV2TfTest / MultiEVTAMobileNetV2TfTest bundle을 지금 컴파일러로 다시 만들고 보드 실행 파일을 다시 빌드
- **바뀐 것:** 보드 `Debug2_remote/vta/bundles/MobileNetV2TfTest/`, `Debug2_remote/vta/multievta_bundles/MultiEVTAMobileNetV2TfTest/`의 bundle(model-compiler `0b1439b`,
  invalidate 52 → 1, 112×112 schedule 세 개 `744b1fb`), `vtabundles_xcmpl/hw/MobileNetV2TfTest`, `hw_multievtax4/MultiEVTAMobileNetV2TfTest`,
  그리고 그 `_sys` / `_systimed` 실행 파일(`build_sys`, `build_systimed`, `build_multievtax4_sys`, `build_multievtax4_systimed`). weights는 그대로다.
  출력은 이전과 바이트가 같다(dump, ImageNet val 1,000장 hash). EVTA 1개 14.41 → 13.43 ms, EVTA 4개 235.6 → 250.7 fps([evta_dpu_compare.md](evta_dpu_compare.md) §6.9).
- **다른 쪽이 할 일:** 없음(보드에서 다 했다). PC에서 cross build(`_pcsys*`)하는 쪽은 bundle을 보드에서 가져가야 같은 것을 빌드한다. 이전 것은 `~xilinx/JO/ubun_wt/old_mbv2tf/`.

### 2026-11-25 ubun d4d8ddf2 — int8 입력을 고를 수 있음(기본 float): `.i8` 파일, `INPUT_INT8_SAVE`, `PROF_INPUT` (MobileNetV2Tf multi4 247.4 → 253.2 fps)
- **바뀐 것:** `vtalib-zcu102-systolic` `VTAInputInt8.h`(새 파일), `VTABundle.cpp`, `CPUBundle_generic.cpp`(float 묶기의 quantize를 `PreprocessRow`로 뺌, 같은 바이트).
  공통 main `multi_threads_main.cpp`(10곳 같은 파일), `vtabundles_xcmpl/hw*/script/run_prof.sh`(`PROF_INPUT`). [evta_dpu_compare.md](evta_dpu_compare.md) §6.10.
- **다른 쪽이 할 일:** `pull`. `.i8` 입력을 쓰려면 `실행 파일 다시 빌드`(systolic vtalib의 build dir). bundle과 model-compiler는 그대로다. png 입력은 전과 같다.

### 2026-11-25 ubun 0b1439b7 — VTASave `-vta-skip-evta-invalidate`: EVTA만 읽는 출력의 invalidate를 뺌 (MobileNetV2 −0.5 ms)
- **바뀐 것:** `lib/Backends/VTA/VTASave.cpp` `dropEvtaOnlyInvalidates`(기본 켬; bundle `.cpp`의 옵션 목록에 줄이 하나 는다).
  CNN bundle의 invalidate가 하나만 남는다. DeiT는 그대로다. MobileNetV2Tf multi4 246.5 → 254.5 fps([evta_dpu_compare.md](evta_dpu_compare.md) §6.9).
- **다른 쪽이 할 일:** `model-compiler 다시 빌드`(보드 `Debug2_remote`, PC `nestc-build`). `bundle 다시 생성`: CNN bundle(MobileNetV2 / Resnet / VGG16, single과 multi4)은
  다시 만들 때 invalidate가 빠진다. 다시 만들지 않아도 결과는 같다(시간만 다름). vtalib는 바뀌지 않았다.
  - 2026-11-25 18:10 ubun 확인: 보드 `Debug2_remote`의 model-compiler를 다시 빌드했다(`VTASave.cpp`만, 2분 44초). multi4 MobileNetV2 / Resnet18 / VGG16을 옵션을
    켜고 끄고 만들어 비교했다(`~/JO/ubun_wt/gen/`). 바뀐 것은 invalidate 줄(52 → 1, 21 → 1, 17 → 1)과 옵션 주석 한 줄뿐이고, weights는 같다. 측정에 쓴 도구의 출력과
    바이트가 같다. MobileNetV2 실행: conv 출력 dump 208개 같음, `EVTA_RES_CHECK` 228개 0 differ, 282 (0.920282). MobileNetV2Tf도 같다(model을 ubun에서 다시 만듦, md5 같음;
    [evta_dpu_compare.md](evta_dpu_compare.md) §6.9). 공유 `Debug2_remote/vta/multievta_bundles`와 `vtabundles_xcmpl/hw_multievtax4`의 bundle은 다시 만들지 않았다.

### 2026-11-25 ubun b5c4e7d — vtalib-systolic: conv0 입력 묶기를 빠르게 (MobileNetV2 1.23 → 0.73 ms, 같은 바이트)
- **바뀐 것:** `vtalib-zcu102-systolic/lib/Bundle/CPUBundle_generic.cpp` `conv0packRows`, `preprocess_conv0pack_rows`
  (3×3 / 2를 3채널에 거는 conv0의 묶기, prefetch, offset 0이면 덧셈 없음). `VTABundle.cpp`: `EVTA_INPUT_STREAM_TIME=1`(`163dd9b`).
  MobileNetV2Tf 혼자 14.84 → 14.35 ms, multi4 238.3 → 246.5 fps([evta_dpu_compare.md](evta_dpu_compare.md) §6.8). 다른 모델의 conv0(7×7 등)은 그대로다.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(systolic vtalib의 build dir; bundle은 그대로). 보드 공유 트리는 ubuntu2의 commit하지 않은
  수정(`vtalib-zcu102-systolic` 15개 파일, `run_prof.sh`, `sched_search.py`)이 있어 pull하지 않았다. 측정은 `~/JO/ubun_wt/`(git archive)의
  따로 빌드한 실행 파일(`<Dir>/*_pcsysubun`)로 했다.

### 2026-11-24 ubuntu2 744b1fb — MobileNetV2 112×112 층 3개의 schedule을 4개 동시 실행에서 다시 찾음, multi4 main에 `MULTI_FREE` / `MULTI_STAGGER_US`
- **바뀐 것:**
  - `include/Backends/VTA/VTASchedules.h`: 112, 112, 32 → 16 (1, 16, 112), 112, 112, 16 → 96 (2, 2, 112), 첫 depthwise 112, 112, 32 (2, 4, 112).
    multi4 처리량 +0.9–1.5 %, EVTA 1개는 느려지지 않음, conv dump 208개 같음([evta_sched_search.md](evta_sched_search.md) §5).
  - `vtabundles_xcmpl/sched_search.py`: `SCHED_SET=hw_multievtax4 SCHED_EXE=<exe>`(4개 동시 탐색), depthwise 후보. `hw*/script/run_prof.sh`: `PROF_EXE`.
  - `multi_threads_main.cpp`(공통본 10개): `MULTI_FREE=1`, `MULTI_STAGGER_US`, `THROUGHPUT` 줄([evta_dpu_compare.md](evta_dpu_compare.md) §6.6).
- **다른 쪽이 할 일:**
  - `pull`.
  - `model-compiler 다시 빌드`.
    - 이유: schedule 표 `VTASchedules.h`는 `include/` 아래 header라 model-compiler 안에 컴파일된다. bundle이 conv 호출의 인자로 그 값을 적기 때문이다.
    - 다시 빌드하지 않은 model-compiler로 MobileNetV2 bundle을 만들면 옛 schedule이 들어간다. 결과는 같고 multi4가 약 1 % 느릴 뿐이다.
    - 다른 모델의 bundle은 바뀌지 않는다(이 세 모양이 없다).
  - `bundle 다시 생성`은 급하지 않다. MobileNetV2(Tf / QAT / Val) bundle은 다음에 다시 만들 때 반영된다. 그 전에는 실행할 때 `EVTA_SCHED='112,112,32,0,3,1:2,4,112;112,112,32,16,1,1:1,16,112;112,112,16,96,1,1:2,2,112'`로 같은 효과를 낸다.
  - multi4 / single 실행 파일에서 `MULTI_FREE`를 쓰려면 해당 build dir에서 다시 빌드한다(보드 `build_multievtax4_sys`, `build_sys`는 11-24에 다시 빌드했다).

### 2026-11-24 ubuntu2 16ff33a — ResNet50Tv의 CPU 전처리와 layer4.0 relu를 EVTA로 (EVTA 1개 68.41 → 63.68 ms, multi4 52.9 → 56.6 fps)
- **바뀐 것:** [evta_dpu_compare.md](evta_dpu_compare.md) §6.5.
  - `lib/Backends/VTA/VTASave.cpp`: `findInputPreprocess`가 제자리 elemsub / elemdiv를 받는다. `findResidualFusions`: relu가 2^-q 큰 scale로 갈 때(q < 0) `CLIP` + `RQ round 1`, 제자리 add의 residual은 만든 conv를 하나 더 센다.
  - `vtalib-zcu102-systolic/lib/Bundle/VTABundle.cpp` `lowerEpilogue`: 단항 kind 3 `clip((x + 2^(k-1)) >> k)`를 기본 ALU로. `tests/epi_conv_test.cc`에 경우 추가.
- **다른 쪽이 할 일:** `model-compiler 다시 빌드`. `bundle 다시 생성`: `Resnet50TvTest`(`gen_calib_bundle.sh Resnet50TvTest ../vta/bundles/Resnet50TvTest/calib/resnet50_tv_calib_n200_b2048.yaml.gz`), `MultiEVTAResnet50TvTest`(`gen_multi4_bundles.sh`); 다른 bundle은 같다(이 꼴이 없다). `실행 파일 다시 빌드`(systolic vtalib의 모든 build dir: 새 bundle은 새 vtalib가 있어야 EVTA에서 돈다; 옛 vtalib는 그 conv의 relu를 `_alux*`에서 ALU 표로, 그 밖의 판에서 CPU로 한다: 결과는 같다).
- 보드: `hw/Resnet50TvTest`, `hw_multievtax4/MultiEVTAResnet50TvTest`의 bundle과 `build_systimed` / `build_multievtax4_systimed`의 그 실행 파일은 11-24 18:06에 새로 만들었다(`VTABundle.cpp`는 scp로 먼저 넣었다: pull 전에 `git checkout vtalib-zcu102-systolic/lib/Bundle/VTABundle.cpp`). 옛 것은 `~/JO/r50tv_old261124/`.

### 2026-11-24 ubun 4c2ee3f — 빌드 흔적: bundle과 실행 파일에 compiler / vtalib commit을 남긴다
- **바뀐 것:**
  - `lib/Backends/VTA/VTASave.cpp` `compilerStamp`: bundle `.cpp`의 옵션 목록 다음 줄에
    `// model-compiler: compiler sources at <commit> (<날짜>)[ + uncommitted changes], binary built <날짜> on <host>`.
    model-compiler가 그 commit보다 오래됐으면 `WARNING: ... rebuild model-compiler`도 붙는다.
  - `vtabundles_xcmpl/build_stamp.cmake`, `CMakeLists.txt`: 모든 실행 파일에 `NESTC_BUILD vtalib=<dir> <commit> <날짜>[ dirty] host=<host> dir=<build dir>`.
  - `vtabundles_xcmpl/bininfo.sh` `exe_info`, `hw*/script/run_prof.sh`: 실행마다 `exe :`, `bundle :` 줄을 찍고(summary에도),
    bitstream의 기능보다 실행 파일의 vtalib가 오래됐으면 `WARNING`을 찍는다(예: `_amul` 판에 `398f358` 전 vtalib).
- **다른 쪽이 할 일:** `pull`. `model-compiler 다시 빌드`(그래야 새 bundle에 줄이 생긴다). 실행 파일은 다음 빌드 때 저절로 흔적이 들어간다
  (`vtabundles_xcmpl` CMakeLists가 바뀌어 각 build dir에서 cmake가 한 번 다시 돈다).
- 보드에서 확인: model-compiler를 다시 빌드했다(16:44). 다시 만든 Resnet18 bundle의 줄은 `compiler sources at 4c2ee3f (2026-11-24 16:41), binary built 2026-11-24 16:44 on pynq`,
  그 줄을 뺀 나머지는 전과 같다. 다시 링크한 multi4 Resnet18 실행 파일은 `vtalib=vtalib-zcu102-systolic 398f358 ... host=pynq dir=build_multievtax4_systimed`.
  다른 실행 파일과 bundle은 다시 빌드 / 생성할 때 흔적이 생긴다(그 전에는 `no build stamp`로 나온다).
- bundle을 바이트 비교할 때는 이 줄을 빼고 비교한다: `diff <(grep -v '^// model-compiler:' a.cpp) <(grep -v '^// model-compiler:' b.cpp)`.

### 2026-11-24 ubun 90f05a6 — multi4 Resnet18 / VGG16 / DeiT bundle을 지금 컴파일러로 다시 만듦
- **바뀐 것:** `vtabundles_xcmpl/gen_multi4_bundles.sh`가 single과 같은 모델 / profile / 옵션을 쓴다(Resnet18 200장 profile, VGG16 정규화 모델 +
  100장 profile, `-vta-round-shift`, DeiT pruning 모델 + `symmetric`). VGG16 `multi_model.h` `MODEL_EXPECT` 0 → 8.
  보드의 `hw_multievtax4/MultiEVTA{Resnet18,Vgg16Cifar10,DeiT}Test/`의 bundle과 `build_multievtax4_systimed` 실행 파일은 다시 만들었다.
  결과: [evta_isa_ext.md](evta_isa_ext.md) 표 E 아래.
- **다른 쪽이 할 일:** PC에서 multi4 `_pcsys*`를 cross build한다면 보드의 새 `hw_multievtax4/<Dir>/*.cpp`를 가져다 쓴다
  (또는 `gen_multi4_bundles.sh`로 같은 것을 만든다: copy 0 = single bundle).

### 2026-11-24 ubun 0fd4f6a — multi4 `SYS_BIN` 기본 = `_4evta_sa_amul_400mhz_hp322_rq.bin`
- **바뀐 것:** `vtabundles_xcmpl/collect_hw_bundles.py`의 `SYS_BINS`(이것이 `hw_multievtax4/script/run_all.sh`를 다시 쓴다). single은 `_alux3` 그대로.
  bitstream 이름 읽는 법(`_amul`, `_amul_bc`, `_rq2`, `_hp322`): [evta_isa_ext.md](evta_isa_ext.md) §5.
- **다른 쪽이 할 일:** `pull`. `run_all.sh`의 `SYS_BIN`을 손으로 고치지 말고 `collect_hw_bundles.py`를 고친다.

### 2026-11-23 ubun 398f358 — ALU MUL immediate만 (`_amul`), vtalib `VTAHasAluMul`
- **바뀐 것:** `vtalib-zcu102-systolic`: 이름에 `_amul` 또는 `_alux`가 있으면 avgpool을 EVTA ALU MUL로(`avgpool_evta`). HLS `vta.cc` `ALUMUL=1`.
  bitstream: single `..._sa_amul_400mhz_rq.bin`, multi4 `..._4evta_sa_amul_400mhz_hp322_rq.bin`(보드 `bit/evta_multi4_amul_400MHz_pass_261123/`).
  [evta_isa_ext.md](evta_isa_ext.md) §5.2 ⑨.
- **다른 쪽이 할 일:** `실행 파일 다시 빌드`(systolic vtalib 쓰는 모든 build dir; PC `_pcsys*`도). 그 전 vtalib 실행 파일은 `_amul` 판에서 avgpool을 CPU로 한다.
  보드 `build_systimed`, `build_multievtax4_systimed`는 11-23 / 11-24에 다시 빌드했다.

### 2026-11-22 d5838ff, ab4aacf — 정확도 수정, 200장 profile, VGG16 입력 정규화, `-quantization-pow2-mse`
- **바뀐 것:** `VTASave.cpp`(첫 conv bias의 round shift 항), `VTA.cpp`, `Quantization.cpp`, `VTASchedules.h`(860d8d3). [evta_accuracy.md](evta_accuracy.md) §6, §7.
- **다른 쪽이 할 일:** `model-compiler 다시 빌드`, `bundle 다시 생성`. 보드 `Debug2_remote`는 11-24에 다시 빌드했다(그 전 11-21 빌드는 이 수정이 없었다).
