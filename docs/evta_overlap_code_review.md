# 12-11 ~ 15 코드 리뷰: run 잇기, STORE에서 residual, 겹치기, out 두 page, bias 합치기, STORE pool, STORE lane 둘, run 끝 겹치기, conv0 / fc

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

2026-12-13. [evta_2b_rqa_code_review.md](evta_2b_rqa_code_review.md)가 gsi(commit `893d86b`, 12-11)까지 다뤘다. 이 문서는 그 뒤 코드를 다룬다.
- commit 6개(`6bc5708` ~ `5afbfa3`, 12-11 ~ 12)
- 아직 commit하지 않은 시간 측정 스위치 둘(`EVTA_TIME_BATCH2`, `EVTA_TIME_NO_POOL`)
- 12-14 ~ 15에 더한 것(§12–15): DRAM 처리량 시험 `drambench`(`f01001b`), HP 포트 쓰기 QoS, STORE lane 둘(`ST2`, `_s2`), 불량 행을 피하는 배치 스크립트. 뒤의 셋은 2026-12-15 작업 트리에 있고 아직 commit하지 않았다
- 12-15에 더한 vtalib 일(§16–19): run 끝 STORE 겹치기, 다음 장의 conv0 입력 미리 묶기, conv0의 0인 탭 건너뛰기와 `-vta-conv0-rows`, fc 짝 step. 모두 작업 트리에 있다. 이 넷으로 Resnet50Tv는 10.32 → 9.84 ms다

single EVTA Resnet50Tv는 gsi 15.15 ms(처리량)에서 시작했다. 이 기간에 **11.10 ms**가 됐다. DPU S(12.51 ms, 같은 2,048 MAC)보다 빠르다. 단계별 시간과 측정은 [resnet50_optimization.md](resnet50_optimization.md) §5.12–5.21에 있다.

기능마다 다음을 적는다.
- 무엇을 왜 넣었나
- 어느 파일, 어느 함수인가
- 핵심 코드
- 어떻게 맞는지 확인했나
- 리뷰에서 본 위험

**읽는 법.**
- 코드 위치는 `파일:줄`이다. 2026-12-13의 작업 트리(commit `5afbfa3` + 아직 commit하지 않은 변경) 기준이다.
- 줄임말:
  - `X/` = `vta-hw-zcu102-systolic/hardware/xilinx/`
  - `L/` = `vtalib-zcu102-systolic/`
  - `B` = `L/lib/Bundle/VTABundle.cpp`
  - `Q` = `L/include/zcu102/cmd_queue.h`
- 우리가 고친 곳에는 `//#### JO added / changed (<날짜>)` 표식이 있다. 그 주석이 설계 설명이므로 함께 읽는다.
- 리뷰 의견에는 무게를 붙인다.
  - **상**: 틀린 결과가 날 수 있다.
  - **중**: 지금은 맞지만 규칙이 코드 밖(주석)에만 있다.
  - **하**: 정리할 것.

## 0. 한눈에

| 기능 | commit | 바꾼 곳 | Resnet50Tv<br>ms | 위험 |
|---|---|---|---|---|
| replay run 잇기 `EVTA_CHAIN` | `6bc5708` | vtalib queue / driver | 15.15 → 15.04 | 중 2 |
| residual을 STORE에서 `STRES` | `4452bc8` | RTL store, vtalib | 15.06 → 14.24 | 상 1, 중 1 |
| 입력 LOAD 한 블록 더 앞서 `EVTA_INP2` | `cb38548` | vtalib | 14.24 → 13.48 | 중 1 |
| STORE ping-pong `EVTA_ST_PP` | `8dc8b77` | vtalib | 13.49 → 12.27 | 중 1 |
| out 두 page `OPG` | `8dc8b77` | ISA, HLS, RTL, vtalib | 12.27 → 11.76 | 중 2 |
| bias를 첫 GEMM에 `BFOLD` | `6ca7f7a`, `5afbfa3` | ISA, HLS, RTL, vtalib | 11.31 → 11.10 | 중 3 |
| 1×1 weight를 GEMM과 겹침 `EVTA_WGT_PP` | `5afbfa3` | vtalib | 11.76 → 11.31 | 중 2 |
| 시간 측정 스위치 5개 | `8dc8b77` ~ 작업 트리 | vtalib | – | 하 2 |
| max pool을 STORE에서 `SPOOL`(§11) | `c7d8cbf` | ISA, RTL store, vtalib | 11.11 → 10.45 | 중 2, 하 2 |
| DRAM 처리량 시험 `drambench`(§12) | `f01001b`, 작업 트리 | 보드 시험 프로그램 | – | 하 2 |
| HP 포트 쓰기 QoS 0 `EVTA_AFI_WQOS`(§13) | 작업 트리 | vtalib driver | 10.45 → 10.32 | 중 1, 하 1 |
| STORE lane 둘 `ST2`, `_s2`(§14) | 작업 트리 | ISA, RTL store / GEMM, vtalib | 10.75 → 10.55<br>(378 MHz 판; `_sp` 403 MHz는 10.32) | 중 3, 하 2 |
| 불량 행을 피하는 배치 스크립트(§15) | 작업 트리 | Vivado tcl | – | 중 1, 하 1 |
| run 끝 STORE 겹치기 `EVTA_RUN_TAIL`(§16) | 작업 트리 | vtalib queue, `conv_kernel` | 10.32 → 10.09 | 중 2 |
| 다음 장의 conv0 입력 미리 묶기 `EVTA_INPUT_PRE`(§17) | 작업 트리 | vtalib queue / bundle, 공통 main | 9.95 → 9.84 | 상 1, 중 3, 하 1 |
| conv0의 0인 탭 건너뛰기 `EVTA_TAP_SKIP`,<br>`-vta-conv0-rows`(§18) | 작업 트리 | vtalib, 컴파일러 | 9.89 → 9.84<br>(`-vta-conv0-rows=4`는 느려서 기본 끔) | 중 3, 하 2 |
| fc 짝 step `EVTA_FC_PAIR`(§19) | 작업 트리 | vtalib | 9.93 → 9.84 | 중 2, 하 2 |

- ms는 처리량(`THROUGHPUT 1`, 장끼리 겹치지 않아 1장 지연과 같음)이다. 클럭이 바뀐 줄은 클럭 손해가 들어 있다.
- 모든 단계에서 출력 byte가 같았다. 7개 모델 conv dump 1,267개, Resnet50Tv / Resnet18 / Resnet50 / MobileNetV2Tf 300장 출력 hash로 확인했다.

## 1. replay run 잇기 (`EVTA_CHAIN`, `6bc5708`)

**왜.** run이 끝날 때마다 done을 기다리고 다음 run을 시작했다. 그 사이에 done 확인, 레지스터 쓰기, 명령 fetch, 다음 run의 첫 LOAD가 모두 기다림이었다.

**무엇을.** 기록한 run에서 마지막 FINISH를 빼고(`ChainFormat`, `Q:1134`), 앞 run을 fetch가 다 읽으면 다음 run을 넘긴다(`VTADeviceChainStart`, `L/lib/zcu102/pynq_driver.cc:755`). 끝에 FINISH 하나를 넣고 그것만 기다린다(`VTADeviceChainFence`, `:758`).

**FINISH 없이 이어도 되는 이유(`Q:1134` 위 주석).**
- compute는 명령을 순서대로 돈다. 기록한 run은 마지막 STORE와 마지막 LOAD의 token을 받는 compute NOP로 끝난다(`Synchronize`). 그래서 다음 run의 compute 명령은 이 run의 STORE가 DRAM에 쓴 뒤에 돈다.
- 위험한 것은 load 모듈이 앞서 가는 것이다. 다음 run의 LOAD가 이 run의 GEMM이 아직 읽는 inp / wgt를 덮으면 안 된다. 그래서 run의 첫 LOAD는 그 run 자신의 compute token을 기다려야 한다.
- 대부분의 run은 이미 그렇다(bias reset GEMM이 첫 LOAD의 token을 push). 아니면 첫 compute 명령에 push를, 첫 LOAD에 pop을 붙인다. 둘 다 run 안이라 token 수가 맞다.
- 꼴이 맞지 않는 run은 FINISH를 남기고 전처럼 돈다.

**켜는 조건(`ChainOn`, `Q:1113`).** EVTA가 하나인 판에서 기본으로 켠다. `EVTA_REPLAY_LOG=2`, `EVTA_CALL_TIME`이면 끈다(run마다 시간을 재야 해서).

**확인.** gsi 판에서 7개 모델 dump, 300장 hash가 같다. Resnet50Tv 15.15 → 15.04, MobileNetV2Tf 5.96 → 5.84 ms.

