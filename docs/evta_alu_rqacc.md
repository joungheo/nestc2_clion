# ALU rq 결과를 acc에도 쓰기 (`rq_acc`, 판 이름 `_rqa`)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

Resnet50의 residual conv에서 conv 출력을 int8로 바꾸는 ALU 세 단계(SHR, MAX, MIN)를 명령 하나로 줄인 하드웨어 변경이다(2026-12-10).

## 목표

1. **호환 모델 1개 이상:** DPU S가 600 GOPS를 넘는 Model Zoo 모델 가운데 ResNet50(`pt_resnet50`)을 같은 float 모델로 돌린다([resnet50_optimization.md](resnet50_optimization.md)).
2. **속도:** EVTA 4개로 **687 GOPS** 이상. 같은 모델이므로 1장 연산량은 양쪽 모두 우리 bundle 값 8.178 GOP로 센다. DPU S 79.92 fps × 8.178 GOP = 653.6 GOPS의 105 %(686.3)다. 84.0 fps, copy 하나 47.62 ms다(AMD 표는 8.2 GOP로 세어 655.3 GOPS).
3. **같은 MAC 수:** DPU S와 같은 2,048 MAC / 클럭(밖 클럭 기준)으로 한다.

이 변경 전에는 682 GOPS(83.4 fps, copy 47.96 ms)였다. 0.48 ms(1.0 %)가 모자랐다.

## 1. 왜

**residual conv의 epilogue**(vtalib-systolic `conv_kernel`, `ConvEpi`의 `accConv`):
1. conv 합(int32)을 acc 안에서 int8로: ALU SHR(shift), MAX lo0(−128), MIN hi0(127). 세 번 다 tile 전체를 한 번씩 읽고 쓴다(II 1, entry당 1 cycle).
2. residual tile을 inp에 LOAD해 identity GEMM으로 acc에 더한다.
3. 합을 GEMM의 rq(반올림, shift, clip)로 out에 쓴다.

- 1의 conv requantize는 rq로 할 수 없었다. rq는 out(int8)에만 쓰고 acc에는 32 bit 결과를 남긴다. 2의 add는 acc에서 해야 한다.
- g2b copy 하나의 ALU 시간 3.44 ms 가운데 residual conv가 약 3 ms다. 그 2 / 3(MAX, MIN)은 자르기만 한다.

**상한(하드웨어 전에 잰 것):** `EVTA_TIME_NO_CONV_CLIP=1`(MAX / MIN을 뺌, 출력이 바뀜)로 재면 EVTA 4개 Resnet50Tv 83.4 → 86.1 fps, EVTA 1개 2b 18.80 → 17.09 ms였다.

**소프트웨어만으로 자르기를 빼면:** 출력 byte가 바뀐다. float 모델에는 conv와 add 사이에 자르기가 없어 정확도는 같았다(ImageNet val 50,000장, g2b 판 75.29 → 75.30 %). 하지만 Glow의 int8 모델과 byte 단위로 같지 않게 되어 하드웨어 쪽을 택했다.

## 2. 바꾼 것

| 곳 | 내용 |
|---|---|
| ISA<br>`hw_spec.h` 4벌 | `VTAAluInsn`의 빈 bit 하나를 `rq_acc`로(pad 4 → 3 bit). 0이면 전과 같다 |
| HLS `vta.cc`<br>(systolic, multi4) | `VTA_RQ_ACC`일 때 ALU imm 루프에서 `rq_acc && rq_en`이면 rq한 int8을 sign-extend해 acc에도 쓴다. bc slot 루프도 imm op만 |
| Makefile<br>`hls.tcl` | `RQACC=1`(ALUMUL=1 필요) → `-DVTA_RQ_ACC`, IP 이름에 `_rqa` |
| vtalib-systolic | `VTARequantAcc(cmd, en)`(그 뒤 ALU 명령의 `rq_acc`), `evtaRqAcc()`(판 이름 `_rqa`, 시뮬레이터는 늘 켬, `EVTA_RQ_ACC=0|1`). `conv_kernel`이 acc 안 conv requantize를 SHR 하나 + rq clip [lo0, hi0] + `rq_acc`로 낸다 |
| 참조 모델<br>시뮬레이터 | `alu_ext_ref.h`, `sim_driver`가 `rq_acc`를 따른다. replay dump에 `rqacc` |
| `bit_readme.py` | 이름 조각 `rqa` |

- 값은 전과 같다. clip(x >> shift, lo0, hi0)를 SHR / MAX / MIN 세 번 대신 SHR 한 번과 rq clip(round 0, shift 0)으로 구한다.
- 하드웨어 비용은 imm 루프 16 lane에 32 bit mux 하나씩이다.

