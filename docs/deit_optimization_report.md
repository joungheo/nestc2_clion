# DeiT-tiny throughput 최적화 보고서

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

ZCU102 FPGA 위의 int8 NPU **EVTA**와 컴파일러 **NEST-C**로 Transformer 모델 DeiT-tiny를 최적화한 결과를 정리한다.
처음 보드에서 끝까지 돌렸을 때는 1장에 3.77 s였고, 거의 전부 CPU float 연산이었다. 먼저 소프트웨어만으로 88.5 ms가 됐고, EVTA ALU를 넓히는 하드웨어 확장으로 layer norm, softmax, GELU, residual add까지 EVTA로 옮겨 **34.38 ms**(110배)가 됐다. 정확도는 float보다 1.9 %p 낮은 60.50 %다.

단계마다 왜 바꿨는지, 어떻게 바꿨는지, 얼마나 줄었는지를 적었다. 코드 위치, 검증 절차, 재현 명령은 원본 문서에 있다: [deit_optimization.md](deit_optimization.md), [deit_code_review.md](deit_code_review.md), [evta_isa_ext.md](evta_isa_ext.md).

## 1. 목표와 결과

**목표는 세 가지다.**
1. **모델 1개 개발:** MobileNetV2와 Resnet18 두 개를 최적화해 개발했다. DeiT-tiny(이 보고서), Resnet50, VGG16 등 다른 모델도 어느 정도 최적화했다.
2. **600 GOPS 달성:** Resnet18 EVTA 4개로 642 GOPS를 냈다([resnet18_optimization_report.md](resnet18_optimization_report.md)).
3. **같은 ZCU102의 AMD DPU보다 5 % 더 좋게:** MobileNetV2 EVTA 4개로 DPU S의 108 %를 냈다([mobilenetv2_optimization_report.md](mobilenetv2_optimization_report.md)).

**DeiT-tiny는 Transformer 모델도 EVTA에서 돈다는 것을 보인다.**

| 시점 | EVTA ×1<br>1장 ms | EVTA ×1<br>fps | EVTA ×1<br>GOPS | EVTA ×4<br>fps | EVTA ×4<br>GOPS | top-1 %<br>ImageNetV2 |
|---|---|---|---|---|---|---|
| 시작<br>대부분 CPU float | 3,770 | 0.3 | 0.6 | | | – |
| 소프트웨어만<br>Linear / attention을 EVTA로, CPU 함수, DMA 묶기 | 88.5 | 11.3 | 24.7 | 37.5 | 82 | 55.84 |
| ALU 확장 1–3단계와 그 위의 소프트웨어<br>layer norm, softmax, GELU, residual add를 EVTA로 | 37.03 | 27.0 | 58.9 | | | 60.13 |
| **지금** | **34.38** | **29.1** | **63.5** | **44.2** | **96.4** | **60.50** |

- **열:** EVTA ×1 = EVTA 1개, CPU thread 1개. EVTA ×4 = EVTA 4개에 bundle copy 4개를 동시에 돌린다. GOPS = 2.182 GOP × fps. top-1 = ImageNetV2(앞 세 줄은 9,000장, float 62.34 %; 지금 줄은 10,000장, float 62.41 %).
- **처음보다 110배 빨라졌고, 정확도는 float보다 1.9 %p만 낮다.** int8로 바꾸며 처음 56 %대였던 것을 scale 규칙과 정수 layer norm으로 60.5 %까지 올렸다(§6).
- **AMD DPU와는 견주지 못한다.** Vitis AI Model Zoo 3.0 / 3.5 표에서 ViT, BERT 같은 Transformer는 ZCU102 DPU 값이 없다.
- **불리한 점:** EVTA 4개 bitstream에는 ALU 확장 2·3단계가 들어가지 않았다(LUT 부족). 그래서 layer norm과 softmax가 CPU로 가고, 4개 동시 fps는 EVTA 1개의 1.5배뿐이다(§7).

## 2. 대상과 조건

