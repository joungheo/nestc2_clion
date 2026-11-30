# GEMM MAC 늘리기: 채널 묶기, 픽셀 묶기, 클럭 2배, 배열 2배·4배 (2026-11-29)

single EVTA의 systolic GEMM(`gemm_sa`: 16 × 16 DSP48E2, 256 MAC/cycle, 400 MHz)을 2·4·8배로 늘릴 때, 무엇을 묶을지 정하려고 한 일이다.
- **채널 묶기**: 한 step에 출력 채널 block C개(16 × C 채널)를 계산한다.
- **픽셀 묶기**: 한 step에 픽셀 P개를 계산한다.
- **만드는 방법**: DSP 하나에 두 개를 넣거나(packing), DSP를 2배 클럭으로 돌리거나, 배열을 여러 벌 둔다.

이 문서는 세 가지를 적는다. ① vtalib 배치 변경과 보드 확인, ② 모델별 성능 상한, ③ 하드웨어로 되는지(OOC 배치·배선과 시뮬레이션).

용어:
- step: GEMM이 매 cycle 하나씩 내는 `acc[dst] += inp[src] · wgt^T`.
- run: weight가 같은 step들. weight를 배열에 채우는 데 17 cycle이 걸리므로 run 하나는 최소 17 cycle이다.
- KS: acc / out 안에서 한 filter block의 출력 tile과 다음 block의 출력 tile 사이 간격(entry 수).
- OOC: out-of-context. 블록 하나만 따로 합성·배치·배선해 타이밍과 자원을 보는 것.
- WNS: worst negative slack. 가장 느린 경로의 여유 시간이다. 0 이상이어야 그 클럭에서 동작한다.

## 1. 결론

| 묶는 방법 | 하드웨어 | 성능 (상한) | 판단 |
|---|---|---|---|
| 클럭 2배 (DSP 800 MHz) | 안 됨. ZCU102(-2, VCCINT 0.85 V)의 DSP48E2 최대 클럭은 약 644 MHz(DS925) | - | 제외 |
| 채널 2개 = 배열 2벌(512 DSP, 묶기 없음) | OOC WNS +0.056 ns, LUT 13.5k | 픽셀 2개와 비슷하거나 낫다. VGG16은 가장 좋다 | 가능 |
| 픽셀 2개 = DSP packing(`gemm_sa_px`) | OOC WNS +0.104 ns, LUT 12.3k. x는 −127..127로 제한 | 채널 2개와 비슷하다. MobileNetV2·DeiT는 더 좋다 | 가능 |
| 4배 = 픽셀 2개(packing) × 채널 2개(배열 2벌), 512 DSP | OOC WNS +0.054 ns(Y219 아래), LUT 25.1k, BRAM 209. 시뮬레이션 PASS | 5개 모델 합에서 4배 중 가장 좋다 | **다음에 만들 것** |
| 8배 = 픽셀 2개(packing) × 배열 4벌(1024 DSP) | Y219 아래 영역에 DSP가 모자라 배치 실패(16단 cascade로 최대 약 880개). 영역 제한 없이는 WNS +0.035 ns, LUT 54.4k | 4배보다 5개 모델 합으로 약 11–15 % 더 준다 | 이 보드에서는 Y219 결함 행을 넘어야 해서 보류 |

- 같은 MAC 수면 효과는 어떤 축(픽셀 / 채널)을 고르느냐로 정해진다. 만드는 방법(packing / 배열)과는 상관없다.
- 만드는 방법은 비용(LUT, x 또는 weight를 −127..127로 제한)과 그 축에 필요한 vtalib 배치(채널 축은 KS)로 고른다.
- 2배라면 픽셀 packing(`gemm_sa_px`, DSP 그대로 256개, vtalib 변경 없음)과 채널 배열 2벌(DSP 512개, KS 홀수, x 제한 없음)이 성능으로 비슷하다(5개 합 36.9 대 38.1 ms).
- 4배까지 갈 생각이면 두 축을 섞는 것이 가장 좋고, 하드웨어도 된다. 픽셀은 DSP 안에서(packing), 채널은 배열 2벌로 한다.

## 2. vtalib: filter block 사이 간격 KS (`EVTA_ACC_KMOD`)

### 2.1 무엇이 필요했나

- 처음 생각은 "vtalib이 이웃 filter block 둘을 한 GEMM 명령에 넣는다"였다.
- 그런데 보드 dump를 보면 이미 그렇게 되어 있었다. 3×3 conv의 GEMM은 it_out = 그 thread의 filter block 수(2, 4, 16…), it_in = kx다.
- 묶을 수 있는 step 비율은 다음과 같다(filter block 수가 짝수인 명령 안의 step). 나머지는 reset과 depthwise, 그리고 홀수 block 수다.

  | 모델 | 비율 |
  |---|---|
  | Resnet18 | 97 % |
  | VGG16 | 98 % |
  | Resnet50 | 93 % |
  | DeiT | 57 % |
  | MobileNetV2Tf | 8 % |

