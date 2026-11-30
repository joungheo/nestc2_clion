# Resnet18 throughput 최적화 보고서: EVTA 4개 600 GOPS 넘음

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

ZCU102 FPGA 위의 int8 NPU **EVTA**와 컴파일러 **NEST-C**로 Resnet18을 최적화한 결과를 정리한다.
처음 NEST-C에서는 1장이 약 150 ms였고 EVTA 4개를 다 써도 100 GOPS가 되지 않았다. 일의 대부분이 CPU에서 돌았기 때문이다. 그것을 거의 다 EVTA로 보내고 하드웨어를 고쳐, EVTA 1개로 **22.15 ms**(6.7배), EVTA 4개로 **642 GOPS**(7배)가 됐다. 그동안 정확도는 떨어지지 않았다.

단계마다 왜 바꿨는지, 어떻게 바꿨는지, 얼마나 줄었는지를 적었다. 코드 위치, 검증 절차, 재현 명령은 원본 문서에 있다: [resnet18_optimization.md](resnet18_optimization.md), [resnet18_code_review.md](resnet18_code_review.md).

## 1. 목표와 결과

**목표는 세 가지다.**
1. **모델 1개 개발:** Resnet18과 MobileNetV2 두 개를 최적화해 개발했다. Resnet50, VGG16, DeiT-tiny 등 다른 모델도 어느 정도 최적화했다.
2. **600 GOPS 달성:** 이 보고서. 아래 표.
3. **같은 ZCU102의 AMD DPU보다 5 % 더 좋게:** MobileNetV2 EVTA 4개로 DPU S의 108 %를 냈다([mobilenetv2_optimization_report.md](mobilenetv2_optimization_report.md)).

| 시점 | EVTA ×1<br>1장 ms | EVTA ×1<br>fps | EVTA ×4<br>fps | **EVTA ×4<br>GOPS** | EVTA ×4<br>가동률 % | top-1 %<br>ImageNetV2 |
|---|---|---|---|---|---|---|
| 시작<br>첫 conv까지 EVTA, 나머지 CPU | 148.7 | 6.7 | 25.0 | **92** | 11 | 52.61 |
| CPU 일을 EVTA로<br>layout 유지, residual / maxpool / fc / 전처리를<br>EVTA 호출에, 명령 재생, 첫 conv 묶기 | 28.83 | 34.7 | 136.2 | 504 | 62 | 52.61 |
| 하드웨어 세 단계<br>ALU 한 cycle, bias reset, requantize | 25.49 | 39.2 | | **610.4**<br>(busy union) | 75 | 52.61 |
| 첫 conv 입력 복사를<br>계산과 겹침 | 24.08 | 41.5 | 162.1 | **600** | 73 | 52.61 |
| 정확도 고침<br>첫 conv bias 반올림 버그,<br>calibration 그림 200장 | 22.72 | 44.0 | | | | **55.67** |
| **지금** | **22.15** | **45.1** | **173.5** | **642** | **78** | **55.67** |

- **열:** EVTA ×1 = EVTA 1개, CPU thread 1개. EVTA ×4 = EVTA 4개에 bundle copy 4개를 동시에 돌린다. fps = 4 × 1000 / copy 하나의 1장 ms. GOPS = 3.700 GOP × fps. 가동률 = GOPS / 이론 최대 819.2 GOPS(EVTA 4개 × 16 × 16 × 2 op × 400 MHz). top-1 = ImageNetV2 10,000장, float 58.16 %.
- **GOPS가 7배 늘었다(92 → 642).** EVTA 4개 이론 최대의 78 %다.
- **두 가지 GOPS:** busy union은 EVTA가 일한 시간만 센 값이고(하드웨어 세 단계 줄의 610.4), 그림 기준은 CPU 일까지 든 실제 처리량이다(나머지 줄). 어느 쪽으로 재도 600을 넘는다.
- **정확도는 속도 단계에서 한 번도 떨어지지 않았다.** 속도를 위한 단계는 모두 EVTA 출력이 이전과 byte 단위로 같았다. 정확도를 바꾼 것은 정확도 고침 하나이고 52.61 → 55.67 %로 **올렸다**(시간 +0.17 ms). float 대비 −2.49 %p다.
- AMD Model Zoo 표에는 ImageNet 분류 Resnet18이 없어 DPU와는 직접 견주지 못한다. 다른 자료로 본 같은 보드 DPU의 Resnet18은 1장 약 5.4 ms(thread 1개)이고, 곱셈기를 쓰는 효율은 우리가 높다(75 % 대 60 %, [kv260_product_compare.md](kv260_product_compare.md) §3.2). Resnet50은 같은 float 모델로 DPU와 견줬다([evta_dpu_compare.md](evta_dpu_compare.md)).

