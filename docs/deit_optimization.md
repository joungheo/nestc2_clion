# DeiT-tiny throughput 최적화

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

ZCU102 위 EVTA(16×16 int8 GEMM)와 NEST-C로 DeiT-tiny 1장을 3.77 s에서 88.5 ms(1코어) / 55.7–57.9 ms(4코어)로 줄인 과정을 정리했다. 그 뒤 EVTA ALU를 넓혀(ALU 확장 1–3단계, 하드웨어) layer norm, softmax, GELU, residual add까지 EVTA로 옮겼다. 그래서 **37.03 ms**, 지금은 **34.38 ms**(1코어, 29.1 fps)다. EVTA 4개(multi4)에 copy 4개를 동시에 돌리면 **44.2 fps**다(§2.1, §6.5). 뭘 바꿔서 얼마나 줄었는지, 지금 시간이 어디에 쓰이는지, 앞으로 할 만한 것(소프트웨어, 하드웨어)을 담았다. 하드웨어는 전체 계획에 맞춰 어떤 순서로 바꾸면 좋을지도 적었다.

- **바꾼 코드의 전 / 후와 리뷰(소프트웨어, 하드웨어):** [deit_code_review.md](deit_code_review.md)
- **자세한 기록:** `docs/evta_runtime_compare.md` §7.22–§7.29, ALU 확장 뒤는 `docs/evta_isa_ext.md` §8, §5.3(표 A–D)
- **이 모델을 고른 이유와 다른 NPU 비교:** `docs/kv260_product_compare.md`
- **전체 하드웨어 / 소프트웨어 계획:** `docs/npu_stack_survey.md` §1, §5.3, `docs/evta_runtime_compare.md` §8

## 목표와 지금 결과

**우리 목표는 세 가지다:**
1. **모델 1개 개발:** MobileNetV2([mobilenetv2_optimization.md](mobilenetv2_optimization.md))와 Resnet18([resnet18_optimization.md](resnet18_optimization.md)) 2개를 최적화해 개발했다. DeiT-tiny(이 문서), Resnet50, VGG16 등 다른 모델도 어느 정도 최적화했다([evta_perf_latest.md](evta_perf_latest.md)).
2. **600 GOPS 달성:** Resnet18 EVTA 4개 642 GOPS, busy union으로 610.4 GOPS.
3. **같은 ZCU102의 AMD DPU보다 5 % 더 좋게:** MobileNetV2 EVTA 4개 291.4 fps, DPU S의 108 %.

**DeiT-tiny는 Transformer 모델도 EVTA에서 돈다는 것을 보인다.** CPU에서 3.77 s 걸리던 것을 110배 빠르게 했고, 정확도는 float보다 1.9 %p만 낮다.

| 시점 | EVTA ×1<br>1장 ms | EVTA ×1<br>fps | EVTA ×1<br>GOPS | EVTA ×4<br>fps | EVTA ×4<br>GOPS | top-1 %<br>ImageNetV2 |
|---|---|---|---|---|---|---|
| 시작<br>대부분 CPU float | 3,770 | 0.3 | 0.6 | | | – |
| 소프트웨어만<br>Linear / attention을 EVTA로, CPU 함수, DMA 묶기 | 88.5 | 11.3 | 24.7 | 37.5 | 82 | 55.84 |
| ALU 확장 1–3단계와 그 위의 소프트웨어<br>layer norm, softmax, GELU, residual add를 EVTA로 | 37.03 | 27.0 | 58.9 | | | 60.13 |
| 11-26<br>(`_alux3`, multi4 `_dw`) | 34.38 | 29.1 | 63.5 | 44.2 | 96.4 | 60.50 |
| **지금**<br>EVTA 1개 RTL DMA `_alux3_dma2`,<br>EVTA 4개 g2b(두 클럭) | **33.43** | **29.9** | **65.3** | **47.9** | **104.5** | **60.50** |

- **열:** EVTA ×1 = EVTA 1개, OMP 1. EVTA ×4 = EVTA 4개에 copy 4개를 동시에 돌린다. GOPS = 2.182 GOP × fps. top-1 = ImageNetV2(앞 세 줄은 9,000장, float 62.34 %; 지금 줄은 10,000장, float 62.41 %).
- **정확도:** int8로 바꾸며 처음 56 %대였던 것을 scale 규칙과 정수 layer norm으로 60.5 %까지 올렸다(§6.6, §6.10). 속도를 위한 단계는 출력 byte가 같거나 0.1–0.35 %p 안에서만 바뀌었다.
- **AMD DPU:** Vitis AI Model Zoo 3.0 / 3.5 표에서 ViT, BERT 같은 Transformer는 ZCU102 DPU 값이 없다([evta_dpu_compare.md](evta_dpu_compare.md) §2.1). 그래서 직접 견주지 못한다.
- **GEMM을 키운 판(12-03 ~ 08):** 2배 클럭, 32 × 16(K2), 32 × 32(2b) 판에는 ALU 확장 3단계가 없어 DeiT는 71.5–75.5 ms로 `_alux3_dma2`(33.43 ms)보다 2배 이상 느리다. 비교는 §8, §9.
- **불리한 점:** EVTA 4개 bitstream에는 ALU 확장 2 / 3단계가 들어가지 않아(LUT 부족) layer norm과 softmax가 CPU로 간다. 그래서 4개 동시 fps는 1개의 1.5배뿐이다(§6.5).

## 1. 대상과 측정 조건

| 항목 | 내용 |
|---|---|
| 모델 | `facebook/deit-tiny-distilled-patch16-224` ONNX(Xenova, opset 11), 입력 1×3×224×224로 접음(`vtabundles_xcmpl/fold_onnx.py`) |
| 양자화 | int8, power-of-2 scale(`symmetric_with_power2_scale`), calibration은 cat / dog / zebra 3장 |
| 번들 | `vtabundles_xcmpl/gen_deit_bundle.sh`(`-vta-round-shift` 포함) → `vta/bundles/DeiTTest` |
| 하드웨어 | ZCU102, EVTA 1개. §7.22–§7.25는 HLS GEMM 380 MHz, §7.26부터는 systolic 400 MHz `..._sa_400mhz_rq.bin` |
| 측정 | `hw/script/run_prof.sh -s _systimed`(문장별 wall time), `-s _sysprof`(EVTA 바쁜 시간), 25장 중앙값, OMP 1(1코어) 또는 `-t 4` |
| 정답 확인 | cat 281 / dog 207 / zebra 340.<br>정확도는 ImageNetV2로 잰다(§6.6, §6.10): 지금 10,000장 60.50 %(float 62.41 %) |

**연산량** (198 token)

| 연산 | MAC | 비중<br>% | 지금 어디서 |
|---|---|---|---|
| Linear(Q/K/V, proj, fc1, fc2) × 12층 | 1.045 G | 83 | EVTA 1×1 conv |
| attention Q·Kᵀ, A·V (3 head × 12층) | 0.179 G | 14 | EVTA(실행 중에 배치 변환) |
| patch embedding 16×16 / 16 | 0.029 G | 2 | EVTA(conv0 pack, 14×14×768 위의 1×1) |
| classifier 2개 | 0.0004 G | – | EVTA fc |
| LayerNorm / softmax / GELU | MAC 없음(원소 약 0.95 M / 1.4 M / 1.8 M) | – | CPU |
| **합계** | **약 1.25 G MAC (2.52 GOP)** |  |  |

16×16 @ 400 MHz는 102.4 GMAC/s다. 그래서 MAC만 100 % 가동해도 하한이 **12.2 ms**다.

## 2. 한눈에: 시간이 줄어 온 길

| 단계 (§) | 1장 ms<br>OMP 1 | fps | GOPS | 1장 ms<br>`-t 4` | EVTA 바쁜<br>시간 ms | top-1 %<br>ImageNetV2 | 바뀐 것의 성격 |
|---|---|---|---|---|---|---|---|
| 처음 보드에서 끝까지 (§7.22) | 3,770 | 0.3 | 0.6 | 1,520 | – | – | 대부분 CPU float |
| Linear를 EVTA로 (§7.23) | 475 | 2.1 | 4.6 |  | 56<br>(HLS) | – | 컴파일러 |
| attention matmul을 EVTA로<br>(§7.24) | 359 | 2.8 | 6.1 |  |  | – | 컴파일러 + vtalib |
| GELU 표, softmax int8, LayerNorm 조각<br>(§7.25) | 206 | 4.9 | 10.6 |  |  | – | CPU 함수 |
| matmul 포장 NEON (HLS) /<br>같은 번들 systolic 400 MHz (§7.26) | 198.9 /<br>184.4 | 5.4 | 11.8 |  | 46.2<br>(conv) | – | vtalib / 비트스트림 |
| Linear bias 접기, int8 attention 전치, LayerNorm 한 함수<br>(§7.26) | 137.2 | 7.3 | 15.9 |  |  | – | 컴파일러 + CPU 함수 |
| Q/K를 EVTA 배치 그대로, 3 head 한 호출<br>(§7.27) | 130.7 | 7.7 | 16.7 |  |  | – | 컴파일러 + vtalib |
| softmax / LayerNorm 역수 곱<br>(§7.27) | 123.5 | 8.1 | 17.7 | 91.9 | 55.8 | – | CPU 함수<br>(값이 바뀔 수 있는 근사) |
| schedule 가상 스레드 2개, vt 2 결함 수정<br>(§7.28) | 107.4 | 9.3 | 20.3 | 75.2 | 38.3 | – | schedule + vtalib |
| conv DMA 묶기 `EVTA_CONV_BURST`<br>(§7.29) | **88.5** | 11.3 | 24.7 | **55.7–57.9** | **19.4**<br>(130 GOPS) | 55.84 | vtalib (명령 모양) |

- **top-1 열:** ImageNetV2 9,000장(float 62.34 %). 마지막 줄 전의 번들은 그때 재지 않았고(–, cat / dog / zebra 세 장만 확인), 마지막 줄의 번들(calibration 3장)은 뒤에 잰 55.84 %다(§6.6).
- **fps, GOPS:** fps = 1000 / 1장 ms(1장씩 돌기 때문)이다. GOPS = 2.182 GOP × fps다. 2.182는 지금 bundle에서 `run_prof.sh`가 찍는 값이고 `evta_perf_latest.md`와 같은 기준이다. 마지막 블록을 2행만 계산하게 된 뒤(§6.7)의 연산량이다(§1의 2.52 GOP는 그 전, 198행 모두). 그 전 단계도 같은 일을 한 것으로 보고 같은 값으로 나눴다.
- 1코어 기준으로 **42.6배**(3,770 → 88.5 ms) 빨라졌다. 하드웨어(RTL) 변경은 없었다. 바꾼 것은 컴파일러(VTA.cpp / VTASave.cpp), 런타임(vtalib), schedule, CPU 함수다.
- **확률의 변화:** cat / dog / zebra 확률은 §7.22 0.547 / 0.918 / 0.980 → §7.24 0.738 / 0.900 / 0.953 → §7.26 이후 **0.755 / 0.950 / 0.963**이다. 분류는 처음부터 같다. 중간 양자화가 줄면서 확률이 올라갔다.
- **EVTA 시간:** 19.4 ms다. DRAM 전송을 모두 뺀 하한(19.6 ms, §7.28 `EVTA_MEMEXP`)과 같은 수준이다. MAC 하한(12.2 ms)과의 차이는 ALU, 패딩(198 → 208), 고정비다.

