# Resnet18 throughput 최적화: EVTA 4개 600 GOPS 넘음

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

ZCU102 위 EVTA(VTA 계열 int8 NPU)와 NEST-C로 Resnet18 1장을 줄인 과정을 정리했다. 시작은 134.8 ms(HLS GEMM 333 MHz, conv0은 CPU float)였다. 소프트웨어와 systolic 400 MHz로 **23.3 ms**(1코어), 그 뒤 **22.15 ms**(`_alux3` 400 MHz, 45.1 fps)가 됐다.
그 뒤(11-28 ~ 12-08) GEMM을 하드웨어로 키워(RTL DMA, GEMM 2배 클럭, 32 × 16 GEMM, 32 × 32 GEMM 2b) **8.97 ms**(111.5 fps), EVTA 4개 **215.4 fps(797 GOPS)**가 됐다(§5.1, §6). 12-09 ~ 10에는 multi4 copy들이 각자 돌게 하고, multi4 schedule을 다시 찾고, ALU가 requantize 결과를 acc에도 쓰게 했다(`_rqa`). multi4 클럭도 350 / 525 MHz로 바꿨다. 그 결과 EVTA 1개 8.74 ms(114.5 fps), EVTA 4개 **234.7 fps(868 GOPS)**다(§5.3, §6). 12-11에는 conv0 + maxpool도 32 × 32 짝을 쓰게 해 EVTA 1개 **7.64 ms**(130.9 fps)다(§5.4). 정확도는 그대로다. 단계마다 왜 바꿨는지, 어떻게 바꿨는지, 얼마나 줄었는지, 어떻게 검증했는지를 적었다.

## 목표와 지금 결과: EVTA 4개로 600 GOPS를 넘었다

**우리 목표는 세 가지다:**
1. **모델 1개 개발:** Resnet18(이 문서)과 MobileNetV2([mobilenetv2_optimization.md](mobilenetv2_optimization.md)) 2개를 최적화해 개발했다. Resnet50, VGG16, DeiT-tiny 등 다른 모델도 어느 정도 최적화했다([evta_perf_latest.md](evta_perf_latest.md), [resnet50_optimization.md](resnet50_optimization.md), [vgg16_optimization.md](vgg16_optimization.md), [deit_optimization.md](deit_optimization.md)).
2. **600 GOPS 달성:** 이 문서. 아래 표.
3. **같은 ZCU102의 AMD DPU보다 5 % 더 좋게:** MobileNetV2 EVTA 4개 291.4 fps, DPU S의 108 %([mobilenetv2_optimization.md](mobilenetv2_optimization.md)).

**처음 NEST-C에서는 1장이 약 150 ms라 EVTA 4개를 다 써도 100 GOPS가 안 됐다.** 일의 대부분이 CPU에서 돌았기 때문이다(층 사이 layout 변환, residual add, maxpool, fc, 입력 전처리, 호출마다 명령 만들기; §2.3). 그것을 거의 다 EVTA로 보내고, 하드웨어를 고쳐 **600 GOPS를 넘었다.** 정확도는 그동안 그대로 유지했다.

| 시점 | EVTA ×1<br>1장 ms | EVTA ×1<br>fps | EVTA ×4<br>fps | **EVTA ×4<br>GOPS** | EVTA ×4<br>가동률 % | top-1 %<br>ImageNetV2 |
|---|---|---|---|---|---|---|
| 시작<br>conv0까지 EVTA, 나머지 CPU | 148.7 | 6.7 | 25.0 | **92** | 11 | 52.61 |
| CPU 일을 EVTA로<br>layout 유지, residual / maxpool / fc / 전처리를<br>EVTA 호출에, replay, conv0 pack | 28.83 | 34.7 | 136.2 | 504 | 62 | 52.61 |
| 하드웨어 세 단계<br>ALU II 1, bias reset, requantize | 25.49 | 39.2 | | **610.4**<br>(busy union) | 75 | 52.61 |
| conv0 입력 복사를<br>conv와 겹침 | 24.08 | 41.5 | 162.1 | **600** | 73 | 52.61 |
| 정확도 고침<br>conv0 bias 반올림 버그,<br>calibration 그림 200장 | 22.55 →<br>22.72 | 44.0 | | | | **55.67** |
| 11-27<br>(`_alux3`, multi4 `_dw`) | 22.15 | 45.1 | 173.5 | 642 | 78 | 55.67 |
| 2b 판<br>RTL DMA, GEMM 2배 클럭,<br>32 × 32 GEMM 2b(single) | 8.97 | 111.5 | 215.4 | 797 | 79 | 55.67 |
| multi4 copy들이 각자 돎,<br>multi4 schedule 다시 찾음 | 8.92 | 112.1 | 220.3 | 815 | 80 | 55.67 |
| ALU rq 결과를 acc에도(`_rqa`):<br>residual conv requantize 3단계 → 1단계 | 8.74 | 114.5 | 224.0 | 829 | 82 | 55.67 |
| multi4 클럭 350 / 525<br>(배치 그대로, GEMM +6 %) | 8.74 | 114.5 | 234.7 | 868 | 81 | 55.67 |
| **지금**<br>conv0 + pool에 32 × 32 짝,<br>conv0 tile 28 × 28, run 시작만 하고 돌아옴(§5.4) | **7.64** | **130.9** | **234.7** | **868** | **81** | **55.67** |

- **열:** EVTA ×1 = EVTA 1개, OMP 1. EVTA ×4 = EVTA 4개에 bundle copy 4개를 동시에 돌린다. fps = 4 × 1000 / copy 하나의 1장 ms(§6). GOPS = 3.700 GOP × fps. 가동률 = GOPS / 이론 최대 819.2 GOPS(EVTA 4개 × 16 × 16 × 2 op × 400 MHz). 2b 판 줄부터는 그 판의 이론 최대로 나눴다: g2b 1,013.8 GOPS(EVTA 4개 × 256 MAC × 2 op × GEMM 495.0 MHz), 350 / 525 판 1,075.1 GOPS(GEMM 525.0 MHz). 2b 판 줄부터 EVTA ×1은 single 32 × 32 GEMM 판(2b, 지금은 2b + `_rqa` 398 / 572 MHz), EVTA ×4는 multi4 판(16 × 16, 두 클럭; g2b, 지금은 g2b + `_rqa` 350 / 525 MHz)이다. top-1 = ImageNetV2 10,000장, float 58.16 %.
- **하드웨어 세 단계 줄:** EVTA가 일한 시간만 센 busy union GOPS다(§6.1). 다른 줄은 그림 기준(CPU 일까지 든 시간)이다.

- **GOPS가 7배 늘었다(92 → 642).** EVTA 4개 이론 최대의 78 %다. busy union(610.4)과 그림 기준(642)은 재는 법이 다르지만(§6.1) 어느 쪽으로 재도 600을 넘는다.
- **정확도는 속도 단계에서 한 번도 떨어지지 않았다.** 시작부터 지금까지 속도를 위한 단계는 모두 EVTA 출력이 이전과 byte 단위로 같다(conv dump, `EVTA_RES_CHECK=1` 0 불일치). 그래서 top-1이 그대로다. 정확도를 바꾼 것은 정확도 고침 하나이고 52.61 → 55.67 %로 **올렸다**(시간 +0.17 ms). float 대비 −2.49 %p다.
- AMD Model Zoo에는 ImageNet 분류 Resnet18이 없어(SemanticFPN-resnet18 분할 모델만 있다) DPU와는 직접 견주지 못한다. Resnet50은 [evta_dpu_compare.md](evta_dpu_compare.md)에 있다.
- 정확도 측정: [evta_accuracy.md](evta_accuracy.md) §3, §6. 시작 줄의 52.61 %는 고치기 전 bundle로 잰 값이고, 그 bundle과 출력이 같다는 근거로 적었다(conv0을 CPU float로 돌리던 더 앞의 판은 재지 않았다).

- **발표 자료(PowerPoint, 34장, 그림 32장 + 차트):** [slides/resnet18_optimization.pptx](slides/resnet18_optimization.pptx). 단계마다 그림, 전후 시간, 자세한 설명은 발표자 노트에 있다. 다시 만들기: `docs/slides/make_resnet18_deck.py`(python-pptx, cairosvg 필요). 10장으로 줄인 판: [slides/resnet18_optimization_short.pptx](slides/resnet18_optimization_short.pptx) (`make_resnet18_short.py`)
- **바꾼 코드의 전 / 후와 리뷰:** [resnet18_code_review.md](resnet18_code_review.md)
- **자세한 기록:** `docs/evta_runtime_compare.md` §3, §7–§7.19, §7.29
- **날짜순 요약과 그림:** `docs/evta_overview.md`
- **AOT와 replay:** `docs/evta_runtime_aot.md`
- **하드웨어 확장 필드:** `docs/evta_isa_ext.md`
- **systolic 설계:** `docs/evta_systolic_design.md`, `docs/evta_systolic.md`

## 0. 한눈에

| 단계 | 1장 ms<br>1코어 | 1장 ms<br>4코어 | fps<br>1코어 | GOPS<br>1코어 | top-1 %<br>ImageNetV2 | 바꾼 곳 | § |
|---|---|---|---|---|---|---|---|
| 시작: HLS GEMM 333 MHz,<br>conv0 CPU float |  | 134.8 |  |  | – | – | `evta_runtime_aot.md`<br>§3 |
| conv0 CPU<br>(클럭 380 MHz /<br>systolic 400 MHz 작업과 같은 시기에 잼) |  | 131.8 |  |  | – | 비트스트림 | overview §3 |
| conv0을 16채널로 0 채워 EVTA로 |  | 78.6 |  |  | – | 컴파일러 | overview §3 |
| conv0 schedule (vt 2, 8×16) | 148.7 | 73.6 | 6.7 | 25 | 52.61 | schedule | §3 |
| ① 층 사이 EVTA layout 유지 | 91.1 | 56.4 | 11.0 | 41 | 52.61 | 컴파일러 | §7.1 |
| ② conv + elemadd + relu 한 호출 | 67.1 | 50.2 | 14.9 | 55 | 52.61 | 컴파일러<br>+ vtalib | §7.2 |
| maxpool EVTA | 52.5 | 48.7 | 19.0 | 70 | 52.61 | 컴파일러<br>+ vtalib | §7.3 |
| transpose 16 byte 복사 | 46.9 | 41.8 | 21.3 | 79 | 52.61 | vtalib CPU | §7.4 |
| VTA buffer pool | 44.3 | 39.1 | 22.6 | 84 | 52.61 | vtalib runtime | §7.5 |
| CPU fc NEON | 40.6 | 38.7 | 24.6 | 91 | 52.61 | vtalib CPU | §7.6 |
| fc EVTA | 39.9 | 38.0 | 25.1 | 93 | 52.61 | 컴파일러<br>+ vtalib | §7.8 |
| 입력 전처리 합치기 | 37.1 | 36.0 | 27.0 | 100 | 52.61 | 컴파일러<br>+ vtalib | §7.9 |
| 명령 record / replay | 34.5 | 33.5 | 29.0 | 107 | 52.61 | vtalib runtime | §7.10 |
| conv0 packed 입력 (4×1 conv) | 29.2 | 28.0 | 34.2 | 127 | 52.61 | 컴파일러<br>+ vtalib | §7.12 |
| conv0 + maxpool 한 호출 | 28.83 | 27.71 | 34.7 | 128 | 52.61 | 컴파일러<br>+ vtalib | §7.13 |
| ALU imm II = 1 | 28.98 →<br>27.32 |  | 36.6 | 135 | 52.61 | **하드웨어** | §7.15 |
| RMW reset에 bias | 27.30 →<br>26.59 |  | 37.6 | 139 | 52.61 | **하드웨어**<br>+ vtalib | §7.16 |
| requantize를 out 쓰기에 | 26.61 →<br>25.49 |  | 39.2 | 145 | 52.61 | **하드웨어(ISA)**<br>+ vtalib | §7.18 |
| systolic 최소 tile 1 | 25.53 →<br>25.42 |  | 39.3 | 146 | 52.61 | vtalib | §7.19 ③ |
| conv0 입력 복사를 conv와 겹침 | 25.43 →<br>24.08 |  | 41.5 | 154 | 52.61 | vtalib runtime<br>+ 컴파일러 | §7.19 ⑥ |
| conv DMA 묶기<br>(`EVTA_CONV_BURST`) | 24.08 →<br>**23.27** |  | 43.0 | 159 | 52.61 | vtalib | §7.29 |
| ALU 확장 + 레지스터 추가,<br>400 MHz `_alux` | 24.10 →<br>23.05<br>(380 → 400 MHz) |  | 43.4 | 161 | 52.61 | **하드웨어** | `evta_isa_ext.md`<br>§8.13 |
| 다음 tile LOAD 앞당기기<br>(`EVTA_LOAD_AHEAD=2`) | 23.05 →<br>**22.55** |  | 44.3 | 164 | 52.61 | vtalib | `evta_isa_ext.md`<br>§8.21 |
| 호출마다 CPU 시간<br>(replay 명령 사본, thread별 pool) | 22.72 →<br>22.48 |  | 44.5 | 165 | **55.67** | vtalib runtime | `mobilenetv2_optimize_sw_hw_allmodels.md`<br>§8.1 |
| bundle 다시 만듦<br>(invalidate 빼기), int8 입력 | 22.72 →<br>**22.16**<br>(`perf_record.sh` 22.15) |  | 45.1 | 167 | **55.67** | 컴파일러<br>+ main | `evta_perf_latest.md`<br>§3 |
| RTL load / store DMA<br>`_alux3_dma2` 400 MHz | 22.58 |  | 44.3 | 164 | 55.67 | **하드웨어** | `evta_dma.md` |
| GEMM을 2배 클럭에, 비동기 다리<br>B 403 / 580 MHz | 16.90 |  | 59.2 | 219 | 55.67 | **하드웨어** | `evta_gemm_2clk.md`<br>§10.1 |
| bias 재사용, schedule 다시 찾기 | 16.90 →<br>16.53 |  | 60.5 | 224 | 55.67 | vtalib | `evta_gemm_2clk.md`<br>§10.2, §10.4 |
| 32 × 16 GEMM(`K2`)<br>403 / 580 MHz | 16.54 →<br>**10.86** |  | 92.1 | 341 | 55.67 | **하드웨어**<br>+ vtalib | `evta_gemm_2clk.md`<br>§10.8 |
| 32 × 32 GEMM 2b(`O2` + DSP 패킹)<br>403 / 580 MHz | O2 끔 10.88 →<br>O2 켬 **8.97** |  | 111.5 | 412 | 55.67 | **하드웨어**<br>+ vtalib | `evta_gemm_2clk.md`<br>§10.10 |
| ALU rq 결과를 acc에도(`_rqa`)<br>398 / 572 MHz | 8.92 →<br>8.74 |  | 114.5 | 424 | 55.67 | **하드웨어**<br>+ vtalib | §5.3,<br>`evta_alu_rqacc.md` |
| conv0 + pool에 짝, conv0 tile 28 × 28,<br>run 시작만 하고 돌아옴 | 8.74 →<br>**7.64** |  | **130.9** | **484** | 55.67 | vtalib<br>+ schedule | §5.4 |