| 항목 | 내용 |
|---|---|
| 모델 | `facebook/deit-tiny-distilled-patch16-224`(ONNX), 입력 224 × 224, token 198개(patch 196 + class + distillation) |
| 연산량 | 약 1.25 G MAC(2.52 GOP). 마지막 블록을 2행만 계산한 뒤 2.182 GOP |
| 양자화 | int8. EVTA 연산의 scale 비율은 2의 거듭제곱 |
| 보드 | ZCU102(XCZU9EG), CPU Cortex-A53 4코어 1.2 GHz, DDR4 |
| EVTA | VTA 계열 int8 NPU, 16 × 16 GEMM. 처음에는 HLS GEMM 380 MHz, 그 뒤 systolic GEMM 400 MHz |
| 재는 법 | 25장 중앙값(지금 값은 4 × 25장 평균). CPU thread 1개(1코어), 4코어는 따로 표시 |
| 결과 확인 | 그림 세 장(cat / dog / zebra)의 분류가 처음부터 같다. 단계마다 EVTA 출력을 CPU 계산과 비교했다 |

**연산의 구성** (198 token)

| 연산 | MAC | 비중<br>% | 지금 어디서 |
|---|---|---|---|
| Linear(Q / K / V, proj, fc1, fc2) × 12층 | 1.045 G | 83 | EVTA 1 × 1 conv |
| attention Q·Kᵀ, A·V (3 head × 12층) | 0.179 G | 14 | EVTA |
| patch embedding 16 × 16 / 16 | 0.029 G | 2 | EVTA |
| classifier 2개 | 0.0004 G | – | EVTA fc |
| layer norm / softmax / GELU | 없음 | – | EVTA ALU(확장 뒤) |

16 × 16 GEMM을 400 MHz로 100 % 쓰면 MAC 하한이 12.2 ms다.

## 3. 소프트웨어만으로: 3,770 → 88.5 ms

### 3.1 한눈에

| 단계 | 1장 ms<br>1코어 | fps | GOPS | 1장 ms<br>4코어 | EVTA 시간<br>ms | 바뀐 것의 성격 |
|---|---|---|---|---|---|---|
| 처음 보드에서 끝까지 | 3,770 | 0.3 | 0.6 | 1,520 | – | 대부분 CPU float |
| Linear를 EVTA로 | 475 | 2.1 | 4.6 | | 56 | 컴파일러 |
| attention matmul을 EVTA로 | 359 | 2.8 | 6.1 | | | 컴파일러 + 런타임 |
| GELU 표, softmax int8, layer norm 조각 | 206 | 4.9 | 10.6 | | | CPU 함수 |
| matmul 포장 NEON / systolic 400 MHz | 198.9 /<br>184.4 | 5.4 | 11.8 | | 46.2 | 런타임 / bitstream |
| Linear bias 접기, int8 attention 전치,<br>layer norm 한 함수 | 137.2 | 7.3 | 15.9 | | | 컴파일러 + CPU 함수 |
| Q / K를 EVTA layout 그대로, 3 head 한 호출 | 130.7 | 7.7 | 16.7 | | | 컴파일러 + 런타임 |
| softmax / layer norm 역수 곱 | 123.5 | 8.1 | 17.7 | 91.9 | 55.8 | CPU 함수 |
| schedule 가상 thread 2개 | 107.4 | 9.3 | 20.3 | 75.2 | 38.3 | schedule |
| DMA 묶기 | **88.5** | 11.3 | 24.7 | **55.7** | **19.4** | 런타임 |

- GOPS는 지금 연산량(2.182 GOP) 기준으로 나눴다.
- 하드웨어(RTL) 변경 없이 **42.6배**다. 바꾼 것은 컴파일러, 런타임, schedule, CPU 함수다.

### 3.2 일단 끝까지 돌리기: 3.77 s

처음에는 보드에서 돌지도 않았다. 다음을 고쳐 끝까지 돌게 했다.
- **ONNX를 고정 shape로 접었다**(1,261 → 608 node). Glow 입력기가 동적 shape 연산(약 300개)을 받지 못했다.
- **EVTA backend에 없는 연산을 CPU 코드로 쓰게 했다**(MatMul, reduce, erf, pow, 복사, transpose, 여러 행 softmax). 전에는 멈췄다.
- **patch embedding을 첫 conv 묶기 경로로 보냈다**(채널 상한 256 → 1024). 0 채움 경로는 입력 tile이 SRAM을 넘어 틀렸다.
- 결과는 1코어 3,770 ms였다. 시간은 거의 전부 float naive matmul과 float ↔ int8 변환이었다.

### 3.3 Linear를 EVTA로: 3,770 → 475 ms