### 2.1 그 뒤: ALU 확장(하드웨어)과 그 위의 소프트웨어

여기서부터는 하드웨어도 바꿨다. EVTA ALU에 연산을 더해(ALU 확장 1–3단계) layer norm, softmax, GELU 표, residual add를 EVTA로 옮겼다.
아래는 단계마다 같은 날 번갈아 잰 전 → 후다(OMP 1, 25회 중앙값). 기록은 `evta_isa_ext.md` §5.3 표 A–D, §8.12–§8.22와 이 문서 §6.6–§6.10에 있다.
같은 단계의 "전"과 앞 단계의 "후"가 조금 다른 것은 날마다 잰 값의 차이다.

| 단계 | bitstream | 1장 ms<br>OMP 1 | fps | GOPS | 1장 ms<br>`-t 4` | top-1 %<br>ImageNetV2 | 바뀐 것 | 자세히 |
|---|---|---|---|---|---|---|---|---|
| 자유 scale + 비율만 2의 거듭제곱, 정수 LayerNorm<br>(정확도 56.17 → 60.47 %) | `_rq` | 88.8 →<br>**75.7** | 13.2 | 28.8 | 52.9 | 60.47 | 컴파일러 + CPU 함수 | §6.6.3 |
| ALU 확장 1단계 bitstream `_alux` 400 MHz,<br>`layernorm_evta` replay / NEON 입력<br>(전 84.84는 EVTA layer norm 첫 판이 CPU보다 느렸던 값: 19.0 대 8.0 ms) | `_alux` | 84.84 →<br>**75.07** | 13.3 | 29.1 |  | 60.47 | **하드웨어** + vtalib | isa_ext §8.13 |
| ALU 확장 2단계 `_alux2`<br>(slot 루프 II 1, 합친 연산 MADD / MULSHR / SHRV / SHRR) | `_alux2` | 76.14 →<br>**71.73** | 13.9 | 30.4 | 57.40 →<br>53.82 | 60.47 | **하드웨어** + vtalib | isa_ext §8.14 |
| `softmax_evta`, ALU 프로그램의 int8 입력 | `_alux2` | 71.73 →<br>**60.55** | 16.5 | 36.0 |  | 59.94 | vtalib + 컴파일러 | isa_ext 표 B |
| ALU 확장 3단계 `_alux3`<br>(SQACC, LUTC) | `_alux3` | 60.82 →<br>**60.14** | 16.6 | 36.3 | 51.77 →<br>51.12 | 59.94 | **하드웨어** + vtalib | isa_ext §8.15 |
| `-vta-pack-rows`<br>(residual stream, LN 출력을 EVTA layout으로; transpose 121 → 25) | `_alux3` | 59.82 →<br>**49.93** | 20.0 | 43.7 | 50.96 →<br>47.43 | 59.94 | 컴파일러 + vtalib | isa_ext §8.16 |
| `-vta-evta-elemadd`<br>(residual add 24개를 EVTA 정수 add로) | `_alux3` | 49.85 →<br>**47.01** | 21.3 | 46.4 | 47.38 →<br>44.41 | 60.20 | 컴파일러 + vtalib | isa_ext §8.17 |
| `EVTA_LOAD_AHEAD=2` | `_alux3` | 47.09 →<br>**46.23** | 21.6 | 47.2 |  | 60.20 | vtalib | isa_ext §8.21 |
| attention `Div` 표를 Q K^T의 출력 LUT로 | `_alux3` | 46.17 →<br>**44.21** | 22.6 | 49.4 | 43.58 →<br>41.52 | 60.20 | 컴파일러 + vtalib | isa_ext §8.22 |
| 마지막 블록은 2행만 | `_alux3` | 44.28 →<br>**41.07** | 24.3 | 53.1 | 41.73 →<br>38.42 | 60.20 | 모델 변환 + 컴파일러 | §6.7 |
| A x V에서 V와 출력을 EVTA layout 그대로 | `_alux3` | 41.00 →<br>**37.82** | 26.4 | 57.7 | 38.33 →<br>36.46 | 60.20 | 컴파일러 + vtalib | §6.8 |
| patch embedding의 위치 임베딩 add를 conv epilogue로 | `_alux3` | 37.79 →<br>**37.35** | 26.8 | 58.4 |  | 60.13 | 컴파일러 | §6.9 |
| `-vta-alu-softmax` 기본, 앞 행 slice 복사 | `_alux3` | 37.37 →<br>**37.03** | 27.0 | 58.9 | **35.92** | 60.13 | 컴파일러 | §6.10 |
| 같은 실행 파일을 `_rq`(확장 없음)와 `_alux3`에서 | `_rq` / `_alux3` | 83.18 /<br>**37.06** | 27.0 | 58.9 | 50.10 /<br>35.95 | **60.50** | (비교) | isa_ext 표 D |
| 호출마다 CPU 시간 줄이기<br>(replay 명령 사본, thread별 pool) | `_alux3` | 37.06 →<br>**36.64** | 27.3 | 59.6 |  | 60.50 | vtalib | `mobilenetv2_optimize_sw_hw_allmodels.md`<br>§8.1 |
| `perf_record.sh`<br>(4 × 25장 평균, int8 입력) | `_alux3` | **34.38** | 29.1 | 63.5 |  | 60.50 | vtalib + main | `evta_perf_latest.md`<br>§3 |

- **top-1 열:** §6.10의 정확도 기록을 단계에 맞춰 적었다. "앞 행 slice 복사" 줄까지는 ImageNetV2 9,000장(float 62.34 %), "`_rq`와 `_alux3`에서" 줄부터는 10,000장(float 62.41 %)이다. 그 사이에 첫 conv bias 반올림 버그를 고쳐 60.37 → 60.50 %가 됐다(`evta_accuracy.md` §6). 출력 byte가 같은 단계(LOAD 앞당기기, `Div` 표, 2행, A x V layout, 앞 행 slice)는 앞 줄과 같다.
- **fps, GOPS:** fps = 1000 / OMP 1 1장 ms("a → b"면 b), GOPS = 2.182 GOP × fps.

- **88.5 → 34.38 ms(2.6배)**다. 처음(3,770 ms)부터는 **110배**다.
- 마지막 줄의 −2.3 ms(36.64 → 34.38)는 어디서 왔는지 나눠 재지 않았다. 재는 법(25회 중앙값 → 4 × 25장 평균), int8 입력, vtalib 변경이 함께 바뀌었다. single DeiT bundle은 "앞 행 slice 복사" 단계 뒤 다시 만들지 않았다.
- **ALU 확장이 없는 bitstream(`_rq`)에서는 83.18 ms다.** 가장 큰 몫은 softmax다. `-vta-alu-softmax` bundle은 `_rq`에서 CPU 정수 softmax(`nestc_cpu::softmaxIntQ`, 36.9 ms)로 가는데, 이 함수는 대체 경로로만 만들어 빠르게 다듬지 않았다. 확장 없는 판을 쓸 거라면 `-vta-alu-softmax=0`으로 만든 bundle로 재야 한다.
- **정확도:** ImageNetV2 앞 9,000장 top-1은 "앞 행 slice 복사" 단계의 bundle에서 60.13 %다(float 62.34 %). 바이트가 바뀐 단계마다 잰 기록은 §6.10에 있다.

## 3. 단계별로 뭘 바꿨나

### 3.1 §7.22 일단 끝까지 돌리기: 3.77 s

| 바꾼 것 | 이유 |
|---|---|
| ONNX를 고정 shape로 상수 접기(1,261 → 608 node) | Glow importer가 동적 shape(Shape / Gather / Where 약 300개)를 못 받음 |
| VTASave generic CPU 연산(MatMul, reduce, erf, pow, copy, insert / extract, transpose, 여러 행 softmax) | VTA backend에 없는 연산은 `llvm_unreachable`(Release에서는 segfault)이었음 |
| tensor view offset, 상수 피연산자를 한 번만 씀 | offset 무시, 상수를 매번 다시 써서 뒤 상수의 위치가 밀림 |
| patch embedding을 conv0 pack으로(채널 상한 256 → 1024) | zero-fill 경로의 입력 tile이 inp SRAM을 넘어 오답(611) |

결과는 1장 3,770 ms(OMP 1), 1,520 ms(OMP 4)였다. 시간은 거의 전부 float naive matmul과 float ↔ int8 변환이었다.

### 3.2 §7.23 Linear를 EVTA로: 3,770 → 475 ms

| 단계 | 1장<br>ms | 바꾼 것 |
|---|---|---|
| 시작 | 3,770 |  |
| Linear EVTA + int8 attention(스칼라) | 1,754 | `VTA.cpp`: MatMul을 int8로, 상수 rhs MatMul을 1×1 conv로(`matMulToConv`, 198행 = 18×11 이미지) |
| + NEON matmul, erf 표, pow | 944 | CPU int8 matmul NEON, dequantize된 int8 입력의 erf / exp는 256칸 표 |
| + vtalib NEON elementwise | 539 | quantize / dequantize / elemadd / elemdiv offset 0 경로 |
| + matmul 두 행, softmax 표 | **475** |  |

**고친 기존 결함:** 공유 상수(0 bias 9종을 72 conv가 공유)를 두 번째로 쓸 때부터 weights offset이 밀렸다.

### 3.3 §7.24 attention matmul을 EVTA로: 475 → 359 ms

- **방법:** 오른쪽이 activation인 int8 MatMul(Q·Kᵀ, A·V 72개)을 vtalib `matmul_evta`로 보낸다. 같은 1×1 conv에, 두 입력을 실행 중에 CPU가 EVTA 배치로 옮긴다. bias는 2^(shift−1)(반올림)이다.
- **결과:** attention matmul 146 → 30.2 ms. `EVTA_MATMUL_CHECK=1`로 288 호출 모두 0 differ였다.

### 3.4 §7.25 CPU 비선형 연산: 359 → 206 ms (값 동일)

| 단계 | 1장<br>ms | 바꾼 것 |
|---|---|---|
| §7.24 | 359 |  |
| + GELU / attention ÷8 표 | 257 | `-vta-lut-elementwise`: int8 → … → int8 원소별 구간을 원래 생성 코드로 256칸 probe에 돌려 표를 만들고, NEON `vqtbl4q`로 찾음. 층당 8.6 → 0.4 ms |
| + softmaxI8 | 219 | dequantize → softmax를 int8을 직접 읽는 한 함수로. 54.1 → 18.5 ms |
| + LayerNorm 조각 | **206** | pow 2 → square, reduceAdd 4행씩, elemsub NEON |

### 3.5 §7.26 systolic으로 옮기고 데이터 이동 줄이기: 206 → 137.2 ms