**리뷰.**
- **중: 첫 LOAD의 token을 누가 주는지가 그 뒤 기능에 따라 바뀐다.**
  - bias 합치기(§6)는 1×1 conv의 bias reset GEMM을 뺀다. 그러면 reset 뒤의 `VTADepPush(2, 1)`이 bias의 acc LOAD(compute queue 명령)에 붙는다.
  - 그래도 첫 LOAD가 pop하는 꼴이 남아 `ChainFormat`의 조건이 맞는다. 보드 dump와 hash로도 확인했다.
  - 다만 이 규칙은 주석에만 있다. 첫 compute 명령의 꼴을 바꾸는 기능은 chain을 켠 채 dump를 비교해야 한다.
- **중: 시간을 재는 실행에서는 chain이 꺼진다.** `EVTA_REPLAY_LOG=2`로 잰 층별 run 합에는 chain의 이득이 없다. 문서의 층별 표와 처리량 표는 서로 바로 더하거나 빼면 안 된다.

## 2. residual을 STORE에서 더하기 (`STRES`, `_sr`, `4452bc8`)

자세한 설명과 그림 4장: [evta_store_residual_guide.md](evta_store_residual_guide.md).

**왜.** residual conv는 residual을 inp에 LOAD하고 단위 행렬 GEMM으로 acc에 더했다. LOAD, GEMM step, requantize ALU 패스가 모두 compute 시간에 들었다.

**무엇을.**
- `X/rtl/store_dma.v`(`RES = 1`, `g_res` `:207`): STORE 명령의 pad 비트에 residual 주소와 인자가 있으면, write burst마다 같은 자리의 residual을 read 채널로 읽는다. byte마다 `(v << shlV) + (r << shlT)`, 반올림 shift, clip, 다음에 shift + clip 하나를 하고 쓴다.
- vtalib: `VTASetStoreResidual`(`Q:254`)이 다음 STORE들에 residual을 붙인다. `evtaStoreRes()`(`B:1123`)이면 residual add를 합친 conv를 그냥 conv(rq로 out)로 돌린다(`B:637` 근처).
- 시뮬레이터 `sim_driver.cc` `RunStore`가 같은 계산을 한다.

**확인.** RTL 시험 `run_store_dma.sh RES=1`(무작위 인자, read slave 지연 / 멈춤 무작위, out_mem 지연 1 / 2, 6 seed). 시뮬레이터 `run_epi_test.sh` 66경우 × 7방식. 보드 dump, hash.

**리뷰.**
- **상: 처음 전체 배치 판은 lane 15 출력이 틀렸고 원인을 찾지 못했다.** 클럭을 낮춘 판도 틀렸다. 지금 판들(`_sr`, `_opg`, `_bf`)은 다른 배치로 맞는다. 하지만 같은 일이 다시 날 수 있다. 새로 배치한 판은 반드시 7개 모델 dump로 확인해야 한다(지금까지 그렇게 했다).
- **중: 출력과 residual이 같은 버퍼일 수 있다(in place).** read가 같은 주소의 write보다 먼저 돌아온다는 것에 기대고 있다. W beat가 그 read 데이터를 필요로 하므로 순서상 맞다(`store_dma.v` 머리 주석). 구조가 바뀌면 다시 따져야 한다.

## 3. 입력 LOAD를 한 블록 더 앞서 (`EVTA_INP2`, `cb38548`)

**왜.** inp는 두 반쪽을 번갈아 쓰는데, 블록 c+1의 입력 LOAD가 블록 c의 첫 GEMM까지 기다렸다.

**무엇을(`B:2355`).** group의 reset 뒤에 compute token을 하나 더 넣는다. 그러면 블록 c+1의 LOAD는 블록 c−1의 GEMM(모든 thread)만 기다린다. 마지막 블록 뒤에 그 token을 LOAD 쪽이 거둔다.

**켜는 조건.** group 안에서 GEMM 사이에 다른 LOAD가 없을 때다. 원래는 weight를 블록 0과 함께 다 받는 `wgtAll`이었다. 12-12부터는 `wgtAlt`(§7)도 들어간다. residual LOAD, pool, depthwise는 뺀다.

**확인.** 시뮬레이터 남은 token 0, 보드 dump / hash. Resnet50Tv 14.24 → 13.48 ms.

**리뷰.**
- **중: "두 step 앞"이라는 token 셈이 코드 밖에 있다.** 그 뒤의 `wgtAlt`, `wChain`(§7)이 이 셈에 기대어 안전을 주장한다. group 안의 LOAD / GEMM 순서를 바꾸는 기능은 이 셈을 다시 따져야 한다.

## 4. STORE ping-pong (`EVTA_ST_PP`, `8dc8b77`)

**왜.** 다음 group의 reset / GEMM이 이번 group의 STORE가 읽는 acc / out 자리를 쓴다. 그래서 STORE 바로 뒤에 compute가 그 token을 받아, STORE와 다음 GEMM이 겹치지 않았다.

**무엇을(`B:1829`).**
- 각 thread의 acc 몫을 반으로 나누고, 이어지는 group이 번갈아 쓴다(`accBase`).
- STORE의 token은 같은 반쪽을 다시 쓰는 group, 곧 두 group 뒤의 시작에서 받는다. 아직 받지 않은 STORE token은 `gAhead.st`(`StPend`, `B:1323`)에 둔다.
- run 끝(`closeOut`)에서는 남은 token을 모두 받는다.
- 반쪽에서 nF가 줄면 손해라 규칙을 둔다. 1×1 conv 가운데 nF가 그대로이거나 KN ≥ 4C인 것만이다.

**확인.** 시뮬레이터(남은 token 0), 보드 dump / hash. Resnet50Tv 13.49 → 12.27 ms.

**리뷰.**
- **중: `StPend st[3]`에 넘침 검사가 없다.**
  - group마다 thread 0이 entry를 하나 더하고, group 시작에서 부딪치는 것까지 모두 꺼낸다. 같은 방식이면 남는 것은 많아야 2개라 3칸이면 된다.
  - 방식이 섞일 때(§5의 `opg` 표시)도 부딪치는 것으로 보고 꺼낸다.
  - 그래도 검사가 없다. `assert(gAhead.nSt < 3)` 같은 검사를 넣는 것이 좋다.

## 5. out 버퍼 두 page (`OPG=1`, `_opg`, `8dc8b77`)

**왜.** §4의 acc 반쪽 나누기는 nF를 반으로 해야 해서 3×3 conv와 layer3·4에 쓸 수 없었다. STORE는 out만 읽고 acc는 읽지 않으므로, out만 두 벌이면 acc를 나누지 않아도 된다.

**무엇을.**
- ISA: `VTAGemInsn.out_page`(`L/include/zcu102/vta/hw_spec.h:393`, HLS / 시뮬레이터 hw_spec에도 같은 자리).
- HLS `X/src/vta.cc:568`: 명령 word의 비트 B+29에 out_page(`VTA_OPG`).
- RTL:
  - `sa_uexp`(`OPG` `:22`): step 맨 위 비트로.
  - `sa_ctrl`: FIFO와 tag(`tag_pg`).
  - `gemm_sa:218`: O2에서 늘 0이던 반쪽 주소 비트 DW−1에 page를 넣는다.
  - `sa_rmw:207`: forwarding 비교에서 그 비트를 뺀다(`CM`).
  - `gen_gemm_2clk_bd.py:179`: out 반쪽을 2048 → 4096 entry로 늘리고, STORE는 entry + 4096으로 page 1을 읽는다.
- vtalib:
  - `evtaOutPage()`(`B:1105`), `opgOn`(`B:1835`): group마다 `VTASetOutPage(par)`(`B:2052`), STORE 주소 + par × 4096. acc는 나누지 않는다.
  - 대상은 ALU가 out을 쓰지 않는 conv다(GEMM rq, bias reset 또는 bias 없음, epilogue 없음).
  - 시뮬레이터 out도 두 page다.

**확인.** RTL `run_g2sys.sh OPG=1`(GEMM마다 page 무작위, STORE 포트로 두 page 8,192 entry 비교) 4 seed, `OPG=0` 회귀 seed. 시뮬레이터 `k2_conv_test`(page 방식 run 45개). 보드 dump / hash. BRAM 287 → 303.

**리뷰.**
- **중: ALU는 page 0에만 쓴다.**
  - page 1에서 ALU 명령을 넣으면 queue가 abort한다(`Q`, 시뮬레이터 runtime.cc). 그래서 틀린 출력은 나지 않는다.
  - 다만 conv의 어떤 경로가 ALU를 쓰는지는 `opgOn` 조건으로 미리 가린다. 새 epilogue를 넣으면 abort로 드러난다.