- 앞서(11-29 오전) "명령 안에서는 5 %만 묶인다"고 한 것은 틀렸다. `gemm_pair_est.py`가 바로 옆 run끼리만 비교했기 때문이다. 같은 (kx, ky)의 다음 block run은 KH × KW run 뒤에 있다.
- 그래서 하드웨어가 한 명령 안의 it_out iteration a, a+1을 같이 돌리면 된다. 이를 위해 HLS GEMM loop는 it_out을 C씩 건너뛴다.
- 정말로 필요한 vtalib 변경은 acc 배치다. 채널 C개를 한 step에 쓰면 acc 두 곳 이상(dst, dst + KS, …)에 동시에 쓴다. BRAM 하나에는 RMW(읽고 더해 쓰기)가 cycle당 하나뿐이므로, 이 entry들이 서로 다른 bank에 있어야 한다.
  - bank = entry mod NB로 두면, KS % NB == P일 때 한 step의 P × C개 entry가 모두 다른 bank에 간다.
  - 채널 2개만이면 KS가 홀수다(NB = 2). 픽셀 2개 × 채널 2개면 KS ≡ 2 (mod 4)다.
- KS를 그냥 tile 크기 T = tile_h × tile_w로 두면 안 된다. T는 짝수인 경우가 많다(Resnet18 step의 71 %, VGG16은 100 %).

### 2.2 바꾼 것 (`vtalib-zcu102-systolic/lib/Bundle/VTABundle.cpp`)

- `evtaAccKStride(T)`: `EVTA_ACC_KMOD=M`(기본 0 = 끄기), `EVTA_ACC_KRES=R`(기본 M/2). KS는 T 이상이면서 KS % M == R인 가장 작은 값이다.
- `conv_kernel` 안의 acc / out 주소 가운데 filter block 간격이던 곳을 모두 KS로 바꿨다.
  - GEMM: `gemmop_mxn`·`gemmop_1x1`·`gemmop_dw`의 it_out dst factor. 새 필드 `out_kernel_factor_`이고, 0이면 T다.
  - reset, bias reset(`pushBiasReset`), bias ADD, SHR·MAX·MIN, depthwise shift(`pushDwShr`)
  - epilogue(크기 KS × nF), 곱한 add의 Y 영역, pool 두 단계의 kernel 간격, 잔차 LOAD(inp에도 같은 배치)
  - STORE: KS ≠ T이면 burst STORE 대신 kernel마다 STORE 하나
  - `pickNF`의 acc 용량 계산(padT를 KS로)
- 사이 entry(KS − T개)는 저장하지 않는다. ALU 단계는 그 위로도 지나가지만 결과에는 영향이 없다.

### 2.3 보드 확인 (single `_alux3` 400 MHz, `_sysx` 실행 파일, 한 실행 파일에서 변수만 바꿈)

- 실제로 간격이 바뀌었다. Resnet18 GEMM의 it_out dst factor가 196 / 49 / 448 / 289에서, `KMOD=2`이면 197 / 49 / 449 / 289, `KMOD=4`이면 198 / 50 / 450 / 290이 되었다.
- 결과가 같다. 7개 모델의 EVTA conv 출력(`EVTA_DUMP_CONV`)이 `KMOD=0`과 `2`, `0`과 `4` 모두 byte 단위로 같았다. 분류 결과도 같다.

  | 모델 | 비교한 출력 수 |
  |---|---|
  | Resnet18 | 40 |
  | Resnet50 | 106 |
  | Resnet50Tv | 106 |
  | VGG16 | 26 |
  | MobileNetV2 | 208 |
  | MobileNetV2Tf | 208 |
  | DeiT | 295 |

- 시간도 같다(오차 범위). 10번 평균을 번갈아 두 번 쟀다(ms).

  | 모델 | KMOD 0 | KMOD 2 | KMOD 4 |
  |---|---|---|---|
  | Resnet18 | 23.92 / 23.82 | 23.79 / 23.87 | 23.84 / 23.85 |
  | Resnet50 | 67.59 / 67.69 | 67.57 / 67.66 | 67.80 / 67.83 |
  | VGG16 | 7.09 / 7.12 | 7.11 / 7.11 | 7.10 / 7.10 |
  | MobileNetV2Tf | 12.89 / 12.89 | 12.91 / 12.91 | 12.93 / 12.93 |
  | DeiT | 34.57 / 34.59 | 34.54 / 34.52 | 34.65 / 34.69 |

  `KMOD=4`의 Resnet50·DeiT +0.2 ms(0.3 %)는 kernel마다 STORE를 하나씩 하기 때문일 수 있다.
- 기본값은 끄기다. 묶기 하드웨어가 생기면 켠다.

## 3. 하드웨어

