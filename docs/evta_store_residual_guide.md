# residual add를 STORE에서 하기 (`STRES=1`, `_sr`, `EVTA_STORE_RES`, 2026-12-11)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

Resnet 계열의 residual add를 compute에서 빼고, STORE가 DRAM에 쓰기 직전에 더하게 한 변경을 설명한다. EVTA의 LOAD / compute / STORE 모듈과 conv epilogue를 처음 보는 사람도 읽을 수 있게 썼다.

- 측정, 빌드 기록, 결과: [resnet50_optimization.md](resnet50_optimization.md) §5.13
- epilogue(conv 뒤 원소별 연산을 STORE 전에 하는 것)의 설명: [evta_epilogue_guide.md](evta_epilogue_guide.md)
- 코드:
  - 하드웨어: `vta-hw-zcu102-systolic/hardware/xilinx/rtl/store_dma.v`(`RES`), `rtl/gen_store_dma_bd.py`, `scripts/vivado.tcl`, Makefile `STRES`
  - vtalib: `vtalib-zcu102-systolic/lib/Bundle/VTABundle.cpp`(`convEpilogue`, `evtaStoreRes`), `include/zcu102/cmd_queue.h`(`SetStoreResidual`), 시뮬레이터 `lib/simulator/sim_driver.cc`
- 그림 생성 스크립트: [figs/gen_evta_stres_figs.py](figs/gen_evta_stres_figs.py)

목차
1. 한 줄 요약과 결과
2. 왜: residual에 든 시간
3. 무엇이 바뀌나 (그림 S1)
4. store DMA 안: burst 두 개를 맞추는 법 (그림 S2)
5. STORE 명령의 필드
6. tile의 시간 (그림 S3)
7. vtalib: 언제 쓰나
8. 두 path의 계산 순서 (그림 S4)
9. 검증
10. 남은 것

## 1. 한 줄 요약과 결과

conv는 residual 없는 그냥 conv로 돌고, 그 conv의 STORE가 같은 위치의 residual을 HP1로 읽어 byte마다 더하고 requantize해서 DRAM에 쓴다. residual LOAD, 단위 행렬 GEMM, 그 ALU pass가 compute에서 없어진다.

| 판 | 클럭 EVTA / GEMM<br>MHz | Resnet50Tv<br>ms | Resnet50<br>ms | Resnet18<br>ms | MobileNetV2Tf<br>ms |
|---|---|---|---|---|---|
| gsi | 395.6 / 568.8 | 15.06 | 15.56 | 6.39 | 5.84 |
| `_sr` | 390.0 / 560.5 | **14.24** | **14.20** | **5.25** | 5.86 |

- ms는 1장 처리량 시간(`THROUGHPUT 1`, 2번째 장부터)이고, 두 판을 번갈아 2번 잰 평균이다. EVTA 1개, 클럭당 1,024 MAC(32 × 32), OMP 1.
- 판: gsi = `..._dma2_w2i_st1_396mhz_g569_bn_k2_o2pkh_grqa_rq.bin`, `_sr` = `..._dma2_w2i_st1_sr_390mhz_g560_bn_k2_o2pkh_grqa_rq.bin`.
- 출력 byte가 gsi와 같아 정확도는 그대로다. Resnet50Tv는 float 76.15 %(ImageNet val 50,000장), 2b 이후 int8 판 75.50 %(val 앞 10,000장)다.
- VGG16(2.00 → 2.01)과 DeiT(68.9 → 68.9)는 residual conv가 없어 클럭 차이만큼만 바뀐다.

## 2. 왜: residual에 든 시간

gsi에서 시간만 재는 스위치로 잰 값이다(결과는 틀림).

| 바꾼 것 | Resnet50Tv<br>ms | Resnet18<br>ms |
|---|---|---|
| 지금(gsi) | 15.06 | 6.38 |
| 단위 행렬 GEMM만 뺌<br>(`EVTA_TIME_NO_RES_GEMM=1`) | 14.91 | 6.38 |
| residual을 모두 뺌<br>(`EVTA_RES_SKIP=1`, 그냥 conv) | 13.90 | 5.19 |

- 단위 행렬 GEMM 자체는 0.15 ms다. residual에 드는 1.2 ms의 대부분은 두 가지다.
  - tile마다 residual LOAD를 기다린다.
  - residual 자리(inp 위쪽 entry, 단위 행렬 weight) 때문에 schedule이 좁아진다.