- **어떻게:** MatMul을 int8로 양자화하고, 오른쪽이 상수인 MatMul(Linear)은 1 × 1 conv로 바꿨다. 198행을 18 × 11 그림으로 보고 EVTA conv로 돌린다.
- **함께:** 남은 CPU 일도 줄였다. int8 matmul을 NEON으로, erf / exp를 256칸 표로, quantize / elemadd 등을 NEON으로 바꿨다.

| 단계 | 1장 ms |
|---|---|
| 시작 | 3,770 |
| Linear EVTA + int8 attention | 1,754 |
| + NEON matmul, erf 표 | 944 |
| + NEON elementwise | 539 |
| + matmul 두 행씩, softmax 표 | **475** |

### 3.4 attention matmul을 EVTA로: 475 → 359 ms

- 오른쪽도 activation인 Q·Kᵀ, A·V(72개)를 같은 1 × 1 conv로 EVTA에 보낸다. 두 입력을 실행 중에 CPU가 EVTA layout으로 옮긴다.
- attention matmul 146 → 30.2 ms. 모든 호출이 CPU 계산과 같았다.

### 3.5 CPU 비선형 연산: 359 → 206 ms (결과 같음)

- **GELU와 attention ÷8을 표로:** int8 → int8 원소별 연산 구간을 원래 계산 코드로 256칸 표로 만들어 NEON 표 찾기로 한다. 층당 8.6 → 0.4 ms.
- **softmax:** dequantize → softmax를 int8을 바로 읽는 함수 하나로. 54.1 → 18.5 ms.
- **layer norm 조각:** 제곱, 행 합 등을 NEON으로.

### 3.6 데이터 이동 줄이기: 206 → 123.5 ms

| 바꾼 것 | 어떻게 | 1장 ms |
|---|---|---|
| matmul 포장 NEON | 오른쪽 행렬을 NEON 16 × 16 전치로 EVTA layout에 옮기고 buffer를 재사용 | 198.9 |
| systolic 400 MHz | 같은 bundle을 우리 systolic bitstream에서 | 184.4 |
| Linear bias 접기 | Linear 뒤 bias add를 conv bias에 넣음(elemadd 160 → 88개) | 167.7 |
| attention 전치를 int8로 | slice / concat / transpose를 int8로 두어 float 변환을 없앰 | 152.3 |
| layer norm 한 함수 | 명령 21개를 int8 layer norm 함수 하나로 | 137.2 |
| Q / K를 EVTA layout 그대로 | Q는 복사 없이 view로, K는 블록 순서만 바꿔 weight로. 3 head를 한 호출로(72 → 24 호출) | 130.7 |
| softmax / layer norm 역수 곱 | 나눗셈을 역수 곱으로. 세 그림의 결과는 같다 | 123.5 |

### 3.7 EVTA 효율: 123.5 → 88.5 ms

**schedule.** 모든 Linear가 가상 thread 1개로 돌아 LOAD와 GEMM이 겹치지 않았다. DRAM 전송을 하나씩 빼 보니(결과는 틀어짐) 각각 뺀 효과의 합이 전체 차이와 같았다. 곧 전송이 계산과 전혀 겹치지 않았다.

| 뺀 것 | EVTA 시간<br>ms |
|---|---|
| 없음 | 56.2 |
| 입력 LOAD | 43.9 |
| weight LOAD | 39.7 |
| STORE | 48.5 |
| 모두 | **19.6** |

모양마다 가상 thread 2개와 tile 크기를 골랐다. 예: patch embedding 4.75 → 0.66 ms, fc1 1.136 → 0.800 ms. 출력 블록이 홀수일 때 가상 thread 2개가 계산 없이 끝나던 결함도 이때 찾아 고쳤다. 1코어 123.5 → 107.4 ms.

**DMA 묶기.** weight가 블록마다 256 byte짜리 6개로, 연속인 tile도 176 byte짜리 행 9개로 나뉘어 있었다. 1 × 1 conv의 weight를 한 LOAD로, 연속인 행을 한 행으로, 폭 전체 tile의 출력을 STORE 하나로 보내게 바꿨다.

| | EVTA 시간<br>ms | EVTA<br>GOPS | 1장 ms<br>4코어 | 1장 ms<br>1코어 |
|---|---|---|---|---|
| 묶기 전 | 38.3 | 66 | 75.0 | 107.3 |
| 묶은 뒤 | **19.4** | **130** | **55.7** | **88.5** |

