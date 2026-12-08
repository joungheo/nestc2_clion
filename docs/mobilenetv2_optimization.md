# MobileNetV2 throughput 최적화

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

ZCU102 위 EVTA와 NEST-C로 MobileNetV2 1장을 줄인 과정이다. 처음에는 1,048 ms에 분류도 틀렸다(293). 소프트웨어로 **18.7 ms**(1코어)가 됐고, 그 뒤 하드웨어 확장으로 **12.1 ms**(EVTA 1개, 82.6 fps), EVTA 4개 **282.6 fps**가 됐다([evta_perf_latest.md](evta_perf_latest.md) §2).
2026-12-08에는 GEMM을 하드웨어로 키워(RTL DMA, GEMM 2배 클럭, 32 × 16 GEMM, 32 × 32 GEMM 2b) EVTA 1개 **7.25 ms**(137.9 fps), MobileNetV2Tf EVTA 4개 **356.8 fps**(DPU S의 132 %)다(§0, 아래 표, [mobilenetv2_evta_paper.md](mobilenetv2_evta_paper.md) §8). 단계마다 왜 바꿨는지, 어떻게 바꿨는지, 얼마나 줄었는지, 어떻게 검증했는지를 적었다. **정확도는 단계마다 유지했다**(아래 표의 top-1 열).

- **자세한 기록:** `docs/evta_runtime_compare.md` §7.20, §7.21, §7.29
- **그 뒤의 하드웨어 확장과 기능별 기여도(같은 날 번갈아 잼):** [mobilenetv2_evta_paper.md](mobilenetv2_evta_paper.md). DPU와 같은 float 모델(TF-slim `MobileNetV2TfTest`)로 잰다.
- **Resnet18 과정:** `docs/resnet18_optimization.md`. MobileNetV2는 Resnet18에서 만든 기능에 더해, depthwise conv와 per-channel 양자화를 처음 다뤘다.

## 목표와 지금 결과

**우리 목표는 세 가지다:**
1. **모델 1개 개발:** MobileNetV2(이 문서)와 Resnet18([resnet18_optimization.md](resnet18_optimization.md)) 2개를 최적화해 개발했다. Resnet50, VGG16, DeiT-tiny 등 다른 모델도 어느 정도 최적화했다([evta_perf_latest.md](evta_perf_latest.md), [resnet50_optimization.md](resnet50_optimization.md), [vgg16_optimization.md](vgg16_optimization.md), [deit_optimization.md](deit_optimization.md)).
2. **600 GOPS 달성:** Resnet18 EVTA 4개 642 GOPS, busy union으로 610.4 GOPS([resnet18_optimization.md](resnet18_optimization.md)).
3. **같은 ZCU102의 AMD DPU보다 5 % 더 좋게:** MobileNetV2 EVTA 4개 291.4 fps, DPU S의 108 %(11-27), 지금 multi4 g2b 판으로 **356.8 fps, 132 %**(아래 표). MobileNetV2는 이 목표의 모델이다.

**정확도는 float와 DPU에 비해 조금만 떨어지고(int8 top-1은 DPU보다 높다), 처리량(fps / GOPS)은 DPU S보다 높다.**

| 구성 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | 가동률<br>% | 1장 시간<br>ms | fps | GOPS | top-1 %<br>float → int8 | DPU S<br>대비 % |
|---|---|---|---|---|---|---|---|---|---|
| AMD DPU S<br>B4096 1개, 1 thread | 2,048 | 281 / 562 | 1,151 | 15 | 3.70 | 270.0 | 178 | 70.13 →<br>67.67 | 100 |
| **EVTA ×4**<br>`MultiEVTAMobileNetV2TfTest`<br>`_amul_dw`, int8 입력 | **1,024** | 400 / 400 | 819.2 | **23** | 13.73 | **291.4** | **192** | 71.80 →<br>**68.43** | **108** |
| EVTA ×4<br>같은 bundle, float 입력을<br>매번 quantize | 1,024 | 400 / 400 | 819.2 | 23 | 14.26 | 280.6 | 185 | 같음 | 104 |
| EVTA ×1<br>`MobileNetV2TfTest`<br>`_alux3_dw` | 256 | 387.5 / 387.5 | 198.4 | **28.5** | 11.62 | 86.0 | 56.6 | 같음 | 32 |
| **EVTA ×4 g2b**<br>`MultiEVTAMobileNetV2TfTest`<br>g2b `_2clka9_dma2 bn`, int8 입력 | **2,048** | 360.0 / 495.0 | 1,013.8 | 23 | 11.21 | **356.8** | **235** | 같음 | **132** |
| **EVTA ×1 K2**<br>`MobileNetV2TfTest`<br>K2 bn(32 × 16) | 1,024 | 403.1 / 579.4 | 593.3 | 15 | **7.37** | **135.7** | **89.3** | 같음 | 50 |
| **EVTA ×1 2b**<br>`MobileNetV2TfTest`<br>2b(32 × 32, O2 + DSP 패킹) | 2,048 | 403.1 / 579.4 | 1,186.6 | 8 | **7.27** | **137.6** | **90.5** | 68.87 →<br>68.91<br>(val 10,000장) | 51 |

