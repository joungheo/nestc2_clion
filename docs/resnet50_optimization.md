# Resnet50 최적화: DPU S와 같은 MAC 수로 DPU S보다 5 % 넘게

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

ZCU102 위 EVTA(VTA 계열 int8 NPU)와 NEST-C로 Resnet50 1장을 줄인 과정이다.
- **처음:** 160.3 ms(systolic 400 MHz, 1코어, Caffe2 Resnet50)였다.
- **소프트웨어(11-05 ~ 11-26):** 62.3 ms가 됐다.
- **하드웨어로 GEMM을 키운 뒤(12-01 ~ 12-10):** **20.4 ms**(Caffe2), DPU와 같은 float 모델인 torchvision Resnet50(`Resnet50TvTest`)은 **19.70 ms**(50.8 fps)다.
- **EVTA 4개:** **89.2 fps(729 GOPS)**다. 같은 ZCU102의 AMD DPU S(B4096 1개, 79.92 fps, 655.3 GOPS)보다 연산 속도가 11.3 % 많다(같은 MAC 수).

단계마다 왜 바꿨는지, 어떻게 바꿨는지, 얼마나 줄었는지, 어떻게 검증했는지를 적었다.

## 목표와 지금 결과: 세 목표를 모두 이뤘다

**우리 목표는 세 가지다.** 이 문서에서는 "600 GOPS를 넘는 DPU S 모델"에 맞춰 다시 적었다.
1. **호환 모델 1개 이상.** AMD Model Zoo의 ZCU102 표에서 DPU S가 600 GOPS를 넘는 모델 가운데, 같은 float 모델을 우리 스택에서 돌리는 것이 1개 이상이어야 한다.
   - 표에는 ZCU102 값이 있는 모델이 122개 있고, 그중 52개가 600 GOPS를 넘는다([evta_dpu_compare.md](evta_dpu_compare.md) §2, `docs/ref/performance/DPU_AMD/dpu_3.0_performance_tops_0.6.xlsx`).
   - 우리가 같은 float 모델을 돌리는 것은 ResNet50(`pt_resnet50_imagenet_224_224_8.2G`, DPU S 655 GOPS) **1개**다.
   - 표의 MobileNetV2는 163 GOPS라 600 GOPS 아래이고, Resnet18 / VGG16 CIFAR-10 / DeiT-tiny는 표에 없다.
2. **속도: DPU S 연산 속도의 105 % = 689 GOPS 이상.** DPU S는 79.92 fps × 8.2 GOP = 655.3 GOPS이고, 그 105 %는 688.1 GOPS라 목표를 **689 GOPS**로 잡았다(2026-12-10; 그 전에는 우리 653 GOPS의 105 % = 686 GOPS로 적었다). 우리 GOPS는 bundle 연산량 8.178 GOP로 세므로 84.25 fps, copy 하나 47.48 ms다. 지금 EVTA 4개 **729 GOPS**(89.2 fps)로 **이뤘다**(DPU S의 111.3 %). fps도 함께 적는다.
3. **같은 ZCU102의 DPU S보다 fps 5 % 이상.** 89.2 대 79.92 fps(111.6 %)로 **이뤘다**.

| 시점 | EVTA ×1<br>1장 ms | EVTA ×1<br>fps | EVTA ×4<br>fps | **EVTA ×4<br>GOPS** | DPU S 대비<br>fps % | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|
| DPU S<br>(B4096 1개, 1 thread) | 12.5 | 79.9 | – | **655** | 100 | 76.1 → 76.0<br>(−0.1) |
| 시작<br>torchvision 모델을 처음 돌림<br>(`_alux3` / multi4 `_rq`) | 68.39 | 14.6 | 52.9 | **433** | 66 | 76.15 → 75.29<br>(−0.86) |
| 소프트웨어 정리<br>CPU 일을 EVTA로, 호출마다 CPU 시간,<br>int8 입력, 1×1 weight 한 LOAD | 61.73 | 16.2 | 57.8 | 473 | 72 | 같음 |
| RTL load / store DMA<br>(multi4 + HP 포트 QoS) | 54.22 | 18.4 | 70.1 | 573 | 88 | 같음 |
| GEMM 두 클럭, 비동기 다리<br>(B, multi4 g2a) | 41.34 | 24.2 | 74.1 | 606 | 93 | 같음 |
| 32 × 32 GEMM<br>single 2b,<br>multi4 g2b(ring 좁힘) | 21.28 | 47.0 | 79.9 | 653 | 100 | ×4 같음<br>×1 val 10,000장<br>75.54 → 75.50 |
| multi4 copy들이 각자 돎<br>(지금 vtalib으로 다시 빌드) | 21.28 | 47.0 | 81.6 | 667 | 102 | 같음 |
| multi4 bundle을<br>g2b에서 찾은 schedule로 | 21.28 | 47.0 | 83.4 | 682 | 104 | 같음 |
| ALU rq 결과를 acc에도(`_rqa`):<br>conv requantize 3단계 → 1단계 | 19.70 | 50.8 | 86.4 | 706 | 108 | 같음 |
| **지금**<br>multi4 클럭 350 / 525<br>(배치 그대로, GEMM +6 %) | **19.70** | **50.8** | **89.2** | **729** | **112** | 같음 |

- **열:** EVTA ×1 = EVTA 1개, OMP 1, 1장씩. EVTA ×4 = EVTA 4개에 bundle copy 4개를 동시에 돌린 처리량이다. GOPS = 8.178 GOP × fps. DPU S의 GOPS는 표의 8.2 GOP × 79.92 fps다. 모델은 `Resnet50TvTest`(torchvision `IMAGENET1K_V1`, DPU `pt_resnet50`의 float 모델)이다.
- **top-1:** ImageNet val 50,000장. 속도 단계는 모두 EVTA conv 출력이 byte 단위로 같아 76.15 → 75.29 %가 그대로다. single 2b만 weight −128을 −127로 잘라 출력이 바뀐다. 그래서 val 앞 10,000장에서 K2 판(자르지 않음)과 견줬다(75.54 → 75.50 %, 50,000장은 안 잼).
- **같은 MAC 수다.** DPU S는 데이터 클럭(281 MHz)마다 2,048 MAC다. 우리 EVTA ×4 g2b는 밖 클럭마다 4 × 512 = 2,048 MAC, EVTA ×1 2b도 2,048 MAC다(GEMM 클럭을 밖의 2배로 셈, §5).

**강조할 점**
- **처리량은 같은 MAC 수로 DPU S보다 11.3 % 많다(GOPS, fps로는 11.6 %).** 시작(433 GOPS, 66 %)에서 1.68배가 됐다. 정확도는 속도 단계에서 한 번도 바뀌지 않았다.
- **EVTA 1개 1장은 68.4 → 19.7 ms(3.5배)다.** Caffe2 Resnet50으로는 처음 160.3 → 20.4 ms(7.9배)다.

**불리한 점(그대로 적음)**
- **1장 지연은 DPU S가 1.6배 빠르다**(12.5 대 19.70 ms). DPU S는 1 thread로 1장씩 돈다. 우리는 같은 MAC 수의 EVTA 1개(2b `_rqa`)로 50.8 fps, DPU S의 64 %다. EVTA ×4는 4장을 동시에 돌려 넘은 것이다.
- **양자화 손실이 크다**(−0.86 대 −0.1 %p). DPU 양자화기의 반올림, per-channel이 아닌 거듭제곱 scale 등 차이는 [evta_dpu_compare.md](evta_dpu_compare.md) §5에 있다.
- **DPU T(B4096 3개, 189.7 fps)에는 42 %다.**

**관련 문서**
- **자세한 기록:** `docs/evta_runtime_compare.md` §7.19, §7.29(소프트웨어), [evta_dpu_compare.md](evta_dpu_compare.md)(DPU 비교, torchvision 모델), [evta_dma.md](evta_dma.md), [evta_gemm_2clk.md](evta_gemm_2clk.md), [evta_gemm_32x32.md](evta_gemm_32x32.md)(하드웨어)
- **Resnet18 과정:** [resnet18_optimization.md](resnet18_optimization.md). Resnet50은 Resnet18에서 만든 컴파일러 / runtime 기능을 그대로 물려받았다.
- **판별 최신 시간:** [evta_perf_latest.md](evta_perf_latest.md) §0

## 0. 한눈에

| 단계 | Resnet50<br>1장 ms | Resnet50Tv<br>1장 ms | fps | GOPS | top-1 %<br>Resnet50<br>ImageNetV2 | 바꾼 곳 | 근거 |
|---|---|---|---|---|---|---|---|
| 처음 잼<br>(Resnet18 기능 포함, `_sa_400mhz`) | 160.27 | – | 6.2 | 51 | 44.66 | – | §2 |
| 하드웨어 세 단계<br>(ALU II 1, bias reset, requantize) | 147.92 | – | 6.8 | 55 | 44.66 | **하드웨어** | §2 |
| ① res2_0 residual 합치기 | 122.46 | – | 8.2 | 67 | 44.66 | 컴파일러<br>+ vtalib | §3.1 |
| ② Resnet50 모양의 schedule | 85.71 | – | 11.7 | 95 | 44.66 | schedule | §3.2 |
| ④ fc를 EVTA로 | 83.40 | – | 12.0 | 98 | 44.66 | 컴파일러<br>+ vtalib | §3.3 |
| ⑥ conv0 입력 복사를 conv와 겹침 | 83.41 →<br>82.21 | – | 12.2 | 99 | 44.66 | vtalib runtime | §3.5 |
| conv DMA 묶기<br>(`EVTA_CONV_BURST`) | 82.20 →<br>**69.56** | – | 14.4 | 118 | 44.66 | vtalib | §3.6 |
| avgpool을 EVTA로<br>(`_alux` 380 MHz) | 72.04 →<br>71.20 | – | 14.0 | 115 | 44.66 | 컴파일러<br>+ vtalib | §4 |
| ALU 확장 + 레지스터,<br>`_alux` 400 MHz | 71.28 →<br>68.82 | – | 14.5 | 119 | 44.66 | **하드웨어** | §4 |
| 다음 tile LOAD 앞당기기<br>(`EVTA_LOAD_AHEAD=2`) | 68.85 →<br>**65.41** | – | 15.3 | 125 | 44.66 | vtalib | §4 |
| schedule 다시 찾기<br>(`sched_search.py`) | 65.46 →<br>64.18 | – | 15.6 | 127 | 44.66 | schedule | §4 |
| calibration 200장,<br>첫 conv 반올림 결함 | 64.18 →<br>64.59 | – | 15.5 | 127 | **52.92** | 컴파일러<br>(정확도) | §4 |
| torchvision 모델 추가,<br>그 CPU 일을 EVTA로 | – | 68.41 →<br>63.68 | – | – | 52.92 | 컴파일러<br>+ vtalib | §4 |
| 호출마다 CPU 시간 | 64.48 →<br>63.33 | 63.75 →<br>62.86 | 15.8 | 129 | 52.92 | vtalib runtime | §4 |
| bundle 다시 만듦, int8 입력<br>(`_alux3` 400 MHz) | 64.48 →<br>**62.27** | 63.75 →<br>**61.73** | 16.1 | 131 | 52.92 | 컴파일러<br>+ main | §4 |
| RTL load / store DMA<br>`_alux3_dma2` 400 MHz | 59.29 →<br>54.75 | 58.71 →<br>54.22 | 18.3 | 149 | 52.92 | **하드웨어** | §5.1 |
| uop LOAD 합치기<br>(`EVTA_UOP_MERGE`) | 59.20 →<br>58.17 | 63.17 →<br>62.18 | – | – | 52.92 | vtalib | §5.1 |
| GEMM 2배 클럭 G<br>278.1 / 556.25 MHz | 57.30 →<br>48.74 | 56.48 →<br>47.65 | 20.5 | 168 | 52.92 | **하드웨어** | §5.2 |
| U: wgt HP 2개, uop LOAD<br>290 / 580 MHz | 45.56 | 44.50 | 21.9 | 179 | 52.92 | **하드웨어** | §5.2 |
| B: 비동기 다리<br>403.07 / 579.41 MHz | 43.09 | 42.28 | 23.2 | 190 | 52.92 | **하드웨어** | §5.2 |
| bias 재사용<br>(`EVTA_BIAS_KEEP`) | 43.10 →<br>43.00 | 42.28 →<br>42.16 | 23.3 | 190 | 52.92 | vtalib | §5.2 |
| B에서 schedule 다시 찾기 | 43.06 →<br>42.16 | 42.19 →<br>41.34 | 23.7 | 194 | 52.92 | schedule | §5.2 |
| 32 × 16 GEMM K2<br>363.4 / 522.2 MHz | 42.14 →<br>30.57 | 41.34 →<br>29.84 | 32.7 | 268 | 52.92 | **하드웨어**<br>+ vtalib | §5.3 |
| K2 bn(ring 좁힘)<br>403.07 / 579.41 MHz | **28.50** | **27.85** | 35.1 | 287 | 52.92 | **하드웨어** | §5.3 |
| 32 × 32 GEMM 2b<br>O2 끔 → 켬 | 28.62 →<br>23.60 | 27.96 →<br>22.86 | 42.4 | 347 | 52.92 | **하드웨어**<br>+ vtalib | §5.4 |
| 두 반쪽을 명령 하나로,<br>O2 커널 수 2배 | 23.60 →<br>22.44 | 22.84 →<br>21.82 | 44.6 | 364 | 52.92 | vtalib | §5.5 |
| reset / bias reset의<br>두 반쪽을 uop 하나로 | 22.43 →<br>**21.91** | 21.79 →<br>**21.28** | **45.7** | **373** | 52.92 | vtalib | §5.6 |