## 2. 대상과 조건

| 항목 | 내용 |
|---|---|
| 모델 | MXNet Resnet18(ONNX), 224 × 224, int8, scale은 2의 거듭제곱 |
| 연산량 | 3.700 GOP(측정 스크립트가 찍는 값) |
| 보드 | ZCU102(XCZU9EG), CPU Cortex-A53 4코어 1.2 GHz, DDR4 |
| EVTA | VTA 계열 int8 NPU(ETRI). 명령 4종(LOAD, GEMM, ALU, STORE), 16 × 16 int8 GEMM.<br>처음에는 ETRI의 HLS GEMM 333 MHz, 그 뒤 우리가 만든 systolic GEMM 400 MHz.<br>EVTA 1개(single)와 4개(multi4) bitstream |
| 재는 법 | 25장 가운데 2–25번째의 중앙값. CPU thread 1개(EVTA 4개의 copy 하나와 같은 조건), 4코어는 따로 표시 |
| 결과 확인 | 단계마다 EVTA 층 출력이 이전과 byte 단위로 같은지, 또는 실행 중 CPU 계산과 같은지 확인했다. 정답 표본(golden)도 통과했다 |

## 3. 출발점: 시간이 어디에 쓰였나

### 3.1 처음 (HLS GEMM 333 MHz, 첫 conv CPU float, 4코어 134.8 ms)

| 항목 | 시간<br>ms | 비율<br>% | 비고 |
|---|---:|---:|---|
| 첫 conv (CPU float) | 76.65 | 56.9 | 입력 3채널 conv는 EVTA로 가지 않았다 |
| CPU 연산<br>(elemadd, maxpool, quantize, relu, fc 등) | 15.88 | 11.8 | |
| layout 변환 (transpose) | 12.31 | 9.1 | conv마다 두 번 |
| buffer 할당 / 해제 | 3.61 | 2.7 | conv마다 |
| **EVTA 하드웨어 시간** | 24.16 | 17.9 | |
| 명령 만들기와 실행 시작 | 1.62 | 1.2 | |

**EVTA가 일한 시간은 18 %뿐이었다.**

### 3.2 하드웨어 클럭과 첫 conv

| 바꾼 것 | 왜 | 결과 |
|---|---|---|
| GEMM을 RTL systolic 배열(weight 고정형 16 × 16)로 바꿔 400 MHz.<br>메모리 포트는 따로 333 MHz | 333 MHz의 critical path가 GEMM의 입력 broadcast와 덧셈 트리였다.<br>systolic 배열은 그 경로를 끊는다 | EVTA 1개 약 +18 % |
| 첫 conv(7 × 7 / 2, 3채널)를 16채널로 0 채워 EVTA로 | CPU float 첫 conv가 전체의 57 % | 4코어 131.8 → **78.6 ms** |
| 첫 conv의 tile 크기와 가상 thread 수를 고름 | 기본값은 tile 수가 많았다 | 첫 conv −26 %,<br>4코어 **73.6 ms** |

### 3.3 첫 conv를 EVTA로 보낸 뒤의 분석 (4코어 73.6 ms, 1코어 148.9 ms)