- **구성:** DPU S 값은 Vitis AI 3.0 Model Zoo `tf_mobilenetv2_1.0_imagenet_224_224_602M`(ZCU102)이다. 11-27의 EVTA 세 줄은 같은 때 번갈아 잰 값이다([mobilenetv2_evta_paper.md](mobilenetv2_evta_paper.md) §5.4).
- **클럭당 MAC은 밖(데이터) 클럭 한 번의 값이다.** DPU의 2,048(= B4096의 4,096 op / 2)이 데이터 클럭 281 MHz 기준이므로 우리도 밖(EVTA) 클럭 기준으로 센다. GEMM이 자기 클럭에서 도는 판(12-07 줄들)은 GEMM 클럭을 밖의 2배로 보고 GEMM 배열의 MAC × 2로 적었다: g2b 256 × 2 × 4 = 2,048, K2 512 × 2 = 1,024, 2b 1,024 × 2 = 2,048. 실제 비는 2가 아니다(K2 579.4 / 403.1 = 1.44, 2b 1.44, g2b 1.38). 그래서 **peak는 실제 GEMM 클럭으로 계산했다**(2 × GEMM 배열 MAC × GEMM 클럭; 2배로 치면 K2 825.5, 2b 1,490.7, g2b 1,474.6 GOPS).
- **g2b / K2 / 2b 줄:** 클럭은 밖 / GEMM. EVTA ×4는 `m4perf.sh`(세 판 번갈아 2번, 1장 시간 = copy 하나의 시간 4 × 1000 / fps), EVTA ×1은 `run_prof.sh`(float 입력, 두 판 번갈아 2번)다([mobilenetv2_evta_paper.md](mobilenetv2_evta_paper.md) §8). K2 / g2b는 출력 byte가 11-27과 같아 top-1이 같다. 2b는 weight −128을 −127로 바꿔 출력이 달라, val 앞 10,000장으로 쟀다(같은 10,000장에서 K2 판 68.87 %). 2b는 K2와 같은 403 / 580 MHz에서 O2가 7.43 → 7.27 ms(−2.2 %)를 줄여 K2보다 1.6 % 빠르다([evta_gemm_2clk.md](evta_gemm_2clk.md) §10.10; vtalib O2 배치를 고치기 전에는 O2가 6 % 손해였다). multi4에는 32 × 16 GEMM이 DSP가 모자라 들어가지 않아 EVTA ×4 줄은 16 × 16 두 클럭 판이다.
- **열:** 클럭당 MAC = 클럭마다 하는 곱셈-덧셈 수(op로는 × 2). 1장 시간 = 한 장을 넣고 결과가 나올 때까지의 시간. GOPS = 0.658 GOP × fps. top-1 = ImageNet val 50,000장.
- **float 대비 손실:** DPU −2.46 %p, 우리 −3.37 %p. 이 문서의 모델(TFLite QAT)을 ImageNet val로 잰 `MobileNetV2ValTest`는 70.91 → 69.24 %(−1.67 %p)다.
- **클럭당 MAC(DPU와 같은 기준):** B4096은 데이터 클럭(281 MHz)마다 2,048 MAC이다. 안에서는 DSP가 데이터 클럭의 정확히 2배(562 MHz)로 돌고 DSP 하나가 int8 곱 2개를 한다(PG338, WP486). 우리 GEMM을 2배 클럭으로 돌리는 것(2clk / 2clka)과 같은 구조다.
  - 2,048 / 256 = **8배**(11-27 EVTA 1개 대비)는 DSP 수(약 512 대 256) 2배 × packing 2배 × DSP 2배 클럭이다.
  - 2b single은 이 셋을 모두 갖춰 클럭당 2,048 MAC으로 DPU S와 같다. 남은 차이는 클럭(363.9 대 281 MHz는 우리가 높지만, GEMM 클럭 523.2 대 DSP 562 MHz는 낮다)이다.
  - EVTA 4개(11-27)는 1,024 MAC로 DPU S의 반이다. 클럭(400 / 281 MHz)까지 넣은 peak는 0.71배다.
- **정확도:** DPU와 같은 TF-slim float 모델에서 int8 top-1은 68.43 %로 DPU int8(67.67 %)보다 0.76 %p 높다. float 대비 손실은 DPU보다 0.9 %p 크다(float 값 자체가 우리 71.80 %, DPU 표 70.13 %로 다르다). QAT 모델은 손실이 −1.67 %p로 DPU보다 작다.
- **처리량:** peak는 DPU S의 0.71배인데 fps는 1.04–1.08배다(11-27). 곱셈기 가동률이 23 % 대 15 %로 높기 때문이다.
- **③ 5 %는 int8 입력 조건(108 %)에서 넘었다.** 4개 동시 값은 3번 사이에 ±3 % 흔들리고, float 입력 조건은 104 %라 여유는 작다([evta_perf_latest.md](evta_perf_latest.md) §2의 다른 측정은 281.5 fps, 104 %).
- **DPU T(B4096 3개, 764 fps)에는 아직 멀다**(38 %). [evta_gemm_scaling.md](evta_gemm_scaling.md) §5.3: GEMM을 키우고 3×3 depthwise 장치와 block 묶기가 함께 있어야 한다.
- 자세한 비교와 조건: [evta_dpu_compare.md](evta_dpu_compare.md) §1, [mobilenetv2_evta_paper.md](mobilenetv2_evta_paper.md) §5.4.

## 0. 한눈에

