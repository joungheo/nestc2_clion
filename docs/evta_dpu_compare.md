# EVTA와 AMD DPU 비교: ResNet50, MobileNetV2 (2026-11-22, 11-24 다시 잼)

ZCU102에서 우리 EVTA와 AMD의 DPU(Vitis AI의 NPU IP)를 **같은 float 모델, 같은 테스트 이미지**로 견준다.
여기에는 무엇으로, 어떻게 재었는지와 그 결과를 모두 적는다.
- 남은 일과 순서는 [evta_todo.md](evta_todo.md) §5에 있다.
- calibration 방법을 찾은 과정은 [evta_accuracy.md](evta_accuracy.md) §7에 있다.

**모든 bundle은 int8이고 보드의 EVTA 하드웨어(bitstream)에서 돈다.** "float"는 받은 원본 모델과 PC(onnxruntime)에서 잰 기준값을 말한다.
- 원본(float32, QAT는 uint8)은 PC에서 profile과 `model-compiler`로 int8 weight와 EVTA 명령 코드(bundle)로 바뀐다(§4.2).
- float와 int8의 차이가 양자화 손실이고, DPU 표의 float / quantized와 같은 구조다.

용어:
- **float / int8**: 32비트 실수 모델과 8비트 정수로 양자화한 모델.
- **calibration**: int8의 scale(실수 ↔ 정수 비율)을 정하려고 몇백 장을 float로 돌려 값의 분포를 모으는 일. 그 결과가 **profile**(YAML)이다.
- **top-1**: 가장 높은 점수의 클래스가 정답인 비율.
- **peak**: 곱셈기가 매 클럭 모두 일할 때의 이론 성능.
- **가동률**: 실측 GOPS / peak.

## 1. 요약

**지금(2026-12-17): 같은 float 모델(torchvision ResNet-50, TF-slim MobileNetV2), 같은 ZCU102.**

| 모델 | 구성 | 클럭당<br>MAC | 1장<br>ms | fps | GOPS | DPU S<br>대비 % | 가동률<br>% | ImageNet val top-1 %<br>float → int8 |
|---|---|---|---|---|---|---|---|---|
| ResNet50<br>(`Resnet50TvTest`) | DPU S (B4096 1개, 1 thread) | 2,048 | 12.51 | 79.92 | 653.6 | 100 | 57 | 76.1 → 76.0<br>(−0.1) |
| | **EVTA 1개** (single `_st03j`,<br>uint8 입력, §6.13) | 2,048 | **9.88** | **101.2** | **828** | **127** | 70 | 76.15 → 75.29<br>(−0.86) |
| | EVTA 4개 (multi4 `_rqa` 350 / 525 MHz,<br>int8 입력) | 2,048 | 44.8 | 89.2 | 729 | 112 | 68 | 같은 bundle |
| | (참고) DPU T (B4096 3개, 여러 thread) | 6,144 | – | 189.7 | 1,551 | 237 | 45 | – |
| MobileNetV2<br>(`MobileNetV2TfTest`) | DPU S | 2,048 | 3.70 | 270.0 | 178 | 100 | 15 | 70.13 → 67.67<br>(−2.46) |
| | **EVTA 1개** (single `_st03j`,<br>uint8 입력, §6.13) | 2,048 | **4.46** | **224.3** | 148 | 83 | 12 | 71.80 → 68.43<br>(−3.37) |
| | EVTA 4개 (multi4 `_rqa` 350 / 525 MHz,<br>int8 입력) | 2,048 | 10.52 | **380.1** | 250 | 141 | 23 | 같은 bundle |
| | (참고) DPU T | 6,144 | – | 764.4 | 503 | 283 | 15 | – |

- **구성:** EVTA 1개는 32 × 32 GEMM(1,024 MAC)이 밖 클럭 403.1 MHz의 약 1.44배인 579.4 MHz로 돈다. EVTA 4개는 16 × 16 GEMM 넷(1,024 MAC)이 525 MHz(밖 350 MHz)로 돈다. 클럭당 MAC은 DPU처럼 밖(데이터) 클럭 한 번에 2번 곱하는 것으로 센 값이다(DPU: 281 MHz, DSP 클럭 562 MHz).
- **1장 ms:** 그림 한 장이 들어가서 나올 때까지의 시간이다. DPU S와 EVTA 1개는 장끼리 겹치지 않아 1000 ÷ fps다. EVTA 4개는 copy 하나가 한 장에 쓰는 시간(4 × 1000 ÷ fps)이라 EVTA 1개보다 길다(16 × 16 GEMM, 네 copy가 DDR을 나눠 씀). DPU T는 여러 thread의 처리량만 있어 비웠다.
- **GOPS:** 1장 연산량을 양쪽 모두 우리 bundle 값으로 셌다(ResNet50 8.178 GOP, MobileNetV2 0.658 GOP). AMD 표는 8.2 / 0.6 GOP로 세어 DPU S를 655 / 163 GOPS로 적는다.
- **가동률** = GOPS ÷ peak다. peak는 DPU B4096 1개 1,151(3개 3,453), EVTA 1개 1,186.6(1,024 MAC × 2 × 579.4 MHz), EVTA 4개 1,075 GOPS(4 × 256 MAC × 2 × 525 MHz)다.
- **재는 범위:** EVTA 1개는 DPU 벤치마크와 같다(uint8 화소 → int8 변환, 실행, softmax / top-K가 시간 안, §6.13). EVTA 4개 값은 12-10에 미리 만든 int8 입력으로 잰 것이다([evta_perf_latest.md](evta_perf_latest.md)). uint8 입력으로는 다시 재지 않았다.
- **ResNet50은 EVTA 1개가 DPU S보다 27 % 빠르다. MobileNetV2는 EVTA 1개가 DPU S의 83 %이고, EVTA 4개가 141 %다.**
- **DPU T(B4096 3개)와 견줄 구성은 아직 없다.** 우리 쪽에서 MAC이 가장 많은 구성이 2,048이다. EVTA 4개는 DPU S와 같은 MAC 수의 다른 나눔으로 넣었다.
- **자원(EVTA 1개 대 B4096 1개):** LUT 69,694 대 53,540(130 %), BRAM36 303 대 257(118 %), DSP 605 대 562(108 %)다.
- **처음부터의 기록:** ResNet50은 맨 처음 판 632 ms에서 9.88 ms가 됐다(§6.14, [resnet50_optimization.md](resnet50_optimization.md) §0).
- **이 문서 뒤의 값(12-26):** 이 문서의 EVTA 1개 값은 가장 빠른 판 `_st03j`에서 12-16 ~ 17에 잰 것이다. 그 뒤 자원을 줄인 기본 판 `_cr_fr`에서 conv schedule을 다시 찾아 ResNet50은 9.67 ms(103.4 fps, 846 GOPS, DPU S의 129 %)이고, 자원은 LUT 47,731(89 %), BRAM36 225.5(88 %), DSP 593(106 %)이다([resnet50_optimization.md](resnet50_optimization.md) 맨 앞의 표).

**처음 비교(2026-11-24)의 표와 그 뒤의 기록:**


| 모델 | | fps | GOPS | 가동률 | ImageNet val top-1: float → int8 |
|---|---|---|---|---|---|
| ResNet50 | DPU S (B4096 1개, 1 thread) | 79.9 | 655 | 57 % | 76.1 → 76.0 % (−0.1 %p) |
| | DPU T (B4096 3개, 여러 thread) | 189.7 | 1,555 | 45 % | |
| | 우리 EVTA 1개 `Resnet50TvTest` (11-24 §6.5) | 15.7 | 128.4 | **63 %** | 76.15 → **75.29 %** (−0.86 %p) |
| | 우리 EVTA 4개 `MultiEVTAResnet50TvTest` (`_amul`, 11-24 §6.5) | 56.6 | 463 | **57 %** | 같은 bundle |
| MobileNetV2 | DPU S | 270.0 | 163 | 14 % | 70.13 → 67.67 % (−2.46 %p) |
| | DPU T | 764.4 | 460 | 13 % | |
| | 우리 EVTA 1개 `MobileNetV2TfTest` | 69.5 | 45.7 | **22 %** | 71.80 → **68.43 %** (−3.37 %p) |
| | 우리 EVTA 4개 `MultiEVTAMobileNetV2TfTest` (`_amul`, 11-24) | 235.6 | 155 | **19 %** | 같은 bundle |

- **2026-12-04: ResNet50 처리량이 DPU S와 같아졌다.** EVTA 3개 p2c2(`..._3evta_sa_amul_p2c2_dma2_379mhz_hp333_rq.bin`) 80.7 fps, EVTA 4개 2clk 77.7 fps 대 DPU S 79.9 fps다. MobileNetV2Tf는 EVTA 4개 2clk 343 fps(DPU S의 127 %)다. 1장 지연은 아직 DPU S의 2.9배다(§6.11).
- **2026-11-25: depthwise 창 장치를 넣은 multi4(`..._4evta_sa_amul_dw_400mhz_hp304_rq.bin`)로 MobileNetV2Tf 4개 동시 287.4 fps, DPU S 270.0 fps보다 빠르다**(같은 날 `_amul` 260.1 fps; [evta_dw_unit.md](evta_dw_unit.md) §9).
- **가동률은 우리가 같거나 높다.** 곱셈기를 놀리지 않는 효율은 뒤지지 않는다.
- **절대 성능은 DPU가 3.3–5.5배다.** peak 차이만큼이다.
  - EVTA 1개 204.8 GOPS 대 B4096 1개 1,151 GOPS (5.6배).
  - EVTA 4개 819 대 B4096 3개 3,453 GOPS (4.2배).
- **EVTA 4개는 `_amul`(ALU MUL immediate만, 11-24)로 다시 쟀다(§6.4).** avgpool이 EVTA로 갔지만 `_rq` 때와 거의 같다(52.9 / 233 → 52.9 / 235.6 fps). ALU 확장 3단계 multi4는 배치·배선이 안 되어 멈췄다([evta_multi4_alux3.md](evta_multi4_alux3.md) §4.2).
- **클럭당으로 보면 우리 EVTA 4개(4 × 256 = 1,024 MAC)가 B4096 1개(2,048 MAC)의 반이다.** 둘 다 밖(데이터) 클럭 기준이다(§2). 그래서 우리 multi4를 DPU **S**(B4096 1개)와 견주면 ResNet50 56.6 대 79.9 fps(71 %, §6.5), MobileNetV2 235.6 대 270.0 fps(87 %)다. 이 두 모델에서 이 차이를 줄이는 것이 다음 목표다(§6.4).

## 2. 비교 대상: AMD DPU 수치

- **출처:** `docs/ref/performance/DPU_AMD/dpu_3.0_performance_tops_0.6.xlsx`. Vitis AI Model Zoo의 "Details & Performance" 표다(Copyright 2022 AMD). 보드 revision 0432055-05 기준이다.
  - Vitis AI 3.5 표(`dpu_performance_3.5.xlsx`, 2026-11-30 받음)에는 ZCU102 열이 없다(VEK280, V70만). UG1354 3.5도 ZCU102는 3.0 자료를 보라고 한다. 그래서 3.0 표가 기준이다([evta_gemm_scaling.md](evta_gemm_scaling.md) §5.3).
- **ZCU102 구성:** `3* DPUCZDX8G B4096 @ 281MHz`.
  - B4096은 데이터 클럭(281 MHz)마다 4,096 연산(곱셈 + 덧셈 = 2,048 MAC)이다.
  - 안에서는 DSP가 데이터 클럭의 정확히 2배(562 MHz)로 돌고, DSP 하나가 int8 곱 2개를 한다(INT8 packing, WP486; [evta_todo.md](evta_todo.md) "DPU B4096이란").
  - **이 문서의 표는 클럭당 MAC을 밖(데이터) 클럭 기준으로 적는다(op = MAC × 2).** 우리 GEMM이 자기 클럭에서 도는 판(2clk, 2clka)은 GEMM 클럭을 밖의 2배로 보고 GEMM 배열의 MAC × 2로 적는다. 2clk는 실제로 2배이고, 2clka(B 403 / 580)는 1.44배다. peak는 실제 GEMM 클럭으로 계산한다.
  - peak는 1개 2,048 MAC × 2 × 281 MHz = 1,151 GOPS, 3개 3,453 GOPS다.
- **"E2E throughput (fps)":**
  - "Single Thread"(S)는 1 thread로, DPU 하나만 바쁘다.
  - "Multi Thread"(T)는 여러 thread로, DPU 3개를 다 쓴다.
  - 전처리·후처리를 포함한 끝에서 끝까지의 처리량이다.

| Vitis AI 모델 | framework | 데이터 | 입력 | float | 양자화 | 연산 (G) | ZCU102 S / T fps |
|---|---|---|---|---|---|---|---|
| `pt_resnet50_imagenet_224_224_8.2G` | PyTorch | ILSVRC2012 | 224×224×3 | 0.761 / 0.929 | 0.760 / 0.928 | 8.2 | 79.92 / 189.67 |
| `tf_mobilenetv2_1.0_imagenet_224_224_602M` | TensorFlow | ILSVRC2012 | 224×224×3 | 0.7013 | 0.6767 | 0.602 (표에는 "62") | 270.02 / 764.41 |

- 정확도는 top-1 / top-5이고, ILSVRC2012 val 50,000장에서 쟀다.
- DPU GOPS = fps × 연산량이다. 예: 79.92 × 8.2 = 655.

**같은 표의 다른 Zynq 보드** (11-23 추가; 나중에 KV260에 EVTA 1개를 넣어 견줄 때)

| 보드 | DPU 구성 (표 머리글 그대로) | ResNet50 S / T fps | MobileNetV2 S / T fps |
|---|---|---|---|
| ZCU102 | `3* DPUCZDX8G B4096 @ 281MHz` | 79.92 / 189.67 | 270.02 / 764.41 |
| ZCU104 | `2 * DPUCZDX8G B4096 @ 300MHz` | 84.74 / 161.92 | 284.71 / 621.04 |
| **KV260** | `1* DPUCZDX8G B4096F @ 300MHz` | **85.51 / 89.34** | **290.01 / 338.08** |