- 처음 안은 residual을 DMA로 acc에 바로 LOAD하는 것이었다. 그런데 acc LOAD는 HLS compute 모듈이 직접 해서, 그동안 GEMM이 멈춘다(1장 약 1.1–1.4 ms). 그래서 더하기를 compute 밖으로 뺐다.

## 3. 무엇이 바뀌나

![그림 S1](figs/evta_stres_01_path.svg)

- **gsi(①):** conv 결과는 acc에서 requantize된다. 그 tile의 residual을 inp 위쪽 entry에 LOAD하고, 단위 행렬 weight로 GEMM해서 acc에 더한다. 그다음 requantize와 relu를 거쳐 out으로 가고, STORE가 DRAM에 쓴다.
- **`_sr`(②):** compute는 residual을 모른다. conv는 GEMM rq로 int8 v를 out에 쓰고 끝난다. STORE가 v를 DRAM에 쓰면서, 같은 offset의 residual r을 HP1의 읽기 채널로 읽어 더한다.
  - HP1은 STORE가 이미 쓰기에 쓰는 포트다(`STHP1`). 읽기 쪽은 놀고 있었다.
  - residual은 앞 layer의 출력이라 이미 DRAM에 있다(EVTA layout). 따로 미리 계산해 두는 것이 아니다.
  - DRAM에는 더한 결과 z만 한 번 쓴다. conv 출력 v를 DRAM에 썼다가 다시 읽는 일은 없다.
- **용어:**
  - acc는 32 bit 누산 SRAM, out은 int8 결과 SRAM이다.
  - STORE는 out을 DRAM에 쓰는 명령이고, 단위 행렬 GEMM은 입력을 그대로 acc에 더하는 GEMM이다.

## 4. store DMA 안: burst 두 개를 맞추는 법

![그림 S2](figs/evta_stres_02_store.svg)

residual도 burst로 읽는다. byte 하나씩 out과 시점을 맞추는 것이 아니라, 같은 길이의 burst 둘을 같은 순서로 보내고 그 사이를 FIFO로 잇는다.

- **AXI 용어:**
  - beat는 한 사이클에 오가는 데이터다. 여기서는 128 bit, out 한 줄(int8 16개)이다.
  - AW / AR은 쓰기 / 읽기 burst의 주소 채널, W / R은 데이터 채널이다.
- **① 주소를 먼저 보낸다.**
  - issuer는 STORE 명령의 행마다 burst 길이 L을 정하고, AW(out 주소)와 AR(residual 주소)을 같은 길이로 함께 보낸다.
  - L = min(남은 행 길이, out 주소의 4 KB 경계, residual 주소의 4 KB 경계). AXI burst는 4 KB 경계를 넘으면 안 된다. timing 때문에 이 min은 한 클럭 앞에서 register에 둔다(`m4k_r`).
  - 진행 중인 burst는 최대 16개다(`MAX_OUT`). AR이 데이터보다 먼저 나가므로 DDR 읽기 지연이 미리 흡수된다.
- **② 순서가 같으면 짝이 맞는다.**
  - 같은 ID의 R은 AR 순서대로 오고, W는 AW 순서대로 나간다.
  - 그래서 rf의 k번째 beat는 언제나 fq의 k번째 beat와 같은 offset이다. 주소를 비교하지 않는다.
- **③ FIFO가 시점 차이를 흡수한다.**
  - out에서 읽은 v는 fq(8칸)에, HP1 R로 온 r은 rf(16칸)에 들어간다.
  - 둘 다 head에 있을 때만 한 beat를 꺼낸다(`fq_pop`). residual이 늦으면 W가 잠시 늦을 뿐 값은 어긋나지 않는다.
  - rf가 12칸 이상이면 `rready`를 내려 읽기를 멈추고, 출력 FIFO cq(16칸)가 차면 꺼내기를 멈춘다.
