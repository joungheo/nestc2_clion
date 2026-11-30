# MobileNetV2 throughput 최적화 보고서

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

ZCU102 FPGA 위의 int8 NPU **EVTA**와 컴파일러 **NEST-C**로 MobileNetV2를 최적화한 결과를 정리한다.
처음에는 대부분의 층이 CPU에서 돌아 1장에 487 ms가 걸렸다. 컴파일러, 런타임, 하드웨어를 차례로 고쳐 EVTA 1개로 **11.6 ms**(42배), EVTA 4개로 **291 fps**가 됐다. 같은 보드의 AMD DPU 하나(270 fps)보다 8 % 높고, 정확도는 DPU와 같은 수준이다.

단계마다 왜 바꿨는지, 어떻게 바꿨는지, 얼마나 줄었는지를 적었다. 코드 위치, 검증 절차, 날짜순 기록은 원본 문서에 있다: [mobilenetv2_optimization.md](mobilenetv2_optimization.md), [mobilenetv2_evta_paper.md](mobilenetv2_evta_paper.md), [mobilenetv2_code_review.md](mobilenetv2_code_review.md).

## 1. 목표와 결과

**목표는 세 가지다.**
1. **모델 1개 개발:** MobileNetV2와 Resnet18 두 개를 최적화해 개발했다. Resnet50, VGG16, DeiT-tiny 등 다른 모델도 어느 정도 최적화했다.
2. **600 GOPS 달성:** Resnet18 EVTA 4개로 642 GOPS를 냈다([resnet18_optimization.md](resnet18_optimization.md)).
3. **같은 ZCU102의 AMD DPU보다 5 % 더 좋게:** MobileNetV2 EVTA 4개로 DPU S의 108 %를 냈다(아래 표).

**정확도는 float와 DPU 수준을 지키면서, 처리량은 DPU S보다 높다.**

| 구성 | 클럭당 op<br>(MAC) | 클럭<br>MHz | peak<br>GOPS | 가동률<br>% | 1장 시간<br>ms | fps | GOPS | top-1 %<br>float → int8 | DPU S<br>대비 % |
|---|---|---|---|---|---|---|---|---|---|
| AMD DPU S<br>B4096 1개, 1 thread | 4,096<br>(2,048) | 281 | 1,151 | 15 | 3.70 | 270.0 | 178 | 70.13 →<br>67.67 | 100 |
| **EVTA ×4**<br>int8 입력 | **2,048**<br>**(1,024)** | 400 | 819.2 | **23** | 13.73 | **291.4** | **192** | 71.80 →<br>**68.43** | **108** |
| EVTA ×4<br>float 입력을 매번 quantize | 2,048<br>(1,024) | 400 | 819.2 | 23 | 14.26 | 280.6 | 185 | 같음 | 104 |
| EVTA ×1 | 512<br>(256) | 387.5 | 198.4 | **28.5** | 11.62 | 86.0 | 56.6 | 같음 | 32 |

- **열:** 클럭당 op = 클럭마다 하는 연산 수(MAC, 곧 곱하고 더하기 하나 = 2 op). 가동률 = GOPS / peak. 1장 시간 = 한 장을 넣고 결과가 나올 때까지의 시간. GOPS = 0.658 GOP × fps. top-1 = ImageNet val 50,000장.
- **DPU 값:** AMD Vitis AI 3.0 Model Zoo의 ZCU102 `tf_mobilenetv2_1.0` 수치다. DPU S는 B4096 1개를 thread 1개로 돌린 값이다.
- **곱셈기는 DPU S의 절반인데 처리량은 4–8 % 높다.** B4096의 4096은 클럭당 op 수로 2,048 MAC이다. EVTA 하나는 16 × 16 = 256 MAC이고 4개는 1,024 MAC이다. 클럭까지 넣은 peak는 DPU S의 0.71배다. 그래도 곱셈기를 노는 시간 없이 쓰는 가동률이 23 % 대 15 %로 높아 처리량이 앞선다.
- **정확도:** 같은 float 모델에서 int8 top-1은 68.43 %로 DPU int8(67.67 %)보다 0.76 %p 높다. float에서 잃은 양은 3.37 %p로 DPU(2.46 %p)보다 0.9 %p 크다. float 값 자체가 서로 달라(71.80 / 70.13 %) 생긴 차이다(§9).
- **③의 여유는 작다.** 4개 동시 값은 측정마다 ±3 % 흔들리고, 매번 float 입력을 quantize하는 조건은 104 %다.
- **DPU T(B4096 3개, 764 fps)에는 아직 38 %다**(§10).