- KV260은 DPU가 1개라 T가 S와 비슷하다. S는 300 MHz라 ZCU102(281 MHz)보다 조금 빠르다.
- B4096 1개의 peak는 4,096 × 300 MHz = 1,229 GOPS다. KV260 ResNet50 S는 85.51 × 8.2 = 701 GOPS(57 %)다.
- `B4096F`의 F가 무엇인지는 이 표에 설명이 없다(PG338에서 확인할 것). UG1354 2.0은 ZCU102도 "triple B4096F"라고 쓴다.

### 2.1 DPU IP의 종류, ZCU102에 3개가 들어가는지, 우리 보드에서 (2026-11-30)

**IP는 모델별이 아니라 보드(장치) 종류별로 있다.**
- 이름 규칙(UG1414 1.4 "DPU Naming"): `DPU` + 응용(C = CNN, R = RNN) + 장치(ZD = Zynq DDR, AD / AH = Alveo DDR / HBM, VD = Versal DDR) + 양자화 방식 + 비트 수(8, 16) + 목적(G 범용, H 처리량, L 지연, C 비용).
  - DPUCZDX8G = CNN, Zynq DDR, int8, 범용이다.

| IP | 장치 | 하는 일 |
|---|---|---|
| DPUCZDX8G (PG338) | Zynq MPSoC: ZCU102, ZCU104, KV260 | CNN 범용 |
| DPUCVDX8G (PG389) | Versal VCK190 | CNN 범용 (AI Engine 사용) |
| DPUCV2DX8G (PG425) | Versal AI Edge VEK280, Alveo V70 (3.5) | CNN 범용 |
| DPUCVDX8H (PG403) | VCK5000 | CNN, 연산 종류별 판 4개 (아래) |
| DPUCADF8H (PG400), DPUCAHX8H (PG367), DPUCAHX8L | Alveo U200 / U250, U50 / U280 | CNN (H 처리량, L 지연) |
| DPURADR16L, DPURAHR16L, DPURVDRML (UG1563) | Alveo U25, U50LV, VCK5000 | RNN 전용 (RNN, GRU, LSTM; int16, VCK5000은 int8 / int16). 예제 모델은 IMDB 감성, 고객 만족, OpenIE |

**DPUCZDX8G에 "할당된" 모델은 없다.** 명령어로 프로그램하는 엔진이라 컴파일러가 받는 CNN이면 돈다. bitstream 하나로 여러 모델을 번갈아 돌린다.
- 3.0 표 130개 모델 중 **122개**에 ZCU102 값이 있다(분류 68, 검출 28, 분할 13, 초해상도 5, 깊이 4, 기타 4).
- 값이 없는 것은 BERT 4개, ViT, MaskRCNN 등이다. 3.5 표에서도 BERT, ViT는 모든 DPU 칸이 비어 있다.

**모델 종류로 판을 나눈 예는 VCK5000의 DPUCVDX8H 하나다.** 같은 IP를 연산 장치 구성별로 따로 합성한 xclbin(bitstream) 4개다. PE는 처리 장치 묶음이다.

| xclbin | misc (pool, elementwise) | dwc (depthwise) | 3.0 표 모델 수 |
|---|---|---|---|
| `DPUCVDX8H_4pe_miscdwc` | O | O | 119 |
| `..._6PE_aieDWC` | – | O | 106 |
| `..._6PE_aieMISC` | O | – | 84 |
| `..._8PE` | – | – | 48 |

- AMD 안내: "dwc is selected if the models to be deployed leverage Depthwise Convolution (eg. MobileNets)". dwc가 없는 판에는 MobileNet, EfficientNet이 없다. 8PE에는 ResNet 같은 보통 conv 모델만 남는다.
- PE를 늘리면 depthwise 장치와 misc 장치를 빼야 했다는 뜻이다. "큰 conv 배열 + 따로 있는 depthwise 장치"([evta_gemm_scaling.md](evta_gemm_scaling.md) §5.3)를 AMD도 자원을 맞바꿔 푼다.

**쓰는 법:** Vivado IP 카탈로그에 없다. reference design(TRD)과 IP 저장소로 나온다.
- 미리 만든 SD 이미지에는 B4096 3개가 281 MHz로 들어 있어 합성 없이 바로 쓴다(UG1354 2.0: "triple B4096F DPU cores", softmax 장치 포함).
- 다른 구성(B512–B4096, core 수, RAM, depthwise, softmax)은 Vivado 또는 Vitis 흐름에서 합성과 P&R을 직접 한다.
- 3.0 TRD는 Vivado 2022.2용으로 안다(미확인). 우리 컨테이너에는 2020.1만 있다.
- 소프트웨어는 Vitis AI 컴파일러(`.xmodel`)와 VART / XRT다. **iree-amd-aie와는 관계가 없다.** iree-amd-aie는 Ryzen AI NPU(AIE 배열, `amdxdna` 드라이버)를 위한 IREE plugin이고, README에 DPU나 PL은 나오지 않는다.

**ZCU102에 B4096 3개:** PG338 3.4의 ZCU102 1개 값(RAM과 DSP를 적게 쓰는 설정, depthwise 포함) × 3이다.

| 자원 | 1개 | 3개 | ZU9EG | 3개 비율 |
|---|---|---|---|---|
| LUT | 53,540 | 160,620 | 274,080 | 59 % |
| BRAM36 | 257 | 771 | 912 | **85 %** |
| DSP | 562 | 1,686 | 2,520 | 67 % |

- BRAM이 가장 빠듯하고, 여기에 PS 연결 회로와 softmax가 더해진다. 그래도 AMD는 3개를 281 MHz로 넣었다. ZCU104 / KV260은 image / weight buffer를 URAM에 둔다(ZCU104 1개: BRAM 2, URAM 68).

**우리 보드(결함 행 Y219):**
- 3개 판은 Y219 아래에 못 들어간다. EVTA 4개(BRAM 556)도 Y219 아래에 못 들어가 그 행을 건너 배선했다.
- 미리 만든 이미지의 bitstream은 Y219를 모르고 배치되었다. 결과가 틀리거나 멈출 수 있고, 돌려 봐야 안다.
- 다시 합성하면 pblock(배치 영역 제한)으로 Y219 아래에 놓을 수 있다. 1개(BRAM 257)는 들어간다(EVTA 2개 판도 들어갔다). 2개(514)는 경계다.
- DPU RTL은 암호화되어 나오는 것으로 알아(미확인), EVTA 4개 때처럼 RapidWright로 Y219를 건너는 길은 어려워 보인다.
- 그래서 이 보드에서 DPU를 직접 잰다면 B4096 1개다. 표의 DPU S(1개, thread 1개)와 같은 조건이다.

출처:
- https://docs.amd.com/r/1.4-English/ug1414-vitis-ai/DPU-Naming
- https://xilinx.github.io/Vitis-AI/3.0/html/docs/workflow-system-integration.html , https://xilinx.github.io/Vitis-AI/3.5/html/docs/workflow-system-integration
- https://docs.amd.com/r/3.4-English/pg338-dpu/Resource-Use , https://docs.amd.com/r/3.4-English/pg338-dpu/Configuration-Options
- https://docs.amd.com/r/2.0-English/ug1354-xilinx-ai-sdk/ZCU102-Evaluation-Kit
- https://xilinx.github.io/Vitis-AI/3.0/html/docs/quickstart/vck5000.html
- https://docs.amd.com/r/3.0-English/ug1563-vitis-ai-rnn/Supported-Targets-and-Operators
- https://github.com/nod-ai/iree-amd-aie
- 모델 수: `docs/ref/performance/DPU_AMD/dpu_3.0_performance_tops_0.6.xlsx`의 기기 열(ZCU102 = 19번째 열)에서 숫자가 있는 행을 셌다.

### 2.2 계산부의 구조: DPU B4096과 EVTA 1개의 GEMM (2026-12-17)

둘 다 conv를 "입력값 × weight를 곱해 출력 채널마다 더하는" 곱셈기 묶음으로 계산한다. 뼈대는 같다: 곱셈 DSP 512개(16 × 16 배열 둘), DSP 하나에 곱 둘(packing), DSP가 밖 클럭보다 빠른 클럭(약 570 MHz)에서 돈다. 그림은 packing으로 생기는 둘째 곱을 점선의 16 × 16 GEMM으로 옆에 그렸다. 그래서 둘 다 한 GEMM 클럭에 16 × 16 GEMM 넷이 돈다. DPU는 넷이 픽셀 하나씩을 따로 맡아 세로로 나란히 그렸다(서로 더하지 않는다). GEMM 클럭 두 번에 픽셀 8개를 하므로 독립된 16 × 16 GEMM 8개와 같다. 우리는 넷이 입력 블록 둘 × 출력 블록 둘을 맡아 32 × 32 GEMM 하나처럼 돈다(위아래는 실제 배열 둘, 좌우는 packing). 곱셈기를 어느 방향으로 늘렸는지가 다르다. 곱셈 DSP가 도는 클럭을 둘 다 GEMM 클럭이라 부른다(DPU에서는 AMD 문서가 말하는 "DSP 2배 클럭" 562 MHz다). 그림은 둘 다 GEMM 클럭 한 번에 1,024 MAC으로 적었다. 가운데의 띠는 같은 시간(DPU의 데이터 클럭 한 주기 3.56 ns)에 두 클럭을 놓아 클럭의 차이만 보인다. 클럭이 다른 것은 하드웨어 설계의 차이이고 성능의 일부다.

![DPU B4096의 conv 계산부](figs/dpu_cmp_01_dpu_gemm.svg)

![EVTA 1개의 GEMM](figs/dpu_cmp_02_evta_gemm.svg)

| 항목 | DPU B4096 1개 | EVTA 1개 (`_st03j`) |
|---|---|---|
| GEMM 클럭 한 번의 곱셈 | DSP 512 × packing 2 = 1,024<br>/ GEMM 클럭 | DSP 512 × packing 2 = 1,024<br>/ GEMM 클럭 |
| 그 클럭 (MHz) | GEMM 클럭 562<br>(데이터 클럭 281의 2배) | GEMM 클럭 579.4<br>(EVTA 클럭 403.1과 비동기) |
| 1,024의 구성 | 픽셀 4 × 입력 16채널<br>× 출력 16채널<br>(데이터 클럭으로는 픽셀 8, 2,048) | 픽셀 1 × 입력 32채널<br>× 출력 32채널 |
| peak (GOPS) | 1,151 | 1,186.6 |
| 늘린 방향 | 픽셀(한 행의 이웃 8개) | 채널(입력 블록 둘, 출력 블록 둘) |
| 같이 쓰는 것 | weight 하나를 픽셀 8개가 | 입력값 하나를 출력 32채널이 |
| 한 클럭에 넣는 입력값 | 128개 | 32개 |
| 한 클럭에 쓰는 weight | 256개 | 1,024개(배열에 넣어 둠) |
| DSP 하나의 곱 | 2개 × GEMM 클럭 562 MHz<br>(추정) | 2개 × GEMM 클럭 579.4 MHz<br>(weight 둘 × 같은 입력) |
| 곱셈 DSP / 전체 DSP | 약 512(셈한 값) / 562 | 512 / 605 |
| 다 못 쓰는 경우 | 폭이 8보다 좁은 층<br>(7 × 7은 7 / 8) | 채널이 32의 배수가 아닌 곳<br>(conv0, depthwise) |
| 그 밖의 제한 | – | weight −128을 −127로 자름 |

- **DPU 쪽은 추정이다.** 내부 회로는 공개되지 않았다. PG338의 병렬도(pixel parallelism 8, input / output channel parallelism 16)와 "DSP가 데이터 클럭의 2배로 돈다", INT8 packing(WP486)에서 셈한 그림이다([evta_todo.md](evta_todo.md) "DPU B4096이란"). 공개된 것은 병렬도 셋, 2배 클럭, packing까지다. DSP 512개를 16 × 16 배열 둘로 나눈 것, DSP 하나가 이웃 픽셀 둘을 맡는 것, GEMM 클럭 두 번에 픽셀을 나누는 순서는 추정이다.
- **DPU의 2,048은 256 × 8로 보면 배열 8장 같지만 실제 DSP는 2배(512개)뿐이다.** 나머지 4배는 packing(2배)과 2배 클럭(2배)이다. 우리 이름으로는 p2c2(DSP 하나에 픽셀 둘 × 배열 둘, [evta_fusion_gemm_design.md](evta_fusion_gemm_design.md) §10)에 2clk(GEMM만 2배 클럭)를 더한 모양이다. 지금 우리 GEMM(2b)은 같은 DSP 512개와 packing, 빠른 클럭을 쓰되 픽셀이 아니라 채널 쪽으로 늘렸다.
- **EVTA 쪽은 RTL 그대로다**(`gemm_2clka` → `gemm_sa` + `sa_array_pk`, [evta_gemm_32x32.md](evta_gemm_32x32.md) §2 – §4). 16 × 16 DSP 배열 둘이 입력 블록 c와 c + 1을 맡고, DSP 하나가 출력 블록 k와 k + 1의 weight 둘을 같은 입력에 곱한다. 두 배열의 행을 더해 acc의 두 반쪽에 쌓는다.
- **클럭당 MAC을 세는 법:** 이 문서의 표는 EVTA를 "클럭당 2,048 MAC"으로 적는다. GEMM 클럭을 밖 클럭의 2배로 쳐서 DPU(데이터 클럭당 2,048)와 같은 기준으로 센 것이다. 실제 GEMM 클럭은 밖의 1.44배이므로 peak는 1,024 × 2 × 579.4 MHz = 1,186.6 GOPS로 센다. DPU의 1,151 GOPS와 3 % 차이다.
- **DSP 패킹의 방향이 반대다.** DPU는 weight 하나에 픽셀 둘의 입력을 묶고(추정), 우리는 입력 하나에 weight 둘을 묶는다. 그래서 우리 쪽에만 weight −128 제한이 있다(두 weight를 한 port에 넣을 때의 bit 폭).
- **입력 공급이 다르다.** DPU는 한 클럭에 픽셀 8개분을 넣어야 하고 weight는 256개만 읽는다. 우리는 픽셀을 하나씩 넣고 weight 1,024개를 배열에 미리 넣어 둔다(약 21 클럭).
- 그림은 `docs/figs/gen_r50_hw_figs.py`가 만든다(`dpu_gemm`, `evta_gemm`).