| 단계 | 1장<br>ms | cat / dog / zebra | 바꾼 것 |
|---|---|---|---|
| matmul 포장 NEON (HLS 380 MHz) | 198.9 |  | B를 NEON 16×16 전치, 버퍼 재사용, 출력 순서대로 읽기. matmul 30.3 → 19.2 ms |
| 같은 번들, systolic 400 MHz | 184.4 | 0.738 / 0.900 / 0.953 | EVTA conv 55.7 → 46.2 ms. 이때부터 systolic에서 잼 |
| Linear bias를 conv bias에 접기 | 167.7 | 0.695 / 0.873 / 0.981 | `-vta-fold-matmul-bias`. elemadd 160 → 88개 |
| attention slice / concat / 전치를 int8로 | 152.3 | 0.755 / 0.950 / 0.963 | `isOpSupported`에 Slice / Concat. vtalib `transpose` 빠른 경로 30.3 → 2.5 ms |
| LayerNorm 한 함수 | **137.2** | 같음 | `-vta-fuse-layernorm`: 21개 명령을 `layerNormI8` 하나로. 행 합은 NEON lane = 행 |

### 3.6 §7.27 attention의 배치와 호출 수: 137.2 → 123.5 ms

| 단계 | 1장<br>ms | 바꾼 것 |
|---|---|---|
| §7.26 | 137.2 |  |
| Q/K를 EVTA 배치 그대로 + 3 head 한 호출 | 130.7 | `-vta-attn-keep-layout`: Q는 `VTABufferView`로 복사 없이 입력, K는 256 byte 블록 순서만 바꿔 weight. `-vta-matmul-heads`: conv batch(`gConvBatch`)로 72 → 24 호출. matmul 19.2 → 15.3 ms |
| softmax / LayerNorm 역수 곱 | **123.5** | `-vta-cpu-approx`: ÷sum, ÷den을 ×역수로. softmax 18.7 → 12.5 ms, LayerNorm 21.0 → 19.9 ms. 세 장의 logit은 그대로 |

### 3.7 §7.28 schedule: 123.5 → 107.4 ms (`-t 4` 91.9 → 75.2 ms)

**원인:** 모든 Linear가 가상 스레드 1개(vt 1)로 돌아 LOAD와 GEMM이 겹치지 않았다.

`EVTA_MEMEXP`(DRAM 전송을 뺌, 결과는 틀어짐)로 잰 EVTA 시간:

| 뺀 것 | EVTA 시간<br>ms |
|---|---|
| 없음 | 56.2 |
| inp LOAD | 43.9 |
| wgt LOAD | 39.7 |
| STORE | 48.5 |
| 모두 | **19.6** |

하나씩 뺀 효과의 합(36.6 ms)이 전체 차이와 같다. 즉 전송이 계산과 전혀 겹치지 않는다.

**schedule** (`VTASchedules.h`, `EVTA_SCHED`로 탐색):

| 모양 (입력 H×W×C → N) | 이전 → 새 값 | 호출 하나<br>ms |
|---|---|---|
| patch 14×14×768 → 192 | 1,7,2 → 2,7,14 | 4.75 → 0.66 |
| 18×11×192 → 192 (q / k / v / proj) | 1,14,14 → 2,9,11 | 0.295 → 0.219 |
| 18×11×192 → 768 (fc1) | 1,14,14 → 2,9,11 | 1.136 → 0.800 |
| 18×11×768 → 192 (fc2) | 1,14,14 → 2,9,11 | 1.012 → 0.715 |
| A·V 18×11×208 → 64 (3 head) | 1,14,14 → 2,18,11 | 0.477 → 0.35 |
| Q·Kᵀ 18×11×64 → 208 (3 head) | 1,14,14 → 2,9,11 | 0.44 → 약 0.36 |

- **vt 2 결함 (두 vtalib):** 출력 블록이 13개(홀수)면 conv_kernel이 블록 묶음 수를 0으로 골라 아무것도 계산하지 않았다. 오류도 없었다. 이제 vt 1로 낮추고, matmul은 N을 0 블록으로 짝수로 맞춘다.
- **patch embedding:** 1×1 conv0 pack은 tile 검사를 채널 블록 하나 단위로 한다. 그래서 7×2에 묶여 있던 것이 7×14가 됐다.

### 3.8 §7.29 DMA를 길게: 107.4 → 88.5 ms (`-t 4` 75.0 → 55.7 ms)

**원인 (replay dump):**
- weight는 K 블록마다, 스레드마다 256 byte짜리 6개로 나뉘었다.
- 9×11 tile은 연속인데도 176 byte짜리 행 9개로 나뉘었다.

**바꾼 것** (vtalib-systolic `EVTA_CONV_BURST`, 기본 켜짐):
- 1×1 conv는 스레드의 weight 전체를 한 번에 LOAD한다(행 하나가 cBlocks × 256 byte, `wgt_kernel_factor_`).
- 연속인 행들은 한 행으로 합친다.
- 폭이 이미지 폭과 같은 tile은 출력 블록 전부를 STORE 하나로 보낸다.

|  | EVTA 시간<br>ms | EVTA<br>GOPS | 1장 ms<br>`-t 4` | 1장 ms<br>OMP 1 |
|---|---|---|---|---|
| burst 0 | 38.3 | 66 | 75.0 | 107.3 |
| burst 1 | **19.4** | **130** | **55.7** | **88.5** |

다른 모델도 빨라졌다(1장 OMP 1). conv dump가 byte 단위로 같고, golden 29개가 모두 PASS다.

| 모델 | burst 0<br>ms | burst 1<br>ms |
|---|---|---|
| Resnet50 | 82.2 | 69.6 |
| MobileNetV2 | 24.3 | 18.8 |
| Resnet18 | 24.1 | 23.3 |
| VGG16 | 7.27 | 7.01 |

### 3.9 줄어든 시간을 성격별로

1코어 기준(3,770 → 88.5 ms)으로, 각 단계에서 줄어든 시간을 바꾼 것의 성격으로 묶었다.

| 성격 | 단계 (1장 OMP 1의 변화) | 줄어든 시간<br>ms |
|---|---|---|
| 연산을 EVTA로 보냄 (컴파일러) | Linear 3,770 → 1,754, attention 475 → 359 | 약 2,130 |
| CPU 연산을 NEON / 표로 | §7.23의 1,754 → 475(NEON matmul, erf / softmax 표, elementwise), §7.25 359 → 206(GELU 표, softmaxI8, LayerNorm 조각) | 약 1,430 |
| CPU 함수 합치기 / 근사 | LayerNorm 한 함수 152.3 → 137.2, 역수 곱 130.7 → 123.5 | 약 22 |
| 데이터 이동 없애기 | matmul 포장 206 → 198.9, bias 접기 184.4 → 167.7, int8 전치 167.7 → 152.3, Q/K 배치 유지 + head 묶음 137.2 → 130.7 | 약 46 |
| 비트스트림 (HLS 380 → systolic 400 MHz) | 198.9 → 184.4 | 14.5 |
| EVTA 효율 (schedule, DMA) | 123.5 → 107.4 → 88.5 (EVTA 55.8 → 19.4 ms) | 35 |

처음에는 float CPU 연산이 거의 전부라서, EVTA로 보내기와 NEON / 표가 대부분을 줄였다. 100 ms대에 들어선 뒤로는 데이터 이동과 EVTA 효율(DMA, schedule)이 남은 시간을 좌우했다.

## 4. 작업 중 발견하고 고친 결함

| 결함 | 증상 | 고친 곳 |
|---|---|---|
| 공유 상수를 두 번째 쓸 때 weights offset이 밀림 | 상수 값이 틀어짐 | VTASave `prepareVTAConvolutionInst` (§7.23) |
| vtalib `softmax`가 1행만 맞음 | 594×198 attention softmax 오답 | generic softmax 사용 (§7.22) |
| LUT 구간 안의 tensor view를 상수로 등록 | bias 접은 번들 segfault | `emitLutRegion` (§7.26) |
| Q/K conv 출력 해제가 matmul보다 앞 | 버퍼가 V conv 입력으로 재사용돼 분류 599 | `findAttnKeepLayout` freeAfter (§7.27) |
| vt 2 + 홀수 출력 블록 → nFilterinLoop 0 | 계산 없이 쓰레기, 오류 없음 | 두 vtalib conv / matmul (§7.28) |
| `-vta-round-shift` 빠뜨림 | bias가 128씩 다름(조용히) | `gen_deit_bundle.sh`가 늘 넣음 (§7.28) |
| `prof_summary.py`가 stream conv에서 표를 건너뜀 | `_sysprof` 표 없음 | stream run 합치기 (§7.28) |

## 5. 시간이 어디에 쓰이나

### 5.1 ALU 확장 뒤 (`_alux3`, OMP 1, 1장 37.06 ms)

문장별 시간을 호출 이름으로 묶었다(25번째 run, `evta_isa_ext.md` 표 D). 같은 실행 파일을 ALU 확장이 없는 `_rq`에서 돌린 값을 옆에 두었다.

| 호출 | `_alux3`<br>ms | `_rq`<br>ms | `_rq`에서 하는 일 |
|---|---|---|---|
| `convolution_wo_tr` (Linear, patch) | 16.67 | 19.37 | `_rq`에는 GELU 표 없이 conv만(표는 CPU) |
| `softmax_evta` | 5.27 | 36.91 | CPU 정수 softmax |
| `layernorm_evta2` | 4.20 | 9.93 | CPU `layerNormI8Rows` |
| `matmul_evta_qk` / `_av` | 4.03 / 3.20 | 3.71 / 3.17 | 같다(EVTA). `_alux3`의 qk에는 `Div` 표가 붙는다 |
| `elemadd_evta` | 1.43 | 2.79 | CPU `elemaddInt` |
| GELU 표 | 0 | 4.91 | CPU `lut8` |

- 소프트웨어 단계 끝(§5.2)에 CPU가 하던 layer norm, softmax, GELU, residual add, 배치 변환이 거의 모두 EVTA로 갔다. 이제 시간의 대부분이 EVTA 호출이다.
- EVTA conv 16.67 ms에는 GEMM 말고도 ALU 일(requantize, GELU 표)과 패딩, 호출마다의 고정비가 들어 있다. 이 뒤로 MAC 하한과 나눠 잰 기록은 없다.

### 5.2 소프트웨어 단계 끝 (`-t 4`, 1장 57.9 ms)

| 항목 | 시간<br>ms | 어디서 | 비고 |
|---|---|---|---|
| EVTA conv (Linear 72, patch 1) | 17.1 | EVTA | 1.07 G MAC, 125 GOPS |
| matmul_evta_qk (Q·Kᵀ) | 4.3 | 거의 EVTA | 0.36 ms × 12 |
| matmul_evta_n (A·V) | 4.1 | 거의 EVTA | 0.35 ms × 12, V 배치 변환 포함 |
| layerNormI8 | 5.6 | CPU (4코어) | 원소별 float 계산 |
| lut8 (GELU) | 5.2 | CPU **1코어** | 151 KB × 12, 병렬화 안 됨 |
| transpose_nhwc2vtaio / vtaio2nhwc | 3.0 / 2.4 | CPU | LayerNorm / softmax 앞뒤의 배치 변환 |
| elemadd (residual) | 3.9 | CPU **1코어** |  |
| softmaxI8 | 3.9 | CPU (4코어) |  |
| quantize | 3.0 | CPU |  |
| 기타 (memmove, flush, alloc) | 약 2.5 | CPU |  |