- **열:** 1장 ms는 EVTA 1개, OMP 1이다. fps와 GOPS는 Resnet50(Caffe2) 열의 값이다(fps = 1000 / ms, "a → b"면 b; GOPS = 8.178 GOP × fps). 두 Resnet50은 연산량이 같고 시간이 2–3 % 다르다.
- **"a → b":** 같은 때 이전 판(bitstream, vtalib, 환경변수)과 번갈아 잰 값이다. 줄마다 실행 파일과 재는 법이 달라 줄끼리는 1–5 % 어긋난다. 예를 들어 uop LOAD 합치기 줄은 첫 장(기록)까지 넣은 100장 평균이라 다른 줄보다 크다(fps를 적지 않았다). RTL DMA부터는 PC cross build 실행 파일(`_pcsys*`)로 쟀다.
- **top-1:** Resnet50(Caffe2), ImageNetV2 10,000장([evta_accuracy.md](evta_accuracy.md) §6). 속도 단계는 모두 출력 byte가 같다(conv dump, `EVTA_RES_CHECK=1`; 초기 단계는 분류 281, 확률 0.581379가 그대로). 그래서 정확도를 고치기 전의 값 44.66 %가 그 앞 줄들의 값이다. 2b 판도 Resnet50(Caffe2)에는 −128 weight가 없어 출력이 K2와 같다.
- **Resnet50Tv 열:** ImageNet val 50,000장 76.15 → 75.29 %(−0.86 %p)가 2b 앞까지 모든 줄의 값이다. 2b부터는 val 앞 10,000장 75.54 → 75.50 %다(위 "목표" 표).
- **줄어든 폭:** Resnet50(Caffe2) 160.27 → 21.91 ms(7.3배)다. 소프트웨어로 160.3 → 62.3 ms(2.6배), 하드웨어로 62.3 → 21.9 ms(2.8배)다.

## 1. 측정 조건

| 항목 | 내용 |
|---|---|
| 모델 1<br>`Resnet50Test` | Caffe2 Resnet50(`resnet50.onnx`), 224×224, int8 power-of-2, softmax는 float(`-keep-original-precision-for-nodes=SoftMax`). ImageNetV2로 정확도를 잰다 |
| 모델 2<br>`Resnet50TvTest` | torchvision ResNet-50 `IMAGENET1K_V1`(= DPU `pt_resnet50`의 float 모델, 2026-11-22부터). 입력과 출력은 Caffe2 판과 같다. ImageNet val 50,000장으로 정확도를 잰다([evta_dpu_compare.md](evta_dpu_compare.md) §4) |
| 번들 | `vta/bundles/<Dir>` → `vtabundles_xcmpl/hw/<Dir>`. EVTA 4개는 `vta/multievta_bundles/MultiEVTA<…>`(`gen_multi4_bundles.sh`) |
| 하드웨어 | ZCU102. EVTA 1개(single) 또는 4개(multi4). 판은 줄마다 적음 |
| 측정 | 11-26까지 `run_prof.sh -s _systimed -r` / `_sysprof -r`, 25장 중 runs 2–25 중앙값. 그 뒤 `run_prof.sh -n 25`(× 4) 판을 번갈아 2번 평균. EVTA 4개는 `m4perf.sh`(`build/g2clk/`, copy마다 25장) |

## 2. 출발점: Resnet18에서 한 일은 들어갔는데 왜 느린가 (11-05)

같은 실행 파일을 systolic 비트스트림 네 개에서 차례로 돌렸다.

| EVTA 시간 (`_sysprof`) | `sa_400mhz`<br>ms | `alu1_epr`<br>ms | `bias`<br>ms | `rq`<br>ms | 합<br>% |
|---|---|---|---|---|---|
| Resnet18 (3,628 Mops) | 26.43<br>(137 GOPS) | 24.89 | 24.15 | **23.05**<br>(157 GOPS) | −12.8 |
| **Resnet50 (8,174 Mops)** | 125.56<br>(65 GOPS) | 120.27 | 118.58 | **113.36**<br>(72 GOPS) | −9.7 |

| 추론 한 장 (`_systimed`) | `sa_400mhz`<br>ms | `rq`<br>ms | EVTA 밖 (`rq`)<br>ms |
|---|---|---|---|
| Resnet18 | 28.84 | 25.53 | 2.3 |
| **Resnet50** | 160.27 | 147.92 | **33.4** |

- 하드웨어 세 단계는 Resnet50에서도 효과가 있었다(EVTA −12.2 ms). 하지만 GOPS가 Resnet18의 절반 이하였다.
- 원인은 하드웨어가 아니라, Resnet18에 없던 모양이었다.
  1. **1×1 conv(bottleneck):** 3×3 conv 16개는 178–192 GOPS(이론의 90 % 이상)인데, 1×1 conv 36개는 27–69 GOPS다. EVTA 113.4 ms 가운데 약 87 ms가 1×1이다. 1×1은 GEMM 대비 LOAD가 커서, 그때 schedule(기본 vt 1, 14×14)로는 LOAD가 숨지 않는다.
  2. **res2_0 residual이 합쳐지지 않음:** residual 16개 중 15개는 EVTA 한 호출(`convolution_wo_tr_res`)이었다. res2_0(56×56×256, 두 입력이 모두 conv)만 CPU `elemadd` 17.9 ms + `relu` 9.3 ms = **27.2 ms**였다. EVTA 밖 33.4 ms의 대부분이다.
  3. **나머지 CPU:** fc 2.7 ms(2048 → 1000, EVTA fc 조건 밖), avgpool 0.92 ms(7×7 평균은 ALU에 나눗셈이 없어 CPU), conv0 입력 복사 1.39 ms

## 3. 소프트웨어: Resnet50 모양에 맞추기 (11-05 ~ 11-10)

### 3.1 ① res2_0 residual 합치기 (`VTASave.cpp` `findResidualFusions`, vtalib `convolution_wo_tr_res`)

- **왜 안 합쳐졌나:** relu의 출력 scale(1/16)이 elementadd 출력(1/8)과 달랐다. 합치는 조건이 "같은 scale"이었다.
- **함께 찾은 결함:** CPU `relu`는 이때 `int8_t v *= 2`로 scale을 맞췄다. 그래서 64 이상이 음수로 넘어갔다(wrap).
- **어떻게:**
  - 이제 sO / sO' = 2^q(q = 0–7)도 합친다. vtalib `sumRelu`를 bool에서 int로 바꿨다: 0 없음, 1 relu, 1 + q는 relu 뒤 << q(ALU SHR에 음수 imm) 뒤 MIN 127이다.
  - q > 0이면 requantize 대신 ALU 명령으로 한다. 반올림 shift와 왼쪽 shift를 한 번에 할 수 없기 때문이다.
  - 예전 번들은 0 / 1을 넘기므로 그대로 돈다.
  - CPU `relu`(generic, x86)는 127에서 자르게 고쳤다.
- **검증:** `EVTA_RES_CHECK=1`로 Resnet50의 합친 호출 16개와 conv0 + pool이 모두 0 differ였다. 분류도 그대로다. Resnet18 번들은 다시 생성해도 byte 단위로 같다.

| Resnet50 (`rq`) | 전<br>ms | 후<br>ms |
|---|---|---|
| 추론 한 장 | 147.92 | **122.46**<br>(−25.5, −17 %) |
| EVTA 시간 | 113.36 | 115.27<br>(res2_0 elemadd + relu가 EVTA로, +1.9) |

### 3.2 ② Resnet50 모양의 schedule (`include/Backends/VTA/VTASchedules.h`)

- **왜:** `VTASchedules.h`에는 Resnet18 모양만 있었다. 그래서 Resnet50의 1×1 conv 36개와 3×3 일부가 기본값(virtual thread 1, tile 14×14)으로 돌았다. virtual thread가 1이면 다음 입력 채널의 LOAD가 앞 GEMM을 기다린다.
- **참고한 것:** TVM VTA(`tvm/vta/python/vta/top/vta_conv2d.py`)는 층마다 AutoTVM으로 tile_h / w / ci / co와 virtual thread(`oc_nthread`, `h_nthread` 1–2)를 찾고, 미리 찾은 값(TopHub log)을 쓴다. 같은 방식으로 보드에서 찾았다.
- **어떻게:**
  - vtalib-systolic에 `EVTA_SCHED=<H>,<W>,<C>,<KN>,<K>,<stride>:<vt>,<tileH>,<tileW>[;...]`(실행할 때 schedule 바꾸기)와 `EVTA_SCHED_LOG=1`을 넣었다.
  - 모양마다 후보(virtual thread 1 / 2 × 출력을 나누는 tile, inp 반쪽 1024 · acc 2048 entry 안, 최대 16개)를 `_sysprof`로 재어 가장 빠른 것을 골랐다.