## 3. 우리 하드웨어와 소프트웨어

| 구분 | 파일 / 값 |
|---|---|
| EVTA 1개 bitstream | `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_alux3_400mhz_rq.bin` (보드 `/lib/firmware`, 2026-11-15; `vtabundles_xcmpl/hw/script/run_all.sh`의 `SYS_BIN`) |
| | systolic GEMM 16 × 16, 400 MHz, requantize(`_rq`), ALU 확장 3단계(`_alux3`), WNS +0.022 ns ([evta_isa_ext.md](evta_isa_ext.md) §8.15) |
| | peak 16 × 16 MAC × 2 × 400 MHz = **204.8 GOPS** |
| EVTA 4개 bitstream | 11-24부터 `vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_400mhz_hp322_rq.bin` (`hw_multievtax4/script/run_all.sh`의 `SYS_BIN`): `_rq` + ALU MUL immediate, HP 포트 321.7 MHz ([evta_multi4_alux3.md](evta_multi4_alux3.md) §6.2) |
| | 11-22의 §6.1은 `vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_400mhz_rq.bin` (2026-11-04, 각 400 MHz `_rq`, **ALU 확장 없음**, WNS +0.002 ns, [evta_isa_ext.md](evta_isa_ext.md) §7.18) |
| | peak 4 × 204.8 = **819.2 GOPS** |
| | ALU 확장 3단계 multi4(`_ni`, crossbar, 1단계)는 배치·배선이 안 되어 멈췄다([evta_multi4_alux3.md](evta_multi4_alux3.md) §4.2) |
| runtime | `vtalib-zcu102-systolic` (commit `a9b4ad1` 시점), 보드 실행 파일은 PC docker `nestc-build`의 cross build |
| 컴파일러 | NEST-C `model-compiler` (`Debug2_remote`, commit `a9b4ad1`); `-quantization-pow2-mse`는 `ab4aacf`부터 |
| 보드 | ZCU102 (Cortex-A53 4코어 1.2 GHz), PYNQ 2.4 |

## 4. 새로 만든 bundle

규칙은 다음과 같다.
- **새로 받은 모델은 새 dir이다.**
- **같은 모델이라도 테스트 셋이 다르면 새 dir이다.**
- 한 dir의 정확도는 늘 같은 이미지로 잰 값이다. 셋은 `vtabundles_xcmpl/imagenet_eval/eval_sets.txt`에 적고, `eval_board.sh`가 실행 파일의 dir로 셋을 고른다.
- 기존 `Resnet50Test`(Caffe2 모델)와 `MobileNetV2Test`(QAT 모델)는 ImageNetV2 그대로 둔다.

| dir (vta/bundles) | 모델 | 받은 곳 | 형식 | 테스트 셋 |
|---|---|---|---|---|
| `Resnet50TvTest` | torchvision ResNet-50 `IMAGENET1K_V1` (= DPU `pt_resnet50`의 float 모델) | PyTorch hub (`torchvision.models.resnet50(weights=IMAGENET1K_V1)`, torchvision 0.19.1) | float32 | ImageNet val, torchvision 전처리 |
| `MobileNetV2TfTest` | TF-slim `mobilenet_v2_1.0_224` (= DPU `tf_mobilenetv2_1.0`의 float 모델) | `https://storage.googleapis.com/download.tensorflow.org/models/tflite_11_05_08/mobilenet_v2_1.0_224.tgz` (checkpoint, frozen pb, float `.tflite`; 2018-03-22) | float32 | ImageNet val, TF-slim 전처리 |
| `MobileNetV2ValTest` | TFLite QAT `mobilenet_v2_1.0_224_quant` (기존 `MobileNetV2Test`의 모델) | `.../tflite_11_05_08/mobilenet_v2_1.0_224_quant.tgz` | uint8 QAT → float32로 풂 | ImageNet val, TF-slim 전처리 |

EVTA 4개용(`vta/multievta_bundles`):
- `MultiEVTAResnet50TvTest`, `MultiEVTAMobileNetV2TfTest`. 같은 모델, 같은 profile, 같은 옵션으로 만든 4개 복사본이다.
- copy i는 EVTA i에서 돈다(`-index-multi-evta=2^i`).
- copy 0의 `.cpp`와 weights는 single bundle과 byte 단위로 같다. 그래서 정확도도 single bundle과 같다.

### 4.1 float ONNX를 만든 방법

- **`Resnet50TvTest/resnet50.onnx`** (md5 `24723e1213f2…`): `vtabundles_xcmpl/export_tv_resnet50.py`로 만들었다.
  - 기존 Caffe2 `resnet50.onnx`와 입력·출력이 같다. 입력은 `gpu_0/data_0` 1×3×224×224 NCHW, BGR, 0..1이고, 출력은 `gpu_0/softmax_1`(1000 클래스 softmax)다. 그래서 main과 `multi_model.h`를 그대로 쓴다.
  - BGR 입력: conv1 weight의 입력 채널 순서를 뒤집었다. 결과는 정확히 같다.
  - torchvision의 mean / std 정규화 `(x - mean) / std`를 모델 앞에 Sub / Div로 넣었다. VTASave `-vta-fuse-preprocess`가 이것을 첫 conv의 입력 복사에 합친다.
  - opset 10, torch 2.4.1+cpu (`~/.venvs/onnxeval`).
- **`MobileNetV2TfTest/mobilenetv2_tf_f32.onnx`** (md5 `2b5735a5629a…`): tgz 안의 float `mobilenet_v2_1.0_224.tflite`(md5 `d8065bc96469…`)를 `vta/bundles/MobileNetV2Test/tfl2onnx.py`로 바꿨다.
  - 2026-11-22에 float 모델 처리를 넣었다. 양자화 정보가 없으면 RELU6는 fused activation 그대로 Clip(0, 6)이 된다.
  - 마지막 softmax는 뺐다. QAT 모델처럼 logits를 내므로 main이 같고, top-1도 같다.
  - 1001 클래스(0 = background)라서, main의 `MODEL_LABEL_OFFSET 1`이 ImageNet 번호에 1을 더해 맞춘다.
- **`MobileNetV2Test/mobilenetv2_qat_f32.onnx`** (md5 `7088cbdc5264…`): 기존 파일이다. uint8 weight를 `(q - zero_point) × scale`로 float로 풀었다.

모든 ONNX는 git에 없다. `Debug2_remote/vta/bundles/<Dir>/`에 둔다. 만드는 명령은 각 dir의 `CMakeLists.txt` 머리에 있다.

### 4.2 int8로 만든 방법 (양자화, calibration)

- **양자화 방식:** `symmetric_with_power2_scale`이다. 대칭 int8이고, scale은 2의 거듭제곱이다. EVTA는 shift로 scale을 맞추므로 거듭제곱이 필요하다.
  - weight는 tensor마다 scale 하나다.
  - MobileNetV2의 depthwise conv만 채널마다 scale을 둔다(`-enable-channelwise-depthwise`).
  - DPU 양자화기(vai_q)도 거듭제곱 scale을 쓰므로 조건이 같다.
- **calibration 이미지:** ImageNetV2 200장이다(`imagenet_eval/calib_imagenetv2_200.txt`, list.txt의 50장마다 1장).
  - ImageNet val과 겹치지 않는다.
  - DPU는 보통 ImageNet train에서 일부를 쓴다.
- **profile:** `image-classifier -backend=VTAInterpreter -dump-profile -num-histogram-bins=2048`로 만든다.
  - Glow의 기본 10칸으로는 KL calibration이 동작하지 않는다(255칸 넘게 필요).
  - git의 `vta/bundles/<Dir>/calib/*.yaml.gz`:

    | dir | profile |
    |---|---|
    | `Resnet50TvTest` | `resnet50_tv_calib_n200_b2048.yaml.gz` |
    | `MobileNetV2TfTest` | `mobilenetv2_tf_calib_n200_b2048.yaml.gz` |
    | `MobileNetV2ValTest` | `MobileNetV2Test/calib/mobilenetv2_calib_n200_b2048.yaml.gz` |

- **scale 고르기:** 두 옵션을 함께 쓴다. 이 dir들에서는 `gen_calib_bundle.sh`가 기본으로 넣는다([evta_accuracy.md](evta_accuracy.md) §7).
  - `-quantization-calibration=KL`: 분포를 가장 덜 잃는 자르기 범위를 고른다.
  - `-quantization-pow2-mse=2`: Glow는 거듭제곱 scale을 늘 큰 쪽으로 올린다. 대신 s, s/2, s/4 가운데 histogram 제곱 오차가 가장 작은 것을 고른다.
- **반올림:** `-vta-round-shift`. EVTA conv의 출력 shift를 반올림한다(bias에 2^(shift-1)을 더함).
- **생성 명령:** `nestc-build` 안에서 `vtabundles_xcmpl/`에서 실행한다.

  ```bash
  ./gen_calib_bundle.sh Resnet50TvTest ../vta/bundles/Resnet50TvTest/calib/resnet50_tv_calib_n200_b2048.yaml.gz
  ./gen_calib_bundle.sh MobileNetV2TfTest ../vta/bundles/MobileNetV2TfTest/calib/mobilenetv2_tf_calib_n200_b2048.yaml.gz
  ./gen_calib_bundle.sh MobileNetV2ValTest ../vta/bundles/MobileNetV2Test/calib/mobilenetv2_calib_n200_b2048.yaml.gz
  # profile을 새로 만들 때: BINS=2048 CALIB=n200_b2048 IMGDIR=<ImageNetV2 png dir> ./gen_calib_bundle.sh <Dir> imagenet_eval/calib_imagenetv2_200.txt
  ./gen_multi4_bundles.sh MultiEVTAResnet50TvTest MultiEVTAMobileNetV2TfTest
  python3 collect_hw_bundles.py Resnet50TvTest MobileNetV2TfTest MobileNetV2ValTest   # 그리고 --set multievtax4 <Dir>
  ```

- **생성된 bundle (weights md5):**

  | bundle | weights md5 |
  |---|---|
  | `Resnet50TvTest` | `1e6b5d084986` |
  | `MobileNetV2TfTest` | `31cd75acb6dc` |
  | `MobileNetV2ValTest` | `640a795bd0a2` |

- **어디서 도는가:** fusion 요약에 따르면 conv, fc, pool은 모두 EVTA에서 돈다.
  - ResNet50: EVTA producer 53개이고, CPU GEMM은 0개다.
  - MobileNetV2: producer 35개다. depthwise도 EVTA에서 돈다(`-vta-evta-depthwise`). avgpool은 따로 한 번 EVTA에서 돈다.

### 4.3 테스트 이미지 (ImageNet val)

- **받은 곳:** Hugging Face `ILSVRC/imagenet-1k`의 `data/validation-000{00..13}-of-00014.parquet`. 14개, 6.3 GB, 50,000장, 1000 클래스 × 50장이다.
  - 로그인과 데이터셋 약관 동의가 필요하다.
  - 받는 명령: `hf download ILSVRC/imagenet-1k --repo-type dataset --include 'data/validation-*.parquet'`.
  - `label` 열이 표준 클래스 번호(synset 정렬 순서)다. 예: `ILSVRC2012_val_00027555_n01824575.JPEG` → 91.
- **전처리:** `vtabundles_xcmpl/imagenet_eval/prep_imagenet_val.py <tv|tf> <parquet dir> <out>`. 모델이 원래 평가에 쓰는 전처리를 따라 224 × 224 RGB PNG로 만든다. bundle main은 바이트를 범위만 바꿔 넣는다.

  | 이름 | 방식 | 대상 | PC / 보드 위치 |
  |---|---|---|---|
  | `tv` | torchvision `Resize(256)` (짧은 변 256, PIL bilinear) + `CenterCrop(224)` | ResNet50 | `~/data/imagenet_val_tv224` / `~xilinx/JO/imagenet_val_tv224` (4.2 GB) |
  | `tf` | TF-slim `inception_preprocessing` eval: `central_crop(0.875)` + `resize_bilinear` 224 × 224 (TF 1 방식, antialias 없음; 바이트로 반올림) | MobileNetV2 두 모델 | `~/data/imagenet_val_tf224` / `~xilinx/JO/imagenet_val_tf224` (4.6 GB) |

- **전처리 확인:** PC float top-1(`float_ref_cnn.py`, onnxruntime)이 공개 값과 맞는다.

  | float 모델 | 우리 PC | 공개 값 |
  |---|---|---|
  | torchvision ResNet-50 | **76.15 %** | torchvision 76.13 %, DPU 표 76.1 % |
  | TF-slim MobileNetV2 | **71.80 %** | TF-slim 71.8 % |
  | QAT MobileNetV2 (float로 풂) | **70.91 %** | TFLite 표 70.8 % |

  DPU 표의 MobileNetV2 float는 70.13 %다. Vitis AI가 다른 전처리를 쓰는 것으로 보인다. 그래서 MobileNetV2는 정확도의 절대값보다 **float → int8 손실**을 견준다.

## 5. 측정 방법

- **시간:** `sudo hw/script/run_prof.sh -s _pcsystimed -n 25 <Dir>`.
  - `_pcsystimed`는 PC cross build에 문장마다 시간을 재는 판이다.
  - 25회 가운데 2–25회의 중앙값을 쓴다.
  - OMP 1(CPU 1코어)로 돈다.
  - 입력은 `cat_285.png` 한 장이다. 이미지는 시간에 영향이 없다.
  - "whole run"은 float 입력의 양자화·전처리부터 출력까지다. PNG 읽기는 넣지 않는다.