## 3. 시험

| 시험 | 결과 |
|---|---|
| HLS C 시뮬레이션 `sim/run_csim.sh ALUX=0 AMUL=1 DWU=1 RQACC=1`(`alux_test.cc`: imm op 가운데 rq_en인 것의 반에 `rq_acc`) | 무작위 프로그램 60개 모두 참조 모델과 같음(out, acc 32 bit 전체) |
| 같은 시험, HLS 쪽 `rq_acc`를 꺼 봄(음성 대조) | 10개 모두 틀림으로 잡힘 |
| vtalib 시뮬레이터 `tests/run_epi_test.sh`(rq 켬 방식은 `rq_acc` 사용, `EVTA_RQ_ACC=0` 두 방식 더함) | 6가지 방식 × 66개 경우, 396개 모두 0 differ |

## 4. 빌드

| 판 | 명령 | 결과 |
|---|---|---|
| multi4 | (**기본**, 350 / 525) 아래 HP 333 판의 배치 / 배선 그대로 `retarget.tcl rs_mg2bqh.dcp rt_a525 1 10.5 3.0 2` → `route_s.tcl` | 349.97 / 524.95 MHz,<br>HP 333.0 MHz |
| multi4 | (HP 333) 같은 opt dcp로 `VTA_CONTAIN=1 VTA_PLACE_DIRECTIVE=AltSpreadLogic_high run_flow.sh mg2bqh` | 359.96 / 494.95 MHz,<br>HP 333.0 MHz |
| multi4 | (HP 282) `VTA_CONTAIN=1 VTA_PLACE_DIRECTIVE=ExtraNetDelay_high m4_build.sh g2bq SYSTOLIC=1 ALUMUL=1 DWU=1 DMA=2 GEMM=2clka ACCLAT=9 G2ABN=1 FREQ=360 GFREQ=500 IMPL_STRATEGY=Performance_ExtraTimingOpt RQACC=1`<br>→ 같은 opt dcp로 `VTA_PLACE_DIRECTIVE=ExtraTimingOpt run_flow.sh mg2bqt` → `route_s.tcl rs_mg2bqt.dcp rso_mg2bqt opt` → RapidWright → `route_s.tcl` → `mmcm_hp_set.tcl … 40.5` | 359.96 / 494.95 MHz,<br>HP 281.7 MHz |
| single | `make bin SYSTOLIC=1 ALUMUL=1 DWU=1 DMA=2 LOAD2P=1 GEMM=2clka FREQ=403 GFREQ=580 ACCLAT=9 G2ABN=1 K2=1 O2=1 PK=1 RQACC=1 BUILD_TAG=rqa3 IMPL_STRATEGY=Performance_ExtraTimingOpt`<br>→ `po.tcl`(배선 뒤 phys_opt) → `g2a_retime.tcl po_rqa3.dcp rt_rqa3 0 bit` | 398.10 / 572.26 MHz<br>(MMCM 81.125 → 80.125) |

- 둘 다 지금 기본 판(g2b, 2b)과 같은 옵션에 `RQACC=1`만 더했다.
- **single:** 2b와 같은 전략(`Congestion_SpreadLogic_medium`, rqa1)과 `Congestion_SpreadLogic_high`(rqa2)는 배선이 끝나지 않았다. 겹친 노드 1–3개가 끝내 남고, 라우터가 큰 부분을 몇 번씩 다시 배선했다. `Performance_ExtraTimingOpt`(rqa3)는 배선 뒤 EVTA −0.024 / GEMM −0.046 ns였다. phys_opt 뒤 MMCM을 세 칸 낮춰 맞췄다(2b보다 1.2 % 낮은 클럭).
- **single 403 / 580을 다시 노린 것(모두 실패, 398 / 572 판으로 마침):**
  - Vivado incremental(`scripts/incr_impl.tcl`, 참조 2b `rt_t8.dcp`): 셀 일치 79.84 %. 2020.1은 80 % 아래면 incremental을 하지 않고 이 기준(`config_implementation autoIncr.cellMatch`, 80–100)은 낮출 수 없다. HLS가 compute를 다시 스케줄해 내부 이름이 바뀐 탓이다.
  - 배치 복사(`scripts/place_copy.tcl`, 맞추기는 `place_copy_match.py`): 2b와 이름 / 종류가 같은 셀 145,318개(76.5 %)를 2b 자리에 놓고 나머지를 `place_design`. 같은 slice에서 GEMM `rmw1` 주소 LUT가 매번 못 들어가 주변을 넓혀 비우며 되풀이하다 Vivado가 DRC에서 segfault.
  - 배치 지시어 5개(`scripts/impl_var.tcl`: AltSpreadLogic_high / medium, ExtraNetDelay_high, Explore, EarlyBlockPlacement): 배선의 겹친 노드가 1–3개에서 수만 개로 되돌아가기를 되풀이해 끝나지 않았다(rqa1 / rqa2와 같음).