## 2. 대상과 조건

| 항목 | 내용 |
|---|---|
| 모델 | TF-slim MobileNetV2 1.0 224 float(DPU 비교 모델과 같은 float 모델)를 int8로 양자화.<br>TFLite QAT MobileNetV2(양자화를 고려해 학습한 모델)도 같은 방법으로 돌린다 |
| 연산량 | 0.658 GOP(EVTA로 보내는 conv, depthwise, fc의 2 × MAC) |
| 양자화 | int8, scale은 2의 거듭제곱. calibration 그림 200장. depthwise weight만 채널별 scale |
| 보드 | ZCU102(XCZU9EG), CPU Cortex-A53 4코어 1.2 GHz, DDR4 |
| EVTA | VTA 계열 int8 NPU(ETRI). 명령 4종(LOAD, GEMM, ALU, STORE), 16 × 16 int8 GEMM.<br>우리가 만든 systolic GEMM(weight 고정형) 400 MHz. EVTA 1개(single)와 4개(multi4) bitstream |
| 재는 법 | CPU thread 1개. 4 × 25장을 돌려 1장 시간을 잰다. 비교하는 구성들은 같은 때 번갈아 3번 재 평균했다 |
| 결과 확인 | 모든 구성에서 분류가 같다(정답 282). 실행 중 매 추론의 출력이 첫 추론과 같다 |

## 3. 출발점: MobileNetV2가 EVTA에 맞지 않던 점

EVTA의 GEMM은 16채널 단위로, 채널끼리 곱해 더하는 conv에 맞춰져 있다. MobileNetV2에는 그 모양에 맞지 않는 층이 많았다.

| 층 | 개수 | 처음 EVTA에서 막힌 이유 |
|---|---|---|
| depthwise 3 × 3 conv | 17 | GEMM은 채널끼리 더하는 conv만 한다. 채널마다 따로 하는 conv는 CPU였다 |
| 채널 24인 1 × 1 conv | 4 | EVTA는 16채널 단위다. 24는 16의 배수가 아니다 |
| 첫 conv (3 × 3 / 2, 입력 3채널) | 1 | TF 방식 pad가 위아래로 다르다(비대칭) |
| logits (1 × 1 conv, 출력 1001) | 1 | 1001은 16의 배수가 아니다 |
| relu 없는 residual add | 10 | conv에 합칠 수 있는 residual은 relu가 붙은 것뿐이었다 |
| global avgpool | 1 | CPU |

처음 QAT 모델을 돌렸을 때 1장은 1,048 ms였고 분류도 틀렸다(293). 시간의 97 %가 CPU conv였다.

| 항목 | ms |
|---|---|
| CPU conv 합 | 1,018.9 |
| ↳ depthwise 17개 | 603.6 |
| ↳ 24채널 1 × 1 conv 4개 | 260.5 |
| ↳ 첫 conv | 149.2 |
| ↳ logits | 5.5 |
| EVTA conv 30개 | 13.4 |

- EVTA에 간 것은 1 × 1 conv 30개뿐이었다. 그래서 처음에는 bitstream의 클럭을 바꿔도 거의 빨라지지 않았다(333 → 380 MHz에서 0.3 %).
- 지금 코드에서 모든 기능을 끈 출발점은 TF-slim 모델로 **487 ms**다(§7). 이 보고서의 단계별 효과는 이 출발점에서 잰 값이다.

## 4. 컴파일러: 연산을 EVTA로 옮기기

각 절 끝의 **효과**는 다 켠 지금 상태에서 그 기능 하나만 끄면 1장이 얼마나 늘어나는지다(EVTA 1개, 창 장치판, §7의 "하나만 끄기" 표).

### 4.1 depthwise weight의 채널별 scale (정확도)

- **왜:** 처음 결과가 틀렸다(293). onnxruntime에서 같은 규칙으로 층마다 양자화해 보니, depthwise weight만 양자화해도 293이 나왔다.
- **원인:** depthwise weight는 BN을 접은 뒤 한 filter 안에서 채널 최대값이 0.3–56으로 퍼진다. scale이 하나이면 작은 채널은 0–2단계밖에 남지 않는다.
- **어떻게:** depthwise conv만 채널마다 scale을 따로 둔다(각 채널 scale도 2의 거듭제곱). EVTA로 가는 1 × 1 conv는 텐서 하나에 scale 하나 그대로다.
- **결과:** 분류 293 → **282**(정답). 정확도에 필요한 것이라 끄지 않는다.