- **EVTA 4개:** `sudo hw_multievtax4/script/run_prof.sh -s _pcsystimed -n 25 <MultiDir>`. 4장을 동시에 처리한다(copy 4개가 각자 EVTA 하나).
  - copy마다 장당 시간의 중앙값을 낸다.
  - fps = 4 / (copy 평균 시간)이다.
- **GOPS:** 우리 bundle이 실제로 EVTA에 보낸 연산량 × fps다. ResNet50은 8.178 GOP, MobileNetV2는 0.658 GOP다.
  - MobileNetV2는 24채널을 32채널로 넓힌 연산(`-vta-pad-channels`)이 들어 있어서, DPU 표의 0.602 G보다 크다. 그래서 MobileNetV2의 우리 가동률은 그만큼 높게 나온다.
  - 가동률 = GOPS / peak다.
- **정확도:** 보드에서 `sudo imagenet_eval/eval_board.sh <exe> <name>`을 쓴다.
  - SYS_BIN을 올리고, dir의 셋 전체를 1장씩 분류한다.
  - OMP 4, EVTA 1개 실행 파일(`_sys`)이다.
  - 결과는 `imagenet_eval/result/<name>.log`의 마지막 `EVAL` 줄이다.

## 6. 결과

### 6.1 시간 (보드, 2026-11-22)

| bundle | bitstream | 장당 시간 | fps | GOPS | 가동률 |
|---|---|---|---|---|---|
| `Resnet50TvTest` | `..._sa_alux3_400mhz_rq` | 68.39 ms (EVTA conv 61.72) | 14.6 | 119.6 | 58 % |
| `MultiEVTAResnet50TvTest` (4장 동시) | `..._4evta_sa_400mhz_rq` | 75.44 / 75.50 / 75.87 / 75.87 ms | 52.9 | 432 | 53 % |
| `MobileNetV2TfTest` | `..._sa_alux3_400mhz_rq` | 14.39 ms (conv 7.63, depthwise 5.76, fc 0.28, 모두 EVTA) | 69.5 | 45.7 | 22 % |
| `MobileNetV2ValTest` | `..._sa_alux3_400mhz_rq` | 14.43 ms | 69.3 | 45.6 | 22 % |
| `MultiEVTAMobileNetV2TfTest` (4장 동시) | `..._4evta_sa_400mhz_rq` | 17.06 / 17.07 / 17.30 / 17.30 ms | 233 | 153 | 19 % |

- MobileNetV2의 시간은 마지막 실행의 호출별 합이다(`hw/MobileNetV2TfTest/timing.csv`). conv, depthwise, fc, avgpool 모두 EVTA에서 돈다.
  - depthwise는 tap마다 대각 16 × 16 weight GEMM이라 곱셈기의 1/16만 쓴다. 가동률이 낮은 주된 까닭이다.
  - `run_prof.sh` 요약의 "cpu conv/fc 6.05 ms"는 이름으로 나눈 값이다. `dw_convolution_evta`와 `fullyconnected_evta_packed`가 이쪽에 들어가므로 실제 CPU 시간이 아니다.
- EVTA 4개 판은 ALU 확장이 없다. 그래서 residual add와 avgpool도 CPU에서 돌고, 장당 시간이 늘어난다.
- 같은 칸끼리 DPU와 견주면 다음과 같다.
  - ResNet50: DPU S가 우리 1개의 5.5배, DPU T가 우리 4개의 3.6배.
  - MobileNetV2: S가 3.9배, T가 3.3배.

### 6.2 정확도 (ImageNet val 50,000장)

| bundle | float (PC) | int8 EVTA (보드) | 손실 | DPU 손실 |
|---|---|---|---|---|
| `Resnet50TvTest` | 76.15 % | **75.29 %** (37,643 / 50,000) | **−0.86 %p** | −0.1 %p (76.1 → 76.0) |
| `MobileNetV2TfTest` | 71.80 % | **68.43 %** (34,217 / 50,000) | **−3.37 %p** | −2.46 %p (70.13 → 67.67) |
| `MobileNetV2ValTest` (QAT) | 70.91 % | **69.24 %** (34,622 / 50,000) | −1.67 %p | (다른 모델) |

- 측정: 보드 `_alux3`, OMP 4, 2026-11-23. 걸린 시간은 4,082 s / 1,516 s / 1,494 s다. PNG 읽기를 포함하고, `imagenet_eval/result/dpu_{r50tv,mbv2tf,mbv2val}.log`에 있다.
- **12-20:** residual 덧셈의 반올림 치우침을 고쳐 ResNet50은 75.56 %(−0.59 %p)가 됐다([evta_accuracy.md](evta_accuracy.md) §9). 아래는 그 전의 분석이다.
- **ResNet50:** 손실이 DPU보다 0.76 %p 크다. 같은 거듭제곱 scale이지만 DPU 양자화기는 다음을 쓴다.
  - weight / activation / bias마다 따로 정한 fix position.
  - ImageNet train calibration.
  - 필요하면 fast finetune.
  - 우리 남은 손실의 후보: weight scale이 tensor마다 하나(DPU도 tensor마다 하나), calibration 200장(ImageNetV2), conv 출력 shift의 반올림 방식. 층별 비교로 어디서 잃는지 찾아야 한다.
- **MobileNetV2:** float 모델 그대로 양자화하면 −3.37 %p로 DPU(−2.46 %p)보다 0.9 %p 크다.
  - int8 절대값은 68.43 %로 DPU 표(67.67 %)보다 높다. 전처리가 달라 float가 1.67 %p 높은 덕이다.
  - QAT 모델은 −1.67 %p로 손실이 가장 작다. 다만 QAT는 학습을 다시 한 모델이라 DPU의 float 모델과 같은 조건은 아니다.
- **ImageNetV2에서 본 손실과 다르다.** ResNet50 −0.81 → −0.86 %p로 비슷하다. TF-slim MobileNetV2는 hold1000 −1.7 → val −3.37 %p로 커졌다. 1,000장의 표준 오차가 약 1.5 %p라 그 정도는 흔들린다.

### 6.3 먼저 해 본 진단 (ImageNetV2, dir의 정식 셋이 아님)

| bundle | 이미지 | float | int8 | 손실 |
|---|---|---|---|---|
| `Resnet50TvTest` | ImageNetV2 10,000 | 63.34 % | 62.53 % | −0.81 %p |
| `MobileNetV2TfTest` | ImageNetV2 hold1000 | 61.6 % | 59.9 % | −1.7 %p |
| `MobileNetV2ValTest` | ImageNetV2 10,000 | 58.71 % | 56.66 % | −2.05 %p |

- ImageNetV2는 같은 모델에서도 ImageNet val보다 12–13 %p 낮다(float: ResNet50 76.15 대 63.34, TF-slim MobileNetV2 71.80 대 59.24, QAT 70.91 대 58.71 %). 그래서 DPU 수치와는 ImageNet val로만 견준다.
- calibration을 바꾸기 전(Glow 기본: 10칸 histogram, 거듭제곱 scale을 늘 올림) torchvision ResNet50의 손실은 −4.3 %p였다(hold1000). 자세한 것은 [evta_accuracy.md](evta_accuracy.md) §7에 있다.

### 6.4 다시 잼: EVTA 1개 `_alux3`, EVTA 4개 `_amul` (2026-11-24)

- **bitstream:** EVTA 1개 `..._16_16_19_18_sa_alux3_400mhz_rq.bin`, EVTA 4개 `..._4evta_sa_amul_400mhz_hp322_rq.bin` (각 `run_all.sh`의 `SYS_BIN`).
- **실행 파일:** 보드에서 11-24 17:18에 다시 링크(`build_systimed`, `build_multievtax4_systimed`; vtalib-zcu102-systolic `398f358`, `run_prof.sh`의 `exe :` 줄). bundle `.cpp`는 11-24 이전 생성(11-22 정확도 수정 뒤; model-compiler 줄 없음). 11-22의 §6.1은 PC cross build(`_pcsystimed`)였다.
- **조건:** OMP 1(copy마다 CPU 1코어), 25회 중 2–25회 중앙값, `cat_285.png`(VGG16은 CIFAR-10 `airplane/0001.png`). 로그: 보드 `~/JO/dpu_meas_261124/`.
- **EVTA 4개는 lockstep 없이**(`-l` 없이, copy가 서로 기다리지 않고 각자 돈다) 잰 값을 쓴다. DPU T(여러 thread가 각자 돈다)와 같은 조건이다. `-l`(매 추론을 4 copy가 함께 시작)은 가장 느린 copy를 기다리므로 1.5–2 ms 길다(아래 표 괄호).
  - 11-22 §6.1(17.06 ms)과 ubun의 `_amul` 측정(18.69 ms, [evta_multi4_alux3.md](evta_multi4_alux3.md) §6.2)의 차이도 이것이다: 앞은 `-l` 없이, 뒤는 `-l`.

**DPU와 견주는 두 모델** (DPU와 같은 float 원본, ImageNet val 정확도는 §6.2)

| 모델 | | 장당 시간 | fps | GOPS | 가동률 | DPU 대비 fps |
|---|---|---|---|---|---|---|
| ResNet50 | 우리 EVTA 1개 `Resnet50TvTest` | 68.41 ms (EVTA conv 61.73) | 14.6 | 119.6 | 58 % | DPU S 79.9의 18 % |
| | 우리 EVTA 4개 `MultiEVTAResnet50TvTest` | 75.57 ms (`-l` 77.88) | **52.9** (`-l` 51.4) | 433 | 53 % | DPU T 189.7의 28 %, **DPU S 79.9의 66 %** |
| | DPU S / T | | 79.9 / 189.7 | 655 / 1,555 | 57 / 45 % | |
| MobileNetV2 | 우리 EVTA 1개 `MobileNetV2TfTest` | 14.41 ms (conv 7.65) | 69.4 | 45.7 | 22 % | DPU S 270.0의 26 % |
| | 우리 EVTA 4개 `MultiEVTAMobileNetV2TfTest` | 16.98 ms (`-l` 18.72) | **235.6** (`-l` 213.7) | 155 | 19 % | DPU T 764.4의 31 %, **DPU S 270.0의 87 %** |
| | DPU S / T | | 270.0 / 764.4 | 163 / 460 | 14 / 13 % | |

- 11-22(`_rq`, `_pcsystimed`)와 같다: ResNet50 52.9 → 52.9, MobileNetV2 233 → 235.6 fps. `_amul`의 EVTA avgpool은 장당 0.1 ms 남짓이다.
- **EVTA 4개는 클럭당 1,024 MAC으로 B4096 1개(2,048 MAC)의 반이다.** 클럭은 400 대 281 MHz라 peak는 819 대 1,151 GOPS(71 %)다. 그래서 multi4를 DPU S와 견주는 것이 구조끼리의 비교에 가깝다.
  - ResNet50: peak 비(71 %)보다 조금 낮은 66 %. 가동률 53 % 대 57 %다.
  - MobileNetV2: 87 %. 가동률 19 % 대 14 %로 우리가 높다(우리 연산량이 9 % 큰 것을 빼도 높다).
- **EVTA 4개의 copy 하나는 EVTA 1개보다 느리다:** ResNet50 68.4 → 75.6 ms(+10 %), MobileNetV2 14.4 → 17.0 ms(+18 %).
  - 같은 multi4 bitstream에서 copy 하나만 돌리면(`singlevta*`, 100회) 72.1 / 14.85 ms다. buffer가 작은 것(16/15/18/17 대 16/16/19/18)과 ALU 확장이 없는 것이 +3.7 / +0.45 ms이고, 나머지 +3.5 / +2.1 ms는 4 copy가 같이 돌 때의 DDR / CPU 경쟁이다.
  - MobileNetV2는 CPU 쪽 시간(`cpu conv/fc` 6.85 ms, 이름으로 나눈 값이라 depthwise EVTA 호출도 들어 있다)이 커서 경쟁에 더 약하다.

**나머지 모델** (int8, 같은 조건; 정확도는 [evta_accuracy.md](evta_accuracy.md))

| 모델 (연산량) | EVTA 1개 `_alux3` | | | EVTA 4개 `_amul` (4장 동시, `-l` 없이) | | | 참고: EVTA 4개 bitstream에서 copy 1개만 |
|---|---|---|---|---|---|---|---|
| | 장당 ms | fps | GOPS (가동률) | copy 장당 ms (`-l`) | fps | GOPS (가동률) | ms |
| `Resnet50Test` Caffe2 (8.25 GOP) | 64.48 | 15.5 | 128.0 (62 %) | 75.60 (78.04) | 52.9 | 433 (53 %) | 72.11 |
| `MobileNetV2Test` QAT (0.658 GOP) | 14.39 | 69.5 | 45.7 (22 %) | 16.98 (18.74) | 235.6 | 155 (19 %) | 14.91 |
| `Resnet18Test` (3.70 GOP) | 22.73 | 44.0 | 162.8 (79 %) | 23.46 (24.00) | 170.5 | 631 (77 %) | 22.93 |
| `Vgg16Cifar10Test` (0.630 GOP) | 6.75 | 148.1 | 93.3 (46 %) | 8.01 (8.13) | 499.5 | 315 (38 %) | 6.99 |
| `DeiTTest` DeiT-tiny (2.18 GOP) | 37.09 | 27.0 | 58.8 (29 %) | 90.66 (97.07) | 44.1 | 96 (12 %) | 83.37 |

- 가동률 = GOPS / peak(EVTA 1개 204.8, 4개 819.2 GOPS). GOPS는 bundle이 EVTA에 보낸 연산량 × fps다.
- **Resnet18**이 가장 잘 돈다(EVTA 4개 631 GOPS, 77 %). 3 × 3 conv가 대부분이고 CPU 일이 거의 없다.
- **VGG16 CIFAR-10**은 32 × 32 입력이라 tile이 작아(마지막 층 2 × 2) 가동률이 낮다.
- **DeiT**는 EVTA 4개에서 나쁘다(장당 90.7 ms, EVTA 1개 37.1 ms의 2.4배). `_amul`에는 ALU 확장 2·3단계가 없어 layer norm / softmax / residual add가 CPU로 가고, 4 copy가 CPU와 DDR을 나눠 쓴다(copy 1개만이면 83.4 ms). DeiT는 EVTA 1개 `_alux3`가 4개 `_amul`의 61 %의 처리량을 낸다.
- **이미 있던 문제:** `MultiEVTAResnet50Test`의 copy는 torchvision 모델로 만들어져 있다(분류 281 (0.832588) = `Resnet50TvTest`; [evta_multi4_alux3.md](evta_multi4_alux3.md) §6.2). 그래서 그 줄의 EVTA 4개 값은 Tv 모델의 값이고 연산량도 8.178 GOP다.