- EVTA 시간이 DRAM 전송을 모두 뺀 하한(19.6 ms)과 같은 수준이 됐다.
- 다른 모델도 빨라졌다: Resnet50 82.2 → 69.6, MobileNetV2 24.3 → 18.8, Resnet18 24.1 → 23.3 ms.

### 3.8 줄어든 시간을 성격별로

| 성격 | 줄어든 시간<br>ms |
|---|---|
| 연산을 EVTA로 보냄 (Linear, attention) | 약 2,130 |
| CPU 연산을 NEON / 표로 | 약 1,430 |
| 데이터 이동 없애기 | 약 46 |
| EVTA 효율 (schedule, DMA) | 35 |
| CPU 함수 합치기 / 근사 | 약 22 |
| bitstream (HLS 380 → systolic 400 MHz) | 14.5 |

처음에는 float CPU 연산이 거의 전부라 EVTA로 보내기와 NEON / 표가 대부분을 줄였다. 100 ms대에 들어선 뒤로는 데이터 이동과 EVTA 효율이 남은 시간을 좌우했다.

### 3.9 소프트웨어 단계 끝의 시간 (4코어, 1장 57.9 ms)

| 항목 | 시간<br>ms | 어디서 |
|---|---|---|
| EVTA conv (Linear 72, patch 1) | 17.1 | EVTA (125 GOPS) |
| Q·Kᵀ | 4.3 | 거의 EVTA |
| A·V | 4.1 | 거의 EVTA |
| layer norm | 5.6 | CPU 4코어 |
| GELU 표 | 5.2 | CPU 1코어 |
| layout 변환 (layer norm / softmax 앞뒤) | 5.4 | CPU |
| residual add | 3.9 | CPU 1코어 |
| softmax | 3.9 | CPU 4코어 |
| quantize | 3.0 | CPU |
| 기타 | 약 2.5 | CPU |

**EVTA 약 25.5 ms, CPU 약 32 ms이고, 둘이 겹치지 않는다.** EVTA ISA의 ALU는 MIN / MAX / ADD / SHR뿐이라 곱셈, exp, 표, 행 방향 합이 없다. 그래서 비선형 연산(layer norm, softmax, GELU)이 CPU에 남았다. 다른 NPU는 이 부분에 vector / 특수함수 장치를 둔다. **GEMM을 키워도 CPU 32 ms가 남아 1장은 약 39 ms에 그친다.** 그래서 ALU를 넓히는 하드웨어를 먼저 하기로 했다.

## 4. ALU 확장(하드웨어)과 그 위의 소프트웨어: 88.5 → 34.38 ms

EVTA ALU에 연산을 더해(ALU 확장 1–3단계) layer norm, softmax, GELU, residual add를 EVTA로 옮겼다. 단계마다 같은 날 번갈아 잰 전 → 후다.

