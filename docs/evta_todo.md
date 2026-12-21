# EVTA 남은 일과 순서 (2026-11-22)

11-22에 SW / HW 남은 일을 모은 표다. 그 뒤 끝낸 것과 정한 순서를 함께 적는다. 일을 끝내면 상태 칸을 고친다.

## 1. 지금 시간이 어디에 쓰이나 (`_alux3` 400 MHz, EVTA 1개, 1장, OMP 1, 11-22)

| 모델 | 1장 | 큰 몫 |
|---|---|---|
| DeiT-tiny | 37.06 ms (4코어 35.95) | conv 16.7, softmax 5.3, layer norm 4.2, Q K^T 4.0, A x V 3.2, residual add 1.4 |
| MobileNetV2 | 14.45 ms (schedule 전 15.31) | conv 7.9, depthwise 5.8 (둘 다 EVTA) |
| Resnet50 | 64.18 ms (schedule 전 65.45) | 거의 전부 EVTA conv |
| Resnet18 | 22.55 ms | 거의 전부 EVTA conv (22.2) |
| VGG16 CIFAR-10 | 6.74 ms | 거의 전부 EVTA conv (6.6) |

CNN은 CPU에 남은 일이 거의 없다. 더 빨라지려면 EVTA 자체(schedule, DMA, 배열 크기)를 손봐야 한다. DeiT는 아직 conv가 아닌 일이 절반이다.

## 2. 정한 순서 (11-22; 짧은 것부터 하고, 같이 돌릴 수 있는 것은 미리 돌린다)

| 순서 | 일 | 상태 |
|---|---|---|
| 1 | 이 표를 문서로 | 끝 (이 문서) |
| 2 | DeiT: softmax를 Q K^T의 epilogue로, 2장 엇갈려 처리(EVTA와 CPU 겹치기) | 할 일. 11-22에 한때 연구 과제로 미뤘다가 다시 하기로 함 (`deit_optimization.md` §6.11, §6.1) |
| 3 | HW H5: 명령 링 + interrupt | 할 일. 상한은 쟀다 (`unified_runtime_plan.md` §4.5: DeiT 9.9 ms 중 실제 이득 약 1 ms) |
| 5 | Resnet50 / Resnet18 / MobileNetV2 calibration을 그림 여러 장으로 | 끝 (11-22, [evta_calib_images.md](evta_calib_images.md)): 첫 conv 반올림 버그도 찾음. Resnet50 44.66 → 52.92 %, Resnet18 52.61 → 55.67 %, MobileNetV2 56.19 → 56.27 %. symmetric scale은 남은 후보 |
| 6 | VGG16 CIFAR-10 입력 정규화 | 끝 (11-22, [evta_vgg16_input_norm.md](evta_vgg16_input_norm.md)): 29.27 → 86.41 % (float 86.58 %), 시간 같음 |
| 4 | AMD DPU와 비교: ResNet50, MobileNetV2 | 끝 (11-22, 아래 §5, [evta_dpu_compare.md](evta_dpu_compare.md)): 가동률은 같거나 높고, 절대 성능은 DPU가 4–5배다. calibration을 바꿔 정확도 손실도 DPU 수준이다(`evta_accuracy.md` §7). multi4는 ALU 확장 판으로 다시 잰다 |
| 7 | multi4 bitstream 다시 만들기 (ALU 확장) | **끝: multi4는 `_amul`** (11-24, [evta_multi4_alux3.md](evta_multi4_alux3.md) §6.2: `_rq` + ALU MUL immediate, LUT 62 %, HP 321.7 MHz, avgpool on EVTA; `SYS_BIN` 기본). alux3 / alux1 multi4는 멈춤(§4.2): alux3 `_ni` + crossbar는 LUT 77 %, 결함 행 Y219를 지나는 net 1,922개, 행 둘레를 비운 판은 WNS −0.45 / −0.87 ns(400 / 379 MHz), alux1 + crossbar(LUT 70 %, 행 net 781)는 RapidWright 재배선이 수렴하지 않았다(연결 못 함 또는 WNS −9.5 / −4.3 ns). DeiT용 2·3단계 확장은 EVTA 1개(`_alux3`)에만 |
| 8 | KV260에 EVTA 1개 (DPU B4096F 1개 @ 300 MHz와 비교) | **ZCU102에서 DPU 비교와 구조 수정이 다 끝난 뒤.** ① 같은 칩(`xczu5ev-sfvc784`, Vivado 2020.1에 K26 품번이 없으면)으로 지금 single sa를 구현해 LUT / BRAM / 클럭을 본다. BRAM36 258개 > K26 144개라 buffer를 URAM으로 옮겨야 한다. DSP(약 300 / 1,248)는 문제없다. ② DPU와 같은 MAC 수(2,048)로 키울 때 DSP가 문제다: INT8 packing(DSP 하나에 곱 2개, WP486) + DSP 2배 클럭(외부 250–300 / DSP 500–600 MHz; `evta_systolic.md` 후보 C·D, §9.5 / §9.7)이면 DSP 512개. ③ 보드가 생기면 `Resnet50TvTest` / `MobileNetV2TfTest`를 ImageNet val로 잰다. DPU 수치: [evta_dpu_compare.md](evta_dpu_compare.md) §2 (KV260 ResNet50 85.5 / 89.3 fps, MobileNetV2 290.0 / 338.1 fps). 픽셀 병렬(PP 8)과 입력 공급의 설계 메모: 아래 §5 |