### 6.5 ResNet50Tv의 CPU 일을 EVTA로 (2026-11-24)

§6.4에서 `Resnet50TvTest`에만 CPU 일이 4.7 ms 남아 있었다(Caffe2 `Resnet50Test`는 64.48 ms로 3.9 ms 빠르다).

| CPU 일 (EVTA 1개) | 왜 남았나 | 바꾼 것 |
|---|---|---|
| 입력 전처리 2.87 ms: `quantize` 0.32, `elemsub`(mean) 0.50, `elemdiv`(std) 0.71, `transpose` 1.34 | torchvision 모델의 `_Sub`가 quantize 출력 버퍼에 제자리(in place)로 쓴다. VTASave `findInputPreprocess`가 `dest == 입력`이면, 그리고 그 버퍼의 사용자가 3이면 멈췄다 | 제자리 elemsub / elemdiv를 받는다(그런 명령 수만큼 사용자 수를 더 센다). 이제 `preprocess_conv0pack_stream`이 첫 conv 입력 복사 안에서 채널별 256칸 표로 한다(Caffe2 판과 같은 경로, 표는 CPU elemsub / elemdiv와 같은 계산) |
| layer4.0 relu 1.80 ms (`relu(..., 1/32, 1/16)`) | relu 출력 scale이 입력의 2배(거칠다). conv epilogue는 같거나 2^q 작은 scale만 받았다(q ≥ 0). 또 add가 residual 버퍼에 제자리로 써서, chain 검사("chain의 값은 chain만 읽는다")가 residual을 만든 conv3을 세어 chain 전체(add 포함)를 버렸다 | VTASave `findResidualFusions`: q = −1..−7이면 `CLIP 0..127` 뒤에 `RQ round 1, shift −q`(CPU relu와 같은 반올림). residual은 만든 conv 하나를 더 센다. vtalib-systolic `lowerEpilogue`: 단항 부분의 세 번째 꼴 `clip((x + 2^(k−1)) >> k, a, b)`(kind 3)를 기본 ALU ADD / SHR / MAX / MIN으로(표가 아니라서 `_amul`처럼 ALU 확장이 없어도 EVTA에서 돈다) |

- **같은지:** 보드(`_alux3`)에서 EVTA conv dump 106개(53개 × 2회) 중 layer4.0 downsample conv의 2개만 다르다. 그 conv의 출력이 이제 relu와 반올림 shift 뒤의 값이라서이고, 새 dump = 옛 dump에 `(max(x, 0) + 1) >> 1`을 한 것과 100,352 byte 모두 같다. 나머지 dump와 결과(281, 0.832588)는 같다. 그래서 정확도(ImageNet val 75.29 %)는 그대로다. `EVTA_EPI_CHECK=1 EVTA_RES_CHECK=1` 38건 0 differ.
- **vtalib 시뮬레이터:** `tests/run_epi_test.sh`에 kind 3 경우 5개(이 모양 그대로, 제자리, add 없는 relu 4배, 반올림 shift + clip, add 뒤 shift 7)와 무작위 12개를 더했다. 네 방식(rq 끔 / 켬 / MADD 없음 / ALU 확장 없음) 모두 0 differ이고, `EVTA_EPI_CHECK`로 kind 3이 EVTA에서 돈 것(ALU 확장 없음 포함)을 확인했다.
- weights 파일은 mean / std 상수(300 KB)가 빠져 25.63 MB가 됐다. multi4 copy 4개도 같은 컴파일러로 다시 만들었다(`gen_multi4_bundles.sh MultiEVTAResnet50TvTest`, copy 0 = single).

| | 전 (§6.4) | 후 | fps | GOPS (가동률) |
|---|---|---|---|---|
| EVTA 1개 `Resnet50TvTest` (`_alux3`) | 68.41 ms | **63.68 ms** | 14.6 → **15.7** | 119.6 → 128.4 (58 → 63 %) |
| EVTA 4개 `MultiEVTAResnet50TvTest` (`_amul`, `-l` 없이) | 75.57 ms | **70.67 ms** | 52.9 → **56.6** | 433 → 463 (53 → 57 %) |

- GOPS는 모델의 연산량 8.178 GOP로 셈했다. `run_prof.sh`는 이제 8.251 GOP를 찍는다: 전처리가 들어간 첫 conv가 행마다 나눠 도는 판(stream, 겹치는 행을 다시 계산)이라 EVTA가 하는 연산이 0.9 % 많다(Caffe2 판과 같다).
- DPU S 대비: EVTA 4개 56.6 대 79.9 fps(71 %), EVTA 1개 15.7 대 79.9(20 %).

### 6.6 MobileNetV2Tf multi4의 경쟁분 (2026-11-24)

DPU S(270장/s)를 넘으려면 copy당 14.81 ms가 되어야 한다. 지금은 16.7 ms다. 혼자 돌 때 14.7 ms이므로, 늘어난 2 ms가 4개가 함께 돌아서 생긴 경쟁분이다.

**잰 방법:** 시간 측정 코드가 없는 `_sys` 실행 파일로 벽시계 처리량을 쟀다. `multi_threads_main.cpp`에 두 가지를 더했다.
- `MULTI_FREE=1`: copy들이 추론마다 barrier에서 기다리지 않고 각자 돈다.
- `MULTI_STAGGER_US=<us>`: copy i의 출발을 i × us 늦춘다.
- 둘 다 `THROUGHPUT ... images/s (ms per image per copy)` 줄을 찍는다(2번째 run부터 센다).

**알게 된 것:**
- barrier는 거의 상관없다: barrier 231–236장/s, free 236–245장/s, stagger 224–245장/s(잡음 ±2–4 %). `run_prof.sh`의 235.6 fps는 실제 처리량과 맞다.
- 같이 도는 copy 수에 비례한다(copy당 ms): 1개 14.72, 2개 15.2, 3개 15.7, 4개 16.7. HP 포트 쌍과는 거의 상관없다(DDR 포트를 함께 쓰는 HP1 + HP2도 +0.1 ms).
- EVTA 하나가 추론 한 번에 DDR로 옮기는 양은 11.7 MB다(`EVTA_REPLAY_LOG=2`: wgt 4.43, inp 3.94, out 3.12 MB). 평균 1.5 GB/s, 4개를 합쳐 약 6 GB/s로 DDR4 최대치의 1/3이다. 대역이 꽉 찬 것이 아니라 늦어진 응답을 기다리는 시간으로 본다.
- 늘어난 시간이 큰 층: conv0 +0.39, expanded_conv_1 expand +0.29, 첫 depthwise +0.13, expanded_conv project +0.09 ms(모두 112×112). 나머지는 층마다 +0.01–0.03 ms다.
- 4개 동시 실행에서 schedule을 다시 찾으면 3개 모양이 바뀐다. 처리량은 +0.9–1.5 %(copy당 약 −0.2 ms)다([evta_sched_search.md](evta_sched_search.md) §5; `VTASchedules.h`에 넣었다).

**다음:** depthwise를 더 효율적으로 한다. 지금은 16×16 GEMM의 대각선만 쓴다. depthwise는 copy당 약 6 ms로 가장 큰 덩어리다([evta_todo.md](evta_todo.md) §5).

### 6.7 MobileNetV2Tf multi4: 호출 종류별 시간, EVTA run 안의 GEMM 하한 (2026-11-25, ubun)

depthwise 장치와 conv 개선을 정하려고 다시 쟀다.

**조건:**
- bitstream: `..._4evta_sa_amul_400mhz_hp322_rq.bin`. lockstep 없음, 25회.
- 실행 파일: 11-24 `build_multievtax4_systimed`(vtalib `16ff33a`). bundle은 11-22에 만든 것이다.
- §6.6의 새 schedule 세 개는 `EVTA_SCHED`로 넣었다.

**처리량:** 4개 동시 copy당 16.43–16.75 ms, **238.3 fps**. copy 0 혼자 14.84 ms(67.4 fps).

**호출 종류별 시간**(`timing_<cpp>.csv`를 run 2부터 run마다 더한 값의 중앙값, ms):

| | 혼자 (`singlevta`) | 4개 동시 (copy 넷) |
|---|---|---|
| conv(1×1 / 3×3, conv0 포함, EVTA) | 7.89 | 8.83 / 8.95 / 9.01 / 8.83 |
| depthwise(`dw_convolution_evta`) | 5.95 | 6.29 / 6.35 / 6.37 / 6.31 |
| `VTABufferInvalidate` | 0.48 | 0.50 |
| fc(EVTA) | 0.29 | 0.32–0.36 |
| 그 밖 | 약 0.2 | 약 0.3 |

- 4개가 함께 돌아 늘어나는 몫은 대부분 conv다(+1.0 ms). depthwise는 +0.35 ms다.

**EVTA run 안**(`EVTA_REPLAY_LOG=2`, `singlevta` 혼자, 마지막 run). GEMM 하한 = GEMM 안쪽 반복 수 / 400 MHz.

| | 호출 | 벽시계 | EVTA run 합 | GEMM 하한 | ALU 반복 | DRAM wgt / inp / out |
|---|---|---|---|---|---|---|
| conv(`convolution_wo_tr`) | 35 | 8.66 ms | 7.77 ms | 3.73 ms | 46,550 | 2.2 / 4.0 / 4.2 MB |
| depthwise | 17 | 6.24 ms | 5.84 ms | 3.60 ms | 143,864 | 1.3 / 3.9 / 2.2 MB |
| fc | 1 | 0.31 ms | 0.29 ms | 0.01 ms | 0 | 1.2 MB |
| avgpool | 1 | 0.08 ms | 0.06 ms | 0.02 ms | 4,000 | |

- **depthwise는 연산이 묶고 있다.**
  - 대각 GEMM 하한 3.60 ms와 채널별 SHR(ALU 143,864번, II 2로 약 0.72 ms)을 더하면 run 시간의 약 75 %다.
  - 무거운 층은 112×112 / 56×56의 첫 세 층이다(0.75–1.0 ms씩).
  - tap 9개를 한 번에 하는 장치(144 MAC/cycle)에 채널별 shift까지 넣으면, GEMM 하한은 약 0.4 ms가 되고 ALU 패스는 없어진다.
  - 그러면 DMA(inp 3.9 + out 2.2 MB, weight는 대각을 풀어 1/16)가 남는다. depthwise는 2–2.5 ms 정도로 보고, multi4는 copy당 12.5–13 ms, 약 305–320 fps가 된다(계산값).
- **conv는 EVTA run이 GEMM 하한의 2.1배다**(7.77 대 3.73 ms). 4개 동시이면 1.0 ms가 더 는다. depthwise 다음의 큰 덩어리다.

**conv 쪽에서 GEMM 하한 밖의 시간**(같은 측정을 층별로 나눈 것; 혼자 / 4개 동시 copy 0, ms):

| 무엇 | 시간 | 내용 |
|---|---|---|
| conv0(stream) | 1.66 / 1.83 (GEMM 하한 0.31) | **CPU 입력 묶기가 묶고 있다.** `EVTA_INPUT_STREAM=0`으로 나누면 CPU `preprocess_conv0pack_stream` 1.31 + EVTA run 0.78(0.84 벽시계)이다. stream은 그중 0.5 ms를 겹칠 뿐이다 |
| 호출마다 CPU 쪽 | conv 0.89 + depthwise 0.39 | 벽시계 − EVTA run. 호출마다 20–25 us(replay 재배치, flush, 시작 / 기다림) |
| `VTABufferInvalidate` | 0.48 / 0.50 | EVTA conv / depthwise 출력마다 한 번(가장 큰 것은 expanded_conv_1 expand 출력 1.2 MB의 0.09 ms). 출력을 읽는 쪽이 EVTA뿐이어도 부른다 |
| 7×7 project 세 개(960 → 160 / 320) | 1.02 (GEMM 하한 0.30) | weight LOAD에 묶임(150–300 KB, 0.6–0.65 GB/s) |
| expanded_conv_1 expand(112×112, 16 → 96) | 0.78 / 0.88 (GEMM 하한 0.38) | 출력 1.2 MB STORE |
| 나머지 conv 28개 | 하한의 1.5–2배 | run마다 약 30–60 us 더 |

- 먼저 할 것(소프트웨어만, EVTA 1개에도 듣는다):
  1. conv0 입력 묶기를 빠르게 한다(1.31 ms; 입력 600 KB float → 416 KB). 끝(§6.8): 혼자 1.23 → 0.73 ms, multi4 238.3 → 246.5 fps.
  2. 출력을 EVTA만 읽는 buffer의 invalidate를 뺀다(0.5 ms). 끝(§6.9): multi4 246.5 → 254.5 fps.
  3. 호출마다의 CPU 쪽 시간을 줄인다(1.3 ms).
- 셋을 합쳐 copy당 2 ms 남짓이면, depthwise 장치 없이도 DPU S(14.8 ms)에 닿는다(계산값).