- **결과:** 거의 모든 모양에서 virtual thread 2와 큰 tile이 이겼다.

| 모양 | 새 schedule<br>(vt, tileH, tileW) | 호출 하나<br>% |
|---|---|---|
| 1×1, 56×56 | (2, 8, 56) | −48 ~ −61 |
| 28×28 | (2, 7, 28) | −45 |
| 14×14 | (2, 7, 14) | −30 |
| 7×7 | (2, 7, 7) | −23 |

- **검증:** 같은 실행 파일에서 기본 schedule과 새 schedule의 `EVTA_DUMP_CONV` 106개가 같다.
- **처음 확인의 실수:** 처음에는 `EVTA_SCHED`가 없는 실행 파일의 dump로 비교해서 무효였다. 다시 확인하니 출력이 7×7보다 작은 conv에서 vt 2가 틀렸다. 이 문제는 VGG16에서 드러났고 Resnet50에는 그런 conv가 없다. 고친 내용은 [vgg16_optimization.md](vgg16_optimization.md) §3.3에 있다.

| (`rq`, single) | 전 | 후 |
|---|---|---|
| Resnet50 EVTA ms | 115.27<br>(71 GOPS) | **78.08**<br>(105 GOPS) |
| Resnet50 추론 ms | 122.46 | **85.71** |

11-05 하루, 두 단계(① + ②)로 147.9 → 85.7 ms(−42 %)가 됐다.

### 3.3 ④ fc를 EVTA로 (vtalib `fc_evta_plan`, `fc_packed_cpu`)

- **왜:** Resnet50 fc(2048 → 1000, shift 7)는 chunk당 출력 블록이 4개다(wgt 반쪽 512 entry / 입력 블록 128). 그래서 EVTA fc의 "chunk당 ≥ 8 블록" 조건에서 빠져 CPU 2.69 ms였다. 이 조건은 HLS GEMM의 acc hazard 때문이다(`gemm_fc`는 같은 acc가 g uop마다 다시 온다).
- **어떻게:**
  - VTASave는 크기와 상관없이 `fullyconnected_evta_packed`를 낸다.
  - systolic vtalib `fc_evta_plan`은 systolic 비트스트림에서는 1블록부터 받는다(systolic RMW에 forwarding이 있어 hazard가 없다).
  - plan이 맞지 않으면(HLS GEMM, 또는 다른 vtalib) packed weight로 CPU에서 같은 반올림과 clip으로 계산한다(`fc_packed_cpu`, 두 vtalib).
- **검증:** `EVTA_RES_CHECK` fc 3개(2048 → 1000, 512 → 512, 512 → 10)가 0 differ였다.

| | 전<br>ms | 후<br>ms |
|---|---|---|
| fc | 2.69 (CPU) | 0.44 (EVTA) |
| 추론 | 85.69 | **83.40** |
| EVTA | 78.04 | 78.48 |

### 3.4 검증 중 찾은 vtalib 결함: bias entry가 thread 1을 덮음 (§7.19 ⑤)

- **발견:** VGG16을 HLS 비트스트림으로 돌리다 찾았다([vgg16_optimization.md](vgg16_optimization.md) §3.5).
- **원인:** `conv_kernel`은 bias를 thread 0의 tile 바로 뒤에 LOAD한다. 그런데 `nFilterinLoop`를 정할 때 그 자리를 빼지 않아, tile이 acc 절반을 꽉 채우면 bias가 thread 1의 첫 행을 덮었다.
- **수정:** 두 vtalib에서 bias 자리를 빼고 `nFilterinLoop`를 정한다.
- **확인:** HLS와 systolic의 3회 dump가 Resnet50 159개 모두 같다. systolic(bias reset 있음)에서는 원래 계산이 같았다.

### 3.5 ⑥ conv0 입력 복사를 conv와 겹침 (vtalib `InputStream`, `preprocess_conv0pack_stream`)

- **왜:** conv0 입력 복사(float quantize + 7×7/2 packing, 224×224×3 → 115×112×48)가 OMP 1에서 1.42 ms였다.
  - 보드에서 따로 재 보니 quantize만 0.47 ms, packing만 0.44 ms, 같은 크기 memset 0.06 ms였다.
  - DRAM이 아니라 NEON 명령 수가 한계였다(A53은 128-bit 연산이 2 cycle).
  - 명령을 다듬어도 1.25 → 1.14 ms 정도였다.
- **어떻게:** 줄이지 않고 숨겼다.
  - pynq driver `Run`을 `RunStart` + `RunWait`로 나눴다.
  - replay가 run마다 hook을 부른다.
  - conv0을 tile 행마다 run으로 나눠, run i가 도는 동안 CPU가 행 i+1의 입력을 채운다(double buffering).
- **검증:** systolic(stream 켬 / 끔)과 HLS의 3회 dump가 전날 기준과 같다(159개).

| | 입력 복사 + conv0<br>ms | 추론<br>ms |
|---|---|---|
| stream 끔 | 1.42 + 3.31 | 83.41 |
| stream 켬 | 3.56 | **82.21** |

conv0이 0.25 ms 늘어난 것은 대부분 첫 run 전에 채우는 첫 행 묶음(115행 중 19행)이다.

### 3.6 conv DMA 묶기 (§7.29, vtalib-systolic `EVTA_CONV_BURST`)

- **왜:** Resnet50 1×1 conv의 LOAD / STORE가 짧은 전송으로 쪼개져 있었다.
  - weight는 K 블록마다, 스레드마다 256 byte짜리 행으로 나뉘었다. DRAM 배치가 [출력 블록][K 블록]이라, K 블록 하나의 출력 블록들이 떨어져 있기 때문이다.
  - 입력 / 출력 tile은 메모리에서 연속인데도 행 단위로 전송됐다.
  - load / store 모듈은 행마다 따로 전송해서, 짧은 행이 많으면 DRAM 지연이 그대로 드러난다.
- **어떻게:**
  - 1×1 conv(residual / pool / depthwise 제외)는 첫 입력 채널 블록에서 스레드의 weight 전체를 한 번에 LOAD한다(행 하나가 cBlocks × 256 byte). GEMM은 channel + kernel × cBlocks에서 weight를 읽는다(`gemmop_mxn` `wgt_kernel_factor_`).
  - LOAD / STORE의 행들이 DRAM과 SRAM 모두에서 연속이면 한 행으로 합친다.
  - 폭이 이미지 폭과 같은 tile은 출력 블록 전부를 STORE 하나로 보낸다.
- **검증:** `EVTA_DUMP_CONV` 106개가 burst 0 / 1에서 byte 단위로 같다. 분류는 281이다.

| | burst 0 | burst 1 |
|---|---|---|
| EVTA 호출 합 ms<br>(conv median) | 79.79<br>(103 GOPS) | **67.17**<br>(123 GOPS) |
| 추론 ms | 82.20 | **69.56** |

Resnet18(3×3이 대부분, −0.8 ms)보다 효과가 훨씬 컸다. Resnet50은 1×1 conv가 EVTA 시간의 대부분이기 때문이다.

**이때의 시간 분해(11-10, single, OMP 1, 69.56 ms):**

| 항목 | 시간<br>ms | 어디서 |
|---|---|---|
| `convolution_wo_tr` (residual 없는 conv) | 36.30 | EVTA |
| `convolution_wo_tr_res` (conv + elemadd + relu, 16개) | 27.28 | EVTA |
| `convolution_wo_tr_pool` (conv0 + maxpool) | 3.56 | EVTA |
| avgpool | 0.95 | CPU (ALU에 나눗셈 없음) |
| VTABufferInvalidate | 0.79 | CPU |
| fc (EVTA) | 0.44 | EVTA |
| softmax (float) | 0.06 | CPU |

EVTA가 97 %다. CPU에 남은 것은 avgpool과 invalidate 정도였다.

## 4. 다른 모델 일에서 온 것, torchvision 모델 (11-14 ~ 11-26)

이 기간에는 DeiT, MobileNetV2, DPU 비교를 위한 일에서 넣은 기능이 Resnet50에도 들어갔다.

| 바꾼 것 | 왜 / 어떻게 | Resnet50<br>1장 ms | Resnet50Tv<br>1장 ms |
|---|---|---|---|
| avgpool을 EVTA로<br>(`-vta-evta-avgpool`,<br>[evta_isa_ext.md](evta_isa_ext.md) §8.12) | 7×7 평균을 identity GEMM 합 + ALU ADD 한 번 + MUL 한 번(rq)으로 한다. ALU 확장(MUL)이 있는 판에서만 돈다. bit-exact | 72.04 →<br>71.20<br>(380 MHz 판) | – |
| ALU 확장 판 `_alux` 400 MHz<br>([evta_isa_ext.md](evta_isa_ext.md) §8.13) | vector loop / requantize에 register를 더해 400 MHz를 맞췄다. 380 MHz 판과 비교 | 71.28 →<br>68.82 | – |
| `EVTA_LOAD_AHEAD=2`<br>([evta_load_ahead_guide.md](evta_load_ahead_guide.md)) | 한 EVTA run 안에서 다음 filter 묶음 / tile의 첫 LOAD가 앞 GEMM의 token을 받아 먼저 간다. 1×1 conv의 weight는 그대로 둔다. 1×1이 많은 Resnet50에서 효과가 크다 | 68.85 →<br>**65.41** | – |
| schedule 다시 찾기<br>([evta_sched_search.md](evta_sched_search.md)) | DMA 묶기와 LOAD 앞당기기 뒤의 모양별 schedule을 다시 찾았다(모양 23개, 바뀐 것 5개). 예: 1×1 stride 2 downsample (2, 7, 28) → (2, 2, 28) 2.51 → 1.58 ms | 65.46 →<br>64.18 | – |
| calibration 200장,<br>첫 conv 반올림 결함<br>([evta_calib_images.md](evta_calib_images.md)) | 첫 conv의 bias에 `-vta-round-shift` 항(2^(shift−1))이 빠져 있었다. 시간이 아니라 정확도를 고친 것이다. ImageNetV2 top-1 44.66 → **52.92 %** | 64.18 →<br>64.59 | – |
| torchvision 모델<br>([evta_dpu_compare.md](evta_dpu_compare.md) §4) | DPU와 같은 float 모델로 견주려고 `Resnet50TvTest`를 더했다. 처음 68.39 ms(`_alux3`), Caffe2보다 3.9 ms 느렸다 | – | 68.39 |
| torchvision 모델의 CPU 일을 EVTA로<br>([evta_dpu_compare.md](evta_dpu_compare.md) §6.5) | 입력 전처리(mean / std, 제자리 elemsub / elemdiv) 2.87 ms를 conv0 입력 복사의 채널별 표로, layer4.0의 relu(출력 scale이 입력의 2배) 1.80 ms를 conv epilogue(CLIP + 반올림 shift)로 | – | 68.41 →<br>**63.68** |
| 호출마다 CPU 시간<br>([mobilenetv2_optimize_sw_hw_allmodels.md](mobilenetv2_optimize_sw_hw_allmodels.md) §6, §8.1) | buffer 주소 조합마다 replay 명령 사본, thread별 buffer pool, 다음 replay 짐작 | 64.48 →<br>63.33 | 63.75 →<br>62.86 |
| bundle 다시 만듦, int8 입력<br>(같은 문서 §8.3) | EVTA만 읽는 출력의 invalidate 빼기(`-vta-skip-evta-invalidate`), main이 `.i8` 입력을 넘김 | 64.48 →<br>**62.27** | 63.75 →<br>**61.73** |
| 1×1 weight 한 LOAD<br>(`EVTA_WGT_FIT`, 같은 문서 §7) | 1×1 conv의 thread weight가 wgt 몫을 넘으면 thread 수를 줄여 한 번에 LOAD한다. multi4(몫 512 entry)에서만 효과가 있다(혼자 −3.5 %). single(1024 entry)은 잡음 안 | 그대로 | 그대로 |