| 단계 | 1장 ms<br>1코어 | 1장 ms<br>4코어 | fps<br>1코어 | GOPS<br>1코어 | top-1 %<br>ImageNetV2 | 분류<br>(확률) | 바꾼 곳 | § |
|---|---|---|---|---|---|---|---|---|
| 처음 | 1,048.0 |  | 1.0 | 0.6 | – | **293**<br>(0.25) 오답 | – | §7.20 |
| ① depthwise per-channel 양자화<br>+ NEON `cw_convolution` | 488.4 |  | 2.0 | 1.3 | – | 282<br>(0.906) | 양자화<br>VTASave, vtalib | §7.20 ① |
| ② 24채널 → 32채널<br>(`-vta-pad-channels`) | 234.2 |  | 4.3 | 2.8 | – | 282<br>(0.840) | 컴파일러<br>(VTA.cpp) | §7.20 ② |
| ③ EVTA shift 반올림<br>(`-vta-round-shift`) | 234.0 |  | 4.3 | 2.8 | – | 282<br>(0.939) | 컴파일러 | §7.20 ③ |
| ④ conv0 비대칭 pad를<br>pack으로 | 84.2 | 44.4 | 11.9 | 7.8 | 56.19 | 282<br>(0.944) | 컴파일러<br>두 vtalib | §7.20 ④ |
| ⑤ depthwise가 EVTA layout을<br>직접 읽고 씀 + kernel 개선 | 55.5 |  | 18.0 | 12 | 56.19 | 282<br>(0.944) | 컴파일러<br>vtalib | §7.20 ⑤ |
| ⑥ logits(1×1 conv)를<br>EVTA fc로 | 49.8 |  | 20.1 | 13 | 56.19 | 같음 | 컴파일러 | §7.20 ⑥ |
| ⑦ MobileNetV2 모양의<br>schedule | 43.2 | 22.5 | 23.1 | 15 | 56.19 | 같음 | schedule | §7.20 ⑦ |
| ⑧ depthwise를 EVTA로<br>(대각 weight GEMM) | 28.6 | 24.7 | 35.0 | 23 | 56.19 | 282<br>(0.944157) | 컴파일러<br>vtalib-systolic | §7.21 |
| (DeiT 작업의 vtalib NEON<br>elemadd 등이 함께 적용) | 24.3 |  | 41.2 | 27 | 56.19 | 같음 | vtalib CPU | §7.23 |
| ⑨ conv DMA 묶기<br>(`EVTA_CONV_BURST`) | 24.30 →<br>**18.74** | **18.27** | 53.4 | 35 | 56.19 | 같음 | vtalib | §7.29 |
| conv0 bias 반올림 버그 고침<br>+ calibration 그림 200장 | 14.45 →<br>14.44 |  | 69.2 | 46 | **56.27** | 282 | 컴파일러<br>profile | `evta_accuracy.md`<br>§6 |
| 하드웨어 확장: ALU 확장 3단계,<br>depthwise 창 장치 등 | **12.10** |  | **82.6** | **54** | 56.27 | 282 | 하드웨어<br>컴파일러, vtalib | `evta_perf_latest.md`<br>§2 |
| RTL load / store DMA<br>`_alux3_dma2` 400 MHz | 12.24 |  | 81.7 | 54 | 56.27 | 282 | 하드웨어 | `evta_perf_latest.md`<br>§0 |
| GEMM을 2배 클럭에, 비동기 다리<br>B 403 / 580 MHz | 8.80 |  | 113.6 | 75 | 56.27 | 282 | 하드웨어 | `evta_gemm_2clk.md`<br>§10.1 |
| 32 × 16 GEMM(K2 bn)<br>403 / 580 MHz | 8.36 →<br>**7.39** |  | **135.3** | **89** | 56.27 | 282 | 하드웨어<br>+ vtalib | `evta_gemm_2clk.md`<br>§10.8 |
| 32 × 32 GEMM 2b(O2 + DSP 패킹)<br>403 / 580 MHz | O2 끔 7.41 →<br>O2 켬 **7.25** |  | **137.9** | **91** | 56.08 | 282 | 하드웨어<br>+ vtalib | `evta_gemm_2clk.md`<br>§10.10 |

- **열:** 1코어 = OMP 1, 4코어 = `-t 4`. fps = 1000 / 1장 ms(1코어), GOPS = 0.658 GOP × fps(`run_prof.sh`가 찍는 연산량, `evta_perf_latest.md`와 같은 기준). top-1 = ImageNetV2 10,000장(float 58.71 %). § = `evta_runtime_compare.md`의 절.
- **bitstream:** ⑨까지 `..._sa_400mhz_rq.bin`, 정확도 고침 줄은 `_alux3`, 하드웨어 확장 줄은 `_alux3_dw`(387.5 MHz). 그 사이의 단계는 [mobilenetv2_evta_paper.md](mobilenetv2_evta_paper.md)에 기능별로 있다.

- **열:** ms = 1장 시간(1코어 = OMP 1, 4코어 = `-t 4`). fps = 1000 / ms(1코어), GOPS = 0.658 GOP × fps(`run_prof.sh`가 찍는 연산량, `evta_perf_latest.md`와 같은 기준). top-1 = ImageNetV2 10,000장(float 58.71 %). 바꾼 곳: Q 양자화, C 컴파일러, V vtalib, S schedule, P calibration profile, H 하드웨어. § = `evta_runtime_compare.md`의 절; a = `evta_accuracy.md` §6, b = `evta_perf_latest.md` §2와 [mobilenetv2_evta_paper.md](mobilenetv2_evta_paper.md).
- **단계의 내용:** ① `-enable-channelwise-depthwise` + NEON `cw_convolution`, ② `-vta-pad-channels`, ③ `-vta-round-shift`, ⑤ kernel 개선 포함, ⑥ 1×1 conv를 EVTA fc로, ⑧ 대각 weight GEMM(vtalib-systolic), ⑨ `EVTA_CONV_BURST`(24.30 → 18.74 ms). 정확도 고침: conv0 bias 반올림 버그 고침 + calibration 그림 200장(14.45 → 14.44 ms, `_alux3` bitstream). 하드웨어 확장: ALU 확장 3단계, depthwise 창 장치(`_alux3_dw` 387.5 MHz) 등.

