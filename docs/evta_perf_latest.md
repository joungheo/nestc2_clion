# 최신 성능 기록 (2026-12-05)

보드(ZCU102)에서 모델 7개를 잰 기록이다. **§0이 지금(12-05) 판별 시간**이고, §1–6은 11-26에 `perf_record.sh`로 같은 방법으로 잰 기록(그때의 기본판)이다.
다음에 모든 판을 한 방법으로 다시 잴 때는 `vtabundles_xcmpl/perf_record.sh`를 쓰고 이 문서를 새 날짜로 고친다(§5).

용어: **multi4** = EVTA 4개 bitstream, **single** = EVTA 1개 bitstream, **4개 동시** = copy 넷(EVTA마다 하나)이 함께 도는 처리량,
**혼자** = 실행 파일 하나가 EVTA 하나로 1장씩 도는 시간, **copy 0** = multi4에서 EVTA 0을 쓰는 사본, **fps** = 초당 처리한 그림 수.
혼자 시간 옆의 fps = 1000 / ms(1장씩 돌기 때문), GOPS = 한 장의 GOP × fps. GOP: Resnet18 3.700, Resnet50 / Resnet50Tv 8.178, VGG16 0.630,
MobileNetV2 / MobileNetV2Tf 0.658, DeiT 2.182(`run_prof.sh`가 찍는 값).