| 호출 | 4코어<br>ms | 1코어<br>ms | 어디서 | 비고 |
|---|---|---|---|---|
| conv | **32.1** | 32.2 | EVTA + CPU | EVTA 29.7 ms + 명령 만들기 2.5 ms |
| layout 변환: EVTA → NHWC | 11.0 | 41.8 | CPU | conv 출력을 NHWC로 |
| layout 변환: NHWC → EVTA | 4.8 | 17.8 | CPU | 다음 conv 입력을 EVTA layout으로 |
| 첫 conv 입력 0 채우기 | 6.4 | 6.5 | CPU | 3 → 16채널 |
| elemadd | 4.7 | 16.1 | CPU | residual add 8개 |
| maxpool | 3.3 | 12.8 | CPU | 112 × 112 × 64 |
| relu | 2.5 | 8.6 | CPU | |
| buffer 할당 / 해제 / flush | 5.0 | 4.5 | CPU | conv마다 |
| fc | 1.2 | 4.4 | CPU | |
| 입력 전처리 | 2.2 | 3.7 | CPU | quantize, 평균 빼기, 표준편차로 나누기 |

EVTA 쪽만 본 conv별 시간:

| conv | EVTA 시간<br>ms | GOPS<br>(가동률 %) | 무엇에 묶였나 |
|---|---|---|---|
| stage4 3 × 3 512 → 512 (7 × 7) | 1.22 | 190 (93) | GEMM. LOAD를 계산 뒤에 다 숨김 |
| stage1 3 × 3 64 → 64 (56 × 56) | 1.50 | 155 (76) | GEMM과 tile 경계 |
| stage2–4 1 × 1 downsample | 0.26–0.33 | 39–49 | conv마다의 고정 비용 |
| 첫 conv 7 × 7 (3 → 16 0 채움) | 9.13 | 실효 26 | 0 채움으로 연산 13/16이 버려짐 |

**결론:**
- EVTA가 실제로 계산하는 시간은 4코어에서 40 %, 1코어에서 20 %뿐이었다.
- 나머지는 런타임과 컴파일러가 만든 CPU 일이었다. 층마다 layout 왕복, CPU elemadd / relu / maxpool, 층마다 buffer 할당, 층마다 명령 만들기다.
- EVTA의 구조(LOAD / 계산 / STORE가 token으로 맞물려 따로 도는 방식) 자체는 손해가 없었다. 큰 3 × 3 conv에서 93 %가 나온다.
- 손해는 "conv 하나 = 호출 하나 = 동기화 한 번 = layout 왕복 한 번"이라는 런타임의 단위에서 났다.
- **그래서 GEMM을 키우기보다 CPU 일을 먼저 없애기로 했다.** GEMM을 32 × 32로 먼저 키우면 73.6 → 약 56 ms(−24 %)에 그치지만, CPU 일을 없앤 뒤에 키우면 36 → 약 19 ms(−47 %)가 된다는 계산이었다.

## 4. CPU 일을 EVTA로 옮기기 (하드웨어 변경 없음)

이 단계들은 하드웨어를 바꾸지 않고 컴파일러와 런타임만 고쳤다. 1코어 148.7 ms가 28.8 ms가 됐다.

### 4.1 층 사이 EVTA layout 유지

- **왜:** conv 출력은 EVTA layout(N{C/16}HW16, 16채널 묶음 단위)으로 나오고 다음 conv도 이 layout을 읽는다. 그런데 conv마다 NHWC로 바꿨다가 다시 되돌렸다. 둘을 합치면 아무것도 하지 않는 변환이었다.
- **어떻게:** conv 사이의 activation 가운데 쓰는 쪽이 모두 EVTA conv, elemadd, relu, pool인 것은 EVTA layout 그대로 둔다. elemadd와 relu는 원소별이라 layout을 몰라도 되고, pool은 16채널 묶음을 batch로 보고 부른다. 그래프 입출력과 다른 연산이 닿는 곳은 NHWC 그대로다.

| 경우 | 이전<br>ms | 이후<br>ms | 변화<br>% |
|---|---|---|---|
| EVTA 1개, 4코어 | 73.6 | **56.4** | −23 |
| EVTA 1개, 1코어 | 148.7 | **91.1** | −39 |
| EVTA 4개, 4 copy 100회 | 3,909 | **2,793** | −29 |

### 4.2 conv + residual add + relu를 EVTA 호출 하나로

