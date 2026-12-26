# EVTA 1개의 자원 줄이기: DPU B4096 1개 이하로

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

EVTA 1개(가장 빠른 판 `_st03j`)는 같은 ZCU102의 AMD DPU S(B4096 1개)보다 빠르지만 FPGA 자원을 더 쓴다. 이 문서는 자원이 어디에 있는지 재고, 어디를 얼마나 줄일지 정하고, 줄인 판마다 자원과 속도를 적는다.

## 목표와 지금 상태

- **목표:** LUT / BRAM / DSP를 DPU B4096 1개 이하로 줄인다. 속도는 DPU S의 105 %(84.0 fps, 1장 11.90 ms) 위를 지킨다.
- **출발점:** 가장 빠른 판으로 기록해 둔 `_st03j`(git tag `hw-single-best-st03j-261217`, [evta_hw_versions.md](evta_hw_versions.md) §3.1)다. 이 판의 파일은 지우거나 덮어쓰지 않는다.
- **지금:** 자원을 블록별로 쟀고(§2), 후보를 골랐다(§3). 첫 줄인 판 `_wc512`(weight 버퍼 절반, §6)가 보드에서 돈다: BRAM 303 → 239개로 DPU(257) 이하, Resnet50Tv 9.88 → 10.08 ms(DPU S의 124 %). LUT(130 %)와 DSP(108 %)는 그대로다. 그 다음 판 `_tcf`(SmartConnect 대신 얇은 연결과 읽기 FIFO, §7)는 LUT 69,535 → 59,354개(DPU의 111 %), BRAM 243개, Resnet50Tv 10.05 ms(DPU S의 124 %)다. 그 다음 판 `_cr_fr`(compute와 fetch를 RTL로, §10 – 11)은 LUT 47,731개(DPU의 89 %), BRAM 225.5개로 둘 다 DPU 이하이고, 클럭이 같으며 Resnet50Tv 9.97 ms(DPU S의 125 %)다(이 문서의 시간은 모두 그때의 conv schedule로 잰 값이다. 같은 판에서 schedule을 다시 찾은 12-26부터는 9.67 ms, 129 %다: [savta_performance_analysis.md](savta_performance_analysis.md) §6). **single `SYS_BIN`(기본 판)은 이 판이다.** HLS로 만드는 블록이 없다. DSP만 593개로 DPU보다 31개 많다.
- **코드 리뷰:** [evta_resource_shrink_code_review.md](evta_resource_shrink_code_review.md)(바꾼 코드, 시험 명령, 남은 위험).

**구성.** ZCU102, EVTA 1개, 32 × 32 GEMM(곱셈-덧셈 MAC 1,024개 / GEMM 클럭), 클럭 EVTA 403.1 / GEMM 579.4 MHz, Resnet50Tv(torchvision ResNet50), 1코어, uint8 입력.

| 자원 | DPU B4096<br>1개 | EVTA 1개<br>`_st03j` | 줄여야 할 양 | 우리 / DPU<br>(%) |
|---|---|---|---|---|
| LUT | 53,540 | 69,694 | 16,154 | 130 |
| BRAM36 | 257 | 303 | 46 | 118 |
| DSP | 562 | 605 | 43 | 108 |
| FF | (옮겨 두지 않음) | 94,348 | – | – |
| 1장 (ms) | 12.51 | 9.88 | – | 79 |
| fps | 79.92 | 101.2 | – | 127 |

- **DPU 값:** PG338 3.4 "Resource Use"의 ZCU102 B4096 1개 값이다(RAM과 DSP를 적게 쓰는 설정, depthwise 포함). 79.92 fps를 낸 AMD의 미리 만든 이미지가 같은 설정인지는 확인하지 않았다.
- **우리 값:** 배선이 끝난 checkpoint의 보고서다(PS 연결 회로 포함). BRAM36은 BRAM36 300개 + BRAM18 6개를 303개로 셌다.
- **여유:** 속도는 DPU S의 127 %다. 목표 105 %까지 1장 2.02 ms(9.88 → 11.90 ms)를 자원과 바꿀 수 있다.

## 1. 재는 법

- 기록해 둔 판의 checkpoint `k_incr.dcp`를 읽기만 해서 `report_utilization -hierarchical -hierarchical_depth 7`과 BRAM cell 목록을 뽑았다(2026-12-17). 빌드 폴더에는 아무것도 쓰지 않았다.
- Vivado는 `vivado2020-build` 컨테이너의 2020.1이다. 2 – 3분 걸리고 코어 하나만 쓴다.

```tcl
open_checkpoint <빌드 폴더>/k_incr.dcp
report_utilization -hierarchical -hierarchical_depth 7 -file <out>/hier7.rpt
foreach c [get_cells -hier -filter {PRIMITIVE_TYPE =~ BLOCKRAM.*.*}] { puts "[get_property REF_NAME $c] $c" }
```

- 빌드 폴더: `vta-hw-zcu102-systolic/build/hardware/xilinx/vivado/zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_403mhz_g580_bn_k2_o2pkh_grqa/`

## 2. 자원이 있는 곳 (`_st03j`)

### 2.1 BRAM36 (303개)

| 메모리 | BRAM36 | 몫<br>(%) | 설명 |
|---|---|---|---|
| weight 버퍼(`wgt_mem_0` – `15`) | 128 | 42 | 16개 × 8 |
| acc 반쪽 둘(`am0`, `am1`) | 64 | 21 | 누적 버퍼. 출력 블록 k, k + 1 |
| out 반쪽 둘(`om0`, `om1`) | 32 | 11 | 반쪽마다 page 둘(4,096 entry). page 1개면 16 |
| inp 반쪽 둘(`im0`, `im1`) | 29 | 10 | 입력 블록 c, c + 1 |
| compute의 uop 메모리 | 16 | 5 | HLS `uop_mem` |
| GEMM 쪽 uop 메모리(`um`) | 13 | 4 | GEMM 클럭에서 uop를 펴는 쪽 |
| 명령 큐 7개 | 14 | 5 | FIFO36 12개 + FIFO18 4개 |
| fetch | 4 | 1 | |
| compute의 AXI 읽기 | 3 | 1 | |
| 합 | 303 | 100 | BRAM36 300개 + BRAM18 6개(18 Kb 둘을 하나로 셈) |

- BRAM18 6개는 inp 반쪽마다 1개(그래서 29 = 14.5 × 2)와 작은 큐 4개다.

### 2.2 LUT (69,694개)

| 블록 | 구현 | LUT | 몫<br>(%) | 설명 |
|---|---|---|---|---|
| `compute_0` | HLS | 20,142 | 29 | 명령 해석, ALU, uop / acc LOAD. 본체 14,440 |
| GEMM의 acc 읽고-더해-쓰기 둘(`rmw`, `rmw1`) | RTL | 10,201 | 15 | 출력 블록 k, k + 1마다 하나 |
| GEMM의 DSP 배열 둘(`pka`, `pkb`) | RTL | 9,191 | 13 | 3,245 + 5,946 |
| SmartConnect `axi_smc0` | Xilinx IP | 9,446 | 14 | HP 포트 연결. 연산과 무관 |
| SmartConnect `axi_smc1` | Xilinx IP | 2,029 | 3 | |
| `store_0` | RTL | 6,899 | 10 | 본체 5,447(residual add, max pool), 포트 번갈기 1,121 |
| GEMM의 두 클럭 사이 회로, uop 펴기 | RTL | 2,732 | 4 | `gemm_2clka` ring 2,265, `uexp` 467 |
| `load_0` | RTL | 2,521 | 4 | 두 포트 |
| `fetch_0` | HLS | 1,781 | 3 | |
| 레지스터 버스(`axi_xbar`, `reg_dwc`) | Xilinx IP | 1,685 | 2 | |
| depthwise 창 장치(`dwu`) | RTL | 1,344 | 2 | |
| GEMM 제어(`ctrl`) 등 | RTL | 약 630 | 1 | |

### 2.3 DSP (605개)

| 블록 | DSP | 설명 |
|---|---|---|
| GEMM 배열 둘 | 512 | 16 × 16 × 2. DSP 하나에 곱 둘(packing) |
| depthwise 창 장치 | 48 | |
| compute | 44 | ALU 벡터 곱 32(16 lane × 2), 주소 계산 12 |
| load | 1 | |

## 3. 줄일 후보

| 자원 | 후보 | 줄어드는 양 | 치를 값 | 상태 |
|---|---|---|---|---|
| BRAM<br>(−46) | weight 버퍼를 반으로 | −64 | Resnet50Tv +0.19 ms<br>(9.88 → 10.08, §6) | **만듦: `_wc512`**<br>(BRAM 239, §6) |
| | weight 버퍼를 4분의 1로 | −96 | Resnet50Tv +1.29 ms<br>(9.89 → 11.18, §5) | 속도만 잼 |
| | out page 1개(`OPG=0`) | −16 | Resnet50Tv +0.57 ms<br>(9.84 → 10.41, 12-16에 `EVTA_OUT_PAGE=0`으로 잼) | 속도만 잼 |
| | uop 메모리 둘 줄이기 | 최대 −15쯤 | 긴 run의 uop가 안 들어갈 수 있음 | 확인 필요 |
| LUT<br>(−16.2k) | SmartConnect를 얇은 연결로 | −10,249 | Resnet50Tv +0.17 ms<br>(10.07 → 10.24, §7) | **만듦: `_tc`**<br>(LUT 59,286, §7) |
| | compute를 RTL로 | −10,881 | 없음<br>(같은 클럭, 0.3 – 4 % 빠름, §10) | **만듦: `_cr`**<br>(LUT 48,473, §10) |
| | fetch를 RTL로 | −1,409<br>(fetch만) | 없음 | **만듦: `_fr`**<br>(LUT 47,731, §11) |
| | store의 residual / pool 줄이기 | 수천(어림) | 속도를 크게 내줌 | 안 함 |
| DSP<br>(−43) | ALU 곱셈 | −32 ~ −44 | avgpool, DeiT의 ALU 프로그램을 다른 길로 | 안 함 |
| | depthwise 창 장치 | −48 | MobileNetV2가 느려짐 | 안 함 |

- "줄어드는 양"에서 어림이라 적은 것은 블록 크기에서 본 값이다. 실제 값은 빌드해 봐야 안다.
- **BRAM은 weight 버퍼가 먼저다.** 가장 크고, 반으로 줄이면 이것만으로 239개가 되어 DPU 이하다. 지금 판에서 vtalib이 weight 버퍼를 절반만 쓰게 해서 재면 Resnet50Tv가 1.9 % 느려진다(§5). BRAM 하나에 0.003 ms로, out page(BRAM 하나에 0.036 ms)의 12분의 1 값이다.
- **out page 1개는 값이 비싸다.** BRAM 차이 46개 가운데 16개만 메우고 속도를 5.8 % 내준다(DPU S 대비 127 → 약 120 %). LUT와 DSP는 거의 그대로다. weight 버퍼로 BRAM이 해결되면 끌 필요가 없다.
- **LUT는 SmartConnect가 먼저다.** 차이 16.2k의 절반 이상을 속도 손실 없이 메울 수 있는 유일한 후보다. 나머지는 compute에서 찾는다.
- **DSP는 ALU 곱셈과 depthwise 창 장치 가운데 하나를 빼야 한다.** 어느 쪽이든 Resnet50 밖의 모델(MobileNetV2, DeiT)이 값을 치른다.

## 4. 줄인 판의 기록

줄인 판을 만들 때마다 한 줄씩 적는다. 속도는 uint8 입력의 Resnet50Tv 1장이다.

| 판 | 바꾼 것 | LUT | BRAM36 | DSP | 클럭<br>EVTA / GEMM<br>(MHz) | 1장<br>(ms) | fps | DPU S 대비<br>(%) |
|---|---|---|---|---|---|---|---|---|
| DPU S | B4096 1개 | 53,540 | 257 | 562 | 281 / 562 | 12.51 | 79.92 | 100 |
| `_st03j` | 출발점(가장 빠른 판) | 69,694 | 303 | 605 | 403.1 / 579.4 | 9.88 | 101.2 | 127 |
| `_wc512` | weight 버퍼 반쪽마다<br>1,024 → 512 entry<br>(`WCUT=1`, §6) | 69,535 | 239 | 605 | 403.1 / 579.4 | 10.08 | 99.2 | 124 |
| `_wc512_tc` | + SmartConnect 대신<br>얇은 연결<br>(`THINC=1`, §7) | 59,286 | 239 | 605 | 403.1 / 579.4 | 10.24 | 97.6 | 122 |
| `_wc512_tcf` | + 포트마다 읽기 FIFO<br>(`THINC=2`, §7.7-7.8) | 59,354 | 243 | 605 | 403.1 / 579.4 | 10.05 | 99.5 | 124 |
| `_wc512_tcf_cr`<br>(시험판) | + compute를 RTL로<br>(`CRTL=1`, §10) | 48,473 | 229.5 | 593 | 398.1 / 572.3 | 10.08 | 99.2 | 124 |
| `_wc512_tcf_cr_fr`<br>(지금 기본) | + fetch를 RTL로<br>(`FRTL=1`, §11),<br>처음부터 배치 | 47,731 | 225.5 | 593 | 403.1 / 579.4 | 9.97 | 100.3 | 125 |

## 5. weight 버퍼를 줄일 때의 속도 (`EVTA_WGT_CAP`, 2026-12-17)

