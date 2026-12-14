# 12-11 ~ 12 코드 리뷰: run 잇기, STORE에서 residual, 겹치기, out 두 page, bias 합치기

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

2026-12-13. [evta_2b_rqa_code_review.md](evta_2b_rqa_code_review.md)가 gsi(commit `893d86b`, 12-11)까지 다뤘다. 이 문서는 그 뒤 코드를 다룬다.
- commit 6개(`6bc5708` ~ `5afbfa3`, 12-11 ~ 12)
- 아직 commit하지 않은 시간 측정 스위치 둘(`EVTA_TIME_BATCH2`, `EVTA_TIME_NO_POOL`)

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