**다시 재는 법**(`vtabundles_xcmpl/`):
```bash
S='112,112,32,0,3,1:2,4,112;112,112,32,16,1,1:1,16,112;112,112,16,96,1,1:2,2,112'
sudo /bin/sh -c "EVTA_SCHED=\"$S\" hw_multievtax4/script/run_prof.sh -s _systimed -n 25 MultiEVTAMobileNetV2TfTest"
sudo /bin/sh -c "PROF_EXE=singlevtaMobileNetV2TfBundle EVTA_REPLAY_LOG=2 EVTA_SCHED=\"$S\" hw_multievtax4/script/run_prof.sh -s _systimed -n 3 MultiEVTAMobileNetV2TfTest"
# conv0 without the input stream (CPU pack and EVTA run apart): add EVTA_INPUT_STREAM=0 to the line above
```
- `EVTA_RUN` 줄의 필드는 EVTA, replay id, segment, 명령 수, us, GEMM 반복, ALU 반복, 그리고 uop / wgt / inp / acc / out 바이트다.
- 같은 모양의 호출은 replay id를 같이 쓴다(40개 id, EVTA 호출 54개). 그래서 마지막 run의 `segment 0` 순서와 `timing.csv`의 EVTA 호출 순서로 짝을 지었다. EVTA run이 없는 호출(`preprocess_conv0pack_stream`)은 빼야 한다.

### 6.8 conv0 입력 묶기를 빠르게 (2026-11-25, ubun, vtalib-systolic `b5c4e7d`)

§6.7의 1번이다.

**나눠 잼:** vtalib-systolic `EVTA_INPUT_STREAM_TIME=1`(`163dd9b`)은 stream마다 CPU 묶기 시간과 flush 시간을 찍는다.
- 결과는 묶기 1.23 ms, flush 0.05 ms였다.
- 묶기 함수만 떼어 보드에서 잰 bench(OMP 1, 입력이 cache에 없을 때)도 1.24 ms였다. 그중 quantize가 0.51 ms, 묶기 table이 0.28 ms, 나머지는 입력 600 KB를 DRAM에서 읽는 몫이다.

**바꾼 것**(`CPUBundle_generic.cpp`, 출력 바이트는 같음):
- `conv0packRows`: 3×3 / 2를 3채널에 거는 경우(`run` 9, `CO` 32; MobileNetV2 conv0)는 pixel마다 `vqtbl4q` 두 번 대신 `vext` + `vbsl` / `vand`로 묶는다.
  - channel 0–15는 0번 줄의 바이트 0–8과 1번 줄의 바이트 0–6이다.
  - channel 16–17은 1번 줄의 바이트 7–8이다.
- `preprocess_conv0pack_rows`(NCHW, 3채널): 같은 plane의 다음 줄을 prefetch한다. offset이 0이고 scale이 2의 거듭제곱이면 `vaddq`를 뺀다(`preprocessQuant16Mul`).
- bench: 1.24 → 0.86 ms.

**보드**(`_amul` hp322, 25회; 실행 파일은 보드에서 따로 빌드한 `_pcsysubun`, 같은 bundle):

| | 전 (§6.7) | 후 |
|---|---|---|
| CPU 묶기(`EVTA_INPUT_STREAM_TIME`), 혼자 | 1.23 ms | 0.73 ms |
| CPU 묶기, 4개 동시 | | 0.98–1.07 ms (flush 0.09–0.16) |
| conv0 호출(stream 포함), 혼자 / 4개 동시 copy 0 | 1.66 / 1.83 ms | **0.97 / 1.35 ms** |
| 혼자 1장 | 14.84 ms | **14.35 ms** |
| 4개 동시 | 238.3 fps (copy당 16.43–16.75) | **246.5 fps** (15.87–16.19) |

- 분류는 같다: 282 (0.322088).
- **혼자 돌 때** conv0은 이제 EVTA run(0.78 ms)에 묶인다.
- **4개 동시이면** 묶기가 1.0 ms로 늘어 아직 CPU에 묶인다. 4개 core가 DRAM을 같이 쓰기 때문이다.
- **더 줄이려면** 입력 자체를 줄여야 한다. float 600 KB 대신 uint8 그림 150 KB를 받고, 채널별 256칸 표로 정규화와 quantize를 한 번에 한다. 그러려면 bundle 입력 형식(VTASave, main)을 바꿔야 한다.
  - DPU의 성능 수치는 int8로 준비한 입력으로 잰다고 알고 있다(확인 필요). 이 입력 쪽 시간은 견줄 때 따로 적는다.

### 6.9 EVTA만 읽는 출력의 invalidate를 뺌 (2026-11-25, ubun, VTASave `-vta-skip-evta-invalidate`)

§6.7의 2번이다.

**문제:**
- VTASave는 EVTA 출력마다 `VTABufferInvalidate`(cache line마다 `dc civac`)를 내보낸다. MobileNetV2에서는 52번, 한 장에 0.48 ms다.
- invalidate는 그 출력을 CPU가 읽을 때만 필요하다. 그런데 MobileNetV2 출력의 대부분은 다음 EVTA 호출만 읽는다(DRAM에서 LOAD).

**바꾼 것:**
- `VTASave.cpp` `dropEvtaOnlyInvalidates`를 `exportBundleEntry`에서 bundle 본문에 건다. 옵션은 `-vta-skip-evta-invalidate`이고 기본은 켬이다.
- 문장이 한 줄씩이라서(`timed_bundle.py`와 같은 전제) 생성된 코드를 줄 단위로 본다.
  - 그 buffer의 이름: invalidate한 이름, 그리고 그 이름들로 선언한 모든 pointer(`int8_t* A = B;`, `VTABufferGetVirtAddr`)다.
  - invalidate 뒤부터 그 buffer를 `VTABufferFree`하거나 다시 invalidate할 때까지, 이름이 나오는 줄이 모두 아래 셋 중 하나이면 invalidate를 뺀다.
    - pointer 선언
    - epilogue residual 저장(`<x>_epi.t[k] = ...;`). 이때 그 epilogue 이름도 함께 따라간다.
    - 허용 목록의 호출: `convolution_wo_tr`, `_res`, `_pool`, `dw_convolution_evta`, `maxpool_evta`, `VTASetConvEpilogue`
  - 그 밖(CPU 함수, `if (!avgpool_evta(...)) avgpool(...)` 같은 대체 경로, 함수 끝)이 나오면 invalidate를 남긴다.
- 허용 목록 함수의 CPU 경로(대체 경로, `EVTA_RES_CHECK`, `EVTA_DUMP_CONV`)는 두 vtalib 모두 읽는 입력을 스스로 invalidate한다(확인함).
  - `fullyconnected_evta_packed`는 대체 경로 `fc_packed_cpu`가 입력을 invalidate하지 않아서 목록에 넣지 않았다.
- 남는 invalidate(보드의 지금 bundle에 걸어 봄):

  | bundle | 전 | 후 | 남은 것 |
  |---|---|---|---|
  | MobileNetV2(Tf) | 52 | 1 | Conv_1 출력(avgpool 대체 경로가 CPU로 읽음) |
  | Resnet18 | 21 | 1 | 마지막 conv 출력 |
  | Resnet50Tv | 54 | 1 | 마지막 conv 출력 |
  | VGG16 | 17 | 1 | 마지막 conv 출력 |
  | DeiT | 75 | 75 | 읽는 호출(matmul, layer norm 등)이 목록 밖 |

**보드**(`_amul` hp322, 25회, §6.8의 vtalib):
- model-compiler는 아직 다시 빌드하지 않았다(보드 공유 트리를 pull할 수 없음).
- 그래서 같은 함수를 떼어 만든 도구로 지금 bundle 4개(`MultiEVTAMobileNetV2TfTest`)를 바꿔 따로 빌드했다(`~/JO/ubun_wt/`).
- VTASave.cpp 자체는 보드 `Debug2_remote`의 옵션으로 컴파일만 확인했다.

| | §6.8 | 후 |
|---|---|---|
| `VTABufferInvalidate` 합 / 장 | 0.48 ms | 0.005 ms |
| 혼자 1장 | 14.35 ms | **13.85 ms** |
| 4개 동시 | 246.5 fps | **254.5 fps** (copy당 15.72–16.00 ms) |

- 분류는 같다: 282 (0.322088).
- **진짜 model-compiler로 확인**(같은 날 18:10, 보드 공유 트리를 pull한 뒤):
  - 보드 `Debug2_remote`의 model-compiler를 다시 빌드하고(`VTASave.cpp`만), multi4 MobileNetV2(QAT) / Resnet18 / VGG16을 옵션을 켜고 끄고 만들었다.
  - 차이는 invalidate 줄(52 → 1, 21 → 1, 17 → 1)과 옵션 주석 한 줄뿐이다. weights는 같고, 측정에 쓴 도구의 출력과 바이트가 같다.
  - MobileNetV2 실행: conv 출력 dump 208개가 켜고 끈 것 사이에 같다. `EVTA_RES_CHECK` 228개 0 differ, 282 (0.920282).
  - MobileNetV2Tf도 같은 방법으로 확인했다.
    - model은 보드의 `Debug2_remote`에 없어서(bundle만 있음) ubun에서 다시 만들었다(`vta/bundles/MobileNetV2TfTest/CMakeLists.txt` 머리의 curl + `tfl2onnx.py`; md5 `2b5735a5629a…`로 같다). profile은 git의 `calib/mobilenetv2_tf_calib_n200_b2048.yaml.gz`다.
    - invalidate 52 → 1, 측정 도구 출력과 같은 바이트, dump 208개 같음, `EVTA_RES_CHECK` 228개 0 differ, 282 (0.322088).
    - 지금 컴파일러로 만들면 §6.6의 112×112 schedule 세 개(`744b1fb`)가 bundle에 들어간다. 공유 bundle(11-22)과는 그 세 호출과 주석 두 줄만 다르다. weights는 같다.
    - 이 bundle로 multi4 252.2 fps, 혼자 13.95 ms(float 입력, 1번 잼; §6.10 같은 날 float 247.4 fps / 14.01 ms).
- **공유 bundle을 다시 만듦**(같은 날 19:00, ubuntu2가 model / profile을 `Debug2_remote/vta/bundles/MobileNetV2TfTest/`에 넣은 뒤; md5가 ubun의 것과 같다):
  - `gen_calib_bundle.sh MobileNetV2TfTest <profile>`, `gen_multi4_bundles.sh MultiEVTAMobileNetV2TfTest`, `collect_hw_bundles.py`, 보드 `build_sys`, `build_systimed`,
    `build_multievtax4_sys`, `build_multievtax4_systimed`에서 다시 빌드했다. 이전 bundle과 실행 파일은 `~xilinx/JO/ubun_wt/old_mbv2tf/`에 두었다.
  - 이전 실행 파일과 견줌(single은 `_alux3` single bitstream, multi4는 `_amul` hp322):
    - conv 출력 dump 208개가 같다(single, multi4 copy 0). `EVTA_RES_CHECK` 228개 0 differ(single, multi4). 282 (0.322088).
    - ImageNet val 1,000장: 출력 hash 1,000개가 같고, top-1 680 / 1000으로 같다.
  - `run_prof.sh -s _systimed`(float 입력):

    | | §6.4 (11-24) | 다시 만든 bundle |
    |---|---|---|
    | EVTA 1개 `MobileNetV2TfTest` (`_alux3`) | 14.41 ms | **13.43 ms** (74.5 fps) |
    | EVTA 4개 `MultiEVTAMobileNetV2TfTest` | 235.6 fps | **250.7 fps** (혼자 copy 0 13.94 ms) |

    11-24 뒤에 바뀐 것(새 schedule `744b1fb`, conv0 묶기 §6.8, invalidate §6.9, vtalib)이 모두 들어 있다.
- 오늘 바꾼 두 가지(§6.8, §6.9)를 합치면 multi4가 238.3 → 254.5 fps(+6.8 %)이고, DPU S 270 fps의 94 %다.

### 6.10 int8 입력을 미리 만들어 읽음 (2026-11-25, ubun, `d4d8ddf2`)

**지금까지:**
- bundle 입력은 float NCHW(224×224×3, 600 KB)다.
- conv0 입력 묶기(`preprocess_conv0pack_stream`)가 float → int8 quantize를 한다. 이 시간은 추론 시간에 들어 있었다.
- scale / offset / table은 컴파일러가 calibration profile과 schema로 정해 bundle 코드에 적는다. MobileNetV2Tf는 scale 1/128, offset 0, table 없음이다.

**바꾼 것:** int8 입력을 고를 수 있다. 같은 날 저녁부터는 int8이 기본이다: main이 그림 `<이름>.png`의 `<이름>.i8`을 `$INPUT_INT8_DIR`, 그림의 dir, 실행 Dir의 `i8/`에서 찾고, 없으면 float로 간다(`INPUT_INT8=0`이면 늘 float; quantize가 다른 `.i8`이면 경고 후 float). 아래는 처음(float 기본) 때의 설명이다.
- vtalib-systolic(`VTAInputInt8.h`, `VTABundle.cpp`, `CPUBundle_generic.cpp`):
  - `preprocess_conv0pack_stream`은 첫 호출의 quantize를 기록한다(`VTAInputInt8Info`).
  - `VTAInputQuantize`는 그 quantize로 float 그림을 int8로 바꾼다. 묶기와 같은 함수(`PreprocessRow`)를 쓰므로 바이트가 같다.
  - `VTASetInputInt8(d)` 뒤에는 그 thread의 묶기가 입력을 int8로 읽고 바이트만 옮긴다(`preprocess_conv0pack_rows_i8`).
  - int8 입력을 만든 quantize(scale / offset / table hash / 모양)가 bundle과 다르면 둘을 찍고 exit 6이다.
- 공통 main(`multi_threads_main.cpp`, 10곳 같은 파일):
  - 그림 인자나 `EVAL_LIST` 줄이 `.i8`이면 int8 입력이다. 헤더 40바이트(`EVTAI8`, quantize) 다음에 N×C×H×W 바이트가 온다.
  - `INPUT_INT8_SAVE=<dir>`: copy 0이 첫 그림을 float로 한 번 돌려 quantize를 얻는다. 그다음 그림마다 `<dir>/<이름>.i8`을 쓴다. `EVAL_LIST`이면 `<dir>/eval_list.txt`도 쓴다.
  - scale은 calibration yaml이 아니라 bundle에서 가져온다. 2의 거듭제곱 scale은 컴파일러가 schema로 정하기 때문이다.
- `run_prof.sh`: `PROF_INPUT=<file>`이면 run 줄의 그림 대신 그 입력을 쓴다.
- bundle과 model-compiler는 바뀌지 않았다. vta/vtalib로 빌드한 main은 `.i8`을 받지 않는다(`VTA_INPUT_INT8` 없음).