- **④ 16 byte를 동시에 계산한다.** 6단 pipeline이라 매 사이클 한 beat가 나갈 수 있다. byte마다:
  - s = (v ≪ shlV) + (r ≪ shlT)
  - y = clip((s + rnd) ≫ shift, lo, hi). rnd 1은 2^(shift−1)을 더하고, rnd 2는 음수에서 1을 더 뺀다(GEMM / ALU의 rq와 같은 반올림).
  - z = clip(m2 ? (y + 2^(q2−1)) ≫ q2 : y ≪ q2, a2, b2). relu, 다음 scale로의 shift, clip이다.
- **in place도 맞다.** 같은 주소를 쓰기 전에 읽으므로, residual이 출력 buffer 자신이어도 된다.
- **명령이 residual을 쓰지 않으면(en 0)** AR을 내지 않고 전처럼 쓴다. `RES=0`으로 빌드하면 회로가 전과 같다.
- **자원(gsi → `_sr`):** LUT 64.9k → 68.8k, FF 91.4k → 93.2k. BRAM과 DSP는 같다.

## 5. STORE 명령의 필드

VTAMemInsn(256 bit)의 빈 비트를 쓴다. 다른 명령은 이 비트를 0으로 둔다(vtalib `NextInsn`).

| 비트 | 이름 | 뜻 |
|---|---|---|
| [159:128] | r_dram | residual 주소(dram_base처럼 16 byte 단위) |
| 192 | en | residual add 켬 |
| [195:193] | shlV | conv 쪽 shift, 0–7 |
| [198:196] | shlT | residual 쪽 shift, 0–7 |
| [200:199] | rnd | 반올림 0 / 1 / 2 |
| [204:201] | shift | 합의 오른쪽 shift, 0–15 |
| [212:205]<br>[220:213] | lo<br>hi | 첫 clip 범위(int8) |
| 221 | m2 | 두 번째 단계: 1 = 반올림 오른쪽 shift, 0 = 왼쪽 shift |
| [224:222] | q2 | 두 번째 shift, 0–7 |
| [232:225]<br>[240:233] | a2<br>b2 | 두 번째 clip 범위(int8) |

- vtalib은 명령을 기록해 두고 다시 쓴다(replay). 그때 r_dram도 dram_base처럼 buffer 주소에 맞춰 고친다(`ReplayReloc` field 1).

## 6. tile의 시간

![그림 S3](figs/evta_stres_03_tiles.svg)

- **gsi:** tile마다 residual LOAD가 그 tile의 GEMM 뒤에야 시작한다(inp 자리를 같이 쓴다). 그동안 compute가 기다리고, 단위 행렬 GEMM과 ALU pass를 더 한다.
- **`_sr`:** compute는 GEMM만 이어서 한다. residual 읽기는 STORE 안에 숨는다. 대신 STORE가 residual을 읽는 만큼 조금 느려진다.
- Resnet50Tv는 residual을 모두 뺀 상한(13.90 ms)까지 1.16 ms 가운데 0.82 ms(약 70 %)를 얻었다. 남은 0.34 ms는 STORE가 residual을 읽는 몫과 클럭 1.5 % 손해다.

## 7. vtalib: 언제 쓰나

`convEpilogue`가 아래를 모두 만족할 때만 STORE에서 더한다(`storeRes`). 아니면 전처럼 inp LOAD + 단위 행렬 GEMM으로 한다. 판단은 호출마다 자동이다.

| 조건 | 내용 |
|---|---|
| 판 | 이름에 `_sr_`와 `_rq`가 있다. PC 시뮬레이터는 늘 켬.<br>`EVTA_STORE_RES=0 / 1`로 끄고 켠다 |
| fusion | 컴파일러가 add를 conv epilogue로 붙였다(`-vta-fuse-residual`, `findResidualFusions`) |
| add | 하나이고 MUL이 없다(DeiT의 곱한 add는 빠짐) |
| add 앞 | 그냥 conv의 requantize와 clip |
| add 뒤 | requantize + clip, shift + clip, 반올림 shift + clip 가운데 하나(relu 포함) |
| 범위 | shlV, shlT ≤ 7, shift ≤ 15, q2 ≤ 7 |
| 기타 | conv batch(`gConvBatch`, attention head 묶음)가 아니다 |

| 모델 | 쓰나 |
|---|---|
| Resnet18 / Resnet50 / Resnet50Tv | residual conv 모두 |
| MobileNetV2 / MobileNetV2Tf | residual add 10개 모두(relu 없는 add) |
| DeiT | 아니다. residual add가 conv에 붙지 않고 `elemadd_evta`로 따로 돈다 |
| VGG16 | residual이 없다 |

