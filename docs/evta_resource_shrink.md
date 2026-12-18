# EVTA 1개의 자원 줄이기: DPU B4096 1개 이하로

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

EVTA 1개(가장 빠른 판 `_st03j`)는 같은 ZCU102의 AMD DPU S(B4096 1개)보다 빠르지만 FPGA 자원을 더 쓴다. 이 문서는 자원이 어디에 있는지 재고, 어디를 얼마나 줄일지 정하고, 줄인 판마다 자원과 속도를 적는다.

## 목표와 지금 상태

- **목표:** LUT / BRAM / DSP를 DPU B4096 1개 이하로 줄인다. 속도는 DPU S의 105 %(84.0 fps, 1장 11.90 ms) 위를 지킨다.
- **출발점:** 가장 빠른 판으로 기록해 둔 `_st03j`(git tag `hw-single-best-st03j-261217`, [evta_hw_versions.md](evta_hw_versions.md) §3.1)다. 이 판의 파일은 지우거나 덮어쓰지 않는다.
- **지금:** 자원을 블록별로 쟀고(§2), 후보를 골랐다(§3). 첫 줄인 판 `_wc512`(weight 버퍼 절반, §6)가 보드에서 돈다: BRAM 303 → 239개로 DPU(257) 이하, Resnet50Tv 9.88 → 10.08 ms(DPU S의 124 %). LUT(130 %)와 DSP(108 %)는 아직 그대로다.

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
| LUT<br>(−16.2k) | SmartConnect를 얇은 연결로 | 최대 −10k쯤(어림) | 속도 영향은 거의 없을 것, RTL 작업 | 안 함 |
| | compute를 RTL로, 또는 ALU 기능 줄이기 | 수천(어림) | 큰 작업 | 안 함 |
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