### 4.2 24채널 conv를 32채널로

- **왜:** 24채널 bottleneck의 1 × 1 conv 4개가 EVTA 조건(16의 배수) 밖이라 CPU에서 260 ms였다.
- **어떻게:** 16의 배수가 아닌 activation을 32채널로 넓힌다. 만드는 conv의 filter 행과 bias, 쓰는 conv의 filter 열을 0으로 채운다. 늘어난 채널은 늘 0이라 결과는 같다. 연산은 1/3 늘지만 CPU int8 conv보다 비교할 수 없이 빠르다.
- **효과:** 끄면 **+268 ms**. 가장 큰 기능이다. 끄면 이 conv 이웃의 depthwise와 add도 EVTA layout을 쓰지 못한다.

### 4.3 EVTA conv의 shift 반올림

- **왜:** EVTA conv는 결과를 오른쪽 shift로 잘라내고, CPU conv는 반올림한다. 잘라내면 −0.5 단계 치우침이 뒤 층으로 퍼져 확률이 0.906 → 0.840으로 내려갔다.
- **어떻게:** 컴파일할 때 bias에 2^(shift−1)을 더해 shift가 반올림이 되게 한다. 실행 비용은 없다.
- **결과:** 확률 0.840 → 0.939. 정확도에 필요한 것이라 끄지 않는다.

### 4.4 첫 conv를 묶어 EVTA로

- **왜:** 첫 conv는 입력이 3채널이라 16채널 단위의 EVTA를 거의 다 놀린다. 게다가 TF 방식 pad가 위·왼쪽 0, 아래·오른쪽 1로 달라 기존 묶기 경로를 쓰지 못해 CPU에서 149 ms였다.
- **어떻게:** 3 × 3 / 2 over 3채널을 2 × 1 / 1 over 18채널 conv로 바꾼다. stride의 두 행과 가로 3탭을 채널로 옮겨 넣는다. 입력 복사가 pad된 행을 직접 만들고, 아래·오른쪽 pad를 따로 받게 했다.
- **함께:** float 입력의 quantize와 transpose를 이 입력 복사에 합쳤다(NEON 16픽셀씩).
- **효과:** 끄면 **+153 ms**(입력 합치기는 +1.6 ms).

### 4.5 층 사이 EVTA layout 유지

- **왜:** 층마다 결과를 NHWC로 바꾸고 다음 EVTA conv 앞에서 다시 EVTA layout(N{C/16}HW16)으로 바꿨다. depthwise 앞뒤에만 transpose가 34개였다.
- **어떻게:** conv 사이의 activation을 EVTA layout 그대로 둔다. depthwise, add, pool도 그 layout을 바로 읽고 쓴다.
- **효과:** 끄면 **+35 ms**. 끄면 depthwise가 EVTA layout을 잃어 CPU로 돌아간다.

### 4.6 logits를 EVTA fc로

- **왜:** 마지막 logits는 1 × 1 입력 위의 1 × 1 conv(1280 → 1001)라 conv 경로로 가면 비효율이었다.
- **어떻게:** 이 모양을 EVTA fc로 보낸다. 16으로 나누어떨어지지 않는 마지막 출력 묶음은 CPU가 한다.
- **효과:** 끄면 **+5.3 ms**(CPU 5.9 ms → EVTA 0.29 ms).

### 4.7 MobileNetV2 모양의 schedule

- **어떻게:** conv 모양 20개마다 tile 크기와 가상 thread 수를 보드에서 재서 골라 표에 넣었다.
- **결과:** EVTA conv 20.0 → 13.4 ms. 가장 크게 준 것은 첫 conv(2.76 → 1.55 ms)와 56 × 56 1 × 1 conv였다.
- 출력 채널 묶음 수가 홀수인 모양에서 가상 thread 2개가 계산 없이 끝나던 결함도 이때 드러나 고쳤다.

### 4.8 depthwise를 EVTA로 (하드웨어 변경 없이)