- **중: forwarding 비교에서 page 비트를 빼는 것은 `OPG`일 때만이다.** O2가 아닌 판에서 `OPG`를 켜면 bit DW−1이 반쪽 비트가 아니다. Makefile이 `OPG=1`에 `O2=1`을 요구한다(`$(error)`).

## 6. bias를 첫 GEMM에 (`BFOLD=1`, `_bf`, `6ca7f7a`, `5afbfa3`)

**왜.** bias reset은 출력 자리마다 acc = bias를 쓰는 GEMM 한 바퀴다. 1×1 conv는 첫 입력 블록의 GEMM이 출력 자리를 한 번씩만 쓴다. 그래서 그 GEMM이 bias 줄에서 시작하면 reset 바퀴가 빠진다. 상한 측정(`EVTA_TIME_NO_BRESET`)으로 Resnet50Tv −0.23 ms였다.

**무엇을.**
- ISA: `bias_add`, `bias_base`(`hw_spec.h:399`). reset이 아닌 step이 acc[dst] 대신 acc[bias_base + it_out]에서 시작한다(dst의 acc 반쪽).
- HLS: 명령 word 위에 {bias_base, bias_add}(word 155 → 168 bit).
- RTL:
  - `sa_uexp`: bias_add 명령을 받을 때 bias_base를 옆 FIFO로 보낸다(`m_bb`, `:110`). step에는 {bf, of}(바깥 loop의 첫 step) 2 bit만 싣는다.
  - `sa_ctrl`: bias_base queue(4칸, `:273`)와, step을 내보낼 때의 주소 셈(첫 step = bias_base, 바깥 loop가 넘어가면 + 1).
  - `sa_ctrl:306`: acc 읽기 주소(bias ? src : bf ? baddr : dst)를 tag 첫 단에서 골라 따로 실어 보낸다(`tag_ra`).
  - `sa_rmw:81`: `RAI`면 그 주소를 그대로 쓴다.
  - weight run이 바뀌는지(newrun) 비교를 `sa_ctrl` 입력에서 `sa_uexp`의 출력 레지스터에 넣을 때로 옮겼다(`NR`, `sa_uexp:213`).
- vtalib: `evtaBiasFold()`(`B:1087`), `bfold`(`B:2106`): bias reset을 쓰는 1×1 conv(x가 안쪽인 `gemmop_1x1`)에서 reset GEMM을 빼고, 첫 입력 블록 GEMM 앞에 `VTASetBiasAdd`(`B:2544`). O2의 홀수 마지막 kernel은 + slot.

**timing을 맞추기까지.**

| 판 | GEMM WNS | 고친 것 |
|---|---|---|
| 첫 판(step마다 주소 12 bit) | −0.208 ns | `od` → `sa_ctrl` 비교 → tready → `od` CE 고리 |
| b2(옆 FIFO) | −0.215 ns | 같은 고리의 FIFO WE |
| b3(newrun을 `sa_uexp`로) | −0.147 ns | tag → 읽기 주소 3:1 → BRAM 주소 |
| b4(`tag_ra`) + AltSpreadLogic_medium | −0.041 ns | → 392.5 / 564.3 MHz |

- BF / NR / RAI는 기본 0이다. 0이면 새 비트가 상수 0이라 합성에서 빠지므로, 다른 판은 이전과 같은 회로다.

**확인.** RTL `run_g2sys.sh OPG=1 BF=1`(reset이 아닌 GEMM의 1/3에 무작위 bias_base): 고칠 때마다 seed 1–6 PASS. newrun을 옮긴 뒤에도 cycle 수가 같다. 시뮬레이터 bias 더하기 step 6,860개, 끔과 hash 같음. 보드 dump / hash. 같은 판에서 끔 / 켬 Resnet50Tv 11.38 → 11.10 ms.

**리뷰.**
- **중: bias_base queue는 4칸이고, 하드웨어 넘침 보호가 없다.**
  - "bias_add 명령은 FIFO보다 step이 많아 동시에 두 개를 넘지 않는다"에 기대고 있다. 시뮬레이션에서만 `ERR` 메시지를 낸다.
  - vtalib은 1×1 conv의 첫 블록 GEMM에만 쓴다. step이 tile 화소 × kernel 수로 많다.
  - step이 몇 개뿐인 bias_add 명령을 많이 넣는 쓰임은 하드웨어를 고치지 않으면 안 된다.
- **중: bfold는 "첫 입력 블록 GEMM이 tile의 모든 자리를 한 번씩 쓴다"에 기댄다.**
  - `gemmop_1x1_xinner`(it_out = kernel)에서만 참이다. 조건 `Gemm1x1XInner()`로 가린다.
  - GEMM을 나누는 방식을 바꾸면 조용히 틀린다. 시뮬레이터 `k2_conv_test`로 잡을 수 있다.
- **중: bias 줄 주소는 dst의 acc 반쪽에서 읽는다.** vtalib은 반쪽마다 bias 줄을 같은 자리에 둔다(`biasAt`, `+ h × ACC_MEM_ENTRY`). 이 배치를 바꾸면 RTL과 맞지 않는다. HLS C 모델과 시뮬레이터도 같은 규칙으로 고쳤다.

## 7. 1×1 weight를 GEMM과 겹쳐 받기 (`EVTA_WGT_PP`, `5afbfa3`)

**왜.** 큰 1×1 conv는 group마다 weight 전부를 블록 0과 함께 받았다(`wgtAll`). 다음 group의 weight는 이번 group의 마지막 GEMM 뒤에야 받을 수 있어, LOAD와 GEMM이 줄을 섰다. layer4_1 conv1은 run 210 µs = weight 115 + GEMM 94 µs였다.

**무엇을(`B:2266` ~ `B:2274`).**
- `wgtAlt`: group이 둘 이상이고 K2 짝, 입력 블록이 짝수인 `wgtAll` conv다.
- weight를 짝마다(kernel마다 2 entry) thread 칸의 ring 3칸에 한 짝 앞서 받는다(`wSlotG`, `[slot][kernel][c, c + 1]`). 짝 j+1의 칸은 짝 j−2가 쓰던 칸이다. 그 GEMM은 두 step 앞이라 inp2 token(§3)으로 끝나 있다.
- `wChain`(`B:2271`): group 경계에서 inp2 token을 거두지 않고 다음 group에 넘긴다(`B:2578`). 마지막 짝 step에서 다음 group의 첫 짝을 받는다. `ahead`일 때만이다.
- 묶음 크기 `EVTA_WGT_PP_Q`(기본 2 = 짝 하나).

**거친 길.** 큰 묶음(32–64 블록)은 긴 LOAD 하나가 load queue에서 뒤의 작은 입력 LOAD들을 막아 효과가 없었다(210 → 207 µs). 묶음 4 / 8 / 16도 클수록 느렸다. 짝 하나가 가장 빨랐다([resnet50_optimization.md](resnet50_optimization.md) §5.19).

**확인.** 시뮬레이터 `k2_conv_test`에 Resnet50 layer3·4 1×1 꼴 넷을 더했다. 끔 / 켬, K2 / O2 조합, 묶음 4가지가 같은 hash, 남은 token 0이다. 보드 7개 모델 dump가 끔과 같다. Resnet50Tv 11.62 → 11.10 ms(`_bf` 판).

**리뷰.**
- **중: 안전 주장(R ≥ L + 2, group 경계 넘기)이 §3의 token 셈에 기댄다.** 시뮬레이터는 명령을 하나씩 돌려서 순서 문제(덮어쓰기)를 보이지 않는다. 그래서 이 확인은 보드 dump뿐이다. load / compute 순서를 바꾸는 다음 기능에서는 다시 따져야 한다.
- **중: group이 하나인 conv는 대상이 아니다.** `wgtKeep`(다음 tile 호출에서 weight 재사용)을 지키려는 것이다. layer3 conv1(1024 → 256, group 1)은 그대로 weight 22 µs를 기다린다. tile이 하나인 conv는 `wgtKeep`가 의미가 없으니 넣을 수 있다.

## 8. 시간 측정 스위치 (결과는 틀림)

| 스위치 | 자리 | 하는 일 | 상한 측정 |
|---|---|---|---|
| `EVTA_TIME_STORE_NOWAIT` | `B:3035` | group의 STORE 뒤 compute가 기다리지 않음(`=2`: conv의 마지막 STORE token도 없음, `=3`: `cmd_queue.h` `Synchronize`의 run 끝 STORE 장벽도 없음) | §5.15, §5.23 |
| `EVTA_TIME_INP2_ANY` | `B:2355` 근처 | weight를 블록마다 같은 자리에 받는 conv에도 inp2 token | §5.15 |
| `EVTA_TIME_NO_BRESET` | `B:2134` | 1×1 conv의 bias reset GEMM을 뺌 | §5.18 |
| `EVTA_TIME_BATCH2` | `B:5129`(commit 안 함) | conv를 입력 높이 두 배로, 임시 버퍼에서 | §5.20 |
| `EVTA_TIME_NO_POOL` | `B:2929`(commit 안 함) | conv + pool의 pool reset / ALU 패스를 뺌 | §5.21 |