- **왜:** residual block의 `relu(conv(x) + residual)`에서 add와 relu가 CPU로 가 1코어 23.8 ms였다.
- **어떻게:** conv가 결과를 STORE하기 전에 acc 안에서 다음을 이어 한다.
  - residual tile을 입력 SRAM에 LOAD하고, 단위 행렬 weight로 GEMM해 acc에 더한다.
  - 반올림 shift, relu, clip을 ALU로 한 뒤 STORE한다.
  - scale이 2의 거듭제곱이라 곱셈이 필요 없고, 하드웨어는 그대로다.
  - 반올림 방식이 CPU와 음수 .5에서만 다르고 relu가 그 값을 0으로 만들므로, relu가 붙은 add만 합친다.

| 경우 | 이전<br>ms | 이후<br>ms | 변화<br>% |
|---|---|---|---|
| EVTA 1개, 1코어 | 90.93 | **67.13** | −26.2 |
| EVTA 1개, 4코어 | 56.64 | **50.23** | −11.3 |
| EVTA 하드웨어 시간 | 29.68 | 30.80 | +3.8 |
| EVTA 4개, 4 copy 100회 | 2,470 | **1,851** | −25 |

### 4.3 maxpool을 EVTA로

- **왜:** 첫 conv 뒤 maxpool(112 × 112 × 64, 3 × 3 / 2)이 CPU에서 1코어 약 15 ms였다.
- **어떻게:** 출력을 16채널 묶음 하나의 tile로 나눈다. tile마다 입력 창을 LOAD해 단위 GEMM으로 acc에 옮기고, 창의 위치마다 ALU MAX 명령을 하나씩 낸 뒤 STORE한다. tile 두 개를 SRAM의 두 반쪽에서 번갈아 처리해 LOAD / 계산 / STORE가 겹친다. 이미지 가장자리는 LOAD의 0 채움을 쓰므로, 입력이 0 이상(relu 뒤)일 때만 EVTA로 보낸다.

| 경우 | 이전<br>ms | 이후<br>ms |
|---|---|---|
| EVTA 1개, 1코어 | 67.13 | **52.48** |
| EVTA 1개, 4코어 | 50.23 | **48.71** |
| EVTA 4개, 4 copy 100회 | 1,851 | **1,471** |

### 4.4 CPU layout 변환을 16 byte 복사로

- **왜:** NHWC ↔ EVTA layout 변환은 픽셀마다 연속 16 byte를 옮기는 것뿐인데 byte 단위로 옮기고 있었다. 첫 conv 입력의 0 채우기는 임시 버퍼를 거치는 2단계였다.
- **어떻게:** 16 byte 단위 복사로 바꿨다. 결과는 같다.

| 경우 | 이전<br>ms | 이후<br>ms |
|---|---|---|
| NHWC → EVTA, 56 × 56 × 64 | 1.75 | 0.20 |
| EVTA → NHWC, 56 × 56 × 64 | 3.31 | 0.26 |
| 첫 conv 입력 0 채우기 | 6.8 | 0.2 |
| **EVTA 1개, 1코어** | 52.48 | **46.90** |
| EVTA 4개, 4 copy 100회 | 1,471 | 1,314 |

### 4.5 buffer pool

- **왜:** 한 장마다 activation buffer 23개를 할당하고 해제했다. 매번 커널 메모리 할당 호출이라 한 장에 2.7 ms가 들었다.
- **어떻게:** 해제한 buffer를 크기별 목록에 남겨 두고, 같은 크기를 할당할 때 꺼내 쓴다. EVTA 4개의 thread가 같은 목록을 쓴다.

| 경우 | 이전<br>ms | 이후<br>ms |
|---|---|---|
| 한 장의 할당 + 해제 | 2.7 | 0.05 |
| **EVTA 1개, 1코어** | 46.97 | **44.27** |
| EVTA 4개, 4 copy 100회 | 1,286 | 1,189 |

### 4.6 fc: CPU NEON으로, 그다음 EVTA로

- **CPU NEON(4.43 → 0.74 ms):** weight(512 KB)를 1000 byte 간격으로 건너뛰며 DRAM에서 읽고 있었다. weight 행을 순서대로 8행씩 읽고, 출력 64개의 합을 NEON register에 두고, 다음 행을 미리 읽게(prefetch) 바꿨다.
- **EVTA fc(0.74 → 0.15 ms):** fc를 conv 경로로 보내면 최소 tile 때문에 연산이 49배가 됐다. weight와 bias를 컴파일할 때 EVTA layout으로 써 두고, weight를 SRAM 반쪽씩 LOAD해 다른 반쪽의 GEMM과 겹친다. 반올림은 CPU와 같게 ALU로 맞췄다.
- 1코어 44.27 → 40.56 → **39.92 ms**