### 3.1 클럭 2배
- DS925(Zynq UltraScale+ 데이터시트)의 DSP48E2 최대 클럭(모든 register 사용)은 -2 등급, VCCINT 0.85 V(ZCU102)에서 약 644 MHz다. 같은 -2 등급의 0.90 V 열은 775 MHz다.
- 지금 400 MHz의 2배인 800 MHz는 어느 쪽보다도 높다. 배열 주변의 fabric(x를 옆으로 넘기는 FF 사슬, mux / demux)도 그 클럭이어야 한다.
- 따라서 제외한다.

### 3.2 배열 여러 벌: `rtl/gemm_sa_mx.v`
- 구조: CA개의 배열이 inp(x)를 같이 받는다. 배열 j는 weight `w + j·WKO`를 쓰고 `acc[d + j·KS + i]`에 쓴다.
  - 각 배열은 `sa_array`(PX 0: 픽셀 1개) 또는 `sa_array_px`(PX 1: DSP 하나에 픽셀 2개)다.
- acc / out은 NB = P × CA개 bank로 나눈다(entry mod NB). bank마다 `sa_rmw`가 하나 있고, (j, i)에서 bank로 가는 crossbar가 있다.
  - crossbar 뒤에 register 한 단을 두었다. 처음 OOC(4배)에서 `tag → td + j·KS + i → bank 선택 → acc 주소`가 가장 느린 경로였다(−0.037 ns).
- weight는 같은 16개 wgt bank에서 배열마다 한 cycle씩 늦게 읽는다. 배열 j는 bank k를 g + k + j cycle에 읽는다.
  - 한 bank를 17 cycle에 CA번 읽으므로 포트 하나로 충분하다.
  - 그 대신 첫 latch가 CA − 1 cycle 늦다(`sa_ctrl` / `sa_ctrl_px`의 새 parameter `FX`, 기본 0이면 전과 같음).
- KS와 WKO는 명령마다 상수인 입력이다. 실제로 넣을 때는 uop / tag에 실어 보내야 한다. 지금은 명령 사이에 바뀌면 진행 중인 step이 틀린다.
- 검증: `rtl/tb/run_gemm_sa_mx.sh`(CA=1/2/4). 같은 무작위 프로그램을 `gemm_sa`에는 CA × (pair ? 2 : 1)개 uop로 펼쳐 넣고, 마지막 acc / out과 done / token 수를 비교한다.
  - 결과(최종 RTL): CA 2는 seed 5개와 입력 40 %를 비운(`GAP=40`) seed 2개, CA 4는 seed 5개가 모두 PASS다(acc / out 0개 틀림, done·token 같음). KS와 WKO도 무작위로 골랐다. CA 1은 crossbar register를 넣기 전 RTL로 seed 3개가 PASS였다.
  - mx의 cycle 수는 CA 2에서 `gemm_sa`의 약 1/28이다(펼친 uop가 매번 새 weight라 참조 쪽이 느림). 성능 숫자가 아니다.
- OOC: `rtl/syn/ooc_gemm_mx.tcl <PX> <CA> 2.5 <out> [fence]`(BRAM 포함, `syn/ooc_gemm_mx_mem.v`, 400 MHz). 비교용 앞 두 줄은 11-29 오전의 `ooc_gemm.tcl mem`이다.

  | 구성 | MAC | DSP | 영역 | WNS | LUT | FF | BRAM | 가장 느린 경로 |
  |---|---|---|---|---|---|---|---|---|
  | `gemm_sa` | 1배 | 256 | Y219 아래 | +0.065 | 6.4k | 12.3k | 206 | |
  | `gemm_sa_px`(픽셀 2) | 2배 | 256 | Y219 아래 | +0.104 | 12.3k | 19.7k | 207 | |
  | mx PX 0 CA 2(채널 2) | 2배 | 512 | Y219 아래 | +0.056 | 13.5k | 19.9k | 206.5 | |
  | mx PX 1 CA 2(픽셀 2 × 채널 2) | 4배 | 512 | Y219 아래 | +0.054 | 25.1k | 33.4k | 209 | `sa_rmw` 안(bank 3) |
  | mx PX 0 CA 4(채널 4) | 4배 | 1024 | 제한 없음 | +0.007 | 27.9k | 35.8k | 208.5 | `sa_rmw` 안 |
  | mx PX 1 CA 4(픽셀 2 × 채널 4) | 8배 | 1024 | 제한 없음 | +0.035 | 54.4k | 59.9k | 267 | 배열 안 CE 제어 |

  - CA 4는 Y219 아래 영역에서 `Some DSP area constraints are over utilized`로 배치하지 못했다. 그 영역의 DSP는 X7–X17 열 × 86행이고, 16단 cascade로 쓸 수 있는 것은 약 880개다.
  - 처음 CA 2 PX 1(crossbar 뒤 register 없음)은 −0.037 ns였다.
  - 지금 single 전체 설계(`_alux3_dw`)는 LUT 70.7k, BRAM 259다. 4배 GEMM은 GEMM 쪽이 LUT 약 +19k라, 합쳐 약 90k(Y219 아래 LUT 약 118k의 76 %)가 된다. 전체 배치·배선에서 맞는지는 아직 모른다.