**리뷰.**
- **하: `EVTA_TIME_BATCH2`의 임시 버퍼는 크기별로 하나씩 남고 풀지 않는다.** 시간 측정에만 쓰니 그대로 둔다.
- **하: 스위치가 기본 경로 안에 `if`로 들어 있다.** 재는 실행에만 쓰이니 이름에 `TIME`을 붙여 구분한다(지금 규칙).

## 9. 시험

| 시험 | 무엇을 | 결과 |
|---|---|---|
| `X/rtl/tb/run_g2sys.sh ASYNC=1 K2=1 O2=1 PK=1 OPG=1 [BF=1]` | HLS compute RTL + `gemm_2clk_bd`를 C 모델과(page 무작위, bias_add 무작위) | OPG 4 seed, BF 6 seed, OPG만 회귀 4 seed PASS |
| `X/rtl/tb/run_store_dma.sh RES=1` | store residual(무작위 인자, read 지연) | 6 seed PASS |
| `L/tests/run_o2_test.sh` + `k2_conv_test`(`EVTA_REQUANT=1 EVTA_BIAS_RESET=1`) | 시뮬레이터 conv: K2 / O2, page, bias 합치기, weight ring | 모든 조합 같은 hash, 남은 token 0 |
| `L/tests/run_epi_test.sh` | epilogue와 store residual | 66경우 × 7방식 0 differ |
| 보드 `o2cmp.sh` | 7개 모델 conv dump 1,267개, 판 / 스위치 끔 대 켬 | 0 differ |
| 보드 `hash.sh` | 4개 모델 300장 출력 hash | 같음 |

## 10. 위험 모음

| 무게 | 위험 | 대응 |
|---|---|---|
| 상 | `_sr` 첫 전체 배치의 lane 15 틀림, 원인 모름 | 새 배치마다 보드 dump 비교(지켜 옴) |
| 중 | chain의 첫 LOAD token 꼴이 다른 기능에 따라 바뀜 | chain 켠 채 dump 비교 |
| 중 | inp2 token 셈("두 step 앞")에 wgtAlt / wChain이 기댐 | load / compute 순서 바꾸면 다시 따짐 |
| 중 | `StPend st[3]` 넘침 검사 없음 | 검사 넣기 |
| 중 | page 1에서 ALU → abort(틀린 출력은 아님) | 새 epilogue 넣을 때 확인 |
| 중 | bias_base queue 4칸, 하드웨어 넘침 보호 없음 | 1×1 첫 블록 GEMM에만 씀 |
| 중 | bfold는 첫 블록 GEMM이 모든 자리를 한 번 쓴다는 것에 기댐 | `Gemm1x1XInner()` 조건, 시뮬레이터 시험 |
| 중 | 층별 시간은 chain이 꺼진 채 잼 | 처리량 표와 섞지 않음 |
| 하 | 시간 측정 스위치가 기본 경로에 있음 | 이름 규칙 |
| 중 | STORE pool: emit 수와 x / y가 어긋나면 멈춤, 하드웨어 검사 없음(§11) | vtalib이 `ConvPool`에서만 만듦 |
| 중 | STORE pool 줄 버퍼 64 entry(§11) | vtalib `ptw <= 64` |
| 중 | 쓰기 QoS 레지스터는 보드 전체의 것이고 프로세스가 끝나도 남음(§13) | 실행 파일마다 다시 씀, `EVTA_AFI_QOS=keep` |
| 중 | lane 둘: 두 lane의 STORE가 같은 DRAM 영역을 쓰면 순서가 뒤바뀜, 하드웨어 검사 없음(§14) | vtalib이 half 하나에 드는 STORE에만 `par`를 붙임 |
| 중 | lane 둘: `par`가 붙은 STORE가 실제로 두 half에 걸치면 lane 0이 틀린 entry를 읽음(§14) | vtalib `Store2D`의 half 검사 한 곳 |
| 중 | lane 둘: 403 / 580 MHz 배치가 아직 없음(§14) | 클럭이 맞는 판이 나올 때까지 `SYS_BIN`은 `_sp` |
| 중 | incremental 배치는 pblock을 넘겨 셀을 놓을 수 있음(§15) | 스크립트의 `PROHIBIT`과 끝의 `CHK Y219` 줄 |
| 중 | run 끝 겹치기: tail 상태마다 replay 기록이 따로 생김(§16) | `EVTA_REPLAY_MB` 한도, 넘으면 기록하지 않고 돎 |
| 상 | 미리 묶기: `VTAInputNextReady(1)` 뒤에 main이 입력 메모리를 바꾸면 옛 그림이 들어감(§17) | 공통 main은 같은 입력을 되풀이할 때만 부름. 새 main은 API 주석의 규칙을 지킬 것 |
| 중 | 미리 묶기: hook이 pool mutex를 잡은 기다림 안에서 불림(§17, 멈춤 버그가 났던 곳) | hook에서 alloc하지 않음 |
| 중 | 탭 건너뛰기와 bias 합치기(`_bf`)의 조건이 서로 다른 곳에 있음(§18) | KH ≥ 2 대 1×1이라 겹치지 않음 |
| 중 | fc 짝 step: 자리 표와 명령 루프가 같은 식을 두 번 씀(§19) | `EVTA_RES_CHECK=1` |

## 11. max pool을 STORE에서 (`SPOOL=1`, `_sp`, `c7d8cbf`, 12-13 더함)

**왜.** conv0 + maxpool의 pool은 ALU MAX 패스 5개였다(장당 0.42 ms, GEMM과 차례로). vtalib만으로는 줄일 수 없었다(ALU MAX는 값 둘씩, STORE는 SRAM을 건너 읽지 못함; [resnet50_optimization.md](resnet50_optimization.md) §5.21).

**무엇을.**
- `X/rtl/store_dma.v` `POOL`(`g_pool`): STORE 명령의 빈 비트 [191:160](`VTAMemInsn.spool`: tile 폭 / 높이, 3 × 3 여부, halo)이 있으면, W engine이 그 명령의 첫 burst를 꺼낼 때 pool reader가 conv tile을 줄 순서로 읽는다.
  - A: entry를 받는다.
  - B1, B2: 가로 max 3(2)개를 내고 emit 열만 남긴다.
  - C: 줄 버퍼(64 × 128 bit LUT RAM)에서 그 열을 읽는다.
  - D: 세로 max를 내고, emit 줄이면 pq(16)에 넣는다.
  - W engine은 pool burst의 beat를 out_mem 대신 pq에서 rd 파이프라인(`rd_q`, `qd`)으로 받아 fq에 넣는다. 그래서 residual 경로(`g_res`)는 그 beat를 그대로 지난다(`ren` 0).
- 줄 버퍼 규칙: emit 줄이면 가로 max를 쓰고(3 × 3은 그 줄이 다음 창에도 듦), 아니면 max를 쓴다. 창 첫 줄(tile 첫 줄, 2 × 2의 짝수 줄)은 −128로 읽는다. 없는 칸이 −128이라 relu가 없어도 맞다.
- vtalib `B` `evtaStorePool`, `sPool`(conv_kernel 머리):
  - `rqConv`(GEMM이 int8을 out에)로 돈다.
  - pool reset과 ALU 패스(`!sPool`), acc pool 영역(`poolP`)이 빠진다.
  - pool conv도 `ppOk`(out 두 page)를 쓴다.
  - STORE는 kernel마다 `VTASetStorePool(cfg)` + conv tile(`kOff(f)`)이다.
- 시뮬레이터 `sim_driver.cc` `RunStore`가 같은 pool을 한다.

**확인.**
- `run_store_dma.sh POOL=1 [RES=1]`: 무작위 pool 명령 약 절반. seed 12개 PASS, 기존 판 회귀 3개 PASS.
- `tests/run_spool_test.sh`: K2 / O2 × 6경우, ALU 방식과 같은 hash, CPU maxpool 0 differ.
- 보드 `_sp` 403 판: dump 1,267개와 300장 hash가 `_bf` 판과 같다. Resnet50Tv 11.11 → 10.45 ms.