- 같은 Resnet50(Caffe2)이라도 줄마다 실행 파일과 측정 날이 달라 "전" 값이 이전 줄의 "후"와 1–3 % 다르다.
- 정확도를 바꾼 것은 calibration 한 줄뿐이다. torchvision 모델의 CPU 일을 EVTA로 옮길 때 layer4.0 downsample conv의 dump 2개만 바뀌었다. 새 dump는 옛 dump에 `(max(x, 0) + 1) >> 1`을 한 것과 같고, 결과(281, 0.832588)와 정확도(75.29 %)는 그대로다.

## 5. 하드웨어로 GEMM 키우기 (12-01 ~ 12-09)

11-26에 Resnet50의 시간은 EVTA가 정했다(CPU 일 1 ms 안팎). 그래서 그 뒤에는 하드웨어를 키웠다. bundle과 컴파일러는 그대로이고, 하드웨어와 vtalib만 바뀌었다.

| 판 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | Resnet50Tv<br>1장 ms | fps | GOPS | 가동률<br>% |
|---|---|---|---|---|---|---|---|
| A `_alux3_dma2`<br>(RTL load / store) | 256 | 400 / 400 | 204.8 | 56.48 | 17.7 | 145 | 71 |
| C `p2c2`<br>(두 픽셀 × 배열 둘) | 1,024 | 391.7 / 391.7 | 802.2 | 36.64 | 27.3 | 223 | 28 |
| G `2clk`<br>(GEMM 2배 클럭) | 512 | 278.1 / 556.25 | 284.8 | 47.65 | 21.0 | 172 | 60 |
| U `2clk _w2u`<br>(wgt HP 2개, uop LOAD) | 512 | 290 / 580 | 297.0 | 44.50 | 22.5 | 184 | 62 |
| B `2clka`<br>(비동기 다리) | 512 | 403.1 / 579.4 | 296.7 | 42.28 | 23.7 | 193 | 65 |
| B + bias 재사용<br>+ schedule | 512 | 403.1 / 579.4 | 296.7 | 41.34 | 24.2 | 198 | 67 |
| K2 363<br>(32 × 16) | 1,024 | 363.4 / 522.2 | 534.8 | 29.84 | 33.5 | 274 | 51 |
| K2 bn<br>(이전 single 기본) | 1,024 | 403.1 / 579.4 | 593.3 | 27.85 | 35.9 | 294 | 50 |
| 2b(32 × 32)<br>O2 첫 vtalib | 2,048 | 403.1 / 579.4 | 1,186.6 | 22.86 | 43.7 | 358 | 30 |
| 2b + 두 반쪽 명령 하나,<br>커널 수 2배 | 2,048 | 403.1 / 579.4 | 1,186.6 | 21.82 | 45.8 | 375 | 32 |
| **2b + reset uop 하나**<br>**(single 기본)** | 2,048 | 403.1 / 579.4 | 1,186.6 | **21.28** | **47.0** | **384** | 32 |

- **클럭당 MAC:** 밖(EVTA) 클럭 한 번의 MAC으로, DPU(데이터 클럭 281 MHz당 2,048 MAC)와 같은 기준이다. GEMM이 자기 클럭에서 도는 판(2clk, 2clka 이후)은 GEMM 클럭을 밖의 2배로 보고 GEMM 배열의 MAC × 2로 적었다(실제 비: 2clk 2.0, 2clka 1.44). **peak는 실제 GEMM 클럭으로 계산했다**(2 × GEMM 배열의 MAC × GEMM 클럭). GOPS = 8.178 GOP × fps, 가동률 = GOPS / peak.
- **top-1(ImageNet val):** A부터 K2 bn까지는 conv dump가 같아 76.15 → 75.29 %(−0.86 %p)다. 2b 세 줄은 weight −128을 −127로 잘라 출력이 바뀐다. val 앞 10,000장에서 K2 75.54 → 2b 75.50 %다. C(p2c2)는 입력 x를 −127로 잘라 출력이 조금 달라 재지 않았다.
- **측정:** OMP 1, `run_prof.sh -n 25`(× 4), 판을 번갈아 2번 평균. 줄마다 같은 날 쟀지만 줄끼리는 날이 다를 수 있다(1 % 안팎). 원자료: [evta_perf_latest.md](evta_perf_latest.md) §0, [evta_gemm_2clk.md](evta_gemm_2clk.md) §9–10, [evta_gemm_32x32.md](evta_gemm_32x32.md) §4–5, §7.

- **A → 2b: 56.48 → 21.28 ms(2.65배).** 가장 큰 몫은 32 × 16(K2, −28 %)과 32 × 32(O2, −18 %)이다. Resnet50은 GEMM이 많은 모델이라 GEMM을 키운 만큼 잘 줄었다.
- **가동률은 71 → 32 %로 떨어졌다.** GEMM이 빨라질수록 GEMM 밖(ALU, LOAD / STORE, 명령, run 시작 / 끝)의 몫이 커진다(§5.7).
- **p2c2(C)는 기본으로 하지 않았다.** x를 −127로 잘라 출력이 조금 다르고, DeiT가 느리고, multi4에 들어가지 않는다. 같은 MAC(1,024)의 K2 bn이 27.85 ms로 더 빠르다.

### 5.1 RTL load / store DMA와 uop LOAD 합치기 (12-01 / 02, [evta_dma.md](evta_dma.md))

- **왜:** HLS load / store 모듈은 DMA 행마다 쓰기 응답과 다음 주소를 기다렸다. 비용 모델로 보면 Resnet50 1장 EVTA 시간 가운데 load / store 기다림이 8.32 ms(14 %)였다.
- **어떻게:** load / store를 RTL DMA(`rtl/load_dma.v`, `store_dma.v`, Makefile `DMA=2`)로 바꿨다. 행을 이어서 내보내고, 여러 요청을 한꺼번에 띄운다(outstanding 16).
- **uop LOAD 합치기(`EVTA_UOP_MERGE`):** compute 모듈은 uop LOAD(HLS `memcpy`)를 끝낸 뒤 다음 명령으로 간다. GEMM / ALU 명령마다 하나씩 나가서 Resnet50은 1장에 2,832번 DDR 지연을 기다렸다. 같은 run의 앞 uop LOAD와 SRAM · DRAM이 이어지면 새 명령을 만들지 않고 앞 LOAD를 늘린다. 2,832 → 71번이 됐다.
- **검증:** conv dump가 7개 모델 모두 `_alux3`와 같다.

| Resnet50 1장 | HLS load / store<br>ms | RTL load<br>ms | RTL load + store<br>ms | 합계 변화<br>% |
|---|---|---|---|---|
| Resnet50 | 59.29 | 55.23 | **54.75** | −7.7 |
| Resnet50Tv | 58.71 | 54.70 | **54.22** | −7.6 |

- uop LOAD 합치기는 `_dma2`에서 Resnet50 59.20 → 58.17, Resnet50Tv 63.17 → 62.18 ms다(100번 실행 평균이라 첫 실행이 들어가 위 표보다 크다).

### 5.2 GEMM을 2배 클럭에, 비동기 다리 B (12-03 ~ 06, [evta_gemm_2clk.md](evta_gemm_2clk.md))

- **왜:** 16 × 16 GEMM 하나를 400 MHz보다 빠르게 돌리려면 GEMM만 따로 빠른 클럭에 두는 것이 가장 싸다(DSP를 늘리지 않는다).
- **어떻게, 순서대로:**
  1. **G(278.1 / 556.25 MHz):** GEMM을 EVTA 클럭의 정확히 2배에 두고, BRAM을 클럭 사이 다리로 썼다. RTL uop loop 확장기(`sa_uexp`)가 GEMM 클럭에서 uop을 낸다. 600 MHz는 못 맞추고 278 / 556에서 맞췄다. Resnet50Tv 56.48 → 47.65 ms(−15.6 %).
  2. **U(290 / 580):** wgt LOAD를 HP 포트 2개로 나누고, compute의 uop LOAD가 GEMM을 기다리지 않게 했다. 44.50 ms.
  3. **B(403.07 / 579.41):** GEMM 클럭을 EVTA 클럭과 비동기로 하고(`gemm_2clka`, LUT RAM 요청 / 응답 ring), 밖 클럭을 400 MHz대로 되돌렸다. ALU와 load / store가 빨라져 42.28 ms. 2-clock 기준판이 됐다.
  4. **bias 재사용(`EVTA_BIAS_KEEP`):** conv bias와 depthwise shift를 tile 사이에 acc에 남겨 다시 LOAD하지 않는다. 42.28 → 42.16 ms.
  5. **B에서 schedule 다시 찾기:** `sched_search.py`로 Resnet50 / Tv의 모양 8개가 바뀌었다(conv0은 1, 8, 28). `VTASchedules.h`에 넣고 bundle을 다시 만들었다. 42.19 → 41.34 ms(−2.0 %).
- **검증:** 7개 모델 conv dump 1,267개가 판마다 같다. 새 schedule은 `EVTA_SCHED`로 dump 212개가 bundle의 schedule과 같다.
- **보드에서 찾은 결함 셋:** insn bit-field packing, BRAM `Assume_Synchronous_Clk`, 빠진 multicycle([evta_gemm_2clk.md](evta_gemm_2clk.md) §4).

### 5.3 32 × 16 GEMM(K2) (12-07, [evta_gemm_32x32.md](evta_gemm_32x32.md) §2)

- **왜:** 0단계 추정(`gemm32_est.py`)으로 Resnet50Tv의 EVTA run 합이 32 × 16에서 37.85 → 23.72 ms(−37 %)였다. Resnet50은 입력 채널이 많은 1×1 / 3×3 conv가 대부분이라 입력 블록 짝의 몫이 크다.
- **어떻게:**
  - inp entry를 256 bit(입력 32채널)로 넓히고, 16 × 16 배열 둘이 입력 블록 짝을 한 step에 계산한다.
  - uop bit 61(kp / wgt2)이 짝 step을 표시한다. vtalib `evtaK2`가 입력 블록을 짝짓는다.
  - int32 덧셈은 넘침까지 결합법칙이 성립해 acc + (위 + 아래) = acc + 위 + 아래이므로 출력 byte가 같다.
- **K2 bn:** 먼저 363 / 522 MHz로 보드에 올리고(29.84 ms), 비동기 다리의 요청 ring을 좁혀(`G2ABN=1`) B와 같은 403 / 580에서 맞췄다(27.85 ms, B 대비 −32.6 %).
- **schedule:** K2 판에서 다시 찾아도 conv 합의 차이가 0.3 % 이하라(Resnet50Tv 26.878 → 26.804 ms) 그대로 두었다.