- 보드 보관: `bit/evta_single_amul_dw_rqa_2clka9_dma2_w2_k2_bn_o2pkh_398MHz_g572_261210/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_dma2_w2_398mhz_g572_bn_k2_o2pkh_rq.bin`.

## 5. 결과

### 5.1 single (EVTA 1개)

**검증:** 7개 모델의 EVTA conv dump 1,267개가 2b와 byte 단위로 같다(0 differ). 분류 결과와 신뢰도도 같다.

**1장 시간**(`run_prof.sh -s _pcsysO -n 25`의 `THROUGHPUT 1`, 2b와 번갈아 2번 평균):

| 모델 | 2b<br>403 / 580 MHz<br>ms | `_rqa`<br>398 / 572 MHz<br>ms | 차이<br>% | `_rqa`<br>fps |
|---|---|---|---|---|
| Resnet50Tv | 18.80 | **17.22** | −8.4 | 58.1 |
| Resnet50 | 19.37 | 17.80 | −8.1 | 56.2 |
| Resnet18 | 7.72 | 7.54 | −2.3 | 132.6 |
| VGG16 CIFAR-10 | 2.70 | 2.72 | +0.7 | 367.6 |
| MobileNetV2 | 6.22 | 6.18 | −0.7 | 161.8 |
| MobileNetV2Tf | 6.22 | 6.18 | −0.7 | 161.8 |
| DeiT-tiny | 68.75 | 68.75 | 0 | 14.5 |

- 클럭당 MAC은 둘 다 2,048(밖 클럭 기준)이다. top-1은 dump가 같아 2b와 같다(Resnet50Tv val 10,000장 75.50 %).
- Resnet50Tv 17.22 ms는 자르기를 뺀 상한(`EVTA_TIME_NO_CONV_CLIP=1`, 2b 클럭 17.09 ms)과 거의 같다. residual add가 없는 VGG16, DeiT는 클럭이 낮아진 몫만큼 같거나 느리다.
- 이 시간은 `THROUGHPUT 1`(4 × 25장 중 2번째부터) 값이다. 다른 문서의 Resnet50Tv 21.28 ms는 `run_prof.sh`의 전체 / 횟수로 셈한 값이라 직접 견주지 않는다.

**multi4 빌드 과정**(Y219 행 때문에 여러 번):

| 갈래 | 배치 | 결과 |
|---|---|---|
| g2bq | `ExtraNetDelay_high`<br>(g2b와 같음) | 행을 지나는 net 51개(g2b 30), RapidWright 뒤 41 sink 남음, 최종 985 net 덜 배선, 16 net이 고장 셀: **못 씀** |
| g2bqt | `ExtraTimingOpt` | 행 44 net, RapidWright 뒤 2 sink. 행 검사 0. EVTA −0.152(`store_3` 제어 응답이 행을 넘는 경로 2곳), HP −0.291 ns → 아래처럼 고침: **씀** |
| g2bqs | `AltSpreadLogic_medium` | 행 검사 0, EVTA −0.194 ns(17곳) |
| **g2bqh** | `AltSpreadLogic_high` | RapidWright 뒤 0 sink, 행 검사 0, EVTA +0.004 / GEMM +0.030 / **HP(333 MHz) +0.012 ns**: 클럭을 낮추지 않고 맞음. **multi4 기본** |
| g2bqe | `Explore` | 행 검사 0, HP −0.224 ns |
| g2bql | `ExtraNetDelay_low` | 행 PIP 3(고장 셀 1), HP −3.3 ns |
| g2bqi, g2bqr | incremental(`VTA_INCR_REF` = g2b `routed_mg2b.dcp` / `rs_mg2b.dcp`) | 셀 59 % / net 38 %만 같아 Vivado가 일반 흐름으로 돌림(2020.1은 80 % / 75 % 아래면 incremental을 하지 않고, 이 기준은 낮출 수 없다) |

- **g2bqt 고치기:**
  1. 배선 뒤 phys_opt(`route_s.tcl … opt`)를 돌렸다. EVTA +0.010, GEMM +0.021, HP +0.002 ns가 됐지만, HP net 5개가 행으로 들어갔다(4개는 고장 셀).
  2. 그 5개를 RapidWright로 다시 옮기고 `route_s.tcl`로 마무리했다. 행 검사는 0이 됐지만 HP가 −0.517 ns가 됐다.
  3. `mmcm_hp_set.tcl` 배율 40.5로 HP만 281.7 MHz로 낮췄다. WNS +0.008, WHS +0.010 ns였다.
  4. `stuckchk.py`(기준 g2b 판)는 0이었다.