- **줄어든 폭:** 1코어 기준 148.7 → 23.3 ms(DMA 묶기)로 **6.4배**, 22.15 ms(11-27)로 **6.7배**, 8.74 ms(지금)로 **17.0배**다(conv0 EVTA 이후 기준). 시작점(134.8 ms, OMP 4)과 비교하면 약 15.4배다.
- **열:** 1코어 = OMP 1, 4코어 = OMP 4(`-t 4`). § = `evta_runtime_compare.md`의 절. 앞의 세 줄(시작, conv0 CPU, conv0 0 채움)은 4코어로만 쟀다(4코어 fps 7.4, 7.6, 12.7; GOPS 27, 28, 47).
- **fps, GOPS:** fps = 1000 / 1장 ms(1장씩 돌기 때문, "a → b"면 b)다. GOPS = 1장 3.700 GOP × fps다. 3.700은 `run_prof.sh`가 찍는 값이고 `evta_perf_latest.md`와 같은 기준이다. 아래 하한 계산의 3,628 Mops와는 2 % 다르다.
- **ALU 확장 줄부터:** 다른 모델 일(DeiT, MobileNetV2)에서 넣은 기능이 Resnet18에도 준 효과다. 줄마다 그 문서의 측정이라 기준 시간이 서로 조금 다르다(예: ALU 확장 줄의 24.10은 380 MHz 판).
- **모든 단계의 검증:** 결과가 이전과 같다. EVTA 출력 dump(`EVTA_DUMP_CONV`)가 byte 단위로 같거나, 실행 중 CPU 경로와 비교(`EVTA_RES_CHECK=1`)해 0 불일치이고, golden(single 30, multi2 3, multi4 3)을 통과했다. 분류는 처음부터 281이고, 확률 0.655530도 정확도 고침 전까지 그대로다.
- **top-1 열:** ImageNetV2 10,000장, 보드([evta_accuracy.md](evta_accuracy.md) §3, §6). conv0 schedule 줄부터 출력 byte가 같아, 정확도 고침 전에 잰 52.61 %가 그 줄들의 값이다. 고친 뒤(conv0 bias 반올림, 그림 200장) 55.67 %이고, 마지막 두 줄은 그 bundle이다. 앞의 세 줄(CPU float conv0)은 재지 않았다(–).
- **`_rqa` 줄:** 8.92는 12-09 vtalib(O2 두 반쪽을 명령 하나로)으로 다시 잰 2b 값이다(같은 날 번갈아 2번). 클럭이 1.2 % 낮아도 residual conv 8개의 ALU 단계가 줄어 −2.0 %다.
- **2b 줄:** K2와 같은 403 / 580 MHz(2026-12-08, 하드웨어 weight clip)에서 O2가 −17.5 %라 K2(10.86)보다 17 % 빠르다. Resnet18에는 −128 weight가 없어 출력이 K2와 같다(top-1 그대로).
- **하드웨어로 GEMM을 키운 줄(RTL DMA부터):** PC cross build 실행 파일(`_pcsys*`)로 쟀다. 그 앞 줄과 실행 파일이 달라 `_alux3_dma2`(22.58)가 11-27(22.16)보다 조금 느리다. 자세한 것은 §5.1.
- **"a → b" 표기:** 같은 날 이전 비트스트림이나 이전 vtalib과 번갈아 잰 값이다. 날짜가 다르면 ±0.2 ms 정도 흔들린다.

**하한:** Resnet18 연산량은 3,628 Mops다. 16×16 @ 400 MHz(204.8 GOPS)에서 100 % 가동이면 17.7 ms다. 지금 EVTA 호출 합이 22.65 ms이니 약 160 GOPS, 하한의 78 %다.

## 1. 측정 조건

| 항목 | 내용 |
|---|---|
| 모델 | `mxnet_exported_resnet18.onnx`, 224×224, int8, power-of-2 scale |
| 번들 | `Debug2_remote`의 model-compiler → `vtabundles_xcmpl/hw/Resnet18Test` |
| 하드웨어 | ZCU102(XCZU9EG), EVTA 1개(single) 또는 4개(multi4). conv0 schedule 단계부터 systolic 400 MHz 비트스트림으로 잼 |
| 측정 | `run_prof.sh -s _systimed`(문장별 wall time), `-s _sysprof`(EVTA 바쁜 시간), `-r`(`chrt -f 10`), 25장 중 runs 2–25 중앙값 |
| OMP | layout 유지 단계부터 기본 1코어(multi4의 copy 하나와 같은 조건). OMP 4는 `-t 4` |

## 2. 출발점: 시간이 어디에 쓰였나

### 2.1 처음 (HLS GEMM 333 MHz, conv0 CPU float, OMP 4)

| 항목 | 시간<br>ms | 비율<br>% | 비고 |
|---|---:|---:|---|
| conv0 (`convolutionFloat`, CPU) | 76.65 | 56.9 | 첫 conv(입력 3채널)는 EVTA로 안 감 |
| CPU 연산 (elemadd 4.63, maxpool 3.29, quantize 2.94, relu 2.51, fc 1.21, 기타 1.30) | 15.88 | 11.8 |  |
| transpose (`nhwc2vtaio` 4.70 + `vtaio2nhwc` 7.60) | 12.31 | 9.1 | conv마다 두 번 |
| `VTABufferAlloc` / `Free` (각 38회) | 3.61 | 2.7 | conv마다 CMA 할당 |
| **EVTA 하드웨어 시간 (19회)** | 24.16 | 17.9 |  |
| 명령 생성 + 실행 시작 | 1.62 | 1.2 | JIT 비용 |
| 합계 / 측정한 추론 | 134.2 / 134.8 |  |  |

### 2.2 하드웨어 클럭과 conv0

| 바꾼 것 | 왜 | 결과 |
|---|---|---|
| HP 포트를 333 MHz로 분리하고 EVTA를 380 MHz로(HLS GEMM).<br>GEMM을 RTL systolic 어레이(`gemm_sa`, weight-stationary 16×16 DSP48E2)로 바꿔 400 MHz | 333 MHz의 critical path가 GEMM의 inp broadcast(fanout 346)와 덧셈 트리였다.<br>systolic의 skew shift register가 그 경로를 끊는다 | single 약 +18 %<br>(`evta_systolic.md`) |
| conv0(7×7/2, 3채널)을 16채널로 0 채워 EVTA로<br>(`ConvPath::FirstBNN`, `transpose_nhwc2vtaio_zerofill`) | CPU float conv0이 76.65 ms로 전체의 57 % | 131.8 → **78.6 ms**<br>(OMP 4) |
| conv0 schedule을 vt 2, tile 8×16으로<br>(`VTASchedules.h`) | 기본 1 / 8×8에서 tile 수가 많음 | conv0 −26 %,<br>**73.6 ms** |

### 2.3 conv0을 EVTA로 보낸 뒤의 분석 (systolic 400, `-r`, OMP 4 73.6 ms / OMP 1 148.9 ms)

| 호출 | OMP 4<br>ms | OMP 1<br>ms | 어디서 | 비고 |
|---|---|---|---|---|
| `convolution_wo_tr` | **32.1** | 32.2 | EVTA + CPU | EVTA 29.7 ms + 명령 생성 2.5 ms |
| `transpose_vtaio2nhwc` | 11.0 | 41.8 | CPU | conv 출력을 NHWC로 |
| `transpose_nhwc2vtaio` | 4.8 | 17.8 | CPU | 다음 conv 입력을 EVTA layout으로 |
| `transpose_nhwc2vtaio_zerofill` | 6.4 | 6.5 | CPU | conv0 입력 3 → 16채널, OpenMP 없음 |
| `elemadd` | 4.7 | 16.1 | CPU | residual add 8개 |
| `maxpool` | 3.3 | 12.8 | CPU | 112×112×64 |
| `relu` | 2.5 | 8.6 | CPU |  |
| `VTABufferAlloc` / `Free` / `Flush` | 5.0 | 4.5 | CPU | conv마다 CMA 할당·해제 |
| `fullyconnected` | 1.2 | 4.4 | CPU |  |
| quantize, elemsub, elemdiv (전처리) | 2.2 | 3.7 | CPU |  |

EVTA 쪽만 본 conv별 시간(`_sysprof`):

| conv | EVTA 시간<br>ms | GOPS<br>(가동률 %) | 무엇에 묶였나 |
|---|---|---|---|
| stage4 3×3 512→512 (7×7) | 1.22 | 190 (93) | GEMM. DAE가 LOAD를 다 숨김 |
| stage1 3×3 64→64 (56×56) | 1.50 | 155 (76) | GEMM + tile 경계 |
| stage2–4 1×1 downsample | 0.26–0.33 | 39–49 | conv마다의 고정 비용 |
| conv0 7×7 (3→16 0 채움) | 9.13 | 실효 26 | 0 채움으로 연산 13/16이 버려짐 |

- GOPS의 최대는 204.8(16 × 16 × 2 op × 400 MHz)이다.

**결론:**
- EVTA가 실제로 계산하는 시간은 OMP 4에서 40 %, OMP 1에서 20 %뿐이다.
- 나머지는 runtime과 backend가 만든 CPU 일이다: 층마다 transpose, CPU elemadd / relu / maxpool, 층마다 버퍼 할당, 층마다 명령 생성.
- DAE 구조(fetch / load / compute / store가 token으로 맞물림) 자체는 손해가 없다. 큰 3×3 conv에서 93 %가 나온다.
- 손해는 "conv 하나 = 함수 하나 = 동기화 한 번 = layout 왕복 한 번"이라는 runtime의 단위에서 난다.
- 그래서 GEMM을 32×32로 키우는 일보다 CPU 일을 먼저 없애기로 했다. 32×32를 먼저 하면 73.6 → 약 56 ms(−24 %)에 그치고, CPU 일을 없앤 뒤에 하면 36 → 약 19 ms(−47 %)가 된다(`evta_runtime_compare.md` §7 예상표).

| 순서 | 할 일 | 줄어드는 것<br>ms | 예상 추론 (OMP 4)<br>ms |
|---|---|---|---|
| ① | 층 사이 EVTA layout 유지 | transpose 15.8<br>+ 버퍼 약 4.5 | 약 53 |
| ② | elemadd, relu, maxpool을 EVTA ALU로 | CPU 10.4 | 약 44 |
| ③ | 명령 AOT + 구간 제출 | 명령 생성 2.5 등 | 약 41 |
| ④ | conv0 zerofill / 변환 개선 | 약 5 | 약 36 |
| ⑤ | GEMM 32×32 | EVTA 29.7 → 약 12 | 약 19 |

## 3. CPU 일을 없애고 EVTA로 옮기기 (하드웨어 변경 없음)

### 3.1 ① 층 사이 EVTA layout 유지 (§7.1, `-vta-keep-layout`)

- **왜:** conv 출력은 EVTA layout N{C/16}HW16으로 나오고 다음 conv도 이 layout을 읽는다. 그런데 bundle은 conv마다 NHWC로 바꿨다가(`vtaio2nhwc`) 다시 되돌렸다(`nhwc2vtaio`). 둘을 합치면 항등 변환이었다. 채널 수가 64 → 128로 바뀌어도 16채널 블록 수만 다르고, H / W 변화도 layout 안에 있다.
- **어떻게:**
  - `VTASave.cpp` `findPackedActivations`가 activation(4-D, N = 1, int8, C % 16 = 0, H·W > 1) 가운데 쓰는 명령이 모두 EVTA conv / elemadd / relu / maxpool / avgpool인 것을 찾는다. 그런 activation은 EVTA layout으로 둔다.
  - 이 activation은 처음부터 VTA 버퍼(`<name>_vbuf`)로 잡는다.
  - CPU 연산은 layout을 몰라도 된다. elemadd / relu는 원소별이라 그대로 쓰고, pool은 N{C/16}HW16을 "배치 N·C/16, 채널 16인 NHWC"로 보고 호출한다.
  - conv 뒤에는 invalidate, CPU 연산 뒤에는 flush를 한다. 그래프 입출력과 다른 연산이 닿는 activation은 NHWC 그대로라 다른 모델에서도 안전하다.

| 경우 | 이전<br>ms | ① 후<br>ms | 변화<br>% |
|---|---|---|---|
| single, OMP 4 | 73.6 | **56.4** | −23 |
| single, OMP 1 | 148.7 | **91.1** | −39 |
| multi4 copy 하나, OMP 1 | 153–160 | **94.9** | −39 |
| multi4 4 copy 100회 | 3,909 | **2,793** | −29 |