## 3. SW에 남은 일

**정리 또는 운영 (작음)**

| 일 | 상태 |
|---|---|
| 보드 `_sys*` 실행 파일 다시 빌드 (ALU 확장 vtalib) | 끝 (11-22, PC cross build 37 bundle × 3) |
| 확장 없는 bitstream의 CPU 정수 softmax가 느림 (36.9 ms) | 보류. `_alux3`가 기본이면 필요 없다 |
| `vta/vtalib`(HLS bitstream용)에 `EVTA_CONV_BURST`, `EVTA_LOAD_AHEAD` 없음 | 보류. HLS bitstream을 다시 쓸 때만 |
| 보드 fail2ban IP 확인 | fail2ban 설치(11-27), 외부 비밀번호 로그인 IP 확인은 남음([board_security.md](board_security.md)) |
| PC onnx venv 시험 | 끝 (`~/.venvs/onnxeval`, `float_ref_cnn.py`) |
| `-vta-round-shift`를 다른 모델에도 기본으로 할지 | 남음 (지금 MobileNetV2, DeiT만) |
| CNN 네 모델의 데이터셋 정확도 | 끝 (`evta_accuracy.md`) |

**성능**

| 후보 | 대상 | 예상 | 상태 / 출처 |
|---|---|---|---|
| softmax를 Q K^T의 epilogue로 | DeiT | 층마다 0.1–0.2 ms, 합 1–2 ms | 순서 2 (deit §6.11) |
| EVTA와 CPU 겹치기: 2장을 엇갈려 처리 | DeiT | 처리량 1.5–2배, 지연은 그대로 | 순서 2 (deit §6.1) |
| 마지막 블록의 2행 attention matmul 6개를 EVTA로 (W < 7이라 CPU) | DeiT | 작음 | 남음 (fusion log) |
| `EVTA_CONV_BURST` 뒤 schedule 다시 찾기 | CNN 네 모델 | MobileNetV2 −5.5 %, Resnet50 −2.0 % | 끝 (`evta_sched_search.md`) |
| MobileNetV2 depthwise schedule / 줄이기 (5.8 ms) | MobileNetV2 | 재지 않음 | 남음 |
| residual conv의 DMA 묶기 | Resnet50 | 재지 않음 | 남음 |
| conv0 첫 행을 더 잘게 나누기 | Resnet50 | 약 −0.2 ms | 남음 |
| 작은 출력 conv의 weight 대역 높이기 | VGG16 | 3.9 ms 중 일부 | 남음 |
| 1장을 EVTA 4개로 나누기 (층마다 출력 채널 분할) | 모든 모델 | Resnet50 약 64 → 20 ms대 | 남음 (runtime 계획) |
| Conv / FirstConv 경로 하나로 합치기 (정리) | 컴파일러 | 성능 같음 | 남음 |