**왜.** weight 버퍼는 BRAM 128개로 가장 크다. 줄인 bitstream을 만들기 전에 속도 손실부터 쟀다.

**어떻게.** vtalib-systolic에 `EVTA_WGT_CAP=<entry 수>`를 넣었다(64 – 1,024, 기본 1,024 = 전과 같음). conv(`conv_kernel`)와 EVTA fc가 weight 버퍼의 반쪽마다 그 수만큼만 쓴다. 하드웨어는 그대로다.
- weight 버퍼는 반쪽 둘(출력 블록 k, k + 1), 반쪽마다 1,024 entry다(entry 하나 = 입력 16채널 × 출력 16채널의 weight 256개). 512는 BRAM 128 → 64개, 256은 32개에 해당한다.
- 위 반쪽의 자리(+ 1,024)와 residual용 identity entry(1,023)는 하드웨어에 맞춰 그대로 두었다. weight가 들어갈 수 있는지의 검사만 작은 버퍼의 값(entry 수 − 1)으로 한다.
- conv 실행 순서(schedule)는 1,024 entry에서 찾은 것을 그대로 썼다. 줄인 크기에서 다시 찾으면 손실이 더 작을 수 있다.

**구성.** `_st03j` 403.1 / 579.4 MHz, uint8 입력, 1코어. `run_prof.sh -s _pcsysWC -n 100`, 세 크기를 번갈아 3번 평균. 1장 ms다.

| 모델 | 1,024 entry<br>(지금, BRAM 128) | 512 entry<br>(BRAM 64) | 256 entry<br>(BRAM 32) | 512의 차이<br>(%) | 256의 차이<br>(%) |
|---|---|---|---|---|---|
| Resnet50Tv | 9.888 | 10.078 | 11.176 | +1.9 | +13.0 |
| Resnet18 | 4.117 | 4.113 | 4.636 | −0.1 | +12.6 |
| MobileNetV2Tf | 4.460 | 4.432 | 4.555 | −0.6 | +2.1 |

- **512 entry(BRAM −64):** Resnet50Tv 10.08 ms = 99.2 fps, DPU S의 124 %다. BRAM은 303 → 239개로 DPU(257)보다 적어진다. Resnet18은 그대로이고 MobileNetV2Tf는 0.6 % 빨라졌다(3번 모두 같은 방향, 까닭은 보지 않았다).
- **256 entry(BRAM −96):** Resnet50Tv 11.18 ms = 89.5 fps, DPU S의 112 %다. Resnet18도 12.6 % 느려진다. 값이 크다.
- 세 번의 값은 서로 0.02 ms 안이다(Resnet50Tv 1,024: 9.886 / 9.880 / 9.899).

**검증.** 세 크기에서 conv 출력 dump(`EVTA_DUMP_CONV`)의 md5가 같다(Resnet50Tv 424개, Resnet18 160개, MobileNetV2Tf 416개 파일). 분류 결과와 confidence도 같다. 모든 실행이 rc 0이다.

**그 뒤.** 512 entry의 bitstream을 만들었고 시간이 이 표와 같게 나왔다(§6). 아래는 만들기 전에 적어 둔 것이다:
- 하드웨어의 위 반쪽 자리(지금 + 1,024)와 identity entry(지금 1,023)를 버퍼 크기에 맞춰 옮겨야 한다. vtalib의 다른 함수(max pool, avgpool, fc, matmul 등)도 1,023 / 1,024를 직접 쓴다.
- DeiT와 다른 모델(VGG16, MobileNetV2)의 시간은 아직 재지 않았다.
- 배치가 바뀌므로 클럭이 그대로 맞는지 봐야 한다.

```bash
# 보드, vtabundles_xcmpl 에서
sudo sh -c "env EVTA_WGT_CAP=512 hw/script/run_prof.sh -s _pcsysWC -n 100 Resnet50TvTest"
```

## 6. weight 버퍼 512 entry 판 (`WCUT=1`, `_wc512`)

**무엇.** weight 버퍼의 BRAM 깊이를 절반으로 한 bitstream이다. BRAM36이 303 → 239개가 되어 DPU B4096(257개)보다 적다. 클럭은 그대로이고 Resnet50Tv는 2.0 % 느려진다.

**구성.** ZCU102, EVTA 1개, 32 × 32 GEMM(MAC 1,024개 / GEMM 클럭), 클럭 EVTA 403.07 / GEMM 579.4 MHz, 1코어, uint8 입력. bitstream `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_wc512_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`.

### 6.1 하드웨어: 주소 bit 하나를 뺀다

- weight 버퍼는 bank 16개(bank 하나 = 128 bit 폭)이고, 반쪽 둘(출력 블록 k, k + 1)마다 1,024 entry라서 깊이가 2,048이었다(BRAM36 128개).
- `WCUT=1`은 깊이를 1,024로 한다(BRAM36 64개). 쓰는 쪽(`load_dma_bd.v` / `load_dma2p_bd.v`)과 읽는 쪽(`gemm_2clk_bd.v`)의 wrapper가 entry 주소의 bit 9를 뺀다. 11 bit 주소 a의 BRAM word는 `{a[10], a[8:0]}`다.
  - a[10]은 반쪽을 고르는 bit라서 그대로 둔다. 반쪽 안의 entry e는 word e % 512에 놓인다.
- **명령어 형식은 그대로다.** LOAD / GEMM 명령의 주소 폭, uop 형식, `hw_spec.h`가 바뀌지 않는다. HLS IP도 다시 만들지 않는다(Vivado 단계만 다시 돈다).
- residual / pool이 쓰는 identity entry(1,023, 1,022)는 word 511, 510에 놓인다. vtalib이 weight를 511 entry 미만으로만 쓰므로 겹치지 않는다(§5의 검사 그대로).
- 고친 파일: `rtl/gen_load_dma_bd.py`, `rtl/gen_gemm_2clk_bd.py`(parameter `WCUT`, wrapper 셋을 다시 만듦), `scripts/vivado.tcl`(`VTA_WGT_CUT`: BRAM 깊이와 `CONFIG.WCUT`), `Makefile`(`WCUT=1`, 이름 `_wc512`; `DMA=1|2`와 `GEMM=2clk|2clka`에서만).

### 6.2 vtalib: 이름을 읽어 512 entry만 쓴다

- `evtaWgtCap()`이 `/tmp/evta_bitstream`의 `_wc<N>`을 읽어 그 수를 반쪽의 entry 수로 쓴다(`EVTA_WGT_CAP`을 같이 주면 작은 쪽). conv(`conv_kernel`)는 §5에서 이미 이 값을 따른다.
- §5의 시험 변수로는 드러나지 않던 두 곳을 고쳤다. 둘 다 반쪽의 512 entry 위를 직접 썼다.
  - EVTA fc(`fc_evta_core`, `fc_evta_core_pair`, `fcPairPos`, `fc_evta_probe*`): 묶음 크기 512를 `FC_WHALF`(= `evtaWgtCap()` / 2)로 바꿨다.
  - 예전 conv 함수 셋(`conv_kernel_scale`, `xp_conv_kernel*`): 1,024 대신 `evtaWgtCap()`.
- **실행 파일은 이 고침 뒤(2026-12-18)의 vtalib으로 만든 것만 쓴다.** 그 전 실행 파일은 `_wc512`를 모르고 1,024 entry를 다 쓴다. 겹친 자리를 읽어 결과가 틀린다(시뮬레이터에서 Resnet18이 281 대신 11).
- 새 vtalib의 실행 파일은 두 bitstream 모두에서 돈다. 전체 크기 판에서는 시간도 전과 같다(Resnet50Tv 9.883 ms).

### 6.3 검증

**PC 시뮬레이터.** 시뮬레이터의 weight 메모리에 절반 깊이 모델을 넣었다(`sim_driver.cc`, `EVTA_SIM_WGT_CUT=1`). word마다 어느 entry가 썼는지 기억하고, 다른 entry가 덮어쓴 word를 GEMM이 읽으면 `EVTA_SIM_WGT_CUT conflict`를 찍는다. `vtalib-zcu102-systolic/tests/run_wcut_sim.sh`가 번들을 통째로 두 번(전체 메모리, 절반 메모리) 돌려 conv 출력을 비교한다.

| 모델 | conv 출력<br>(파일 수) | 전체 메모리와 | 충돌<br>(건) |
|---|---|---|---|
| Resnet18 | 80 | 같음 | 0 |
| Resnet50Tv | 212 | 같음 | 0 |
| Resnet50 | 212 | 같음 | 0 |
| ResNet101 (TF-slim) | 432 | 같음 | 0 |
| MobileNetV2Tf | 208 | 같음 | 0 |
| MobileNetV2 | 208 | 같음 | 0 |
| GoogLeNet | 280 | 같음 | 0 |
| SqueezeNet 1.1 | 116 | 같음 | 0 |
| VGG16 CIFAR-10 | 52 | 같음 | 0 |
| DeiT-tiny | 380 | 같음 | 0 |

**보드.** 일곱 모델의 conv 출력 dump(`EVTA_DUMP_CONV`) md5가 `_st03j`와 같다(Resnet50Tv / Resnet50 424개, Resnet18 160개, MobileNetV2Tf / MobileNetV2 416개, VGG16 104개, DeiT 587개 파일). 분류 결과와 confidence도 같다. TF-slim ResNet101 / 152는 분류 결과와 confidence가 같다(dump는 비교하지 않았다). 모든 실행이 rc 0이다.

### 6.4 자원과 클럭

| 자원 | DPU B4096<br>1개 | `_st03j` | `_wc512` | `_wc512` / DPU<br>(%) |
|---|---|---|---|---|
| LUT | 53,540 | 69,694 | 69,535 | 130 |
| BRAM36 | 257 | 303 | 239 | 93 |
| DSP | 562 | 605 | 605 | 108 |
| FF | (옮겨 두지 않음) | 94,348 | 94,299 | – |
| 클럭 EVTA / GEMM (MHz) | 281 / 562 | 403.07 / 579.4 | 403.07 / 579.4 | – |

- BRAM36은 BRAM36 236개 + BRAM18 6개를 239개로 셌다(Vivado의 Block RAM Tile).
- 배치와 배선은 `_st03j`의 것을 기준으로 한 incremental 방식이다(`scripts/incr_impl.tcl`, TimingClosure). 셀의 98.99 %를 그대로 썼다.
- 타이밍 여유(WNS): EVTA 클럭 +0.012, GEMM 클럭 +0.000, HP 클럭 +0.186 ns. hold 여유(WHS) 0.000 ns 이상.
- 결함 줄 검사: `CHK Y219 cells 0 nets 0`.

### 6.5 속도

`run_prof.sh -n 100`, 두 bitstream을 번갈아 3번 평균(ResNet101 / 152는 2번). 실행 파일은 둘 다 새 vtalib의 것이다.

| 모델 | `_st03j`<br>1장 (ms) | `_wc512`<br>1장 (ms) | 차이<br>(%) | `_wc512`<br>fps | DPU S<br>fps | DPU S 대비<br>(%) |
|---|---|---|---|---|---|---|
| Resnet50Tv | 9.883 | 10.076 | +2.0 | 99.2 | 79.92 | 124 |
| ResNet101 (TF-slim) | 18.628 | 18.775 | +0.8 | 53.3 | 47.09 | 113 |
| ResNet152 (TF-slim) | 26.174 | 26.322 | +0.6 | 38.0 | 32.01 | 119 |
| Resnet50 (Caffe2) | 9.850 | 10.043 | +2.0 | 99.6 | – | – |
| Resnet18 | 4.113 | 4.110 | −0.1 | 243.3 | – | – |
| MobileNetV2Tf | 4.462 | 4.435 | −0.6 | 225.5 | – | – |
| MobileNetV2 | 4.463 | 4.429 | −0.8 | 225.8 | – | – |
| VGG16 CIFAR-10 | 1.881 | 1.876 | −0.3 | 533.0 | – | – |
| DeiT-tiny | 67.03 | 67.00 | 0.0 | 14.9 | – | – |

- **정확도:** 출력 byte가 `_st03j`와 같으므로 정확도도 같다(float → int8 값은 [evta_dpu_compare.md](evta_dpu_compare.md)와 [resnet50_optimization.md](resnet50_optimization.md)의 것 그대로).
- **느려지는 것은 ResNet50 / 101 / 152뿐이다.** 채널이 많은 뒤쪽 3 × 3 conv와 1 × 1 conv가 weight를 한 번에 다 못 올려 나눠 올린다. §5에서 소프트웨어만으로 잰 값(Resnet50Tv 10.078 ms)과 같다.
- **MobileNetV2 두 모델은 0.6 – 0.8 % 빨라진다.** 3번 모두 같은 방향이다. 까닭은 보지 않았다.
- **DeiT는 이 판에서 67 ms다.** `_st03j`와 같이 ALU 확장이 없는 판이라서 그렇고, weight 버퍼와는 관계가 없다.
- conv 실행 순서(schedule)는 1,024 entry에서 찾은 것 그대로다. 512 entry에서 다시 찾으면 ResNet의 손실이 줄 수 있다(하지 않았다).

### 6.6 만드는 법과 쓰는 법