- 1코어 기준 1,048 → 18.7 ms(⑨)로 **56배**, 12.1 ms(하드웨어 확장)로 **87배**, 7.39 ms(32 × 16 GEMM, 12-07)로 **142배**, 7.25 ms(32 × 32 GEMM 2b, 12-08)로 **145배** 빨라졌다.
- 2b 줄: weight를 −127로 잘라 출력이 바뀌어 top-1을 다시 쟀다(56.27 → 56.08 %, 10,000장 흔들림 수준). 2026-12-08 403 / 580 MHz 판(하드웨어 clip)에서 K2(7.39)보다 1.9 % 빠르다. vtalib O2 배치(짝 (f, f + nP), bias 재사용, 짝수 nF)를 고친 뒤의 값이다.
- 마지막 네 줄(11-30 ~ 12-07)은 PC cross build 실행 파일(`_pcsys*`)로 쟀다. 그 앞 줄과 실행 파일 / bitstream이 달라 `_alux3_dma2`(창 장치 없음)가 12.10보다 조금 느리다. "8.36 →"은 같은 날 B 판(bias 재사용, schedule 포함)의 값이다. fps = 1000 / ms, GOPS = 0.658 GOP × fps(`run_prof.sh`가 찍는 연산량, `evta_perf_latest.md`와 같은 기준).
- **정확도(top-1 열):** ImageNetV2 10,000장, 보드에서 잼(`evta_accuracy.md` §3, §6). ①–③은 정확도를 위한 단계라 출력이 바뀌었고 그때는 그림 한 장의 확률만 봤다(–). ④부터 ⑨까지는 출력 byte가 같다(확률 0.944157 그대로, EVTA conv dump 같음, `EVTA_RES_CHECK` 0 differ). 그래서 정확도 고침 전에 그 bundle로 잰 56.19 %가 그 모든 줄의 값이다. 고친 뒤 56.27 %(float 대비 −2.44 %p)이고, 그 뒤 단계도 출력 byte가 같다.
- quantized Interpreter(같은 profile, depthwise per-channel)는 282(0.935)다. 지금 보드는 0.944157이다.
- "DeiT 작업의 NEON elemadd" 줄의 근거: ⑧(28.6 ms)과 ⑨의 burst 끔(24.3 ms) 사이에 번들은 같다. 바뀐 것은 vtalib뿐이고, CPU elemadd가 5.3 → 1.0 ms로 준 것이 차이의 대부분이다. DeiT 작업에서 vtalib elemadd / quantize에 넣은 offset 0 NEON 경로의 효과다. 그 시점에 따로 재지는 않았다.

## 1. 측정 조건

| 항목 | 내용 |
|---|---|
| 모델 | TFLite QAT `mobilenet_v2_1.0_224_quant`를 float ONNX로 바꾼 것(`tfl2onnx.py`, 1001 class, cat_285.png 정답 282) |
| 양자화 | int8 power-of-2, depthwise만 per-channel(`-enable-channelwise-depthwise`) |
| 번들 | `gen_mobilenetv2_bundle.sh` → `vta/bundles/MobileNetV2Test` → `hw/MobileNetV2Test` (모두 `vtabundles_xcmpl/` 아래) |
| 번들 옵션 | `-enable-channelwise-depthwise` `-vta-round-shift` `-vta-evta-depthwise` |
| 하드웨어 | ZCU102, single EVTA, systolic 400 MHz `..._sa_400mhz_rq.bin` |
| 측정 | `run_prof.sh -s _systimed -r`, OMP 1 또는 `-t 4`, 25장 중앙값 |

ONNX zoo의 MXNet `mobilenetv2-7`도 시험했다. power-of-two per-tensor로는 617이 나왔고, channelwise로 해야 281이 맞았다.

## 2. 출발점 (1,048 ms, 분류 293)

| 항목 | ms |
|---|---|
| CPU conv 합 | 1,018.9 |
| ↳ depthwise 17개 (CPU float / int8) | 603.6 |
| ↳ 24채널 1×1 conv 4개 (EVTA 조건 밖) | 260.5 |
| ↳ conv0 (TF SAME 비대칭 pad) | 149.2 |
| ↳ logits | 5.5 |
| EVTA conv 30개 | 13.4 |

- **EVTA가 거의 일하지 않았다.** depthwise conv(group = C)와 16의 배수가 아닌 채널(24), 비대칭 pad conv0이 모두 EVTA 조건 밖이었다.
- **분류도 틀렸다.**

## 3. 단계별로 뭘 바꿨나

### 3.1 ① 정확도: depthwise weight의 per-tensor scale (`lib/Quantization/Quantization.cpp` `-enable-channelwise-depthwise`)

**원인을 가른 방법:**
- 보드와 quantized Interpreter가 똑같이 293이었다. 번들은 quantizer가 만든 그대로 돌고 있었다는 뜻이다.
- onnxruntime에서 Glow 규칙(symmetric, scale은 2의 거듭제곱으로 올림)으로 fake-quantize해서 원인을 갈랐다.
  - depthwise weight만 양자화해도 293이 나왔다. pointwise만, 또는 activation만 양자화하면 282였다.
  - depthwise weight는 BN을 접은 뒤 한 filter 안에서 채널 최대값이 0.3–56으로 퍼진다. scale이 0.5 하나이면 작은 채널은 0–2단계밖에 남지 않는다.
  - depthwise만 채널별 scale(각 채널 scale도 2의 거듭제곱)로 두면 282(0.925)가 된다.

**바꾼 것:**
- 이 옵션은 group > 1 conv만 `ChannelwiseQuantizedConvolution`으로 바꾼다. EVTA로 가는 1×1 conv는 per-tensor 그대로다.
- VTASave `saveChannelwiseConvolutionInst`와 vtalib `cw_convolution`(CPU)이 이것을 처리한다.
  - VTASave가 compile time에 채널별 bias(acc scale)와 출력 배율 `matMulScale / outScale`을 계산한다.
  - 반올림은 Interpreter와 같이 `std::round(float(sum) * m)`이다.
  - depthwise 경로는 NEON으로 한 번에 16채널씩 처리한다.

**A53의 한계:**
- `cw_convolution`은 C와 상관없이 16채널당 약 290 ns(약 350 cycle)다. benchmark로 재현했다(g++로는 237 ns).
- A53 NEON은 128-bit 연산을 반 속도로 하고, int8 dot product가 없다(ARMv8.0). 탭 9개 × 8개에 마무리까지 연산이 약 100개다.

**한때 의심한 것:** "int8 지수 하한 −7"(`lib/Quantization/Base/Base.cpp`)은 원인이 아니었다. 그 파일은 `NESTC_WITH_NMP`일 때만 빌드되고, 이 보드는 Glow의 `Base.cpp`(하한 없음)를 쓴다.

**결과:** depthwise 603.6 → 43.2 ms, 1장 1,048 → 488.4 ms, 분류 293 → **282**(0.906)

### 3.2 ② 24채널을 32채널로 (`VTA.cpp` `padChannelsTo16`, `-vta-pad-channels`, 기본 켜짐)