- **왜:** depthwise 17개가 CPU NEON에서 23 ms였다. A53 NEON은 int8 내적 명령이 없어 16채널당 약 300 ns가 한계였다.
- **어떻게:** EVTA layout에서 16채널 묶음 하나는 H × W × 16 평면이다. 그래서 depthwise는 묶음마다 16 → 16 conv로 볼 수 있다.
  - weight는 탭마다 대각 행렬(대각선에 채널별 weight, 나머지 0)이다. 탭 9개를 GEMM이 acc에 누적한다.
  - 채널별 scale은 채널별 shift로 한다. shift 값을 bias 옆에 LOAD하고 ALU SHR을 vector로 한다.
- **한계:** 대각 행렬이라 GEMM의 256 MAC 중 16개만 쓴다(1/16). 그래도 CPU보다 빠르다.

| | 1장 ms<br>1코어 | 그중 depthwise<br>ms | 1장 ms<br>4코어 |
|---|---|---|---|
| CPU NEON depthwise | 43.2 | 22.8 | 22.5 |
| EVTA depthwise, 기본 schedule | 39.8 | 19.6 | |
| EVTA depthwise, schedule을 고른 뒤 | **28.6** | 8.4 | 24.7 |

- 처음에는 작은 DMA가 많아 효율이 약 2.4 GOPS였다(→ §5 DMA 묶기).
- **효과:** 지금 상태에서 끄면 **+19.5 ms**.

### 4.9 residual add, avgpool, cache invalidate

- **residual add 합치기:** relu 없는 residual add 10개를 앞 conv의 STORE 직전에 한다. 정확히 같은 값을 내려면 out 쓰기 requantize 하드웨어(§6)가 필요하다. 하드웨어가 없으면 conv + CPU add로 대신 돌아 오히려 4.3 ms 느렸다. 하드웨어가 있는 지금 끄면 +0.7 ms다.
- **avgpool을 EVTA로:** ALU 확장 하드웨어(§6)의 MUL로 7 × 7 평균을 한다(−0.5 ms).
- **cache invalidate 빼기:** 다음 EVTA 호출만 읽는 출력에는 CPU cache invalidate를 부르지 않는다(끄면 +0.5 ms).

## 5. 런타임: 호출마다의 CPU 시간과 DMA 줄이기

1장에 EVTA 호출이 54개 있다. 연산을 EVTA로 옮긴 뒤에는 호출마다 생기는 CPU 일과 작은 DMA가 큰 몫이 됐다.

| 기능 | 어떻게 | 끄면 늘어나는<br>시간 ms |
|---|---|---|
| 명령 기록 / 재생 | 첫 호출의 EVTA 명령을 기록하고, 다음부터는 buffer 주소만 바꿔 다시 보낸다 | 15.3 |
| buffer pool | 해제한 buffer를 크기별로 모아 다시 쓴다. 매 추론의 메모리 할당 system call이 없어진다 | 7.2 |
| DMA 묶기 | 연속된 행을 LOAD / STORE 하나로, 1 × 1 conv의 weight를 LOAD 하나로 보낸다 | 5.5 |
| LOAD 앞당기기 | 다음 tile의 LOAD를 앞 GEMM이 끝나기 전에 시작한다. 계속 쓰는 weight는 다시 읽지 않는다 | 1.4 |
| 첫 conv 입력 겹치기 | 첫 conv를 tile 행마다 나눠, 다음 행의 입력 준비를 앞 행 계산과 겹친다 | 0.6 |
| 명령 사본, thread별 pool | buffer 주소 조합마다 명령 사본을 두어 주소 고치기를 없앤다 | 0.2 |
| 1 × 1 weight 한 LOAD | weight가 많은 1 × 1 conv도 LOAD 하나에 들어가게 filter 묶음을 줄인다 | 0.2 |

DMA 묶기의 효과(소프트웨어 단계 끝, QAT 모델):

| 1코어<br>ms | 묶기 전 | 묶은 뒤 |
|---|---|---|
| EVTA conv (1 × 1 / 3 × 3 / 첫 conv) | 13.29 | **8.83** |
| EVTA depthwise와 기타 | 8.71 | 7.62 |
| 1장 | 24.30 | **18.74** |
| 1장 4코어 | | **18.27** |

- depthwise가 EVTA에서 7.3 ms가 되어 4코어 NEON(약 6 ms)과 거의 같아졌다. 그래서 CPU 4코어를 써도 손해가 없다.

## 6. 하드웨어 확장: EVTA 안의 step 줄이기