**구조 (큼):** 여러 가속기가 같이 쓰는 runtime / driver(HAL). `unified_runtime_plan.md`에 계획만 있다. 명령 생성을 컴파일할 때로 옮기는 일(AOT)은 record / replay 단계까지 했다.

## 4. HW에 남은 일

| 후보 | 내용 | 효과 | 상태 |
|---|---|---|---|
| EVTA 4개 판에 ALU 확장 | multi4를 `_alux3` 기능으로 다시 합성 | multi4 DeiT 처리량 | 순서 7. BRAM이 결함 행(Y219)을 넘어서 배치가 어렵다 |
| H5 명령 링 + interrupt | CPU가 기다리며 확인하지 않고 명령을 넘김 | CPU / EVTA 겹치기, 공통 driver의 바탕. 시간 이득은 작다(§4.5) | 순서 3 |
| conv requantize를 한 번에 하는 ALU 연산 | | 미리 재 보니 이득 없음 | 보류 (`evta_isa_ext.md` §8.20) |
| GEMM `lut_en` | 지금은 ALU pass로 한다 | 작음 | 자리만 잡아 둠 |
| H3 STORE 배치 옵션 | STORE가 16×16 블록을 전치해 씀 | DeiT 배치 변환 | 남음 |
| H6 하드웨어 loop FSM | tile을 하드웨어가 펼침 | 명령 생성 부담 줄임 | 남음 |
| H7 MAC 늘리기 | 32×32 배열, 또는 DPU처럼 픽셀 병렬(아래 §5) | MAC 4배면 DeiT EVTA 약 25 → 7–8 ms | 남음, 가장 큼 |
| H8 배열만 2배 클럭 (DPU 방식) | | GEMM 최대 2배 | 남음 (`evta_systolic.md` 후보 C) |
| INT8 2-MAC packing | DSP 하나에 곱 2개 (WP486) | 같은 DSP로 MAC 2배 | 남음 (`evta_systolic.md` 후보 D) |
| KV260 이식 | 제품 후보 보드, 약 300 MHz | 제품화 | 합성 안 함 |
| requantize에 정수 배율 (2026-12-21) | scale을 2의 거듭제곱이 아닌 값으로: `(x × M) >> n`, M은 8 – 16비트. GEMM / ALU / STORE의 requantize에 lane마다 곱셈기(32개), residual 덧셈의 두 입력에도 배율 | 양자화 손실(ResNet50 −0.59 %p, DPU −0.1 %p)을 줄일 후보. DPU도 거듭제곱만 쓰므로 꼭 필요한지는 미확인 | 나중에 고려. DSP가 이미 DPU의 106 % (`evta_accuracy.md` §10) |

host PC 냉각이 고쳐질 때까지 그 PC에서는 모든 코어를 쓰는 합성을 하지 않는다(`host_pc_shutdown.md`). 합성은 `ubuntu2`에서 한다.

## 5. AMD DPU와 견줄 때 (순서 4의 준비)