## 4. 성능 상한 (`vtalib-zcu102-systolic/tests/gemm_scale_est.py`)

- 보드의 `EVTA_REPLAY_DUMP`(GEMM 명령과 uop)를 모델에 넣었다.
  - 모델: run M step은 max(M, 17) cycle이다.
  - 픽셀 P개: run 안의 step을 dst 순으로 놓고, dst·src가 연속인 것 P개씩 묶는다.
  - 채널 C개: 한 명령의 it_out iteration C개가 run 길이와 src 순서가 같으면 같이 돈다.
- 줄어든 GEMM cycle을 측정한 run 시간에서 뺐다. 그리고 그 run의 DMA(4.8 GB/s, 보드 최고 실측)와 ALU 시간 아래로는 내리지 않았다.
- GEMM이 DMA·ALU와 완전히 겹친다고 가정한 상한이다.
- 추론 1장 시간은 11-29 보드 측정값(Resnet18 23.87, Resnet50 67.64, VGG16 7.10, MobileNetV2Tf 12.89, DeiT 34.58 ms)에서 줄어든 EVTA 시간을 뺀 것이다.

| P × C (MAC 배수) | Resnet18 | Resnet50 | VGG16 | MobileNetV2Tf | DeiT | 5개 합 감소 |
|---|---|---|---|---|---|---|
| 1 × 1 (1) | 23.87 | 67.64 | 7.10 | 12.89 | 34.58 | 0 |
| 2 × 1 (2) | 15.66 (−34 %) | 49.47 (−27 %) | 6.14 (−14 %) | 10.11 (−22 %) | 27.75 (−20 %) | 36.95 |
| 1 × 2 (2) | 14.76 (−38 %) | 47.42 (−30 %) | 5.09 (−28 %) | 11.92 (−8 %) | 28.82 (−17 %) | 38.07 |
| 4 × 1 (4) | 11.73 (−51 %) | 40.92 (−40 %) | 5.68 (−20 %) | 8.80 (−32 %) | 24.28 (−30 %) | 54.67 |
| **2 × 2 (4)** | **10.80 (−55 %)** | **37.95 (−44 %)** | 4.60 (−35 %) | 9.62 (−25 %) | 24.82 (−28 %) | **58.29** |
| 1 × 4 (4) | 13.07 (−45 %) | 41.26 (−39 %) | 4.23 (−40 %) | 11.37 (−12 %) | 26.64 (−23 %) | 49.51 |
| 8 × 1 (8) | 10.04 (−58 %) | 37.19 (−45 %) | 5.56 (−22 %) | 8.21 (−36 %) | 23.04 (−33 %) | 62.04 |
| **4 × 2 (8)** | **9.10 (−62 %)** | **33.78 (−50 %)** | 4.47 (−37 %) | 8.53 (−34 %) | 22.80 (−34 %) | **67.40** |
| 2 × 4 (8) | 9.98 (−58 %) | 34.26 (−49 %) | 4.04 (−43 %) | 9.34 (−28 %) | 23.72 (−31 %) | 64.74 |
| 1 × 8 (8) | 13.05 (−45 %) | 40.66 (−40 %) | 4.19 (−41 %) | 11.22 (−13 %) | 24.99 (−28 %) | 51.97 |

- 채널 축은 run이 짧아도 반으로 준다. 여러 block의 weight를 같은 17 cycle에 채우기 때문이다. 그래서 VGG16(run의 87 %가 34 step 미만)에서 가장 좋다.
  - MobileNetV2는 depthwise(block마다 입력이 다름)와 홀수 block 수 때문에 채널 축으로는 잘 줄지 않는다.
- 픽셀 축은 run이 긴 Resnet, MobileNetV2, DeiT에서 좋다. stride 2인 conv는 src가 2씩 띄므로 묶이지 않는다.
- 두 축을 섞는 것이 4배(2 × 2)와 8배(4 × 2) 모두에서 5개 모델 합으로 가장 좋다.
- 4배에서 8배로 가도 5개 합으로 58.3 → 67.4 ms(약 15 %)만 더 준다. GEMM 밖의 시간(ALU, DMA, CPU)이 남기 때문이다.
  - 예: Resnet50의 GEMM 모델은 43.45 → 8.80 ms인데 EVTA 시간은 62.1 → 27.4 ms다.

## 5. 클럭을 낮추고 GEMM만 2배 클럭으로 돌리면, 그리고 multi4와 비교 (2026-11-29 오후)