### 3.2 ② conv + elemadd + relu를 EVTA 호출 하나로 (§7.2, `-vta-fuse-residual`, vtalib `convolution_wo_tr_res`)

- **왜:** residual block의 `relu(conv(x) + residual)`에서 elemadd와 relu가 CPU로 갔다. OMP 1에서 23.8 ms였다.
- **어떻게:** conv는 store 전에 acc 안에서 ALU로 bias / shift / clip을 한다. 그 자리에 다음 단계를 붙였다.
  1. conv requant까지 그대로 한다.
  2. `acc <<= convShl`(ALU ADD acc, acc)
  3. residual tile을 inp SRAM에 출력 tile과 같은 배치로 LOAD한다.
  4. `acc += residual × (2^resShl·I)`: 마지막 wgt entry에 둔 **단위행렬 weight로 GEMM**한다.
  5. `(acc + 2^(m−1)) >> m`, `MAX 0`, `MIN 127` 뒤 STORE한다.
  - scale이 2의 거듭제곱이라 곱셈이 필요 없다. 쓰는 opcode는 MIN, MAX, ADD, SHR(2 bit로 됨)뿐이라 하드웨어는 그대로다.
  - **반올림의 차이:** EVTA는 .5를 올리고, CPU `std::round`는 0에서 먼 쪽으로 보낸다. 음수 합에서만 다르고 relu가 그 값을 0으로 만들므로, relu가 붙은 elemadd만 합친다.
- **조건(`findResidualFusions`):**
  - conv 출력을 그 elemadd만 쓴다.
  - 피연산자가 모두 EVTA layout이다.
  - scale 비가 2^k이다.
  - conv와 relu 사이에는 alloc / dealloc만 있다.
- **검증:** `EVTA_RES_CHECK=1`로 fused 출력을 일반 conv + CPU elemadd / relu와 원소 단위로 비교했다. single과 multi4 모두 0 불일치였다.

| 경우 | ①만<br>ms | ② 후<br>ms | 변화<br>% |
|---|---|---|---|
| single, OMP 1 | 90.93 | **67.13** | −26.2 |
| single, OMP 4 | 56.64 | **50.23** | −11.3 |
| EVTA 하드웨어 시간 | 29.68 | 30.80 | +3.8<br>(residual LOAD,<br>단위 GEMM, ALU) |
| multi4 4 copy 100회 | 2,470 | **1,851** | −25 |

### 3.3 maxpool을 EVTA로 (§7.3, `-vta-evta-maxpool`, vtalib `maxpool_evta`)

- **왜:** conv0 뒤 maxpool(112×112×64, 3×3/2)이 CPU에서 OMP 1 약 15 ms였다.
- **어떻게:**
  - 출력을 16채널 블록 하나의 oh × ow tile로 나눈다(Resnet18은 3행 × 56열).
  - tile마다 입력 창(halo 포함)을 LOAD하고, 단위행렬 GEMM으로 acc에 옮긴다. 출력 자리를 0으로 두고, 창의 K×K 위치마다 ALU MAX 명령을 하나씩 낸 뒤 STORE한다.
  - tile 두 개를 inp / acc의 두 반쪽에서 동시에 처리해 load / compute / store가 겹친다.
  - **이미지 가장자리:** LOAD의 padding 0으로 채운다. 그래서 입력이 0 이상일 때만 CPU와 같다. 입력을 마지막으로 쓴 명령이 relu가 붙은 EVTA conv나 relu일 때만 EVTA로 보낸다.
- **검증:** `EVTA_RES_CHECK=1`로 CPU maxpool과 비교해 0 불일치였다.

| 경우 | ② 후<br>ms | + EVTA maxpool<br>ms |
|---|---|---|
| single, OMP 1 | 67.13 | **52.48** |
| single, OMP 4 | 50.23 | **48.71** |
| multi4 4 copy 100회 | 1,851 | **1,471** |

### 3.4 CPU transpose를 16 byte 복사로 (§7.4, vtalib `CPUBundle_generic.cpp`)

- **왜:** NHWC ↔ N{C/16}HW16 변환은 픽셀마다 연속 16 byte를 옮기는 것뿐이다. 그런데 vtalib은 byte 단위로 옮겼다. `_zerofill`은 malloc한 NCHW 버퍼를 거치는 2단계였다. CMA 버퍼도 cache가 켜져 있어 malloc 메모리와 속도가 같았으니, 느린 원인은 코드였다.
- **어떻게:** 16 byte 단위 복사로 바꿨다. 결과는 같다.

| transpose (run당) | 예전<br>ms | 16 byte 복사<br>ms |
|---|---|---|
| `nhwc2vtaio` 56×56×64, OMP 1 | 1.75 | 0.20 |
| `vtaio2nhwc` 56×56×64, OMP 1 | 3.31 | 0.26 |
| conv0 `zerofill` 224×224×3 → 16, OMP 4 | 6.8 | 0.2 |
| **Resnet18 single, OMP 1** | 52.48 | **46.90** |
| Resnet18 single, OMP 4 | 48.71 | 41.81 |
| multi4 4 copy 100회 | 1,471 | 1,314 |

### 3.5 VTA buffer pool (§7.5, vtalib `api.cc`)

- **왜:** bundle은 run마다 activation 버퍼 23개를 `VTABufferAlloc` / `Free`했다. 매번 `cma_alloc` / `cma_free` ioctl이라 run당 2.7 ms가 들었다.
- **어떻게:**
  - `VTABufferFree`는 버퍼를 크기별 free list에 남긴다. 같은 크기의 `VTABufferAlloc`이 그것을 꺼내 쓴다. mutex로 보호해 multi4의 thread 4개가 같은 list를 쓴다.
  - list에 남기는 양은 `EVTA_BUF_POOL_MB`(기본 32)까지다. `0`이면 예전처럼 바로 해제한다.
  - 재사용 버퍼에는 이전 내용이 남는다. `cma_alloc`도 지우지 않으므로 동작은 같다.

| 경우 | pool 끔<br>ms | pool 켬<br>ms |
|---|---|---|
| run당 Alloc + Free | 2.7 | 0.05 |
| **single, OMP 1** | 46.97 | **44.27** |
| single, OMP 4 | 41.89 | 39.07 |
| multi4 4 copy 100회 | 1,286 | 1,189 |

### 3.6 CPU fc NEON (§7.6, vtalib `cpuFullyConnected`)

- **왜:** dense(512 → 1000, weight 512 KB)가 OMP 1에서 4.4 ms였다. 출력 64개씩 나눠 k마다 weight 행의 64 byte를 읽었다. 그래서 cache에 없는 weight를 1000 byte 간격으로 건너뛰며 DRAM에서 읽었고, prefetch가 걸리지 않았다.
- **어떻게:**
  - thread마다 출력의 연속 구간을 맡긴다.
  - weight 행을 순서대로 8행씩 읽고, 출력 64개의 합을 NEON register 16개에 둔다(int8 × int8 → int16 → int32).
  - 다음 8행은 prefetch한다. 정수 합이라 결과는 bit 단위로 같다.

| 경우 | 이전<br>ms | NEON<br>ms |
|---|---|---|
| fc, OMP 1 | 4.43 | 0.74 |
| **single, OMP 1** | 44.27 | **40.56** |

### 3.7 multi4 멈춤 원인: `dsb sy` (§7.7, vtalib `pynq_driver.cc`)

- **증상:** EVTA 4개가 같이 돌 때만, 약 400회에 한 번 멈췄다. 늘 1×1 downsample conv 바로 다음의 3×3 stride-2 conv였다.
- **원인을 가른 실험:**

| run 앞에서 하는 일 | 멈춤 |
|---|---|
| 없음 | 7번째 100회에서 |
| 5 µs 대기를 flush **앞**에 | 2번째 100회에서 |
| uop / 명령 버퍼를 반쪽씩 번갈아 씀 | 4번째 100회에서 |
| cache flush 뒤 `dsb sy` | **4000회 0번** |

- **원인:** PYNQ 2.4 `libcma.so`의 `cma_flush_cache`는 `dc civac` loop뿐이고 `dsb`가 없다. 그래서 EVTA를 시작하는 MMIO 쓰기가, 정리된 명령 / uop가 DRAM에 닿기 전에 나갈 수 있었다.
- **고침:** `VTAFlushCache` / `VTAInvalidateCache`가 libcma 다음에 `dsb sy`를 한다(`EVTA_NO_DSB=1`이면 뺀다). 비용은 측정 오차 안이었다.
- 함께 넣은 것: run 시간 제한과 hang dump(`EVTA_RUN_TIMEOUT_MS`).

### 3.8 fc를 EVTA로 (§7.8, `-vta-evta-fc`, vtalib `fullyconnected_evta_packed`)

- **왜:** fc를 1×1 conv 경로로 보내면 HLS GEMM의 최소 tile 7×7 때문에 연산이 49배가 됐다.
- **어떻게:**
  - **weight 배치:** weight와 bias는 compile time에 EVTA layout(출력 블록 우선)으로 weights 파일에 쓴다.
  - **LOAD와 GEMM 겹치기:** weight를 wgt 버퍼 반쪽(512 entry)씩 LOAD하고, 다른 반쪽을 GEMM하는 동안 다음 반쪽을 읽는다.
  - **bias:** acc의 초기값으로 LOAD한다.
  - **반올림:** CPU `std::round`와 같게 ALU만으로 한다. `s = max(min(acc, 0), −1)`, `acc = (acc + s + 2^(shift−1)) >> shift`, 그 다음 clip이다.
  - **CPU 경로로 되돌리는 경우:** 조건(batch 1, offset 0, IN % 16, 2^−shift scale, 덩어리당 출력 블록 ≥ 8)이 맞지 않으면 compile time에 CPU fc로 간다.

| 경우 | CPU NEON fc<br>ms | EVTA fc<br>ms |
|---|---|---|
| fc 한 번 | 0.74 | **0.152** |
| **single, OMP 1** | 40.56 | **39.92** |

### 3.9 입력 전처리를 conv0 입력 복사 하나로 (§7.9, `-vta-fuse-preprocess`)

- **왜:** conv0 앞에서 CPU가 quantize, elemsub(mean), elemdiv(std), zerofill을 따로 했다. 합쳐서 2.4 ms였다.
- **어떻게:**
  - **표:** elemsub / elemdiv 사슬은 quantize한 값(256개)과 채널에만 달렸다. 그래서 compile time에 표 [C][256]으로 만들어 weights 파일에 넣는다. 표는 CPU와 같은 float 계산으로 만든다.
  - **NEON 한 번:** vtalib `preprocess_nhwc2vtaio_zerofill`이 16 pixel씩 처리한다. `vcvtaq`로 quantize하고, `vqtbl4q` 4번으로 표를 찾고, `vst4q_u32`로 EVTA layout에 쓴다.
  - **검증:** 0.5 경계, 포화, 2의 거듭제곱이 아닌 scale을 넣은 단위 시험에서 0 불일치였다.

| 경우 | 이전<br>ms | 합침<br>ms |
|---|---|---|
| 입력 전처리 | 2.2 + 0.2 | **0.37** |
| **single, OMP 1** | 39.92 | **37.08** |

### 3.10 명령 record / replay (§7.10, AOT 0단계, vtalib `cmd_queue.h` `ReplayBegin`)

- **왜:** vtalib은 conv를 부를 때마다 CPU가 256-bit 명령과 uop를 다시 만들었다(JIT). 원래 VTA + TVM은 uop를 컴파일러에서 만들었는데, NEST-C는 Glow에 붙이기 쉽게 runtime에서 만들었다. 명령 생성 비용은 run당 약 2.5 ms였다(OMP 4).
- **어떻게:**
  - **기록:** 같은 인자의 EVTA 호출(conv, conv + residual, maxpool, fc)은 첫 호출에 명령과 uop를 기록한다. 이때 버퍼 주소를 고칠 relocation 표(입력 / weight / bias / 출력)도 함께 기록한다.
  - **재생:** 두 번째부터는 복사하고 주소만 고친 뒤 flush해서 바로 실행한다.
  - 나중에 컴파일러 AOT(1단계)로 가는 형식의 시험대이기도 하다.
  - `EVTA_REPLAY=0`이면 끈다.
- **검증:** bit-exact였고, multi4 copy당 4000회 동안 멈춤이 없었다.

| 경우 | 이전<br>ms | replay<br>ms |
|---|---|---|
| **single, OMP 1** | 37.08 | **34.50** |
| single, OMP 4 | 36.04 | 33.48 |
| multi4 100회 | 1,060.5 | 977.9 |

### 3.11 측정: 층 사이 DRAM 왕복은 얼마나 드나 (§7.11)

층을 SRAM 안에서 잇는 하드웨어를 만들 가치가 있는지 먼저 쟀다. 쓴 도구는 둘이다.
- `EVTA_REPLAY_LOG=2`: run마다 GEMM / ALU 반복 수, DRAM byte, 시간을 출력한다.
- `EVTA_MEMEXP`: replay 사본의 LOAD / STORE를 원소 하나로 줄인다. 결과는 틀어지지만, 그 전송이 없을 때의 시간이 나온다.

|  | EVTA 시간<br>ms | 기준 대비 |
|---|---|---|
| 그대로 | 32.18 |  |
| GEMM 반복 / 400 MHz | 23.60 | conv0 6.27(0 채움으로 13/16 버려짐) |
| ALU 반복 / 400 MHz | 2.32 |  |
| inp LOAD 없음 | 30.80 | −1.38 |
| STORE 없음 | 31.20 | −0.98 |
| **activation 전부 없음** | **29.82** | **−2.36** |
| weight LOAD 없음 | 31.39 | −0.79 |
| DRAM 전송 전부 없음 | 29.13 | −3.05 |