```bash
# 보드 (vtabundles_xcmpl/hw_multievtax4/MultiEVTAMobileNetV2TfTest, bitstream을 올린 뒤)
sudo INPUT_INT8_SAVE=/tmp/i8 ./singlevtaMobileNetV2TfBundle_pcsysubun <cat_285.png>     # -> /tmp/i8/cat_285.i8
sudo EVAL_LIST=<list> INPUT_INT8_SAVE=<dir> ./singlevtaMobileNetV2TfBundle_pcsysubun     # 셋 전체 + <dir>/eval_list.txt
sudo /bin/sh -c "PROF_INPUT=/tmp/i8/cat_285.i8 hw_multievtax4/script/run_prof.sh -s _pcsysubun MultiEVTAMobileNetV2TfTest"
```

**맞는지:**
- cat_285: float / int8 100번씩, EVTA conv 출력 5,200개(`EVTA_DUMP_CONV`)가 모두 같다. 분류 282 (0.322088).
- ImageNet val 200장(`EVAL_LIST`, `EVAL_HASH=1`): 출력 hash 200개가 모두 같다. top-1 141 / 200. 셋 전체 시간은 5.7 → 3.5 s(PNG 풀기가 빠짐).

**보드**(`_amul` hp322, §6.9의 bundle, 25회, 번갈아 3번):

| | float(png) | int8(`.i8`) |
|---|---|---|
| CPU 묶기(`EVTA_INPUT_STREAM_TIME`), 혼자 | 0.88–0.90 ms | 0.37 ms |
| CPU 묶기, 4개 동시 | 1.02–1.09 ms (flush 0.11–0.17) | 0.59–0.61 ms (flush 0.07–0.08) |
| 혼자 1장 | 14.01–14.03 ms | **13.79 ms** |
| 4개 동시 | 247.1 / 248.5 / 246.5 fps | **252.1 / 254.3 / 253.1 fps** |

- int8 입력으로 multi4가 평균 247.4 → 253.2 fps(+2.3 %)다.
- **기준이 §6.9와 다르다.** 오늘 float는 §6.9(13.85 ms, 254.5 fps)보다 느리다. 묶기도 §6.8의 0.73 ms가 아니라 0.88 ms다.
  - 바꾸기 전 vtalib(`167ab44`)로 다시 빌드해도 같았다(묶기 0.88 ms, 1장 14.016 ms). 그래서 바뀐 코드 탓이 아니라 그날 보드 상태로 본다.
  - 같은 때 번갈아 잰 위 표가 비교 기준이다.
- **줄어든 몫이 묶기 줄어든 몫보다 작다.** 혼자일 때 묶기는 0.5 ms 줄었지만 1장은 0.22 ms 줄었다. 묶기가 conv0의 EVTA run과 겹쳐 돌기 때문이다(§6.8).
- **DPU와 견줄 때:** DPU 수치가 미리 int8로 만든 입력으로 잰 것인지는 확인하지 못했다(§7). 두 경우를 함께 적는다.

### 6.11 2-clock GEMM, GEMM 4배(p2c2), RTL DMA 뒤 다시 잼 (2026-12-04, ubuntu2)

**무엇이 바뀌었나(11-24 뒤):**
- RTL load / store(`_dma2`, [evta_dma.md](evta_dma.md)).
- GEMM을 EVTA 클럭의 2배에서(`_2clk`, [evta_gemm_2clk.md](evta_gemm_2clk.md)).
- GEMM 4배(`_p2c2`, [evta_fusion_gemm_design.md](evta_fusion_gemm_design.md) §10–12). EVTA 4개에는 DSP가 모자라 EVTA 3개(multi3)로 넣었다.

**측정 조건:**
- 보드가 조용할 때(새벽, 다른 사용자 없음) 판을 번갈아 2번 쟀다. 두 번의 차이는 1 % 안이다.
- 실행 파일은 PC cross build이고 vtalib-systolic `782864f`, bundle은 11-25 컴파일러다.
- EVTA 1개는 `_pcsysU`(`run_prof.sh -n 25`, 1장 ms), 여러 개는 `_pcsysuop`(`MULTI_RUNS` 25, `MULTI_MASK=7`로 copy 3개)로 쟀다.
- fps = copy 수 / copy당 1장 시간이다. GOPS = 8.178 GOP × fps, 가동률 = GOPS / peak다.
- p2c2 판은 x 제한(−127) 때문에 출력이 조금 다르다(cat 신뢰도 0.832563 대 0.832588). 그래서 표 아래 정확도는 p2c2에 맞지 않고, 50,000장은 아직 재지 않았다.

| ResNet50 (torchvision) | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | 1장<br>ms | fps | GOPS | 가동률<br>% | DPU S 대비<br>fps % |
|---|---|---|---|---|---|---|---|---|
| DPU S (B4096 1개, 1 thread) | 2,048 | 281 / 562 | 1,151 | 12.5 | 79.9 | 655 | 57 | 100 |
| DPU T (B4096 3개) | 3 × 2,048 | 281 / 562 | 3,453 | – | 189.7 | 1,555 | 45 | 237 |
| EVTA 1개 `_alux3_dma2` | 256 | 400 / 400 | 204.8 | 56.48 | 17.7 | 145 | 71 | 22 |
| EVTA 1개 `_amul_dw_2clk_dma2` | 512 | 278.1 / 556.25 | 284.8 | 47.65 | 21.0 | 172 | 60 | 26 |
| EVTA 1개 `_amul_dw_p2c2_dma2` | 1,024 | 391.7 / 391.7 | 802.2 | 36.64 | 27.3 | 223 | 28 | 34 |
| EVTA 4개 `_amul_dw_dma2` (기본판) | 4 × 256 | 395.8 / 395.8 | 810.6 | 57.34 | 69.8 | 571 | 70 | 87 |
| EVTA 4개 `_amul_dw_2clk_dma2` | 4 × 512 | 262.5 / 525 | 1,075 | 51.48 | 77.7 | 635 | 59 | 97 |
| **EVTA 3개 `_amul_p2c2_dma2`** | 3 × 1,024 | 379.2 / 379.2 | 2,330 | 37.19 | **80.7** | **660** | 28 | **101** |
- top-1 float → int8(ImageNet val 50,000): DPU S 76.1 → 76.0 %(−0.1 %p). EVTA 행은 p2c2 말고 모두 출력 byte가 같아 한 값이다: 76.15 → 75.29 %(−0.86 %p). p2c2는 출력이 조금 달라 재지 않았다.

| MobileNetV2 (TF-slim) | fps | DPU S 270.0 대비 % |
|---|---|---|
| EVTA 1개 `_amul_dw_2clk_dma2` | 97.8 (10.22 ms) | 36 |
| EVTA 1개 `_amul_dw_p2c2_dma2` | 99.0 (10.10 ms) | 37 |
| EVTA 4개 `_amul_dw_dma2` | 338.5 | 125 |
| **EVTA 4개 `_amul_dw_2clk_dma2`** | **343.2** | **127** |
| EVTA 3개 `_amul_p2c2_dma2`(DWU 없음) | 262.5 | 97 |
- top-1 float → int8(ImageNet val 50,000): DPU S 70.13 → 67.67 %(−2.46 %p). EVTA 행은 p2c2 말고 모두 출력 byte가 같아 한 값이다: 71.80 → 68.43 %(−3.37 %p). p2c2는 출력이 조금 달라 재지 않았다.

**읽을 것**
- **ResNet50 처리량은 DPU S와 같아졌다.** EVTA 3개 p2c2 80.7 fps, EVTA 4개 2clk 77.7 fps 대 DPU S 79.9 fps다.
  - 11-24에는 71 %(56.6 fps)였다.
  - DPU T(B4096 3개)에는 43 %다.
- **격차가 남은 곳은 1장 지연과 가동률이다.**
  - 1장 지연: DPU S 12.5 ms 대 우리 EVTA 1개 최선 36.6 ms(p2c2)로 2.9배다.
  - 가동률: p2c2는 peak가 커졌지만 28 %다. 밖의 시간(load / store, ALU, CPU)이 남아 있기 때문이다([evta_gemm_2clk.md](evta_gemm_2clk.md) §9).
- **EVTA 3개 p2c2는 copy당 37.19 ms로 혼자(36.64 ms)와 거의 같다.** 서로 늦추지 않는다. HP 포트 0, 1, 3을 쓰고 DDR 포트가 겹치지 않는다.
- **MobileNetV2는 EVTA 4개 2clk가 DPU S의 127 %다.** p2c2 multi3는 DWU가 없어(DSP 부족) 97 %다.

### 6.12 EVTA 1개 2-clock 비동기 B (2026-12-05, ubuntu2)

- 판: `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_rq.bin`. EVTA 403.07 MHz, GEMM 579.41 MHz(서로 비동기), wgt LOAD HP 포트 2개([evta_gemm_2clk.md](evta_gemm_2clk.md) §10.1).
- 측정: 2026-12-05 새벽(보드 조용함), U(`_w2u` 290 / 580)와 번갈아 2번 잰 1장 평균. 실행 파일은 §6.11과 같은 PC cross build다. §6.11의 278 MHz 행과는 잰 날과 방법이 달라 U 행을 함께 둔다.
- 출력 byte가 2clk 판과 같아 정확도는 다시 재지 않았다(표 아래 값).

| ResNet50 (torchvision) | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | 1장<br>ms | fps | GOPS | 가동률<br>% | DPU S 대비<br>fps % |
|---|---|---|---|---|---|---|---|---|
| DPU S (B4096 1개, 1 thread) | 2,048 | 281 / 562 | 1,151 | 12.5 | 79.9 | 655 | 57 | 100 |
| EVTA 1개 U `_2clk_dma2_w2u` | 512 | 290 / 580 | 297.0 | 44.50 | 22.5 | 184 | 62 | 28 |
| **EVTA 1개 B `_2clka9_dma2_w2_g580`** | 512 | 403.1 / 579.4 | 296.7 | **42.28** | **23.7** | **193** | **65** | **30** |
- top-1 float → int8(ImageNet val 50,000): DPU S 76.1 → 76.0 %(−0.1 %p). EVTA 행은 p2c2 말고 모두 출력 byte가 같아 한 값이다: 76.15 → 75.29 %(−0.86 %p). p2c2는 출력이 조금 달라 재지 않았다.

| MobileNetV2 (TF-slim) | 1장<br>ms | fps | DPU S 270.0 대비 % |
|---|---|---|---|
| EVTA 1개 U | 9.58 | 104.4 | 39 |
| **EVTA 1개 B** | **8.88** | **112.6** | **42** |
- top-1 float → int8(ImageNet val 50,000): DPU S 70.13 → 67.67 %(−2.46 %p). EVTA 행은 p2c2 말고 모두 출력 byte가 같아 한 값이다: 71.80 → 68.43 %(−3.37 %p). p2c2는 출력이 조금 달라 재지 않았다.

- EVTA 1개 1장 지연은 p2c2(36.64 ms)가 아직 가장 짧다. B는 2clk 가운데 가장 빠르고 가동률이 65 %로 높다.
- EVTA 4개에 B 구조(비동기 다리)를 넣은 판은 아직 없다.

### 6.13 uint8 입력: DPU와 같은 범위로 재기 (`INPUT_UINT8=1`, 2026-12-16, ubuntu2)

**왜:** DPU의 벤치마크는 uint8 화소 → int8 입력 변환과 softmax를 시간에 넣는다(§7). 우리 기본(미리 만든 int8 입력, §6.10)은 그 변환이 시간 밖이고, float 입력은 변환이 DPU보다 비싸다(float 150,528개를 읽어 나누고 반올림). 같은 범위로 재려면 uint8 화소를 받아 실행마다 int8로 바꿔야 한다.

**어떻게:**
- **표 하나로 바꾼다.** main이 만드는 float 값은 화소 byte(0–255)와 채널만의 함수다. 그래서 채널마다 256가지 float를 bundle의 양자화(scale / offset / 컴파일러의 table)에 넣은 결과가 3 × 256 byte 표다.
- **vtalib-systolic(`VTAInputInt8.h`):** `VTAInputU8Table`이 그 표를 만든다. float 묶기와 같은 코드(`preprocess_quantize_input`)에 256칸짜리 그림을 넣어 만들므로 byte가 같다. `VTASetInputU8` 뒤에는 conv0 입력 묶기가 uint8 화소를 표로 바꾸면서 옮긴다(`preprocess_conv0pack_rows_u8`, NEON `vqtbl4q` 16화소씩).
- **공통 main:** `INPUT_UINT8=1`이면 PNG의 화소 byte를 입력 모양(NCHW / NHWC) 그대로 둔다. run 0은 float로 돌고(bundle이 양자화를 기록), run 1부터 표 입력이다. 표를 만든 뒤 한 번, 표로 바꾼 150,528 byte가 float 입력의 양자화와 같은지 세어 찍는다(다르면 float로 돈다).
- **기본값(12-17):** `INPUT_UINT8`을 주지 않으면 uint8 입력이다(DPU S와 같은 범위가 기본). `INPUT_UINT8=0`이나 `INPUT_INT8=1`이면 전처럼 미리 만든 `.i8`, `INPUT_INT8=0`이면 float다. 기본일 때 run 0은 `.i8`(없으면 float)로 돌고, 표가 맞지 않거나 conv0 묶기가 없는 bundle은 그 입력으로 계속 돈다. 보드 확인(`_pcsysU8d`, 번갈아 2번): 기본 9.880 / 9.882, `INPUT_UINT8=0` 9.739 / 9.737, `INPUT_INT8=0` 10.536 / 10.535 ms, 결과 같음.
- **시간에 든 것:** uint8 → int8 변환, conv0용 재배치, EVTA, 출력의 softmax와 argmax(`classify`)다. PNG 읽기는 없다. DPU의 `run()`과 같은 범위다.
- **하드웨어와 bundle은 그대로다.** 다음 장의 conv0 입력 미리 묶기(`EVTA_INPUT_PRE`)도 그대로 돈다.