- **왜:** 24채널 bottleneck의 1×1 conv 4개가 EVTA 조건(채널 16의 배수) 밖이라 CPU에서 260.5 ms였다.
- **어떻게:**
  - 채널 수가 16의 배수가 아닌 int8 activation을 16의 배수로 넓힌다. 조건은 만드는 쪽과 쓰는 쪽이 모두 group 1 conv(상수 filter, bias)이거나, 그런 activation끼리의 Add인 것이다.
  - 만드는 conv의 filter 행과 bias는 0으로, 쓰는 conv의 filter 열도 0으로 채운다. 그래서 늘어난 채널은 항상 0이고 Pad / Slice 노드가 없다.
- **검증:** 옮긴 conv(expanded_conv_2 expand, 32 → 144)의 출력을 numpy로 다시 계산했다. 잘라내는 shift로 계산하면 451,584개 중 0개가 다르고, 늘어난 lane은 모두 0이다.
- **확률이 0.906 → 0.840으로 내려간 이유:** 반올림이다. EVTA conv는 `acc >> shift`로 잘라내고, CPU conv와 Interpreter는 `std::round`로 반올림한다. project conv 출력은 scale이 1/4, 1/2로 거칠어서 −0.5 LSB 편향이 뒤 층으로 퍼진다(→ ③).
- **결과:** 260.5 ms가 EVTA +3.8 ms가 됐고, 1장 488.4 → 234.2 ms

### 3.3 ③ EVTA shift 반올림 (`VTASave.cpp` `convRoundHalf`, `-vta-round-shift`, 기본 꺼짐)

- **어떻게:** compile time에 bias에 2^(shift−1)을 더해 shift가 반올림하게 한다. 실행 비용은 없다.
- fuse된 conv(residual, pool)는 shift가 add나 pool 뒤에 있어서 제외한다.
- 켜면 다른 모델의 EVTA conv 출력도 모두 바뀐다. 그래서 기본은 꺼 두고 MobileNetV2Test(와 DeiTTest)에서만 켠다.
- **결과:** 시간은 같고(234.0 ms), 확률이 0.840 → **0.939**가 됐다.

### 3.4 ④ conv0 비대칭 pad를 pack으로 (`getConv0Pack`, 두 vtalib `padEnd`)

- **왜:** TF SAME stride 2의 pad는 위·왼쪽 0, 아래·오른쪽 1이다. conv0 pack(Resnet18 §3.12)은 대칭 pad만 받아서 conv0이 CPU 149.9 ms였다.
- **어떻게:** conv0 pack은 pad된 행을 직접 만든다. 그래서 위·왼쪽 pad만큼 offset을 두고, 아래·오른쪽 pad를 `padEnd`로 따로 받게 했다. 그 결과 113×112×32 → 32의 2×1 packed conv로 EVTA에서 돈다.
- **결과:** conv0 149.9 ms → EVTA 약 2.8 ms, 1장 234.0 → **84.2 ms**(`-t 4`는 44.4 ms, depthwise 43.0 → 11.7 ms)

### 3.5 ⑤ depthwise 앞뒤 transpose 없애기 + kernel 개선

- **왜:** depthwise는 CPU에서 NHWC로 돌았다. 그래서 EVTA conv 사이에 transpose 34개(8.6 ms)가 생겼다.
- **어떻게:**
  - `findPackedActivations`가 depthwise conv(C % 16 = 0)의 입력과 출력을 EVTA layout N{C/16}HW16으로 둘 수 있게 했다.
  - 입력과 출력의 layout은 따로 정해지고, `cw_convolution`이 두 layout을 모두 받는다(`inPacked`, `outPacked`). CPU가 쓴 packed 출력은 EVTA용으로 flush한다.
- **처음에는 오히려 느려졌다(43.0 → 50.3 ms).** pixel마다 16채널 block의 평면을 건너다녔기 때문이다. 이렇게 고쳤다.
  - 16채널 block을 바깥 루프로 옮겨 한 평면을 순서대로 읽게 했다.
  - 3×3이고 행이 모두 안쪽일 때는 weight 9개를 register에 두고, 안쪽 열을 두 pixel씩 처리한다(누산기 8개가 독립).
  - 보드 benchmark에서 스칼라 식과 bit-exact였다(NHWC와 packed, stride 1 / 2, pad 0 / 1, 7×7 – 112×112). packed 56×56×144가 280 → 136 ns / 16채널이 됐다.
- **검증:** EVTA conv dump 35개가 바꾸기 전과 같다.
- **결과:** transpose 34개 없어짐, depthwise 43.0 → 22.8 ms, 1장 84.2 → **55.5 ms**

### 3.6 ⑥ logits를 EVTA fc로 (`VTASave.cpp` `saveEvtaConvAsFc`)

- **왜:** 마지막 logits는 1×1 입력 위의 1×1 conv(1280 → 1001)인데, conv 경로로 가면 최소 tile 때문에 비효율이라 CPU 5.9 ms였다.
- **어떻게:** 1×1 입력 위의 1×1 conv(활성 없음, pad 0)를 EVTA fc(`fullyconnected_evta_packed`)로 보낸다. fc 저장 함수 본체를 `saveEvtaFcPacked`로 나눠, conv filter 순서 `[OUT][1][1][IN]`도 받게 했다.
- **검증:** `EVTA_RES_CHECK=1`로 1001개 중 0개가 다르다.
- **결과:** 5.9 → 0.29 ms, 1장 55.5 → **49.8 ms**

### 3.7 ⑦ MobileNetV2 모양의 schedule (`VTASchedules.h`)