**합계는 EVTA 약 25.5 ms, CPU 약 32 ms다. 그리고 둘이 겹치지 않는다.** EVTA가 도는 동안 CPU는 기다리고, CPU가 도는 동안 EVTA는 논다.

## 6. 앞으로 할 만한 것

### 6.1 소프트웨어만으로 (지금 비트스트림)

| 후보 | 내용 | 예상 효과 (`-t 4`)<br>ms | 값 |
|---|---|---|---|
| lut8 / elemadd 병렬화 | OpenMP로 행을 나눔 | 약 −6 | 같음 |
| LayerNorm / softmax / GELU 앞뒤 배치 변환 없애기 | EVTA 배치(N{C/16}HW16)에서 바로 계산하는 CPU 함수<br>(행 = token, 16 채널 블록 단위) | transpose 5.4 + 일부 quantize, 약 −6 | 같음 |
| residual add를 EVTA로 | conv + elementadd 합치기(§7.2의 `convolution_wo_tr_res`)를 Linear에도 | elemadd 약 −3.9 | 같음 (power-of-2 scale이면) |
| EVTA와 CPU 겹치기 | 층 사이 의존이 있어 같은 장에서는 어려움.<br>2장을 엇갈려 처리(pipeline)하거나 head / 행 단위로 쪼개 겹침 | 처리량 최대 약 1.5–2배, 지연은 그대로 | 같음 |
| 정수 LayerNorm / softmax | I-BERT식 i-exp, 정수 sqrt, power-of-2 scale 정수 연산 | LayerNorm + softmax 9.5 → 약 3–4 | 바뀜 (ImageNet 확인 필요) |
| softmax 출력 quantize 합치기 | head별 quantize를 softmaxI8 안에서 | 1–2 | 같음 |
| A·V의 V 배치 변환 | V conv 출력을 weight 배치로 바로 쓰기(K처럼).<br>V는 [token][채널]이 [k][n]이라 블록 안 전치가 필요 | 1–2 | 같음 |
| ImageNet 검증 | 정확도 측정 | – | – |

모두 하면 `-t 4`로 약 35 ms 안팎으로 추정한다. EVTA 약 25 ms가 남고, CPU는 약 10 ms다.

### 6.2 하드웨어를 바꿔야 하는 것

**EVTA ISA의 한계:**
- ALU opcode가 2 bit라 MIN / MAX / ADD / SHR만 된다.
- 곱셈, exp, 표, 행 방향 reduction이 없다.

그래서 비선형 연산(LayerNorm, softmax, GELU)은 CPU에 남는다. 다른 NPU는 이 부분에 vector / 특수함수 장치를 둔다(TPU VPU, Hexagon HVX, Gemmini 정규화 장치, NVDLA SDP, Ethos-U85의 elementwise / reduction).

| 후보 | 내용 | DeiT 효과 | 다른 모델 효과 | 비용 |
|---|---|---|---|---|
| H1. ALU opcode 확장 (2 → 3–4 bit) | MUL(×상수, ×vector), MOVE 인코딩. ISA 개정 | LayerNorm의 ×weight, ×역수 일부를 EVTA로 | avgpool, BN 안 접힌 scale, BNN | 중간:<br>RTL ALU, `hw_spec.h`, vtalib, simulator |
| H2. 출력 경로 LUT (int8 → int8, 256칸) | requantize(`rq_*`, §7.18) 뒤에 표 하나.<br>표는 LOAD로 채움 | GELU 5.2 ms → 0 (Linear fc1 출력에 바로) | sigmoid / swish / hard-swish / tanh 등 모든 원소별 activation | 작음–중간:<br>`sa_rmw.v` S6 뒤 BRAM 1개, GEMM / ALU 명령의 비트 하나 |
| H3. STORE 배치 옵션 | STORE가 16×16 블록을 전치해 쓰거나 weight 배치로 씀 | V 배치 변환, LayerNorm 앞뒤 transpose를 EVTA가 | im2col / depthwise 재배치 | 중간: store 모듈 |
| H4. 행 reduction이 있는 vector unit | 행 max / 합, 원소별 ×, 정수 exp(i-exp) / rsqrt 근사 | softmax 3.9, LayerNorm 5.6 ms → EVTA.<br>CPU 거의 0 | 모든 Transformer, normalization | 큼: 새 블록, ISA 명령, 컴파일러 패턴 |
| H5. 명령 링 + interrupt + doorbell | CPU 폴링 없이 명령열 제출, 완료 알림 | EVTA와 CPU 겹치기의 기반 | 모든 모델, driver 공통화 | 중간: PS-PL IRQ, fetch 모듈 |
| H6. 하드웨어 loop FSM | tile을 하드웨어가 펼침(Gemmini `LoopConv`) | 명령 생성과 replay 부담 감소 | 모든 모델 | 큼 |
| H7. 배열 확대 / 여러 EVTA | 32×32(MAC 4배) 또는 multi4로 head / 행 분할 | EVTA 25 → 약 7–8 ms | 모든 모델 | 큼: SRAM, schedule, backend 블록 16 고정 |
| H8. 배열만 2배 클럭 | DSP / FF만 약 600 MHz | GEMM 처리량 최대 2배 | 모든 모델 | 큼: 클럭 경계 |

H1, H2와 H4의 reduction 일부를 한 번에 묶은 ALU 확장 설계(연산 12개, `alu_op_ext` 비트, 비용, 일정): [evta_isa_ext.md](evta_isa_ext.md) §8. 이 계획을 쓸 때 3단계(HLS ALU, CSim)까지 끝났고, 비트스트림은 PC 냉각을 고친 뒤에 만든다(§8.8). EVTA 시간 추정은 확장 연산이 모두 II 2라 LayerNorm + softmax 약 11 ms다.

### 6.3 전체 계획에 비춘 순서

전체 계획의 축(`npu_stack_survey.md` §1, §5.3, `evta_runtime_compare.md` §8)은 이렇다.

1. 여러 가속기가 같은 제어 규약(링 버퍼 + doorbell + interrupt)과 HAL(buffer / executable / dispatch / fence)을 쓴다.
2. 명령 생성을 AOT로 옮긴다(record / replay가 0단계).
3. ALU 연산 범위와 LOAD / STORE 배치 유연성을 넓힌다.
4. 그 다음에 배열을 키운다.

DeiT가 필요로 하는 것도 같은 순서로 놓으면 서로 도움이 된다.

| 순서 | 할 일 | 왜 이 순서인가 | DeiT `-t 4` 예상 |
|---|---|---|---|
| 0 | §6.1 소프트웨어(병렬화, 배치 변환 없애기, residual EVTA, 정수 LayerNorm / softmax, ImageNet 정확도) | 하드웨어 없이 CPU 몫을 먼저 줄인다.<br>정수 식이 정해져야 H4의 하드웨어 식도 정해진다 | 57.9 → 약 35 ms |
| 1 | **ISA 개정 한 번에 H1 + H2 + H3** | 셋 다 명령 필드를 건드린다(opcode 폭, 출력 경로 LUT 비트, STORE 옵션). `evta_isa_ext.md`의 requantize와 같은 방식으로 한 번에 바꿔야 bitstream과 vtalib 짝이 한 번만 바뀐다 | 약 −10 ms (GELU, V 변환, transpose, LayerNorm 일부) |
| 2 | H5 명령 링 + interrupt | HAL 계획의 하드웨어 규약. CPU가 폴링하지 않아야 EVTA와 CPU를 겹칠 수 있다.<br>여러 가속기 공통 driver의 기반이기도 하다 | 처리량 개선(2장 pipeline) |
| 3 | H4 vector unit | 가장 크다.<br>0번의 정수 식과 1번의 ISA 개정 뒤에 정의가 명확해진다.<br>출력 경로(H2) 뒤나 ALU 옆에 둔다 | CPU 거의 0 → EVTA 약 25 ms가 전부 |
| 4 | H7 배열 확대 / multi4 (그리고 KV260) | CPU 몫이 남아 있으면 배열을 키워도 전체가 거의 안 준다(Amdahl). 1–3 뒤에 해야 효과가 그대로 나온다.<br>KV260(ZU5EV, DSP 1,248, URAM)에서는 32×32가 가능하다 | 약 7–10 ms |
| 5 | H6 loop FSM, H8 2배 클럭 | 배열이 커지면 명령 생성과 고정비가 상대적으로 커진다.<br>그때 효과가 크다 | 5–8 ms 목표 |

- **H2(출력 경로 LUT)는 가장 싸고 효과가 확실하다.** requantize가 이미 출력 경로에 있어서 그 뒤에 표 하나만 붙이면 된다. GELU 말고도 sigmoid / swish / hard-swish 같은 activation 전부에 쓰인다. 그래서 1번 ISA 개정의 첫 후보로 둔다.
- **H4(vector unit)는 크기가 크다.** 먼저 0번에서 CPU 정수 구현으로 식과 정확도를 확인한다. 그 다음 같은 식을 RTL로 옮기는 순서가 위험이 적다.
- **배열 확대(H7)를 먼저 하면 손해다.** 지금 EVTA 몫은 25.5 ms이고, 4배 빨라져도 1장은 57.9 → 약 39 ms에 그친다. CPU 32 ms가 그대로 남기 때문이다.
- **KV260으로 옮길 때:** 클럭이 300 MHz 안팎이라 EVTA 부분이 약 1.3배 길어진다(`kv260_product_compare.md` §6.3). 32×32와 URAM을 쓰는 설계는 KV260 이식과 함께 계획하는 것이 좋다.

### 6.4 목표

| 단계 | 내용 | 1장 ms<br>`-t 4` | Hailo-8 (11.2 ms) 대비 |
|---|---|---|---|
| 지금 | | 55.7–57.9 | 약 5배 느림 |
| 0 | 소프트웨어 | 약 35 | 약 3배 |
| 0 + 1 | + ISA 개정(LUT, MUL, STORE 배치) | 약 25–28 | 약 2.3배 |
| 0–3 | + 링 / irq + vector unit | 약 20–25<br>(EVTA가 전부, 하한 12.2) | 약 2배 |
| 0–4 | + 32×32 또는 multi4 | 약 7–10 | 비슷하거나 빠름 |
| 0–5 | + loop FSM / 2배 클럭 | 5–8 | 빠름 |

추정값이다. 0번의 정수 LayerNorm / softmax와 H4는 정확도를 ImageNet으로 확인해야 한다.

## 6.5 EVTA 4개에 copy 4개 (multi4 systolic)

같은 DeiT 번들을 copy 4개로 만들어(copy i = EVTA i) multi4 systolic 비트스트림(`..._4evta_sa_400mhz_rq.bin`)에서 동시에 돌렸다. 처리량을 늘리는 구성이고, 1장의 지연은 줄지 않는다. 한 장을 EVTA 4개로 나누는 일은 아직 하지 않았다.