- 클럭을 낮춰도 DSP 개수는 늘지 않는다. 그래서 1024개가 Y219 아래에 들어가지는 않는다.
- 대신 GEMM 배열을 2배 클럭으로 돌리면 8배를 DSP 512개로 만들 수 있다(256 × 2배 클럭 × packing 2 × 배열 2). 이것은 Y219 아래에 들어간다(512개 구성의 OOC는 3.2절).
- DSP48E2 최대 약 644 MHz(-2, 0.85 V)이므로 GEMM 클럭은 640 MHz 이하다. 그래서 기본 클럭(ALU, DMA 제어, GEMM issue)은 320 MHz 이하가 된다.
- 2배 클럭 배열은 weight를 고정하고 x를 빠른 클럭으로 번갈아 넣는 방식이 자연스럽다. 그러면 픽셀 축이 된다.
  - DSP 안에서 B1 / B2를 번갈아 쓰는 채널 축도 가능하다. 하지만 B1이 지금 weight 채우기 사슬이라 구조를 바꿔야 한다.
- 모델(`gemm_scale_est.py` `FB=`, `F=`, `RS=`):
  - GEMM cycle은 기본 클럭 단위로 센다.
  - 2배 클럭 배열은 P에 2를 곱하고, 채우기 하한은 빠른 클럭 17 cycle = 기본 8.5 cycle로 둔다.
  - run에서 GEMM을 뺀 나머지는 400 / FB배로 늘린다(`RS=1`, 비관적: DMA는 HP 클럭이라 실제로는 그대로다). `RS=0`이면 나머지를 그대로 둔다(낙관적).
  - CPU 시간은 그대로다.
- `0x0`은 GEMM 시간이 0인 한계다.

multi4 대비 fps(%). multi4 4개 동시 fps는 `_amul_dw` 값이다(evta_perf_latest.md §4): Resnet18 171.1, Resnet50 57.1, VGG16 505.7, MobileNetV2Tf 286.5, DeiT 43.9(multi4에는 ALU 확장 2 / 3단계가 없다).

| 구성 | DSP | Resnet18 | Resnet50 | VGG16 | MbV2Tf | DeiT |
|---|---|---|---|---|---|---|
| single 지금 400 MHz | 256 | 24 % | 26 % | 28 % | 27 % | 66 % |
| 400 MHz, 픽셀 2 × 채널 2 (packing + 배열 2) | 512 | 54 % | 46 % | 43 % | 36 % | 92 % |
| 400 MHz, 픽셀 4 × 채널 2 (가정: 1024 DSP) | 1024 | 64 % | 52 % | 44 % | 41 % | 100 % |
| 320 MHz + 640 MHz 배열, 픽셀 4 × 채널 2 (2배 클럭 × packing × 배열 2), 비관 | 512 | 56 % | 44 % | 36 % | 33 % | 85 % |
| 같은 구성, 낙관(`RS=0`) | 512 | 60 % | 49 % | 42 % | 38 % | 98 % |
| 400 MHz, **GEMM 시간 0** | - | 82 % | 62 % | 52 % | 61 % | 110 % |
| 320 MHz, GEMM 시간 0, 비관 | - | 76 % | 54 % | 42 % | 51 % | 95 % |

- **single EVTA 하나로는 GEMM을 아무리 빠르게 해도 CNN에서 multi4를 넘지 못한다.** GEMM이 0이어도 52–82 %다.
  - 남는 시간은 ALU(bias / requantize / epilogue / pool), DMA, CPU(전처리, depthwise 일부, fc 등)이다. multi4는 이것을 EVTA 4개와 CPU 4개로 나눠 돌린다.
  - DeiT만 넘을 수 있다(multi4에 ALU 확장이 없어서다).
- 클럭을 낮추고 GEMM을 2배 클럭으로 하는 구성은 400 MHz의 4배 구성보다 거의 낫지 않다. MAC은 2배지만 GEMM 밖이 느려지고, 2배 클럭 배열과 그 주변 fabric을 640 MHz에서 맞추는 위험이 크다.
  - 비관 모델이면 오히려 더 느리다(Resnet50 42.4 대 38.0 ms).
- multi4를 넘으려면 EVTA 수(ALU, DMA, CPU 병렬)는 그대로 두고 각 EVTA의 GEMM을 키워야 한다.
  - 예: multi4 각 EVTA에 픽셀 packing(`gemm_sa_px`, DSP 늘지 않음, LUT +6k / EVTA).
  - copy끼리의 DDR 경쟁 비율이 같다고 가정한 단순 환산(multi4 fps × single 시간 / 새 single 시간)은 다음과 같다. 4개 동시일 때 DDR 대역이 모자라면 이보다 작다.

    | 모델 | 지금 multi4 | 픽셀 packing | 픽셀 2 × 채널 2 (EVTA마다 512 DSP, 합 2048) |
    |---|---|---|---|
    | Resnet18 | 171 | 261 | 378 |
    | Resnet50 | 57 | 78 | 102 |
    | VGG16 | 506 | 585 | 780 |
    | MobileNetV2Tf | 287 | 366 | 384 |


### 5.1 다시 본 것 (같은 날 저녁): 8배가 살지 않는 까닭, DPU B4096과의 관계