```bash
# 1) 합성 + opt_design까지 (vivado2020-build 안, 약 20분). 끝의 "no bitstream" 오류는 의도한 것이다
export VTA_IMPL_TO_STEP=opt_design
make bin SYSTOLIC=1 ALUMUL=1 DWU=1 RQACC=1 GEMM=2clka FREQ=403 GFREQ=580 ACCLAT=9 G2ABN=1 DMA=2 LOAD2P=1 INP2P=1 STALT=2 \
    STRES=1 SPOOL=1 K2=1 O2=1 PK=1 GRQA=1 OPG=1 BFOLD=1 WCUT=1 IMPL_STRATEGY=Performance_ExtraTimingOpt
# 2) _st03j의 배선 결과를 기준으로 incremental 배치 · 배선 (약 35분). CHK Y219 cells 0 nets 0 을 확인한다
vivado -mode batch -source scripts/incr_impl.tcl -tclargs <새 dir>/vta.runs/impl_1/vta_wrapper_opt.dcp <_st03j dir>/k_incr.dcp <out> TimingClosure
# 3) 클럭 403.07 / 579.4 MHz로 bitstream (_st03j dir의 eclk.tcl), .bin으로 바꿔 보드 /lib/firmware에
vivado -mode batch -source <_st03j dir>/eclk.tcl -tclargs <out>.dcp <out2> 2.875
python3 vtabundles_xcmpl/hwtest/bit2bin.py <out2>.bit <이름>.bin
# 보드: 새 vtalib으로 만든 실행 파일로
sudo sh -c "env BIN=<이름>.bin hw/script/run_prof.sh -s _pcsys -n 100 Resnet50TvTest"
# PC 시뮬레이터 검증 (nestc-build 안, 10개 모델 약 15분)
vtalib-zcu102-systolic/tests/run_wcut_sim.sh
```

- 보드 보관: `bit/evta_single_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_wc512_k2_bn_o2pkh_grqa_403MHz_g580_261218/`(.bin / .bit / .hwh / 보고서 / `build_info.txt` / README).
- **single `SYS_BIN` 기본을 이 판으로 바꿨다**(`hw/script/run_all.sh`, `collect_hw_bundles.py`). 가장 빠른 판 `_st03j`는 `BIN=`으로 준다.
- `run_prof.sh`는 `_wc` 판에서 실행 파일에 새 vtalib의 표식(`EVTA_WGT_CUT_LOG` 문자열)이 없으면 돌리지 않는다(옛 실행 파일은 오류 없이 틀린 결과를 낸다). `EVTA_NO_WC_CHECK=1`이면 그냥 돌린다. `EVTA_WGT_CUT_LOG=1`은 쓰는 entry 수를 찍는다.
- 기본 판에서 14개 모델(위 9개와 Inception v1, GoogLeNet, SqueezeNet, torchvision ResNet101 / 152)이 rc 0, 분류 결과가 전과 같다.

### 6.7 남은 것

- **LUT 16.0k, DSP 43개**가 DPU보다 많다. BRAM은 이 판으로 DPU 이하가 됐으므로 out page를 끌 까닭은 없다. 다음은 LUT의 SmartConnect와 DSP(§3)다.
- 512 entry에 맞춘 conv schedule 탐색(ResNet의 2 % 손실).
- 256 entry 판은 값이 크다(§5: Resnet50Tv +13 %). 만들지 않는다.

## 7. SmartConnect 대신 얇은 연결 (`THINC=1`, `_tc`)

**무엇.** EVTA 블록과 HP 포트 사이의 Xilinx SmartConnect 둘을 작은 RTL 하나와 클럭 변환기 둘로 바꾼 bitstream이다. LUT가 69,535 → 59,286개(−10,249)가 됐다. 클럭은 그대로이고 모델에 따라 0.7 – 1.7 % 느려진다.

**구성.** `_wc512`(§6)에 `THINC=1`을 더한 것이다. ZCU102, EVTA 1개, 32 × 32 GEMM, 클럭 EVTA 403.07 / GEMM 579.4 MHz, 1코어, uint8 입력. bitstream `vtahw_..._st03j_sr_sp_wc512_tc_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`.

### 7.1 왜: SmartConnect가 하는 일에 비해 크다

`_wc512`의 배선 뒤 보고서를 깊이 7까지 펴서 봤다(`report_utilization -hierarchical`).

| `axi_smc0`의 안 | LUT | 하는 일 |
|---|---|---|
| 입력 4개의 `sXX_entry_pipeline`(주소 변환 `mmu`, 변환기) | 3,535 | 주소 범위 검사, ID, 폭 변환 |
| 입력 4개의 `sXX_nodes`(AR / AW / W / R / B마다 FIFO) | 3,670 | 클럭 건너기, 줄 세우기. 쓰지 않는 쓰기 채널에도 있다 |
| `switchboards` | 695 | 입력 고르기 |
| 출력 `m00_nodes`, `m00_exit` | 1,530 | 출력 쪽 FIFO, 프로토콜 |
| 합(나머지 15 포함) | 9,445 | |

- 입력 넷 가운데 쓰는 것은 store 하나뿐이다. fetch와 compute의 두 포트는 읽기만 한다. 그런데도 입력마다 쓰기 채널의 회로가 있다.
- `axi_smc1`(2,031 LUT)은 입력이 하나, 출력이 하나다. 필요한 일은 클럭 건너기뿐이다.

### 7.2 어떻게

- **`rtl/axi_thin.v`(271 LUT):** 읽기 master 넷을 AXI 읽기 채널 하나로 합친다.
  - f = fetch의 명령(256 bit), u = compute의 uop(64 bit), c = compute의 acc / bias LOAD(128 bit), d = store의 합친 포트(128 bit: load와 store의 읽기, `sda_rjoin`).
  - AR: master마다 잡아 두는 레지스터 하나, 돌아가며 고르기, 포트로 레지스터 한 단. 모든 burst를 ID 하나로 보내므로 데이터가 보낸 순서로 돌아온다. 64칸 ring이 burst마다 누구 것인지 적어 둔다.
  - R: 포트 쪽에 skid 레지스터를 두고(`m_rready`가 레지스터), ring의 머리가 가리키는 master로 보낸다.
  - 폭: 명령 256 bit beat 하나는 128 bit beat 둘을 이어 붙인다. uop 64 bit burst는 그 word들이 든 128 bit beat를 읽어 반쪽씩 준다(시작이 위 반쪽인 경우와 끝이 아래 반쪽인 경우를 ring에 적는다).
  - 쓰기: store의 AW / W / B를 그대로 지나가게 한다.
- **클럭 건너기:** `axi_clock_converter` 둘(`axi_cc0` 457 LUT, `axi_cc1` 473 LUT)이 EVTA 클럭(403 MHz)에서 HP 클럭(333 MHz)으로 건넌다. `axi_cc1`은 `axi_smc1`의 자리에 혼자 들어간다.
- **block design(`scripts/vivado.tcl`, `VTA_THINC`):** 앞의 코드가 만든 SmartConnect 둘을 지우고 그 자리에 연결한다. master의 핀은 하나씩 잇는다(STALT=2에서 load의 핀을 store에 이은 방식). HP0의 주소 공간은 `axi_thin_0/m_axi` 하나다.
- `Makefile`: `THINC=1`(STALT=2 필요), 이름 `_tc`(`_wc512` 뒤).

| 블록 | `_wc512` | `_tc` |
|---|---|---|
| HP0 쪽 | `axi_smc0` 9,445 | `axi_thin_0` 271 + `axi_cc0` 457 |
| HP3 쪽 | `axi_smc1` 2,031 | `axi_cc1` 473 |
| 합 (LUT) | 11,476 | 1,201 |

### 7.3 검증

- **RTL 시뮬레이션(`rtl/tb/run_axi_thin.sh`, xsim):** 폭이 다른 master 넷이 임의의 burst를 내고, 순서대로 답하는 slave가 임의로 멈춘다. 메모리 값이 주소의 함수라서 master가 받은 beat마다 자기가 청한 주소의 값인지, `rlast`가 맞는지 본다. 포트로 나간 burst가 16 byte로 정렬되고 4 KB를 넘지 않는지도 본다. seed 7개(멈춤 0 / 30 / 70 %), master마다 3,000 burst, 오류 0.
- **보드:** 일곱 모델(Resnet18 / 50 / 50Tv, MobileNetV2 / V2Tf, VGG16, DeiT)의 conv 출력 dump md5가 `_wc512`와 같다. 분류 결과와 confidence도 같다. 모든 실행 rc 0.

### 7.4 자원과 클럭

| 자원 | DPU B4096<br>1개 | `_st03j` | `_wc512` | `_wc512_tc` | `_tc` / DPU<br>(%) |
|---|---|---|---|---|---|
| LUT | 53,540 | 69,694 | 69,535 | **59,286** | **111** |
| BRAM36 | 257 | 303 | 239 | 239 | 93 |
| DSP | 562 | 605 | 605 | 605 | 108 |
| FF | (옮겨 두지 않음) | 94,348 | 94,299 | 81,227 | – |
| 클럭 EVTA / GEMM (MHz) | 281 / 562 | 403.07 / 579.4 | 403.07 / 579.4 | 403.07 / 579.4 | – |

- 배치와 배선은 `_wc512`의 결과를 기준으로 한 incremental 방식이다. 셀의 96.35 %를 그대로 썼다.
- 타이밍 여유(WNS): EVTA 클럭 +0.000, GEMM 클럭 +0.008, HP 클럭 +0.473 ns. `CHK Y219 cells 0 nets 0`.

### 7.5 속도

`run_prof.sh -n 100`, 두 판을 번갈아 3번 평균. 실행 파일은 같은 것이다.

| 모델 | `_wc512`<br>1장 (ms) | `_wc512_tc`<br>1장 (ms) | 차이<br>(%) | `_tc`<br>fps | DPU S<br>fps | DPU S 대비<br>(%) |
|---|---|---|---|---|---|---|
| Resnet50Tv | 10.074 | 10.242 | +1.7 | 97.6 | 79.92 | 122 |
| ResNet101 (TF-slim) | 18.777 | 18.917 | +0.7 | 52.9 | 47.09 | 112 |
| ResNet152 (TF-slim) | 26.323 | 26.494 | +0.6 | 37.7 | 32.01 | 118 |
| Resnet50 (Caffe2) | 10.047 | 10.213 | +1.7 | 97.9 | – | – |
| Resnet18 | 4.110 | 4.141 | +0.8 | 241.5 | – | – |
| MobileNetV2Tf | 4.436 | 4.472 | +0.8 | 223.6 | – | – |
| MobileNetV2 | 4.431 | 4.467 | +0.8 | 223.9 | – | – |
| VGG16 CIFAR-10 | 1.876 | 1.891 | +0.8 | 528.8 | – | – |
| DeiT-tiny | 67.05 | 66.95 | −0.1 | 14.9 | – | – |

- **정확도:** 출력 byte가 같으므로 `_st03j`의 값 그대로다.
- **세 모델 모두 목표(DPU S의 105 %) 위다:** 122 / 112 / 118 %.
- **왜 조금 느려지나:** 입력 LOAD가 두 HP 포트를 번갈아 쓸 때 두 포트가 겹치지 않기 때문이다. §7.7에서 재고 고쳤다.

### 7.6 지금 상태와 남은 것

- 이 절을 쓸 때의 상태다(기본 판은 §7.8에서 `_tcf`로 바뀌었다). `_tc`는 보드 `/lib/firmware`와 보관 dir `bit/evta_single_..._wc512_tc_..._261218/`에 있고 `BIN=`으로 준다. 실행 파일은 `_wc512`의 것과 같다.
- **DPU와의 차이:** LUT 5,746개(111 %), DSP 43개(108 %)가 남았다. BRAM은 DPU 아래다.
- LUT의 다음 후보는 compute(20.1k), store(6.9k), 레지스터 버스(1.7k)다(§2.2). 속도 쪽은 §7.5의 세 가지를 재는 것이다.
- `PROFILE=1`(AXI perf monitor)과는 같이 쓸 수 없다(slot 0이 SmartConnect의 출력을 본다).

### 7.7 속도 손실의 까닭과 읽기 FIFO (`THINC=2`, `_tcf`)

**잰 것.** DRAM 처리량 시험(`hwtest/run_drambench.sh`)을 `_wc512`와 `_tc`에서 번갈아 2번 돌렸다.

| 경우 (drambench case) | `_wc512`<br>(us) | `_tc`<br>(us) | `_tcf`<br>(us) | `_tc` 차이<br>(%) |
|---|---|---|---|---|
| weight LOAD, 두 포트 (`w:2048:16`) | 820.8 | 822.6 | 820.4 | +0.2 |
| STORE (`s:2048:250`) | 1310.2 | 1310.2 | 1310.1 | 0.0 |
| STORE + residual (`r:2048:250`) | 1477.0 | 1472.8 | 1474.3 | −0.3 |
| 입력 LOAD, 한 줄 256 beat (`i:256:250`, 한 포트) | 201.3 | 201.0 | 201.3 | −0.1 |
| 입력 LOAD, 한 줄 512 beat (`i:512:250`, 두 포트) | 322.8 | 387.8 | 320.8 | **+20.2** |
| 입력 LOAD 8줄 (`i:256x8:250`) | 1290.2 | 1548.5 | 1272.8 | **+20.0** |
| 입력 LOAD + STORE (`i:256x8:240+s:2048:200`) | 1239.8 | 1499.2 | 1328.1 | +20.9 |
| 입력 LOAD + STORE + residual | 2293.1 | 2575.1 | 2314.9 | +12.3 |