- conv → conv를 SRAM 안에서 이어도 줄어드는 것은 최대 약 1.05 ms(3 %)다. DAE가 load와 store를 이미 거의 다 GEMM 뒤에 숨기고 있었다. **그래서 그 하드웨어 경로는 만들지 않았다.**
- 가장 큰 덩어리는 conv0의 0 채움(GEMM 약 5 ms 낭비)이었다. 그래서 다음 작업을 conv0으로 정했다.

### 3.12 conv0을 packed 입력의 4×1 conv로 (§7.12, `-vta-conv0-pack`)

- **왜:** 7×7/2 conv0을 3 → 16채널로 0 채워 돌리면 GEMM의 13/16이 0을 곱한다(9.13 ms).
- **어떻게:** stride 2의 행 두 개와 kw 7개를 채널로 접는다.
  - **입력:** packed 픽셀 (q, x)의 채널 (dh·7 + j)·3 + c는 pad된 입력 (2q + dh, 2x + j, c)다. 2·7·3 = 42를 48채널(3 블록)로 맞추고, 크기는 115×112다.
  - **conv:** 4×1, stride 1, pad 0으로 기존 `convolution_wo_tr`를 그대로 쓴다. filter 탭은 (k, (dh·7 + j)·3 + c) = 원래 (2k + dh, j, c)이고, 2k + dh = 7이면 0이다. 정수 합이 같으므로 출력도 같다.
  - **GEMM 반복:** 출력 픽셀·출력 블록당 49에서 12(4 탭 × 3 블록)로 준다.
  - **schedule:** 2 thread, 16×16이다. 입력 tile이 912 entry라 multi-EVTA inp의 절반(1024)에 들어간다.
  - **일반형(`getConv0Pack`):** KH×KW / stride s, C채널이면 ceil(KH/s)×1 / stride 1 conv, CO = s·KW·C(16으로 올림)이다. 조건이 맞지 않으면 0 채움 경로를 그대로 쓴다.
  - **입력 복사(`preprocess_conv0pack`):** packed 행 q는 pad된 입력 행 2q, 2q+1만 읽는다. 그래서 thread마다 그 두 행만 작은 버퍼(약 1.4 KB)에 quantize + 표로 쓰고 곧바로 pack한다. pack 루프의 aliasing(byte store 때문에 표 index를 매번 다시 읽음)을 지역 변수로 고쳐 pack이 0.88 → 0.35 ms가 됐다.
- **검증:** `EVTA_DUMP_CONV`로 모든 EVTA conv 출력 40개가 0 채움 경로와 byte 단위로 같다(Resnet50 106개, VGG16 26개도).

| 경우 | 이전<br>ms | conv0 pack<br>ms |
|---|---|---|
| conv0 EVTA 시간 | 9.13<br>(GEMM 하한 6.27) | **3.64**<br>(GEMM 하한 1.63) |
| EVTA 시간 합 | 32.18 | 26.82 |
| **single, OMP 1** | 34.48 | **29.19** |
| single, OMP 4 | 33.48 | 28.02 |
| multi4 100회 | 977.9 | 827.3 |

### 3.13 conv0 + maxpool을 EVTA 호출 하나로 (§7.13, `-vta-fuse-pool`, vtalib `convolution_wo_tr_pool`)

- **왜:** conv0 출력(784 KB)을 DRAM에 쓰고, maxpool 호출이 그것을 다시 읽어 단위 GEMM과 ALU를 돌렸다(1.19 ms).
- **어떻게:**
  - conv0 출력 tile(16×16)을 pool window의 halo만큼 위로 1행, 왼쪽으로 1열 더 계산한다(17×17). 이 때문에 GEMM이 약 13 % 늘어난다.
  - requant / relu 뒤 acc 안에서 ALU MAX를 두 단계로 한다. 행 방향(명령 2개)과 열 방향(reset + 명령 3개)이다.
  - pooled 영역만 STORE한다.
  - **1판과 2판:** 1판은 창 위치마다 명령을 냈고(tile당 19개), 줄어든 DRAM 왕복을 명령 고정비가 다 잡아먹었다. 2판은 두 단계에 블록당 uop로 해서 tile당 6개가 됐다.
- **검증:** maxpool 출력과 그 뒤 모든 EVTA 출력이 byte 단위로 같다. `EVTA_RES_CHECK=1`에서 200,704개 중 0 불일치였다.

| 경우 | 따로<br>ms | 1판<br>ms | 2판<br>ms |
|---|---|---|---|
| conv0 + maxpool EVTA | 3.64 + 1.19 = 4.83 | 4.80 | **4.48** |
| **single, OMP 1** | 29.19 | 29.25 | **28.83** |
| single, OMP 4 | 28.02 | 28.02 | 27.71 |
| multi4 100회 | 827.3 | 823.1 | 820.3 |

## 4. 남은 EVTA 시간과 하드웨어 개선

### 4.1 EVTA 26.47 ms는 어디에 쓰이나 (§7.14, `EVTA_REPLAY_DUMP`)

| 덩어리 | ms | 몫<br>% | 근거 |
|---|---|---|---|
| GEMM 반복 / 400 MHz | 18.85 | 71 | systolic, 1 cycle / 반복 |
| ALU 반복 × **2** / 400 MHz | 4.63 | 17.5 | HLS `alu` 루프가 `PIPELINE II = 2` |
| 나머지 | 2.99 | 11 | conv0 tile 1.08, 그 밖의 run 20개가 run당 60–130 µs |

ALU 4.63 ms의 내역:

| ALU 연산 | ms | 무엇 |
|---|---|---|
| ADD (bias) | 0.91 | conv마다 |
| SHR imm | 0.90 | requantize shift |
| MIN 127 | 0.98 | 위쪽 clip |
| MAX 0 / MAX −128 | 0.69 / 0.29 | relu / 아래쪽 clip |
| MAX (pool, conv0) | 0.45 | §3.13 |
| ADD imm (반올림 상수) | 0.16 |  |

run과 명령 하나의 비용 (`hwtest/runbench.cpp`):

| 측정 | 단위 | 값 |
|---|---|---|
| 가장 작은 run (reset, STORE 1)<br>flush, MMIO 시작, done poll 포함 | µs | **4.7** |
| GEMM 반복 | cycle | 1.0 |
| GEMM 명령 하나 | cycle | 약 25 |
| ALU 반복 (imm도 reg도) | cycle | **2.0** |
| ALU 명령 하나 | cycle | 약 35 |
| inp LOAD / STORE 큰 것 | GB/s | 5.0 / 5.2 |

- **run 고정비:** 4.7 µs × 21 run = 0.1 ms라 run을 합쳐도 얻을 것이 없다.
- **ALU가 2 cycle인 이유:** HLS 보고서상 acc를 두 번 읽고(src, dst) 한 번 쓰는데, acc_mem의 포트가 둘뿐이라 II = 2가 된다.
- **결론:** GEMM 밖의 7.6 ms 가운데 ALU 4.6 ms가 가장 크고, 원인은 하드웨어 II다. 그래서 하드웨어를 고치기로 했다.

### 4.2 ALU imm 연산을 II = 1로 (§7.15, 비트스트림 `..._sa_400mhz_alu1_epr`)

- **왜:** imm 연산(SHR, MIN, MAX imm, ADD imm)이 ALU 반복의 69 %다. 이 연산들은 acc를 dst 하나만 읽으므로 II = 1이 가능하다.
- **어떻게:**
  - systolic 빌드의 `vta.cc` `alu()`에 `use_imm` 명령만 도는 루프를 따로 둔다. 반복마다 acc를 포트 A로 한 번 읽고 포트 B로 한 번 쓴다.
  - reg 연산(bias ADD, pool MAX)은 II = 2 그대로다. ISA, vtalib, 컴파일러, bundle은 바뀌지 않는다.
  - **hazard 확인:** 같은 dst를 몇 clk 안에 다시 읽으면 안 된다. Resnet18 ALU 명령 1,566개를 `EVTA_REPLAY_DUMP`로 보니, imm 명령은 16 반복 안에 같은 주소를 다시 쓰지 않았다.
  - **400 MHz timing:** 첫 빌드는 WNS −0.819 ns였다. uop 읽기 뒤와 주소 계산 뒤에 register(`alu_reg`)를 넣어 −0.126 ns가 됐고, `Performance_ExplorePostRoutePhysOpt` 전략으로 **WNS +0.001 ns**가 됐다.
- **검증:** golden 30 PASS, `EVTA_DUMP_CONV` Resnet18 40개 / Resnet50 106개가 byte 단위로 같다.

| 측정 (같은 실행 파일) | 단위 | `..._sa_400mhz` | `..._alu1_epr` |
|---|---|---|---|
| runbench ALU imm 반복 | clk | 2.0 | **1.0** |
| Resnet18 EVTA | ms | 26.42 | **24.89** |
| **Resnet18 single, OMP 1** | ms | 28.98 | **27.32** |

multi4는 `reset_mem` 파이프라인과 acc / out 쓰기 앞 register를 더 넣고 Y219 flow를 거쳐 통과했다. EVTA마다 26.73–26.85 → 25.24–25.37 ms였다.

### 4.3 RMW reset에 bias (§7.16, 비트스트림 `..._sa_400mhz_bias`)

- **왜:** GEMM reset이 acc를 0으로 쓰고, GEMM 뒤에 bias를 acc에 LOAD해 ALU ADD로 더했다(0.91 ms).
- **어떻게:** bias LOAD를 tile 시작으로 옮기고, reset GEMM이 0 대신 acc[bias + f]를 acc[base + f·T + p]에 쓴다. 정수 덧셈이라 결과는 같다.
  - ISA: `VTAGemInsn`의 pad 1 bit를 `bias_reset`으로 쓴다(reset이면 uop의 src가 acc 주소).
  - HLS: GEMM uop stream에 bit 하나를 더했다.
  - RTL: `sa_ctrl`가 tag에 bias와 src를 싣고, `sa_rmw`는 bias 행이면 acc[src]를 읽어 dst에 쓴다. forwarding은 읽는 주소로 비교한다.
  - vtalib: 이름에 `bias`가 있는 비트스트림에서만 켠다(`EVTA_BIAS_RESET=0|1`).
  - **검증 순서:** C 모델 → RTL testbench 96/96 → HLS CSim → 보드
- **검증:** golden 30 PASS, dump byte 동일

| 측정 | `alu1_epr`<br>ms | `bias`<br>ms |
|---|---|---|
| Resnet18 EVTA | 24.889 | **24.154** |
| **Resnet18 single, OMP 1** | 27.303 | **26.592** |

- **예상보다 덜 준 이유:** 예상(0.91 ms)보다 0.15 ms 적게 줄었다. `EVTA_BIAS_RESET=0|1`과 `EVTA_MEMEXP`로 conv별로 재 보니 이유가 나왔다. stage3 / 4에서는 tile 끝의 ADD가 다음 tile의 inp LOAD나 앞 tile의 STORE와 이미 겹쳐 있었다.

| conv | 그대로<br>ms | traffic 모두 뺌<br>ms | ADD 반복 × 2 cycle<br>ms |
|---|---|---|---|
| conv0 (+ pool) | −0.316 | −0.292 | 0.28 |
| stage1 3×3 (개당) | −0.064 ~ −0.068 | −0.062 ~ −0.064 | 0.063 |
| stage2 (개당) | −0.019 ~ −0.035 | −0.031 ~ −0.036 | 0.031 |
| stage3 (개당) | +0.001 ~ −0.010 | −0.016 | 0.016 |
| stage4 (개당) | +0.002 ~ −0.004 | −0.007 ~ −0.009 | 0.008 |
| 합 | **−0.760** | **−0.832** | 0.91 |

multi4: EVTA마다 25.23–25.37 → 24.49–24.62 ms

### 4.4 requantize를 acc → out 쓰기에 (§7.18, 비트스트림 `..._sa_400mhz_rq`, `docs/evta_isa_ext.md`)

- **왜:** GEMM과 ALU는 단계마다 acc의 하위 8 bit를 out에 쓴다. 그 값이 결과가 되도록 ALU SHR / MAX / MIN(반올림 ADD)으로 acc 자체를 바꾸고 있었다. bias reset 뒤 남은 ALU의 대부분이 이것이었다.
- **어떻게:**
  - 명령의 `rq_*` 필드(en, round, shift, lo, hi)로 out에 쓰는 값을 clip((acc + round) >> shift, lo, hi)로 만든다. 그러면 그 ALU 명령들이 필요 없다. acc는 바뀌지 않는다.
  - ISA: `VTAGemInsn` 비트 141–164, `VTAAluInsn` 144–167을 쓴다(pad 자리). round는 0 없음, 1 half up, 2 half away from zero다. `rq_en = 0`이면 전과 같다.
  - RTL `sa_rmw.v`: acc 쓰기(S3) 뒤에 S4 덧셈, S5 산술 shift, S6 clip을 둔다. out 쓰기 / done / token을 S6으로 옮겼다.
  - vtalib `VTARequant`: 일반 conv는 GEMM에, conv + pool은 열 방향 pool MAX에, residual은 residual GEMM에, fc는 fc GEMM에 붙인다. 이름에 `_rq`가 있는 비트스트림에서만 켠다.
  - **식의 확인:** C 모델 `rqout()`이 지금 vtalib의 ALU 순서와 5,750만 값에서 같다.
  - **함께 고친 결함:** vtalib `NextInsn()`이 명령을 0으로 채우지 않아 pad 비트가 쓰레기였다. 이제 0으로 채운다.
  - 400 MHz timing: WNS +0.039 ns, LUT 34.3K → 42.1K
- **검증:** golden PASS, dump byte 동일, `EVTA_RES_CHECK=1` 20건 불일치 0. `EVTA_REQUANT=0`이면 `bias`와 같다.

| 측정 | `bias`<br>ms | `rq`<br>ms |
|---|---|---|
| Resnet18 EVTA | 24.153 | **23.053** (−1.10) |
| **Resnet18 single, OMP 1** | 26.611 | **25.493** |