- **번들:** `vta/multievta_bundles/MultiEVTADeiTTest`, `vtabundles_xcmpl/gen_multi4_bundles.sh MultiEVTADeiTTest`. copy마다 graph hash를 고쳐 가며 다시 시도한다.
- **고친 것:** VTASave의 attention matmul 호출(`matmul_evta_n` / `_qk`)에 copy의 명령 핸들(`vtaCmdH<n>`)과 EVTA 번호가 빠져 있었다(`matMulCallTail`). single 번들은 바뀌지 않는다. copy 0은 single 번들과 코드, weights 모두 같다.
- **vtalib:** 같은 `vtalib-zcu102-systolic`을 multi4 설정(`build_multievtax4_sys*`)으로 빌드했다.
- **검증:** copy 4개 모두 281(0.754596)이다. `EVTA_MATMUL_CHECK=1`로 288 head(4 × 72)가 0 differ였다.

| 구성 (OMP 1, copy마다 25장 중앙값) | 1장<br>ms | EVTA conv<br>ms | 처리량<br>fps |
|---|---|---|---|
| single 비트스트림, 1코어 (§6.1) | 88.5 | 17.1 | 11.3 |
| single 비트스트림, `-t 4` | 55.7–57.9 | | 약 17.6 |
| multi4 비트스트림, copy 0 혼자 | 88.3 | 18.05 | 11.3 |
| **multi4, copy 4개 동시** | **106.6** | 19.2–19.4 | **37.5** |

- 처리량은 copy 하나의 **3.32배**, single EVTA를 4코어로 돌릴 때의 약 2.1배다.

**그 뒤 (multi4 `_amul` / `_amul_dw`, copy마다 25장).**

| 바뀐 것 | copy당 1장<br>ms | 4개 동시<br>fps | 4개 동시<br>GOPS | 자세히 |
|---|---|---|---|---|
| multi4 bundle을 지금 컴파일러로 다시 만듦<br>(행 pruning, attention layout 등 소프트웨어 단계 뒤의 DeiT 최적화가 처음 들어감) | 117.6 →<br>**97.1** | 41.2 | 89.9 | `evta_isa_ext.md` §5 끝 |
| 호출마다 CPU 시간 줄이기 |  | 43.8 →<br>43.9 | 95.8 | `mobilenetv2_optimize_sw_hw_allmodels.md`<br>§8.1 |
| `perf_record.sh`, `_dw` / `_amul` | 90.45 /<br>91.66 | **44.2** /<br>43.7 | **96.4** /<br>95.4 | `evta_perf_latest.md` §2 |

- multi4 bitstream에는 ALU 확장 2 / 3단계가 없다(EVTA 4개에 넣으면 287.9k LUT로 들어가지 않아 MUL immediate만 넣었다, `evta_multi4_alux3.md`). 그래서 layer norm, softmax가 CPU로 간다. copy 하나 혼자 80.8 ms로, single(34.4 ms)보다 훨씬 느리다.
- 4 copy에서는 그 CPU 일이 L2 / DDR을 나눠 써 혼자보다 copy마다 약 10 ms 더 걸린다.
- 그래서 지금은 **single EVTA 하나(29.1 fps)가 multi4 copy 하나보다 빠르고, multi4 넷을 합쳐야 1.5배(44.2 fps)다.** multi4에 ALU 확장 2 / 3단계를 넣으면 크게 늘 자리다(§6.2).
- 4개를 같이 돌리면 copy마다 18 ms 느려진다. copy 0의 함수별 시간을 비교했다(혼자 → 4개 동시, ms).

| 함수 | 혼자 | 4개 동시 | 차이 |
|---|---|---|---|
| transpose_nhwc2vtaio / vtaio2nhwc | 6.56 / 6.29 | 10.59 / 8.29 | +4.0 / +2.0 |
| quantize | 2.68 | 5.57 | +2.9 |
| matmul_evta_n / _qk | 3.54 / 4.19 | 5.76 / 5.72 | +2.2 / +1.5 |
| softmaxI8 | 12.41 | 13.87 | +1.5 |
| convolution_wo_tr (EVTA) | 18.04 | 19.23 | +1.2 |
| VTABufferAlloc / Free, memmove | 0.24, 0.41 | 1.65, 1.29 | +2.3 |
| layerNormI8, lut8, elemadd | 19.95, 5.14, 3.90 | 19.38, 5.32, 4.03 | 거의 그대로 |

- **늘어난 것:** 대부분 메모리를 많이 쓰는 CPU 연산이다(배치 변환, quantize, memmove, matmul 포장). 4코어가 L2(1 MB)와 DDR를 나눠 쓰기 때문이다. EVTA conv도 Resnet50 multi4처럼(`resnet50_optimization.md` §4) DDR 경합으로 약 1 ms 는다. buffer pool은 mutex 하나를 copy들이 같이 쓴다.
- **그대로인 것:** 계산 위주 연산(LayerNorm, GELU 표, elemadd)이다.
- **줄이는 방법:** §6.1의 배치 변환 없애기와 quantize 합치기가 multi4에서는 효과가 두 배 가까이 된다. buffer pool은 thread별 list로 바꿀 수 있다.

```bash
cd vtabundles_xcmpl
./gen_multi4_bundles.sh MultiEVTADeiTTest && python3 collect_hw_bundles.py --set multievtax4 MultiEVTADeiTTest
(cd build_multievtax4_systimed && cmake . && make -j2 multivtaDeiTBundle singlevtaDeiTBundle)
sudo hw_multievtax4/script/run_prof.sh -s _systimed -r MultiEVTADeiTTest     # 4개 동시와 copy 0 혼자
```

## 6.6 정확도 (ImageNetV2)

ImageNet val은 계정 동의가 필요해 받을 수 없었다. 그래서 공개된 **ImageNetV2 matched-frequency**(10,000장, 1000 클래스 × 10장)로 쟀다.
- 전처리는 DeiT와 같다: 짧은 변을 256으로 bicubic resize한 뒤 가운데 224를 crop한다.
- V2는 val보다 보통 10 %p 이상 낮게 나온다. 그래서 절대값보다 float과의 차이를 본다.

### 6.6.1 도구 (`vtabundles_xcmpl/imagenet_eval/`)

| 파일 | 하는 일 |
|---|---|
| `prep_imagenetv2.py` | JPEG → 224 PNG와 `list.txt`(클래스를 번갈아 늘어놓아, 앞부분만 써도 모든 클래스가 들어감). PC `~/data2/datasets/imagenetv2/png224`, 보드 `~/JO/imagenetv2_png224` |
| `float_ref.py` | float ONNX(onnxruntime)의 top-1 |
| `fakequant.py` | PC에서 ONNX에 int8 fake quantization(QDQ)을 넣어 근사. power-of-2 여부와 float로 둘 블록을 옵션으로 고른다.<br>1,000장에 약 40초 |
| `eval_board.sh` | 보드 실행 파일의 `EVAL_LIST` 모드(weight를 한 번 올리고 여러 장을 분류, `DeiTTest/multi_threads_main.cpp`). 9,000장에 약 10–18분 |

예:
```bash
# 보드 (vtabundles_xcmpl/, build_sys = -DBUNDLE_EXE_SUFFIX=_sys -DVTALIB=../vtalib-zcu102-systolic)
sudo /bin/sh -c "NESTC_LN_INT=1 imagenet_eval/eval_board.sh hw/DeiTTest/vtaDeiTBundle_sys lnint_9k 9000"
# PC (onnxruntime이 있는 python)
python fakequant.py deit_fold.onnx ~/data2/datasets/imagenetv2/png224 --n 9000 --pow2 --ln-float
```

- 평가는 앞 9,000장으로 한다.
- 뒤 1,000장 중 10장마다 하나(100장)는 calibration용이다(`deit_calib100.yaml`). 그전 번들은 cat / dog / zebra 3장으로 calibration했다.
- 지금 `Debug2_remote/vta/bundles/DeiTTest/deit_calib.yaml`은 100장 profile이다. 3장 profile은 `deit_calib_3img.yaml`이다.

### 6.6.2 결과 (앞 9,000장)

| 설정 | top-1<br>% | float 대비<br>%p |
|---|---|---|
| float ONNX | **62.34** | |
| PC 근사: int8, scale 자유, LayerNorm 내부 float | 60.66 | −1.7 |
| PC 근사: 위 + power-of-2 scale | 58.34 | −4.0 |
| 보드, calibration 3장 | 55.84 | −6.5 |
| 보드, calibration 100장 | 56.17 | −6.2 |
| 보드, calibration 100장 + LayerNorm float | 56.61 | −5.7 |
| 보드, calibration 100장 + 정수 LayerNorm / softmax<br>(`evta_isa_ext.md` §8.6) | 56.49 | −5.9 |
| Glow int8 Interpreter (300장, 같은 profile) | 32<br>(float 68) | 참고: Glow 기본 int8 lowering은 훨씬 나쁨.<br>VTAInterpreter는 이 그래프에서 segfault |

**손실을 나누면** (±0.5 %p 잡음):
- int8 자체: −1.7 %p
- **power-of-2 scale: −2.3 %p.** EVTA의 requantize가 shift뿐이기 때문이다. 텐서 하나를 풀어서는 크게 좋아지지 않았고, 여러 곳에 퍼져 있다(1,000장 실험: residual 쪽이 +1 %p로 가장 큼).
- 번들 구현 쪽(PC 근사와의 차이): −1.7 %p. 원인은 아직 모른다. 후보는 Glow lowering이 더 만드는 중간 텐서의 양자화와 attention ÷8 처리다.
- LayerNorm int8 체인: −0.4 %p
- calibration 3장 → 100장: +0.3 %p (차이 거의 없음)
- 정수 LayerNorm / softmax는 float 계산과 같은 정확도다. 하드웨어로 옮겨도 정확도 걱정은 없다.

**다음** (§6.6.3에서 했다):
1. power-of-2를 풀 requantize 곱셈. GEMM 출력 경로의 `rq_mul`, 소프트웨어로는 2^n이 아닌 scale을 CPU에서. PC 근사로 최대 +2.3 %p
2. 번들 구현 −1.7 %p의 원인. PC 근사와 보드의 층별 출력 비교
3. 채널별(per-channel) weight scale

### 6.6.3 정확도 개선: 56.17 → 60.47 %, 그리고 더 빠름

| 단계 | 바꾼 것 | top-1 (9,000장)<br>% | 1코어 / 4코어<br>ms |
|---|---|---|---|
| 시작 | power-of-2 scale, Glow int8 LayerNorm 체인 | 56.17 | 88.8 / 55.7 |
| ① | scale 자유(`-quantization-schema=symmetric`) + EVTA 연산은 비율만 2의 거듭제곱(`-vta-pow2-ratio`) | 59.71 | 89.5 / 55.9 |
| ② | 정수 LayerNorm (bias를 shift 전에 더함) | **60.29** | **76.5 / 52.9** |
| 기본값으로 다시 만든 번들 (`gen_deit_bundle.sh`, ① + ②) | 같음 | **60.47** | **75.7** / 52.9 |
| 참고 | LayerNorm float (`NESTC_LN_FLOAT=1`) | 60.41 |  |
| 참고 | float ONNX | 62.34 |  |