**리뷰.**
- **중: pool reader는 "tile의 emit 수 = y_size × x_size"에 기댄다.** pq에서 꺼내는 beat 수는 AW burst 길이로 정해진다. 그래서 vtalib이 tile 폭 / 높이와 x / y를 어긋나게 주면 STORE가 멈추거나(pq가 비어 기다림) 다음 명령에 남은 entry가 섞인다. 하드웨어에는 검사가 없다. vtalib은 `ConvPool`의 `pth`, `ptw`, halo로만 만든다.
- **중: 줄 버퍼 64 entry를 넘는 폭은 vtalib이 막는다(`pool->ptw <= 64`).** RTL은 j를 6 bit로 세서 넘으면 겹쳐 쓴다.
- **하: 처음 시험에서 pool 파이프라인 valid 비트에 reset이 없어 X가 `pq_n`으로 번져 멈췄다.** 고쳤다. testbench에 전체 watchdog(5 M cycle)을 넣어, 명령을 받지 않는 멈춤도 이제 보고한다.
- **하: 통상 배치로는 GEMM이 −0.075 ns 아래로 가지 않았다.** `_bf` 판에서 incremental로 403 / 580을 맞췄다. 다음 판도 같은 기준 판에서 이을 수 있지만, HLS가 다시 스케줄되면 셀 이름이 바뀌어 80 % 조건을 넘지 못한다(`_opg` 판 기준이 그랬다).

## 12. DRAM 처리량 시험 (`hwtest/drambench`, `f01001b`, 12-14 ~ 15 더함)

**왜.** STORE와 LOAD가 포트 한계에 얼마나 가까운지를 모델 실행 시간에서 떼어 재야 했다([resnet50_optimization.md](resnet50_optimization.md) §5.24). GEMM 없이 LOAD / STORE 명령만 든 run을 돌려 GB/s를 낸다.

**무엇을.**
- `vtabundles_xcmpl/hwtest/drambench.cpp`: vtalib 없이 `/dev/mem`으로 명령을 직접 쓴다(`rawtest2.cpp`와 같은 방식). 명령은 비트 자리로 만든다. 그래서 vtalib 판과 무관하다.
- 한 run은 명령 n개와 2n개로 두 번 돈다. 처리량은 (2n의 byte − n의 byte) ÷ (2n의 시간 − n의 시간)이다. 시작 / fetch / 끝의 고정 시간이 빠진다.
- 종류: `w` weight LOAD, `i` 입력 LOAD, `s` STORE, `r` residual을 더하는 STORE, `p` / `q`는 `s` / `r`에 `par` 비트를 붙여 out half를 번갈아 쓴다(`drambench.cpp:149`, §14의 lane 둘 시험). 대문자는 배경으로 같이 돈다.
- `DRAMBENCH_CHK=1`(`drambench.cpp:188`, 12-15): run 전에 대상 버퍼를 0xA5로 채우고, 시간 초과 때 STORE마다 DRAM에 닿은 byte 수를 낸다.
- `run_drambench.sh`: bitstream을 올리고 기본 경우들을 차례로 돈다.

**확인.**
- `_sp` 판: weight LOAD 10.22, 입력 LOAD 6.35, STORE 5.33, residual STORE 3.93 GB/s(§5.24).
- `DRAMBENCH_CHK`로 §14의 첫 `_s2` 판에서 lane 1이 0 byte를 쓴 것을 가려냈다(half 0의 STORE는 모두 닿음).

**리뷰.**
- **하: 명령 큐가 512개라 종류마다 250개까지다.** 넘기면 fetch가 막혀 두 종류가 동시에 돌지 않는다. 프로그램은 막지 않고 주석에만 있다.
- **하: 시간 초과 뒤에는 bitstream을 다시 올려야 한다.** `run_drambench.sh`가 그 경우에서 멈추고 알린다.

## 13. HP 포트의 쓰기 QoS 0 (`EVTA_AFI_WQOS`, 12-15, 작업 트리)

**왜.** residual STORE가 포트 한계의 74 %에 머물고, 입력 LOAD와 겹치면 STORE가 2.81 GB/s로 떨어졌다. DDR controller가 QoS 4 이상의 쓰기를 "기다리면 급해지는 줄"로 다뤄, 읽기 사이에 쓰기가 끼어들며 방향을 자주 바꾸기 때문이었다([resnet50_optimization.md](resnet50_optimization.md) §5.25).

**무엇을.** `L/lib/zcu102/pynq_driver.cc:236` `SetAfiQos`.
- 전: 포트마다 값 하나를 읽기(`0x08`)와 쓰기(`0x1C`) 레지스터에 같이 썼다.
- 지금: 읽기 `q[4]`와 쓰기 `w[4]`를 따로 둔다. EVTA 1개인 판은 `w[1] = w[3] = 0`이다(`:256`; HP1은 STORE, HP3은 `_s2` 판의 lane 1 쓰기). 읽기는 7 그대로다.
- `EVTA_AFI_WQOS=<hp0>,<hp1>,<hp2>,<hp3>`은 쓰기 값만 바꾼다. `EVTA_AFI_QOS`는 전처럼 읽기와 쓰기를 같은 값으로 한다. `keep`은 레지스터를 건드리지 않는다.

```cpp
    } else if (nEvta == 1) {
      w[1] = w[3] = 0;   // the single EVTA's store ports
    }
    ...
      r[0x08 / 4] = q[i];
      r[0x1C / 4] = w[i];      // was q[i]
```

**확인.** `_sp` 판, bitstream과 bundle은 그대로, 실행 파일만 다시 빌드.
- drambench: residual STORE 3.94 → 4.92 GB/s, 입력 LOAD와 겹친 STORE 2.81 → 4.85 GB/s.
- 처리량: Resnet50Tv 10.448 → 10.320 ms(−1.2 %), Resnet18 4.418 → 4.408, MobileNetV2Tf 4.953 → 4.936 ms. 결과 class 같음, conv dump 500개 checksum 같음.

**리뷰.**
- **중: 이 레지스터는 PS의 것이라 프로세스가 끝나도 남고, 보드를 같이 쓰는 다른 프로그램의 HP1 / HP3 쓰기에도 적용된다.** EVTA 실행 파일은 시작할 때마다 자기 값을 다시 쓴다. 다른 사용자의 설계가 HP1 쓰기에 높은 QoS를 기대하면 값을 되돌려야 한다(`EVTA_AFI_WQOS=7,7,7,7`).
- **하: EVTA 4개 판의 값(0, 7, 7, 0)은 읽기와 쓰기를 같이 둔 채다.** 쓰기만 따로 재 보지 않았다.

## 14. STORE lane 둘 (`ST2=1`, `_s2`, 12-15, 작업 트리)

**왜.** STORE는 out entry를 사이클마다 하나(16 byte) 읽어 포트 하나로 쓴다(5.33 GB/s). out 버퍼는 32 × 32 GEMM(O2) 때부터 half 둘, 곧 따로 떨어진 BRAM 둘이다. 두 half를 같은 사이클에 하나씩 읽어 포트 둘로 쓰면 STORE가 두 배가 된다([resnet50_optimization.md](resnet50_optimization.md) §5.26). out 두 page(`OPG`)와는 무관하다. page는 half 안의 주소 한 비트다.

**무엇을.**
- `X/rtl/store_dma2.v`(새 파일): `store_dma` 둘(lane)과 그 앞의 나눔 회로다.
  - 나눔 회로: 명령을 하나 받아 `pop_prev_dep`이면 g2s token을 꺼내고, lane의 FIFO(16칸씩)에 넣는다.
    - `par`(명령 비트 241)가 있고 pool STORE가 아니면 lane = 그 STORE의 half(SRAM 주소 비트 11).
    - 아니면 lane 0에 혼자 넣는다. lane 1이 빌 때까지 기다리고, 그 명령이 끝날 때까지 lane 1에 아무것도 주지 않는다(`excl`).
  - token: `push_prev_dep`이 있는 명령마다 "그때까지 lane 0, lane 1에 준 명령 수"를 적어 둔다. 두 lane이 그만큼 끝내면 s2g token을 낸다. token 앞의 STORE가 모두 DRAM에 있다는 뜻은 lane 하나일 때와 같다.
- `X/rtl/store_dma.v:87` `insn_done`: 명령 하나의 쓰기 응답이 모두 오면 한 번 뛴다. lane 1은 pool reader 없이(`POOL` 0) 만든다.
- `X/rtl/gemm_2clk_bd.v:370` `st_out1`: half 1의 읽기 주소를 lane 1이 읽는 사이클에는 lane 1의 것으로 바꾼다.

```verilog
    wire [OA-1:0] sra1 = !st_out1_en ? sra : OPG ? {st_out1_addr[DW+4], st_out1_addr[DW+2:4]} : st_out1_addr[DW+2:4];
    always @(posedge clk) begin
      s0r <= om0[sra]; s0q <= s0r;
      s1r <= om1[sra1]; s1q <= s1r;      // was om1[sra]
```