소프트웨어 단계가 끝난 뒤(27 ms) 남은 시간은 EVTA 안의 step 수였다. conv 하나의 뒤처리(bias 더하기, 반올림 shift, 위아래 clip)가 tile마다 acc 전체를 여러 번 읽고 썼다. 그래서 작은 하드웨어 확장을 차례로 넣었다. 소프트웨어는 모두 켠 채로 bitstream만 바꿔 쟀다.

| 판 | 하는 일 | 1장 ms<br>EVTA ×1 | 줄어든<br>ms |
|---|---|---|---|
| 기준 (systolic 400 MHz) | ALU는 ETRI 원본과 같다 | 27.03 | |
| ALU 한 step에 한 cycle | 상수 연산의 ALU 명령을 acc 읽기 1번, 쓰기 1번으로 한다(2 cycle → 1) | 23.71 | 3.3 |
| bias를 reset에 | GEMM 시작 때 acc를 0 대신 미리 LOAD한 bias로 채운다. bias ADD 명령이 없어진다 | 21.57 | 2.1 |
| out 쓰기 requantize | GEMM / ALU가 out에 쓸 때 반올림 shift와 clip을 한다. ALU 명령 세 번이 없어진다 | 13.90 | **7.7** |
| ALU 확장 1–3 | MUL, LUT, 축소 연산 등. MobileNetV2에서는 avgpool이 EVTA로 간다 | 13.08 | 0.8 |
| depthwise 창 장치 | 입력을 한 픽셀씩 읽고 최근 3픽셀을 register에 둔다. 가로 3탭을 한 step에 하고 세로 3탭은 acc에 더한다 | 11.71 | 1.4 |

- **requantize가 가장 컸다.** 명령 필드 몇 개와 out 쓰기 경로만 더한 것이다. 이것으로 relu 없는 residual 합치기도 EVTA에서 정확히 돈다.
- **depthwise 창 장치는 작다.** EVTA당 LUT 약 1.3k, BRAM 0이다. depthwise의 GEMM step이 대각 GEMM의 약 1/3이 된다.
  - 이 판은 400 MHz 타이밍을 맞추지 못해 EVTA 1개판은 387.5 MHz다. 클럭이 3 % 낮은 손해를 넘어 1장이 10.5 % 줄었다.
  - EVTA 4개판은 400 MHz 그대로이고, 메모리 포트 클럭만 304 MHz다.
- 마지막으로 다음 그림의 입력 quantize를 노는 CPU 코어가 미리 해 두게 해 **11.62 ms**가 됐다.

## 7. 단계별 기여도

모든 기능에는 켜고 끄는 스위치가 있다(컴파일러 옵션, 런타임 변수, bitstream). 그래서 같은 때 번갈아 재며 두 방향으로 기여도를 쟀다.

**모두 끈 상태에서 하나씩 켜기** (EVTA 1개, float 입력)

| # | 단계 | 1장<br>ms | 줄어든<br>ms | fps | GOPS | 배율<br>(누적) |
|---|---|---|---|---|---|---|
| 0 | 모두 끔 | 487.02 | | 2.1 | 1.4 | 1.0 |
| 1 | + 24채널을 32로 | 224.44 | −262.6 | 4.5 | 2.9 | 2.2 |
| 2 | + 입력 전처리 합치기 | 224.43 | 0.0 | 4.5 | 2.9 | 2.2 |
| 3 | + 첫 conv 묶기 | 77.17 | −147.3 | 13.0 | 8.5 | 6.3 |
| 4 | + EVTA layout 유지 | 59.84 | −17.3 | 16.7 | 11.0 | 8.1 |
| 5 | + logits를 EVTA fc로 | 54.59 | −5.3 | 18.3 | 12.1 | 8.9 |
| 6 | + depthwise를 EVTA로 | 43.51 | −11.1 | 23.0 | 15.1 | 11.2 |
| 7 | + residual add 합치기 | 47.78 | +4.3 | 20.9 | 13.8 | 10.2 |
| 8 | + invalidate 빼기 | 47.28 | −0.5 | 21.1 | 13.9 | 10.3 |
| 9 | + buffer pool | 40.60 | −6.7 | 24.6 | 16.2 | 12.0 |
| 10 | + 명령 기록 / 재생 | 35.00 | −5.6 | 28.6 | 18.8 | 13.9 |
| 11 | + 첫 conv 입력 겹치기 | 34.25 | −0.8 | 29.2 | 19.2 | 14.2 |
| 12 | + DMA 묶기 | 29.27 | −5.0 | 34.2 | 22.5 | 16.6 |
| 13 | + LOAD 앞당기기 | 27.42 | −1.9 | 36.5 | 24.0 | 17.8 |
| 14 | + 명령 사본, thread별 pool | 27.21 | −0.2 | 36.8 | 24.2 | 17.9 |
| 15 | + 1 × 1 weight 한 LOAD | 27.03 | −0.2 | 37.0 | 24.3 | 18.0 |
| 16 | ALU 한 step에 한 cycle | 23.71 | −3.3 | 42.2 | 27.7 | 20.5 |
| 17 | bias를 reset에 | 21.57 | −2.1 | 46.4 | 30.5 | 22.6 |
| 18 | out 쓰기 requantize | 13.90 | −7.7 | 71.9 | 47.3 | 35.0 |
| 19–21 | ALU 확장 1–3 | 13.08 | −0.8 | 76.5 | 50.3 | 37.2 |
| 22 | depthwise 창 장치 | 11.71 | −1.4 | 85.4 | 56.2 | 41.6 |
| 23 | + 다음 그림 quantize 겹치기 | **11.62** | −0.1 | **86.0** | **56.6** | **41.9** |