- **느려지는 것은 하나다:** 한 줄이 256 beat를 넘어 입력 LOAD가 두 포트를 번갈아 쓸 때(`INP2P`)다. weight LOAD, STORE, 한 포트 입력 LOAD는 같다.
- **값의 뜻:** `_wc512`는 6.35 GB/s = EVTA 클럭 403 MHz × 16 byte, `_tc`는 5.29 GB/s = HP 클럭 333 MHz × 16 byte다. `_tc`에서는 두 포트가 겹치지 않고 차례로 읽는다.
- **까닭:** 입력 LOAD는 256 beat burst를 두 포트에 번갈아 보내고 순서대로 받는다. 한 포트의 burst를 받는 동안 다른 포트의 데이터가 **EVTA 클럭 쪽에** 미리 와 있어야 다음 burst를 EVTA 클럭의 속도로 받는다. SmartConnect에는 그만한 FIFO가 있었고, 클럭 변환기의 FIFO는 16 beat다.
- §7.5에 적었던 세 짐작 가운데 맞은 것은 FIFO 깊이다. AR 간격과 ID는 까닭이 아니다(weight LOAD와 한 포트 입력 LOAD가 같다).

**고친 것 (`THINC=2`, 이름 `_tcf`).** 포트마다 512 beat 읽기 FIFO(`axi_data_fifo`, block RAM)를 클럭 변환기의 EVTA 클럭 쪽에 둔다: `axi_thin_0` → `axi_rf0` → `axi_cc0` → HP0, store의 `m_axi_d1` → `axi_rf1` → `axi_cc1` → HP3.

- **먼저 한 시도는 틀렸다.** FIFO를 HP 클럭 쪽(변환기와 HP 포트 사이)에 두었더니 387.8 → 382.4 us로 그대로였다. 변환기를 건너는 속도가 여전히 HP 클럭에 묶인다. 버퍼는 받는 쪽 클럭에 있어야 한다.

| 자원 | `_wc512` | `_tc` | `_tcf` | DPU B4096 |
|---|---|---|---|---|
| LUT | 69,535 | 59,286 | 59,418 | 53,540 |
| BRAM36 | 239 | 239 | 243 | 257 |
| DSP | 605 | 605 | 605 | 562 |
| FF | 94,299 | 81,227 | 81,626 | – |

- FIFO 하나는 LUT 65개쯤, BRAM36 2개다.

| 모델 | `_wc512`<br>1장 (ms) | `_tc`<br>1장 (ms) | `_tcf`<br>1장 (ms) | `_tcf` / `_wc512`<br>(%) | `_tcf`<br>DPU S 대비 (%) |
|---|---|---|---|---|---|
| Resnet50Tv | 10.073 | 10.242 | 10.057 | −0.2 | 124 |
| ResNet101 (TF-slim) | 18.778 | 18.917 | 18.780 | 0.0 | 113 |
| ResNet152 (TF-slim) | 26.318 | 26.494 | 26.335 | +0.1 | 119 |
| Resnet50 (Caffe2) | 10.043 | 10.213 | 10.024 | −0.2 | – |
| Resnet18 | 4.110 | 4.141 | 4.101 | −0.2 | – |
| MobileNetV2Tf | 4.433 | 4.472 | 4.436 | +0.1 | – |
| MobileNetV2 | 4.432 | 4.467 | 4.431 | 0.0 | – |
| VGG16 CIFAR-10 | 1.876 | 1.891 | 1.873 | −0.2 | – |
| DeiT-tiny | 67.01 | 66.95 | 66.98 | 0.0 | – |

- `_wc512`와 `_tcf`는 같은 실행에서 번갈아 3번 잰 평균이고, `_tc`는 §7.5의 값이다.
- **`_tcf`는 `_wc512`와 같은 속도다**(차이 ±0.2 % 안). LUT는 10,117개 적다.
- 일곱 모델의 conv 출력 dump가 `_wc512`와 같다. 정확도는 그대로다.
- **타이밍:** 이 표를 잰 `_tcf`(403.07 / 579.4 MHz)는 EVTA 클럭의 여유가 −0.009 ns다(GEMM +0.010, HP +0.473, `CHK Y219 cells 0 nets 0`). 모자란 경로는 하나이고 FIFO와 상관없는 `load_0` 안의 경로다(`w_x_reg`, LUT 6단). 보드에서는 돌았지만 닫힌 판이 아니다.
- 입력 LOAD + STORE가 겹치는 경우는 `_wc512`보다 7 % 느리다(1239.8 → 1328.1 us). 모델 시간에는 보이지 않는다.

**403 MHz에서 닫으려던 시도와 386 MHz 판.**

| 시도 | EVTA 클럭 여유<br>(ns) | 결과 |
|---|---|---|
| `_tc` 배치에서 incremental (위의 판) | −0.009 | 보드에서 돎, 닫히지 않음 |
| 그 결과에서 다시 incremental | −0.009 | 그대로 |
| `_wc512` 배치에서 incremental | −0.018 | 닫히지 않음 |
| FIFO를 HP 쪽에 둔 첫 `_tcf` 배치에서 | −0.910 | 닫히지 않음 |
| 배선 뒤 `place_design -post_place_opt` | −0.022 | GEMM 클럭이 깨짐, 버림 |
| **같은 배치, EVTA 클럭만 한 칸 낮춤**<br>(MMCM O0 2.875 → 3.0: 386.3 / 579.4 MHz) | **+0.098** | **닫힘** (GEMM +0.010, HP +0.473) |

- 386 MHz 판: `vtahw_..._st03j_sr_sp_wc512_tcf_386mhz_g580_bn_k2_o2pkh_grqa_rq.bin`. GEMM 클럭은 그대로다.
- 일곱 모델의 conv 출력 dump가 `_wc512`와 같다. 아홉 모델 rc 0.

| 모델 | `_wc512`<br>1장 (ms) | `_tcf` 386 MHz<br>1장 (ms) | 차이<br>(%) | fps | DPU S 대비<br>(%) |
|---|---|---|---|---|---|
| Resnet50Tv | 10.074 | 10.122 | +0.5 | 98.8 | 124 |
| ResNet101 (TF-slim) | 18.779 | 18.893 | +0.6 | 52.9 | 112 |
| ResNet152 (TF-slim) | 26.319 | 26.466 | +0.6 | 37.8 | 118 |
| Resnet50 (Caffe2) | 10.045 | 10.095 | +0.5 | 99.1 | – |
| Resnet18 | 4.110 | 4.120 | +0.2 | 242.7 | – |
| MobileNetV2Tf | 4.434 | 4.514 | +1.8 | 221.5 | – |
| MobileNetV2 | 4.430 | 4.511 | +1.8 | 221.7 | – |
| VGG16 CIFAR-10 | 1.877 | 1.876 | 0.0 | 533.0 | – |
| DeiT-tiny | 67.01 | 67.03 | 0.0 | 14.9 | – |

- **타이밍이 닫힌 판 가운데 Resnet 쪽은 `_tcf` 386 MHz가 `_tc` 403 MHz보다 빠르다**(Resnet50Tv 10.122 대 10.242 ms). MobileNetV2는 EVTA 클럭에 더 묶여 `_tc`(4.472)가 조금 빠르다.
- 남은 일: `load_0`의 그 경로에 레지스터를 넣거나 배치를 달리해 `_tcf`를 403 MHz에서 닫는 것. 닫히면 `_wc512`와 같은 속도에 LUT가 10,117개 적은 판이 된다.


### 7.8 `_tcf`를 403 MHz에서 닫음: load 회로의 비교에서 덧셈 빼기

- **모자라던 경로:** `load_dma.v`의 writer에서 `w_x` → (`w_x + 1 == 줄 길이`) → `w_x`의 reset. LUT 6단, −0.009 ns였다.
- **고친 것:** `w_x1 = w_x + 1`, `w_row1 = w_row + 1`을 레지스터로 따로 둔다. 줄 끝 / 명령 끝의 비교가 `w_x1 == 한계`가 되어 덧셈이 빠진다. 동작은 같다.
- **확인:** `rtl/tb/run_load_dma.sh` 3개 seed, `run_load_dma2p.sh` 6개 seed(IP2 0 / 1, WCLIP) 모두 오류 0.
- **배치와 배선:** 앞의 `_tcf` 결과(−0.009 ns)를 기준으로 incremental. 여유 EVTA +0.006, GEMM +0.010, HP +0.473 ns, `CHK Y219 cells 0 nets 0`. 클럭 403.07 / 579.4 MHz.
- bitstream `vtahw_..._st03j_sr_sp_wc512_tcf_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin`, 보관 dir `bit/evta_single_..._wc512_tcf_..._261218/`.

| 자원 | `_wc512` | `_tcf` (닫힌 판) | DPU B4096 | `_tcf` / DPU<br>(%) |
|---|---|---|---|---|
| LUT | 69,535 | **59,354** | 53,540 | 111 |
| BRAM36 | 239 | 243 | 257 | 95 |
| DSP | 605 | 605 | 562 | 108 |
| FF | 94,299 | 81,627 | – | – |

| 모델 | `_wc512`<br>1장 (ms) | `_tcf`<br>1장 (ms) | 차이<br>(%) | `_tcf`<br>fps | DPU S 대비<br>(%) |
|---|---|---|---|---|---|
| Resnet50Tv | 10.074 | 10.054 | −0.2 | 99.5 | 124 |
| ResNet101 (TF-slim) | 18.779 | 18.780 | 0.0 | 53.2 | 113 |
| ResNet152 (TF-slim) | 26.315 | 26.336 | +0.1 | 38.0 | 119 |
| Resnet50 (Caffe2) | 10.044 | 10.025 | −0.2 | 99.8 | – |
| Resnet18 | 4.110 | 4.101 | −0.2 | 243.8 | – |
| MobileNetV2Tf | 4.434 | 4.432 | 0.0 | 225.6 | – |
| MobileNetV2 | 4.433 | 4.429 | −0.1 | 225.8 | – |
| VGG16 CIFAR-10 | 1.877 | 1.873 | −0.2 | 533.9 | – |
| DeiT-tiny | 67.05 | 67.04 | 0.0 | 14.9 | – |

- 번갈아 3번 잰 평균. 일곱 모델의 conv 출력 dump가 `_wc512`와 같다(정확도 그대로). 아홉 모델 rc 0.
- **`_wc512`와 같은 속도에 LUT가 10,181개 적다.** **single `SYS_BIN`을 이 판으로 바꿨다**(`run_all.sh`, `collect_hw_bundles.py`, tag `hw-single-tcf-261218`). 실행 파일은 `_wc512`의 것 그대로다.
- 386 MHz로 낮춘 판은 이 판이 닫혔으므로 쓰지 않는다(보드에서 `.bin`을 지웠다).

## 8. compute(20,142 LUT)의 안: 무엇이 큰가

**무엇.** 다음 LUT 후보인 compute를 RTL로 바꾸기 전에, 배선 뒤 설계(`_tc`의 `t_incr.dcp`)에서 compute의 LUT가 어디에 있는지 나눠 본 것이다. 결론은 "compute의 88 %가 ALU의 16 lane 데이터 경로이고, 그 경로가 두 벌 있다"이다.

**어떻게 쟀나.** `report_utilization -hierarchical -hierarchical_depth 9 -cells vta_i/compute_0`로 하위 모듈을 폈다. 본체(하위 모듈에 들지 않은 14,440 LUT)는 HLS가 한 덩어리로 만들므로, LUT cell의 이름(그 LUT가 만드는 레지스터의 이름이 붙는다)으로 묶었다.

### 8.1 하위 모듈

| 부분 | LUT | 몫<br>(%) | 하는 일 |
|---|---|---|---|
| 본체 | 14,440 | 72 | 아래 §8.2 |
| `alu_reg<int8>` 16개 | 2,403 | 12 | lane마다 out으로 가는 8 bit(requantize의 끝)의 레지스터 단 |
| `alu_reg<int32>` 16개 | 1,291 | 6 | lane마다 acc 값의 레지스터 단 |
| 곱셈기 주변 32개 (`compute_mul_32s`) | 1,024 | 5 | ALU MUL immediate (DSP 32개의 앞뒤) |
| AXI 읽기 포트 둘 (uop, acc / bias LOAD) | 1,038 | 5 | 592 + 446 |
| 그 밖 (uop 전달 레지스터, 레지스터 버스, reset) | 366 | 2 | 164 + 120 + 82 |

### 8.2 본체 14,440 LUT를 만드는 신호별로

| 묶음 (LUT가 만드는 레지스터) | LUT | 뜻 |
|---|---|---|
| `dst_tensor_*` | 8,661 | ALU 결과: 연산 고르기(ADD / MIN / MAX / SHR / MUL), requantize 결과를 acc로(`rq_acc`) |
| `ashr_*` | 3,429 | 산술 오른쪽 shift (ALU SHR, requantize의 shift) |
| `select_*` | 1,441 | 고르기 (clip, MIN / MAX) |
| `add_*`, `sub_*` | 906 | 덧셈 (ADD, 반올림, 주소) |
| `icmp_*` | 777 | 비교 (MIN / MAX, clip, loop 끝) |
| `acc_mem` 쓰기 데이터 | 512 | 두 loop의 결과를 acc 메모리로 모으기 |
| `shl_*` | 260 | 왼쪽 shift (음수 shift) |
| 제어 (uop 번호, 상태, 주소, token) | 약 700 | 명령 해석과 loop 제어 |