- `X/scripts/vivado.tcl` `VTA_STORE_2L`: lane 1의 쓰기는 `axi_smc1`(weight LOAD와 같이)을 지나 HP3으로, residual 읽기는 새 `axi_smc3`을 지나 HP2로 간다. Makefile `ST2=1`은 `STHP1`, `LOAD2P`, `O2`가 있어야 한다.
- vtalib `Q:243`: STORE의 out entry가 모두 half 하나에 들면 `par`를 붙인다. `Q:260` `Store2()`는 bitstream 이름의 `_s2_` 또는 `EVTA_STORE2=0|1`로 정한다.

```cpp
    if (Store2() && !(spool_ >> 31 & 1) && src_memory_type == VTA_MEM_ID_OUT) {
      const uint32_t H = VTA_ACC_BUFF_DEPTH / 2, n = x_size * y_size;
      if (n == 0 || src_sram_index / H == (src_sram_index + n - 1) / H) insn->pad_1 |= 1ull << 49;
    }
```

**같이 고친 것.** `store_dma.v:407`: 명령이 끝났는지를 `answered >= 명령의 burst 수`로 비교했다. 두 카운터는 32 bit라 bitstream을 올린 뒤 burst 2^32개를 넘으면 돌아서, 그때 걸쳐 있는 명령의 token이 오지 않는다. 차의 부호 비트로 비교하게 바꿨다(`tq_d[31]`). 시험으로 찾은 것이 아니라 읽다가 찾았다. 2^32개는 STORE만 5.33 GB/s로 쉬지 않고 약 55분 보낸 양이다(4 KB burst 기준 계산). run 스크립트는 실행마다 bitstream을 다시 올려 카운터가 0에서 시작한다.

**확인.**
- `rtl/tb/run_store_dma2.sh`(xsim): 무작위 명령 300개씩. 기본 판 seed 4개, `RES=1 POOL=1` seed 6개 모두 PASS(par 217–242개, pool 94–105개, token마다 그 앞의 쓰기가 DRAM 모델에 있는지 검사).
- 같은 testbench의 속도 시험: 두 half에 256 byte 8줄씩, `par` 있음 15.88, 없음 10.45 byte / cycle. residual 포함 12.92.
- 보드 359 MHz 판과 378 MHz 판: drambench STORE 5.33 → 10.64 GB/s, residual STORE 4.91 → 5.31–5.34 GB/s. conv dump 500개 checksum이 `_sp` 판과 같다(`EVTA_STORE2=0`도 같음). 멈춘 run 0.

**리뷰.**
- **중: 두 lane의 STORE는 서로 다른 DRAM 영역을 써야 한다.** lane 1의 명령이 먼저 받은 lane 0의 명령보다 앞서 끝날 수 있다. 같은 주소를 쓰면 나중 것이 이긴다는 순서가 깨진다. 하드웨어에는 검사가 없다. vtalib의 conv 출력은 kernel마다 출력 블록이 half 하나에 있어 겹치지 않는다. residual 읽기도 같은 규칙이다(다른 lane이 아직 쓰지 않은 곳을 읽으면 안 됨).
- **중: `par`가 붙었는데 entry가 두 half에 걸치면 틀린 값을 쓴다.** lane 0은 half 1을 `st_out1`이 쉬는 사이클에만 바르게 읽는다. 검사는 vtalib `Store2D` 한 곳이다. 명령을 직접 만드는 시험 프로그램(`drambench` `p` / `q`)은 x × y ≤ 2048을 스스로 지킨다.
- **중: 403 / 580 MHz에 맞는 배치가 아직 없다.** LUT가 70.3k → 79.1k(+8.8k)로 늘고, 울타리(불량 행 아래) 안 CLB가 89.2 → 94.5 % 찼다. 같은 클럭에서 얻는 1.0–4.3 %보다 클럭 손해가 크다(§5.26). 클럭이 맞기 전에는 `SYS_BIN`으로 쓰지 않는다.
- **하: lane 1에는 pool reader가 없다.** pool STORE는 lane 0에 혼자 들어간다(전과 같은 속도). conv0 + pool의 STORE는 장당 한 층이다.
- **하: 나눔 회로의 명령 수 카운터는 16 bit, token 표는 16칸이다.** 동시에 걸쳐 있는 명령은 FIFO 16 + 16칸으로 묶여 있어 넘지 않는다. FIFO 깊이를 키우면 같이 봐야 한다.

## 15. 불량 행을 피하는 배치 스크립트 (`incr_impl.tcl`, `impl_var.tcl`, 12-15, 작업 트리)

**왜.** 이 보드의 PL은 SLICE Y219 행이 고장이다. 설계는 pblock(`pb_below_y219`, `CONTAIN_ROUTING`)으로 그 아래에 가둔다. 그런데 §14의 첫 `_s2` bitstream은 lane 1이 멈췄다. incremental 배치(`read_checkpoint -incremental`)와 그 뒤의 `phys_opt_design`이 pblock을 넘겨 셀을 놓았기 때문이다.

| 판 | Y219 행의 셀 | Y219 행에서 꺾이는 net |
|---|---|---|
| 처음부터 배치(`v_Explore`) | 0 | 0 |
| incremental, 금지 없음(`v_incr_bf`) | 218 | 245 |
| incremental, SLICE만 금지(`w_bf`) | 0 | 9 |
| incremental, SLICE만 금지(`w_rt`, `w_sp`) | 0 | 0 |
| incremental, SLICE + BRAM + DSP 금지(`x_bf`) | 0 | 0 |

- `v_incr_bf`의 218개는 `axi_smc1`과 store lane 1의 셀이었다.
- `w_bf`의 9개는 행 위쪽에 놓인 BRAM 하나(`RAMB36_X5Y44`)로 가는 net이었다. 그 net만 다시 배선해도 6개가 남았다.

**무엇을.** 두 스크립트 모두 `open_checkpoint` 바로 뒤에 site를 금지한다.

```tcl
set_property PROHIBIT true [get_sites -regexp {SLICE_X\d+Y(219|2[2-9]\d|[3-9]\d\d)}]
set_property PROHIBIT true [get_sites -regexp {(RAMB36_X\d+Y(4[3-9]|[5-9]\d|\d{3})|(RAMB18|DSP48E2)_X\d+Y(8[6-9]|9\d|\d{3}))}]
```

끝에서 Y219 행의 셀 수와 그 행 tile에 PIP이 있는 net 수를 `CHK Y219 cells <n> nets <n>`으로 낸다. 둘 다 0이어야 보드에 쓴다.

**리뷰.**
- **중: 기준 checkpoint에 이미 금지 자리에 놓인 셀이 있으면 incremental이 그 자리를 다시 쓴다.** `w_bf`를 기준으로 한 `x_wbf_ro`는 BRAM이 그대로 남아 net 9개가 다시 나왔고, `x_wbf`는 배치 초기화에서 오류로 끝났다. 기준은 Y219가 깨끗한 판만 쓴다.
- **하: 금지 범위의 숫자(SLICE Y219, RAMB36 Y43, RAMB18 / DSP Y86)가 `fence_y219.xdc`의 pblock 범위와 따로 적혀 있다.** pblock을 바꾸면 같이 바꿔야 한다. incremental이 왜 pblock을 넘기는지는 밝히지 못했다.
- 전에 incremental로 만든 `_sp` 기본 판(`rt_v_incr2`)은 다시 확인해 0 / 0이었다.

## 16. run 끝의 STORE를 다음 run과 겹치기 (`EVTA_RUN_TAIL`, 12-15, 작업 트리)

기능과 측정은 [resnet50_optimization.md](resnet50_optimization.md) §5.27에 있다. 여기는 코드와 위험만 적는다.

**바뀐 곳.**

| 파일 | 내용 |
|---|---|
| `include/zcu102/cmd_queue.h` | `TailOn` / `TailTake` / `TailSet` / `DrainTail`, `Synchronize`의 store 장벽 건너뛰기(`sync_keep_`),<br>replay key에 tail 붙이기, `Replay.tout_n` / `tout_info` / `store_bufs`, `WaitPendingFor`의 tail 검사 |
| `include/zcu102/dat_queue.h` | `PrependStorePops`(run의 첫 명령 앞에 store token을 받는 NOP) |
| `lib/Bundle/VTABundle.cpp` | `conv_kernel`: group 시작의 `VTATailTake`, `tailPop`, 입력 LOAD를 thread 0 weight LOAD 뒤로(`inpLate`),<br>마지막 group의 `VTATailSet` |
| `lib/zcu102/api.cc`, 두 `runtime.h`,<br>`lib/simulator/runtime.cc` | `VTATailOn` / `VTATailTake` / `VTATailSet`(시뮬레이터는 항상 꺼짐) |