- **층별로:** 컴파일러(1–8) 487.0 → 47.3 ms(10.3배), 런타임(9–15) 47.3 → 27.0 ms(1.75배), 하드웨어(16–22) 27.0 → 11.7 ms(2.3배).
- **소프트웨어가 먼저였다.** 처음에는 470 ms 넘게가 CPU라 하드웨어를 두 배 빠르게 해도 1장은 1–2 %만 줄었을 것이다. 연산을 EVTA로 옮기고 호출마다의 CPU 시간을 줄인 뒤에야 EVTA 안의 step 수가 문제가 됐다.
- 2단계(입력 합치기)는 이 시점에 첫 conv가 아직 CPU라 효과가 없다. 3단계 뒤에 효과가 난다.
- 7단계는 이 시점의 bitstream에 requantize가 없어 오히려 느려졌다(§4.9).

**다 켠 상태에서 하나만 끄기** (끄면 늘어나는 시간, 큰 순서)

| 끈 것 | 늘어남<br>ms | 끈 것 | 늘어남<br>ms |
|---|---|---|---|
| 24채널을 32로 | 267.8 | logits를 EVTA fc로 | 5.3 |
| 첫 conv 묶기 | 153.3 | depthwise 창 장치 | 1.7 |
| EVTA layout 유지 | 35.4 | 입력 전처리 합치기 | 1.6 |
| depthwise를 EVTA로 | 19.5 | LOAD 앞당기기 | 1.4 |
| 명령 기록 / 재생 | 15.3 | bias를 reset에 | 0.7 |
| out 쓰기 requantize | 8.2 | residual add 합치기 | 0.7 |
| buffer pool | 7.2 | 첫 conv 입력 겹치기 | 0.6 |
| DMA 묶기 | 5.5 | ALU 확장, invalidate 빼기 | 0.5 |

- **어떤 연산이 CPU로 가는가가 가장 크다.** 위의 넷은 끄면 연산 일부가 CPU로 돌아간다.
- 그다음은 EVTA 호출마다의 CPU 시간(재생, pool), requantize, DMA 묶기다. 각각 5–15 ms다.
- 하나씩 켜기와 하나씩 끄기의 몫이 다른 것은 기능끼리 얽혀서다. 예: depthwise는 켜기 −11.1 ms, 끄기 +19.5 ms. 앞으로 무엇을 지킬지는 "하나만 끄기" 표로 본다.

## 8. EVTA 4개와 DPU

EVTA 4개 bitstream에 bundle copy 4개를 동시에 돌린다. copy마다 EVTA 하나와 CPU thread 하나를 쓰고, 각자 그림을 처리한다.

| bitstream | 입력 | fps | GOPS | 1장 시간<br>ms | 혼자 돌 때<br>1장 ms |
|---|---|---|---|---|---|
| ALU MUL만 | float | 242.4 | 159 | 16.52 | 13.44 |
| | int8 | 260.8 | 172 | 15.35 | 13.24 |
| ALU MUL + depthwise 창 장치 | float | 280.6 | 185 | 14.26 | 11.98 |
| | **int8** | **291.4** | **192** | 13.73 | 11.78 |