multi4: 395.8 MHz 판(MMCM 배수 조정)으로 먼저 통과했다. 그 다음 placer directive를 바꾸고 Y219 net 하나를 RapidWright로 다시 배선해 400 MHz로 통과했다. EVTA마다 24.49–24.62 → **23.44–23.56 ms**, busy union 583.8 → **610.4 GOPS**다. busy union으로 잰 Resnet18 EVTA 4개 동시의 최고값이다(§6.1).

### 4.5 하드웨어 세 단계를 함께 (같은 실행 파일에서 비트스트림만 바꿈)

|  | 기본 400 MHz | ALU II = 1 | bias reset | requantize | 줄어든 비율<br>% |
|---|---|---|---|---|---|
| Resnet18 EVTA<br>ms | 26.43 | 24.89 | 24.15 | **23.05** | −12.8 |
| GOPS | 137 | 146 | 150 | **157** | |

## 5. 그 뒤

| 바꾼 것 | 왜 / 어떻게 | 1장 ms<br>EVTA ×1, 1코어 | fps | GOPS |
|---|---|---|---|---|
| systolic 최소 tile 1<br>(§7.19 ③) | HLS GEMM은 acc hazard 검사가 없어 tile이 7×7 이상이어야 했다.<br>systolic `sa_rmw.v`는 forwarding이 있어 최소가 필요 없다.<br>이 결함을 고치다 vt 2 더미 tile의 채널 블록 식 결함도 찾았다(두 vtalib) | 25.53 →<br>**25.42**<br>(EVTA 23.05 → 22.99) | 39.3 | 146 |
| bias entry가 thread 1의 acc를 덮던 결함<br>(§7.19 ⑤) | `conv_kernel`이 bias 자리를 빼지 않아 VGG16에서 틀림. Resnet18은 영향 없음(dump 같음) | 그대로 |  |  |
| conv0 입력 복사를 conv와 겹침<br>(§7.19 ⑥) | conv0 입력 복사(quantize + packing) 1.65 ms는 NEON 명령 수가 한계라 더 줄지 않았다.<br>그래서 숨겼다.<br>내용은 아래와 같다 | 25.43 →<br>**24.08** | 41.5 | 154 |
| conv DMA 묶기<br>(§7.29, `EVTA_CONV_BURST`) | 연속인 LOAD / STORE 행을 한 행으로, 1×1 conv의 weight를 한 번에, 폭 전체 tile의 출력 블록을 STORE 하나로 보낸다.<br>Resnet18은 3×3이 대부분이라 효과가 작다 | 24.08 →<br>**23.27** | 43.0 | 159 |
| ALU 확장 bitstream `_alux` 400 MHz<br>(`evta_isa_ext.md` §8.13) | DeiT용 ALU 확장을 넣으며 vector loop / requantize에 register를 더해 400 MHz를 맞췄다.<br>Resnet18은 확장 연산을 쓰지 않는다.<br>380 MHz 판과 비교한 값이다 | 24.10 →<br>**23.05** | 43.4 | 161 |
| `EVTA_LOAD_AHEAD=2`<br>(`evta_isa_ext.md` §8.21, [evta_load_ahead_guide.md](evta_load_ahead_guide.md)) | 한 EVTA run 안에서 다음 filter 묶음 / tile의 첫 LOAD가 앞 GEMM의 token을 받아 먼저 간다.<br>1×1 conv의 weight는 그대로 둔다 | 23.05 →<br>**22.55** | 44.3 | 164 |
| conv schedule 다시 찾기<br>([evta_sched_search.md](evta_sched_search.md)) | DMA / LOAD 앞당기기 뒤의 모양별 schedule을 다시 찾았다.<br>Resnet18은 바뀐 것이 없다 | 22.55 →<br>22.55 | 44.3 | 164 |
| 200장 calibration, 첫 conv 반올림 결함<br>([evta_calib_images.md](evta_calib_images.md)) | 첫 conv의 bias에 `-vta-round-shift` 항이 빠져 있었다.<br>시간이 아니라 정확도를 고친 것이다.<br>ImageNetV2 top-1 52.61 → 55.67 % | 22.55 →<br>22.72 | 44.0 | 163 |
| 호출마다 CPU 시간 줄이기<br>(`mobilenetv2_optimize_sw_hw_allmodels.md` §6, §8.1) | buffer 주소 조합마다 replay 명령 사본, thread별 buffer pool, 다음 replay 짐작 | 22.72 →<br>**22.48** | 44.5 | 165 |
| bundle 다시 만듦 + int8 입력<br>(`evta_perf_latest.md`) | EVTA만 읽는 출력의 invalidate 빼기(`-vta-skip-evta-invalidate`), main이 `.i8` 입력을 넘김 | 22.72 →<br>**22.16**<br>(`_alux3` 400 MHz) | 45.1 | 167 |

**conv0 입력 복사 겹치기의 내용:**
- pynq driver의 `Run`을 `RunStart` + `RunWait`로 나눴다.
- replay는 run마다 hook을 부른다.
- systolic vtalib `InputStream`은 conv0을 tile 행마다 run으로 나눈다. run i가 도는 동안 CPU가 행 i+1의 입력을 채운다(double buffering).
- 이 구조는 interrupt + 명령 링(장기 계획 3단계)의 바탕이기도 하다.

### 5.1 하드웨어로 GEMM 키우기 (2026-11-28 ~ 12-10)

11-27까지 Resnet18의 시간은 EVTA가 정했다(§8.1: EVTA 호출 합 22.65 ms, 16 × 16 @ 400 MHz 하한 17.7 ms의 78 %). 그래서 그 뒤에는 GEMM 자체를 키웠다. bundle과 컴파일러는 그대로이고, 하드웨어와 vtalib만 바뀌었다.

| 판 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | 1장<br>ms | fps | GOPS | 가동률<br>% | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|---|
| `_alux3_dma2`<br>(RTL load / store) | 256 | 400 / 400 | 204.8 | 22.58 | 44.3 | 164 | 80 | 58.16 → 55.67<br>(−2.49) |
| `p2c2`<br>(두 픽셀 × 배열 둘) | 1,024 | 391.7 / 391.7 | 802.2 | 10.67 | 93.7 | 347 | 43 | 안 잼<br>(x 제한으로 출력 조금 다름) |
| `2clk`<br>(GEMM 2배 클럭) | 512 | 278.1 / 556.25 | 284.8 | 18.47 | 54.1 | 200 | 70 | 같음 |
| `2clk _w2u`<br>(wgt HP 2개, uop LOAD) | 512 | 290 / 580 | 297.0 | 17.61 | 56.8 | 210 | 71 | 같음 |
| `2clka` B<br>(비동기 다리) | 512 | 403.07 / 579.41 | 296.7 | 16.90 | 59.2 | 219 | 74 | 같음 |
| B + bias 재사용<br>+ schedule | 512 | 403.07 / 579.41 | 296.7 | 16.53 | 60.5 | 224 | 75 | 같음 |
| K2(32 × 16) | 1,024 | 363.4 / 522.2 | 534.8 | 11.80 | 84.7 | 314 | 59 | 같음 |
| **K2 bn**<br>(이전 single 기본) | 1,024 | 403.07 / 579.41 | 593.3 | **10.86** | **92.1** | **341** | 57 | 같음 |
| 2b(32 × 32)<br>(하드웨어 clip) | 2,048 | 403.1 / 579.4 | 1,186.6 | 8.97 | 111.5 | 412 | 35 | 같음(−128 weight 없음) |
| **2b + `_rqa`**<br>(single 기본, §5.3) | 2,048 | 398.1 / 572.3 | 1,172.0 | **8.74** | **114.5** | **424** | 36 | 같음 |

- 클럭당 MAC: 밖(EVTA) 클럭 한 번의 MAC으로, DPU(데이터 클럭 281 MHz당 2,048 MAC)와 같은 기준이다. GEMM이 자기 클럭에서 도는 판(`2clk`, `2clka`)은 GEMM 클럭을 밖의 2배로 보고 GEMM 배열의 MAC × 2로 적었다(실제 비: 2clk 2.0, 2clka 1.44, g2a 1.44, g2b 1.38). K2 / 2b는 짝 step의 값이다. **peak는 실제 GEMM 클럭으로 계산했다**(2 × GEMM 배열의 MAC × GEMM 클럭). GOPS = 3.700 GOP × fps.
- top-1 "같음": 7개 모델 conv dump(Resnet18 20개)가 기준판과 byte까지 같아 55.67 %다. 2b는 weight를 −127로 자르지만 Resnet18에는 −128 weight가 없어 출력이 같다.
- 측정: OMP 1, `run_prof.sh -n 25`, 판을 번갈아 2번 평균. 줄마다 같은 날 쟀지만 줄끼리는 날이 다를 수 있다(1 % 안팎). 원자료: [evta_perf_latest.md](evta_perf_latest.md) §0, [evta_gemm_2clk.md](evta_gemm_2clk.md) §9–10.

- **22.15 → 10.86 ms(2.04배).** 가장 큰 몫은 32 × 16 GEMM이다. 같은 판에서 짝을 끄고 켜면 18.10 → 11.80 ms(−35 %)다. 0단계 추정(EVTA run 15.19 → 9.01 ms, −6.18)과 실측(−6.30)이 맞았다.
- **p2c2(GEMM 4배, 10.67 ms)도 비슷하게 빠르지만 기본으로 하지 않았다.** x를 −127로 잘라 출력이 조금 달라지고, DeiT가 느리고, multi4에 들어가지 않는다.
- **가동률이 떨어진다(80 → 57 %).** GEMM이 빨라질수록 GEMM 밖(ALU, LOAD / STORE, run 시작 / 끝)의 몫이 커진다. 비용 모델([evta_gemm_2clk.md](evta_gemm_2clk.md) §10.3)로 보면 Resnet18은 GEMM을 반으로 해도 LOAD / STORE를 모두 없앤 이득이 0.38 ms뿐이다. 남는 것은 주로 ALU와 run 시작 / 끝이다.
- **2b(32 × 32)가 가장 빠르다(8.97 ms, K2 대비 −17.4 %).** 2026-12-08에 K2와 같은 403 / 580 MHz로 맞췄다(t8, `Congestion_SpreadLogic_medium` + 배선 뒤 phys_opt). 같은 클럭에서 O2가 10.88 → 8.97 ms를 줄인다. 그 전 판들은 클럭을 낮춰야 했다(364 / 523: 9.88 ms). weight −128 → −127은 load DMA가 하드웨어로 한다([evta_gemm_32x32.md](evta_gemm_32x32.md) §4).


### 5.2 32 × 32 GEMM 2b (2026-12-07 ~ 08)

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
- 자세한 기록: [evta_gemm_32x32.md](evta_gemm_32x32.md) §3–4, 코드 리뷰 [evta_gemm_2clk_code_review.md](evta_gemm_2clk_code_review.md) §12.

**검증.** 7개 모델 conv dump 1,267개가 K2 판에서 weight만 −127로 자른 것(`EVTA_WCLIP=1`)과 byte까지 같다. Resnet18에는 −128 weight가 없어 출력이 K2 판과 같다(top-1 55.67 % 그대로).
- **Resnet18에서 찾은 버그:** 커널 수를 짝수로 맞추며 layer1(28 × 28 tile, thread 2)의 nF가 1 → 2가 되자, residual을 inp에 넣는 영역이 4,096 entry를 넘었다(보드 dump 80개 중 72개 틀림). 같은 Resnet18 bundle을 PC 시뮬레이터 vtalib에 붙여 재현하고(배열 밖 쓰기), residual이 들어갈 때만 nF를 늘리게 고쳤다.

| 판 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | peak<br>GOPS | 1장<br>ms | fps | GOPS | 가동률<br>% | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|---|
| K2 bn(32 × 16) | 1,024 | 403.1 / 579.4 | 593.3 | 10.86 | 92.1 | 341 | 57 | 58.16 → 55.67<br>(−2.49) |
| 2b, O2 끔 | 1,024 | 403.1 / 579.4 | 1,186.6 | 10.88 | 91.9 | 340 | 29 | 같음 |
| **2b, O2 켬**<br>(single 기본) | 2,048 | 403.1 / 579.4 | 1,186.6 | **8.97** | **111.5** | **412** | 35 | 같음 |

- 1장 ms: OMP 1, `run_prof.sh -n 25`(× 4), 세 줄을 번갈아 2번 평균(2026-12-08). 클럭당 MAC은 밖 클럭 기준(GEMM 클럭을 밖의 2배로 셈), peak는 실제 GEMM 클럭으로 계산했다.
- **K2보다 17.4 % 빠르다.** O2를 끄면 K2와 같으므로(10.88 ms) DSP 패킹과 더 긴 weight 채우기(18 → 21 cycle)의 손해는 보이지 않는다. 이득은 모두 O2가 출력 채널 방향 GEMM step을 반으로 줄인 몫이다.
- 가동률이 35 %로 낮아진 것은 GEMM이 빨라질수록 GEMM 밖(ALU, LOAD / STORE, run 시작 / 끝)의 몫이 커지기 때문이다. 다음 후보는 ALU / reset을 두 반쪽에 명령 하나로 내기, O2에서 한 번에 도는 커널 수(`nFilterinLoop`)를 2배로 해 입력 재LOAD 줄이기다.
### 5.3 ALU rq 결과를 acc에도 (2026-12-10, [evta_alu_rqacc.md](evta_alu_rqacc.md))

**왜:** residual conv(conv 결과에 지름길 입력을 더하는 conv)는 conv 결과를 int8로 requantize(줄이고 자르기)한 뒤 더한다. 그 requantize가 acc 안에서 ALU 명령 세 개(SHR 오른쪽 shift, MAX 아래 자르기, MIN 위 자르기)로 돌았다. ALU의 rq 회로는 결과를 out에만 써서 acc에서는 쓸 수 없었기 때문이다. Resnet18에는 이런 conv가 8개 있다.