<style>table, th, td { border: 1px solid #999; border-collapse: collapse; }</style>

> **지금 single 기본 판**은 `_st03j`(403.1 / 579.4 MHz, HP 포트 2개)다. 그 판의 6개 모델 처리량(Resnet50Tv 9.73, Resnet18 4.11, MobileNetV2Tf 4.44, MobileNetV2 4.44, VGG16 1.88, DeiT 66.6 ms)과 판별 변화 표는 [resnet50_optimization.md](resnet50_optimization.md) §5.34, §5.36에 있다. 아래 §0은 12-04 / 05의 판들이다.

## 0. 지금 판별 시간 (2026-12-04 / 05, ubuntu2)

**조건**
- 실행 파일: PC cross build `_pcsysU`(보드의 11-25 컴파일러 bundle과 main, vtalib-systolic `782864f` 이후; [evta_gemm_2clk.md](evta_gemm_2clk.md) §9.1).
- 재는 법: OMP 1, `run_prof.sh -n 25`, 새벽에 보드가 조용할 때 판을 번갈아 2번, 표는 평균(두 번의 차이 0.5–1 % 안).
  12-04 밤에 A / C / G를, 12-05 새벽에 U / B(와 400 / 550 시험판)를 쟀다. 날이 달라 두 묶음 사이에는 1 % 정도의 차이가 있을 수 있다.
- 결과 확인: 7개 모델 conv dump(1,267개)가 판마다 같다(p2c2는 x 제한 −127 때문에 조금 다르다: `EVTA_XCLIP_EMU=1`과 같다).
- `perf_record.sh`(§1–6의 방법, 보드 `build_sys` 실행 파일)로 모든 판을 다시 재는 일은 아직 하지 않았다.

**bitstream** (`/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_…`)

| 기호 | 이름 | 클럭<br>MHz | op/clk<br>MAC | peak<br>GOPS | 무엇 |
|---|---|---|---|---|---|
| A | `alux3_dma2_400mhz_rq` | 400 | 256 | 204.8 | ALU 확장 3 + RTL DMA. DeiT가 가장 빠름 |
| C | `amul_dw_p2c2_dma2_392mhz_rq` | 391.7 | 1,024 | 802.2 | GEMM 4배. CNN 1장 최단, DeiT 느림 |
| G | `amul_dw_2clk_dma2_278mhz_rq` | 278.1 / 556.25 | 256 | 284.8 | 2-clock GEMM 첫 판 |
| U | `amul_dw_2clk_dma2_w2u_290mhz_rq` | 290 / 580 | 256 | 297.0 | + wgt HP 2개, uop LOAD |
| **B** | `amul_dw_2clka9_dma2_w2_403mhz_g580_rq` | 403.07 / 579.41 | 256 | 296.7 | **2-clock 기준판(12-05)**: 비동기 다리 |

- single 기본(`run_all.sh` `SYS_BIN`)은 아직 `sa_alux3_400mhz_rq`(§3)다. 그 판에 RTL DMA를 더한 것이 A다.
- peak GOPS = 2 × MAC × GEMM 클럭.

**single 1장** (ms)

| 모델 | A<br>12-04 | C<br>12-04 | G<br>12-04 | U<br>12-05 | B<br>12-05 | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---| --- |
| Resnet18 | 22.58 | **10.67** | 18.47 | 17.61 | 16.90 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 57.30 | **37.49** | 48.74 | 45.56 | 43.09 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 56.48 | **36.64** | 47.65 | 44.50 | 42.28 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 6.23 | 4.91 | 6.24 | 4.67 | **4.56** | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 12.24 | 10.09 | 10.20 | 9.57 | **8.80** | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 12.32 | 10.10 | 10.22 | 9.58 | **8.88** | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | **33.43** | 73.66 | 77.17 | 76.13 | 75.64 | 62.41 → 60.50<br>(−1.91) |
- top-1: A / G / U / B는 출력 byte가 같아 모델당 한 값이다(C는 출력이 조금 달라 재지 않았다). 데이터셋과 출처는 아래 "판마다 가장 빠른 값" 표 아래.

- C Resnet18은 2회차에 CMA 할당 실패로 1회차 값이다.
- 가장 빠른 판: Resnet은 C(GEMM 4배), VGG16 / MobileNetV2는 B(load와 depthwise가 많아 밖 클럭과 HP 2개가 효과), DeiT는 A(ALU 확장).
- C / G / U / B에는 ALU 확장이 없어 DeiT의 layer norm / softmax가 CPU로 간다.

**판마다 가장 빠른 값의 성능** (single EVTA)

| 모델 | 판 | op/clk<br>MAC | 클럭<br>MHz | peak<br>GOPS | 1장<br>ms | fps | GOPS | 가동률<br>% | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|---|---|
| Resnet18 | C | 1,024 | 391.7 | 802.2 | 10.67 | 93.7 | 347 | 43 | 안 잼(출력 조금 다름)<br>다른 판 58.16 → 55.67 (−2.49) |
| Resnet50Tv | C | 1,024 | 391.7 | 802.2 | 36.64 | 27.3 | 223 | 28 | 안 잼(출력 조금 다름)<br>다른 판 76.15 → 75.29 (−0.86) |
| Resnet50Tv | B | 256 | 579.4 | 296.7 | 42.28 | 23.7 | 193 | 65 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | B | 256 | 579.4 | 296.7 | 4.56 | 219.3 | 138 | 47 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2Tf | B | 256 | 579.4 | 296.7 | 8.88 | 112.6 | 74 | 25 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | A | 256 | 400 | 204.8 | 33.43 | 29.9 | 65 | 32 | 62.41 → 60.50<br>(−1.91) |

- top-1은 `vtabundles_xcmpl/hw/script/accuracy.txt`(11-22 / 23, `_alux3`)의 값이다. 판마다 conv 출력 byte가 같으므로 다시 재지 않았다. C는 x 제한 때문에 출력이 조금 달라 이 값이 맞지 않고, 다시 재지 않았다.
- 데이터셋: Resnet18 / Resnet50 / MobileNetV2(QAT) / DeiT는 ImageNetV2 10,000장, Resnet50Tv / MobileNetV2Tf는 ImageNet val 50,000장, VGG16은 CIFAR-10 test 10,000장. Resnet50(Caffe2) 57.50 → 52.92 %(−4.58), MobileNetV2(QAT) 58.71 → 56.27 %(−2.44).
- 원자료: [evta_gemm_2clk.md](evta_gemm_2clk.md) §9.1(A / C / G), §10.1(U / B), [evta_dpu_compare.md](evta_dpu_compare.md) §6.11–6.12.

**여러 EVTA** (4개 동시 fps; 12-03 / 04, 보드를 다른 사용자와 같이 쓸 때라 ±10 % 흔들림)

| 모델 | multi4 `_amul_dw_dma2`<br>396 MHz (기본) | multi4 `_amul_dw_2clk_dma2`<br>262.5 / 525 MHz | multi3 `_amul_p2c2_dma2`<br>379.2 MHz | top-1 float → int8<br>% (%p) |
|---|---|---|---| --- |
| Resnet18 | 172.4 | 199.5 | – | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 65.1 | 72.5 | – | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 69.1 | 75.9 | 80.7 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 536.7 | 544.8 | – | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2Tf | 311.4 | 310.1 | 262.5 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 40.0 | 34.4 | – | 62.41 → 60.50<br>(−1.91) |
- top-1: multi4 두 판은 EVTA 4개 모두 conv dump가 single과 같아 모델당 한 값이다. multi3 p2c2는 출력이 조금 달라 재지 않았다.

- multi4 두 판은 [evta_gemm_2clk.md](evta_gemm_2clk.md) §8(번갈아 2번 평균), multi3 p2c2는 [evta_dpu_compare.md](evta_dpu_compare.md) §6.11(조용할 때, copy 3개).
  같은 dpu_compare §6.11의 조용할 때 값: Resnet50Tv multi4 기본 69.8, 2clk 77.7 fps, MobileNetV2Tf 338.5 / 343.2 fps.
- multi4 기본은 `_amul_dw_dma2` 그대로다.

B 구조(비동기 다리)를 넣은 multi4 판(2026-12-07, [evta_gemm_2clk.md](evta_gemm_2clk.md) §10.6; 4개 동시 fps, 보드 조용할 때 번갈아 2번 평균):

| 모델 | multi4 `_amul_dw_dma2`<br>396 MHz (기본) | multi4 `_amul_dw_2clka9_dma2`<br>309.8 / 445.2 MHz | top-1 float → int8<br>% (%p) |
|---|---|---|---|
| Resnet18 | 182.9 | **194.1** | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 69.6 | **73.5** | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 70.0 | **74.1** | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 588.7 | **597.0** | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2Tf | 341.5 | **345.3** | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 46.5 | **47.4** | 62.41 → 60.50<br>(−1.91) |

- op/clk: 둘 다 EVTA마다 256 MAC. top-1: EVTA 4개 모두 conv dump가 기본판과 같다.
- 2026-12-07 재빌드 g2b(ring 좁힘, `..._2clka9_dma2_360mhz_g495_bn_hp313_rq.bin`, EVTA 360.0 / GEMM 495.0 / HP 313.0 MHz; 세 판 번갈아 2번): Resnet18 **215.4**, Resnet50 **79.5**, Resnet50Tv **79.9**, VGG16 **614.0**, MobileNetV2Tf **356.8**, DeiT **47.9** fps (기본 대비 +17.8 / +14.5 / +14.1 / +3.7 / +4.7 / +2.5 %; dump 같음). 기본(`SYS_BIN`)은 아직 바꾸지 않았다.

multi4 g2b(지금 `SYS_BIN`)에서 copy들이 추론마다 서로 기다리는지(2026-12-09 저녁, multi main `MULTI_FREE`; 4개 동시 fps, 지금 vtalib으로 다시 빌드한 `_pcsysO`, 둘을 번갈아 3번 평균, copy당 25장, Resnet50 둘은 100장):

| 모델 | barrier<br>(`MULTI_FREE=0`, 12-09 전) | **각자**<br>**(지금 기본)** | 차이<br>% |
|---|---|---|---|
| Resnet18 | 216.3 | **217.4** | +0.5 |
| Resnet50 | 79.8 | **81.1** | +1.6 |
| Resnet50Tv | 80.6 | **81.6** | +1.2 |
| VGG16 CIFAR-10 | 608.2 | **652.2** | +7.2 |
| MobileNetV2 | 364.2 | **370.1** | +1.6 |
| MobileNetV2Tf | 365.2 | **369.1** | +1.1 |
| DeiT-tiny | 47.9 | **48.3** | +0.9 |

- 계산은 그대로라 분류 결과가 같고 틀린 장은 0이다. top-1은 위 표와 같다.
- VGG16은 1장이 짧아(copy 6 ms) 매 장 가장 느린 copy를 기다리는 몫이 컸다.
- 위의 12-07 g2b 값은 barrier다. 그 뒤 실행 파일을 지금 vtalib으로 다시 빌드한 몫도 barrier 열에 들어 있다(Resnet50Tv 79.9 → 80.6).
- 그 뒤 multi4 bundle을 g2b에서 찾은 schedule로 다시 만들었다(model-compiler `-vta-sched-multi`, [resnet50_optimization.md](resnet50_optimization.md) §6.3; 각자, 100장, 번갈아 3번): Resnet50Tv 81.9 → **83.4**, Resnet50 80.9 → **82.6**, Resnet18 218.0 → **220.3** fps. conv dump는 같다.

ALU rq 결과를 acc에도 쓰는 판 `_rqa`(2026-12-10, [evta_alu_rqacc.md](evta_alu_rqacc.md); residual conv의 conv requantize 3단계 → 1단계, conv dump는 모두 기본판과 같음):

| 모델 | multi4 g2b<br>4개 fps | multi4 `_rqa`<br>360 / 495, HP 333<br>4개 fps | **multi4 `_rqa`**<br>**350 / 525**<br>**4개 fps** | single 2b<br>1장 ms | single `_rqa`<br>398 / 572<br>1장 ms |
|---|---|---|---|---|---|
| Resnet50Tv | 83.4 | 86.4 | **89.2** | 18.80 | **17.22** |
| Resnet50 | 82.6 | 85.7 | **88.3** | 19.37 | **17.80** |
| Resnet18 | 220.3 | 224.0 | **234.7** | 7.72 | **7.54** |
| VGG16 CIFAR-10 | 652.5 | 665.4 | **668.8** | 2.70 | 2.72 |
| MobileNetV2 | 370.6 | 376.5 | **381.5** | 6.22 | 6.18 |
| MobileNetV2Tf | 371.5 | 376.7 | **380.1** | 6.22 | 6.18 |
| DeiT-tiny | 48.7 | 47.9 | **48.9** | 68.75 | 68.75 |

- 번갈아 3번(multi4, Resnet 계열 100장 / 나머지 25장) / 2번(single) 평균. single 1장 ms는 `THROUGHPUT 1`(2번째 run부터). 클럭당 MAC은 둘 다 2,048(밖 클럭 기준).
- multi4는 세 판(g2b, `_rqa` HP 282, `_rqa` HP 333)을 번갈아 3번 잰 값이다. HP 282 판(첫 배치)은 VGG16 637.4, MobileNetV2Tf 366.2, Resnet50Tv 84.8 fps였다. 2026-12-10부터 single / multi4 `SYS_BIN` 기본은 표의 두 `_rqa` 판이다(multi4는 350 / 525 열; 그 열은 360 / 495 HP 333과 번갈아 3번 잰 별도 측정).

single 32 × 16 GEMM(2026-12-07, [evta_gemm_32x32.md](evta_gemm_32x32.md) §2; `..._sa_amul_dw_2clka9_dma2_w2_363mhz_g522_k2_rq.bin`, EVTA 363.4 / GEMM 522.2 MHz, 실행 파일 `_pcsysk2`; 1장 ms, B와 번갈아 2번):

| 모델 | B 403 / 580<br>ms | k2 363 / 522<br>ms | **k2 bn 403 / 580**<br>ms | B 대비 | fps | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|
| Resnet18 | 16.54 | 11.81 | **10.86** | −34.3 % | 92.1 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 42.14 | 30.57 | **28.50** | −32.4 % | 35.1 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 41.34 | 29.84 | **27.85** | −32.6 % | 35.9 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 4.54 | 4.29 | **4.17** | −8.1 % | 239.8 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 8.36 | 7.78 | **7.39** | −11.6 % | 135.3 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 8.38 | 7.80 | **7.37** | −12.1 % | 135.7 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 75.47 | 72.02 | **71.51** | −5.2 % | 14.0 | 62.41 → 60.50<br>(−1.91) |

- 세 판 번갈아 2번(오후 측정; k2 363 열은 오전 표와 0.01 ms 안). 실행 파일 B `_pcsyssch`, k2 둘 `_pcsys`(vtalib `8465730`).
- op/clk: B 256 MAC, k2 짝 step 512 MAC. dump 1,267개 B와 같음.
- **single 기본(`SYS_BIN`)은 2026-12-07 오후부터 k2 bn 403 / 580**(`..._403mhz_g580_bn_k2_rq.bin`, §10.8).
- **2026-12-08부터 single 기본은 32 × 32 GEMM 2b 403 / 580**(`..._403mhz_g580_bn_k2_o2pkh_rq.bin`, [evta_gemm_32x32.md](evta_gemm_32x32.md) §4). 1장 ms(K2 bn → 2b, 번갈아 2번; 2b는 vtalib의 두 반쪽 합치기와 O2 커널 수 2배 포함, [evta_gemm_32x32.md](evta_gemm_32x32.md) §5): Resnet18 10.86 → **8.97**, Resnet50 28.55 → **22.44**, Resnet50Tv 27.87 → **21.82**, VGG16 4.13 → **4.05**, MobileNetV2 7.37 → **7.15**, MobileNetV2Tf 7.39 → **7.17**, DeiT 71.39 → **70.24**. 클럭당 MAC(밖 클럭) 2,048, peak 1,186.6 GOPS. top-1: −128 weight가 있는 넷은 10,000장 MobileNetV2 56.08, MobileNetV2Tf 68.91(K2 판 68.87), DeiT 60.53(60.50), Resnet50Tv 75.50(75.54) %.

## 1. 조건 (2026-11-26 측정)

| | |
|---|---|
| 컴파일러 | `0b1439b` 이후(그 뒤 컴파일러 변경 없음). 보드 `Debug2_remote` model-compiler(11-25 18:04) |
| bundle | 11-26 보드에서 다시 만듦(§4). single과 multi4 copy 0의 weights가 같다 |
| vtalib | `vtalib-zcu102-systolic` `818a73c`(depthwise 창 장치 포함, ubun의 11-25 CPU 시간 줄이기 포함) |
| 실행 파일 | 보드 `build_sys`, `build_multievtax4_sys`(`_sys`, 시간 재는 코드 없음), 범용 main(`multi_threads_main.cpp`) |
| 입력 | int8(`<Dir>/i8/<그림>.i8`, bundle 자신의 quantize로 만든 것). cat_285.png, VGG16은 airplane/0001.png |
| 재는 법 | OMP 1. 혼자 = 4 × 25장(첫 장 뺀 평균), 4개 동시 = copy마다 25장. bitstream을 번갈아 3번씩, 표는 3번의 평균 |
| 결과 확인 | 모든 실행 파일 `EVTA_RES_CHECK=1`(EVTA 호출마다 CPU와 비교) **0 differ**, 분류가 전과 같다(Resnet 281, VGG16 8, MobileNetV2 282, DeiT 281). 출력이 정확도를 잰 bundle(11-22 / 23)과 같아 §2–6 표의 top-1은 그 값이다 |

bitstream:

| 이름 (`/lib/firmware/vtahw_zcu102_1x16_i8w8a32_…`) | EVTA | 클럭 | 무엇 |
|---|---|---|---|
| `16_15_18_17_4evta_sa_amul_dw_400mhz_hp304_rq.bin` | 4 | 400 / HP 304 MHz | **multi4 기본(11-26부터)**. `_amul` + depthwise 창 장치 |
| `16_15_18_17_4evta_sa_amul_400mhz_hp322_rq.bin` | 4 | 400 / HP 322 MHz | 그 전 multi4 기본(`BIN=`으로) |
| `16_16_19_18_sa_alux3_400mhz_rq.bin` | 1 | 400 MHz | **single 기본**. ALU 확장 3단계 |
| `16_16_19_18_sa_alux3_dw_387mhz_rq.bin` | 1 | 387.5 MHz | 11-26 새로 만듦. `_alux3` + depthwise 창 장치(§3) |

HP 클럭 = PS의 DDR 포트(HP)와 EVTA DMA 사이 클럭.

## 2. multi4

| 모델 | 4개 동시 `_dw` fps (GOPS) | 4개 동시 `_amul` fps (GOPS) | copy당 ms `_dw` / `_amul` | 혼자 `_dw` / `_amul` | top-1 float → int8<br>% (%p) |
|---|---|---|---|---| --- |
| Resnet18 (MXNet) | 170.3 (630 GOPS) | 171.3 (634 GOPS) | 23.52 / 23.36 | 22.42 ms · 44.6 fps (165 GOPS) / 22.38 ms · 44.7 fps (165 GOPS) | 58.16 → 55.67<br>(−2.49) |
| Resnet50 (Caffe2) | 55.7 (456 GOPS) | 55.4 (453 GOPS) | 71.81 / 72.17 | 66.58 ms · 15.0 fps (123 GOPS) / 66.06 ms · 15.1 fps (124 GOPS) | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv (torchvision, DPU 비교) | 55.9 (457 GOPS) | 55.5 (454 GOPS) | 71.62 / 72.15 | 65.96 ms · 15.2 fps (124 GOPS) / 65.43 ms · 15.3 fps (125 GOPS) | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 497.7 (314 GOPS) | 508.3 (320 GOPS) | 8.04 / 7.87 | 7.07 ms · 141.4 fps (89 GOPS) / 6.90 ms · 144.9 fps (91 GOPS) | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 (QAT) | **282.6** (186 GOPS) | 263.9 (174 GOPS) | 14.17 / 15.16 | **12.10** ms · 82.6 fps (54 GOPS) / 13.55 ms · 73.8 fps (49 GOPS) | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf (TF-slim, DPU 비교) | **281.5** (185 GOPS) | 256.7 (169 GOPS) | 14.22 / 15.60 | **12.14** ms · 82.4 fps (54 GOPS) / 13.55 ms · 73.8 fps (49 GOPS) | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 44.2 (96 GOPS) | 43.7 (95 GOPS) | 90.45 / 91.66 | 80.81 ms · 12.4 fps (27 GOPS) / 80.72 ms · 12.4 fps (27 GOPS) | 62.41 → 60.50<br>(−1.91) |

- **depthwise 창 장치는 MobileNetV2 두 모델만 빠르게 한다:** 4개 동시 +7–10 %, 혼자 −11 %. 다른 모델에는 depthwise conv가 없다.
- **HP 클럭(322 → 304 MHz)의 값:** 혼자 Resnet50 +0.5 ms(+0.8 %), VGG16 +0.17 ms(+2.4 %), 4개 동시는 VGG16 −2 %, 나머지는 잡음 안.
  4개 동시의 3번 값은 ±3 %쯤 흔들린다(예: MobileNetV2 267.7–292.3 fps).
- **AMD DPU S(B4096 1개)와:** MobileNetV2Tf 281.5 대 270.0 fps(104 %), Resnet50Tv 55.9 대 79.9 fps(70 %). [evta_dpu_compare.md](evta_dpu_compare.md)
- DeiT는 multi4 bitstream에 ALU 확장 2 / 3단계가 없어 layer norm / softmax가 CPU로 간다. 그래서 single(34.4 ms)보다 copy가 훨씬 느리다.

## 3. single

| 모델 | `_alux3` 400 MHz | `_alux3_dw` 387.5 MHz | 같은 판, `EVTA_DWU=0` | top-1 float → int8<br>% (%p) |
|---|---|---|---| --- |
| Resnet18 | **22.15** ms · 45.1 fps (167 GOPS) | 22.81 ms (+2.9 %) · 43.8 fps (162 GOPS) | 22.86 ms · 43.7 fps (162 GOPS) | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | **62.33** ms · 16.0 fps (131 GOPS) | 63.96 ms (+2.6 %) · 15.6 fps (128 GOPS) | 63.88 ms · 15.7 fps (128 GOPS) | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | **61.78** ms · 16.2 fps (132 GOPS) | 63.33 ms (+2.5 %) · 15.8 fps (129 GOPS) | 63.34 ms · 15.8 fps (129 GOPS) | 76.15 → 75.29<br>(−0.86) |
| VGG16 | **6.68** ms · 149.7 fps (94 GOPS) | 6.75 ms (+1.1 %) · 148.1 fps (93 GOPS) | 6.75 ms · 148.1 fps (93 GOPS) | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 13.04 ms · 76.7 fps (50 GOPS) | **11.70** ms (−10.3 %) · 85.5 fps (56 GOPS) | 13.29 ms · 75.2 fps (50 GOPS) | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 13.06 ms · 76.6 fps (50 GOPS) | **11.65** ms (−10.8 %) · 85.8 fps (56 GOPS) | 13.30 ms · 75.2 fps (49 GOPS) | 71.80 → 68.43<br>(−3.37) |
| DeiT | **34.44** ms · 29.0 fps (63 GOPS) | 35.10 ms (+1.9 %) · 28.5 fps (62 GOPS) | 35.10 ms · 28.5 fps (62 GOPS) | 62.41 → 60.50<br>(−1.91) |

- `_dw` 판은 400 MHz를 맞추지 못해 387.5 MHz다. 클럭이 3 % 낮아 MobileNetV2 말고는 1–3 % 느리다. 그래서 **single 기본은 `_alux3` 400 MHz 그대로**다.
  MobileNetV2를 single로 잴 때는 `BIN=…_sa_alux3_dw_387mhz_rq.bin`.
- multi4 copy 0 혼자(§2)와 single은 bitstream이 달라 시간이 다르다(버퍼 크기, ALU 확장, 클럭). 예: MobileNetV2Tf 13.55(`_amul` copy 0) / 13.06(single `_alux3`) ms.

**single `_dw` 빌드** (`docs/evta_dw_unit.md` §8–9의 경험을 그대로 썼다):

| 단계 | 결과 |
|---|---|
| `make bin SYSTOLIC=1 ALUX=1 DWU=1 FREQ=400` 두 전략 동시에 (`BUILD_TAG=rq_alux3c` / `d`) | ExplorePostRoutePhysOpt −0.158 ns, **ExtraTimingOpt −0.092 ns**(실패 498개, 모두 EVTA 클럭) |
| d의 배선 결과에 `phys_opt_design -directive AggressiveExplore` (`build/single_dw400/popt2.tcl`) | −0.070 ns. 그 뒤 `route_design -directive Explore`는 −0.091 ns로 되돌아가서 쓰지 않았다 |
| `flow/mmcm_set.tcl popt2_d.dcp dw387 11.625` (VCO 1162.5 MHz ÷ 3, 배치·배선 그대로) | **WNS +0.010, WHS 0.000 ns**, 387.5 MHz |
| (같이 만든 판) `mmcm_set.tcl popt_d.dcp dw383 11.5` | WNS +0.016 ns, 383.3 MHz. 보드에 있지만 387.5가 1 % 빠르다 |

- 자원: LUT 71.1k(`_alux3` 69.8k), FF 93.1k, BRAM 259, DSP 351. 보드 `bit/evta_single_alux3_dw_387MHz_261126/`, PC `build/single_dw400/`.
- 보드 시험: `run_alux_board_tests.sh`(ALU 확장, epilogue, layer norm, softmax, elemadd, `dw_evta_test` 창 / 대각) 모두 0 differ, 7모델 `EVTA_RES_CHECK` 0 differ.

## 4. 이번에 바꾼 것 (보드에서 측정 전에)

- **bundle 다시 생성:** Resnet18, Resnet50, Resnet50Tv, VGG16, MobileNetV2(QAT), DeiT(multi4)를 지금 컴파일러로.
  invalidate 빼기(`-vta-skip-evta-invalidate`)로 bundle마다 `VTABufferInvalidate`가 16–53개에서 1개로 줄었다. single은 weights와 코드가
  예전 bundle과 같고(invalidate 줄과 MobileNetV2의 112 × 112 schedule 셋만 다르다), 옛 bundle은 보드 `~/JO/ubuntu2_wt/old_bundles_261126/`.
  - 옛 multi4 bundle 두 개는 single과 달랐다: `MultiEVTAResnet50Test`는 11-22의 torchvision 모델이 남아 있었고(`onnx__Conv_*` 이름),
    `MultiEVTAMobileNetV2Test`는 다른 profile(입력 scale 1/128, single은 1/64). `MultiEVTADeiTTest`는 11-24 전 bundle이었다.
    지금은 일곱 모두 copy 0 weights = single bundle.
  - 명령: `gen_calib_bundle.sh <Dir> ../vta/bundles/<Dir>/calib/<profile>`(Resnet18 / Resnet50Tv / VGG16 / MobileNetV2: `*_b2048.yaml.gz`,
    Resnet50: `resnet50_calib_n200.yaml`), `gen_multi4_bundles.sh <Dir>`(Resnet50: `PROF=…/resnet50_calib_n200.yaml MCX=-vta-round-shift`,
    MobileNetV2: `PROF=<b2048 profile 풀어 둔 것>`), 그다음 `collect_hw_bundles.py`.
- **범용 main:** single Resnet18 / Resnet50 / Resnet50Tv / VGG16(`70a02e0`)과 multi4 Resnet18 / Resnet50 / Resnet50Tv / VGG16 / DeiT(`8f3bda0`)가
  MobileNetV2와 같은 `multi_threads_main.cpp`를 쓴다: int8 입력, 같은 시간 재기. 예전 main(Glow 기본 main, ETRI multi main)에는 없었다.
- **`run_prof.sh`(`b580636`):** `hw/`의 범용 main 실행 파일을 `-s _sys`로 돌리면 `BUNDLE_RUNS` 때문에 1장만 쟀다(그 값은 첫 replay라 15 ms쯤).
  이제 `BUNDLE_RUNS`는 timed / prof 빌드에만 넘기고, 나머지는 `MULTI_RUNS`(4 × n장).

## 5. 다시 재는 법

```bash
# 보드, nest-compiler 트리에서 (다른 EVTA 실행이 없을 때; run_prof.sh가 lock을 잡는다)
sudo /bin/sh -c "vtabundles_xcmpl/perf_record.sh -r 3"          # i8, check, m4, single, 기본 bitstream(SYS_BIN)으로
sudo /bin/sh -c "M4_BITS='<새>.bin <옛>.bin' S1_BITS='<a>.bin <b>.bin' vtabundles_xcmpl/perf_record.sh -r 3 m4 single"   # 번갈아 비교
# 결과: $OUT(기본 /tmp/perf_record_<날짜>)/summary.txt
```

- 실행 파일을 새 vtalib로 다시 빌드할 때: `cd vtabundles_xcmpl/build_multievtax4_sys && make -j2 multivta<X>Bundle singlevta<X>Bundle`,
  `cd build_sys && make -j2 vta<X>Bundle`(`<X>` = MxnetResnet18, Caffe2Resnet50, TvResnet50, VGG16Cifar10, MobileNetV2, MobileNetV2Tf, DeiT).
- 이번 원자료: 보드 `~/JO/ubuntu2_wt/perf_261126/`(multi4 `m4_<판>_r<n>_<Dir>_{multi,single}.log`, single `sd_<판>x<n>_r1_<Dir>.log`).

## 6. 1×1 weight 한 번 LOAD(`38e3da6`) 뒤 (2026-11-26 17:02–17:13, ubun)

보드 공유 `build_sys`, `build_multievtax4_sys`를 `38e3da6`(vtalib-systolic `EVTA_WGT_FIT`, [mobilenetv2_optimize_sw_hw_allmodels.md](mobilenetv2_optimize_sw_hw_allmodels.md) §7)으로 다시 빌드하고,
같은 실행 파일로 `EVTA_WGT_FIT=0`(전) / `1`(후)을 번갈아 2번씩 `perf_record.sh -r 1 single m4`로 쟀다. 표는 2번의 평균.
`check`(`EVTA_RES_CHECK=1`)는 21개 실행 파일 모두 0 differ, 분류는 §1과 같다. 원자료: 보드 `~/JO/ubun_wt/perf_261126_wgtfit/`.
한 장의 연산량(GOP, `run_prof.sh`가 찍는 값): Resnet18 3.700, Resnet50 / Resnet50Tv 8.178, VGG16 0.630, MobileNetV2 / MobileNetV2Tf 0.658, DeiT 2.182. GOPS = GOP × fps.

**single** (혼자 1장 ms · fps (GOPS)):

| 모델 | `_alux3` 400 전 | `_alux3` 400 후 | `_alux3_dw` 387.5 전 | `_alux3_dw` 387.5 후 | top-1 float → int8<br>% (%p) |
|---|---|---|---|---| --- |
| Resnet18 | 22.21 ms · 45.0 fps (167 GOPS) | 22.16 ms · 45.1 fps (167 GOPS) | 22.80 ms · 43.9 fps (162 GOPS) | 22.81 ms · 43.8 fps (162 GOPS) | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 62.35 ms · 16.0 fps (131 GOPS) | 62.27 ms · 16.1 fps (131 GOPS) | 63.92 ms · 15.6 fps (128 GOPS) | 63.90 ms · 15.6 fps (128 GOPS) | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 61.78 ms · 16.2 fps (132 GOPS) | 61.73 ms · 16.2 fps (132 GOPS) | 63.31 ms · 15.8 fps (129 GOPS) | 63.28 ms · 15.8 fps (129 GOPS) | 76.15 → 75.29<br>(−0.86) |
| VGG16 | 6.69 ms · 149.5 fps (94 GOPS) | 6.66 ms · 150.2 fps (95 GOPS) | 6.76 ms · 147.9 fps (93 GOPS) | 6.78 ms · 147.5 fps (93 GOPS) | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 13.02 ms · 76.8 fps (51 GOPS) | **12.86** ms · 77.8 fps (51 GOPS) | 11.66 ms · 85.8 fps (56 GOPS) | **11.47** ms · 87.2 fps (57 GOPS) | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 13.05 ms · 76.6 fps (50 GOPS) | **12.89** ms · 77.6 fps (51 GOPS) | 11.69 ms · 85.5 fps (56 GOPS) | **11.52** ms · 86.8 fps (57 GOPS) | 71.80 → 68.43<br>(−3.37) |
| DeiT | 34.43 ms · 29.0 fps (63 GOPS) | 34.38 ms · 29.1 fps (63 GOPS) | 35.13 ms · 28.5 fps (62 GOPS) | 35.15 ms · 28.4 fps (62 GOPS) | 62.41 → 60.50<br>(−1.91) |

**multi4** (`_amul_dw`, 4개 동시 fps (GOPS, 네 EVTA 합) / 혼자 copy 0 ms · fps (GOPS)):

| 모델 | 4개 동시 전 | 4개 동시 후 | 혼자 전 | 혼자 후 | top-1 float → int8<br>% (%p) |
|---|---|---|---|---| --- |
| Resnet18 | 166.6 (616) | 171.1 (633) | 22.42 ms · 44.6 fps (165 GOPS) | 22.43 ms · 44.6 fps (165 GOPS) | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 55.6 (455) | 57.1 (467) | 66.54 ms · 15.0 fps (123 GOPS) | **64.23** ms · 15.6 fps (127 GOPS) | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 56.0 (458) | 57.8 (473) | 65.94 ms · 15.2 fps (124 GOPS) | **63.66** ms · 15.7 fps (128 GOPS) | 76.15 → 75.29<br>(−0.86) |
| VGG16 | 505.7 (319) | 482.6 (304) | 7.06 ms · 141.6 fps (89 GOPS) | 7.06 ms · 141.6 fps (89 GOPS) | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 286.8 (189) | 284.3 (187) | 12.21 ms · 81.9 fps (54 GOPS) | **11.77** ms · 85.0 fps (56 GOPS) | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 284.7 (187) | 286.5 (189) | 12.09 ms · 82.7 fps (54 GOPS) | **11.80** ms · 84.7 fps (56 GOPS) | 71.80 → 68.43<br>(−3.37) |
| DeiT | 43.9 (96) | 43.3 (94) | 80.87 ms · 12.4 fps (27 GOPS) | 80.79 ms · 12.4 fps (27 GOPS) | 62.41 → 60.50<br>(−1.91) |

- 1×1 conv의 thread weight가 wgt 몫을 넘는 모델만 빨라진다. multi4(몫 512 entry): Resnet50 / 50Tv −3.5 %, MobileNetV2 두 모델 −2.4–3.6 %(혼자).
  single(몫 1024 entry)은 MobileNetV2 두 모델의 7×7 960 → 160 / 320만 해당해 −1.2–1.6 %, Resnet50은 잡음 안이다.
- 4개 동시는 이 2번에서 ±3–5 % 흔들려(VGG16 466.6–506.6 fps, 명령이 같은데도) 차이를 말할 수 없다. 혼자 값이 기준이다.
  MobileNetV2Tf 4개 동시는 앞서 같은 실행 파일을 4번씩 번갈아 잰 284.9 → 292.0 fps(187 → 192 GOPS, §7.4 of mobilenetv2_optimize_sw_hw_allmodels.md)를 쓴다.
- single 기본 bitstream은 §3과 같은 결론이다. `_dw` 387.5 MHz가 MobileNetV2 두 모델에서 −10.6 %(11.5 대 12.9 ms), 나머지는 1–3 % 느리다.
- 처음 돌린 것(16:53)은 다른 사용자의 EVTA 실행이 lock을 잡고 있어 하나도 돌지 않았는데, `perf_record.sh`가 남아 있던 옛 로그를 읽어 결과처럼 적었다. 그래서 버렸다.
  `perf_record.sh`는 이제 lock을 기다리고(`LOCK_WAIT`, 기본 1800 s) 새로 쓰인 로그만 읽는다(`no new log`).