### 5.4 32 × 32 GEMM 2b(K2 + O2, DSP 패킹) (12-07 / 08, [evta_gemm_32x32.md](evta_gemm_32x32.md) §3–4)

- **무엇:** K2의 16 × 16 배열 둘에서 DSP 하나에 weight 둘(커널 k와 k + 1)을 19 bit 간격으로 넣는다. 한 step이 입력 32 × 출력 32채널이다. DSP는 K2와 같은 512개다.
- **acc / out 반쪽:** 커널 k는 아래 반쪽, k + 1은 위 반쪽(주소 bit 11)에 쓴다.
- **weight −128:** DSP 패킹 때문에 쓸 수 없다. load DMA가 weight를 SRAM에 쓸 때 −127로 바꾼다(`_o2pkh`). Resnet50Tv는 −128 weight가 있어 conv dump 212개 중 160개가 바뀐다. top-1은 val 앞 10,000장에서 75.54 → 75.50 %다. Resnet50(Caffe2)에는 −128이 없어 출력이 같다.
- **보드:** 7개 모델 conv dump 1,267개가 K2 판에서 weight만 −127로 자른 것(`EVTA_WCLIP=1`)과 같다.

| 1장 ms | K2 bn<br>403 / 580 | 2b O2 끔<br>403 / 580 | **2b O2 켬**<br>403 / 580 | K2 대비<br>% |
|---|---|---|---|---|
| Resnet50 | 28.53 | 28.62 | **23.60** | −17.3 |
| Resnet50Tv | 27.87 | 27.96 | **22.86** | −18.0 |

- O2를 끄면 K2와 같다. DSP 패킹과 더 긴 weight 채우기(18 → 21 cycle)의 손해가 보이지 않는다. 이득은 모두 O2가 출력 채널 방향 GEMM step을 반으로 줄인 몫이다.

### 5.5 vtalib: 두 반쪽을 명령 하나로, O2에서 커널 수 2배 (12-09, [evta_gemm_32x32.md](evta_gemm_32x32.md) §5)

- **두 반쪽을 명령 하나로(`EVTA_O2_MERGE`):** reset, bias reset, 잔차 GEMM, ALU의 uop kernel 안에 uop을 반쪽마다 하나씩 둘 넣는다. 명령 수와 명령 시작이 준다.
- **커널 수 2배(`EVTA_O2_NF2`):** acc / wgt 반쪽마다 원래 nF만큼 들어가므로 thread의 커널 수를 반쪽 용량의 2배까지 늘린다. 묶음 수가 줄어 입력 tile을 다시 LOAD하는 횟수가 준다.
- **Resnet50에서 효과가 컸다.** 다른 모델은 0–1 %인데 Resnet50은 −4.9 %다. 묶음이 여럿인 깊은 층(1×1, 512 → 2048 등)에서 입력 재LOAD가 줄었기 때문이다. Resnet50 −1.16 ms 가운데 커널 수 2배만으로 −0.91, 반쪽 합치기만으로 −0.26 ms다.

| 1장 ms | 이전 vtalib | 반쪽 합치기만 | 커널 수 2배만 | **둘 다** | % |
|---|---|---|---|---|---|
| Resnet50 | 23.60 | 23.34 | 22.69 | **22.44** | −4.9 |
| Resnet50Tv | 22.84 | 22.65 | 22.03 | **21.82** | −4.5 |

### 5.6 vtalib: reset / bias reset의 두 반쪽을 uop 하나로 (12-09, [evta_gemm_32x32.md](evta_gemm_32x32.md) §7)

- **왜:** §5.5 뒤에도 tile을 여는 reset / bias reset은 반쪽마다 uop 하나, 즉 GEMM step 둘이었다. 1×1 conv는 입력 블록이 적어 tile마다 reset step이 GEMM step에 견주어 크다.
- **하드웨어는 바꾸지 않았다.** `gemm_sa`는 O2 bit가 붙은 uop이면 reset / bias reset이라도 두 반쪽을 모두 쓰고, 반쪽마다 자기 반쪽의 bias를 읽는다. 이미 그렇게 되어 있었다.
- **어떻게:** vtalib `VTAUopPushResetO2`. 2b 판에서 `reset_acc` / `bias_reset_acc`가 O2 bit를 단 uop 하나를 낸다(`EVTA_O2_RESET=0`이면 전처럼). 시뮬레이터에 bias reset과 O2 reset을 넣어 PC에서 시험했다.
- **검증:** 2b 판과 DW2 판에서 7개 모델 dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다.
- **GEMM step:** Resnet50Tv는 1장에 −5.7 %(약 0.33M step, 579.4 MHz에서 0.56 ms)가 줄었다. 잰 시간은 −0.52 ms다. 7개 모델 가운데 Resnet50 / Tv가 가장 많이 줄었다.

| 1장 ms | 끔 | 켬 | % |
|---|---|---|---|
| Resnet50 | 22.432 | **21.905** | −2.3 |
| Resnet50Tv | 21.794 | **21.276** | −2.4 |

### 5.7 지금 EVTA 1개의 시간은 어디에 쓰이나

§5.5 판(21.82 ms)에서 잰 분해다([evta_gemm_32x32.md](evta_gemm_32x32.md) §5). `EVTA_REPLAY_LOG=2`의 run 시간을 장마다 더하고, `EVTA_MEMEXP`로 전송을 하나씩 / 모두 뺐다.

| 항목 | Resnet50Tv<br>ms | 비고 |
|---|---|---|
| 1장 | 21.82 | |
| EVTA run 합 | 19.20 | |
| GEMM 하한 | 9.88 | GEMM step / 579.4 MHz |
| ALU 하한 | 3.10 | ALU step / 403.1 MHz |
| 숨지 못한 전송 | 1.89 / 1.11 / 1.52 | inp / wgt / STORE |
| 나머지 | 1.82 | 명령, run 시작 / 끝, 채우기 |
| run 밖 | 2.62 | 첫 장 기록, 입력 처리. 둘째 장부터 EVTA 호출 밖 CPU는 0.19 ms |

- GEMM 하한이 반이다. 나머지 반은 ALU 3.1, 전송 4.5, 명령 / run 1.8 ms다.
- §5.6에서 reset step이 줄어 GEMM 하한이 약 0.56 ms 줄었다.
- **상한 몇 가지:** ALU를 32 lane으로 하면 −1.55 ms, inp + wgt + STORE를 모두 숨기면 약 −4.5 ms다.

### 5.8 ALU rq 결과를 acc에도: conv requantize 3단계 → 1단계 (12-10, [evta_alu_rqacc.md](evta_alu_rqacc.md))

**왜:** residual add가 붙은 1×1 conv는 add 전에 conv 합(int32)을 acc 안에서 int8로 바꾼다. ALU SHR, MAX −128, MIN 127 세 단계이고, 각 단계가 tile 전체를 한 번씩 읽고 쓴다. ALU의 rq(반올림, shift, clip)는 결과를 out에만 써서 이 자리에 쓸 수 없었다. Resnet50Tv 2b에서 ALU 3.1 ms의 대부분이 이것이다(§5.7).

**어떻게:** ALU 명령의 빈 bit 하나를 `rq_acc`로 했다. 켜면 rq한 int8을 sign-extend해 acc에도 쓴다. vtalib-systolic은 판 이름에 `_rqa`가 있으면 SHR 한 단계 + rq clip [lo0, hi0] + `rq_acc`로 낸다. 값이 같으므로 출력 byte가 같다. HLS C 시뮬레이션(무작위 프로그램 60개)과 vtalib 시뮬레이터(396개 경우)로 확인했다.

**하드웨어 쪽 대안과 견준 것:** 자르기(MAX / MIN)를 소프트웨어에서 그냥 빼면(`EVTA_TIME_NO_CONV_CLIP=1`) 같은 속도에 ImageNet val 50,000장 75.29 → 75.30 %로 정확도도 같았다. 하지만 Glow의 int8 모델과 byte가 달라져 하드웨어 쪽을 택했다.

**single(2b + `_rqa`, 398.1 / 572.3 MHz):** 2b와 같은 옵션에 `RQACC=1`. 배선이 두 번 끝나지 않아(혼잡) 세 번째 전략(`Performance_ExtraTimingOpt`)으로 맞췄고, MMCM을 1.2 % 낮췄다.

| 모델 | 2b<br>ms | `_rqa`<br>ms | 차이<br>% |
|---|---|---|---|
| Resnet50Tv | 21.32 | **19.70** | −7.6 |
| Resnet50(Caffe2) | 21.93 | 20.36 | −7.2 |

- 1장 ms = `run_prof.sh -n 25`의 전체 시간 / 횟수(표 §0과 같은 방식), 번갈아 2번. 7개 모델 EVTA conv dump 1,267개가 2b와 같다.

## 6. EVTA 4개 처리량의 변화

EVTA 4개에 bundle copy 4개를 동시에 돌린다(OMP 1, copy마다 CPU 1코어). multi4에는 32 × 16 / 32 × 32 GEMM을 넣지 못했다. K2 / 2b EVTA 하나가 DSP 589개인데, 이 보드는 고장 난 row Y219 아래에 DSP 1,044개, 위에 1,440개뿐이다.

| 단계 | 판 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | Resnet50Tv<br>fps | GOPS | DPU S 대비<br>% |
|---|---|---|---|---|---|---|
| 처음<br>(Caffe2 모델, 11-06) | `_4evta_sa_400mhz_rq` | 4 × 256 | 400 / 400 | (46.4) | (379) | (58) |
| torchvision 모델<br>(11-22) | `_4evta_sa_400mhz_rq` | 4 × 256 | 400 / 400 | 52.9 | 433 | 66 |
| CPU 일을 EVTA로<br>(11-24) | `_amul` hp322 | 4 × 256 | 400 / 400 | 56.6 | 463 | 71 |
| 호출마다 CPU 시간,<br>int8 입력, 1×1 weight 한 LOAD<br>(11-25 / 26) | `_amul_dw` hp304 | 4 × 256 | 400 / 400 | 57.8 | 473 | 72 |
| RTL DMA,<br>HP 포트 AFI QoS<br>(12-02) | `_amul_dw_dma2`<br>hp333 | 4 × 256 | 395.8 / 395.8 | 64.0 →<br>70.1 | 573 | 88 |
| GEMM 2배 클럭<br>(12-03 / 04) | `_2clk_dma2` | 4 × 512 | 262.5 / 525 | 77.7 | 635 | 97 |
| GEMM 비동기 다리 g2a<br>(12-07) | `_2clka9_dma2`<br>hp333 | 4 × 512 | 309.8 / 445.2 | 70.0 →<br>74.1 | 606 | 93 |
| ring 좁혀 다시 빌드 g2b<br>(12-07, multi4 기본) | `_2clka9_dma2`<br>`_bn_hp313` | 4 × 512 | 360.0 / 495.0 | 79.9 | 653 | 100 |
| 지금 vtalib으로 다시 빌드,<br>copy들이 각자 돎 (12-09, §6.2) | g2b | 4 × 512 | 360.0 / 495.0 | 80.6 →<br>81.6 | 667 | 102 |
| g2b에서 찾은 schedule<br>(12-09, §6.3) | g2b | 4 × 512 | 360.0 / 495.0 | 83.4 | 682 | 104 |
| ALU rq 결과를 acc에도<br>(12-10, §6.4), HP 282 | `..._rqa_..._hp282` | 4 × 512 | 360.0 / 495.0 | 84.8 | 693 | 106 |
| 같은 회로, HP 333<br>(배치 다시, §6.4) | `..._rqa_..._hp333` | 4 × 512 | 360.0 / 495.0 | 86.4 | 706 | 108 |
| **같은 배치, 클럭 350 / 525**<br>**(§6.4)** | `..._rqa_..._350mhz_g525_..._hp333` | **4 × 512** | **350.0 / 525.0** | **89.2** | **729** | **112** |
| (참고) EVTA 3개 p2c2<br>(12-04) | `_3evta_amul_p2c2_dma2` | 3 × 1,024 | 379.2 / 379.2 | 80.7 | 660 | 101 |