**어떻게:** ALU 명령의 빈 bit 하나를 `rq_acc`로 했다. 켜면 rq한 int8을 sign-extend해 acc에도 쓴다. vtalib-systolic은 판 이름에 `_rqa`가 있으면 세 명령 대신 SHR + rq clip 한 명령을 낸다. 값이 같아 출력 byte가 같다(`EVTA_RQ_ACC=0`이면 전처럼 세 명령).

| 판 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | 1장<br>ms | fps | GOPS | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|
| single 2b | 2,048 | 403.1 / 579.4 | 8.92 | 112.1 | 415 | 58.16 → 55.67<br>(−2.49) |
| **single 2b + `_rqa`** | 2,048 | 398.1 / 572.3 | **8.74** | **114.5** | **424** | 같음 |
| multi4 g2b<br>(4개 동시) | 4 × 512 | 360.0 / 495.0 | 18.16 | 220.3 | 815 | 같음 |
| multi4 g2b + `_rqa`, HP 333<br>(4개 동시) | 4 × 512 | 360.0 / 495.0 | 17.86 | 224.0 | 829 | 같음 |
| **multi4 g2b + `_rqa`, 350 / 525**<br>**(4개 동시, 지금 기본)** | 4 × 512 | 350.0 / 525.0 | **17.04** | **234.7** | **868** | 같음 |

- **측정:** single은 OMP 1, `run_prof.sh -s _pcsysO -n 25`(4 × 25장)의 전체 시간 / 100, 2b와 번갈아 2번(2026-12-11). 첫 장을 뺀 `THROUGHPUT` 값은 7.72 → 7.54 ms(−2.3 %)다. multi4는 copy들이 각자 돌고 copy당 100장, 번갈아 3번이다. 1장 ms = 4 × 1000 / fps(copy 하나 기준).
- **검증:** Resnet18 conv dump가 기준판과 byte까지 같다(single 80개, multi4 copy 0 40개). 그래서 top-1이 그대로다.
- single의 클럭은 2b보다 1.2 % 낮다(배선이 혼잡해 MMCM을 낮춤). multi4 350 / 525는 HP 333 판의 배치 / 배선을 그대로 두고 MMCM만 바꾼 판이다. EVTA 클럭이 3 % 낮지만 GEMM이 6 % 빨라 Resnet18이 +4.8 %다(같은 날 번갈아 잰 HP 333 판 223.9 fps 대비).
- **Resnet50보다 이득이 작다(single −2.0 % 대 −8.4 %).** Resnet50은 residual conv가 16개이고, 그 conv들이 출력 채널이 많은 1×1 conv라 ALU 단계의 몫이 크다. Resnet18은 3×3 conv의 GEMM 몫이 커서 ALU 몫이 작다.

### 5.4 conv0 + maxpool에도 32 × 32 GEMM의 짝 (2026-12-11, [resnet50_optimization.md](resnet50_optimization.md) §5.9–5.10)

Resnet50Tv를 DPU S와 견주며 시간을 층마다 나눠 보니, conv0 + maxpool이 32 × 32 배열의 1/4로 돌고 있었다. pool이 합쳐진 conv에는 vtalib이 K2 / O2 짝을 쓰지 않았기 때문이다. Resnet18도 conv0이 같은 모양이다.

| 단계 | 1장<br>ms | fps | GOPS | 차이<br>% |
|---|---|---|---|---|
| single 2b + `_rqa`(§5.3) | 8.74 | 114.5 | 424 | |
| conv0 + pool에 짝(vtalib, `EVTA_POOL_PAIR`) | 7.81 | 128.0 | 474 | −10.6 |
| 호출이 run을 시작만 하고 돌아옴(vtalib, `EVTA_ASYNC`) | 7.77 | 128.7 | 476 | −0.5 |
| conv0 tile 8 × 28 → 28 × 28(bundle 다시 만듦) | **7.64** | **130.9** | **484** | −1.7 |

- 1장 ms = `run_prof.sh -s _pcsysO -n 25`의 전체 시간 / 100(이 문서의 다른 single 값과 같은 방식). 첫 장을 뺀 `THROUGHPUT` 값은 7.54 → 6.61 → 6.57 → 6.45 ms다.
- residual 덧셈을 짝 step 하나로 하는 것(`EVTA_RES_PAIR`)은 Resnet18에서 차이가 없었다(3 × 3 residual conv의 weight가 단위 weight 자리를 비우지 못하거나 반쪽 커널 수가 달라 짝이 되지 않음).
- conv0 dump와 모든 conv dump(80개)가 앞 단계와 같다. `EVTA_RES_CHECK=1`로 conv0 + pool이 conv + CPU maxpool과 0 / 200,704 differ다. top-1 55.67 % 그대로다.
- multi4(16 × 16, 짝 없음)는 바뀌지 않는다. multi4 bundle은 conv0 8 × 28을 그대로 쓰고, run을 시작만 하고 돌아오는 것은 EVTA가 여럿인 판에서 끈다(느려서).

## 6. multi4 처리량의 변화

EVTA 4개에 bundle copy 4개를 동시에 돌린다(OMP 1).

| 단계 | 100회 wall<br>(4 copy) ms | copy 하나<br>1장 ms | fps<br>copy 시간 기준 | GOPS<br>copy 시간 기준 | fps<br>wall 기준 | GOPS<br>wall 기준 |
|---|---|---|---|---|---|---|
| 시작 | 약 3,909 | 153–160 | 25.0 | 92 | 25.6 | 95 |
| ① layout 유지 | 2,793 | 94.9 | 42.1 | 156 | 35.8 | 132 |
| ② residual fusion | 1,851 | 70.7 | 56.6 | 209 | 54.0 | 200 |
| maxpool EVTA | 1,471 | 56.1–56.5 | 70.8 | 262 | 68.0 | 252 |
| transpose 16 byte | 1,314 | 49.5 | 80.8 | 299 | 76.1 | 282 |
| buffer pool | 1,189 |  |  |  | 84.1 | 311 |
| CPU fc NEON | 1,089–1,131 | 41.2 | 97.1 | 359 | 88.4–91.8 | 327–340 |
| fc EVTA |  | 40.56 | 98.6 | 365 |  |  |
| 전처리 합치기 | 1,060.5 | 37.59 | 106.4 | 394 | 94.3 | 349 |
| replay | 977.9 | 34.99 | 114.3 | 423 | 102.3 | 378 |
| conv0 pack | 827.3 | 29.76 | 134.4 | 497 | 120.9 | 447 |
| conv0 + pool | **820.3** | 29.37 | 136.2 | 504 | 121.9 | 451 |
| 하드웨어 세 단계<br>(multi4 400 MHz rq) | 25회 678.6<br>(`_sysprof -l -r`) | EVTA마다<br>23.44–23.56 |  | **610.4**<br>(busy union) |  |  |
| conv0 입력 겹침 |  | **24.58–24.67** | 162.1 | **600** |  |  |
| multi4 `_amul` hp322 bitstream,<br>bundle을 지금 컴파일러로 다시 만듦 |  | 24.02 | 166.5 | 616 |  |  |
| 호출마다 CPU 시간 줄이기<br>(replay 명령 사본, thread별 pool) |  |  | 169.9 →<br>172.0 | 629 →<br>636 |  |  |
| 1×1 weight 한 LOAD (`EVTA_WGT_FIT`),<br>`_dw` bitstream |  |  | **173.5** | **642** |  |  |
| `perf_record.sh`<br>(한 가지 방법, 3번 평균) |  | `_amul` 23.36 | `_amul` 171.3<br>`_dw` 170.3 | `_amul` 634<br>`_dw` 630 |  |  |
| RTL load / store<br>`_amul_dw_dma2` 396 MHz, HP 333 |  | 21.87 | 182.9 | 677 |  |  |
| GEMM 다른 클럭(비동기 다리)<br>g2a 309.8 / 445.2 MHz |  | 20.79 | 192.4 | 712 |  |  |
| ring 좁혀 다시 빌드<br>g2b 360.0 / 495.0 MHz, HP 313 |  | 18.57 | 215.4 | 797 |  |  |
| copy들이 각자 돎(`MULTI_FREE=1`),<br>지금 vtalib으로 다시 빌드 |  | 18.40 | 217.4 | 804 |  |  |
| multi4 bundle을 g2b에서 찾은<br>schedule로(`-vta-sched-multi`) |  | 18.16 | 220.3 | 815 |  |  |
| ALU rq 결과를 acc에도<br>`_rqa` 360 / 495, HP 333 |  | 17.86 | 224.0 | 829 |  |  |
| **같은 배치, 클럭 350 / 525**<br>**(multi4 기본)** |  | **17.04** | **234.7** | **868** |  |  |

- **fps 계산:** copy 시간 기준은 4 × 1000 / (copy 하나 1장 ms, 범위면 느린 쪽)이다. `_amul` bitstream 줄부터의 fps도 이 기준이다. wall 기준은 100장 / 100회 wall이다. 첫 장과 시작 시간이 들어 있어 대개 copy 시간 기준보다 낮다(§3의 단계들에서 5–15 %). GOPS = 3.700 GOP × fps다.
- `_amul` bitstream 줄부터의 fps는 copy마다 25장, 4개 동시의 처리량이다. GOPS는 3.700 GOP × fps다(아래 §6.1).
- 마지막 세 줄(`dma2`, g2a, g2b)은 `m4perf.sh`(PC cross build `_pcsysuop`, `.i8` 입력, 세 판 번갈아 2번 평균)로 쟀다([evta_gemm_2clk.md](evta_gemm_2clk.md) §10.6–10.7). copy 시간 = 4 × 1000 / fps. EVTA 4개 모두 conv dump가 기본판과 같아 top-1은 55.67 % 그대로다.
- g2b의 797 GOPS는 그 판의 이론 최대 1,013.8 GOPS(4 × 256 MAC × 2 × 495.0 MHz)의 79 %다. 이론 최대가 커져 가동률은 11-27(78 %)과 비슷하다.
- 마지막 네 줄(12-09 ~ 10)은 `_pcsysO`, copy들이 각자 돌고 copy당 100장, 판을 번갈아 3번 평균이다(각자 돎 줄은 copy당 25장). 지금 판의 868 GOPS는 이론 최대 1,075.1 GOPS(GEMM 525.0 MHz)의 81 %다. 자세한 것은 §5.3, [evta_alu_rqacc.md](evta_alu_rqacc.md) §5.2.
- multi4에는 32 × 16 GEMM(K2)을 넣지 못한다. K2 EVTA 하나가 DSP 589개인데, 이 보드는 고장 난 row Y219 아래에 DSP 1,044개, 위에 1,440개뿐이다.
- 11-27의 두 줄(173.5와 171.3 fps)은 재는 법이 다르다(실행 파일, 횟수). 최고값은 173.5 fps, 같은 방법으로 다른 모델과 함께 잰 값은 `evta_perf_latest.md`의 171.3 fps다.

### 6.1 EVTA 4개 동시 GOPS: 하드웨어 세 단계의 610.4 GOPS와 그 뒤

**두 가지 GOPS.** 이 문서와 그 근거 문서에는 multi4 GOPS가 두 가지로 나온다.

|  | busy union GOPS (`_sysprof`) | 그림 기준 GOPS (`_sys`, `perf_record.sh`) |
|---|---|---|
| 식 | copy 4개의 conv 연산량 / EVTA가 하나라도 도는 시간 | 1장 GOP(3.700) × 4개 동시 fps |
| 시간에 드는 것 | EVTA가 도는 시간만 | CPU 일, 호출 사이 빈틈까지 전부 |
| 1장 연산량 | 3,628 Mops(§0의 하한 계산과 같은 값) | 3,700 Mops(`run_prof.sh`가 찍는 값) |
| 묻는 것 | EVTA 4개가 얼마나 같이 바쁜가 | 한 초에 그림을 몇 장 처리하나 |

**610.4 GOPS(하드웨어 세 단계)의 조건과 뜻:**
- bitstream: `vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_400mhz_rq.bin`
  - systolic GEMM 400 MHz, 하드웨어 세 단계(ALU imm II 1, bias reset, requantize)
  - placer `ExtraNetDelay_high`, post-route phys_opt, Y219 행의 net 하나를 RapidWright로 다시 배선. WNS +0.002 ns
- 재는 법: `hw_multievtax4/script/run_prof.sh -s _sysprof -n 25 -l -r MultiEVTAResnet18Test`
  - `-l`은 EVTA 호출마다 copy 넷이 barrier에서 만나는 lockstep, `-r`은 `chrt -f 10`이다.
  - runs 2–25의 중앙값을 번갈아 두 번 쟀다.
- 결과:
  - EVTA마다 23.44 / 23.56 / 23.56 / 23.44 ms
  - busy union 610.4 GOPS, 25회 `total_time` 678.6 ms
  - 이론 최대 4 × 204.8 = 819.2 GOPS의 **75 %**다. EVTA 하나는 3,628 / 23.5 ≈ 154 GOPS이므로, 넷이 거의 끝까지 함께 돌았다(4 × 154 = 617).
  - 바로 앞 단계(bias reset, 583.8 GOPS)보다 +4.6 %이고, 395.8 MHz 판(605.1)보다 +0.9 %다.
- 확인: probes 40/40, golden 3 PASS, Resnet18 `EVTA_DUMP_CONV` 80개가 395.8 MHz 판과 바이트까지 같다.
- 자세한 기록: `evta_runtime_compare.md` §7.18, `evta_isa_ext.md`