### 4.7 EVTA 4개가 가끔 멈추던 원인

- **증상:** EVTA 4개가 같이 돌 때만, 약 400회에 한 번 멈췄다.
- **원인:** 보드 라이브러리의 cache flush 함수에 메모리 장벽(`dsb`) 명령이 없었다. 그래서 EVTA를 시작하는 레지스터 쓰기가, 명령이 DRAM에 닿기 전에 나갈 수 있었다.
- **고침:** flush 뒤에 메모리 장벽을 넣었다. 비용은 측정 오차 안이었고, copy마다 4000회 동안 멈춤이 없었다.

### 4.8 입력 전처리를 첫 conv 입력 복사 하나로

- **왜:** 첫 conv 앞에서 CPU가 quantize, 평균 빼기, 표준편차로 나누기, 0 채우기를 따로 했다(2.4 ms).
- **어떻게:** 평균 빼기와 나누기는 quantize한 값(256가지)과 채널에만 달렸으므로, 컴파일할 때 [채널][256] 표로 만든다. 실행할 때는 NEON으로 16픽셀씩 quantize, 표 찾기, EVTA layout 쓰기를 한 번에 한다.
- 전처리 2.4 → 0.37 ms, 1코어 39.92 → **37.08 ms**

### 4.9 EVTA 명령 기록 / 재생

- **왜:** conv를 부를 때마다 CPU가 EVTA 명령을 새로 만들었다(한 장에 약 2.5 ms).
- **어떻게:** 같은 인자의 EVTA 호출은 첫 호출의 명령을 기록하고, buffer 주소를 고칠 표도 함께 기록한다. 두 번째부터는 복사하고 주소만 고쳐 바로 실행한다. 나중에 컴파일러가 명령을 미리 만들어 두는 방식(AOT)으로 가기 위한 시험대이기도 하다.

| 경우 | 이전<br>ms | 이후<br>ms |
|---|---|---|
| **EVTA 1개, 1코어** | 37.08 | **34.50** |
| EVTA 1개, 4코어 | 36.04 | 33.48 |
| EVTA 4개, 4 copy 100회 | 1,060.5 | 977.9 |

### 4.10 층 사이 DRAM 왕복은 얼마나 드나 (측정)

층을 SRAM 안에서 잇는 하드웨어를 만들 가치가 있는지 먼저 쟀다. 명령 재생 사본의 LOAD / STORE를 원소 하나로 줄여(결과는 틀어진다) 그 전송이 없을 때의 시간을 쟀다.

| 경우 | EVTA 시간<br>ms | 기준 대비<br>ms |
|---|---|---|
| 그대로 | 32.18 | |
| GEMM 반복 수만큼 (계산 하한) | 23.60 | |
| activation 전송 전부 없음 | **29.82** | **−2.36** |
| DRAM 전송 전부 없음 | 29.13 | −3.05 |

- conv → conv를 SRAM 안에서 이어도 줄어드는 것은 최대 약 1 ms(3 %)였다. DMA가 이미 거의 다 계산 뒤에 숨어 있었다. **그래서 그 하드웨어는 만들지 않았다.**
- 가장 큰 낭비는 첫 conv의 0 채움(GEMM 약 5 ms)이었다. 그래서 다음 작업을 첫 conv로 정했다.

### 4.11 첫 conv를 묶은 입력의 4 × 1 conv로

- **왜:** 7 × 7 / 2 첫 conv를 3 → 16채널로 0 채워 돌리면 GEMM의 13/16이 0을 곱한다.
- **어떻게:** stride 2의 두 행과 가로 7탭을 채널로 접는다. 2 · 7 · 3 = 42채널을 48채널(16채널 묶음 3개)로 맞추면, 4 × 1 / stride 1 conv가 된다. 정수 합이 같으므로 출력도 같다. 출력 픽셀당 GEMM 반복이 49에서 12로 준다. 입력 복사는 thread마다 두 행씩 quantize와 묶기를 함께 한다.