- 시뮬레이터는 끝날 때 `EVTA sim: store residual adds N`을 찍는다.
- 시간만 재는 스위치(결과는 틀림): `EVTA_RES_SKIP=1`(residual을 빼고 그냥 conv), `EVTA_TIME_NO_RES_GEMM=1`(단위 행렬 GEMM만 뺌).

## 8. 두 path의 계산 순서

![그림 S4](figs/evta_stres_04_order.svg)

- add의 두 입력은 어느 쪽을 먼저 계산해도 된다. 나중에 계산되는 conv가 add를 맡고, 먼저 끝나 DRAM에 있는 쪽이 r이 된다.
- **byte가 같은 이유:** s = (v ≪ shlV) + (r ≪ shlT)는 v와 r에 대칭이다. 두 텐서는 각자의 scale로 이미 int8이다. 순서를 바꾸면 shlV와 shlT만 맞바뀐다.
- **비용도 같다:** 먼저 끝난 텐서를 DRAM에서 한 번 읽고, 나중 conv의 출력은 out에서 바로 온다.
- **누가 나중인지는 Glow IR 순서다.** `findResidualFusions`는 add 바로 앞에서 계산되는 conv에 add를 붙인다. downsample block에서 Glow가 downsample conv와 conv3 가운데 어느 것을 나중에 두든 같은 방식으로 된다. identity shortcut은 block 입력 x가 r인 한 가지뿐이다.
- **범위만 대칭이 아니다:** 컴파일러는 conv 쪽 shift를 8까지, residual 쪽을 6까지 받는다. STORE 필드는 둘 다 0–7이다. scale 차이가 크면 한 순서에서는 STORE로, 반대 순서에서는 단위 행렬 GEMM으로 갈 수 있다. 지금 모델들에는 그런 경우가 없다(shlV ≤ 3, shlT ≤ 2).
- **EVTA 하나에서는 두 path를 동시에 돌리지 않는다.** 명령을 차례로 실행하므로 한 path가 끝나야 다른 path가 시작된다.

## 9. 검증

- **RTL 시험(`rtl/tb/run_store_dma.sh`, `RES=1`):**
  - 명령의 반에 무작위 residual 인자를 주고, read slave의 지연과 멈춤도 무작위로 둔다.
  - 기준 모델과 byte마다 비교해서 out_mem 지연 1 / 2, 6 seed가 PASS다. `RES=0`도 전처럼 PASS다.
- **PC 시뮬레이터(`tests/run_epi_test.sh`):** 66개 경우(in place, Resnet50 / 50Tv의 꼴 포함) × 7 방식이 모두 0 differ다.
- **보드:**
  - 7개 모델의 EVTA conv dump 1,267개가 gsi와 같다.
  - Resnet50Tv / Resnet18 / Resnet50 / MobileNetV2Tf 각 300장의 출력 hash가 gsi와 같다. dump 없이 진짜로 겹쳐 돈 것이다(`EVAL_HASH=1`).

## 10. 남은 것

- **전체 배치의 lane 15 오류(원인 모름):**
  - `STRES=1` 첫 전체 배치는 361 / 519, 338 / 486 MHz로 낮춰도 출력이 틀렸다(VGG16 dump 52개 가운데 48개 다름).
  - 틀린 byte는 늘 블록의 채널 15였고 ±1–5이며, 돌 때마다 달랐다. store 경로를 꺼도 같았다.
  - gsi의 배치를 재사용한 incremental 배치(`scripts/incr_impl.tcl`, cell 92.6 % 재사용)로 만든 판은 맞다. 다음에 전체 배치를 하면 같은 문제가 다시 날 수 있다.
- **hold −0.006 ns:** store의 `w_rpar`(descriptor LUTRAM → register)에 남았다. 읽는 entry는 그 클럭에 쓰이지 않아 실제로는 해가 없다고 본다.
- **multi4에는 아직 없다.** multi4는 EVTA마다 HP 포트 하나를 LOAD와 STORE가 같이 쓴다. residual 읽기가 그 EVTA의 LOAD와 읽기 채널을 나누게 되므로, 넣기 전에 이득을 따로 재야 한다.