**다른 GOPS 숫자와의 관계:**
- **conv0 schedule 단계의 617.2 GOPS**(`evta_runtime_aot.md` §5)도 busy union이다. 그러나 그때는 EVTA 하나가 29.75 ms에 156 GOPS로 적혀 있다. 이는 1장 연산량을 약 4.64 Gops로 센 것이라 하드웨어 세 단계의 값과 바로 비교하지 않는다.
- **처음 측정한 609.7 GOPS**([evta_multi4_609gops_report.md](evta_multi4_609gops_report.md))는 Resnet18이 아니다. ResConv10(3 × 3, 7 × 7 × 512) 하나를 EVTA마다 400번 되풀이한 값이다(333 MHz HLS GEMM, 이론 최대의 89 %).
- **지금의 642 GOPS**(173.5 fps)는 그림 기준이다. CPU 일까지 든 시간인데도 하드웨어 세 단계의 busy union보다 크다.
  그 사이 LOAD 앞당기기(EVTA 시간), 호출마다 CPU 시간 줄이기, 1×1 weight 한 LOAD가 들어갔기 때문이다.
  같은 연산량(3,628 Mops)으로 고치면 173.5 × 3.628 = 629 GOPS다.
- 하드웨어 세 단계 뒤의 Resnet18 busy union 기록은 문서에 없다. 지금 판의 값은 `_sysprof` 실행 파일을 지금 bitstream(`BIN=`)으로 위 명령처럼 돌리면 나온다.

**4 copy를 같이 돌리면 copy마다 조금 느려진다(§7.19 ⑧, Resnet50으로 잼):**
- 어느 쌍이든 약 +0.9 ms다. DDR controller를 같이 쓰기 때문이다.
- HP1 + HP2 쌍은 0.35 ms가 더 붙는다.
- 4개를 다 돌리면 +2.5–2.95 ms다.
- 대역이 아니라 load latency가 늘어나는 것이다(EVTA당 약 1 GB/s).

## 7. 작업 중 발견하고 고친 결함

| 결함 | 증상 | 고친 곳 (§) |
|---|---|---|
| libcma flush에 `dsb` 없음 | multi4가 약 400회에 한 번 멈춤 | vtalib `VTAFlushCache` (§7.7) |
| `fullyconnected_evta_packed`에 replay 없음 | fc만 매번 JIT | vtalib (§7.11) |
| `_zerofill`이 N > 1에서 batch를 섞음 | (N = 1에서는 안 드러남) | vtalib transpose (§7.4) |
| vtalib 명령 pad 비트가 0으로 채워지지 않음 | 새 필드(`rq_*`)에 쓰레기 | `NextInsn()` (§7.18) |
| vt 2 더미 tile의 채널 블록 식 | 7×7보다 작은 출력에서 오답 | 두 vtalib (§7.19 ③) |
| bias entry가 thread 1의 acc를 덮음 | VGG16 conv0 오답(HLS, 시뮬레이터) | `conv_kernel` (§7.19 ⑤) |
| multi buffer에서 마지막 thread의 bias가 acc 밖 | systolic multi4 VGG16 오답 | systolic `conv_kernel` (§7.19 ⑦) |
| vt가 출력 블록 수를 못 나누면 계산 없음 | (DeiT에서 발견, Resnet18은 짝수라 무관) | 두 vtalib (§7.28) |

## 8. 지금 상태와 남은 것

### 8.1 DMA 묶기 단계의 상태 (single, OMP 1, 23.27 ms)

11-27에는 single 22.15 ms(`_alux3` 400 MHz, 45.1 fps, 167 GOPS), multi4 4개 동시 171–174 fps였다. 지금은 single 7.64 ms(32 × 32 GEMM 2b + `_rqa` 398 / 572, conv0 + pool 짝, 130.9 fps), multi4 234.7 fps(868 GOPS)다(§5.1–5.4, §6). 아래 나누기는 DMA 묶기 단계에서 잰 것이다.

| 항목 | ms |
|---|---|
| EVTA 호출 합 (`convolution_wo_tr` 등) | 22.65<br>(약 160 GOPS, 하한 17.7 ms의 78 %) |
| CPU fc / 기타 | 0.13 + 약 0.5 |

CPU 몫은 거의 없어졌다. 이제 시간은 EVTA가 정한다.

### 8.2 다음 후보 (§7.17과 그 뒤 측정 기준, 추정)

| 후보 | 내용 | 예상 | 비고 |
|---|---|---|---|
| reg-reg ALU II = 1 | pool MAX, residual ADD는 acc를 두 개 읽음 | 약 −0.25 ms | acc bank 분할이나 포트 추가로<br>BRAM 비용이 큼 |
| conv0 tile 키우기,<br>1×1 downsample을 같은 입력의 conv와 합치기 | 소프트웨어 | 각각 수백 µs |  |
| 여러 층을 한 명령 stream으로 | 다음 층의 LOAD가 앞 층의 STORE와 겹침 | 약 −1 ms | runtime(구간 제출) |
| **한 장을 EVTA 4개로** | 층마다 출력 채널(KN)이나 행을 나눔.<br>지금 multi4는 처리량만 늘림 | 1장 약 23 → 7–9 ms | `convolution_wo_tr`이 핸들 배열을 받고,<br>start / wait를 나누는 API |
| GEMM 32×32 / 2배 클럭 | MAC 4배 또는 처리량 2배 | EVTA 약 2.5배<br>(weight 대역에 막힘, §6) | **12-07에 일부 했다**(§5.1): 2배 클럭 + 32 × 16으로 22.15 → 10.86 ms.<br>32 × 32(2b)는 시험판 |
| multi4 하드웨어 | HP 포트 앞 register slice 빼기(Y219 fence가 필요 없는 보드),<br>HP1 / HP2 공유 피하기 | copy당 1–3 ms | 비트스트림 |
| 다른 NPU와 비교 | 같은 ZCU102 DPU는 Resnet18 약 5.4 ms(스레드 1개),<br>효율은 우리가 높음(75 % 대 60 %) |  | `kv260_product_compare.md` §3.2 |

- 예상 열은 후보마다 단위가 달라 칸에 단위를 적었다.

### 8.3 배운 것

1. **runtime의 단위가 성능을 정했다.**
   - DAE 하드웨어는 처음부터 93 % 효율을 낼 수 있었다.
   - 시간을 잡아먹은 것은 conv마다 layout 왕복, 할당, CPU 연산, 명령 생성이었다.
   - 그것을 없애는 것만으로(하드웨어 변경 없이) 148.7 → 28.8 ms가 됐다.
2. **하드웨어를 바꾸기 전에 쟀다.**
   - `EVTA_MEMEXP`로 "층을 SRAM 안에서 잇는 하드웨어"의 상한이 1 ms뿐임을 확인하고 만들지 않았다.
   - `EVTA_REPLAY_DUMP`와 runbench로 ALU II가 진짜 원인임을 확인한 뒤에 고쳤다.
3. **ISA는 남는 비트를 쓰고, 비트스트림 이름으로 켰다.**
   - bias reset과 requantize는 명령의 pad 비트를 썼고, vtalib이 비트스트림 이름(`bias`, `_rq`)을 보고 켰다.
   - 그래서 이전 비트스트림과 같은 실행 파일로 비교할 수 있었다.
   - 다음 ISA 개정은 이것을 정식 버전 관리로 바꿔야 한다(`unified_runtime_plan.md`의 장치 능력 조회).
4. **검증 도구를 먼저 만들었다.** 모든 단계를 byte 단위로 비교할 수 있었기 때문에 빠르게 진행할 수 있었다. 쓴 도구는 `EVTA_DUMP_CONV`(층 출력 dump), `EVTA_RES_CHECK`(CPU 경로와 실행 중 비교), golden, C 모델 → RTL testbench → CSim 순서다.

## 9. 재현과 단계별로 끄는 방법

### 9.1 측정

```bash
cd ~/JO/npuprg/nestc2_clion/nest-compiler/vtabundles_xcmpl
sudo hw/script/run_prof.sh -s _systimed -r Resnet18Test          # 1장, 1코어, 문장별
sudo hw/script/run_prof.sh -s _systimed -r -t 4 Resnet18Test     # 4코어
sudo hw/script/run_prof.sh -s _sysprof -r Resnet18Test           # EVTA 호출별 시간과 GOPS
sudo /bin/sh -c "hw_multievtax4/script/run_prof.sh -s _sysprof -n 25 -l -r MultiEVTAResnet18Test"   # multi4
sudo hw/script/run_all.sh Resnet18Test                           # golden (HLS 380 MHz)
```

### 9.2 끄는 방법은 세 종류다

단계마다 끄는 방법이 어디에 걸려 있는지가 다르다. **`vtabundles_xcmpl`의 cmake / make 옵션이나 vtalib 빌드 옵션으로 끄는 단계는 없다.**

| 종류 | 언제 정해지나 | 주는 곳 | 다시 빌드 | 해당 단계 |
|---|---|---|---|---|
| **A. 번들 생성 옵션**<br>(`-vta-*`) | 번들 C++를 생성할 때.<br>`VTA.cpp` / `VTASave.cpp`가 읽고, 결과가 생성된 `.cpp` / `.weights.bin`에 들어간다 | `model-compiler` 명령줄 | 번들 다시 생성<br>+ 실행 파일 다시 빌드 | layout 유지, residual fusion, maxpool EVTA, fc EVTA,<br>전처리 합치기, conv0 pack, conv0 + pool |
| **B. 실행 환경변수**<br>(`EVTA_*`) | 실행할 때 vtalib이 `getenv`로 읽는다 | 실행 명령의 환경 | 필요 없음 | buffer pool, `dsb sy`, replay, bias reset, requantize,<br>최소 tile, conv0 입력 겹침, DMA 묶기 |
| **C. 비트스트림** | 실행 직전에 FPGA에 올린다 | `run_prof.sh` / `run_all.sh`의<br>`BIN=<파일>` 환경변수 | 필요 없음 | ALU II = 1, bias reset, requantize 하드웨어 |

- **끌 수 없는 단계:** 16 byte transpose(§3.4), CPU fc NEON(§3.6), vt 2 결함 수정 같은 코드 개선은 스위치가 없다. 이전 동작이 필요하면 그 commit 이전의 vtalib으로 빌드해야 한다.
- **실행 파일의 종류(`_systimed`, `_sysprof`, `_sys`, 접미사 없음)는 측정 방식과 vtalib을 고르는 것이다.** 단계를 켜고 끄는 것과는 별개다(§9.5).

### 9.3 A. 번들 생성 옵션: `model-compiler`에 붙여 번들을 다시 만든다

`-vta-keep-layout` 같은 옵션은 `model-compiler`의 명령줄 옵션이다. 번들은 보드의 simulator 빌드(`Debug2_remote`)에 있는 `model-compiler`가 만든다. 옵션을 바꾸면 생성되는 C++ 코드 자체가 달라진다. 예를 들어 `-vta-fuse-pool=false`이면 `convolution_wo_tr_pool` 호출 하나 대신 `convolution_wo_tr`와 `maxpool_evta` 두 호출이 생긴다. 그래서 번들을 다시 생성하고 실행 파일을 다시 빌드해야 한다. 실행할 때는 줄 것이 없다.

**Resnet18 번들의 생성 규칙은 `vta/bundles/Resnet18Test/CMakeLists.txt`에 고정돼 있다.** 그 파일에 옵션을 더하면 `Debug2_remote`에서 cmake가 다시 돌고, Glow 거의 전체가 다시 빌드된다(약 1시간). 그래서 **`model-compiler`를 직접 불러 다른 디렉터리에 만든다.** 다음은 보드에서 확인한 절차다.

```bash
# 1) 보드: 옵션 하나를 바꾼 번들을 따로 생성 (예: -vta-fuse-pool=false)
D=~/JO/npuprg/nestc2_clion/nest-compiler/Debug2_remote
B=$D/vta/bundles/Resnet18Test                 # calibration yaml이 여기 있다
O=~/JO/deit_tmp/r18_nofusepool                # 아무 작업 디렉터리 (hw/는 건드리지 않음)
mkdir -p $O && cd $O                          # model-compiler는 ./VTASkipQuantizeNodes.txt를 읽으므로 빈 디렉터리에서 돌린다
export TVM_HOME=$D/../tvm PYTHONPATH=$D/../tvm/python TVM_LIBRARY_PATH=$D/tvm
$D/glow/bin/model-compiler -g -model=$D/models/mxnet_exported_resnet18.onnx -backend=VTA \
  -emit-bundle=$O -bundle-api=dynamic -model-input=data,float,[1,224,224,3] \
  -load-profile=$B/mxnet_exported_resnet18_calib_1.yaml -quantization-schema=symmetric_with_power2_scale \
  -vta-fuse-pool=false > gen.log 2>&1
head -20 $O/mxnet_exported_resnet18.cpp       # 머리 주석에 "-vta-fuse-pool=0"이 찍혔는지 확인

# 2) 실행 파일 폴더에 넣고 빌드 (hw/Resnet18Test의 .cpp / .h / .weights.bin을 바꿈)
X=~/JO/npuprg/nestc2_clion/nest-compiler/vtabundles_xcmpl
cp $O/mxnet_exported_resnet18.{cpp,h,weights.bin} $X/hw/Resnet18Test/
(cd $X/build_systimed && make -j2 vtaMxnetResnet18Bundle)     # 필요한 build dir마다

# 3) 측정
cd $X && sudo hw/script/run_prof.sh -s _systimed -r Resnet18Test

# 4) 원래 번들로 되돌리기: Debug2_remote의 원래 생성물을 다시 복사하고 다시 빌드
python3 $X/collect_hw_bundles.py Resnet18Test
(cd $X/build_systimed && make -j2 vtaMxnetResnet18Bundle)
```