- **열:** fps = copy 수 × 1000 / copy 하나의 1장 ms, GOPS = 8.178 GOP × fps, DPU S 대비 = fps / 79.92. 클럭당 MAC은 밖 클럭 기준(GEMM 클럭을 밖의 2배로 셈).
- **처음 줄:** Caffe2 Resnet50의 4 copy 85.68–86.26 ms(stream 켬, 느린 쪽)다. 그때 multi4 copy의 모델이 뒤섞여 있어 괄호로 적었다(아래).
- **top-1:** EVTA 4개 모두 conv dump가 single과 같아 ImageNet val 76.15 → 75.29 %(−0.86 %p)다. p2c2는 x를 −127로 잘라 출력이 조금 달라 재지 않았다.
- **측정:** 12-02부터 `m4perf.sh`(PC cross build `_pcsysuop`, int8 입력), 판을 번갈아 2번 평균, 보드에 다른 사용자가 없을 때. 12-07까지는 추론마다 4개가 함께 출발했다(barrier). 12-09 줄은 §6.2, §6.3. 그 앞은 [evta_dpu_compare.md](evta_dpu_compare.md) §6.4–6.5, [mobilenetv2_optimize_sw_hw_allmodels.md](mobilenetv2_optimize_sw_hw_allmodels.md) §8.
- **p2c2 EVTA 3개는 MAC이 1.5배(3,072)라 같은 MAC 비교가 아니다.** multi4에는 p2c2가 DSP 때문에 들어가지 않는다.

### 6.1 EVTA 4개를 같이 돌리면 copy마다 느려진다 (11-06, §7.19 ⑧)

- **CMA:** copy마다 weight를 VTA buffer에 올리면 4 × 25.6 MB = 102 MB가 되어 128 MB CMA에 들어가지 않았다. 그래서 load_module의 상수 buffer를 내용이 같으면 process 안에서 하나로 공유한다(`VTAConstBufferAlloc`, `EVTA_CONST_SHARE=0`이면 copy마다).
- **함께 찾은 결함 둘:** 새 main의 PNG 읽기가 단일 main과 달랐다(RGB 순서, `MODEL_PNG_REVERSE`로 맞춤). systolic vtalib `conv_kernel`에서 마지막 thread의 bias가 물리 acc(2048) 밖에 LOAD됐다(multi buffer에서만 드러남).
- **경쟁(`MULTI_MASK`로 EVTA 조합별로 잼, Caffe2 rq multi4):**

| 돌린 EVTA | copy별<br>ms | 혼자 대비<br>ms |
|---|---|---|
| 하나씩 (0, 1, 2, 3) | 83.12 / 83.28 / 83.31 / 83.27 | |
| 0+1, 0+2, 0+3, 1+3, 2+3 | 83.95–84.22 | +0.85–0.95 |
| 1+2 | 84.56 / 84.53 | +1.25 |
| 0+1+2+3 | 85.65 / 86.25 / 86.24 / 85.79 | +2.5 / +2.95 |

- 어느 쌍이든 약 +0.9 ms다. DDR controller를 같이 쓰기 때문이다. 1+2만 0.35 ms가 더 붙는다. HP1과 HP2가 DDR port 4를 같이 쓰는 구조와 맞다. 그래서 12-02부터 3개 이상 EVTA 판에서는 HP AFI QoS를 0,7,7,0으로 둔다(`EVTA_AFI_QOS`, [evta_dma.md](evta_dma.md) §8).
- 한 추론의 EVTA DRAM 전송은 86.6 MB(weight 42.5, inp 30.5, out 12.1)다. EVTA 하나 평균 약 1 GB/s라 DDR 대역에는 한참 못 미친다. 대역이 아니라 load 구간의 latency가 경합으로 늘어나는 것이다.
- **multi4 copy 모델이 섞여 있었다(11-22에 찾음):** `MultiEVTAResnet50Test`의 copy가 torchvision 모델로 만들어져 있었다(분류 281 (0.832588) = `Resnet50TvTest`). 11-26에 지금 컴파일러로 모두 다시 만들었다.

### 6.2 copy들이 서로 기다리지 않게 (12-09)

**왜:** multi main은 추론마다 copy 넷을 barrier에서 함께 출발시켰다. 그러면 매 장 가장 느린 copy가 속도를 정한다. DPU의 multi thread 측정은 thread들이 각자 돈다. 그래서 각자 돌기(`MULTI_FREE=1`, 11-24에 넣은 변수)를 기본으로 바꿨다. `MULTI_FREE=0`이면 전처럼 barrier다. 계산은 그대로라 출력 byte가 같다(분류 281 (0.832588), 틀린 장 0).

**g2b에서 copy 하나의 시간(Resnet50Tv, 12-09 저녁, `MULTI_MASK`로 EVTA 조합별):**

| 같이 돈 EVTA | copy 하나<br>ms |
|---|---|
| 하나씩 (0, 1, 2, 3) | 46.63–46.89 |
| 둘 | 46.94–47.03<br>(1+2만 47.41–47.52) |
| 셋 | 0+1+3 47.7, 0+2+3 47.75,<br>0+1+2 48.38, 1+2+3 48.5 |
| 넷, barrier | 50.0 |
| 넷, 각자 | 49.03–49.17 |

- 혼자 46.6 ms의 99 %가 EVTA run이다(GEMM 하한 34.9, ALU 3.4, 전송 / 명령 7.8 ms). 넷일 때 run마다 EVTA 시간은 2–5 % 늘고(754 → 771–791 µs, EVTA 0과 3이 가장 느림), barrier일 때는 그 위에 서로 기다리는 시간이 붙는다.
- HP1과 HP2(EVTA 1과 2)는 DDR 포트 4를 같이 쓴다. 1과 2가 함께 있는 조합이 늘 더 느린 것과 맞다(§6.1과 같은 모양).

**처리량(지금 vtalib으로 다시 빌드한 실행 파일 `_pcsysO`, copy당 100장, 둘을 번갈아 3번):**

| 모델 | barrier<br>fps | 각자<br>fps | 차이<br>% | 각자<br>GOPS | 각자 copy 하나<br>ms |
|---|---|---|---|---|---|
| Resnet50Tv | 80.6 / 80.5 / 80.6 | **81.2 / 81.6 / 81.9** | **+1.2** | **667** | 49.04 |
| Resnet50(Caffe2) | 79.9 / 79.9 / 79.7 | 81.0 / 81.2 / 81.0 | +1.6 | 663 | 49.34 |

- 12-07의 79.9 fps(12-02 실행 파일 `_pcsysuop`, barrier)에서 지금 vtalib으로 다시 빌드해 80.6 fps(+0.8 %), 각자 돌아 81.6 fps(+1.2 %)가 됐다.
- copy당 25장으로 재면 각자 80.0–81.6 fps(평균 80.7)로 더 흔들린다. 끝에 copy들이 다른 시각에 끝나는 몫이 커서다. 그래서 100장 값을 쓴다.
- **남은 것:** 혼자 46.6 ms와 각자 49.0 ms의 차이 2.4 ms가 4개 경쟁분이다. 목표 3(copy 47.6 ms)까지는 1.4 ms다.

### 6.3 multi4 bundle을 g2b에서 찾은 schedule로 (12-09)

**왜:** multi4 bundle은 11-26에 만든 것이라 그 뒤 `VTASchedules.h`에 넣은 schedule(B와 2b에서 찾음)이 빠져 있었다. 23개 conv 모양 가운데 8개가 달랐다. 하지만 single 목록은 32 × 32 GEMM과 큰 buffer에서 찾은 값이라, 16 × 16 GEMM에 buffer가 작은 g2b에서 가장 빠르다는 보장이 없다.

**어떻게:**
1. 실행할 때 schedule을 바꾸는 `EVTA_SCHED`로 먼저 견줬다(copy당 100장, 번갈아 3번).
2. g2b에서 4개를 같이 돌리며 23개 모양을 다시 찾았다(`sched_search.py`, [evta_sched_search.md](evta_sched_search.md) §6).
3. 찾은 값을 `VTASchedules.h` 끝의 multi 목록에 넣었다. model-compiler `-vta-sched-multi`일 때만 single 목록보다 먼저 쓴다. `gen_multi4_bundles.sh`가 이 옵션을 넘긴다.

| schedule (`EVTA_SCHED`) | Resnet50Tv<br>fps |
|---|---|
| 11-26 bundle | 82.1 / 82.2 / 82.2 |
| single 목록 | 82.9 / 82.9 / 83.1 |
| g2b에서 찾음 | 83.8 / 83.6 / 83.4 |

**바뀐 모양(multi 목록):**

| 모양<br>H, W, C → KN, K, s | 11-26 bundle | multi 목록 | 탐색<br>ms |
|---|---|---|---|
| 56, 56, 64 → 256, 1, 1 | 2, 8, 56 | 2, 4, 28 | 4.92 → 4.56 |
| 56, 56, 256 → 512, 1, 2 | 2, 2, 28 | 2, 4, 28 | 1.68 → 1.52 |
| 56, 56, 256 → 128, 1, 1 | 2, 8, 56 | 2, 8, 28 | 1.10 → 0.99 |
| 28, 28, 512 → 256, 1, 1 | 2, 14, 28 | 2, 14, 7 | 1.06 → 0.95 |
| 28, 28, 128 → 128, 3, 1 | 2, 14, 28 | 2, 28, 28 | 2.97 → 2.89 |
| 28, 28, 128 → 512, 1, 1 | 2, 7, 28 | 2, 28, 7 | 3.26 → 3.21 |
| 56, 56, 64 → 64, 3, 1 | 2, 8, 56 | 2, 7, 28 | 3.10 → 3.05 |
| conv0 pack 115, 112, 48 → 64, 4, 1 | 2, 16, 16 | 1, 8, 28 | 2.78 → 2.70 |

- 열의 schedule은 (가상 thread 수, tile 높이, tile 폭)이다. 탐색 ms는 copy 넷의 conv 문장 시간 중앙값이다.
- conv0는 1,16,28이 조금 더 빨랐다(2.69 ms). 하지만 입력 tile이 multi inp SRAM의 반(1024 entry)을 넘어 컴파일러가 conv0 pack을 쓰지 않고 느린 zero-fill conv로 간다(`getConv0Pack`). 그래서 같은 빠르기의 1,8,28을 넣었다.