**DPU B4096이란** (PG338, DPUCZDX8G)
- 4096은 한 클럭에 하는 연산(op) 수다. 곱셈-덧셈(MAC) 하나를 2 op로 센다. 그래서 MAC은 클럭마다 2,048개다.
- 배열은 64 × 64도 32 × 32도 아니다. 픽셀 8개 × 입력 채널 16 × 출력 채널 16 = 2,048이다.
  - 우리 GEMM(입력 16 × 출력 16 = 256 MAC)이 8개 있고, 8개가 같은 weight를 서로 다른 픽셀 8개에 쓰는 셈이다.
  - weight는 8 픽셀이 같이 쓰므로 weight buffer와 대역이 8배로 늘지 않는다.
  - 클럭마다 들어가는 값과 곱셈기 수(11-23; PG338의 병렬도 PP 8 / ICP 16 / OCP 16에서 셈한 것이고, 내부 회로는 공개되지 않았다):
    - 입력값 8 × 16 = 128개. 입력값 a[p][ic] 하나는 출력 채널 16개의 곱셈기 16개에 들어간다.
    - weight 16 × 16 = 256개. weight w[oc][ic] 하나는 픽셀 8개의 곱셈기 8개에 들어간다.
    - 곱셈기 128 × 16 = 256 × 8 = 2,048개. (p, oc)마다 입력 채널 16개의 곱을 더해 출력 128개(8 픽셀 × 16 채널)에 쌓는다.
    - 우리 16 × 16(batch 1)은 입력값 16개가 곱셈기 16개씩, weight 256개가 곱셈기 1개씩이다. DPU처럼 하려면 GEMM의 batch(VTA `BATCH`, 지금 1)를 8로 하는 것과 같다.
- DSP는 데이터 클럭의 2배로 돈다(ZCU102 표: 281 MHz, DSP 562 MHz). 그리고 DSP48E2 하나로 operand 하나를 같이 쓰는 int8 곱 2개를 한다(INT8 packing, WP486).
  - 그래서 DSP 하나가 데이터 클럭마다 MAC 4개를 한다. 2,048 MAC에 곱셈 DSP 512개 정도면 된다(계산값. 실제 수는 PG338 표와 설정에 따라 다르다).
  - ZU9EG의 DSP는 2,520개다. 그래서 B4096 3개(MAC 6,144)가 들어간다.
- 우리는 DSP 하나가 MAC 하나다. EVTA 1개에 DSP 268개, multi2 536개였다(`evta_systolic.md`). multi4에서 모자라는 것은 DSP가 아니라 BRAM(556 / 912)과 결함 행 Y219 아래 자리다.

**픽셀 병렬을 우리 GEMM에 넣으려면 (순서 8의 설계 메모, 11-23)**
- 목표: 한 장(batch 1) 안에서 한 행의 이웃 픽셀 8개가 같은 weight를 같이 쓰게 한다(DPU의 PP 8). 이미지 폭이 8보다 커야 쓸모가 있다(ResNet50 마지막 7 × 7은 7/8).
- DSP packing도 같은 모양이다: DSP 하나에 같은 weight × 픽셀 2개(WP486), DSP 2배 클럭이면 픽셀 4개분.
- 어려운 점은 입력 공급이다. 클럭마다 픽셀 8개 × 16 채널(1,024비트)을 GEMM에 넣어야 한다.
  - **8배 빠르게 읽기는 안 된다:** BRAM은 400 MHz도 빠듯하다(칩 상한 600–700 MHz).
  - **8배 넓게 읽기는 되지만 정렬된 묶음만:** 한 칸 = 픽셀 8개로 두면 한 주소로 0–7, 8–15만 나온다. 3 × 3의 탭 kx = 1은 1–8이 필요해 두 칸에 걸친다. inp buffer의 두 포트는 LOAD 쓰기와 GEMM 읽기가 쓰고 있어 두 칸을 함께 읽을 수 없다. 1 × 1 conv(stride 1)에는 정렬 문제가 없다.
  - **8 bank + 회전:** 픽셀 x를 bank x mod 8에 두고 bank마다 주소를 따로 주면 어느 위치에서 시작해도 8개가 한 클럭에 나온다. bank 순서를 lane 순서로 돌리는 128비트 × 8:1 선택 회로가 LUT 약 2–3k, register 한 단(HLS `ARRAY_PARTITION cyclic factor=8` + 주소 계산). stride 2는 입력이 짝수 bank에 몰려(bank 충돌) LOAD 때 짝 / 홀 픽셀을 나눠 두어야 한다(conv0 pack이 stride를 채널로 옮기는 것과 같은 생각).
  - **LOAD 때 탭별 사본:** 탭 kx마다 한 칸 밀린 사본을 만들어 늘 정렬해 둔다. 하드웨어는 거의 그대로지만 inp SRAM과 DMA가 KW배(3 × 3이면 3배)라 BRAM이 적은 KV260에 불리하다.