- **ALU의 lane 경로가 약 17.8k다**(본체에서 제어를 뺀 13.7k + `alu_reg` 3.7k + 곱셈기 주변 1.0k 가운데 lane에 드는 것). compute의 88 %다.
- **명령 해석과 제어는 700개쯤, AXI 포트는 1.0k다.** uop / acc LOAD만 RTL로 바꾸는 것은 1k 아래로밖에 줄지 않는다. 앞에서 "본체 밖 5.7k가 AXI 포트"라고 본 것은 틀렸다(대부분 `alu_reg`다).

### 8.3 왜 큰가: ALU 경로가 두 벌이다

`vta.cc`의 `alu()`는 `_amul` 판에서 loop 둘을 따로 만든다.

| loop | 언제 | II | lane마다 있는 것 |
|---|---|---|---|
| immediate loop (`ALU_IMM_UOP`) | 피연산자가 immediate | 1 | ADD / MIN / MAX / SHR + MUL + requantize + `rq_acc` |
| vector loop (`READ_ALU_UOP`) | 피연산자가 acc의 다른 entry | 2 | ADD / MIN / MAX / SHR + requantize |

- 16 lane × 32 bit의 연산기, shift 회로, requantize가 loop마다 한 벌씩 있다. 한 번에 한 loop만 돈다.
- 어느 loop의 것이 몇 개인지는 이름으로 나뉘지 않는다(shift 3,429개가 `ashr_ln808` 한 이름이다). 두 loop의 내용이 거의 같으므로 반쯤씩으로 본다.

### 8.4 줄이는 길 (어림, 아직 만들지 않음)

| 길 | 줄어드는 LUT<br>(어림) | 일 | 위험 |
|---|---|---|---|
| ALU를 RTL로: lane 경로 한 벌을 두 종류의 명령이 같이 쓴다. SHR과 requantize가 shift 회로 하나를 쓴다 | 8 – 10k | 큼 (명령 해석, uop / acc LOAD까지 같이) | 403 MHz 타이밍, vector 명령의 읽기 두 번(II 2) |
| HLS 그대로 두 loop를 하나로 (`ALUBC=1`의 slot loop처럼) | 모름 | 중간 | `_amul_bc`를 만들었을 때 HLS 추정은 오히려 +1.1k였다(broadcast 레지스터가 더해짐) |
| uop / acc LOAD만 RTL로 | 1k 아래 | 작음 | – |

- DPU와의 차이는 `_tcf` 기준 5.9k다. **첫째 길만이 그 차이를 메울 크기다.**
- 단계로 나누면: ① RTL ALU의 lane 하나를 만들어 합성 크기를 본다(lane당 500 LUT 아래면 8k 아래) → ② 16 lane과 제어 → ③ 시뮬레이션(`sim/run_cosim.sh`의 임의 명령을 기준 모델과 비교) → ④ 보드.

## 9. RTL ALU의 lane 하나: 합성 크기 (통째로 만들기 전의 시험)

**무엇.** compute의 ALU를 RTL로 옮기기 전에 lane 하나(`rtl/alu_lane.v`)를 써서 혼자 합성해 본 것이다. 아직 설계에 넣지 않았고 시뮬레이션도 하지 않았다. 크기만 본다.

- **lane이 하는 일(`vta.cc`의 `alu_lane()` + MUL immediate + `requant()` + `rq_acc`와 같은 산술):** MIN / MAX / ADD / SHR(음수면 왼쪽 shift) / x × imm, 그 결과의 requantize(반올림, shift, clip), requantize 결과를 acc로.
- **합성:** Vivado 2020.1 `synth_design -mode out_of_context` + `opt_design`, xczu9eg, 클럭 2.481 ns(403 MHz). 레지스터 4단.

| 대상 | shift 회로 | LUT | FF | DSP | 합성 뒤 여유<br>(ns) |
|---|---|---|---|---|---|
| lane 1개 | SHR과 requantize 따로 | 694 | 222 | 2 | −0.035 |
| lane 1개 | 하나를 같이 씀 | 568 | 228 | 2 | −0.293 |
| 16 lane | 따로 | 10,764 | 3,498 | 32 | −0.060 |
| 16 lane | 같이 씀 | 8,263 | 3,648 | 32 | −0.293 |

- **lane은 어림(400 – 500)보다 크다:** 568 – 694 LUT다. 32 bit 양방향 shift, 반올림 덧셈, clip, 연산 고르기가 lane마다 있다.
- **HLS의 lane과 비슷한 크기다.** 지금 compute의 lane 경로는 두 벌에 약 17.8k, 한 벌에 9k쯤이다. RTL로 써서 줄어드는 것이 아니라 **두 벌을 한 벌로 합쳐서** 줄어든다.
- **shift 하나를 같이 쓰면 16 lane에서 2.5k가 준다.** 조건은 SHR 명령이 자기 requantize shift를 갖지 않는 것이다(clip은 된다). vtalib이 내는 명령이 이 조건을 지키는지 확인해야 쓸 수 있다.
- **타이밍:** 합성 뒤 여유가 조금 모자란다. 레지스터 한 단을 더 넣어야 한다(FF가 늘고 LUT는 거의 그대로).

**RTL compute 전체의 크기 어림.**

| 부분 | LUT (어림) |
|---|---|
| 16 lane (위 표) | 8.3 – 10.8k |
| 명령 해석, loop 제어, uop / acc 주소 | 1.0 – 1.5k |
| uop / acc LOAD, acc 메모리 쓰기 모으기 | 1.0 – 1.5k |
| 합 | 10.3 – 13.8k |

- 지금 20.1k에서 **6.3 – 9.8k가 줄어든다**는 어림이다. DPU와의 차이는 5.8k이므로, shift를 같이 쓰는 쪽이면 메워지고 따로 두는 쪽이면 빠듯하다.
- lane을 더 줄일 곳: 왼쪽 shift를 SHR에서 뺄 수 있는지(음수 shift를 쓰는 모델이 있는지), MIN / MAX를 clip과 합칠 수 있는지. 아직 보지 않았다.

### 9.1 runtime이 실제로 내는 ALU 명령과, 그에 맞춰 줄인 lane

**낱말.** "lane"은 한 명령이 한꺼번에 계산하는 16개 값 가운데 하나의 계산 회로다(acc entry 하나 = 16 채널 × 32 bit). "한 벌"은 그 lane 16개다. §9의 10.76k는 lane 하나가 아니라 **16 lane 한 벌**이다. 지금 HLS compute에는 그 한 벌이 immediate loop와 vector loop에 하나씩, 두 벌 있다. 두 loop는 같은 때에 돌지 않으므로(ALU 명령은 하나씩 실행된다) RTL에서는 한 벌을 두 종류의 명령이 쓴다. 번갈아 쓰는 데 드는 시간은 없다.

**잰 법.** vtalib의 `EVTA_REPLAY_DUMP=<dir>`은 기록된 run마다 EVTA로 보낸 명령을 텍스트로 쓴다(`rec_<id>_<seg>.txt`, 명령 한 줄에 종류와 필드). 기본 판 `_tcf`에서 12개 모델을 돌려 ALU 명령 줄을 연산, immediate 여부, requantize로 묶어 셌다.

| 모델 | MAX<br>(vector) | ADD<br>(vector) | SHR<br>(vector, rq shift 0) | MUL<br>(imm, rq shift > 0) | 그 밖 |
|---|---|---|---|---|---|
| Resnet50Tv / Resnet50 | 0 | 7 | 0 | 7 | 0 |
| Resnet18 | 0 | 1 | 0 | 1 | 0 |
| MobileNetV2Tf / MobileNetV2 | 0 | 4 | 556 / 544 | 4 | 0 |
| ResNet101 / 152 (TF-slim) | 844 | 7 | 0 | 7 | 0 |
| Inception v1 (TF) | 3,799 | 196 | 0 | 4 | 0 |
| GoogLeNet | 3,421 | 3 | 0 | 3 | 0 |
| SqueezeNet 1.1 | 1,116 | 1,859 | 0 | 11 | 0 |
| VGG16 CIFAR-10, DeiT-tiny | 0 | 0 | 0 | 0 | 0 |

- **쓰는 명령은 네 가지뿐이다:** vector MAX(max pool), vector ADD(global average pool의 합 등), vector SHR(depthwise의 채널별 shift), immediate MUL(average pool의 나눗셈).
- **쓰지 않는 것:** MIN, immediate ADD / MAX / SHR, ALU의 `rq_acc`. conv의 requantize와 clip, residual add, 3 × 3 max pool은 이 판에서 GEMM과 store가 한다.
- **shift를 같이 쓰는 조건은 지켜진다:** SHR 명령은 모두 requantize shift가 0이다(clip만). requantize의 shift를 쓰는 것은 MUL뿐이다.
- **왼쪽 shift는 쓰지 않는다:** SHR의 피연산자는 depthwise의 채널별 shift이고 vtalib의 정의가 0 이상이다(`dw_convolution_evta`: "shift int32 per channel (0..31)"). immediate SHR은 없다.
- 이 표는 single 기본 판에서의 것이다. GEMM requantize나 store의 pool이 없는 판(multi4)에서는 ALU가 더 많은 명령을 받는다. RTL ALU는 single 판에만 넣는다.

**줄인 lane의 합성(`rtl/alu_lane.v`, `SHARE=1 NOLEFT=1`).**

| 16 lane | LUT | DSP | 합성 뒤 여유<br>(ns) |
|---|---|---|---|
| shift 따로, 양방향 (§9) | 10,764 | 32 | −0.060 |
| shift 같이, 양방향 (§9) | 8,263 | 32 | −0.293 |
| shift 따로, 오른쪽만 | 9,638 | 32 | −0.456 |
| **shift 같이, 오른쪽만** | **7,057** | 32 | −0.121 |

- lane 하나는 473 LUT다.
- **RTL compute 어림: 16 lane 7.1k + 제어와 LOAD 2 – 3k = 9 – 10k.** 지금 20.1k에서 약 10k가 준다. `_tcf` 59,354에서 49k쯤이 되어 DPU(53,540) 아래가 된다.
- 여유가 모자란 것은 레지스터 한 단으로 푼다.
- 더 줄일 수 있는 것(아직 안 봄): MIN을 빼기, MUL을 immediate 8 bit로(지금 16 bit, DSP 2개씩), requantize의 반올림 방식을 쓰는 것만 남기기.
- **위험:** 왼쪽 shift와 immediate 연산을 빼면 명령어 형식은 같아도 하는 일이 줄어든다. vtalib이 그런 명령을 내는 경로(예: EVTA fc의 반올림, requantize가 없는 판의 conv)를 이 판에서 타지 않는다는 것을 vtalib에서 막아야 한다(판 이름으로 검사).

## 10. RTL compute: 쓰고, 임의 명령 비교 시험으로 확인 (bitstream은 §10.5, 403 MHz는 §10.7)

**무엇을:** HLS compute(20,142 LUT)를 같은 핀, 같은 동작의 RTL(`rtl/compute_rtl.v` + `rtl/alu_lane.v`)로 다시 썼다. 합성 크기는 7,765 LUT다. block design에 넣는 것과 배치 배선, 보드 확인은 다음 단계다.

**설정:** single 기본 판의 구성(`SYSTOLIC=1 ALUMUL=1 RQACC=1 DWU=1 GEMM=2clka OPG=1 BFOLD=1`) 한 가지만 한다. GEMM은 `gemm_2clka`가 하고 compute는 명령을 넘기기만 한다.

### 10.1 하는 일 (HLS `vta.cc compute()`와 같다)

| 명령 | RTL compute가 하는 일 |
|---|---|
| 공통 | 명령이 요구하는 token(l2g / s2g)을 꺼낸다.<br>끝나면 자기 token(g2l / g2s)을 넣는다. |
| GEMM | 168 bit 낱말로 묶어 `gemm_2clka`에 보낸다.<br>보낸 수(`sa_out`)와 쓰는 uop 범위를 센다. |
| uop LOAD | DRAM의 uop을 ALU용 메모리(아래 24 bit)와<br>`gemm_2clka`의 uop 메모리(64 bit)에 쓴다. |
| acc LOAD | pad는 0 entry, 자료는 128 bit beat 넷이 한 entry<br>(`load_pad_2d()`와 같은 순서). |
| ALU | MIN / MAX / ADD / SHR(두 entry 또는 즉시값),<br>즉시값 MUL, out의 requantize, `rq_acc`. |
| FINISH | done 레지스터 = 1. |

- GEMM과 "token이 없고 쓰는 uop 범위 밖인 uop LOAD"를 뺀 모든 명령은 보낸 GEMM이 다 끝날 때까지 기다린다. HLS와 같은 규칙이다.
- acc / out은 HLS 때와 같은 다리(`gemm_2clka`의 요청 / 응답 ring)를 그대로 쓴다. 다리와 GEMM 쪽 RTL은 고치지 않았다.
- **ALU 자료 경로는 16 lane 한 벌이다.** HLS는 loop마다 한 벌씩 두 벌이었다. 즉시값 명령은 한 clock에 한 step, vector 명령은 두 clock에 한 step(src를 읽어 잡아 두고 다음 clock에 dst를 읽는다)으로 HLS와 같은 속도다.
- **shift는 양방향 그대로다**(명령 형식의 뜻이 바뀌지 않는다). shifter는 lane에 하나로, SHR과 requantize가 같이 쓴다(`SHARE=1`).
- AXI 읽기는 16 beat 이하이고 4 KB 경계를 넘지 않는 burst다(`axi_thin`이 전제하는 것과 같다).