| 경우 | 이전<br>ms | 이후<br>ms |
|---|---|---|
| 첫 conv EVTA 시간 | 9.13 | **3.64** |
| EVTA 시간 합 | 32.18 | 26.82 |
| **EVTA 1개, 1코어** | 34.48 | **29.19** |
| EVTA 4개, 4 copy 100회 | 977.9 | 827.3 |

### 4.12 첫 conv + maxpool을 EVTA 호출 하나로

- **왜:** 첫 conv 출력(784 KB)을 DRAM에 쓰고 maxpool 호출이 그것을 다시 읽었다.
- **어떻게:** 첫 conv의 출력 tile을 pool 창의 겹치는 테두리만큼 한 행, 한 열 더 계산한다. requantize 뒤 acc 안에서 ALU MAX를 행 방향, 열 방향 두 번 하고 pool 결과만 STORE한다. 처음 판은 창 위치마다 명령을 내 이득이 없었고, 두 단계로 묶어 tile당 명령을 19개에서 6개로 줄였다.
- 첫 conv + maxpool 4.83 → 4.48 ms, 1코어 29.19 → **28.83 ms**

## 5. 남은 EVTA 시간과 하드웨어 개선

### 5.1 EVTA 26.5 ms는 어디에 쓰이나

| 덩어리 | ms | 몫<br>% | 이유 |
|---|---|---|---|
| GEMM 반복 | 18.85 | 71 | systolic, 반복당 1 cycle |
| ALU 반복 | 4.63 | 17.5 | ALU가 반복당 **2 cycle** |
| 나머지 | 2.99 | 11 | 첫 conv tile, 호출마다 60–130 µs |

- ALU의 대부분은 conv 뒤처리다: bias 더하기(0.91 ms), 반올림 shift(0.90), 위아래 clip(1.27), relu(0.69), pool MAX(0.45).
- 가장 작은 EVTA 호출은 4.7 µs라, 호출을 합쳐도 얻을 것이 적다(0.1 ms).
- ALU가 2 cycle인 이유: acc를 두 번 읽고 한 번 쓰는데 acc 메모리의 포트가 둘뿐이다.
- **결론:** GEMM 밖의 7.6 ms 가운데 ALU 4.6 ms가 가장 크고, 원인은 하드웨어다. 그래서 하드웨어를 고치기로 했다.

### 5.2 하드웨어 세 단계

같은 실행 파일로 bitstream만 바꿔 쟀다.

| 판 | 하는 일 | EVTA 시간<br>ms | GOPS |
|---|---|---|---|
| 기본 400 MHz | ALU는 ETRI 원본과 같다 | 26.43 | 137 |
| ALU 상수 연산 한 cycle | 상수를 쓰는 ALU 연산(shift, clip 등, ALU의 69 %)은 acc를 한 번만 읽으므로 반복당 1 cycle로 한다 | 24.89 | 146 |
| bias를 reset에 | GEMM 시작 때 acc를 0 대신 미리 LOAD한 bias로 채운다. bias 더하기 명령이 없어진다 | 24.15 | 150 |
| requantize를 out 쓰기에 | GEMM / ALU가 out에 쓸 때 반올림 shift와 clip을 한다. 그 ALU 명령들이 없어진다 | **23.05** | **157** |

- 세 단계로 EVTA 시간이 12.8 % 줄었다. 1코어 1장은 28.98 → 25.49 ms다.
- **ISA는 남는 비트를 썼다.** bias reset과 requantize는 명령의 빈 비트를 쓰고, 런타임이 bitstream 이름을 보고 켠다. 그래서 이전 bitstream과 같은 실행 파일로 번갈아 비교할 수 있었다.
- bias reset은 예상(0.91 ms)보다 0.15 ms 덜 줄었다. 뒤 stage에서는 bias 더하기가 이미 다음 tile의 LOAD와 겹쳐 있었기 때문이다.
- 400 MHz 타이밍은 register를 더 넣고 배치 전략을 바꿔 맞췄다(WNS +0.001 – +0.039 ns). EVTA 4개판은 보드의 결함 행(Y219)을 피해 배선해야 해서 395.8 MHz로 먼저 통과한 뒤 400 MHz로 맞췄다.
- **EVTA 4개 busy union 583.8 → 610.4 GOPS**(이론 최대의 75 %)가 이 단계에서 나왔다.