- **multi4 + EVTA마다 배열 2벌은 자원이 모자란다.** buffer 총량은 늘지 않는다(bank로 나눌 뿐: 4배 OOC BRAM 206.5 → 209). 하지만 DSP 2048 / 2520, LUT는 multi4 167.9k + EVTA당 약 19k = 약 245k / 274k로 ALU 확장 3(287.9k)이 안 들어간 것과 비슷한 수준이다. 5절의 "multi4 각 EVTA에 P2C2" 제안은 접는다. 픽셀 packing만(+6k / EVTA)은 들어갈 수 있다.
- **B4096 하나가 우리 8배 구성과 같은 크기다.** 2,048 MAC / cycle을 DSP packing(DSP 하나에 곱 2개)과 DSP 2배 클럭으로 만든다(ZCU102 281 MHz). DPU S(B4096 1개)는 ResNet50 79.9 fps = 장당 12.5 ms, peak의 57 %다. 우리 single은 59 %(Resnet50 67.6 ms, 204.8 GOPS 중 121)인데, 8배로 키우면 26 % 근처로 떨어진다. MAC 8배를 살리는 구조가 있다는 증거다.
- **8배가 살지 않는 까닭 (Resnet50, single, 장당 ms):**

  | 부분 | 지금 | 8배(4 × 2) 모델 |
  |---|---|---|
  | GEMM(모델) | 43.45 | 8.80 (4.9배만 준다: 짧은 run의 채우기 하한, 묶이지 않는 step) |
  | run 안에서 GEMM과 겹치지 않는 나머지 | 18.65 | 18.65 (그대로 둠) |
  | run 밖(CPU, run 사이) | 5.54 | 5.54 |
  | 합 | 67.64 | 33.0 (multi4의 53 %) |

  - 나머지 18.65 ms 안: ALU 3.71 ms, DMA(4.8 GB/s) load 12.85 + store 2.19 ms. 이미지 한 장의 DMA는 72 MB(wgt 30.3, inp 29.8, out 10.5)로 weight 25.5 MB의 약 3배다(64 KB inp / wgt buffer라 다시 읽는다).
  - Resnet18은 GEMM 18.87, 나머지 3.12, run 밖 1.88 ms다.
  - DMA 대역을 2배(HP 포트 2개, 9.6 GB/s)로 해도 4배 / 8배 결과는 거의 같다(Resnet50 4 × 2 28.2 → 27.5 ms). 대역보다 tile 순서상 GEMM과 겹치지 않는 시간이 문제다.
- **클럭을 낮추고 GEMM만 2배 클럭으로 (DMA 9.6 GB/s, ALU는 느려지지 않는다고 본 경우 / 느려지는 경우, 장당 ms와 multi4 대비):**

  | 구성 (DSP 512) | Resnet18 | Resnet50 | VGG16 | MbV2Tf | DeiT |
  |---|---|---|---|---|---|
  | 400 MHz, 2 × 2 | 10.51 (56 %) | 37.67 (46 %) | 4.59 (43 %) | 9.62 (36 %) | 24.82 (92 %) |
  | 320 / 640 MHz, 4 × 2 | 9.17 (64 %) | 34.95 (50 %) | 4.65 (43 %) | 9.24 (38 %) | 23.34 (98 %) |
  | 같은 구성, 나머지 모두 400 / 320배 | 9.94 (59 %) | 39.63 (44 %) | 5.43 (36 %) | 10.53 (33 %) | 26.64 (85 %) |

  - 나머지의 대부분은 DMA 대기라 첫째 줄 쪽에 가깝다고 본다. 그러면 같은 DSP 512개에서 320 / 640 MHz가 400 MHz보다 Resnet에서 9–13 % 낫고 나머지는 같다. 기본 클럭 320 MHz는 ALU / LUT / Y219 타이밍 여유도 준다. 5절의 "거의 낫지 않다"는 DMA까지 느려진다고 본 비관 모델 때문이었다.
- **결론을 고친다:** GEMM은 B4096급(320 / 640 MHz, packing, 배열 2, DSP 512)으로 가는 것이 맞다. 그것만으로는 multi4를 넘지 못하고, 넘는 일은 GEMM 밖에 있다: run 안에서 GEMM과 겹치지 않는 시간(Resnet50 18.65 ms)과 run 밖 시간(5.54 ms). DPU S 수준(Resnet50 12.5 ms)이 되려면 이 둘이 합쳐 약 4 ms 아래로 내려가야 한다.

### 5.2 run마다 나머지 시간 나누기 (MobileNetV2Tf, Resnet50)