- **어떻게:** 모양 20개(packed conv0 포함)의 schedule을 Resnet50과 같은 방법으로 찾았다(`EVTA_SCHED` 후보, conv별 `_systimed`).
- **발견:** 출력 채널 block 수가 홀수인 모양(16, 144채널)은 virtual thread 2가 **실행되지 않았다**(시간 0.01 ms). 그 둘은 vt 1의 큰 tile을 쓴다.
  - 이것은 뒤의 DeiT 작업에서 원인을 찾았다. 블록 묶음 수가 0이 되어 계산 없이 끝나던 결함이다. 이제 두 vtalib이 vt 1로 낮춘다(`deit_optimization.md` §3.7).
- **검증:** 기본 schedule과 비교한 dump 35개가 같다.
- **가장 크게 준 것:** conv0 2.76 → 1.55 ms, 56×56 1×1 project 0.75–1.06 → 0.29–0.42 ms
- **결과:** EVTA conv 20.0 → 13.4 ms(45.8 GOPS), 1장 49.8 → **43.2 ms**, `-t 4` **22.5 ms**

### 3.8 ⑧ depthwise를 EVTA로 (§7.21, `-vta-evta-depthwise`, 기본 켜짐; vtalib-systolic `dw_convolution_evta`)

**방법 (ISA·비트스트림 변경 없음):**
- EVTA layout N{C/16}HW16에서 16채널 block 하나는 H×W×16 평면이다. 그래서 depthwise는 block마다 16 → 16 conv다.
- weight는 tap마다 대각 행렬 diag(w[c][ky][kx])다. wgt entry 1개, block당 KH×KW개이고, VTASave가 컴파일 때 쓴다.
- vtalib-systolic `conv_kernel`에 depthwise 모드(`ConvDw`)를 넣었다.
  - 입력 block 루프 대신, 출력 block마다 자기 입력 block의 tile을 thread의 inp 절반에 LOAD한다(`gemmop_mxn` `in_kernel_factor_`).
  - tap 9개를 GEMM이 acc에 누적한다.
  - tiling, replay, dump는 일반 conv와 같다.
- **채널별 scale(모두 2의 거듭제곱, shift 1–10)은 채널별 shift로 한다.** shift(int32, block당 acc entry 1개)를 bias entry 뒤에 LOAD하고, ALU SHR을 vector operand로 한다(dst = tile, src = block의 shift entry, II = 2). relu6 clip은 그 SHR의 requantize(rq shift 0)나 ALU MAX / MIN으로 한다.
- **반올림:** round half up(bias에 2^(shift−1))이다. `cw_convolution`(std::round)과는 음수 .5에서만 다르다.
- **조건:** 입력·출력이 EVTA layout, N = 1, pad 위 = 왼쪽(TF SAME stride 2 됨), dilation 1, 모든 배율이 2^−k. 아니면 `cw_convolution`으로 간다.
- **HLS vtalib:** `vta/vtalib`(HLS GEMM)에는 depthwise 모드가 없다. 그래서 같은 이름의 함수가 같은 산술을 CPU로 한다(link 호환).
- **schedule:** `VTASchedules.h`에 filterN 0으로 넣고, `EVTA_SCHED`도 KN 0으로 받는다. 블록 수가 홀수면 vt 1이다.

**확인:** `EVTA_RES_CHECK=1`이 같은 산술의 CPU 루프와 비교한다. depthwise 17개 모두 0개 다름이고, 분류는 282(0.944157)로 그대로다. schedule을 바꾼 뒤에도 dump가 기본 schedule과 같다.

| | 1장 ms 1코어 | 그중 depthwise ms | 1장 ms 4코어 |
|---|---|---|---|
| CPU depthwise (⑦) | 43.2 | 22.8 | 22.5 |
| EVTA depthwise, 기본 schedule 1 / 8×8 | 39.8 | 19.6 | |
| EVTA depthwise, schedule 탐색 후 | **28.6** | 8.4 | 24.7 |

- OMP 1에서 34 % 줄었다.
- **OMP 4에서는 손해였다.** 4코어 NEON depthwise(약 6 ms)보다 느렸다.
- **기본값을 켬으로 둔 이유:** 채널별 scale depthwise에만 걸리고(Resnet18 / 50, VGG16 번들은 byte 단위로 같음), OMP 4의 손해(22.5 → 24.7 ms)가 OMP 1의 이득(43.2 → 28.6 ms)보다 작다.
- **EVTA 효율은 약 2.4 GOPS였다.** GEMM만 보면(1/16 활용) 14.4만 pixel-block × 9 cycle ≈ 3.2 ms인데, block마다 행 하나가 112–896 B인 작은 DMA(입력 행, 출력 행, bias, shift)가 많았다. → ⑨

### 3.9 ⑨ conv DMA 묶기 (§7.29, vtalib-systolic `EVTA_CONV_BURST`)

- **왜:** ⑧의 결론대로 작은 DMA가 많았다. 일반 1×1 conv에서도 weight가 256 byte 행으로 나뉘어 있었다.
- **어떻게:**
  - 연속인 LOAD / STORE 행을 한 행으로 합친다. depthwise의 평면 tile도 해당된다.
  - 1×1 conv는 스레드의 weight를 한 번에 LOAD한다.
  - 폭 전체 tile은 출력 블록 전부를 STORE 하나로 보낸다.
  - 자세한 내용은 `resnet50_optimization.md` §3.6에 있다.
- **검증:** `EVTA_DUMP_CONV` 5,200개(depthwise 포함, 여러 run)가 burst 0 / 1에서 byte 단위로 같다. 분류는 282(0.944157)다.

| 1코어 (ms) | burst 0 | burst 1 |
|---|---|---|
| `convolution_wo_tr` (EVTA conv) | 13.29 | **8.83** |
| `dw_convolution_evta` + 기타 | 8.71 | 7.62 |
| 추론 | 24.30 | **18.74** |
| 추론 4코어 | | **18.27** |

**4코어의 손해가 사라졌다.** depthwise가 EVTA에서 7.3 ms라, 4코어 NEON(약 6 ms)과 거의 같아졌다.

## 4. 소프트웨어 단계 끝(⑨)의 시간 분해 (single)