| 단계 | bitstream | 1장 ms<br>1코어 | fps | GOPS | top-1<br>% | 바뀐 것 |
|---|---|---|---|---|---|---|
| scale 규칙, 정수 layer norm<br>(정확도 56.17 → 60.47 %, §6) | 확장 없음 | 88.8 →<br>**75.7** | 13.2 | 28.8 | 60.47 | 컴파일러 + CPU 함수 |
| ALU 확장 1단계,<br>layer norm을 EVTA로 | `_alux` | 84.84 →<br>**75.07** | 13.3 | 29.1 | 60.47 | **하드웨어** + 런타임 |
| ALU 확장 2단계<br>(한 cycle slot 루프, 합친 연산) | `_alux2` | 76.14 →<br>**71.73** | 13.9 | 30.4 | 60.47 | **하드웨어** + 런타임 |
| softmax를 EVTA로,<br>ALU 프로그램의 int8 입력 | `_alux2` | 71.73 →<br>**60.55** | 16.5 | 36.0 | 59.94 | 런타임 + 컴파일러 |
| ALU 확장 3단계<br>(제곱 누적, 범위 제한 표) | `_alux3` | 60.82 →<br>**60.14** | 16.6 | 36.3 | 59.94 | **하드웨어** + 런타임 |
| residual stream과 layer norm 출력을<br>EVTA layout으로 (transpose 121 → 25) | `_alux3` | 59.82 →<br>**49.93** | 20.0 | 43.7 | 59.94 | 컴파일러 + 런타임 |
| residual add 24개를 EVTA 정수 add로 | `_alux3` | 49.85 →<br>**47.01** | 21.3 | 46.4 | 60.20 | 컴파일러 + 런타임 |
| LOAD 앞당기기 | `_alux3` | 47.09 →<br>**46.23** | 21.6 | 47.2 | 60.20 | 런타임 |
| attention ÷ 표를 Q·Kᵀ 출력 표로 | `_alux3` | 46.17 →<br>**44.21** | 22.6 | 49.4 | 60.20 | 컴파일러 + 런타임 |
| 마지막 블록은 2행만 | `_alux3` | 44.28 →<br>**41.07** | 24.3 | 53.1 | 60.20 | 모델 변환 + 컴파일러 |
| A·V에서 V와 출력을 EVTA layout 그대로 | `_alux3` | 41.00 →<br>**37.82** | 26.4 | 57.7 | 60.20 | 컴파일러 + 런타임 |
| 위치 임베딩 add를 patch conv 뒤처리로 | `_alux3` | 37.79 →<br>**37.35** | 26.8 | 58.4 | 60.13 | 컴파일러 |
| 정수 softmax 기본, 앞 행 slice 복사 | `_alux3` | 37.37 →<br>**37.03** | 27.0 | 58.9 | 60.13 | 컴파일러 |
| 호출마다의 CPU 시간 | `_alux3` | 37.06 →<br>**36.64** | 27.3 | 59.6 | 60.50 | 런타임 |
| 지금 (int8 입력, 4 × 25장 평균) | `_alux3` | **34.38** | 29.1 | 63.5 | 60.50 | 런타임 + main |

- top-1은 ImageNetV2이고, "정수 softmax 기본" 줄까지는 9,000장, 그 뒤는 10,000장이다. 그 사이에 첫 conv bias 반올림 버그를 고쳐 60.37 → 60.50 %가 됐다. 결과가 바뀌지 않는 단계는 앞 줄과 같은 값이다.
- **88.5 → 34.38 ms(2.6배).**

### 4.1 ALU 확장의 내용

| 단계 | 더한 것 | DeiT에서 쓰는 곳 |
|---|---|---|
| 1단계 `_alux` | MUL, SUB, 복사, 256칸 표(LUT), 행 합 / 행 최대, 앞자리 0 세기 | layer norm(평균, 분산, 역수), GELU를 Linear 출력의 표로 |
| 2단계 `_alux2` | ALU 루프를 한 cycle에 한 slot으로, 합친 연산(곱하고 더하기, 곱하고 shift 등) | layer norm 프로그램이 약 절반의 cycle로 |
| 3단계 `_alux3` | 제곱 누적, 범위를 넘으면 끝 값으로 자르는 표 | layer norm의 제곱합, softmax |

- 명령의 빈 비트를 써서 새 연산을 넣었다. 런타임이 bitstream 이름을 보고 켜고, 확장이 없는 bitstream에서는 같은 계산을 CPU로 한다. 그래서 bundle 하나가 두 bitstream에서 모두 돈다.
- 비선형 연산은 정수 프로그램으로 바꿨다. layer norm은 정수 평균, 분산, 1/√ 표로, softmax는 행 최대, exp 표, 합, 역수로 한다.

### 4.2 하드웨어 위의 소프트웨어

- **layer norm 입력을 EVTA로:** 처음 EVTA layer norm은 CPU보다 느렸다(19.0 대 8.0 ms). 명령 재생과 NEON 입력으로 9.65 ms까지 줄였고, 2·3단계 하드웨어로 호출당 340 → 약 200 µs가 됐다.
- **행 단위 tensor를 EVTA layout으로:** residual stream, layer norm 출력, out-proj / fc2 출력, GELU 표 출력을 EVTA layout으로 두어 transpose가 121개에서 25개로 줄었다(59.8 → 49.9 ms).
- **residual add를 EVTA로:** 두 int8 입력의 add를 정수식 clip(round((aA + bB) >> N))으로 바꿔 EVTA에서 한다. residual add 24개 4.36 → 1.44 ms.
- **attention ÷ 표를 Q·Kᵀ 출력에:** Q·Kᵀ 결과를 내보낼 때 표를 적용해, 따로 하던 ÷ 연산(2.25 ms)이 없어졌다.
- **마지막 블록은 2행만:** 분류기는 마지막 layer norm의 0, 1행(class, distillation token)만 읽는다. 행끼리 섞는 것은 attention뿐이라, 마지막 블록은 query 쪽과 attention 뒤를 2행으로 계산해도 결과가 같다. ONNX에서 거꾸로 "어느 행만 읽히나"를 구해 41개 tensor를 2행으로 줄였다. 출력 2,000장이 원래 bundle과 byte 단위로 같았다(−3.2 ms).
- **A·V를 EVTA layout 그대로:** V를 value conv의 EVTA 출력에서 바로 읽고, 결과를 out-proj conv의 입력 buffer에 바로 쓴다. 층마다 CPU 변환과 복사 다섯 가지가 빠졌다(−3.2 ms).
- **위치 임베딩 add를 patch conv 뒤처리로:** patch conv 출력에 더하던 위치 임베딩을 conv가 STORE하기 전에 정수 add로 한다(−0.4 ms, 결과 byte는 조금 바뀜, §6).