**HLS와 다른 점 (쓰는 쪽이 지켜야 하는 것).**

| 항목 | RTL compute | HLS compute |
|---|---|---|
| SHR 명령의 requantize shift | 0이어야 한다 (`SHARE=1`).<br>clip은 된다. | 아무 값 |
| 한 명령 안에서 앞 step이 쓴<br>entry를 다시 읽기 | 16 step 안에서는 안 된다<br>(쓰기가 읽기보다 14 clock,<br>MUL은 16 clock 뒤) | ALU 확장의<br>"17 step 규칙"과<br>같은 종류 |
| acc port B의 쓰기 | acc LOAD의 자료(128 bit)만 | 같다 |

- 12개 모델이 내는 SHR은 모두 requantize shift 0이다(§9.1). vtalib에 이 조건의 검사를 넣는 것은 block design에 넣을 때 같이 한다.
- `SHARE=0`(shifter 따로)으로 만들면 첫 줄의 제약이 없다. LUT가 약 1.2k 더 든다(처음 쓴 판에서 cell 수로 11,382 → 12,567).

### 10.2 임의 명령 비교 시험

**방법:** 기존 시험대 `rtl/tb/tb_g2sys.sv`(compute + `gemm_2clk_bd` + BRAM / AXI 모델)에 HLS compute 대신 RTL compute를 넣고(`RTLC=1`), 같은 임의 프로그램을 C 모델(`vta.cc compute()`)과 돌려 acc 4,096 entry, out 8,192 entry(store port로도 한 번 더), token 수를 비교한다. 생성기 `sim/g2sys_gen.cc`에 이번에 넣은 것:

- `ALU=1`: ALU 명령(MIN / MAX / ADD / SHR / MUL, 즉시값과 vector, 임의의 `rq_*`와 `rq_acc`, loop 2 – 3겹). 앞 `HZ` step이 쓴 entry를 읽지 않는 것만 낸다.
- `PADS=1`: 여러 줄과 pad가 있는 acc LOAD.
- `POP=1`: token을 꺼내는 명령(시험대가 token을 띄엄띄엄 준다).
- `PAR=1`: seed를 동시에 돌린다. `WTAG=`: 작업 폴더를 따로.

**결과 (두 clock 비동기, K2 + O2 + PK + OPG + BF, 명령 80 – 120 GEMM + 그 사이의 LOAD / ALU).**

| 시험 | compute | seed | 결과 |
|---|---|---|---|
| ALU + pad + pop, `HZ=16` | RTL, shifter 같이 | 4 – 15 | 12 / 12 통과 |
| ALU + pad + pop | RTL, shifter 따로 | 1 – 6 | 6 / 6 통과 |
| uop LOAD를 GEMM 옆에서 (`UHALF=1`) | RTL | 21 – 23 | 3 / 3 통과 |
| 다른 clock (1.724 / 2.481 ns) | RTL | 24 – 26 | 3 / 3 통과 |
| GEMM / LOAD만 (전의 시험 그대로) | RTL | 1 – 3 | 3 / 3 통과 |
| ALU + pad, HLS와 같은 프로그램 | RTL | 1 – 3 | 3 / 3 통과 |
| 같은 프로그램 | HLS | 1 – 3 | 3 / 3 통과 |
| **틀려야 하는 경우:** 재사용 거리 3 (`HZ=3`) | RTL | 1 – 3 | 2개 실패 (3, 4 entry),<br>1개는 가까운 재사용이 없었다 |

- 다리의 오류 표시(ring 넘침, port B 쓰기 형식, 응답을 너무 일찍 읽음)는 모든 실행에서 0이다.
- **걸린 clock 수(같은 프로그램, EVTA clock):** HLS 72,764 / 50,822 / 67,707 → RTL 70,298 / 49,032 / 65,715. 2.5 – 3.5 % 적다(명령 하나의 앞뒤 처리가 짧다). ALU가 없는 프로그램은 2 % 적다.
- **아직 안 본 것:** 실제 모델의 재생 dump(생성기의 dump 읽기는 LOAD와 GEMM만 안다), 보드.

### 10.3 합성 크기 (compute만 따로, xczu9eg, 2.481 ns)

| compute | LUT | 그 중 16 lane | FF | BRAM36 | DSP | 합성 뒤 여유<br>(ns) |
|---|---|---|---|---|---|---|
| HLS (지금, 배치 배선 뒤) | 20,142 | 두 벌 ≈ 17.7k | — | — | 32 | — |
| **RTL, shifter 같이, 양방향** | **7,765** | 6,716 | 6,302 | 5.5 | 32 | +0.438 |

- LUT는 Vivado의 utilization 보고서 값이다. §9의 lane 표는 LUT cell을 직접 센 값(carry 앞의 LUT1 등 포함)이라 이 표보다 크게 나왔다. 같은 방법으로 세면 이 판은 9,484다.
- lane 밖(명령 해석, loop, LOAD, 레지스터 버스)은 822 LUT다.
- 처음 쓴 판은 9,086 LUT였다. acc LOAD의 자료를 lane의 출력 레지스터로 넣는 512 bit 선택을 없애고(자료는 port B의 128 bit 쓰기로, 0 entry는 레지스터의 reset으로) 7,765가 됐다.
- **어림:** `_tcf` 59,354 − (20,142 − 7,765) = **약 47.0k LUT (DPU B4096 53,540의 88 %)**. 배치 배선 뒤의 값은 조금 다를 수 있다.
- ALU용 uop 메모리는 24 bit × 8,192(BRAM36 5.5개)다. HLS는 64 bit를 다 두었다.
- 속도 쪽 변화는 없게 만들었다(위 clock 수). 실제 모델의 시간은 보드에서 잰다.

### 10.4 다음

1. block design에 넣기: `vivado.tcl`에 build 선택지(HLS compute 대신 RTL 모듈), `gemm_2clka.xdc`의 경로 이름 확인.
2. vtalib: 이 판의 이름이면 "SHR + requantize shift" 명령을 내지 않는지 검사.
3. 배치 배선(증분), 보드에서 12개 모델의 conv dump와 시간.
4. 그 뒤의 선택지: src가 한 줄 내내 같은 vector 명령(depthwise의 채널별 shift)을 한 clock에 한 step으로(LUT 거의 0), 32 lane(약 +7k LUT, ALU 구간 최대 2배).

### 10.5 bitstream (`CRTL=1`, `_cr`)과 보드 결과

**무엇.** `_wc512_tcf` 판의 HLS compute를 RTL compute로 바꾼 bitstream이다. LUT가 59,354 → 48,473개(−10,881)가 됐고 LUT / BRAM / DSP 모두 DPU B4096 아래다. 15개 모델의 출력이 byte 단위로 같고 시간도 같다.

**RTL에서 바꾼 것 (§10.1 – 10.3의 판에서).** 처음 판은 403 MHz에서 0.46 ns 모자랐고, 쓰는 쪽이 지켜야 하는 조건이 둘 있었다. 셋을 고쳤다.

- **lane마다 제어 레지스터.** 명령의 필드(연산, immediate, requantize 값)와 clear 신호를 lane 안에서 한 번 더 register한다. 처음 판에서는 compute의 명령 레지스터 하나가 16 lane 전체로 퍼지는 경로가 타이밍을 못 맞췄다(배치 뒤 WNS −0.480 → −0.253 ns). src를 잡는 register의 enable도 lane마다 따로 두었다.
- **가까운 재사용은 하드웨어가 기다린다.** 어떤 step이 16 clock 안에 쓰일 entry를 읽으려 하면 그 step과 뒤따르는 step을 쓰기가 도착할 때까지 세운다(`compute_rtl.v`의 `m4` / `stall4`). "16 step 안에 쓴 entry를 다시 읽지 말 것"이라는 조건이 없어졌다. 그런 재사용이 없는 프로그램은 속도가 그대로다.
- **SHR용 shifter를 따로**(`SHARE=0`이 기본). SHR 명령이 requantize shift도 함께 쓸 수 있다(ISA의 모든 조합). lane 16개에 LUT 약 1.2k.

**임의 명령 비교 시험 (고친 RTL, `SHARE=0`).**

| 시험 | seed | 결과 |
|---|---|---|
| ALU + pad + pop, 재사용 거리 16 step 이상 | 1 – 4 | 4 / 4 통과 |
| 같은 것, 재사용 거리 제한 없음(`HZ=0`) | 1 – 6 | 6 / 6 통과 |
| 같은 것, 재사용 거리 3 step 이상(`HZ=3`, 처음 판은 3개 중 2개 실패) | 1 – 3 | 3 / 3 통과 |
| GEMM / LOAD만 | 1, 2 | 2 / 2 통과 |

**bitstream.**

| 항목 | `_wc512_tcf` (HLS compute) | `_wc512_tcf_cr` (RTL compute) | DPU B4096 |
|---|---|---|---|
| LUT | 59,354 | 48,473 | 53,540 |
| FF | 81,627 | 70,772 | – |
| BRAM36 | 243 | 229.5 | 257 |
| DSP | 605 | 593 | 562 |
| compute의 LUT | 20,142 | 9,250 | – |
| EVTA / GEMM clock (MHz) | 403.1 / 579.4 | 398.1 / 572.3 | – |

- DSP는 아직 DPU보다 31개 많다. LUT와 BRAM은 DPU 아래다.
- `_tcf`의 배선 결과(`f_incr.dcp`)를 기준으로 증분 배치 배선했다(cell 재사용 88 %). `CHK Y219 cells 0 nets 0`.
- 403.1 / 579.4 MHz에서는 WNS −0.026 / −0.009 ns로 모자라서 MMCM 배수를 81.125 → 80.125로 낮췄다(398.1 / 572.3 MHz, WNS +0.003 / +0.011 ns, WHS +0.001 ns). 클럭이 1.2 % 낮다.
- 모자란 경로는 compute가 아니라 load / store / 얇은 연결 / GEMM에 흩어져 있다(compute는 lane 안 1개, −0.005 ns). 배치를 다시 찾으면 403 MHz가 될 수 있다(하지 않았다).

**보드 (single EVTA, uint8 입력, 30회, OMP 1).** 같은 실행 파일을 두 bitstream에서 번갈아 쟀다.

| 모델 | `_tcf` 403 MHz (ms) | `_tcf_cr` 398 MHz (ms) | 차이 (%) | conv 출력 dump |
|---|---|---|---|---|
| Resnet50Tv | 10.104 | 10.078 | −0.3 | 같음 |
| Resnet18 | 4.122 | 4.114 | −0.2 | 같음 |
| MobileNetV2Tf | 4.479 | 4.447 | −0.7 | 같음 |
| Resnet50 | 10.061 | 10.033 | −0.3 | 같음 |
| MobileNetV2 | 4.486 | 4.450 | −0.8 | 같음 |
| VGG16 CIFAR-10 | 1.878 | 1.853 | −1.3 | 같음 |
| DeiT-tiny | 67.380 | 66.864 | −0.8 | 같음 |
| TF ResNet101 | 18.860 | 18.764 | −0.5 | 같음 |
| TF ResNet152 | 26.403 | 26.287 | −0.4 | 같음 |
| TF Inception v1 | 12.236 | 12.177 | −0.5 | 같음 |
| GoogLeNet | 11.261 | 11.270 | +0.1 | 같음 |
| torchvision ResNet101 | 17.920 | 17.833 | −0.5 | 같음 |
| torchvision ResNet152 | 25.907 | 25.744 | −0.6 | 같음 |
| SqueezeNet 1.1 | 6.800 | 6.726 | −1.1 | 같음 |
| torchvision VGG16 | 184.227 | 184.661 | +0.2 | 같음 |

- 15개 모두 rc 0, 분류와 신뢰도가 같고, `EVTA_DUMP_CONV` 파일 전체의 md5가 같다. 정확도는 `_tcf`의 값 그대로다.
- 클럭이 1.2 % 낮은데도 시간이 같거나 조금 짧다. RTL compute가 명령 사이에서 쓰는 clock 수가 HLS보다 적어서다(§10.2의 2 – 3.5 %).
- Resnet50Tv 10.078 ms = 99.2 fps = DPU S(79.92 fps)의 124 %.

**만드는 법.**