**① `rq_mul` 없이 power-of-2 손실 줄이기 (`VTA.cpp` `-vta-pow2-ratio`, 기본 on)**
- EVTA의 requantize는 shift뿐이지만, 필요한 것은 **비율** 입력 × weight / 출력이 2의 거듭제곱인 것이다. 텐서 scale마다 2의 거듭제곱일 필요는 없다.
- 그래서 Glow는 `symmetric`(자유 scale)으로 양자화하고, VTA backend pass가 int8 Convolution / FullyConnected / MatMul의 출력 scale을 입력 × weight × 2^k로 올림한다.
  - weight는 그대로 둔다.
  - 그 뒤의 Reshape / Transpose / Slice / Concat 출력도 같은 scale로 맞춘다. Concat의 상수 입력(cls 토큰)은 다시 양자화하고, attention head들은 함께 바꾼다.
  - 입력이 바뀐 conv의 int32 bias는 다시 양자화한다.
- PC 근사로 고른 방식이다(`fakequant.py --ratio`):

| 맞추는 쪽 | top-1 (PC 근사, LayerNorm float)<br>% |
|---|---|
| 출력 scale을 올림 | 60.51 |
| weight scale을 올림 | 60.43 |
| 연산마다 둘 중 작은 쪽 | 60.31 |
| scale 완전 자유 (`rq_mul`가 있을 때) | 60.66 |
| 모두 power-of-2 (전) | 58.34 |

- 같이 고친 것:
  - VTASave의 scale 비교를 float 오차를 허용하게 바꿨다(`sameScale`, `getExpofPowerofTwo(float)`). 정확 비교라서 Linear 28개가 CPU conv로 빠졌었다.
  - matmul bias 접기를 비율이 정수가 아닐 때도 한다(반올림).
  - vtalib `quantize`는 2의 거듭제곱이 아닌 scale에서도 역수를 곱한다. 나눗셈이 3 → 7 ms였다.
    - .5 경계 검사는 A53에서 나눗셈만큼 비쌌다(117,612개: 나눗셈 0.50, 곱 + 검사 0.66 / 0.52, 곱 0.28 ms).
    - 곱으로 결과가 달라지는 것은 원소 약 10⁻⁶ 비율이다. `EVTA_QUANT_EXACT=1`이면 나눗셈을 쓴다.
  - `layerNormI8`는 `-vta-cpu-approx`일 때 출력 양자화도 역수로 곱한다.
- **결론: DeiT에서는 하드웨어 `rq_mul`가 필요 없다.** 남는 이득은 PC 근사로 0.15 %p다.

**② 번들 구현 −1.7 %p의 원인**
- ①에서 대부분 사라졌다(보드 59.71 %, PC 근사 60.51 %).
- 남은 0.7 %p는 Glow의 int8 LayerNorm 체인이었다. 평균 / 분산 / 표준편차를 int8로 양자화한다. 보드에서 LayerNorm을 float로 하면 60.41 %로, PC 근사와 같다.
- 정수 LayerNorm(`evta_isa_ext.md` §8.6)은 처음에 59.89 %였다.
  - 원인은 bias를 int8 단위로 먼저 반올림한 것이다. b × scale 비가 .5일 때 출력의 25 %가 1씩 달라졌다.
  - bias를 shift 전의 고정소수점에 더하자(conv bias와 같이) 60.29 %가 되었다.
  - 1/√ 표는 8비트로 충분하다. 16비트 보간은 60.30 %였다.
- 정수 LayerNorm을 NEON int32로 짜서 Glow 체인보다 빠르다(1코어 20.2 → 8.0 ms). γ / β 계수는 호출마다 한 번만 만든다.
- 그래서 기본으로 삼았다(`NESTC_LN_INT=0`이면 예전 체인). 정수 softmax(16비트 exp)는 60.13 %라 기본으로 하지 않았다.

**③ 채널별 weight scale: 효과 없음 (PC 근사, 9,000장, 4스레드)**

| 설정 | top-1<br>% |
|---|---|
| 텐서별 weight, 출력 scale로 비율 맞춤 (지금 방식) | 60.32 |
| 채널별 weight, 채널마다 비율을 2의 거듭제곱으로 (하드웨어에 채널별 shift 필요) | 60.48 |
| 채널별 weight, scale 자유 | 60.16 |

- DeiT의 Linear weight는 채널 사이 범위 차이가 작아, 채널별 scale이 이득이 없다. 하드웨어 / 소프트웨어 작업 대상에서 뺀다.

**남은 손실** (float 62.34 % 대비 −2.0 %p):
- int8 자체 −1.7 %p
- 출력 scale 올림 −0.15 %p
- 나머지는 잡음 범위다.
- 더 줄이려면 다음이 필요하다(아직 안 함):
  - 민감한 층(첫 patch embedding, 마지막 classifier)을 16비트로 두기
  - percentile / KL calibration

## 6.7 마지막 블록은 2행만 계산

DeiT의 출력(분류기 두 개)은 마지막 layer norm의 0행(class token)과 1행(distillation token)만 읽는다(`Gather` 두 개, axis 1).
행마다 따로 계산되는 연산(linear, layer norm, add, GELU)은 다른 행이 필요 없고, 행끼리 섞는 것은 attention뿐이다. 그래서 마지막
블록은 query 쪽과 attention 뒤 전부를 2행으로 계산해도 결과가 같다. key / value는 198행 모두 필요하다.

- `vtabundles_xcmpl/prune_rows_onnx.py` (ONNX 단계, `gen_deit_bundle.sh`의 `PRUNE_ROWS=1` 기본): 출력에서 거꾸로 "이 텐서는 어느 축의
  어느 범위만 읽히나"를 구한다(Gather는 인덱스, 원소별 연산 / 다른 축의 ReduceMean / Softmax는 그대로, MatMul은 왼쪽 행만, Transpose /
  Reshape는 축을 옮김, 나머지는 전부). 일부만 읽히는 텐서는 그 행만 계산하게 바꾸고, 전부 계산되는 텐서에서 일부를 받는 곳에 `Slice`를
  넣는다(layer norm 출력 → query, 층 10 출력 → residual). Reshape 모양과 Gather 인덱스도 고친다. 41개 텐서가 2행이 됐다. 이름 대신 실제
  연산이 행끼리 섞이는지로 판단하므로 다른 모델의 같은 구조에도 그대로 쓴다.
- 양자화 scale을 그대로 두는 법: 원래 모델의 profile을 그대로 쓰고, 새 `Slice`에는 입력의 항목을 복사한다. 2행 모양에서만 생기는 노드
  (Glow가 [1, 2, 1]일 때 상수로 접는 broadcast 등, 7개)는 줄인 모델을 다시 profile해 그 이름만 더한다. 항목은 YAML 문서 끝 표시(`...`)
  앞에 넣어야 읽힌다(처음엔 뒤에 붙여 무시됐다).
- 같은 바이트가 나오게 고친 것(VTASave):
  - `findLayerNorms`: 여러 layer norm이 같이 쓰는 나눗셈 / 지수 splat이 chain 안에서 해제되면(다음 layer norm이 2행이라 자기 것을 써서
    이게 마지막 사용) 거부하던 것을, 해제를 fused 호출 뒤로 옮기게 했다. 층 11의 첫 layer norm이 다시 EVTA로 돈다.
  - 두 활성값의 add인데 배치가 섞여 `elemadd_evta`를 못 쓰면(`lmask` 1~6) CPU에서도 같은 정수식 `nestc_cpu::elemaddRowsInt`(§8.17)로
    한다(전에는 float `elemaddRows`). 상수 피연산자(위치 임베딩)나 4-D(CNN) add는 그대로.
  - `nestc_cpu::matmulI8`: scale이 2^-s면 EVTA처럼 `(acc + 2^(s-1)) >> s`(half up)로 반올림한다(`std::round`는 half away라 음수
    동점에서 달랐다). 2행 attention이 CPU int8 matmul로 돈다. 지금 다른 번들은 이 함수를 쓰지 않는다.
- 확인(보드 `_alux3` 400 MHz): ImageNetV2 앞 2,000장에서 출력 바이트의 hash(`EVAL_HASH=1`, 이번에 추가)가 원래 번들과 2,000장 모두 같다.
  cat / dog / zebra 결과와 confidence, `EVTA_ALUX=0`도 같다. 중간 확인으로 층 11 q / k / v / out-proj / fc1 / fc2 conv dump의 0, 1행을 비교했다.

| DeiT (`-vta-alu-softmax`) | 198행<br>ms | 2행<br>ms |
|---|---|---|
| OMP 1 | 44.28 | **41.07** (−3.2) |
| OMP 4 | 41.73 | **38.42** (−3.3) |

줄어든 곳(OMP 1): EVTA conv 17.47 → 16.64, softmax 5.66 → 5.24, Q K^T 4.37 → 4.01, A x V 3.60 → 3.30, layer norm 4.32 → 4.21 ms, 마지막
layer norm의 float CPU chain(약 1 ms)이 거의 0. 남은 것: 층 10 출력 add가 CPU(198행, 출력 배치가 행이라서)이고 층 11 첫 layer norm은
`layernorm_evta`(행 배치 입력)이다. 묶인 행 배치에서 앞 2행을 꺼내는 view를 지원하면 둘 다 EVTA 배치로 돌아간다.

## 6.8 A x V에서 V와 출력을 EVTA 배치 그대로

Q K^T(`matmul_evta_qk`, §7.27)처럼 A x V도 V를 value conv의 EVTA 출력에서 바로 읽고, 결과를 out-proj conv의 입력 버퍼(EVTA 배치)에 바로 쓴다.
층마다 있던 CPU 일 다섯 가지가 빠진다: V conv 출력의 NHWC 변환(`transpose_vtaio2nhwc`), head transpose, V 조각 복사 3번, softmax 출력 조각
복사 3번(39 KB씩), A x V 결과의 head transpose와 EVTA 배치 변환(`transpose_nhwc2vtaio`).

- vtalib `matmul_evta_av(A[], vbuf, outbuf, H, M, K, dh, shift, ...)` (systolic, `vta/vtalib` 둘 다):
  - V의 EVTA 배치 [H dh / 16][K][16]에서 채널 블록 하나는 key 행 K개 × 16채널이다. filter 블록 (nb, kb)는 그 16행을 16 x 16 transpose한 것이라,
    `matmul_evta_n`의 B 포장(NEON transpose)과 같은 일로 V를 가중치로 만든다.
  - head i의 출력 [dh / 16][M][16]은 out-proj 입력 [H dh / 16][M][16]의 i dh M 바이트부터와 모양이 같다. 그 자리의 view에 바로 쓴다(복사 없음;
    `matmulSched`가 N을 늘린 경우만 따로 계산해 복사).
  - `EVTA_MATMUL_CHECK=1`이 결과를 CPU 정수 matmul과 비교한다. 출력 LUT가 걸린 Q K^T는 기준값에도 그 표를 적용하게 고쳤다(전에는 표 때문에
    "differ"가 나왔다).