### 4.3 지금 시간이 어디에 쓰이나 (1코어, 37.06 ms)

같은 실행 파일을 ALU 확장이 없는 bitstream에서 돌린 값을 옆에 두었다.

| 호출 | `_alux3`<br>ms | 확장 없음<br>ms | 확장 없을 때 하는 일 |
|---|---|---|---|
| EVTA conv (Linear, patch) | 16.67 | 19.37 | GELU 표는 CPU |
| softmax | 5.27 | 36.91 | CPU 정수 softmax |
| layer norm | 4.20 | 9.93 | CPU 정수 layer norm |
| Q·Kᵀ / A·V | 4.03 / 3.20 | 3.71 / 3.17 | 같다(EVTA) |
| residual add | 1.43 | 2.79 | CPU 정수 add |
| GELU 표 | 0 | 4.91 | CPU 표 |
| 1장 | **37.06** | 83.18 | |

- CPU가 하던 layer norm, softmax, GELU, residual add, layout 변환이 거의 모두 EVTA로 갔다. 이제 시간의 대부분이 EVTA 호출이다.
- 확장 없는 bitstream의 큰 몫은 softmax다. 그 CPU 정수 softmax는 대체 경로라 빠르게 다듬지 않았다.

## 5. EVTA 4개

같은 DeiT bundle을 copy 4개로 만들어 EVTA 4개 bitstream에서 동시에 돌린다. 처리량을 늘리는 구성이고, 1장의 지연은 줄지 않는다.

| 구성 | copy 하나<br>1장 ms | fps | GOPS |
|---|---|---|---|
| 소프트웨어 단계 끝, EVTA 4개 동시 | 106.6 | 37.5 | 82 |
| bundle을 지금 컴파일러로 다시 만듦 | 97.1 | 41.2 | 90 |
| 호출마다의 CPU 시간 | | 43.9 | 96 |
| **지금** | 90.45 | **44.2** | **96.4** |
| (참고) EVTA 1개, ALU 확장 3단계 | 34.38 | 29.1 | 63.5 |

- **EVTA 4개판에는 ALU 확장 2·3단계가 없다.** EVTA 4개에 넣으면 LUT 287.9k로 칩에 들어가지 않아, MobileNetV2가 쓰는 MUL만 넣었다. 그래서 layer norm, softmax가 CPU로 가고 copy 하나가 혼자 80.8 ms다.
- 4개를 같이 돌리면 그 CPU 일이 L2 cache와 DDR을 나눠 써, 혼자보다 copy마다 약 10 ms 더 걸린다. 늘어나는 것은 주로 메모리를 많이 쓰는 CPU 연산(layout 변환, quantize, 복사)이다.
- **그래서 지금은 EVTA 4개를 합쳐도 EVTA 1개(확장 3단계)의 1.5배다.** EVTA 4개판에 ALU 확장을 넣을 수 있으면 크게 늘 자리다.

## 6. 정확도

ImageNet val은 받을 수 없었던 때라 공개된 ImageNetV2(10,000장, 1000 클래스 × 10장)로 쟀다. V2는 val보다 보통 10 %p 이상 낮게 나오므로 float과의 차이를 본다.

**처음의 손실 (앞 9,000장):**