```bash
# 1) 합성 + opt_design (vivado2020-build 안, 약 20분)
export VTA_IMPL_TO_STEP=opt_design
make bin SYSTOLIC=1 ALUMUL=1 DWU=1 RQACC=1 GEMM=2clka FREQ=403 GFREQ=580 ACCLAT=9 G2ABN=1 DMA=2 LOAD2P=1 INP2P=1 STALT=2 \
    STRES=1 SPOOL=1 K2=1 O2=1 PK=1 GRQA=1 OPG=1 BFOLD=1 WCUT=1 THINC=2 CRTL=1 IMPL_STRATEGY=Performance_ExtraTimingOpt
# 2) _tcf의 f_incr.dcp를 기준으로 증분 배치 배선 (약 55분)
vivado -mode batch -source scripts/incr_impl.tcl -tclargs <_cr dir>/vta.runs/impl_1/vta_wrapper_opt.dcp <_tcf dir>/f_incr.dcp c2_incr TimingClosure
# 3) 두 클럭을 함께 낮춰 bitstream (<_cr dir>/mclk.tcl: MMCM CLKFBOUT_MULT_F), .bin으로
vivado -mode batch -source mclk.tcl -tclargs c2_incr.dcp c2_398 80.125
python3 vtabundles_xcmpl/hwtest/bit2bin.py c2_398.bit vtahw_..._wc512_tcf_cr_398mhz_g572_bn_k2_o2pkh_grqa_rq.bin
# 보드: 지금 실행 파일 그대로
sudo sh -c "env BIN=vtahw_..._wc512_tcf_cr_398mhz_g572_bn_k2_o2pkh_grqa_rq.bin hw/script/run_prof.sh -s _pcsys -n 30 Resnet50TvTest"
```

- 398 MHz 시험판의 `.bin`은 보드 `/lib/firmware`에서 지웠다(12-19, 403 MHz의 `_cr_fr`가 대신한다). 빌드 dir의 checkpoint `c2_incr.dcp`는 host에 있다. `mclk.tcl`은 빌드 dir에만 있는 한 번 쓴 스크립트이고, 같은 일을 git의 `scripts/y219route/flow/retarget.tcl`(multi4 tree)이 한다.
- `CRTL=1`은 `THINC`, `GEMM=2clka`, `OPG=1`, `BFOLD=1`과 함께만 된다(`vivado.tcl`이 검사). block design의 cell 이름은 `compute_0` 그대로이고 모듈은 `rtl/compute_rtl_bd.v`다.
- vtalib과 실행 파일은 바꾸지 않았다.

### 10.6 LUT가 10k 줄었는데 왜 403 MHz가 더 어려웠나: 가장 긴 경로들

**답: 남은 경로는 LUT 수나 배선 혼잡이 아니라 거리(BRAM / DSP 열까지의 배선 길이)로 정해지고, 기준 판 `_tcf`가 이미 여유 0.006 ns로 닫힌 판이었다.** compute의 LUT가 줄어도 그 경로들은 짧아지지 않고, 증분 배치가 옮긴 cell 몇 개가 몇 ps씩 잃으면 바로 음수가 된다.

**여유(slack: 클럭 주기에서 경로 지연을 뺀 값, 음수면 실패) 분포.** 403.07 / 579.4 MHz, 배선 뒤. `scripts/timing_paths.tcl`로 뽑았다(명령은 이 절 끝).

| 여유가 이 값보다 작은 끝점 수 | `_tcf` EVTA 클럭 | `_tcf` GEMM 클럭 | `_tcf_cr` EVTA 클럭 | `_tcf_cr` GEMM 클럭 |
|---|---|---|---|---|
| 0 ns (실패) | 0 | 0 | 18 | 22 |
| 0.010 ns | 1 | 0 | 43 | 65 |
| 0.030 ns | 20 | 60 | 169 | 230 |
| 0.050 ns | 97 | 254 | 397 | 547 |
| 0.100 ns | 805 | 1,516 | 1,344 | 1,976 |

- `_tcf`도 0.05 ns(주기의 2 – 3 %) 안에 350개의 끝점이 몰려 있다. 그동안 클럭을 닫히는 끝까지 올려 왔기 때문이다.
- `_tcf_cr`의 최악은 −0.026 ns이고 나머지 39개는 −0.009 ns 이내다. 실패의 크기는 주기의 1 % 이하다.

**`_tcf_cr`의 가장 긴 경로.**

| 클럭 | 여유<br>(ns) | 시작 → 끝 | 논리<br>단 수 | 논리 지연<br>(ns) | 배선 지연<br>(ns) | 증분 배치에서 |
|---|---|---|---|---|---|---|
| EVTA | −0.026 | `axi_thin` `s_v` → 읽기 FIFO `axi_rf1`의 BRAM enable | 7 | 0.511 | 1.431 | 시작 cell을 옮김 |
| EVTA | −0.008 | load `cur` → `rem` (남은 길이 계산) | 11 | 0.853 | 1.484 | 끝 cell을 옮김 |
| EVTA | −0.008 | store `arvalid` → `rrow_addr` / `row_addr`의 enable (5개) | 3 | 0.315 | 1.959 | 그대로 |
| EVTA | −0.006 | load `wst` → `axi_thin` `hv` / `flo` (9개) | 6 | 0.523 | 1.732 | 둘 다 옮김 |
| EVTA | −0.005 | compute lane 6 `q4` → `d` (새 회로의 유일한 실패) | 5 | 0.704 | 1.626 | 새 cell |
| GEMM | −0.009 | `rmw` `ra9` → acc BRAM 주소 | 1 | 0.202 | 1.127 | 그대로 |
| GEMM | −0.009 | acc BRAM 출력 → `rmw1` `p3` | 2 | 0.329 | 0.907 | 그대로 |
| GEMM | −0.009 | `qrb` → `x` / `ib` (요청 ring 읽기) | 1 | 0.224 | 1.321 | 시작 cell을 옮김 |
| GEMM | −0.008 | `rmw` `q4` → acc BRAM 쓰기 enable | 2 | 0.252 | 1.020 | 그대로 |

- **배선 지연이 경로의 62 – 86 %다.** GEMM 클럭의 실패는 모두 논리 1 – 2단이다. LUT를 줄일 것이 없는 경로이고, 레지스터와 BRAM 사이의 거리가 지연의 대부분이다. BRAM과 DSP는 칩의 정해진 열에만 있어서 논리가 줄어도 가까워지지 않는다.
- **혼잡은 없다.** `report_design_analysis -congestion`에 level 5 이상의 혼잡 창이 하나도 없다. 배선 자원이 모자라서가 아니다.
- **실패한 40개 가운데 새 compute의 것은 1개(−0.005 ns)다.** 나머지는 바뀌지 않은 load / store / `axi_thin` / GEMM이다. 증분 배치는 cell의 86.6 %를 `_tcf`의 자리에 두었고 13.4 %를 새로 놓았는데, 새 compute의 lane들이 acc BRAM 가까이(GEMM의 레지스터와 같은 자리, 예: `SLICE_X58Y183`)에 놓이면서 그 둘레의 기존 cell과 배선이 조금씩 밀렸다. 여유가 0.006 – 0.03 ns였던 경로가 그만큼을 잃었다.
- **timing 불확실성 0.10 ns가 주기(GEMM 1.726 ns)의 6 %다.** 클럭 jitter 값으로 모든 경로에서 똑같이 빠진다.

**다시 뽑는 명령** (`vivado2020-build` 안, 빌드 dir에서; checkpoint를 읽기만 한다, 약 5분).

```bash
X=<tree>/vta-hw-zcu102-systolic/hardware/xilinx
vivado -mode batch -nojournal -log ta_cr.log  -source $X/scripts/timing_paths.tcl -tclargs c2_incr.dcp cr           # _cr 빌드 dir
vivado -mode batch -nojournal -log ta_tcf.log -source $X/scripts/timing_paths.tcl -tclargs <_tcf dir>/f_incr.dcp tcf
grep '^TA' ta_cr.log ta_tcf.log      # 클럭별 "endpoints with slack < x : n" 여섯 줄, 그 뒤 가장 긴 경로 12개
less ta_cr.cong.rpt                  # 혼잡 창
```

**정리.** LUT 수는 "들어가느냐"와 혼잡에 영향을 주고, 클럭은 가장 긴 경로 몇십 개가 정한다. 이 설계의 가장 긴 경로는 BRAM 둘레의 배선 길이로 정해져 있어 LUT를 줄여도 그대로다. 다만 줄어든 크기는 배치를 처음부터 다시 할 때 도움이 됐다(§10.7).

### 10.7 403 MHz로 닫기: 배치를 여러 방식으로

`_cr`과 `_cr_fr`(§11) netlist를 방식만 바꿔 여러 개 동시에 배치 배선했다. 목표 클럭은 모두 403.07 / 579.4 MHz다.

| netlist | 방식 | EVTA 클럭<br>여유 (ns) | GEMM 클럭<br>여유 (ns) | 닫힘 |
|---|---|---|---|---|
| `_cr` | 증분, 기준 `_tcf` (§10.5) | −0.026 | −0.009 | × |
| `_cr` | 위 결과에서 가장 긴 경로의 cell만 다시 놓기 (`place_design -post_place_opt`) | −0.536 (중단) | – | × |
| `_cr` | 증분 한 번 더, 기준이 위 결과, 0.03 ns 엄격한 목표 | −0.026 | −0.009 | × |
| `_cr` | 증분, compute 밖의 cell 113,960개를 `_tcf` 자리에 고정 | −0.163 | +0.005 | × |
| `_cr` | 위 + 0.03 ns 엄격한 목표 | −0.212 | +0.002 | × |
| `_cr_fr` | 증분, 기준 `_tcf` | +0.007 | −0.019 | × |
| `_cr_fr` | 증분, 기준 `_cr` 결과 | −0.009 | 0.000 | × |
| `_cr_fr` | 증분, GEMM의 cell 78,384개만 `_tcf` 자리에 고정 | +0.009 | 0.000 | ○ |
| `_cr_fr` | 처음부터, placer `ExtraTimingOpt` | +0.009 | 0.000 | ○ (12-19 오전에 쓴 것) |
| `_cr_fr` | 처음부터, `EarlyBlockPlacement` | +0.049 | 0.000 | **○ (지금 쓰는 것)** |
| `_cr_fr` | 처음부터, `Explore` | +0.002 | −0.039 | × |
| `_cr_fr` | 처음부터, `AltSpreadLogic_high` | +0.015 | −0.067 | × |
| `_cr_fr` | 처음부터, `ExtraNetDelay_low` | +0.049 | −0.081 | × |
| `_cr_fr` | 처음부터, `ExtraPostPlacementOpt` | +0.012 | −0.082 | × |
| `_cr_fr` | 처음부터, `AltSpreadLogic_medium` | +0.004 | −0.117 | × |
| `_cr_fr` | 처음부터, `ExtraNetDelay_high` | +0.024 | −0.073 | × |

- **처음부터 배치한 것 여덟 가운데 둘이 닫혔다.** HLS compute가 있던 `_sp` 판에서는 같은 방법 여덟 개의 최고가 384 / 552 MHz였다(resnet50_optimization.md §5.22). LUT가 22k 적어진 효과다.
- **전부 고정하면 더 나쁘다.** compute 밖을 `_tcf` 자리에 묶으면 GEMM 클럭은 닫히지만(+0.005), 새 compute가 남은 빈자리에 끼워져 EVTA 클럭이 −0.16 ns가 된다. GEMM만 묶고 나머지를 풀어 주면 닫힌다.
- **모든 닫힌 판에서 GEMM 클럭의 여유가 0.000 ns다.** GEMM 클럭 580 MHz가 이 구조의 끝이다. EVTA 클럭은 여유가 가장 큰 판(+0.049)에서도 MMCM의 다음 단계(421 MHz)에는 0.058 ns 모자란다.
- 닫힌 셋 모두 `CHK Y219 cells 0 nets 0`이다.
- **닫힌 셋 가운데 `EarlyBlockPlacement` 배치를 쓴다.** EVTA 클럭의 여유가 가장 크다(+0.049 대 +0.009 ns). hold 여유도 크다(WHS 0.007 대 0.001 ns). GEMM 클럭은 셋 다 0.000 ns다. 처음에는 먼저 끝난 `ExtraTimingOpt` 배치를 보드에서 시험해 썼고, 같은 날 `EarlyBlockPlacement` 배치도 15개 모델로 시험해 바꿨다(§11). 두 배치의 출력 byte와 시간은 같다.

**다시 돌리는 명령.**

```bash
X=<tree>/vta-hw-zcu102-systolic/hardware/xilinx; D=<_cr_fr 빌드 vivado dir>
# 처음부터, placer directive 8개를 동시에 (host에서; Vivado 8개, 1 – 1.5시간). 끝나면 directive마다 클럭별 여유와 Y219 검사를 한 줄씩 낸다
$X/scripts/place_variants.sh $D
$X/scripts/place_variants.sh $D EarlyBlockPlacement ExtraTimingOpt          # 닫힌 둘만
# 증분 (vivado2020-build 안, $D에서): 기준 checkpoint, 결과 이름, directive, [고정할 cell 패턴], [EVTA 클럭의 엄격한 목표 ns]
vivado -mode batch -nojournal -log fe.log  -source $X/scripts/incr_impl.tcl -tclargs vta.runs/impl_1/vta_wrapper_opt.dcp <_tcf dir>/f_incr.dcp fe TimingClosure
vivado -mode batch -nojournal -log fh1.log -source $X/scripts/incr_impl.tcl -tclargs vta.runs/impl_1/vta_wrapper_opt.dcp <_tcf dir>/f_incr.dcp fh1 TimingClosure 'vta_i/gemm_sa_0/*'
grep '^CHK' s_*.log fe.log fh1.log     # "CHK clk_out1_... WNS" = EVTA 클럭, "clk_out2_..." = GEMM 클럭, "CHK Y219 cells 0 nets 0"
```