## 6. 그 뒤

| 바꾼 것 | 어떻게 | 1장 ms<br>EVTA ×1 | fps | GOPS |
|---|---|---|---|---|
| systolic 최소 tile 1 | HLS GEMM에 필요하던 최소 tile 7 × 7을 systolic에서는 없앴다 | 25.42 | 39.3 | 146 |
| 첫 conv 입력 복사를<br>계산과 겹침 | 첫 conv를 tile 행마다 나눠, 다음 행의 입력 준비를 앞 행 계산과 겹친다 | 24.08 | 41.5 | 154 |
| DMA 묶기 | 연속인 LOAD / STORE 행을 하나로, 1 × 1 conv의 weight를 LOAD 하나로 | 23.27 | 43.0 | 159 |
| ALU 확장 bitstream | DeiT용 ALU 확장을 넣으며 register를 더해 400 MHz를 맞춤(380 MHz 판 대비) | 23.05 | 43.4 | 161 |
| LOAD 앞당기기 | 다음 tile의 LOAD를 앞 GEMM이 끝나기 전에 시작한다 | 22.55 | 44.3 | 164 |
| 정확도 고침 | 첫 conv bias의 반올림 버그, calibration 그림 200장 | 22.72 | 44.0 | 163 |
| 호출마다의 CPU 시간 | 명령 사본, thread별 buffer pool | 22.48 | 44.5 | 165 |
| bundle 다시 만듦, int8 입력 | 불필요한 cache invalidate 빼기 | **22.15** | **45.1** | **167** |

- 첫 conv 입력 복사(1.65 ms)는 NEON 명령 수가 한계라 더 줄지 않아 계산 뒤로 숨겼다. 이 구조(실행 시작과 기다림을 나눈 것)는 interrupt와 명령 링으로 가는 바탕이기도 하다.
- Resnet18은 3 × 3 conv가 대부분이라 DMA 묶기의 효과가 작다.
- 1코어 기준으로 시작(148.7 ms)보다 **6.7배** 빨라졌다. 연산량 하한(100 % 가동, 17.7 ms)의 약 80 %다.

## 7. EVTA 4개 처리량

EVTA 4개에 bundle copy 4개를 동시에 돌린다(copy마다 CPU thread 1개).

| 단계 | copy 하나<br>1장 ms | fps | GOPS |
|---|---|---|---|
| 시작 | 153–160 | 25.0 | 92 |
| layout 유지 | 94.9 | 42.1 | 156 |
| residual 합치기 | 70.7 | 56.6 | 209 |
| maxpool EVTA | 56.5 | 70.8 | 262 |
| layout 변환 16 byte | 49.5 | 80.8 | 299 |
| fc NEON | 41.2 | 97.1 | 359 |
| fc EVTA | 40.56 | 98.6 | 365 |
| 전처리 합치기 | 37.59 | 106.4 | 394 |
| 명령 기록 / 재생 | 34.99 | 114.3 | 423 |
| 첫 conv 묶기 | 29.76 | 134.4 | 497 |
| 첫 conv + pool | 29.37 | 136.2 | 504 |
| 하드웨어 세 단계 | EVTA마다 23.5 | | **610.4**<br>(busy union) |
| 첫 conv 입력 겹침 | 24.67 | 162.1 | **600** |
| bitstream과 bundle 새로 | 24.02 | 166.5 | 616 |
| 호출마다의 CPU 시간 | | 172.0 | 636 |
| 1 × 1 weight 한 LOAD | | **173.5** | **642** |

- fps = 4 × 1000 / copy 하나의 1장 ms(범위면 느린 쪽). GOPS = 3.700 GOP × fps.
- **두 가지 GOPS:**