| 항목 | ms 1코어 | ms 4코어 | 어디서 |
|---|---|---|---|
| `convolution_wo_tr` (1×1 / 3×3 / conv0) | 8.82 | 8.37 | EVTA |
| `dw_convolution_evta` (depthwise 17개) | 7.34 | 7.33 | EVTA |
| elemadd (residual 10개) | 1.03 | 1.04 | CPU |
| avgpool | 0.59 | 0.58 | CPU |
| VTABufferInvalidate | 0.48 | 0.48 | CPU |
| logits fc | 0.29 | 0.29 | EVTA |
| 추론 | 18.74 | 18.27 | |

연산량은 0.658 GOP(`run_prof.sh`)이고, 1장 18.7 ms는 35 GOPS(피크 204.8 GOPS의 17 %)다. 같은 ZCU102의 DPU S는 3.70 ms(270 fps, 178 GOPS, 피크 대비 15 %)다. 하드웨어 확장 뒤 지금은 EVTA 1개 12.1 ms(54 GOPS), EVTA 4개 282.6 fps(186 GOPS)로 DPU S를 넘는다(위 "목표와 지금 결과").

## 5. 다음 후보

| 후보 | 내용 | 예상 (ms) | 고칠 곳 |
|---|---|---|---|
| depthwise 여러 block을<br>한 LOAD로 | 평면이 연속이라 pad만 해결하면 된다.<br>출력 STORE도 같이. 7×7 층은 tile = 이미지 | depthwise 7.3 중<br>일부 | vtalib |
| depthwise 하드웨어 | 대각 GEMM은 GEMM 효율 1/16.<br>채널별 MAC(depthwise 모드)이나 ALU MAC | depthwise 수 ms →<br>1 안팎 | ISA 개정<br>(`deit_optimization.md` §6.2 H1,<br>`unified_runtime_plan.md` §4.3 2단계) |
| residual add를 EVTA로 | MobileNetV2의 residual은 project conv(relu 없음) + add라<br>지금 fusion 조건(relu 붙은 add) 밖이다.<br>반올림 차이를 확인하고 relu 없는 경우도 합친다 | elemadd −1 | 컴파일러<br>vtalib |
| avgpool을 EVTA로 | 7×7 평균은 ÷49라 MUL이나 표가 필요하다 | −0.6 | ISA 개정 |
| burst 뒤 schedule<br>다시 찾기 | DMA 모양이 바뀌었다 | 미측정 | `EVTA_SCHED` |
| `-vta-round-shift`<br>기본값 | 다른 모델의 정확도와 시간을 재고 정하기로 했다 | – | 결정 필요 |

- ⑨ 뒤에 쓴 후보다. 그 뒤 depthwise 창 장치(`evta_dw_unit.md`), relu 없는 residual fusion(`-vta-fuse-residual-norelu`), EVTA avgpool(`-vta-evta-avgpool`)이 들어갔다([mobilenetv2_evta_paper.md](mobilenetv2_evta_paper.md)).

## 6. 재현

끄는 방법은 세 종류다. `-vta-*`는 번들 생성(`model-compiler`) 옵션이라 번들을 다시 만들어야 하고, `EVTA_*`는 실행할 때 주는 환경변수(`sudo /bin/sh -c "EVTA_X=0 hw/script/run_prof.sh ..."`), 하드웨어 단계는 `BIN=<비트스트림>`이다. 자세한 절차와 vtalib마다 읽는 변수의 차이는 `resnet18_optimization.md` §9.2–§9.5에 있다.

```bash
vtabundles_xcmpl/gen_mobilenetv2_bundle.sh          # 번들 생성 (보드, Debug2_remote model-compiler)
python3 vtabundles_xcmpl/collect_hw_bundles.py MobileNetV2Test
cd vtabundles_xcmpl
sudo hw/script/run_prof.sh -s _systimed -r MobileNetV2Test
sudo hw/script/run_prof.sh -s _systimed -r -t 4 MobileNetV2Test
```

| 단계 | 끄는 방법 |
|---|---|
| depthwise per-channel | `-enable-channelwise-depthwise` 빼기 (분류가 293으로 틀림) |
| 채널 넓히기 | `-vta-pad-channels=false` |
| 반올림 | `-vta-round-shift` 빼기 |
| depthwise EVTA | `-vta-evta-depthwise=0` |
| logits EVTA fc | `-vta-evta-fc=false` |
| DMA 묶기 | 실행할 때 `EVTA_CONV_BURST=0` |

## 7. 32 × 32 GEMM 2b (2026-12-07 ~ 08)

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

**검증.** 7개 모델 conv dump 1,267개가 K2 판에서 weight만 −127로 자른 것(`EVTA_WCLIP=1`)과 byte까지 같다. MobileNetV2 둘은 −128 weight가 있어 출력이 조금 바뀐다. 10,000장 top-1은 QAT 56.27 → 56.08 %(ImageNetV2), TF-slim 68.87 → 68.91 %(ImageNet val 앞 10,000장)로 흔들림 수준이다.
- **MobileNetV2에서 O2가 처음에 느렸던 이유**(364 / 523 판, `EVTA_REPLAY_LOG=2`로 run마다 잼): O2를 켜면 EVTA run 합이 5.52 → 5.77 ms로 늘었다. GEMM 반복은 12 %만 줄었는데(depthwise는 O2를 쓰지 않음) 명령이 7,824 → 9,316개(+19 %)로 늘었다. 느려진 run은 모두 ALU를 쓰지 않는 1 × 1 conv였다.
  - 가장 큰 run은 bias LOAD 2 → 224개, GEMM과 bias reset GEMM 112 → 224개였다(bias 재사용이 꺼지고, 홀수 커널 수라 GEMM이 둘).
  - 고친 뒤: run 합 5.33 ms, 명령 8,998개로 O2가 이득이 됐다.