- VTASave `findAttnKeepLayout`(`-vta-attn-keep-layout`)의 둘째 부분: A x V 묶음의 오른쪽이 VTA conv 출력의 transpose {0, 2, 1, 3} head 조각이고,
  출력(한 버퍼의 view들)을 transpose {0, 2, 1, 3} 하나만 읽어 VTA conv의 입력으로 넘기면, V conv 출력과 out-proj 입력을 EVTA 배치로 표시하고
  `matmul_evta_av`를 낸다. 왼쪽(softmax 출력 조각)이 연속 구간의 복사뿐이면 원본을 그 자리에서 읽고, 그 해제는 matmul 뒤로 옮긴다.
- 마지막 블록(§6.7, 2행)의 attention은 CPU int8 matmul이라 해당 없음(11개 층 적용).
- 확인(보드 `_alux3` 400 MHz): `EVTA_MATMUL_CHECK` A x V / Q K^T 3,300번씩 0 differ, ImageNetV2 앞 2,000장의 출력 hash가 원래(198행, §6.7 앞)
  번들과 모두 같다.

| DeiT (`-vta-alu-softmax`, §6.7 포함) | 전<br>ms | 후<br>ms |
|---|---|---|
| OMP 1 | 41.00 | **37.82** (−3.2) |
| OMP 4 | 38.33 | **36.46** (−1.9) |

OMP 1에서 줄어든 것: 배치 변환 / transpose 3.27 → 0.82, 복사 0.41 → 0.02, matmul 3.48 → 3.14 ms. 남은 transpose는 patch embedding(conv 뒤
위치 임베딩 add 앞)과 마지막 블록의 것이다.

## 6.9 patch embedding의 위치 임베딩 add를 patch conv의 epilogue로

patch conv(conv0 pack, 14 x 14 x 768 → 192)의 출력은 transpose 두 번(NHWC → NCHW → [196][192])을 거쳐 class / distillation token 2행 뒤에
붙고, 위치 임베딩(상수)과 CPU float add를 한 뒤 EVTA 배치로 바뀌었다. transpose 두 번을 합치면 [196][192]의 항등이므로, conv의 EVTA 출력
[12][196][16]이 곧 그 196행의 EVTA 배치다. 이름(Conv / Transpose / Concat / Add)이 아니라 이 구조로 찾는다.

- VTASave `findEmbedFusions` (`-vta-fuse-embed`, 기본 켜짐): conv(VTA 또는 첫 conv 경로) → transpose {0, 3, 1, 2} → transpose {0, 2, 1}이
  [1, rows, c] 버퍼의 r0행부터 쓰고(나머지 행은 insert), 그 버퍼 + 상수가 packed int8이면: conv 출력을 EVTA 배치로 두고, add를 conv의
  epilogue(MUL A, ADD d = B, RQ round 2: `-vta-evta-elemadd`의 정수 add, §8.17)로 한다. 상수의 r0행부터를 한 번 EVTA 배치로 바꿔 VTA 버퍼에
  둔다. add 자리에서 `nestc_cpu::embedRows`가 conv 행을 채널 블록마다 복사하고, token 행은 같은 정수 add로 계산해 넣는다. 첫 conv 경로
  (`saveFirstBNNVTAConvolutionInst`)에도 epilogue를 붙였다. conv 출력의 해제는 embedRows 뒤로 옮긴다.
- float add 대신 정수 add라 결과 바이트가 바뀐다(§8.17의 residual add와 같은 식). 보드: `EVTA_EPI_CHECK` 0 differ, cat / dog / zebra 같음,
  ImageNetV2 앞 2,500장 top-1 1,547 → 1,545(61.88 → 61.80 %, 2장 차이; 9,000장 평가는 2,653장에서 중단되어 다시 해야 함), 출력이 다른 그림
  225 / 2,652장.
- 시간: OMP 1 37.79 → 37.35 ms, OMP 4 36.46 → 36.17 ms (transpose 0.42 → 0.12, `elemaddRows` 0.19 → 0, `embedRows` 0.03 ms).

**add + layer norm을 한 EVTA run으로 (안 함):** `elemadd_evta` 한 번(59 us) 중 58 us가 EVTA 실행 자체이고 호출 부담은 작다. 합치면 layer
norm의 x LOAD와 identity GEMM을 아끼지만, add 결과는 rq로 out에만 써지므로 layer norm이 acc에서 쓸 int8 값을 ALU로 다시 만들어야 한다
(round half away: 부호 추출, ADD, `SHRR`(half up), clip 2번, 약 6 pass). 이득이 거의 없어 하지 않았다. rq 결과를 acc에도 쓰는 하드웨어가
있으면 달라진다(§8.20에서 하지 않기로 한 것). layer norm은 한 행의 192채널(두 thread의 acc에 나뉨)을 다 합해야 해서 conv epilogue로도
넣을 수 없다.

## 6.10 `-vta-alu-softmax` 기본 켜짐, 정확도 기록, 압축된 텐서의 앞 행 꺼내기

**`-vta-alu-softmax` 기본 켜짐.** attention softmax를 EVTA ALU의 정수 softmax(`softmax_evta`)로 한다. 정확도가 문제가 되면
`gen_deit_bundle.sh -vta-alu-softmax=0`(float softmax, CPU)으로 다시 만들어 비교한다.

**DeiT ImageNetV2 정확도 기록 (앞 9,000장 top-1, 보드 `EVAL_LIST`, 표준오차 약 ±0.5 %p).** 바이트가 바뀌는 변경마다 잰다.

| 번들 / 변경 | top-1<br>% | 비고 |
|---|---|---|
| 정수 LayerNorm, float softmax (기본이었음) | 60.29 | §6.6.3 |
| + `-vta-alu-softmax` (정수 softmax) | 59.94 | −0.35 %p, `evta_isa_ext.md` §8.10 |
| + `-vta-evta-elemadd` (residual add 정수 15비트) | 60.20 | §8.17 (22비트 60.10 %) |
| + 마지막 블록 2행, A x V EVTA 배치 (§6.7, §6.8) | 60.20 | 출력 바이트 같음(2,000장 hash) |
| + 위치 임베딩 add를 patch conv epilogue로 (§6.9) | 60.13 | −0.07 %p, 출력이 다른 그림 225 / 2,652장 |
| + 앞 행 꺼내기 (아래) | 60.13 | 출력 바이트 같음(2,000장 hash) |
| 참고: float 모델 (PC) | 62.34 | §6.6 |

**압축된 텐서의 앞 행 꺼내기 (VTASave `findPackedRows`의 row slice).** §6.7의 Slice(앞 2행)는 offset 0의 view다. 전에는 view가 원본과
크기가 다르면 원본까지 행 배치로 돌려, 층 10 출력 add가 CPU(`elemaddRowsInt`, 198행)로, 층 11 첫 layer norm이 `layernorm_evta`로 내려갔다.
이제 원본(층 10 출력, 층 11 layer norm 출력)은 EVTA 배치로 두고, view 자리에서 앞 n행만 행 배치로 복사한다(`nestc_cpu::unpackRowsPart`,
384바이트, thread_local 버퍼). 원본의 마지막 쓰기보다 뒤에 있는 view만. 출력 바이트 같음(2,000장 hash), OMP 1 37.37 → 37.03 ms, OMP 4 36.15 →
35.92 ms.

## 6.11 연구 과제: softmax를 Q K^T의 epilogue로

결정: 지금은 하지 않기로 했다(연구 과제로 둠). 2장을 엇갈려 처리하는 것(§6.1 "EVTA와 CPU 겹치기")도 같다. H5(완료 interrupt + 명령 링)의 1장 시간 상한: [unified_runtime_plan.md](unified_runtime_plan.md) §4.5.

softmax(`softmax_evta`, 층마다 0.44 ms, 합 5.2 ms)는 Q K^T 결과를 DRAM에서 다시 읽고 쓴다. Q K^T conv(198행을 18 x 11 그림으로, 출력 채널 =
key 198 → 224)의 tile 안에서 softmax까지 끝내면 그 왕복과 run 하나가 빠진다. 어려운 점:
- softmax는 한 행(query 하나)의 198개 key에 걸친 최대값과 합이 필요하다. 그 198값은 출력 채널 쪽이라, tile에서 14개 채널 블록이 두 virtual
  thread의 acc 절반에 7개씩 나뉜다. 행 최대 / 합은 두 절반을 가로지르는 reduction이 되어야 한다(지금 ALU의 RMAX / RSUM은 한 블록 안의
  16채널 reduction).
- filter group이 하나여야 한다(224채널이 한 tile에 다 있어야 함). 지금 schedule에서는 성립하지만 tile 크기를 제한한다.
- Div 표(§8.22 output LUT)는 이미 epilogue에 있으므로, softmax 프로그램(exp 표, 합, CLZ 역수, 곱)을 그 뒤에 이으면 된다.
방법 후보: (1) thread 1개 schedule로 한 tile의 채널이 한 acc 절반에 오게 하고 ALU로 블록 간 MAX / ADD(16 x 14 pass), (2) 블록 간 reduction
연산을 ALU에 추가(하드웨어). 이득 상한은 softmax의 LOAD / STORE와 run 부담 몫(층마다 약 0.1~0.2 ms 추정)이다.

## 7. 재현

끄는 방법은 세 종류다. `-vta-*`는 번들 생성(`model-compiler`) 옵션이라 번들을 다시 만들어야 하고, `EVTA_*`는 실행할 때 주는 환경변수(`sudo /bin/sh -c "EVTA_X=0 hw/script/run_prof.sh ..."`), 하드웨어 단계는 `BIN=<비트스트림>`이다. 자세한 절차와 vtalib마다 읽는 변수의 차이는 `resnet18_optimization.md` §9.2–§9.5에 있다.

```bash
# 번들 생성 (보드, Debug2_remote의 model-compiler)
vtabundles_xcmpl/gen_deit_bundle.sh                 # -vta-round-shift는 스크립트가 넣음
python3 vtabundles_xcmpl/collect_hw_bundles.py DeiTTest
(cd vtabundles_xcmpl/build_systimed && make -j2 vtaDeiTBundle)
(cd vtabundles_xcmpl/build_sysprof && make -j2 vtaDeiTBundle)

# 측정 (vtabundles_xcmpl/)
sudo hw/script/run_prof.sh -s _systimed DeiTTest          # 1코어, 문장별 시간
sudo hw/script/run_prof.sh -s _systimed -t 4 DeiTTest     # 4코어
sudo hw/script/run_prof.sh -s _sysprof -t 4 DeiTTest      # EVTA 호출별 시간과 GOPS

# 검증용 환경변수 (sudo /bin/sh -c "X=1 hw/script/run_prof.sh ..." 형태로)
EVTA_MATMUL_CHECK=1        # attention matmul을 CPU 정수 결과와 비교
EVTA_DUMP_CONV=<dir>       # conv 출력 dump
EVTA_SCHED='<shape>:<vt>,<th>,<tw>;...'   # schedule 바꿔 끼우기 (~/JO/deit_tmp/schedsearch.sh)
EVTA_CONV_BURST=0          # §7.29 이전 DMA
EVTA_MEMEXP=<mask>         # DRAM 전송 빼기 실험 (결과는 틀어짐)
EVTA_REPLAY_LOG=2 / EVTA_REPLAY_DUMP=<dir>   # run별 GEMM / DRAM byte, 명령어 dump
```