**token 순서가 맞는 까닭.**
- compute → load token은 서로 구별되지 않는다. 먼저 온 token을 먼저 받는다.
- `tailPop`(앞 run의 store token을 받고 load에 token을 하나 줌) 앞에 주는 token은 thread 0의 reset token 하나뿐이다.
- 입력 LOAD 앞에서 token을 받는 LOAD도 thread 0의 첫 weight LOAD 하나뿐이다.
- 그래서 입력 LOAD가 받는 token은 `tailPop`의 것이거나 그 뒤의 것이다. 앞 run의 STORE가 끝나기 전에는 입력 LOAD가 시작하지 않는다.

**위험.**

| 위험 | 지금의 방어 | 남은 것 |
|---|---|---|
| 기록과 다른 tail 상태에서 replay | tail(token 수, page)이 replay key에 들어감 | key가 늘어 기록 수가 늘 수 있음(`EVTA_REPLAY_MB` 한도) |
| CPU가 STORE 중인 버퍼를 읽음 | `WaitPendingFor`가 `DrainTail`을 부름.<br>버퍼를 모르면 항상 기다림 | conv 명령을 만드는 도중(token을 넘겨받은 뒤) CPU가 앞 출력을 읽는 경로는 없다고 보았음(검사: hash 300장) |
| 다음 run이 out의 같은 page에 씀 | 넘겨받은 token을 group의 pending STORE로 넣어 기존 page 규칙을 그대로 씀 | out page가 아닌 mode는 page 0의 STORE로 적어 넘김(12-16, 아래) |
| out page가 아닌 다음 run | conv: thread 0의 reset 앞에서 받음(12-16, 아래; 앞: group 시작).<br>그 밖: `Synchronize`가 첫 명령 앞에 받는 NOP을 넣음(reloc의 명령 번호도 옮김) | 없음 |
| run이 FINISH로 끝난 뒤 STORE가 계속 돎 | 기록할 때(첫 장)만 그렇다. 다음 run의 입력 LOAD는 token을 기다림 | STORE 중 `RunStart`가 쓰는 레지스터는 같은 값(0)임 |

**검사.** 300장 출력 hash 4개 모델 차이 0, conv dump 500개 md5 같음, 모델마다 1,000장 멈춤 없음, PC 시뮬레이터 시험 2개 통과.

**12-16: out page와 상관없는 규칙(`EVTA_RUN_TAIL_ANY`, `EVTA_RUN_TAIL_PRE`, [resnet50_optimization.md](resnet50_optimization.md) §5.31).**

```cpp
// 주는 쪽. 앞: tailKeep = closeOut && ahead && pp && opgOn && ...
const bool tailPg = pp && opgOn;
bool tailKeep = closeOut && ahead && (tailPg || tailAny) && ...;   // tailPg가 아니면 info: STORE는 page 0, 다음 page 1

// 받는 쪽. 앞: tailInp가 아니면 group 시작에서 모두 pop
if (tailPreOn && fromPrev && tokIn && !(res && res->add)) tailPreN = tn;   // 지금 pop하지 않음
auto tailPreAt = [&](uint32_t t) {          // thread 0의 첫 reset 바로 앞
  if (!tailPreN || t != 0) return;
  VTADepPush(vtaCmdH, 2, 1);                // weight LOAD가 받을 token (bias LOAD 또는 NOP에 붙음)
  for (k < tailPreN) VTADepPop(vtaCmdH, 3, 2);   // 다음 compute 명령(reset)이 STORE를 기다림
};
const bool inpLate = (tailInp || tailPre) && channelIdx == 0 && ...;   // 입력 LOAD를 weight LOAD 뒤로
```

- 주는 쪽이 맞는 까닭: out page를 쓰지 않는 group은 `outOff`가 0이라 GEMM, ALU, STORE가 모두 out의 page 0만 쓴다. 한 run 안의 앞 group들이 남긴 STORE는
  그 mode에서는 다음 group 시작에서 이미 받았으므로 마지막 group의 것만 남는다.
- 받는 쪽이 맞는 까닭(token 순서): compute가 load에 주는 token은 차례로 ① `tailPreAt`의 것, ② thread 0 reset의 것, ③ 다음 thread reset의 것이다.
  load가 받는 차례는 ① thread 0의 weight LOAD, ② 첫 입력 LOAD, ③ 다음 thread의 LOAD다. ②와 ③은 STORE token을 받은 뒤에 나오므로 입력 LOAD와
  다음 thread의 LOAD(depthwise는 thread마다 입력을 읽는다)는 STORE 뒤에 시작한다. weight LOAD가 없는 group(weight가 남아 있음)은 ①을 NOP이 받는다.
- reset 앞의 bias LOAD는 acc에만 쓴다. reset과 GEMM은 token 뒤다. reset이 없는 conv(bias를 첫 GEMM에)는 `tailPreAt`이 token을 받는 NOP을 만들고 그 NOP이 ②를 준다.

| 위험 | 지금의 방어 | 남은 것 |
|---|---|---|
| thread 0의 reset 앞에 out을 쓰는 compute 명령이 생김 | 지금은 bias LOAD와 uop LOAD뿐 | `conv_kernel`에 reset 앞 명령을 더할 때 `tailPreAt` 위치를 다시 볼 것 |
| ALU epilogue의 residual LOAD(자기 token) | `res && res->add`이면 `tailPre`를 쓰지 않음 | 없음 |
| out page를 쓰지 않으면서 out의 page 1을 읽는 STORE | 지금은 없음(page 1은 `outOff`로만 씀) | 새 STORE mode를 만들 때 |
| replay key | tail(token 수, info)이 key에 들어감. 변수는 기록할 때만 읽음 | 없음 |

- 검사: 기본 설정 6개 모델과 `EVTA_OUT_PAGE=0` 3개 모델의 conv dump md5 차이 0, 두 설정에서 1,000장 × 3 모델 멈춤 없음, 300장 hash 4개 모델 차이 0.
  PC 시뮬레이터에서는 run 끝 겹치기가 꺼져 있어 이 경로를 시험하지 못한다.

## 17. 다음 장의 conv0 입력을 미리 묶기 (`EVTA_INPUT_PRE`, 12-15, 작업 트리)

기능과 측정은 [resnet50_optimization.md](resnet50_optimization.md) §5.28에 있다. 여기는 코드와 위험만 적는다.

**바뀐 곳.**

| 파일 | 내용 |
|---|---|
| `Q` | `SetPreWaitHook`, `WaitPending` 맨 앞에서 hook을 한 번 부름(`pre_wait_hook_`) |
| `L/lib/zcu102/api.cc`, 두 `runtime.h`,<br>`L/lib/simulator/runtime.cc` | `VTASetPreWaitHook`(시뮬레이터는 0을 돌려줌: 꺼짐) |
| `L/include/Bundle/VTAInputInt8.h` | `VTA_INPUT_NEXT`, `VTAInputNextReady(ready, src)` |
| `B` | `InputStream.wr`(실제로 쓰는 버퍼) / `first`(첫 run의 줄 수), `InputPre`, `inputPreHook`,<br>`preprocess_conv0pack_stream`이 미리 묶은 줄을 넘겨받음, `convolution_wo_tr_impl`이 hook을 걺 |
| 공통 main 15개 | `m.run()` 앞에 `VTAInputNextReady(1)`(같은 입력을 되풀이할 때만) |

**핵심 코드(`Q` `WaitPending`).**

```cpp
if (pend_chain_ && pre_wait_hook_) {       // chain으로 이어진 run들이 도는 중
  void (*h)(void *) = pre_wait_hook_;
  pre_wait_hook_ = nullptr;                // 한 번만
  h(pre_wait_ctx_);                        // CPU가 다음 장의 줄을 묶음(EVTA는 돌고 있음)
  if (!pending_) return;                   // hook 안에서 기다림이 끝났으면 그만
}
```

**버퍼 둘을 번갈아 쓰는 규칙.**
- bundle의 packed 입력 버퍼(`buf`)와 vtalib이 만든 같은 크기의 버퍼(`alt`)가 있다. conv0은 `InputStream.wr`이 가리키는 쪽을 읽는다.
- `otherFree`: 지금 conv0이 읽는 버퍼가 아닌 쪽을 EVTA가 더는 읽지 않는다는 표시다. 그 버퍼를 읽은 conv0 뒤에 기다림(`WaitPending`)이 한 번 있었으면 참이다.
- replay 기록은 버퍼 주소마다 따로 생긴다(conv0 기록이 둘).
- 넘겨받는 조건: bundle 버퍼, 입력 주소, 모든 인수(모양, pad, stride, `rowsPer`)가 미리 묶을 때와 같아야 한다. 다르면 버리고 처음부터 묶는다.

**위험.**