| | busy union GOPS | 그림 기준 GOPS |
|---|---|---|
| 식 | copy 4개의 conv 연산량 / EVTA가 하나라도 도는 시간 | 1장 GOP × 4개 동시 fps |
| 시간에 드는 것 | EVTA가 도는 시간만 | CPU 일, 호출 사이 빈틈까지 전부 |
| 묻는 것 | EVTA 4개가 얼마나 같이 바쁜가 | 한 초에 그림을 몇 장 처리하나 |

- **610.4 GOPS:** EVTA마다 23.44–23.56 ms로, 넷이 거의 끝까지 함께 돌았다(EVTA 하나 약 154 GOPS × 4).
- **642 GOPS:** CPU 일까지 든 시간인데도 610.4보다 크다. 그 사이 LOAD 앞당기기, 호출마다의 CPU 시간 줄이기가 들어갔기 때문이다. 같은 연산량 기준(3.628 GOP)으로 고치면 629 GOPS다.
- 같은 방법으로 다른 모델과 함께 잰 값은 171.3 fps(634 GOPS)다.
- **4개를 같이 돌리면 copy마다 약 2.5–3 ms 느려진다.** DDR controller를 같이 쓰면서 LOAD 지연이 늘어서다(대역은 EVTA당 약 1 GB/s로 여유가 있다).

## 8. 정확도

| 단계 | ImageNetV2 10,000장<br>top-1 % | float 대비<br>%p |
|---|---|---|
| float (PC) | 58.16 | |
| 처음 int8 (calibration 그림 1장) | 52.61 | −5.55 |
| 정확도 고침 뒤 (지금) | **55.67** | −2.49 |

- **속도를 위한 단계는 결과를 바꾸지 않았다.** 모든 단계에서 EVTA 층 출력이 이전과 byte 단위로 같거나, 실행 중 CPU 계산과 비교해 0개 달랐다. 그래서 정확도 고침 전까지 52.61 %가 그대로다.
- **정확도 고침:** 첫 conv의 bias에 반올림 항이 빠져 있던 컴파일러 버그를 고치고, calibration을 그림 200장으로 늘렸다. 시간은 0.17 ms 늘었다.
- 손실을 더 줄일 후보: weight의 채널별 scale, 2의 거듭제곱이 아닌 scale.

## 9. 배운 것과 다음 일

**배운 것**
1. **런타임의 단위가 성능을 정했다.** EVTA 하드웨어는 처음부터 93 % 효율을 낼 수 있었다. 시간을 잡아먹은 것은 conv마다의 layout 왕복, 할당, CPU 연산, 명령 만들기였다. 그것을 없애는 것만으로(하드웨어 변경 없이) 148.7 → 28.8 ms가 됐다.
2. **하드웨어를 바꾸기 전에 쟀다.** 층을 SRAM 안에서 잇는 하드웨어의 상한이 1 ms뿐임을 재 보고 만들지 않았다. ALU가 2 cycle인 것이 진짜 원인임을 확인한 뒤에 고쳤다.
3. **ISA는 남는 비트를 쓰고, bitstream 이름으로 켰다.** 그래서 같은 실행 파일로 판끼리 비교할 수 있었다. 다음 ISA 개정은 정식 버전 관리로 바꿔야 한다.
4. **검증 도구를 먼저 만들었다.** 층 출력 dump, 실행 중 CPU 비교, golden, C 모델 → RTL testbench → HLS 시뮬레이션 순서로 모든 단계를 byte 단위로 비교할 수 있었기 때문에 빠르게 진행했다.

**다음 후보**

| 후보 | 내용 | 예상 |
|---|---|---|
| 한 장을 EVTA 4개로 | 층마다 출력 채널이나 행을 4개로 나눈다. 지금 EVTA 4개는 처리량만 늘린다 | 1장 약 23 → 7–9 ms |
| GEMM 키우기 | MAC 4–8배(32 × 32, 2배 클럭 등) | EVTA 약 2.5배.<br>weight 대역에 막힌다 |
| 여러 층을 한 명령 stream으로 | 다음 층의 LOAD를 앞 층의 STORE와 겹친다 | 약 −1 ms |
| ALU 두 피연산자 연산도 한 cycle | pool MAX, residual ADD | 약 −0.25 ms |
| EVTA 4개판 하드웨어 | 메모리 포트 앞 register 빼기, 포트 공유 피하기 | copy당 1–3 ms |