| 설정 | top-1<br>% | float 대비<br>%p |
|---|---|---|
| float | **62.34** | |
| PC 근사: int8, scale 자유 | 60.66 | −1.7 |
| PC 근사: 위 + scale을 2의 거듭제곱으로 | 58.34 | −4.0 |
| 보드, calibration 100장 | 56.17 | −6.2 |

- 손실은 int8 자체 −1.7 %p, 2의 거듭제곱 scale −2.3 %p, 번들 구현 −1.7 %p로 나뉘었다.

**개선:**

| 단계 | 바꾼 것 | top-1<br>% | 1장 ms<br>1코어 / 4코어 |
|---|---|---|---|
| 시작 | 2의 거듭제곱 scale, Glow int8 layer norm | 56.17 | 88.8 / 55.7 |
| ① | scale은 자유로 두고, EVTA 연산의 비율(입력 × weight / 출력)만 2의 거듭제곱으로 | 59.71 | 89.5 / 55.9 |
| ② | 정수 layer norm(bias를 shift 전에 더함) | **60.29** | **76.5 / 52.9** |

- **① 하드웨어 곱셈 없이 2의 거듭제곱 손실 줄이기:** EVTA의 requantize는 shift뿐이지만, 필요한 것은 텐서 scale이 아니라 비율이 2의 거듭제곱인 것이다. 그래서 출력 scale을 입력 × weight × 2^k로 올림한다. requantize 곱셈 하드웨어가 있을 때와의 차이는 0.15 %p뿐이라 **하드웨어 곱셈은 필요 없다.**
- **② 정수 layer norm:** Glow의 int8 layer norm은 평균, 분산을 int8로 양자화해 0.7 %p를 잃었다. 정수 layer norm은 float와 같은 정확도이면서 더 빠르다(1코어 20.2 → 8.0 ms).
- **채널별 weight scale은 효과가 없었다.** DeiT의 Linear weight는 채널 사이 범위 차이가 작다.

**그 뒤 결과가 바뀐 단계마다 잰 기록:**

| 변경 | top-1<br>% |
|---|---|
| 정수 layer norm, float softmax | 60.29 |
| + 정수 softmax(EVTA) | 59.94 |
| + residual add 정수 | 60.20 |
| + 마지막 블록 2행, A·V EVTA layout (출력 같음) | 60.20 |
| + 위치 임베딩 add를 patch conv 뒤처리로 | 60.13 |
| + 첫 conv bias 반올림 버그 고침 (10,000장) | **60.50** (float 62.41) |

- 9,000장의 표준오차가 약 ±0.5 %p라 위의 차이는 대부분 잡음 범위다.
- 남은 손실 약 1.9 %p는 대부분 int8 자체다. 더 줄이려면 민감한 층(patch embedding, classifier)을 16비트로 두거나 calibration 방법을 바꿔야 한다.

## 7. 다음 일

**지금(EVTA 1개 34.38 ms)의 남은 시간**은 거의 EVTA 호출이다. EVTA conv에는 GEMM 말고도 ALU 일(requantize, GELU 표), 패딩, 호출마다의 고정비가 들어 있다.

| 후보 | 내용 | 기대 |
|---|---|---|
| EVTA 4개판에 ALU 확장 | LUT를 줄여 확장 2·3단계를 넣는다 | 4개 동시 처리량이 크게 늘어남 |
| 명령 링 + interrupt | CPU가 기다리지 않고 명령을 넣고 완료를 알림으로 받는다 | EVTA와 CPU 겹치기, 2장 엇갈려 처리 |
| softmax를 Q·Kᵀ 뒤처리로 | Q·Kᵀ의 tile 안에서 softmax까지 끝낸다. 행 최대 / 합이 두 acc 반쪽을 가로질러야 한다 | 층마다 0.1–0.2 ms |
| GEMM 키우기 / 한 장을 EVTA 4개로 | CPU 몫이 거의 없어져 이제 효과가 그대로 난다 | EVTA 약 25 → 7–8 ms(32 × 32 기준 추정) |
| 정확도 | 민감한 층 16비트, calibration 방법 | float와의 차이 줄이기 |

- **순서:** CPU 몫을 먼저 없앤 뒤에 배열을 키워야 효과가 그대로 난다. 소프트웨어 단계 끝에서 배열을 4배로 키웠다면 CPU 32 ms가 남아 1장이 약 39 ms에 그쳤을 것이다. ALU 확장으로 CPU 몫을 없앤 지금이 배열을 키울 때다.