- **옵션 형식:** `-vta-fuse-pool=false`, `=0`, `=true`, `=1` 모두 된다.
- **옵션 여러 개:** 한 줄에 함께 줘도 된다. 앞 단계를 끄면 뒤 단계는 조건이 안 맞아 저절로 빠진다. 예를 들어 `-vta-keep-layout=false`이면 residual fusion, maxpool EVTA, conv0 + pool도 함께 빠진다(모두 EVTA layout을 전제로 한다).
- **어떤 옵션으로 만든 번들인지 확인하기:** 생성된 `.cpp` 맨 앞 주석에 모든 `-vta-*` 값이 기본값까지 찍힌다(`head -20 hw/Resnet18Test/mxnet_exported_resnet18.cpp`). 옵션 이름과 뜻의 전체 목록은 `docs/evta_user_manual.md` §3.3에 있다.
- **`collect_hw_bundles.py`의 부작용:** `hw/script/run_all.sh`도 다시 쓰지만, 템플릿이 git의 파일과 같으므로 바뀌는 것은 없다.
- **multi4 copy:** `vta/multievta_bundles/MultiEVTAResnet18Test/CMakeLists.txt`의 플래그(copy i는 `-index-multi-evta=$((1<<i))`, `-network-name=mxnet_exported_resnet18_<i>`)에 같은 옵션을 붙여 4번 만든다(`docs/evta_user_manual.md` §3.1).
- **다른 모델:** MobileNetV2 / DeiT는 생성 스크립트가 옵션을 그대로 넘긴다(`vtabundles_xcmpl/gen_mobilenetv2_bundle.sh -vta-evta-depthwise=0`, `gen_deit_bundle.sh -vta-matmul-heads=false` 식). 다만 결과는 `Debug2_remote/vta/bundles/<Dir>`에 바로 쓰이므로, 비교가 끝나면 옵션 없이 다시 생성해 둔다. Resnet50 / VGG16의 직접 호출 명령은 `~/JO/deit_tmp/regen2.sh`에 있다.

### 9.4 B. 실행 환경변수: 실행할 때 준다 (다시 빌드하지 않음)

`EVTA_*`는 vtalib이 실행 중에 `getenv`로 읽는다. 같은 실행 파일을 그대로 두고 값만 바꿔 비교할 수 있다.

```bash
cd ~/JO/npuprg/nestc2_clion/nest-compiler/vtabundles_xcmpl
# sudo는 보통 환경변수를 지운다: 변수를 sudo 안의 sh -c 문자열 안에 넣는다
sudo /bin/sh -c "EVTA_CONV_BURST=0 hw/script/run_prof.sh -s _systimed -r Resnet18Test"
sudo /bin/sh -c "EVTA_REPLAY=0 EVTA_BUF_POOL_MB=0 hw/script/run_prof.sh -s _systimed -r Resnet18Test"
# run_prof.sh를 거치지 않고 직접 돌릴 때도 같다(비트스트림을 먼저 올려야 함)
sudo /bin/sh -c "hw/script/load_bit.sh vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_400mhz_rq.bin && cd hw/Resnet18Test && EVTA_INPUT_STREAM=0 ./vtaMxnetResnet18Bundle_systimed ../../../glow/tests/images/imagenet/cat_285.png"
```

- **`sudo EVTA_X=0 hw/script/run_prof.sh ...`처럼 쓰면 안 된다.** sudo 설정(`env_reset`)에 따라 변수가 실행 파일까지 가지 않을 수 있다. `run_prof.sh`의 머리 출력 `env :` 줄에 넘어간 `EVTA_*` 변수가 찍히므로, 그것으로 확인한다.
- **vtalib에 따라 읽는 변수가 다르다.** 실행 파일 이름의 접미사로 vtalib이 정해진다(§9.5).

| 변수 | 끄는 단계 | `vta/vtalib` (HLS용: 접미사 없음, `_timed`, `_prof`) | `vtalib-zcu102-systolic` (`_sys`, `_systimed`, `_sysprof`) |
|---|---|---|---|
| `EVTA_BUF_POOL_MB=0` | buffer pool | ○ | ○ |
| `EVTA_NO_DSB=1` | `dsb sy` | ○ | ○ |
| `EVTA_REPLAY=0` | record / replay | ○ | ○ |
| `EVTA_BIAS_RESET=0` | bias reset | – (없음) | ○ |
| `EVTA_REQUANT=0` | requantize | – | ○ |
| `EVTA_MIN_TILE=7` | systolic 최소 tile 1 | – (항상 7) | ○ |
| `EVTA_INPUT_STREAM=0` | conv0 입력 겹침 | – (항상 한 번에) | ○ |
| `EVTA_CONV_BURST=0` | DMA 묶기 | – (묶기 없음) | ○ |
| `EVTA_SCHED=...` | (schedule 바꿔 끼우기) | – | ○ |

- 검증용 변수(`EVTA_DUMP_CONV=<dir>`, `EVTA_RES_CHECK=1`, `EVTA_REPLAY_LOG=2`, `EVTA_REPLAY_DUMP=<dir>`, `EVTA_MEMEXP=<mask>`)도 같은 방식으로 준다. 전체 목록은 `docs/evta_user_manual.md` §7에 있다.
- `EVTA_DUMP_CONV=<dir>`의 디렉터리는 실행 위치(`hw/Resnet18Test/`) 기준이다. 미리 만들어 두거나 절대 경로를 쓴다.

### 9.5 C. 비트스트림: `BIN=`으로 고른다

하드웨어 단계(ALU II = 1, bias reset, requantize)는 비트스트림에 들어 있다. 끄려면 이전 비트스트림을 올린다. 실행 파일은 같은 것을 쓴다.

```bash
sudo /bin/sh -c "BIN=vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_400mhz_bias.bin hw/script/run_prof.sh -s _systimed -r Resnet18Test"
```

| 비트스트림 (`/lib/firmware/`) | 들어 있는 하드웨어 단계 |
|---|---|
| `..._sa_400mhz.bin` | systolic 400 MHz만 |
| `..._sa_400mhz_alu1_epr.bin` | + ALU imm II = 1 |
| `..._sa_400mhz_bias.bin` | + bias reset |
| `..._sa_400mhz_rq.bin` (지금 `SYS_BIN`) | + requantize |
| `..._380mhz.bin` (지금 `BIN`) | HLS GEMM 380 MHz (`run_all.sh`, 접미사 없는 / `_timed` / `_prof` 실행 파일용) |

- **vtalib이 이름으로 기능을 켠다.** systolic vtalib은 올라간 비트스트림의 이름(`/tmp/evta_bitstream`)에 `bias`나 `_rq`가 있으면 bias reset을, `_rq`가 있으면 requantize를 켠다. 그래서 `BIN`만 바꾸면 소프트웨어도 따라 바뀐다. `EVTA_BIAS_RESET` / `EVTA_REQUANT`는 이 판단을 덮어쓴다. 기능이 없는 비트스트림에서 `=1`로 켜면 결과가 틀린다.
- **짝을 맞춰야 한다.** `-s _sys*` 실행 파일(systolic vtalib)은 `_sa_` 비트스트림에서만 맞다. 접미사 없는 / `_timed` / `_prof` 실행 파일(HLS vtalib)은 HLS 비트스트림에서만 맞다. `run_prof.sh`는 짝이 안 맞으면 머리에 `WARNING`을 찍는다.

**실행 파일 종류와 build dir** (`vtabundles_xcmpl/`, 각 build dir의 cmake 옵션으로 정해짐. 단계 끄기와는 무관):

| 실행 파일 접미사 | build dir | vtalib | 무엇을 재나 |
|---|---|---|---|
| 없음 | `build/` | `vta/vtalib` | golden (`run_all.sh`) |
| `_timed` / `_prof` | `build_timed/` / `build_prof/` | `vta/vtalib` | 문장별 wall time / EVTA 호출별 |
| `_sys` / `_systimed` / `_sysprof` | `build_sys/` / `build_systimed/` / `build_sysprof/` | `vtalib-zcu102-systolic` (`-DVTALIB=`) | 위와 같고 systolic 비트스트림용 |

### 9.6 단계별 정리

| 단계 | 끄는 방법 | 종류 | 무엇을 다시 해야 하나 |
|---|---|---|---|
| layout 유지 (§3.1) | `-vta-keep-layout=false` | A | 번들 생성 + 빌드 |
| residual fusion (§3.2) | `-vta-fuse-residual=false` | A | 번들 생성 + 빌드 |
| maxpool EVTA (§3.3) | `-vta-evta-maxpool=false` | A | 번들 생성 + 빌드 |
| 16 byte transpose (§3.4) | 없음 | – | 이전 vtalib |
| buffer pool (§3.5) | `EVTA_BUF_POOL_MB=0` | B | 없음 |
| CPU fc NEON (§3.6) | 없음 | – | 이전 vtalib |
| `dsb sy` (§3.7) | `EVTA_NO_DSB=1` | B | 없음 |
| fc EVTA (§3.8) | `-vta-evta-fc=false` | A | 번들 생성 + 빌드 |
| 전처리 합치기 (§3.9) | `-vta-fuse-preprocess=false` | A | 번들 생성 + 빌드 |
| record / replay (§3.10) | `EVTA_REPLAY=0` | B | 없음 |
| conv0 pack (§3.12) | `-vta-conv0-pack=false` | A | 번들 생성 + 빌드 |
| conv0 + pool (§3.13) | `-vta-fuse-pool=false` | A | 번들 생성 + 빌드 |
| ALU imm II = 1 (§4.2) | `BIN=..._sa_400mhz.bin` | C | 없음 |
| bias reset (§4.3) | `BIN=..._alu1_epr.bin` 또는 `EVTA_BIAS_RESET=0` | C / B | 없음 |
| requantize (§4.4) | `BIN=..._bias.bin` 또는 `EVTA_REQUANT=0` | C / B | 없음 |
| systolic 최소 tile (§5) | `EVTA_MIN_TILE=7` | B | 없음 |
| conv0 입력 겹침 (§5) | `EVTA_INPUT_STREAM=0` | B | 없음 |
| DMA 묶기 (§5) | `EVTA_CONV_BURST=0` | B | 없음 |

## 10. 결과

**Resnet18의 세 결과(2026-12-07).**
- **모델:** Resnet18을 EVTA에서 돌게 만들었다. conv0, residual add, maxpool, fc, 입력 전처리까지 EVTA 호출로 간다. top-1은 float 58.16 % → int8 55.67 %(−2.49 %p)다.
- **속도:** EVTA 4개로 **797 GOPS**, 목표 600 GOPS의 133 %다. 시작(92 GOPS)의 8.7배다.
- **fps:** EVTA 1개 **111.5 fps**(8.97 ms, 32 × 32 GEMM 2b), EVTA 4개 **215.4 fps**다. 시작(6.7 / 25.0 fps)의 16.6배 / 8.6배다.

| 결과 | 목표 | 구성 | 클럭당<br>MAC | 클럭<br>밖 / GEMM<br>MHz | 1장<br>ms | fps | GOPS | top-1 float → int8<br>% (%p) | 달성 |
|---|---|---|---|---|---|---|---|---|---|
| (시작) | – | EVTA 1개, conv만 EVTA,<br>layout 변환 · residual · pool · fc는 CPU | 256 | 400 / 400 | 148.7 | 6.7 | 25 | 58.16 → 52.61<br>(−5.55) | – |
| ① 모델 | Resnet18을 EVTA에서 | EVTA 1개(2b, 32 × 32) | 2,048 | 403.1 / 579.4 | **8.97** | 111.5 | 412 | 58.16 → 55.67<br>(−2.49) | **달성** |
| ② 속도 | 600 GOPS | EVTA 4개(multi4 g2b) | 4 × 512 | 360.0 / 495.0 | 18.57 | 215.4 | **797** | 58.16 → 55.67<br>(−2.49) | **달성**<br>(133 %) |
| ③ fps | 처음보다 빠르게 | EVTA 1개 / EVTA 4개 | 위와 같음 | 위와 같음 | 8.97 /<br>18.57 | **111.5 /<br>215.4** | 412 /<br>797 | 58.16 → 55.67<br>(−2.49) | ×16.6 / ×8.6 |

- **열:** 클럭당 MAC = 밖(데이터) 클럭 한 번의 곱셈-덧셈 수. GEMM이 자기 클럭에서 도는 판은 GEMM 클럭을 밖의 2배로 보고 GEMM 배열 MAC × 2로 적었다(실제 비 1.44 / 1.38). 클럭 열은 밖(EVTA) / GEMM 클럭이다(GEMM이 따로 없는 판은 같은 값, DPU는 데이터 / DSP 클럭). EVTA 4개 줄의 1장 ms는 copy 하나의 시간(4 × 1000 / fps)이다. GOPS = 3.700 GOP × fps.
- **top-1:** ImageNetV2 10,000장. 시작 줄은 정확도 고침(conv0 bias 반올림, calibration 그림 200장) 전의 값이다. 속도를 위한 단계는 모두 EVTA 출력 byte가 이전과 같아(conv dump 비교) 정확도가 바뀌지 않았다.
- **가동률:** EVTA 4개 797 / 1,013.8 GOPS = 79 %, EVTA 1개 412 / 1,186.6 GOPS = 35 %.
- **DPU와:** ZCU102의 AMD Model Zoo 표에는 ImageNet Resnet18이 없다. KV260의 DPU(B4096 1개, 300 MHz)는 186 fps(1 thread)다([kv260_product_compare.md](kv260_product_compare.md)). EVTA 4개(215.4 fps)가 그 116 %다(보드와 클럭이 달라 참고값).
- **측정:** 2026-12-07 / 08, 보드 조용할 때 판을 번갈아 2번 평균(EVTA 1개 `run_prof.sh -n 25`, EVTA 4개 `m4perf.sh`, int8 입력). bitstream: EVTA 1개 `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_o2pkh_rq.bin`(12-08), EVTA 4개 `..._4evta_sa_amul_dw_2clka9_dma2_360mhz_g495_bn_hp313_rq.bin`(둘 다 지금 `SYS_BIN`). 자세한 기록: [evta_gemm_2clk.md](evta_gemm_2clk.md) §10.7–10.8, [evta_perf_latest.md](evta_perf_latest.md) §0.