| 무게 | 위험 | 지금의 방어 | 남은 것 |
|---|---|---|---|
| 상 | main이 `VTAInputNextReady(1)`을 부른 뒤 입력 메모리를 바꾸면 옛 그림이 들어감 | main은 같은 입력을 되풀이할 때만 부름.<br>eval main(그림이 매번 다름)은 부르지 않음 | 규칙이 API 주석에만 있음.<br>카메라 입력에 쓰려면 `src`를 주고 그 메모리를 다음 `run`까지 그대로 둬야 함 |
| 중 | hook이 `VTABufferAlloc` 안에서 불림(pool mutex를 잡은 채 기다림).<br>hook에서 다시 alloc하면 멈춤(실제로 났던 버그) | 두 번째 버퍼는 conv0 호출이 만들고 hook은 쓰기만 함 | hook에서 mutex를 잡는 vtalib 함수를 부르지 말 것(주석) |
| 중 | 미리 묶은 줄을 다른 conv0이 받음 | 인수와 주소를 모두 비교 | 한 thread에 streamed conv0이 둘인 모델은 미리 묶지 않음(크기가 다르면 건너뜀) |
| 중 | 미리 묶는 CPU 시간(Resnet 0.44 ms)이 남은 run보다 길면 CPU가 결과를 늦게 읽음 | 세 모델에서 모든 줄(`=2`)이 첫 줄만(`=1`)보다 느리지 않았음(§5.28 표) | DeiT(패치 임베딩 768채널)는 켜고 끈 차이가 0.1 ms(66.63 / 66.76 ms) |
| 하 | CMA 버퍼 하나 더(Resnet 0.7 MB) | `EVTA_INPUT_PRE=0` | – |

**검사.** conv dump 500개 md5 같음(미리 묶은 장 포함), 300장 출력 hash 4개 모델 차이 0(eval main: 이 경로를 타지 않음), 1,000장 연속 멈춤 없음. 버리는 경로(인수가 다른 경우)는 시험하지 않았다.

## 18. conv0의 0인 탭 건너뛰기, packed 줄에 입력 여러 줄 (`EVTA_TAP_SKIP`, `-vta-conv0-rows`, 12-15, 작업 트리)

기능과 측정은 [resnet50_optimization.md](resnet50_optimization.md) §5.29에 있다.

**바뀐 곳.**

| 파일 | 내용 |
|---|---|
| `B` | `gemmop_mxn.tap_skip_`(uop를 만들 때 그 kernel 줄을 건너뜀), `convTapSkipScan`(filter에서 0인 줄 찾기),<br>`conv_kernel`이 입력 블록(짝)마다 mask를 넣음 |
| `lib/Backends/VTA/VTASave.cpp` | `-vta-conv0-rows`, `Conv0Pack.R / nT / D`, `writeConv0PackFilter`, 호출 인수에 `rowsPer` |
| `L/lib/Bundle/CPUBundle_generic.cpp` | `Conv0PackDims.R`, `conv0packRows`의 줄 R개 루프와 NEON 경로 `tblR` |
| `L/include/Bundle/VTABundle.h`,<br>`VTAInputInt8.h` | `VTA_CONV0_ROWS`, pack 함수들의 끝 인수 `rowsPer = 0` |
| `include/Backends/VTA/VTASchedules.h` | R = 4 / 3 모양의 schedule 두 줄(기본 bundle에는 쓰이지 않음) |

**탭 건너뛰기가 맞는 까닭.**
- packed conv0의 kernel 줄 수는 ceil(KH / s)다. KH = 7, s = 2면 4줄 × 2 = 8칸인데 원래 kernel은 7줄이라 한 칸의 weight가 모두 0이다.
- weight가 0인 GEMM step은 acc에 0을 더한다. 빼도 결과가 같다.
- mask는 filter 버퍼를 직접 읽어 만든다(컴파일러가 알려 주는 것이 아니다). K2 짝 step은 두 블록 모두 0일 때만 뺀다.
- 모든 줄이 0이면 빼지 않는다(reset이 첫 GEMM에 있을 수 있다).

**위험.**

| 무게 | 위험 | 지금의 방어 | 남은 것 |
|---|---|---|---|
| 중 | bias를 첫 GEMM에 넣는 판(`_bf`)에서 첫 step이 빠짐 | bias 합치기는 1×1 conv에만 쓰고, 탭 건너뛰기는 KH ≥ 2에만 씀 | 두 조건이 다른 곳에 있음 |
| 중 | filter가 실행 중에 바뀌는 호출(matmul)에서 mask가 낡음 | streamed 첫 conv(상수 filter)에서만 scan | scan 조건(`stream && !dw`) 한 곳 |
| 하 | `tap_skip_`가 uop 기록의 비교 키에 들어가 기록이 늘어남 | conv0 하나뿐 | – |
| 중 | `-vta-conv0-rows`: 컴파일러(`getConv0Pack`)와 vtalib(`Conv0PackDims`)의 KH2 / CO 식이 따로 있음 | R = 4 / 3 bundle의 분류 결과와 confidence가 기본과 같음(보드) | conv dump는 층 모양이 달라 비교하지 못함.<br>기본 0이라 bundle은 그대로 |
| 하 | `-vta-conv0-rows`는 더 느려서 쓰지 않는 옵션임 | 기본 0, 설명서에 적음 | conv0에 LOAD / GEMM 겹침이 생기면 다시 잼 |

**검사.** 탭 건너뛰기: conv dump md5 같음, 300장 hash 차이 0. `-vta-conv0-rows`: Resnet50Tv / Resnet18(R = 4), MobileNetV2Tf(R = 3) 100장 결과와 confidence 같음.

## 19. fc를 짝 step으로 (`EVTA_FC_PAIR`, 12-15, 작업 트리)

기능과 측정은 [resnet50_optimization.md](resnet50_optimization.md) §5.30에 있다.

**바뀐 곳.** `B`만: `fcPairOn`, `fcPairPos`, `gemm_fc_pair`, `fc_evta_core_pair`, `fullyconnected_evta_packed`의 입력 / 출력 복사와 replay key.

**핵심 코드.**

```cpp
VTAUopLoopBegin(cmdh, p->cin_ / 2, 0, 1, 2);        // 입력 짝마다: inp +1 entry, wgt +2 entry
for (uint32_t i = 0; i < p->hi_; i++)               // 출력 블록 둘 × 입력 블록 둘
  VTAUopPushO2(cmdh, p->acc_ + i, 0, w(i), w(i) + 1, 1);
if (p->lo_ > p->hi_)                                // 홀수면 남은 블록 하나 × 입력 블록 둘
  VTAUopPushK2(cmdh, p->acc_ + p->hi_, 0, w(hi_), w(hi_) + 1);
```

**자리 규칙.**
- 입력: `b.in`에 짝수 블록들을 먼저, 홀수 블록들을 뒤에 둔다. 앞 반은 inp entry의 아래 half, 뒤 반은 위 half로 LOAD한다.
- weight: DRAM 배치는 그대로([출력 블록][입력 블록])다. 묶음의 앞 반 블록은 wgt 아래 half, 뒤 반은 위 half의 같은 entry에 LOAD한다.
- 출력: 묶음마다 앞 반은 acc 아래 half, 뒤 반은 위 half다. STORE는 아래 자리들, 위 자리들 순서로 쓰고 CPU가 `fcPairPos` 표로 제자리에 옮긴다.

**위험.**

| 무게 | 위험 | 지금의 방어 | 남은 것 |
|---|---|---|---|
| 중 | weight −128: O2 step은 DSP 패킹이라 −127로 잘림 | load가 모든 weight를 잘라서 넣는 판(`_o2pkh`)이라 plain step도 같은 값을 씀.<br>300장 hash가 앞 실행 파일과 같음 | `EVTA_RES_CHECK`의 기준(CPU)은 자르지 않음: −128이 있는 모델에서는 두 경로 모두 다르게 나옴(이 변경 전과 같음) |
| 중 | 자리 표(`fcPairPos`)와 명령을 만드는 루프가 같은 식을 두 번 씀 | 같은 함수로 nLo를 구함, 홀수 묶음이 세 모델에 모두 있음 | – |
| 하 | 홀수 CIN, CIN > 512는 plain step으로 감 | `fcPairOn` | – |
| 하 | 1×1 conv를 fc로 돌리는 경로(`saveEvtaConvAsFc`)도 같은 함수라 같이 바뀜 | MobileNetV2 / MobileNetV2Tf logits로 확인 | – |

**검사.** `EVTA_RES_CHECK=1`: Resnet50Tv(2048 → 1000), Resnet18(512 → 1000), MobileNetV2Tf(1280 → 1001) 차이 0. 300장 hash 4개 모델 차이 0. 시뮬레이터에는 `_k2` / `_o2` 판 감지가 환경 변수라 기본으로 plain step이 돈다(시뮬레이터에서 짝 경로는 시험하지 않았다).