**결과(다시 만든 bundle `_pcsysS` 대 11-26 bundle `_pcsysO`, copy당 100장, copy들이 각자 돎, 번갈아 3번):**

| 모델 | 11-26 bundle<br>fps | 새 bundle<br>fps | 차이<br>% | GOPS |
|---|---|---|---|---|
| **Resnet50Tv** | 81.8 / 82.3 / 81.6 | **83.6 / 83.3 / 83.3** | **+1.8** | **682** |
| Resnet50(Caffe2) | 80.9 / 80.9 / 81.0 | 82.5 / 82.6 / 82.6 | +2.0 | 675 |

- **검증:** 세 모델 모두 bundle에서 바뀐 것은 conv 호출의 schedule 숫자뿐이고 weights는 byte 단위로 같다. copy 0의 EVTA conv dump(`EVTA_DUMP_CONV`)가 11-26 bundle과 같다(Resnet50Tv 106개, Resnet50 106개, differ 0). 분류 결과와 틀린 장 0도 같다.
- Resnet18도 3×3 56×56×64 모양이 같아 함께 바뀌었다(dump 40개 같음, 218.0 → 220.3 fps, +1.1 %).
- **찾은 결함:** `gen_multi4_bundles.sh`의 Caffe2 Resnet50 줄이 한 장 profile에 `-vta-round-shift` 없이 남아 있었다. 11-26 bundle은 손으로 single과 같게 만든 것이었다. single과 같게(200장 profile, `-vta-round-shift`) 고쳤다.
- **남은 것:** 목표 ②(83.9 fps), ③(84.0 fps)까지 copy당 약 0.3 ms(0.6 %)다.

### 6.4 multi4에 ALU rq 결과를 acc에도 (12-10, [evta_alu_rqacc.md](evta_alu_rqacc.md))

§5.8과 같은 하드웨어 변경을 multi4 g2b에 넣었다(`RQACC=1`, 나머지 옵션은 g2b와 같음).

**빌드:**
- 처음 빌드(g2bq)는 Y219 행을 지나는 net이 51개(g2b 30개)였다. RapidWright 우회 뒤 41 sink가 남아 판을 쓸 수 없었다.
- 같은 합성 결과에서 배치 지시어만 바꿔 여러 갈래를 돌렸다. `ExtraTimingOpt`(g2bqt)가 배선 뒤 EVTA −0.152 ns(`store_3` 제어 레지스터 응답이 행을 넘는 경로 2곳)였다.
- 배선 뒤 phys_opt로 세 클럭을 맞췄다. 그때 행으로 들어간 HP net 5개는 RapidWright로 다시 옮겼다.
- 그 우회 때문에 HP 클럭만 333 → 281.7 MHz로 낮췄다(g2b는 313 MHz). 이 판(hp282)으로 먼저 목표를 넘었다.
- 같은 합성 결과로 배치 지시어를 바꾼 다른 갈래를 끝까지 돌렸다. `AltSpreadLogic_high`(g2bqh)가 RapidWright 뒤 남은 sink 0, 클럭을 하나도 낮추지 않고 맞았다. EVTA +0.004, GEMM +0.030, HP(333 MHz) +0.012 ns였다. 이 판(hp333)이 multi4 기본이다.
- 두 판 모두 Y219 검사와 `stuckchk.py`가 0이다.

**결과**(copy들이 각자 돎, Resnet 계열 copy당 100장, 나머지 25장, 세 판을 번갈아 3번):

| 모델 | g2b<br>HP 313<br>fps | `_rqa`<br>HP 282<br>fps | **`_rqa`**<br>**HP 333**<br>**fps** | g2b 대비<br>% |
|---|---|---|---|---|
| **Resnet50Tv** | 83.4 | 84.8 | **86.4** | **+3.5** |
| Resnet50(Caffe2) | 82.6 | 84.0 | 85.7 | +3.7 |
| Resnet18 | 220.3 | 222.3 | 224.0 | +1.7 |
| VGG16 CIFAR-10 | 652.5 | 637.4 | 665.4 | +2.0 |

- copy 0의 EVTA conv dump(7개 모델 635개)가 g2b와 같고, 4개 copy 모두 틀린 장이 0이다.
- HP 282 판은 자르기를 뺀 상한(+3.2 %)보다 작았다. HP 클럭을 10 % 낮춘 몫이었다(전송이 많은 VGG16은 느려졌다). HP 333 판은 상한에 닿는다.

**클럭 올리기(350 / 525):** multi4 GEMM 클럭은 g2a / g2b부터 495 MHz에 머물렀다(g2a의 550 목표는 −0.277 ns). HP 333 판의 배치 / 배선을 그대로 두고 MMCM만 바꿔 다시 쟀다(`retarget.tcl`: DIV 1, MULT 10.5, EVTA 분주 3.0, GEMM 분주 2; 2clka max delay도 새 GEMM 주기로). GEMM −0.033 ns가 배선 뒤 phys_opt 한 번으로 0.000이 됐다. Y219 검사와 `stuckchk.py` 0. 같은 방법으로 344 / 537.5(−0.027)와 338.5 / 550(−0.070)은 못 맞췄다.

| 모델 | 360 / 495<br>fps | **350 / 525**<br>**fps** | 차이<br>% |
|---|---|---|---|
| **Resnet50Tv** | 86.2 | **89.2** | **+3.5** |
| Resnet50(Caffe2) | 85.4 | 88.3 | +3.4 |
| Resnet18 | 223.9 | 234.7 | +4.8 |
| VGG16 CIFAR-10 | 663.0 | 668.8 | +0.9 |

- 번갈아 3번. conv dump(635개)가 g2b와 같다. EVTA 클럭이 3 % 낮아도 GEMM이 copy 시간의 3 / 4이라 그대로 빨라진다. 이 판이 multi4 기본이다.
- **550 MHz 시도(모두 실패):** `FREQ=340 GFREQ=550`으로 다시 빌드(`m4_build.sh g5`; HLS 목표 클럭은 `FREQ`와 상관없어 HLS IP는 그대로)하고, 같은 opt dcp로 여섯 갈래를 동시에 돌렸다(EVTA 340.0 / GEMM 552.4 MHz).

| 갈래 | 방식 | GEMM WNS | Y219 |
|---|---|---|---|
| g5i | incremental, 참조 `routed_mg2bqh.dcp`(일치 기준 통과, 실제로 incremental) | −0.119 ns | 통과 |
| g5r | incremental, 참조 `rs_mg2bqh.dcp` | – | 참조 dcp의 WNS가 −9999(RapidWright가 쓴 dcp)라 일반 흐름 → g5n과 같아 멈춤 |
| g5e | Explore | −0.070 ns | 실패(고장 셀 8) |
| g5t | ExtraTimingOpt | −0.190 ns | 실패(고장 셀 16) |
| g5 | AltSpreadLogic_high | 최종 −2.289 ns | – |
| g5n | ExtraNetDelay_high | 배선 직후 −0.045, RapidWright 뒤 −1.857 ns | 실패(고장 셀 37, 행 PIP 61) |

- g5i를 맞추려면 GEMM을 약 518 MHz로 낮춰야 해 350 / 525보다 못하다. multi4 GEMM 클럭은 525 MHz에서 멈춘다.


## 7. DPU S와 견주기 (목표 2, 3)

| 구성 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | 1장<br>ms | fps | GOPS | 가동률<br>% | top-1 float → int8<br>% (%p) | DPU S 대비<br>fps % |
|---|---|---|---|---|---|---|---|---|---|
| DPU S<br>(B4096 1개, 1 thread) | 2,048 | 281 / 562 | 1,151 | 12.5 | 79.9 | 655 | 57 | 76.1 → 76.0<br>(−0.1) | 100 |
| EVTA 1개<br>2b `_rqa` | 2,048 | 398.1 / 572.3 | 1,172.0 | 19.70 | 50.8 | 415 | 35 | 75.54 → 75.50<br>(K2 → 2b, val 10,000장) | 64 |
| **EVTA 4개**<br>**g2b `_rqa` 350 / 525** | 4 × 512 | 350.0 / 525.0 | 1,075.1 | 44.84 | **89.2** | **729** | **68** | 76.15 → 75.29<br>(−0.86) | **112** |
| **목표** | | | | 47.48 | **84.25** | **689** | | | **105** |

- **열:** DPU 수치는 AMD Model Zoo 3.0 표(`pt_resnet50_imagenet_224_224_8.2G`, ZCU102 `3* DPUCZDX8G B4096 @ 281MHz`의 Single Thread)다. DPU의 1장 ms는 1000 / 79.92다. DPU의 GOPS는 8.2 GOP, 우리는 bundle의 8.178 GOP로 셈했다. EVTA 4개의 1장 ms는 copy 하나의 시간(4 × 1000 / fps)이다. EVTA 4개 peak = 4 × 256 MAC × 2 × GEMM 클럭(525.0 MHz).
- **top-1:** ImageNet val. EVTA 1개 2b 줄은 weight −128을 자른 판이라 val 앞 10,000장에서 자르지 않은 K2 판과 견준 값이다. 그 10,000장의 float는 재지 않았다.
- **목표 줄:** DPU S 655.3 GOPS × 1.05 = 688.1 → 689 GOPS. 우리 8.178 GOP로 84.25 fps, copy 하나 4,000 / 84.25 = 47.48 ms다. 지금 44.84 ms로 2.64 ms 앞선다.

**읽을 것**
- **같은 MAC 수의 처리량은 우리가 11.3 % 많다(GOPS 111.3 %, fps 111.6 %).** 가동률도 우리가 높다(68 대 57 %). 밖 클럭은 우리가 높고(350 대 281 MHz), GEMM 클럭은 DPU가 높다(525 대 562 MHz).
- **같은 MAC 수의 1장 지연은 DPU S가 1.6배 빠르다.** EVTA 1개 2b는 GEMM 밖의 시간(전송, 명령)이 커서 가동률이 35 %다(§5.7).
- **목표 2, 3을 이뤘다.** 더 줄일 후보는 §8에 있다.

## 8. 남은 것: 더 줄일 후보