- dump의 명령으로 run 시뮬레이터를 만들었다(scratchpad `runsim.py`, 아직 tree에 없음): load / compute / store 모듈이 순서대로 돌고 token을 기다린다. 읽기 채널 하나를 load 모듈이 같이 쓴다. DMA 한 행 = max(바이트 / 5.1 GB/s, 300 ns) + 10 ns, LOAD 지연 300 ns, ALU 벡터 II 2.
- 보드 run 시간에 맞춘 오차(run별 절대 오차 합): MobileNetV2Tf 7 %, Resnet50 2 %(conv0 stream run 제외).
- 장당 ms(compute 모듈 기준):

  | | 측정 | GEMM | ALU | uop load | bias load | load 대기 | store 대기 |
  |---|---|---|---|---|---|---|---|
  | MobileNetV2Tf | 12.63 | 7.70 | 0.89 | 1.05 | 0.58 | 1.35 | 1.35 |
  | Resnet50 | 62.10 | 44.20 | 4.16 | 2.26 | 0.54 | 9.59 | 1.76 |

- **DMA 행마다 약 300 ns:** HLS `load_2d` / store가 행마다 `memcpy`를 끝내고 다음 행을 시작한다. 짧은 행이면 DDR 왕복 지연만큼 걸린다.
- **Resnet50 conv5, add가 붙은 1×1:** downsample + add(run 52)는 weight 2.1 MB를 256 B(entry 하나) 행 8,192개로(x 1, stride 64), expand + add(run 55, 58)는 1 MB를 4,096개로(x 1, stride 32) 읽는다. add가 없는 같은 모양(run 51)은 512-entry 행 8개라 752 µs, add가 붙은 run 55는 1748 µs다. load 대기 9.59 ms 중 7.28 ms가 conv5다. 왜 vtalib이 이 순서를 고르는지는 아직 보지 않았다.
- **MAC 8배에서 Resnet50:** GEMM 44.20 → 9.55 ms, 대신 GEMM 뒤에 숨던 load가 드러나 load 대기 9.59 → 18.43 ms(conv5 10.36).
- **재읽기**(같은 run에서 같은 주소 다시): Resnet50 inp 29.8 MB 중 13.2, wgt 30.3 중 4.7 MB. MobileNetV2Tf inp 8.4 중 1.0, wgt 5.0 중 0.5 MB.
- 바꿔 돌린 결과(장당 ms, run 밖은 고정):

  | 바꾼 것 | MbV2Tf 1배 | MbV2Tf 8배 | R50 1배 | R50 8배 |
  |---|---|---|---|---|
  | 그대로 | 12.89 | 9.62 | 67.64 | 42.89 |
  | DMA 행 지연 숨김(HW) | 11.56 | 7.98 | 58.72 | 31.84 |
  | wgt 행 이어 붙이기(SW, weight 배치) | 12.89 | 9.61 | 63.86 | 38.61 |
  | block 묶기(넓은 중간 tensor 없음) | 11.27 | 7.41 | - | - |
  | 행 지연 + uop + ALU 0 (+ 묶기) | 9.60 | 5.83 | 55.34 | 29.34 |

- MAC 8배에서 MobileNetV2Tf GEMM 7.70 → 3.34 ms 중 depthwise가 3.63 → 2.27 ms로 거의 줄지 않는다. DPU S(장당 3.7 ms)에 가려면 depthwise 전용 경로도 필요하다.
- 그림과 표: claude.ai artifact "MobileNetV2Tf Run 분해", "Resnet50 Run 분해"(모델마다 한 페이지: 네트워크 순서, block 하나의 데이터 흐름, run 안 시간표, 단계별 / run별 분해, 바꿔 돌린 표).

### 5.3 depthwise: DPU는 어떻게 하나, 우리 장치를 키우면 얼마인가 (2026-11-30)

**DPU (PG338 4.1 "DepthwiseConv (ALU)")**

- B4096의 2,048 MAC(PP 8 × ICP 16 × OCP 16)은 conv 배열이다. depthwise는 채널끼리 더하지 않아 ICP / OCP가 놀므로 이 배열을 쓰지 않는다.
- "In DPUCZDX8G, the depthwise conv is performed by the ALU engine, along with the pooling." 별도 엔진이다.
- ALU parallel은 1–PP(B4096은 1–8)이고 권장은 PP/2 = 4다. "The parallelism of depthwise convolution is half that of the pixel parallelism."
- 자원(B4096, PG338 표): ALU parallel 1 / 4 / 8에서 DSP 662 / 710 / 774, LUT 44.2k / 51.4k / 60.8k. 병렬 1 단계마다 DSP 16개다.
- 곱셈 수는 문서에 없다. 4 lane × 16 채널이고 DSP 하나가 곱셈 2–4개(packing, 2배 클럭)라면 cycle당 128–256개, 281 MHz에서 36–72 G/s다(추정).
- 우리: 지금 창 장치는 곱셈 48개 × 400 MHz = 19.2 G/s(LUT 1.3k, DSP 0). 3×3 창 전체(144개)면 57.6 G/s로 DPU 추정 범위 안이다.
- 정리: DPU도 큰 conv 배열 + depthwise 엔진이다. 우리 GEMM + 창 장치와 같은 짜임이고, 차이는 depthwise 엔진의 크기다.

**우리 장치를 키우면 (MobileNetV2Tf, run 시뮬레이터 `runsim_dw.py`, 장당 ms, 400 MHz, 1개 EVTA)**