- 표의 증분 줄들은 빌드 dir의 한 번 쓴 스크립트(`incr_fix.tcl`, `incr_fixg.tcl`, `incr_oc.tcl`)로 돌렸다. 그 내용을 `incr_impl.tcl`의 다섯째 / 여섯째 인자로 옮겼고, 옮긴 뒤에는 다시 돌리지 않았다.
- 같은 checkpoint와 directive로 다시 돌려 같은 여유가 나오는지는 확인하지 않았다(Vivado 2020.1, 기본 thread 8로 돌렸다).

**닫힌 두 배치의 여유 분포** (`scripts/timing_paths.tcl`, §10.6의 명령에 `s_EarlyBlockPlacement.dcp` / `s_ExtraTimingOpt.dcp`).

| 여유가 이 값보다 작은 끝점 수 | `EarlyBlockPlacement`<br>EVTA 클럭 | `EarlyBlockPlacement`<br>GEMM 클럭 | `ExtraTimingOpt`<br>EVTA 클럭 | `ExtraTimingOpt`<br>GEMM 클럭 |
|---|---|---|---|---|
| 0 ns (실패) | 0 | 0 | 0 | 0 |
| 0.010 ns | 0 | 38 | 1 | 21 |
| 0.030 ns | 0 | 153 | 25 | 109 |
| 0.050 ns | 1 | 299 | 40 | 291 |
| 0.100 ns | 110 | 1,240 | 119 | 1,204 |

- `EarlyBlockPlacement` 배치는 EVTA 클럭에서 0.049 ns보다 여유가 작은 끝점이 없다. 가장 긴 경로는 `axi_thin` → 읽기 FIFO의 BRAM(논리 7단, 배선 1.465 ns)이다.
- GEMM 클럭은 두 배치가 같은 모양이다. 0.01 ns 안에 21 – 38개가 있고 가장 긴 경로는 acc BRAM 둘레의 논리 1 – 3단이다(§10.6과 같은 경로들).

## 11. fetch도 RTL로 (`FRTL=1`, `_fr`): HLS 블록이 없는 판

**한 일.** 남은 HLS 블록 fetch(명령을 읽어 load / compute / store의 queue로 나눔)를 `rtl/fetch_rtl.v`로 다시 썼다. `CRTL=1 FRTL=1 DMA=2`이면 fetch, load, compute, store, GEMM이 모두 Verilog이고 bitstream 빌드에 HLS 단계가 없다(`Makefile`의 `NO_HLS`: `vivado_hls`를 돌리지 않고 `src/vta.cc`를 컴파일하지 않는다).

| 블록 | 앞 판 | 지금 | 파일 |
|---|---|---|---|
| fetch | HLS | Verilog | `rtl/fetch_rtl.v` (+ `fetch_rtl_bd.v`) |
| load | Verilog | Verilog | `rtl/load_dma.v` |
| compute | HLS → Verilog (§10) | Verilog | `rtl/compute_rtl.v`, `alu_lane.v` |
| store | Verilog | Verilog | `rtl/store_dma.v`, `store_dma_alt.v` |
| GEMM | Verilog | Verilog | `rtl/gemm_2clka.v`, `gemm_sa.v` 등 |
| 연결 | Verilog + Xilinx IP | 같음 | `rtl/axi_thin.v`, clock converter, 읽기 FIFO |

- `src/vta.cc`는 지우지 않았다. 다른 구성(multi4, HLS compute 판)의 빌드와, RTL 시험의 기준 모델(`sim/g2sys_gen.cc`가 C로 계산한 정답과 RTL을 비교)로 쓴다.

**fetch_rtl이 하는 일.**

- 레지스터는 HLS 판과 같다: 0x00 제어(bit 0 start, 1 done, 2 idle, 3 ready), 0x10 명령 수, 0x18 명령 주소. 드라이버(vtalib)는 그대로다.
- 분배 규칙도 같다: STORE → store queue, inp / wgt의 LOAD → load queue, 나머지 → compute queue.
- **다른 점 하나:** 32개짜리 버퍼(LUT RAM)에 burst 전체가 들어갈 자리가 있을 때만 읽기 burst(최대 16개, 512 byte 경계를 넘지 않음)를 낸다. 그래서 fetch는 읽기 data를 항상 바로 받는다. HLS 판은 queue가 차면 `axi_thin`의 공용 읽기 채널에 자기 data를 세워 두었고, 그동안 뒤따르는 compute의 uop 읽기가 기다렸다.

**시험.** `rtl/tb/run_fetch.sh`(`tb_fetch.sv`): 임의 명령 프로그램 12개(명령 수 0, 1, 16, 17, 1 – 3,000)를 이어서 돌리고, 읽기 지연과 세 queue의 막힘을 임의로 주어 queue별 순서와 내용을 비교한다. seed 1 – 5 모두 PASS.

**자원 (배선 뒤, 403.07 / 579.4 MHz).**

| 항목 | `_tcf`<br>(HLS compute, fetch) | `_tcf_cr`<br>(398 MHz) | `_tcf_cr_fr` | DPU B4096 | `_cr_fr` / DPU<br>(%) |
|---|---|---|---|---|---|
| LUT | 59,354 | 48,473 | 47,731 | 53,540 | 89 |
| FF | 81,627 | 70,772 | 67,991 | – | – |
| BRAM36 | 243 | 229.5 | 225.5 | 257 | 88 |
| DSP | 605 | 593 | 593 | 562 | 106 |
| fetch의 LUT | 1,782 | 같음 | 375 | – | – |
| compute의 LUT | 20,142 | 9,250 | 9,280 | – | – |
| 여유 (ns)<br>EVTA / GEMM 클럭 | +0.006 / +0.010 | (398 MHz) | +0.049 / 0.000 | – | – |
| hold 여유 (ns) | – | +0.001 | +0.007 | – | – |

- `_tcf_cr_fr` 열은 지금 쓰는 `EarlyBlockPlacement` 배치의 값이다. 같은 netlist의 `ExtraTimingOpt` 배치는 LUT 47,856, FF 67,334, 여유 +0.009 / 0.000 ns다(배치 뒤의 최적화가 달라 LUT가 125개 다르다).
- 전체 LUT는 `_cr`에서 742개 줄었다(fetch에서 1,407개가 줄고, 처음부터 한 배치의 후처리가 레지스터 복제 등으로 다른 곳에서 늘렸다).
- 다시 뽑기: `scripts/write_bit.tcl`이 `<out>.utilization.rpt`(전체)와 `<out>.hier_util.rpt`(블록별)를 쓴다. 여유는 `grep '^CHK' s_EarlyBlockPlacement.log`.

**보드 (single EVTA, uint8 입력, 30회, OMP 1).** 같은 실행 파일을 두 bitstream에서 번갈아 쟀다(`hwtest/bit_compare.sh`). 지금 쓰는 `EarlyBlockPlacement` 배치의 값이다.

| 모델 | `_tcf` (ms) | `_tcf_cr_fr` (ms) | 차이 (%) | fps | conv 출력 dump |
|---|---|---|---|---|---|
| Resnet50Tv | 10.104 | 9.971 | −1.3 | 100.3 | 같음 |
| Resnet18 | 4.122 | 4.074 | −1.2 | 245.5 | 같음 |
| MobileNetV2Tf | 4.486 | 4.395 | −2.0 | 227.5 | 같음 |
| Resnet50 | 10.061 | 9.924 | −1.4 | 100.8 | 같음 |
| MobileNetV2 | 4.481 | 4.389 | −2.1 | 227.8 | 같음 |
| VGG16 CIFAR-10 | 1.878 | 1.846 | −1.7 | 541.7 | 같음 |
| DeiT-tiny | 67.052 | 66.852 | −0.3 | 15.0 | 같음 |
| TF ResNet101 | 18.856 | 18.573 | −1.5 | 53.8 | 같음 |
| TF ResNet152 | 26.401 | 25.957 | −1.7 | 38.5 | 같음 |
| TF Inception v1 | 12.235 | 12.028 | −1.7 | 83.1 | 같음 |
| GoogLeNet | 11.258 | 11.065 | −1.7 | 90.4 | 같음 |
| torchvision ResNet101 | 17.920 | 17.660 | −1.5 | 56.6 | 같음 |
| torchvision ResNet152 | 25.866 | 25.424 | −1.7 | 39.3 | 같음 |
| SqueezeNet 1.1 | 6.789 | 6.677 | −1.6 | 149.8 | 같음 |
| torchvision VGG16 | 184.318 | 183.976 | −0.2 | 5.4 | 같음 |

- 15개 모두 rc 0, 분류와 신뢰도가 같고 `EVTA_DUMP_CONV` 파일 전체의 md5가 같다. 정확도는 `_tcf`의 값 그대로다(Resnet50Tv float 76.15 → int8 75.29 %).
- **Resnet50Tv 줄:** 비교 실행의 값은 10.041 ms였다. 끝난 뒤 이 판을 싣고 30회를 세 번 더 재니 9.975 / 9.971 / 9.968 ms여서 가운데 값을 적었다. `ExtraTimingOpt` 배치에서 잰 값도 9.979 ms였다. 다른 14개 모델은 두 배치의 값이 0.4 % 안에서 같다(같은 netlist, 같은 클럭이므로 같아야 한다).
- 같은 클럭에서 0.2 – 2.1 % 짧다. RTL compute가 명령 사이에 쓰는 clock 수가 HLS보다 적어서다(§10.2).
- Resnet50Tv 9.971 ms = 100.3 fps = 820 GOPS(8.178 GOP × fps) = DPU S(79.92 fps)의 125 %.

**만드는 법과 확인하는 법.**

```bash
X=<tree>/vta-hw-zcu102-systolic/hardware/xilinx
# 1) 합성 + opt_design (vivado2020-build 안, $X에서, 약 20분; HLS 단계 없음, exit 2로 끝나는 것이 정상)
export VTA_IMPL_TO_STEP=opt_design
make bin SYSTOLIC=1 ALUMUL=1 DWU=1 RQACC=1 GEMM=2clka FREQ=403 GFREQ=580 ACCLAT=9 G2ABN=1 DMA=2 LOAD2P=1 INP2P=1 STALT=2 \
    STRES=1 SPOOL=1 K2=1 O2=1 PK=1 GRQA=1 OPG=1 BFOLD=1 WCUT=1 THINC=2 CRTL=1 FRTL=1 IMPL_STRATEGY=Performance_ExtraTimingOpt
D=<tree>/vta-hw-zcu102-systolic/build/hardware/xilinx/vivado/zcu102_..._wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa
# 2) 처음부터 배치 배선 (host에서, 약 1시간; 닫힌 둘만 돌릴 때)
$X/scripts/place_variants.sh $D EarlyBlockPlacement ExtraTimingOpt
grep '^CHK' $D/s_EarlyBlockPlacement.log        # clk_out1 WNS 0.049, clk_out2 WNS 0.000, Y219 cells 0 nets 0
# 3) bitstream과 자원 보고서 (vivado2020-build 안, $D에서), .bin으로
vivado -mode batch -nojournal -log wb.log -source $X/scripts/write_bit.tcl -tclargs s_EarlyBlockPlacement.dcp ebp_403
python3 <tree>/vtabundles_xcmpl/hwtest/bit2bin.py ebp_403.bit vtahw_zcu102_..._wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin
md5sum vtahw_zcu102_..._cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin      # 41d7fc3a... (지금 쓰는 파일)
# 4) 보드: /lib/firmware에 복사한 뒤, vtabundles_xcmpl에서 (15개 모델 × 두 bitstream, 약 25분)
sudo hwtest/bit_compare.sh vtahw_zcu102_..._wc512_tcf_cr_fr_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin \
                           vtahw_zcu102_..._wc512_tcf_403mhz_g580_bn_k2_o2pkh_grqa_rq.bin 30
# 5) 한 모델만 다시 (기본 bitstream = 이 판)
sudo sh -c "hw/script/run_prof.sh -s _pcsys -n 30 Resnet50TvTest"; grep THROUGHPUT hw/Resnet50TvTest/pcsys.log | tail -1
# RTL 시험 (host)
$X/rtl/tb/run_fetch.sh 1 2 3 4 5
```

- `bit_compare.sh`의 출력은 모델마다 한 줄이다: `<모델> | new exit=0 <ms> top-1 <n> | ref exit=0 <ms> top-1 <n> | dump new <md5> n=<파일 수> ref <md5> n=<파일 수>`. 끝에 기준 bitstream을 다시 싣는다.
- 파일 이름의 `...`은 `1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp`다(전체 이름: [evta_hw_versions.md](evta_hw_versions.md)).

**single `SYS_BIN`을 이 판으로 바꿨다**(`run_all.sh`, `collect_hw_bundles.py`). 실행 파일은 `_wc512` / `_tcf`의 것 그대로다. 보드의 `/lib/firmware`와 보관 dir의 파일은 `EarlyBlockPlacement` 배치(md5 `41d7fc3a`)다. 오전의 `ExtraTimingOpt` 배치(md5 `9c2bfc1f`, 같은 파일 이름)는 host 빌드 dir의 `arch_eto/`에 있다. 보드 보관 dir: `bit/evta_single_amul_dw_rqa_2clka9_opg_bf_dma2_w2i_st03j_sr_sp_wc512_tcf_cr_fr_k2_bn_o2pkh_grqa_403MHz_g580_261219/`.

**남은 것.** DSP 593개(DPU 562개보다 31개 많음: compute의 MUL 32개가 후보). GEMM 클럭 580 MHz가 끝이라 클럭으로 더 얻을 것은 없다.