- **배치를 여러 갈래로 돌린 이유:** 바뀐 것은 compute의 ALU mux뿐인데도 HLS 스케줄과 배치가 달라지면서 행을 지나는 net, 늦은 경로가 크게 바뀌었다. 그래서 opt dcp(합성 결과) 하나로 배치 지시어만 바꿔 동시에 돌렸다(한 갈래 약 2.5시간, Vivado 하나 14–20 GB, RapidWright heap `RW_XMX=32g`).
- **incremental:** `place_d.tcl`의 `VTA_INCR_REF=<routed dcp>`는 g2b의 배치 / 배선(`routed_mg2b.dcp`, `rs_mg2b.dcp`)을 참조로 읽고 시작한다(`read_checkpoint -incremental`; Vivado 2020.1은 `RuntimeOptimized`로 돈다).
- 보드 보관: HP 333 판 `bit/evta_multi4_amul_dw_rqa_2clka9_dma2_360MHz_g495_bn_hp333_261210/`(기본), HP 282 판 `bit/evta_multi4_amul_dw_rqa_2clka9_dma2_360MHz_g495_bn_hp282_261210/`, `/lib/firmware/vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_rqa_2clka9_dma2_360mhz_g495_bn_hp282_rq.bin`.

### 5.2 multi4 (EVTA 4개)

**검증:** copy 0의 EVTA conv dump(7개 모델 635개)가 g2b와 같다. 4개 copy 모두 틀린 장이 0이다.

**4개 동시 fps**(copy들이 각자 돎, Resnet 계열 copy당 100장 / 나머지 25장, g2b와 번갈아 3번 평균, `_pcsysO`):

| 모델 | g2b<br>HP 313<br>fps | `_rqa`<br>HP 282<br>fps | **`_rqa`**<br>**HP 333**<br>**fps** | g2b 대비<br>% | HP 333<br>GOPS |
|---|---|---|---|---|---|
| **Resnet50Tv** | 83.4 | 84.8 | **86.4** | **+3.5** | **706** |
| Resnet50 | 82.6 | 84.0 | 85.7 | +3.7 | 701 |
| Resnet18 | 220.3 | 222.3 | 224.0 | +1.7 | 829 |
| VGG16 CIFAR-10 | 652.5 | 637.4 | 665.4 | +2.0 | 419 |
| MobileNetV2 | 370.6 | 366.8 | 376.5 | +1.6 | 248 |
| MobileNetV2Tf | 371.5 | 366.2 | 376.7 | +1.4 | 248 |
| DeiT-tiny | 48.7 | 48.3 | 47.9 | −1.5 | 105 |

- 클럭당 MAC은 4 × 512(밖 클럭 기준, GEMM 클럭을 2배로 셈)이다. top-1은 dump가 같아 g2b와 같다(Resnet50Tv ImageNet val 76.15 → 75.29 %).
- GOPS = 한 장의 GOP × fps(`run_prof.sh`가 찍는 값: Resnet50 / Resnet50Tv 8.178, Resnet18 3.700, VGG16 0.630, MobileNetV2 0.658, DeiT 2.182 GOP; [evta_perf_latest.md](evta_perf_latest.md)).
- **목표 2:** Resnet50Tv 706 GOPS가 687 GOPS(DPU S 653.6 GOPS의 105 %)를 넘는다. GOPS와 fps 모두 DPU S의 108.1 %다. HP 282 판으로도 693 GOPS로 넘었다.
- **클럭 350 / 525:** HP 333 판의 배치 / 배선을 그대로 두고 MMCM만 바꾼 판이 4개 동시 Resnet50Tv 86.2 → **89.2 fps(729 GOPS)**, Resnet50 85.4 → 88.3, Resnet18 223.9 → 234.7, VGG16 663.0 → 668.8, MobileNetV2Tf 373.2 → 380.1, DeiT 48.6 → 48.9 fps(번갈아 3번, dump = g2b)다. 이것이 multi4 기본이다. 344 / 537.5와 338.5 / 550은 GEMM −0.027 / −0.070 ns로 못 맞췄다.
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
- HP 282 판이 상한(자르기를 뺀 경우, g2b 클럭 +3.2 %)보다 작았던 것은 HP 클럭(313 → 281.7 MHz) 때문이었다(VGG16 −2.3 %). HP 333 판은 상한에 닿는다. DeiT는 세 판 모두 3번 값이 47.6–49.1로 흔들려 차이가 잡음 안이다.