- dump는 창 장치가 없는 `_alux3`라 depthwise가 대각 GEMM(출력 하나에 9 step)이다. 탭 GEMM의 cycle만 바꿨다: 지금 창 장치 s1 0.36 / s2 0.68배(`evta_dw_unit.md` §2 표), 3×3 창 s1 0.13 / s2 0.24배(입력 3행을 한 step에 읽어 출력 하나에 1 step, s2는 2 step, 행 채우기 포함). bias reset GEMM은 그대로다.
- 창 장치는 GEMM 배열이 8배가 되어도 그대로라고 두었다. 검산: 지금 창 장치 1배 11.39 ms, 보드 `_alux3_dw`(387.5 MHz) 11.6 ms.

  | 바꾼 것 | 1배 장당 | 1배 depthwise | 8배 장당 | 8배 DPU S 대비 |
  |---|---|---|---|---|
  | dump 그대로 (대각 GEMM) | 12.89 | 5.77 | 9.62 | 39 % |
  | 지금 창 장치 (곱셈 48) | 11.39 | 4.27 | 8.83 | 42 % |
  | 3×3 창 전체 (곱셈 144) | 10.74 | 3.62 | 8.18 | 45 % |
  | + 채널별 shift를 장치 안에서 (dw ALU 0) | 10.37 | 3.25 | 7.91 | 47 % |
  | + block 묶기 | 7.86 | 1.48 | 5.09 | 73 % |
  | + DMA 행 지연 숨김 + uop + ALU | 6.93 | 1.29 | 4.22 | 88 % |
  | (비교) 지금 창 장치 + 묶기 + 행 지연 + uop + ALU | 7.77 | 2.13 | 5.06 | 73 % |

- 3×3 창만으로는 1.5 ms(1배)밖에 줄지 않는다. depthwise의 GEMM은 0.88 ms가 되지만 load / store 대기가 0.9 → 1.85 ms로 늘어 DMA가 막는다(입력 3.9 + 출력 2.2 MB / 장).
- block 묶기가 있어야 3×3 창이 산다: depthwise 3.25 → 1.48 ms. 묶기는 expand 출력을 SRAM에서 dw로, dw 출력을 SRAM에서 project로 넘긴다는 가정이다. 56×56×144 tensor(452 KB)는 inp SRAM에 다 들어가지 않으므로 실제로는 행 띠(tile) 단위로 세 층을 이어 돌려야 한다(halo 다시 계산 포함). 그 비용은 넣지 않았다.
- 전부 + MAC 8배여도 장당 4.22 ms로 DPU S(3.70 ms)의 88 %다. 남는 것: GEMM 1.07(1×1), depthwise 1.04, conv0 입력 stream 0.88 ms(CPU 묶음 때문에 측정값 고정).
- 8배 없이 1배로는 6.93 ms(DPU S의 53 %)다. MobileNetV2에서 DPU S 한 개를 넘으려면 큰 GEMM, 3×3 depthwise 장치, block 묶기가 다 있어야 한다.

**Vitis AI 3.5 성능표:** `docs/ref/performance/DPU_AMD/dpu_performance_3.5.xlsx`(GitHub Xilinx/Vitis-AI v3.5 `docsrc/source/docs/reference/ModelZoo_Github.xlsx`). 열은 VEK280(C20B14CU1 @ 300 MHz)과 V70뿐이고 ZCU102 / ZCU104 / KV260 열이 없다. UG1354 3.5 "Performance"도 ZCU102·ZCU104·KV260·VCK190·VCK5000은 3.5에서 갱신하지 않았다고 하고 3.0 문서를 보라고 한다. 같은 모델의 양자화 정확도는 3.0과 같다(tf_mobilenetv2_1.0 0.6766, pt_resnet50 0.760). 그래서 ZCU102 DPU 성능이 3.5에서 나아졌다는 자료는 없고, 비교 기준은 3.0 표 그대로다.

## 6. 다시 하는 법

```bash
# 보드: 같은 실행 파일로 배치만 바꿔 dump 비교 (EVTA_ACC_KMOD=0|2|4)
sudo /bin/sh -c "EVTA_ACC_KMOD=2 EVTA_DUMP_CONV=<dir> hw/script/run_prof.sh -s _sys -n 1 Resnet18Test"
# 성능 상한 (EVTA_REPLAY_DUMP + EVTA_REPLAY_LOG=2의 EVTA_RUN 줄)
NINF=4 python3 vtalib-zcu102-systolic/tests/gemm_scale_est.py <dump dir>   # CFG="2x1 2x2 ...", F=17, BW=4800
# RTL (PC, vivado2020-build)
CA=2 vta-hw-zcu102-systolic/hardware/xilinx/rtl/tb/run_gemm_sa_mx.sh 1 2 3
vivado -mode batch -source rtl/syn/ooc_gemm_mx.tcl -tclargs 1 2 2.5 <out> [0 = no fence]
```