- 순서: 1 × 1 conv에 8배 넓게 읽기 먼저(ResNet50 / MobileNetV2 연산의 큰 몫), 그다음 8 bank + 회전으로 3 × 3.

**최대 성능 (peak)**

| | 클럭마다 MAC | 클럭 | peak |
|---|---|---|---|
| DPU B4096 1개 | 2,048 | 281 MHz | 1,151 GOPS |
| DPU B4096 3개 (ZCU102 표) | 3 × 2,048 | 281 MHz | 3,453 GOPS |
| 우리 EVTA 1개 (16 × 16) | 256 | 400 MHz | 204.8 GOPS |
| 우리 multi4 | 4 × 256 | 400 MHz | 819 GOPS |

**어떻게 견줄까**
- 표의 S 열(thread 1개)은 DPU 하나를 쓰고, T 열(여러 thread)은 DPU 3개를 함께 쓴다. 그래서 우리 EVTA 1개와 S, 우리 multi4와 T를 견주는 것이 맞다. 둘 다 "그 칩 전체로 몇 장을 처리하나"다.
- peak가 다르니 fps와 함께 가동률(실측 GOPS / peak)을 적는다. 이것이 구조끼리의 비교다.

| 모델 | | fps | GOPS | 가동률 | 정확도: float → int8 |
|---|---|---|---|---|---|
| ResNet50 (DPU 8.2 GOP, 우리 8.18) | DPU S (B4096 1개) | 79.9 | 655 | 57 % | ImageNet val 76.1 → 76.0 % (−0.1 %p) |
| | DPU T (B4096 3개) | 189.7 | 1,556 | 45 % | |
| | 우리 EVTA 1개 `Resnet50TvTest` (`_alux3`, 68.4 ms) | 14.6 | 119.6 | 58 % | ImageNet val 76.15 → 75.29 % (−0.86 %p) |
| | 우리 multi4 `MultiEVTAResnet50TvTest` (`_rq`, 4장 동시, 75.7 ms) | 52.9 | 432 | 53 % | 같은 bundle |
| MobileNetV2 (DPU 0.602 GOP, 우리 0.658) | DPU S | 270 | 163 | 14 % | ImageNet val 70.13 → 67.67 % (−2.46 %p) |
| | DPU T | 764 | 460 | 13 % | |
| | 우리 EVTA 1개 `MobileNetV2TfTest` (`_alux3`, 14.39 ms) | 69.5 | 45.7 | 22 % | ImageNet val 71.80 → 68.43 % (−3.37 %p) |
| | 우리 multi4 `MultiEVTAMobileNetV2TfTest` (`_rq`, 4장 동시, 17.2 ms) | 233 | 153 | 19 % | 같은 bundle |
| | (참고) 우리 QAT 모델 `MobileNetV2ValTest` (`_alux3`, 14.43 ms) | 69.3 | 45.6 | 22 % | ImageNet val 70.91 → 69.24 % (−1.67 %p) |