| 후보 | 내용 | 예상 | 비고 |
|---|---|---|---|
| ~~multi4 실행 파일을 지금 vtalib으로, copy들이 각자 돌기~~ | 12-09에 했다(§6.2): 79.9 → 81.6 fps | +2.1 % | 끝남 |
| ~~multi4 bundle을 g2b에서 찾은 schedule로~~ | 12-09에 했다(§6.3): 81.9 → 83.4 fps | +1.8 % | 끝남 |
| ~~schedule 두 번째 탐색~~ | 12-10: 새 bundle에서 다시 찾았다. conv 문장 합 46.61 → 46.49 ms(0.26 %)로 잡음 안이라 넣지 않았다 | 수렴 | 끝남 |
| ~~residual conv의 ALU 단계~~ | 12-10: ALU `rq_acc`로 conv requantize 3단계 → 1단계(§5.8, §6.4): 83.4 → 86.4 fps | +3.5 % | 끝남 |
| ~~multi4 `_rqa`의 HP 클럭~~ | 12-10: 배치를 여러 갈래로 돌려 HP 333 MHz 판(§6.4): 84.8 → 86.4 fps | +1.9 % | 끝남 |
| 4개 동시 경쟁 줄이기 | g2b에서 혼자 46.6, 4개 각자 49.0 ms(§6.2). HP1 + HP2 쌍이 가장 느리다. HP 포트 / QoS / outstanding, DRAM byte(1장 74 MB) 줄이기 | 경쟁분 2.4 ms 가운데 일부 | 재 봤음 |
| 다음 그림의 CPU 일을 이번 그림의 EVTA와 겹치기 | copy마다 1장에 CPU 일(호출마다 bundle, ReplayBegin, 시작)이 약 1.1 ms 있다 | 최대 약 −2 % | runtime |
| **multi4에 O2만(16 × 32, DSP 패킹)** | 16 × 16 배열의 DSP 하나에 weight 둘을 넣어 출력 블록 짝을 한 step에. DSP는 지금과 같은 수라 multi4에 들어갈 수 있다. 0단계 추정으로 Resnet50Tv EVTA run 합 −39 %(16 × 32) | 처리량 +10–20 %<br>(추정, 밖 시간 때문에 GEMM 몫보다 작음) | 하드웨어 빌드.<br>MAC이 DPU S의 2배가 된다.<br>weight −127 |
| EVTA 1개 2b의 GEMM 밖 줄이기 | 전송 숨기기(최대 −4.5 ms), 명령 / run 줄이기 | 1장 19.7 → 15–17 ms | 1장 지연을 DPU S에 가깝게 |
| 한 장을 EVTA 4개로 | 층마다 출력 채널을 나눔 | 1장 지연 | runtime |

- 예상 열은 후보마다 단위가 달라 칸에 단위를 적었다.
- **MAC을 늘리는 길:** multi4 O2(16 × 32)는 DSP를 늘리지 않고 MAC을 2배로 한다. 같은 MAC 비교는 아니게 된다.

## 9. 작업 중 발견하고 고친 결함

| 결함 | 증상 | 고친 곳 |
|---|---|---|
| CPU `relu`가 `v *= 2`로 scale을 맞춤 | 64 이상이 음수로 넘어감 | generic `relu`, 127에서 자름 (§3.1) |
| bias entry가 thread 1의 acc를 덮음 | VGG16 conv0 오답(HLS, 시뮬레이터) | 두 vtalib `conv_kernel` (§3.4) |
| multi buffer에서 마지막 thread의 bias가 acc 밖 | systolic multi4 오답 | systolic `conv_kernel` (§6.1) |
| multi main의 PNG 읽기 RGB 순서 | multi4 copy 분류가 다름 | `MODEL_PNG_REVERSE` (§6.1) |
| multi4 copy가 다른 모델로 만들어짐 | `MultiEVTAResnet50Test` = torchvision 모델 | bundle 다시 만듦 (§6.1) |
| 첫 conv bias에 반올림 항이 빠짐 | ImageNetV2 44.66 % | `VTASave.cpp`, [evta_calib_images.md](evta_calib_images.md) |
| replay가 다른 conv의 기록을 쓸 때 weight clip을 건너뜀 | 2b(소프트웨어 clip) 한 채널 오답 | 하드웨어 clip(`_o2pkh`), [evta_gemm_32x32.md](evta_gemm_32x32.md) §4 |
| O2 첫 vtalib: bias 재사용 꺼짐, stride 2 LOAD, 홀수 커널 GEMM 둘 | O2가 오히려 느림 | vtalib (f, f + nP) 짝, [evta_gemm_32x32.md](evta_gemm_32x32.md) §4 |

## 10. 재현과 단계별로 끄는 방법

```bash
cd vtabundles_xcmpl
sudo /bin/sh -c "hw/script/run_prof.sh -s _systimed -r Resnet50TvTest Resnet50Test"   # 1장, 1코어, single SYS_BIN(2b)
sudo /bin/sh -c "hw/script/run_prof.sh -s _sysprof -r Resnet50TvTest"                 # EVTA 호출별
sudo /bin/sh -c "hw_multievtax4/script/run_prof.sh -s _sysprof -n 25 -l -r MultiEVTAResnet50TvTest"
```

- 끄는 방법은 세 종류다. `-vta-*`는 번들 생성(`model-compiler`) 옵션이라 번들을 다시 만들어야 한다. `EVTA_*`는 실행할 때 주는 환경변수다(`sudo /bin/sh -c "EVTA_X=0 hw/script/run_prof.sh ..."`). 하드웨어 단계는 `BIN=<비트스트림>`이다. 자세한 절차는 [resnet18_optimization.md](resnet18_optimization.md) §9.2–§9.5에 있다.

| 단계 | 끄는 방법 | 종류 |
|---|---|---|
| res2_0 residual (§3.1) | `-vta-fuse-residual=false` | 번들 |
| schedule (§3.2, §4, §5.2) | `EVTA_SCHED='<모양>:<vt>,<tileH>,<tileW>'` | 실행 |
| fc EVTA (§3.3) | `-vta-evta-fc=false` | 번들 |
| conv0 입력 겹침 (§3.5) | `EVTA_INPUT_STREAM=0` | 실행 |
| DMA 묶기 (§3.6) | `EVTA_CONV_BURST=0` | 실행 |
| avgpool EVTA (§4) | `-vta-evta-avgpool=false` | 번들 |
| LOAD 앞당기기 (§4) | `EVTA_LOAD_AHEAD=0` | 실행 |
| 1×1 weight 한 LOAD (§4) | `EVTA_WGT_FIT=0` | 실행 |
| uop LOAD 합치기 (§5.1) | `EVTA_UOP_MERGE=0` | 실행 |
| bias 재사용 (§5.2) | `EVTA_BIAS_KEEP=0` | 실행 |
| K2 짝 (§5.3) | `EVTA_K2=0` | 실행 |
| O2 짝 (§5.4) | `EVTA_O2=0` | 실행 |
| 두 반쪽 명령 하나, 커널 수 2배 (§5.5) | `EVTA_O2_MERGE=0`, `EVTA_O2_NF2=0` | 실행 |
| reset uop 하나 (§5.6) | `EVTA_O2_RESET=0` | 실행 |
| HP 포트 QoS (§6.1) | `EVTA_AFI_QOS=7,7,7,7`(모두 같게) | 실행 |
| copy들이 각자 돎 (§6.2) | `MULTI_FREE=0`(추론마다 barrier) | 실행 |
| multi schedule (§6.3) | `SCHED_MULTI=0 gen_multi4_bundles.sh`(model-compiler `-vta-sched-multi` 없이) | 번들 |
| ALU rq 결과를 acc에도 (§5.8, §6.4) | `EVTA_RQ_ACC=0`(`_rqa` 판에서 SHR / MAX / MIN으로), 또는 `_rqa`가 아닌 판 | 실행 / 비트스트림 |
| 하드웨어 판 (§5, §6) | `BIN=<비트스트림>` | 비트스트림 |

- 판 이름과 보드 경로: [evta_hw_versions.md](evta_hw_versions.md). EVTA 4개 측정 스크립트 `m4perf.sh`는 PC의 `build/g2clk/`에 있다(git에 없음).

## 11. 결과

**Resnet50의 세 결과(2026-12-10).**
- **호환 모델:** DPU S가 600 GOPS를 넘는 Model Zoo 모델 52개 가운데 ResNet50을 같은 float 모델(torchvision `IMAGENET1K_V1`)로 EVTA에서 돌린다. 1개다.
- **속도:** EVTA 4개로 **729 GOPS**(89.2 fps)다. 목표 689 GOPS(DPU S 655.3 GOPS의 105 %)를 넘었다(DPU S의 111.3 %). 시작(433 GOPS)의 1.68배다.
- **DPU S + 5 %:** 같은 MAC 수(2,048)로 89.2 대 79.92 fps, **111.6 %**다.

| 결과 | 목표 | 구성 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | 1장<br>ms | fps | GOPS | top-1 float → int8<br>% (%p) | 달성 |
|---|---|---|---|---|---|---|---|---|---|
| (시작) | – | EVTA 1개, Caffe2 Resnet50,<br>residual 하나 · fc · avgpool은 CPU | 256 | 400 / 400 | 160.27 | 6.2 | 51 | 57.50 → 44.66<br>(−12.84) | – |
| (DPU S) | – | B4096 1개, 1 thread | 2,048 | 281 / 562 | 12.5 | 79.9 | 655 | 76.1 → 76.0<br>(−0.1) | – |
| ① 호환 모델 | 1개 이상 | EVTA 1개(2b `_rqa`, 32 × 32),<br>torchvision ResNet50 | 2,048 | 398.1 / 572.3 | **19.70** | 50.8 | 415 | 75.54 → 75.50<br>(K2 → 2b, val 10,000장) | **달성**<br>(1개) |
| ② 속도 | 689 GOPS<br>(DPU S × 1.05) | EVTA 4개(multi4 g2b `_rqa`) | 4 × 512 | 350.0 / 525.0 | 44.84 | 89.2 | **729** | 76.15 → 75.29<br>(−0.86) | **달성**<br>(111.3 %) |
| ③ DPU S + 5 % | 84.0 fps<br>(105 %) | EVTA 4개(multi4 g2b `_rqa`) | 4 × 512 | 350.0 / 525.0 | 44.84 | **89.2** | 729 | 76.15 → 75.29<br>(−0.86) | **달성**<br>(111.6 %) |

- **열:** 클럭당 MAC = 밖(데이터) 클럭 한 번의 곱셈-덧셈 수. GEMM이 자기 클럭에서 도는 판은 GEMM 클럭을 밖의 2배로 보고 GEMM 배열 MAC × 2로 적었다(실제 비 1.44 / 1.38). EVTA 4개 줄의 1장 ms는 copy 하나의 시간(4 × 1000 / fps)이다. GOPS = 8.178 GOP × fps(DPU는 8.2 GOP).
- **top-1:** 시작 줄은 Caffe2 Resnet50, ImageNetV2 10,000장, 정확도 고침 전의 값이다(고친 뒤 52.92 %). 나머지는 ImageNet val(DPU와 같은 셋)이다. 속도를 위한 단계는 모두 EVTA 출력 byte가 이전과 같았다. 2b의 weight −127만 출력을 바꾼다.
- **가동률:** EVTA 4개 729 / 1,075.1 GOPS = 68 %, EVTA 1개 415 / 1,172.0 GOPS = 35 %, DPU S 57 %.
- **측정:** 2026-12-07 ~ 09, 보드에 다른 사용자가 없을 때 판을 번갈아 2번 평균(EVTA 1개 `run_prof.sh -n 25` × 4, int8 입력). EVTA 4개는 12-10 `run_prof.sh -s _pcsysO -n 100`(copy들이 각자 돎), g2b와 번갈아 3번 평균(§6.4). bitstream: EVTA 1개 `..._sa_amul_dw_rqa_2clka9_dma2_w2_398mhz_g572_bn_k2_o2pkh_rq.bin`, EVTA 4개 `..._4evta_sa_amul_dw_rqa_2clka9_dma2_350mhz_g525_bn_hp333_rq.bin`(둘 다 2026-12-10부터 `SYS_BIN`).