**검증:** 세 모델 모두 "0 of 150528 bytes differ"이고, int8 입력과 conv dump(Resnet50Tv 212개, Resnet18 80개, MobileNetV2Tf 208개)가 모두 같다. top-1과 confidence도 같다.

**결과(`_st03j` 403.1 / 579.4 MHz, `run_prof.sh -s _pcsysU8 -n 100`, 입력을 번갈아 3번 평균, 1장 ms):**

| 모델 | int8<br>(미리 바꿈,<br>`INPUT_UINT8=0`) | **uint8**<br>(기본) | float<br>(`INPUT_INT8=0`) | uint8 − int8 |
|---|---|---|---|---|
| Resnet50Tv | 9.738 | **9.879** | 10.539 | +0.141 |
| Resnet18 | 4.110 | **4.113** | 4.451 | +0.003 |
| MobileNetV2Tf | 4.450 | **4.458** | 4.549 | +0.008 |

- **Resnet50Tv: 9.879 ms = 101.2 fps = 828 GOPS, DPU S(12.51 ms, 79.92 fps)의 126.7 %다.** 이것이 DPU와 같은 범위의 값이다.
- float 입력 대비 0.66 ms를 줄였다. int8 입력과의 차이는 Resnet50Tv만 0.14 ms이고 나머지 둘은 0.01 ms 안이다.
- Resnet50Tv만 차이가 큰 까닭은 재지 않았다.
- **나머지 모델(12-17, `_pcsysU8d`, `_st03j` 판, 번갈아 2번 평균, 1장 ms):** 일곱 모델 모두 표와 float 양자화가 같고(0 differ), int8 입력과 conv 출력 dump가 같고(Resnet50 212, MobileNetV2 208, VGG16 52, DeiT 295개), top-1과 confidence가 같다.

| 모델 | int8<br>(`INPUT_UINT8=0`) | **uint8**<br>(기본) | float<br>(`INPUT_INT8=0`) |
|---|---|---|---|
| Resnet50 | 9.706 | **9.848** | 9.994 |
| MobileNetV2 | 4.448 | **4.461** | 4.552 |
| VGG16 (CIFAR-10, 32 × 32) | 1.881 | **1.881** | 1.881 |
| DeiT-tiny (이 판은 ALU 확장이 없음) | 66.54 | **67.08** | 67.46 |

- top-1(ImageNet val)은 출력 byte가 같으므로 그대로다(Resnet50Tv 76.15 → 75.29 %).
- `EVAL_LIST`(정확도 측정)에는 `INPUT_UINT8`을 넣지 않았다(run 0이 float라 그림마다 쓸 수 없다).

```bash
# 보드, vtabundles_xcmpl에서 (root)
hw/script/run_prof.sh -s _pcsysU8d -n 100 Resnet50TvTest                      # uint8 (기본)
env INPUT_UINT8=0 hw/script/run_prof.sh -s _pcsysU8d -n 100 Resnet50TvTest    # 미리 만든 int8
grep -a "INPUT_UINT8 copy\|THROUGHPUT" hw/Resnet50TvTest/pcsysU8d.log
```

### 6.14 Resnet50Tv를 처음 판부터 다시 잼 (2026-12-17, ubuntu2)

DPU와 견주는 모델인 `Resnet50TvTest`는 11-22에 생겼다. 그 앞 단계는 Caffe2 Resnet50으로만 쟀으므로, 각 단계의 commit(컴파일러 · vtalib · main)과 그때의 bitstream으로 Resnet50Tv를 다시 쟀다. EVTA 1개, 1코어, 그림 1장 calibration이다. 단계마다의 값과 대조는 [resnet50_optimization.md](resnet50_optimization.md) §0, 방법은 [evta_hw_versions.md](evta_hw_versions.md) §4.4에 있다.

| 판 | GEMM<br>MAC / 클럭 | 1장<br>ms | fps | GOPS | DPU S<br>대비 % |
|---|---|---|---|---|---|
| (참고) 맨 처음 판, 첫 conv는 CPU<br>(ETRI 원본 EVTA) | 256 | 1,757 | 0.57 | 4.7 | 0.7 |
| **비교의 시작:** 맨 처음 판 + 첫 conv를 EVTA로 | 256 | 632 | 1.58 | 12.9 | 2.0 |
| Resnet18 기능이 들어간 뒤<br>(systolic `_sa_400mhz`) | 256 | 141.75 | 7.1 | 58 | 8.8 |
| requantize 판(`_rq`), schedule,<br>fc, 입력 겹침, DMA 묶기 | 256 | 72.61 | 13.8 | 113 | 17 |
| ALU 확장(`_alux3`), epilogue,<br>LOAD 앞당기기, schedule 다시 | 256 | 63.87 | 15.7 | 128 | 20 |
| calibration 200장 bundle(§6.4의 값) | 256 | 68.41 | 14.6 | 120 | 18 |
| 지금의 single `_st03j`, int8 입력 | 1,024 | 9.73 | 102.8 | 841 | 129 |
| 같음, uint8 입력(DPU와 같은 범위, §6.13) | 1,024 | **9.88** | **101.2** | **828** | **127** |
| DPU S (B4096 1개, 1 thread) | 2,048 | 12.51 | 79.92 | 653.6 | 100 |

- GOPS = 8.178 GOP × fps다. top-1은 11-22의 bundle부터 76.15 → 75.29 %(ImageNet val 50,000장)이고 그 앞 줄은 재지 않았다(그림 1장 calibration).
- 다시 잰 Caffe2 Resnet50은 13개 단계 모두 그때 적은 값과 0.1 ms 안팎으로 같았다.
- 같은 calibration의 bundle끼리 보면 632 → 9.88 ms(64배)다.

## 7. 조건이 다른 점 (해석할 때 주의)

- **calibration 셋:**
  - 우리는 ImageNetV2 200장이고, DPU는 보통 ImageNet train에서 고른다.
  - DPU에는 fast finetune(양자화 후 짧게 다시 학습하는 기능)도 있다. 표의 값이 그것을 썼는지는 알 수 없다.
- **시간에 넣은 것:**
  - **DPU의 E2E(Vitis AI 3.0 library 소스로 확인, 2026-12-16):** 벤치마크 틀 `benchmark.hpp`의 `main_for_performance`가 재는 구간은 `model->run(imgs)` 한 번이다.
    - **시간 밖:** 그림 읽기(`cv::imread`)와 모델 입력 크기로의 resize다. `ImageList`가 시작할 때 모두 읽어 메모리에 두고(`lazy_load_image = false`), `resize_images(width, height)`도 thread를 띄우기 전에 한다.
    - **시간 안:** uint8 화소 → int8 입력 변환(모델 설정의 mean / scale로 `(pixel − mean) × scale`, CPU, `setMeanScaleBGR`), DPU 실행, CPU의 softmax와 top-K(`classification_post_process`)다.
    - **fps:** 보낸 그림 수 ÷ 전체 벽시계 시간이다. `E2E_MEAN`은 위 구간의 평균, `DPU_MEAN`은 DPU만의 시간이다. UG1354는 1 thread 값을 (1000 ms ÷ E2E_mean) × batch라고 적는다.
    - **확인 못 한 것:** Model Zoo 표의 ZCU102 값을 낸 실행 파일이 이 틀을 쓴 `test_performance_*`인지는 문서에 없다. 표의 열 이름(E2E throughput, Single / Multi Thread)과 UG1354의 식이 이 틀과 맞을 뿐이다.
    - **뜻:** DPU S 79.92 fps에는 float 입력의 양자화는 없지만 **uint8 → int8 변환과 softmax는 들어 있다.** 그림 읽기와 resize는 없다. 앞에 적었던 "JPEG 읽기와 resize가 들어 있는 것으로 보인다"는 틀렸다.
  - 우리 시간에는 PNG 읽기가 없다. 우리 main은 이미 224로 자른 PNG를 읽는다.
  - 첫 conv용 재배치는 들어 있다. float 입력의 양자화는 11-25까지 들어 있었고, 그 뒤 기본(미리 만든 int8 입력, §6.10)에는 없다. float 입력이면 Resnet50Tv `_rqa` 1장이 +0.59 ms, Resnet18 +0.52 ms다(12-11).
  - **같은 범위로 맞추면(12-16, `_st03j` 기본 판, 번갈아 3번):** int8 입력 9.737 ms(102.7 fps, DPU S의 128.5 %), float 입력(`INPUT_INT8=0`, 실행 중 양자화) 10.538 ms(94.9 fps, 118.7 %)다. DPU와 같은 범위는 uint8 입력 → int8 변환을 넣은 값이다: `INPUT_UINT8=1`로 **9.879 ms(101.2 fps, DPU S의 126.7 %)**다(§6.13).
- **thread:**
  - 우리 EVTA 1개는 CPU 1코어(OMP 1)로 쟀다. DPU S와 같은 조건이다.
  - EVTA 4개는 copy마다 1코어, 모두 4코어다.
- **보드:** DPU는 281 MHz이고 보드 revision 05다. 우리는 연구실 ZCU102다. PL에 결함 행(Y219)이 있어 EVTA 4개 판은 그 행을 피해 배치한다.
- **연산량:** MobileNetV2는 채널을 넓힌 것 때문에 우리 연산량이 9 % 크다(§5).

## 8. 다시 재는 법

```bash
# PC: float 기준
~/.venvs/onnxeval/bin/python vtabundles_xcmpl/imagenet_eval/float_ref_cnn.py resnet50 Debug2_remote/vta/bundles/Resnet50TvTest/resnet50.onnx ~/data/imagenet_val_tv224 50000 val_float_r50tv
~/.venvs/onnxeval/bin/python vtabundles_xcmpl/imagenet_eval/float_ref_cnn.py mobilenetv2 Debug2_remote/vta/bundles/MobileNetV2TfTest/mobilenetv2_tf_f32.onnx ~/data/imagenet_val_tf224 50000 val_float_mbv2tf
# 보드 (vtabundles_xcmpl/): 정확도, 시간
sudo /bin/sh -c "imagenet_eval/eval_board.sh hw/Resnet50TvTest/vtaTvResnet50Eval_sys dpu_r50tv"
sudo /bin/sh -c "imagenet_eval/eval_board.sh hw/MobileNetV2TfTest/vtaMobileNetV2TfBundle_sys dpu_mbv2tf"
sudo /bin/sh -c "imagenet_eval/eval_board.sh hw/MobileNetV2ValTest/vtaMobileNetV2ValBundle_sys dpu_mbv2val"
sudo /bin/sh -c "hw/script/run_prof.sh -s _pcsystimed -n 25 Resnet50TvTest MobileNetV2TfTest MobileNetV2ValTest"
sudo /bin/sh -c "hw_multievtax4/script/run_prof.sh -s _pcsystimed -n 25 MultiEVTAResnet50TvTest MultiEVTAMobileNetV2TfTest"
# 11-24 (§6.4): 보드에서 빌드한 실행 파일, 7개 모델; EVTA 4개는 -l 있이 / 없이 둘 다
(cd build_systimed && cmake . && make -j2 vtaTvResnet50Bundle vtaMobileNetV2TfBundle vtaCaffe2Resnet50Bundle vtaMobileNetV2Bundle vtaMxnetResnet18Bundle vtaVGG16Cifar10Bundle vtaDeiTBundle)
(cd build_multievtax4_systimed && cmake . && make -j2 multivtaTvResnet50Bundle multivtaMobileNetV2TfBundle multivtaCaffe2Resnet50Bundle multivtaMobileNetV2Bundle multivtaMxnetResnet18Bundle multivtaVGG16Cifar10Bundle multivtaDeiTBundle)
sudo /bin/sh -c "hw/script/run_prof.sh -s _systimed -n 25 Resnet50TvTest MobileNetV2TfTest Resnet50Test MobileNetV2Test Resnet18Test Vgg16Cifar10Test DeiTTest"
sudo /bin/sh -c "hw_multievtax4/script/run_prof.sh -s _systimed -n 25 [-l] MultiEVTAResnet50TvTest MultiEVTAMobileNetV2TfTest MultiEVTAResnet50Test MultiEVTAMobileNetV2Test MultiEVTAResnet18Test MultiEVTAVgg16Cifar10Test MultiEVTADeiTTest"
```

- PC cross build dir:
  - single `_sys`: `build_sys`.
  - single `_pcsystimed`: `build_pc_systimed`.
  - EVTA 4개 `_pcsystimed`: `build_pc_m4_systimed`.
- target 이름:
  - `vtaTvResnet50Bundle`, `vtaTvResnet50Eval`
  - `vtaMobileNetV2TfBundle`, `vtaMobileNetV2ValBundle`
  - `singlevta` / `multivtaTvResnet50Bundle`, `singlevta` / `multivtaMobileNetV2TfBundle`

## 9. 남은 일

- ResNet50 / MobileNetV2 Tf의 남은 손실(DPU보다 0.8–0.9 %p 큼)이 어느 층에서 나는지 찾는다. Glow Interpreter 층 출력과 float 층 출력을 견주고, per-channel weight scale과 calibration 그림 수를 시험한다.
- ~~ALU 확장 3단계 EVTA 4개 bitstream이 나오면 다시 잰다~~: 멈춤. EVTA 4개는 `_amul`로 다시 쟀다(§6.4).
- EVTA 4개 ResNet50 / MobileNetV2를 DPU S에 가깝게: copy 하나가 EVTA 1개보다 10–18 % 느린 까닭(DDR / CPU 경쟁, 작은 buffer)부터 줄인다. `MultiEVTAResnet50Test` copy를 Caffe2 모델로 다시 만든다.
- 보드의 ImageNet val PNG(`~xilinx/JO/imagenet_val_tv224`, `imagenet_val_tf224`, 합 8.8 GB)는 다시 잴 때를 위해 둔다. 보드 디스크가 차면 실행이 조용히 끝나므로 다른 큰 파일(dump 등)은 쓴 뒤 지운다(2026-11-23 여유 11 GB).