| 판 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | QAT 1장<br>ms | TF-slim 1장<br>ms | TF-slim<br>fps | TF-slim<br>GOPS | 가동률<br>% |
|---|---|---|---|---|---|---|---|---|
| K2 bn(32 × 16) | 1,024 | 403.1 / 579.4 | 593.3 | 7.39 | 7.39 | 135.3 | 89.0 | 15 |
| 2b, O2 끔 | 1,024 | 403.1 / 579.4 | 1,186.6 | 7.41 | 7.43 | 134.6 | 88.6 | 7 |
| **2b, O2 켬**<br>(single 기본) | 2,048 | 403.1 / 579.4 | 1,186.6 | **7.25** | **7.27** | **137.6** | **90.5** | 8 |

- 1장 ms: OMP 1, `run_prof.sh -n 25`(× 4), 세 줄을 번갈아 2번 평균(2026-12-08). GOPS = 0.658 GOP × fps.
- **K2보다 1.6–1.9 % 빠르다.** Resnet18(−17 %)보다 작은 이유는 MobileNetV2의 시간 대부분이 GEMM 밖이기 때문이다. depthwise conv(O2를 쓰지 않음), 많은 run의 LOAD / STORE와 run 끝 STORE, requantize가 그 몫이다. 다음 후보는 depthwise 두 블록을 한 step에 하기(위 / 아래 배열 쌍에 대각 weight), 층 묶기(inverted residual)로 run 수 줄이기다.
- multi4(EVTA 4개)는 2b가 들어가지 않는다. EVTA 하나가 DSP 589개(배열 512개)인데, row Y219 아래에 1,044개, 위에 1,440개뿐이다. 그래서 EVTA 4개 값(356.8 fps)은 16 × 16 두 클럭 판(g2b)이다.

## 8. 결과

**MobileNetV2의 세 결과(2026-12-07).**
- **모델:** MobileNetV2(TFLite QAT, TF-slim float 둘)를 EVTA에서 돌게 만들었다. depthwise conv, 24채널 conv, 비대칭 pad의 첫 conv, logits까지 EVTA로 간다. top-1은 TF-slim 71.80 → 68.43 %(−3.37 %p, DPU int8 67.67 %보다 높다)다.
- **속도:** EVTA 4개로 **235 GOPS**, 같은 ZCU102의 AMD DPU S(178 GOPS)의 132 %다.
- **fps:** EVTA 4개 **356.8 fps**, DPU S(270.0 fps)의 **132 %**로 목표 105 %를 넘었다. EVTA 1개는 137.6 fps(7.27 ms, 32 × 32 GEMM 2b, §7)다.

| 결과 | 목표 | 구성 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | 1장<br>ms | fps | GOPS | top-1 float → int8<br>% (%p) | 달성 |
|---|---|---|---|---|---|---|---|---|---|
| (시작) | – | EVTA 1개, 대부분 CPU<br>(QAT 모델) | 256 | 400 / 400 | 1,048 | 1.0 | 0.6 | 분류 틀림 | – |
| ① 모델 | MobileNetV2를 EVTA에서 | EVTA 1개(2b, 32 × 32) | 2,048 | 403.1 / 579.4 | **7.27** | 137.6 | 90.5 | 71.80 → 68.43<br>(−3.37)<br>2b 판: val 10,000장<br>68.87 → 68.91 | **달성** |
| ② 속도 | DPU S보다 높게 | EVTA 4개(multi4 g2b) | 4 × 512 | 360.0 / 495.0 | 11.21 | 356.8 | **235** | 71.80 → 68.43<br>(−3.37) | **달성**<br>(DPU S의 132 %) |
| ③ fps | DPU S + 5 %<br>(283.5 fps) | EVTA 4개(multi4 g2b) | 4 × 512 | 360.0 / 495.0 | 11.21 | **356.8** | 235 | 71.80 → 68.43<br>(−3.37) | **달성**<br>(132 %) |
| (비교) AMD DPU S | – | B4096 1개, 1 thread | 2,048 | 281 / 562 | 3.70 | 270.0 | 178 | 70.13 → 67.67<br>(−2.46) | – |

- **열:** 클럭당 MAC = 밖(데이터) 클럭 한 번의 곱셈-덧셈 수. GEMM이 자기 클럭에서 도는 판은 GEMM 클럭을 밖의 2배로 보고 GEMM 배열 MAC × 2로 적었다(실제 비 1.44 / 1.38). 클럭 열은 밖(EVTA) / GEMM 클럭이다(GEMM이 따로 없는 판은 같은 값, DPU는 데이터 / DSP 클럭). EVTA 4개 줄의 1장 ms는 copy 하나의 시간(4 × 1000 / fps)이다. GOPS = 0.658 GOP × fps.
- **모델:** ① ② ③은 DPU와 같은 TF-slim 모델(`MobileNetV2TfTest`)이다. QAT 모델(`MobileNetV2Test`)은 EVTA 1개 7.25 ms(2b), 137.9 fps, top-1 ImageNetV2 58.71 → 56.27 %(2b 판 56.08 %)다(§0, §7). 시작 줄은 QAT 모델이다.
- **top-1:** TF-slim은 ImageNet val 50,000장(DPU 값은 AMD Model Zoo). 속도를 위한 단계는 출력 byte가 이전과 같아 정확도가 바뀌지 않았다.
- **가동률:** EVTA 4개 235 / 1,013.8 GOPS = 23 %, DPU S 178 / 1,151 = 15 %. 클럭당 MAC은 DPU S와 같지만(2,048), 곱셈기를 더 잘 쓴다.
- **측정:** 2026-12-07 / 08, 보드 조용할 때 판을 번갈아 2번 평균(EVTA 1개 `run_prof.sh -n 25`, EVTA 4개 `m4perf.sh`, int8 입력). bitstream: EVTA 1개 `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_o2pkh_rq.bin`(12-08), EVTA 4개 `..._4evta_sa_amul_dw_2clka9_dma2_360mhz_g495_bn_hp313_rq.bin`(둘 다 지금 `SYS_BIN`). 자세한 기록: [evta_gemm_2clk.md](evta_gemm_2clk.md) §10.7–10.8, [evta_perf_latest.md](evta_perf_latest.md) §0.