VTASave 옵션은 모두 기본 켜짐이고, 끄면 그 단계 이전과 같은 코드가 나온다: `-vta-matmul-conv`, `-vta-fold-matmul-bias`, `-vta-evta-matmul`, `-vta-lut-elementwise`, `-vta-fuse-layernorm`, `-vta-matmul-heads`, `-vta-attn-keep-layout`, `-vta-cpu-approx`.

- GELU / LayerNorm / softmax를 EVTA ALU로 내는 컴파일러·vtalib 경로(비트스트림 `_alux`에서만 켜짐, 없으면 지금 CPU 경로): `evta_isa_ext.md` §8.10.

## 8. 32 × 32 GEMM 2b (2026-12-07 ~ 08)

**무엇을 만들었나.**
- 32 × 16 GEMM(K2: 입력 채널 32개를 한 step에)에 출력 블록 짝(O2: 필터 32개를 한 step에)을 더해, 한 step이 32 × 32 = 1,024 MAC이다(GEMM 클럭 기준; 밖 클럭 기준으로 세면 2,048).
- 배열을 4개로 늘리지 않고, K2의 16 × 16 배열 둘에서 DSP 하나에 weight 둘(커널 k와 k + 1)을 넣는다(DSP 패킹, 2b). DSP는 K2 판과 같은 512개다. 배열 4개(2a)는 이 보드의 고장 난 row Y219 아래에 DSP가 모자라 배치되지 않았다.
- acc / out을 두 반쪽(주소 bit 11)으로 나눠, 커널 k는 아래 반쪽, k + 1은 위 반쪽에 쓴다. 결과 행을 바꿔 넣는 mux가 없다.
- DSP 하나에 weight 둘을 19 bit 간격으로 넣으므로 weight −128은 쓸 수 없다. load DMA가 weight를 SRAM에 쓸 때 −128을 −127로 바꾼다(하드웨어, 비용 0). bitstream 이름은 `_o2pkh`다.

**어떻게 왔나 (2026-12-07 ~ 08).**
1. RTL(`sa_ctrl`, `gemm_sa`, `sa_array_pk`, `gemm_2clka`, BD)과 vtalib(`VTAUopPushO2`, `conv_kernel` O2 배치)을 만들고 RTL / 시뮬레이터 시험으로 확인했다.
2. 첫 빌드들은 403 / 580 MHz를 못 맞춰 클럭을 낮춘 시험판(348 / 501, 364 / 523)으로 보드에 올렸다.
3. 보드에서 찾은 것:
   - replay가 다른 conv의 기록을 쓸 때 weight clip을 건너뛰어 한 채널이 틀렸다(소프트웨어 clip 시절). 이것이 하드웨어 clip으로 가는 이유가 됐다.
   - vtalib O2 첫 판이 오히려 느렸다(MobileNetV2 +6 %). bias 재사용이 꺼졌고, 짝수 / 홀수 커널을 stride 2로 읽어 LOAD / STORE가 작은 행으로 쪼개졌고, 홀수 커널 수에서 GEMM이 둘이었다. 짝을 (f, f + nP)로 바꾸고, 반쪽마다 bias를 재사용하고, 커널 수를 짝수로 맞췄다.
   - 580 MHz용 RTL 고침 중 tready 레지스터 첫 판이 GEMM cycle을 24 % 늘렸다. RTL 시뮬레이션 cycle 비교로 찾아 고쳤다.
4. 마지막 빌드(t8)가 배선 뒤 phys_opt 한 번으로 K2와 같은 403.07 / 579.41 MHz에서 맞았다. 지금 single 기본(`SYS_BIN`)이다.
- 자세한 기록: [evta_gemm_2clk.md](evta_gemm_2clk.md) §10.9–10.10, 코드 리뷰 [evta_gemm_2clk_code_review.md](evta_gemm_2clk_code_review.md) §12.

**검증.** 7개 모델 conv dump 1,267개가 K2 판에서 weight만 −127로 자른 것(`EVTA_WCLIP=1`)과 byte까지 같다. DeiT는 −128 weight가 있어 출력이 조금 바뀐다. ImageNetV2 10,000장 top-1은 60.50 → 60.53 %로 흔들림 수준이다. 실행 때 만드는 attention matmul의 weight도 load DMA가 자르므로, 소프트웨어 clip(`wclipBuf`, 장마다 약 0.9–3.4 ms)이 없어졌다.

| 판 | ALU 확장<br>3단계 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | 1장<br>ms | fps | GOPS | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|
| `_alux3_dma2` | 있음 | 256 | 400 / 400 | **33.43** | **29.9** | **65.3** | 62.41 → 60.50<br>(−1.91) |
| K2 bn(32 × 16) | 없음 | 1,024 | 403.1 / 579.4 | 71.45 | 14.0 | 30.5 | 같음 |
| 2b, O2 끔 | 없음 | 1,024 | 403.1 / 579.4 | 71.41 | 14.0 | 30.6 | 60.50 → 60.53<br>(10,000장) |
| 2b, O2 켬<br>(single 기본) | 없음 | 2,048 | 403.1 / 579.4 | 70.41 | 14.2 | 31.0 | 60.50 → 60.53<br>(10,000장) |

- 1장 ms: OMP 1, `run_prof.sh -n 25`(× 4). K2 / 2b 세 줄은 번갈아 2번 평균(2026-12-08), `_alux3_dma2`는 12-04. GOPS = 2.182 GOP × fps.
- **2b는 K2보다 1.5 % 빠를 뿐이다.** DeiT는 GEMM이 시간의 작은 몫이다. 이 판들에는 ALU 확장 3단계가 없어 layer norm / softmax / GELU가 CPU에서 돈다. 그래서 GEMM을 4배로 키운 2b도 ALU 확장이 있는 16 × 16 판(`_alux3_dma2`)의 2.1배 걸린다.
- **다음:** 2b 판에 ALU 확장 3단계를 다시 넣는다. single은 LUT 여유가 있다(2b 판 LUT 64.4k / 274k). 다만 ALU 확장이 들어간 HLS compute가 403 MHz를 지킬지는 빌드해 봐야 안다.

## 9. 결과

**DeiT-tiny의 세 결과(2026-12-07 / 08).**
- **모델:** Transformer인 DeiT-tiny를 EVTA에서 돌게 만들었다. Linear, attention matmul, layer norm, softmax, GELU, residual add가 EVTA로 간다(ALU 확장 3단계 판). CPU float 3.77 s의 **113배** 빠르고, top-1은 float 62.41 → int8 60.50 %(−1.91 %p)다.
- **속도:** EVTA 1개 **65.3 GOPS**(`_alux3_dma2`), EVTA 4개 **104.5 GOPS**(g2b)다.
- **fps:** EVTA 1개 **29.9 fps**(33.43 ms), EVTA 4개 **47.9 fps**다.
- **ALU 확장이 GEMM 크기보다 중요하다.** GEMM을 2배 클럭, 32 × 16, 32 × 32로 키운 판들은 ALU 확장 3단계를 빼고 만들어(LUT / 클럭) layer norm과 softmax가 CPU로 간다. 그래서 GEMM이 2–4배 빨라져도 DeiT는 71.5–75.5 ms로 `_alux3_dma2`의 2.1–2.3배 걸린다. 두 판의 출력은 같다(conv dump 같음, 2b만 weight −127 제한으로 조금 다름).

| 구성 | ALU 확장<br>3단계 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | 1장<br>ms | fps | GOPS | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|
| (시작) EVTA 1개, 대부분 CPU float | – | 256 | 380 / 380 | 3,770 | 0.3 | 0.6 | – |
| **EVTA 1개 `_alux3_dma2`**<br>(RTL DMA) | 있음 | 256 | 400 / 400 | **33.43** | **29.9** | **65.3** | 62.41 → 60.50<br>(−1.91) |
| EVTA 1개 B `_2clka9`<br>(GEMM 2배 클럭) | 없음 | 512 | 403.1 / 579.4 | 75.47 | 13.3 | 28.9 | 같음 |
| EVTA 1개 K2 bn<br>(32 × 16, single `SYS_BIN`) | 없음 | 1,024 | 403.1 / 579.4 | 71.51 | 14.0 | 30.5 | 같음 |
| EVTA 1개 2b<br>(32 × 32, DSP 패킹, 하드웨어 clip) | 없음 | 2,048 | 403.1 / 579.4 | 70.41 | 14.2 | 31.0 | 60.50 → 60.53<br>(10,000장, weight −127) |
| EVTA 4개 `_amul_dw` (11-26) | 없음 | 4 × 256 | 400 / 400 | 90.45 | 44.2 | 96.4 | 같음 |
| **EVTA 4개 g2b**<br>(두 클럭, multi4 `SYS_BIN`) | 없음 | 4 × 512 | 360.0 / 495.0 | 83.51 | **47.9** | **104.5** | 같음 |

- **열:** 클럭당 MAC = 밖(데이터) 클럭 한 번의 곱셈-덧셈 수. GEMM이 자기 클럭에서 도는 판은 GEMM 클럭을 밖의 2배로 보고 GEMM 배열 MAC × 2로 적었다(실제 비 1.44 / 1.38). 클럭 열은 밖(EVTA) / GEMM 클럭이다(GEMM이 따로 없는 판은 같은 값, DPU는 데이터 / DSP 클럭). EVTA 4개 줄의 1장 ms는 copy 하나의 시간(4 × 1000 / fps)이다. GOPS = 2.182 GOP × fps.
- **top-1:** ImageNetV2 10,000장. "같음"은 출력 byte가 `_alux3` 판과 같아 60.50 %다.
- **측정:** OMP 1, `run_prof.sh -n 25`. `_alux3_dma2` 12-04, B / K2 12-07, 2b 12-08(그 판의 weight clip 비용은 `cmd_queue.h` `wclip_done`으로 고치는 중, [evta_gemm_2clk.md](evta_gemm_2clk.md) §10.10), EVTA 4개 `m4perf.sh` 12-07(세 판 번갈아 2번). 원자료: [evta_perf_latest.md](evta_perf_latest.md) §0, [evta_gemm_2clk.md](evta_gemm_2clk.md) §10.7–10.10.
- **EVTA 4개:** multi4 판에는 처음부터 ALU 확장 2 / 3단계가 없다(EVTA 4개에 넣으면 LUT가 모자람, §6.5). 그래서 4개 합(47.9 fps)이 `_alux3` EVTA 1개(29.9 fps)의 1.6배뿐이다.
- **AMD DPU:** ZCU102 DPU 표에는 Transformer 값이 없어 견주지 못한다(§0).
- **다음:** single K2 판에 ALU 확장 3단계를 다시 넣으면 GEMM(K2)과 ALU(`_alux3`)의 이득을 함께 얻는다. single은 LUT 여유가 있지만(K2 판 53.5k / 274k), 그 판이 403 / 580 MHz를 지킬지는 빌드해 봐야 안다.