- **depthwise 창 장치로 4개 동시가 12 % 늘어** DPU S(270 fps)를 넘었다.
- **4개 동시는 혼자보다 1장이 2–3 ms 길다.** CPU 코어, L2 cache, DDR을 넷이 나눠 쓰기 때문이다. EVTA 연산 시간은 같다.
- EVTA 4개판에는 ALU 확장 2·3단계가 들어가지 않았다(LUT 부족). MobileNetV2가 쓰는 MUL만 넣었다.
- int8 입력은 미리 quantize한 입력을 읽는 조건이다. DPU의 end-to-end 수치에는 전처리가 들어 있어 float 입력 줄이 더 가까운 조건이다. 그 조건에서도 104 %다.

**다른 모델에 준 영향.** MobileNetV2를 위해 만든 기능은 다른 모델의 결과를 바꾸지 않는다. 창 장치판은 depthwise가 없는 모델을 빠르게 하지 않는다. EVTA 1개판은 클럭이 3 % 낮아 다른 모델이 1–3 % 느려지므로 EVTA 1개의 기본 bitstream은 그대로 두었다. EVTA 4개판은 다른 모델에 손해가 없어 기본으로 바꿨다.

## 9. 정확도

| 모델 | float<br>% | int8<br>% | 차이<br>%p |
|---|---|---|---|
| AMD DPU (TF-slim MobileNetV2) | 70.13 | 67.67 | −2.46 |
| **EVTA, 같은 TF-slim float 모델** | 71.80 | **68.43** | −3.37 |
| EVTA, TFLite QAT 모델 | 70.91 | 69.24 | −1.67 |

- ImageNet val 50,000장 top-1이다. 전처리는 각 모델이 원래 평가에 쓰는 방식을 따랐고, PC의 float 결과가 공개 값과 맞는 것을 확인했다.
- **int8 정확도는 DPU보다 높다.** float에서 잃은 양은 TF-slim 모델에서 DPU보다 0.9 %p 크고, QAT 모델에서는 DPU보다 작다.
- **속도를 위한 단계는 결과를 바꾸지 않았다.** EVTA 호출마다 같은 계산을 CPU로 해 비교하면 0개 다르다. 결과를 바꾼 것은 정확도를 위한 단계(채널별 depthwise scale, shift 반올림, calibration 그림 200장)뿐이다.
- 손실을 더 줄일 후보: 1 × 1 conv weight의 채널별 scale, 2의 거듭제곱이 아닌 scale.

## 10. 남은 시간과 다음 일

**EVTA 1개 11.6 ms의 가동률은 28.5 %다.**
- depthwise는 창 장치로도 GEMM 하한의 약 2배다. LOAD / STORE와 requantize 시간이 남아 있다.
- conv 쪽에도 GEMM 하한 밖의 시간(LOAD / STORE, 뒤처리)이 남아 있다.
- 4개 동시에서는 copy마다 2–3 ms가 CPU 메모리 경쟁이다.

**DPU T(B4096 3개)에 다가가려면** 세 가지가 함께 있어야 한다([evta_gemm_scaling.md](evta_gemm_scaling.md) §5.3).
- **큰 GEMM:** 1 × 1 conv용. MAC을 8배로 키우는 것은 할 수 있다.
- **3 × 3 depthwise 장치:** depthwise는 GEMM 배열을 쓰지 못한다. DPU도 conv 배열과 따로 depthwise 엔진을 둔다.
- **block 묶기:** expand → depthwise → project의 중간 결과를 DDR에 쓰지 않고 SRAM 안에서 넘긴다. 이것이 없으면 3 × 3 장치를 넣어도 DMA에 막힌다.
- 시뮬레이터로는 세 가지와 DMA 지연 숨기기를 모두 넣고 MAC 8배이면 1장 4.2 ms(DPU S의 88 %, EVTA 1개 기준)다.

**가까운 일**
- EVTA 1개 창 장치판을 400 MHz로 맞추기(−0.07 ns 남음). 다른 모델의 1–3 % 손해가 없어진다.
- EVTA 4개판의 메모리 포트 클럭 다시 올리기.
- depthwise LOAD / STORE를 계산과 겹치기.
- 여러 DMA를 한꺼번에 요청하는 DMA 엔진: 작은 전송을 하나씩 기다리는 시간을 숨긴다.