**DPU 비교용 bundle (11-22, 두 번째).**
- 같은 모델, 같은 이미지로 잰다. DPU 수치는 ImageNet val(ILSVRC2012 검증 셋 50,000장)이므로 우리도 그 셋으로 잰다. ImageNetV2는 같은 모델에서도 12–13 %p 낮게 나와 직접 비교할 수 없다. 측정, 모델, calibration, 결과 전부: [evta_dpu_compare.md](evta_dpu_compare.md).
- dir 규칙: 새로 받은 모델과, 같은 모델이라도 테스트 셋이 다르면 dir을 따로 둔다. 한 dir의 정확도는 늘 같은 이미지로 잰 값이다(`vtabundles_xcmpl/imagenet_eval/eval_sets.txt`, `eval_board.sh`가 실행 파일의 dir로 셋을 고른다).
  - `Resnet50TvTest`: torchvision ResNet-50(DPU `pt_resnet50`의 float 모델), ImageNet val, torchvision 전처리.
  - `MobileNetV2TfTest`: TF-slim `mobilenet_v2_1.0_224` float(DPU `tf_mobilenetv2_1.0`의 float 모델), ImageNet val, TF-slim 전처리. DPU 비교의 기본이다.
  - `MobileNetV2ValTest`: 우리 QAT 모델(`MobileNetV2Test`)을 ImageNet val로.
  - multi4: `MultiEVTAResnet50TvTest`, `MultiEVTAMobileNetV2TfTest` (copy 0 = single bundle, byte 단위로 같다).
- calibration: 200장 ImageNetV2(테스트 셋과 겹치지 않음), 2048칸, KL + `-quantization-pow2-mse=2`가 이 dir들의 기본이다(`gen_calib_bundle.sh`).
- 기존 dir(`Resnet50Test`, `MobileNetV2Test`, ImageNetV2)은 그대로 둔다.

**순서 4의 결과 (11-22).**
- 같은 모델로 잰다.
  - ResNet50은 DPU의 `pt_resnet50`과 같은 float 모델인 torchvision ResNet-50(IMAGENET1K_V1, `vtabundles_xcmpl/export_tv_resnet50.py`)이다.
  - MobileNetV2는 우리 TFLite QAT 모델(1.0, 224)로, DPU의 `tf_mobilenetv2_1.0`과 같은 구조다.
- **정확도:** calibration을 DPU 양자화기처럼 바꿔 손실을 DPU 수준으로 줄였다. KL과, 거듭제곱 scale 가운데 오차가 가장 작은 것을 고르는 방법을 함께 쓴다(`evta_accuracy.md` §7). ResNet50은 −4.3 %p에서 −0.81 %p가 됐다. 데이터셋이 다르므로(DPU는 ImageNet val, 우리는 ImageNetV2) 손실 크기만 견준다.
- **가동률**(실측 GOPS / peak):
  - ResNet50: 우리 EVTA 1개 58 % 대 DPU 1개 57 %, multi4 51 % 대 DPU 3개 45 %다. 구조의 효율은 같거나 조금 낫다.
  - MobileNetV2: 우리 17–22 % 대 DPU 13–14 %다. depthwise가 둘 다 약하다.
- **절대 성능**은 peak 차이(EVTA 1개 204.8 대 1,151 GOPS, multi4 819 대 3,453 GOPS)만큼 DPU가 4–5배다.
  - ResNet50: S 대 EVTA 1개 5.5배, T 대 multi4 3.7배.
  - MobileNetV2: S 대 EVTA 1개 3.9배, T 대 multi4 3.7배.
- **multi4는 아직 ALU 확장이 없는 `_rq` bitstream이다.** MobileNetV2의 residual add와 avgpool이 CPU에서 돈다(복사본마다 CPU 7.4 ms). 그래서 4장 동시가 장당 19.1 ms로, EVTA 1개 `_alux3`(14.44 ms)보다 느리다. ALU 확장 multi4(순서 7)로 다시 잰다.
- ResNet50 torchvision은 Caffe2 판보다 느리다(68.4 대 64.6 ms). schedule을 다시 찾아도 거의 같았다(conv 합 61.74 → 61.68 ms).
- multi4 bundle: `gen_multi4_bundles.sh MultiEVTAMobileNetV2Test`(새로 만듦), `MultiEVTAResnet50Test`. `MODEL=`, `PROF=`, `MCX=`로 모델, profile, 옵션을 바꾼다. PC cross build dir은 `build_pc_m4_systimed`다.
