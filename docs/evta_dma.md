# EVTA DMA 엔진: RTL load 모듈 (`load_dma`)과 store 모듈 (`store_dma`)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

EVTA의 load / store 모듈을 HLS에서 RTL로 바꿔, DMA 행 사이의 기다림을 없앤다. 명령 형식, token, SRAM / DRAM 내용은 그대로라 vtalib과 컴파일러는 바뀌지 않는다.
§7은 vtalib의 uop LOAD 합치기, §8은 EVTA 4개 bitstream과 HP 포트 QoS다. 코드 설명: [evta_dma_code_review.md](evta_dma_code_review.md).

## 1. 왜

- HLS load(`src/vta.cc` `load_2d` / `load_pad_2d`)는 행 하나를 `memcpy`로 요청하고, 그 데이터가 다 온 뒤에 다음 행을 요청한다.
- 그래서 행마다 DDR 왕복 지연(약 250 ns)을 기다린다. 비용 모델로 맞춘 값은 행마다 max(byte / 5.1 GB/s + 200 ns, 250 ns) + 50 ns다([evta_runsim.md](evta_runsim.md)).
- 짧은 행이 많은 층이 손해다. 256 B 행은 약 0.85 GB/s밖에 나오지 않는다.
- 비용 모델로 본 상한(DMA 행 지연을 모두 없앨 때, EVTA run 합):

| 모델 | 지금<br>ms | 행 지연 없음<br>ms |
|---|---|---|
| Resnet50 | 61.5 | 52.6 |
| VGG16 | 6.55 | 4.84 |
| MobileNetV2Tf | 12.8 | 11.0 |
| DeiT | 27.1 | 24.1 |
| Resnet18 | 21.9 | 21.5 |

## 2. 구조 (`vta-hw-zcu102-systolic/hardware/xilinx/rtl/load_dma.v`)

| 부분 | 하는 일 |
|---|---|
| issuer | load 명령을 받고, `pop_next_dep`이면 g2l token을 먼저 받는다. 명령을 writer FIFO(8개)에 넣고, 행마다 AXI read burst를 보낸다(256 beat 이하, 4 KB를 넘지 않게). 데이터를 기다리지 않고 다음 행과 다음 명령의 burst를 보낸다. 날아가는 burst는 16개까지 |
| writer | FIFO의 명령 순서대로 SRAM에 쓴다. inp: 위 pad 행, 행마다 왼쪽 pad · 데이터 x_size entry · 오른쪽 pad, 아래 pad 행(0 채움). wgt: 256 B entry 하나 = beat 16개를 wgt bank 0–15에. 다 쓴 뒤 `push_next_dep`이면 l2g token |
| AXI-Lite | HLS load와 같은 레지스터(0x00 제어, 0x10 inp DRAM base, 0x18 wgt DRAM base). 드라이버가 쓰는 값을 받고, 모듈은 늘 돈다 |

- **순서 보장:** writer는 issuer가 g2l token을 받은 명령만 시작한다. 그래서 덮어쓰는 SRAM은 HLS 때처럼 compute가 다 쓴 자리다. l2g token은 그 명령의 마지막 SRAM 쓰기 뒤에 나간다.
- **Vivado 연결:** `load_dma_bd.v`(`gen_load_dma_bd.py`가 만듦)가 HLS load IP와 같은 interface 이름(`m_axi_data_port`, `load_queue_V_V`, `inp_mem_V_PORTA`, `wgt_mem_<i>_V_PORTA`, `s_axi_CONTROL_BUS`, `ap_clk`, `ap_rst_n`)을 가진다. `vivado.tcl`은 `VTA_RTL_LOAD=1`이면 HLS IP 대신 이 모듈을 `load_0`으로 넣는다.
- **빌드:** `make bin SYSTOLIC=1 ALUX=3 DMA=1 FREQ=400 ...`. 이름에 `_dma`가 붙는다. HLS IP는 같은 것을 쓴다.
- **wgt를 포트 2개로**(2026-12-04, `LOAD2P=1`, `WP2`, `_w2`): wgt entry를 HP0(짝)과 HP3(홀)에 번갈아 읽고 두 lane이 bank마다 동시에 쓴다. 400 MHz용으로 `w_width`와 홀짝 entry가 남았는지(`a0` / `a1`)를 레지스터로 미리 계산한다(2026-12-05). [evta_gemm_2clk.md](evta_gemm_2clk.md) §9.4, [evta_gemm_2clk_code_review.md](evta_gemm_2clk_code_review.md) §11.

## 3. 시험 (`rtl/tb/tb_load_dma.sv`, `rtl/tb/run_load_dma.sh`)

- **무작위 시험:** inp(pad 포함) / wgt LOAD 명령을 무작위로 보내고, 지연과 정지가 무작위인 AXI read slave로 돌린다. 끝난 뒤 inp / wgt SRAM 전체를 HLS load의 기준 모델과 비교한다. burst가 256 beat 이하이고 4 KB를 넘지 않는지, beat가 명령 순서대로 쓰이는지, token 수도 본다.
- **결과:** seed 9개(명령 300–800개, 지연 5–150 cycle + 0–80 무작위, R 정지 0–50 %) 모두 PASS.
  - 처음에 seed 하나가 멈췄다. 명령 FIFO의 "꽉 참" 판정에서 4-bit 포인터 뺄셈이 32-bit로 계산되어, 포인터가 한 바퀴 돈 뒤 꽉 찬 것을 몰랐다. 4-bit로 고쳤다.
- **행당 cycle** (지연 100 cycle, 정지 없음, 행이 이어지지 않는 경우):

| 행 크기<br>byte | 행당 cycle | byte / cycle | HLS load 추정<br>cycle (지연 + beat) |
|---|---|---|---|
| 208 | 13.2 | 15.7 | 113 |
| 256 | 16.4 | 15.6 | 116 |
| 2,304 | 144 | 15.95 | 244 |
| 16,384 | 1,024 | 16.0 | 1,124 |

  - 버스 한계(128 bit = 16 B / cycle)에 닿는다. 실제 대역은 DDR 쪽(약 5.1 GB/s = 400 MHz에서 12.8 B / cycle)에서 막힐 것이다.

```bash
vta-hw-zcu102-systolic/hardware/xilinx/rtl/tb/run_load_dma.sh 1 2 3              # 무작위 (N=, LAT=, JIT=, BP=)
PERF=1 ROWB=256 ROWS=512 LAT=100 vta-hw-zcu102-systolic/hardware/xilinx/rtl/tb/run_load_dma.sh
```

## 4. 보드 결과 (bitstream `..._sa_alux3_dma_400mhz_rq.bin`, 보드 `bit/evta_single_alux3_dma_400MHz_261130/`)

- **빌드:** 처음 빌드(전략 `Performance_ExplorePostRoutePhysOpt`)는 배치 뒤 timing은 맞았지만, 라우터가 혼잡(결함 행 Y219 바로 아래, PS 근처)으로 net 48,234개를 잇지 못했다. 같은 RTL을 `Congestion_SpreadLogic_high`로 다시 빌드해 400 MHz WNS +0.027 ns로 통과했다(`BUILD_TAG=rq_alux3_cong`).
- **결과 byte:** 지금의 `_alux3`(HLS load)와 conv 출력 dump를 비교해 7개 모델 모두 0개 다르다(Resnet18 80, Resnet50 / Tv 212, VGG16 52, MobileNetV2 / Tf 208, DeiT 295개).
- **1장 시간** (EVTA 1개, CPU thread 1개, 같은 실행 파일로 bitstream만 바꿔 3번 번갈아 잼; 3번의 차이는 0.05 ms 안):

| 모델 | HLS load<br>ms | RTL DMA<br>ms | 변화<br>% |
|---|---|---|---|
| Resnet18 | 22.14 | **21.85** | −1.3 |
| Resnet50 | 59.29 | **55.23** | −6.8 |
| Resnet50Tv | 58.72 | **54.70** | −6.8 |
| VGG16 CIFAR-10 | 6.66 | **5.05** | −24.1 |
| MobileNetV2Tf | 12.86 | **12.19** | −5.2 |
| DeiT-tiny | 34.48 | 34.71 | +0.7 |

- **VGG16이 가장 크다.** 깊은 층의 weight를 2.3 KB 행 1,024개로 읽는데, 행마다 기다리던 시간이 없어졌다. 비용 모델 예상(행 지연 없음 6.55 → 4.84 ms)과 거의 같다.
- **Resnet50 / MobileNetV2는 예상의 절반쯤이다.** 예상에는 STORE 행 지연과 compute 모듈의 uop / bias LOAD 행 지연도 들어 있었는데, 이번에 바꾼 것은 load 모듈뿐이다.
- **DeiT는 0.2 ms 느려졌다.** 3번 모두 같다. load 모듈이 burst를 16개까지 앞서 보내면서, 같은 AXI 포트를 쓰는 compute 모듈의 uop / bias LOAD가 그 뒤에 줄을 서는 것으로 본다(DeiT는 uop LOAD가 2.5 ms로 많다). 날아가는 burst 수를 줄이거나(MAX_OUT) compute 쪽 읽기를 먼저 보내는 것을 시험할 것.

## 5. store 모듈 (`rtl/store_dma.v`, Makefile `DMA=2`)

- **HLS store:** 행 하나를 `memcpy`로 out SRAM에서 DRAM으로 쓰고, 쓰기 응답(B)이 온 뒤 다음 행을 쓴다.
- **RTL store:** 세 부분이 따로 돈다.

| 부분 | 하는 일 |
|---|---|
| issuer | store 명령을 받고 `pop_prev_dep`이면 g2s token을 먼저 받는다. 행마다 AXI write 주소(AW) burst를 보낸다(256 beat 이하, 4 KB를 넘지 않게). 응답을 기다리지 않고 다음 행과 다음 명령으로 간다. 응답 안 온 burst는 16개까지. 명령 끝에 "지금까지 보낸 burst 수"를 token FIFO에 넣는다 |
| W 엔진 | burst 순서대로 out SRAM을 읽어(읽기 지연 1) 8개 FIFO를 거쳐 W로 보낸다. burst 마지막 beat에 WLAST |
| B 엔진 | 쓰기 응답을 센다. token FIFO 머리의 명령이 보낸 burst가 다 응답받으면 `push_prev_dep`일 때 s2g token을 낸다 |

- **순서 보장:** s2g token은 그 명령까지의 쓰기가 모두 DRAM에 닿은 뒤에만 나간다. 그래서 compute가 out을 다시 쓰거나 FINISH로 run이 끝날 때, HLS store 때처럼 데이터는 이미 DRAM에 있다.
- **Vivado 연결:** `store_dma_bd.v`(`gen_store_dma_bd.py`)가 HLS store IP와 같은 interface 이름(`m_axi_data_port`, `store_queue_V_V`, `g2s_dep_queue_V`, `s2g_dep_queue_V`, `out_mem_V_PORTA`, `s_axi_CONTROL_BUS`; 0x10 = DRAM base)을 가진다. `vivado.tcl`은 `VTA_RTL_STORE=1`이면 이것을 `store_0`으로 넣는다. `DMA=2`는 load와 store 둘 다 RTL, 이름에 `_dma2`.
- **시험** (`rtl/tb/tb_store_dma.sv`, `run_store_dma.sh`): 무작위 STORE 명령, AW / W 정지와 응답 지연이 무작위인 AXI write slave. 데이터는 응답과 함께 DRAM 모델에 들어가고, s2g token마다 그 명령까지의 쓰기가 다 들어가 있는지 본다. burst 규칙과 WLAST도 본다. seed 9개(지연 3–150 cycle + 0–80 무작위, W 정지 0–60 %, SRAM 읽기 지연 1 / 2) 모두 PASS.
- **행당 cycle** (응답 지연 100 cycle, 정지 없음):

| 행 크기<br>byte | 행당 cycle | byte / cycle | HLS store 추정<br>cycle (지연 + beat) |
|---|---|---|---|
| 176 | 12.3 | 14.4 | 111 |
| 256 | 17.4 | 14.7 | 116 |
| 2,304 | 146 | 15.8 | 244 |
| 16,384 | 1,030 | 15.9 | 1,124 |

```bash
vta-hw-zcu102-systolic/hardware/xilinx/rtl/tb/run_store_dma.sh 1 2 3        # 무작위 (N=, LAT=, JIT=, BP=, RDLAT=)
PERF=1 ROWB=256 ROWS=256 LAT=100 vta-hw-zcu102-systolic/hardware/xilinx/rtl/tb/run_store_dma.sh
```

- **빌드:** `DMA=2`는 처음에 배선이 3–4개 겹친 채 실패했다(원래 빌드, 재배선 둘 다). 겹친 곳은 모두 `INT_X10-11Y218`이었다. 결함 행을 피하는 pblock의 맨 윗줄(SLICE Y218)이라 위쪽 배선을 쓸 수 없는 자리다(`CONTAIN_ROUTING`). `VTA_FENCE_EDGE=1`(`vivado.tcl`: Y218 SLICE에 logic을 놓지 않음, 배선은 지나감)로 다시 빌드해 400 MHz WNS +0.011 ns, LUT 71.4k, BRAM 254.
- **보드** (`..._sa_alux3_dma2_400mhz_rq.bin`, 보드 `bit/evta_single_alux3_dma2_400MHz_261201/`): conv 출력 dump가 `_alux3`와 7개 모델 모두 같다. 1장 시간(EVTA 1개, CPU thread 1개, 세 bitstream을 3번 번갈아 잼, 3번의 차이 0.02 ms 안):

| 모델 | HLS load / store<br>ms | RTL load<br>ms | RTL load + store<br>ms | 합계 변화<br>% |
|---|---|---|---|---|
| Resnet18 | 22.14 | 21.85 | **21.64** | −2.3 |
| Resnet50 | 59.29 | 55.23 | **54.75** | −7.7 |
| Resnet50Tv | 58.71 | 54.70 | **54.22** | −7.6 |
| VGG16 CIFAR-10 | 6.66 | 5.06 | **4.98** | −25.2 |
| MobileNetV2Tf | 12.86 | 12.19 | **11.77** | −8.5 |
| DeiT-tiny | 34.38 | 34.60 | **33.72** | −1.9 |

- store까지 바꾸자 6개 모델 모두 HLS보다 빨라졌다. DeiT도 load만 바꿨을 때의 +0.2 ms가 사라지고 −0.66 ms다. store가 행마다 쓰기 응답을 기다리지 않으니, 그 사이 compute의 uop 읽기와 load가 버스를 더 고르게 나눠 쓰는 것으로 본다. 같은 `DMA=2` + `VTA_FENCE_EDGE=1`로 세 가지를 더 빌드했다(동시에):

| 빌드 | 배치 전략 | MAX_OUT | WNS<br>ns |
|---|---|---|---|
| `edge` (보드에 올린 것) | `Congestion_SpreadLogic_high` | 16 | +0.011 |
| `edge_expl` | `Performance_ExplorePostRoutePhysOpt` | 16 | +0.001 |
| `edge_mo8` | `Congestion_SpreadLogic_high` | 8 | −0.198 |
| `edge_mo4` | `Congestion_SpreadLogic_high` | 4 | −0.146 |

  - Y218을 비우면 원래 전략(`Explore`)으로도 배선된다. timing은 `edge`가 낫다.
  - MAX_OUT 8 / 4는 400 MHz timing을 못 맞춰 보드에 올리지 않았다. 회로는 거의 같아서(LUT +0.7k), 배치가 매번 달라지는 정도의 차이로 본다. DeiT가 load + store RTL에서 이미 빨라졌으므로 burst 수를 줄여 볼 이유도 작아졌다.

## 6. 얼마나 숨었나 (비용 모델, `_dma2`)

- 보드에서 `_alux3`와 `_dma2`로 각각 `runsim_capture.sh`를 돌려(`BIN=`), [evta_runsim.md](evta_runsim.md)의 비용 모델에 넣었다.
- `_dma2`에서는 load / store 모듈의 행이 이어서 나가므로 행 비용을 `byte / 대역 + dma_row`로 바꿨다(`runsim.py`, 매개변수 `dma_row`, `bw_dma`; `runsim_params_dma.json`). 맞춘 값은 `dma_row` 0, 대역은 HLS와 같은 5.1 GB/s. run 오차 1.4–4.2 %.
- 표의 시간은 compute 모듈 기준 1장 EVTA run 합이다. "기다림" = load token(`wait_load`, `head_load`) + store token(`wait_store`) 기다림이다.

| 모델 | GEMM + ALU<br>ms | uop / acc LOAD<br>ms | 기다림 HLS<br>ms (%) | 기다림 `_dma2`<br>ms (%) |
|---|---|---|---|---|
| Resnet18 | 19.89 | 0.65 | 1.16 (5.3) | 0.36 (1.7) |
| Resnet50 | 48.08 | 2.13 | 8.32 (14.2) | 3.25 (6.0) |
| VGG16 CIFAR-10 | 4.18 | 0.10 | 2.24 (34.2) | 0.55 (11.3) |
| MobileNetV2Tf | 8.38 | 1.17 | 3.16 (24.7) | 1.60 (14.2) |
| DeiT-tiny | 20.38 | 2.84 | 3.65 (13.5) | 2.20 (8.6) |

- 남은 기다림의 절반쯤은 DDR 대역이다. load / store 대역만 2배로 두면 Resnet50 53.8 → 52.0, MobileNetV2Tf 11.27 → 10.45, DeiT 25.6 → 24.5 ms. load / store가 시간 0이면 49.9 / 9.42 / 22.6 ms.
- 층 묶기의 상한(activation LOAD / STORE만 시간 0, weight는 그대로): Resnet18 21.23 → 20.97, Resnet50 53.81 → 52.37, VGG16 4.86 → 4.83, MobileNetV2Tf 11.27 → 10.19, DeiT 25.64 → 24.31 ms.
- uop / acc LOAD(compute 모듈 안, 아직 HLS로 행마다 기다림)도 compute 시간에 그대로 들어간다: DeiT 2.84, Resnet50 2.13, MobileNetV2Tf 1.17 ms.

## 7. uop LOAD 합치기 (vtalib-systolic `EVTA_UOP_MERGE`, 새 bitstream 없음)

- **문제:** compute 모듈은 uop LOAD(HLS `memcpy`)를 끝낸 뒤 다음 명령으로 간다. uop LOAD는 GEMM / ALU 명령마다 하나씩 따로 나가서 DeiT는 1장에 5,202번, Resnet50 2,832번, MobileNetV2Tf 1,366번 DDR 지연을 기다렸다(§6 표의 uop / acc LOAD 시간).
- **고친 것:** `vtalib-zcu102-systolic/include/zcu102/cmd_queue.h` `EmitUopLoad`. 새 uop LOAD가 같은 run의 바로 앞 uop LOAD와 SRAM · DRAM 둘 다 이어지면 새 명령을 만들지 않고 앞 LOAD의 `x_size`를 늘린다.
  - uop SRAM은 위로만 채워지므로, 미리 들어오는 uop의 자리는 그 사이 어떤 명령도 쓰지 않는다. SRAM이 0으로 돌아가면 이어지지 않아 합치지 않는다.
  - 합쳐진 LOAD가 갖던 token pop은 바로 뒤 GEMM / ALU 명령이 갖는다.
  - 비용 모델: DeiT 5,202 → 155번, Resnet50 2,832 → 71번.
- **보드:** `_dma2`에서 켬 / 끔의 conv dump가 7개 모델 모두 같다. 1장 시간(PC cross build 실행 파일 `_pcsysuop`, 100번 실행의 평균이라 첫 실행(기록)이 들어가 §4 / §5 표보다 크다. 같은 실행 파일에서 `EVTA_UOP_MERGE=0 / 1`, 2번 번갈아 잼):

| 모델 | `_alux3`<br>끔 → 켬 ms | `_dma2`<br>끔 → 켬 ms | `_dma2` 변화<br>ms |
|---|---|---|---|
| Resnet18 | 23.76 → 23.66 | 23.24 → 22.92 | −0.33 |
| Resnet50 | 63.76 → 63.09 | 59.20 → 58.17 | −1.04 |
| Resnet50Tv | 67.71 → 67.00 | 63.17 → 62.18 | −0.98 |
| VGG16 CIFAR-10 | 8.03 → 8.07 | 6.36 → 6.27 | −0.10 |
| MobileNetV2Tf | 14.61 → 14.28 | 13.69 → 13.25 | −0.44 |
| DeiT-tiny | 36.82 → 35.23 | 36.14 → 34.39 | −1.75 |

- HLS bitstream에서도 줄지만 `_dma2`에서 더 준다. load / store가 덜 막히니 compute 모듈 안의 기다림이 그대로 드러나 있었기 때문이다.
- **multi4** (기본 bitstream `..._4evta_sa_amul_dw_400mhz_hp304_rq.bin`, PC cross build `build_pc_m4_sysuop`, 4 copy lockstep, 2번 번갈아 잼): fps는 4 copy 합.

| 모델 | 끔<br>fps | 켬<br>fps | 변화<br>% |
|---|---|---|---|
| Resnet18 | 174.7 | 175.7 | +0.6 |
| Resnet50 | 62.8 | 63.5 | +1.1 |
| Resnet50Tv | 63.0 | 63.9 | +1.4 |
| VGG16 CIFAR-10 | 511.6 | 514.4 | +0.5 |
| MobileNetV2Tf | 297.4 | **303.9** | +2.2 |
| DeiT-tiny | 45.2 | 46.0 | +1.8 |

  - 결과: 4 copy의 conv dump 전체의 hash 묶음이 켬 / 끔에서 같다(6개 모델). multi4에서는 `EVTA_DUMP_CONV`의 번호를 4 copy가 같이 세서 파일 이름과 내용의 짝이 실행마다 바뀐다. 이름별로 비교하면 같은 실행 파일끼리도 다르게 나온다(Resnet50Tv 212개 중 112개).
- acc(bias) LOAD는 아직 그대로다(Resnet50 0.41, MobileNetV2Tf 0.43, DeiT 0.37 ms).

## 8. EVTA 4개 (multi4 `_dma2`)와 HP 포트 QoS (2026-12-01 / 02)

- **bitstream:** `vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_dma2_396mhz_hp333_rq.bin`. multi4 `_amul_dw`에 EVTA마다 RTL load / store(`make bin ... DMA=2`).
  - 400 MHz는 y219 흐름(다시 배선, 배선 뒤 최적화)까지 WNS −0.024 ns였다. 배치 · 배선은 그대로 두고 PLL 배수만 바꿔(`mmcm_set.tcl rso_mdma2.dcp mm_mdma2 11.875`) 395.8 MHz, WNS +0.002 ns. HP 포트는 333 MHz.
  - LUT 179.1k, BRAM 568, DSP 1412. 보드 보관: `bit/evta_multi4_amul_dw_dma2_396MHz_261201/`. **multi4 기본(`SYS_BIN`)은 12-02부터 이것이다.**
- **문제:** 4 copy를 같이 돌리면 VGG16만 `_amul_dw`보다 느렸다(514 → 484 fps). 1 copy는 7.04 → 4.93 ms로 빨랐다.
- **원인:** DDR controller의 포트 몫이다.
  - ZynqMP DDR controller는 포트 3(HP0), 4(HP1과 HP2가 같이 씀), 5(HP3)를 돌아가며 받는다. 보드의 설정은 세 포트가 같다(`PCFGR` 0x200f, AFI QoS 모두 7).
  - DDR이 꽉 차면 EVTA 0과 3은 포트 하나씩, EVTA 1과 2는 포트 하나의 절반씩을 받는다.
  - RTL load는 burst를 16개까지 미리 보내므로, VGG16의 weight가 큰 층(run 하나에 1.1–2.3 MB)에서 EVTA마다 약 3 GB/s를 요구한다. 그 층에서 EVTA 1과 2의 run이 EVTA 0과 3의 2배까지 걸렸다(run 8: 758 / 1526 / 1579 / 763 us, `EVTA_REPLAY_LOG=2`).
  - lockstep을 끄고 돌려도 4 copy는 8.2 ms였다. 남은 run이 가장 늦은 copy를 기다리기 때문이다.
  - HLS load(`_amul_dw`)는 요구가 작아 차이가 4 %였다.
  - 2 copy로 확인했다(`MULTI_MASK`, 1장 ms): EVTA 0 + 3은 4.96(1 copy와 같음), EVTA 1 + 2는 5.56. `_amul_dw`는 7.08 / 7.32.
- **고친 것:** vtalib-zcu102-systolic `lib/zcu102/pynq_driver.cc` `SetAfiQos`. EVTA를 열 때 HP 포트 AFI(AFIFM2–5)의 읽기 / 쓰기 QoS를 쓴다.
  - EVTA 3개 이상인 bitstream에서는 HP0 / HP3 = 0, HP1 / HP2 = 7, 그 밖에는 7, 7, 7, 7(부팅 때 값)이다.
  - EVTA 1개인 bitstream에서는 STORE 포트(HP1)와 HP3의 쓰기 QoS만 0으로 둔다(`EVTA_AFI_WQOS`, [resnet50_optimization.md](resnet50_optimization.md) §5.25). 읽기 QoS는 7 그대로다.
  - QoS 0–3은 DDR controller의 낮은 우선순위 줄(LPR)로 간다(`PCFGQOS0` 경계 3). 7은 정해진 시간을 넘게 기다리면 높은 우선순위가 되는 줄(VPR)로 간다.
  - `EVTA_AFI_QOS=<hp0>,<hp1>,<hp2>,<hp3>`이면 그 값을 쓰고, `EVTA_AFI_QOS=keep`이면 레지스터를 건드리지 않는다.
  - 레지스터는 프로세스가 끝나도 남는다. 그래서 새 vtalib 실행 파일은 모두 자기 bitstream에 맞는 값을 쓴다.
- **보드:** PC cross build `build_pc_m4_sysuop`(새 vtalib). 4 copy lockstep, fps는 4 copy 합. 다른 사용자의 작업이 겹친 회차를 빼고 깨끗한 2번의 평균이다.
  - conv dump의 hash 묶음은 6개 모델 모두 `_amul_dw`와 같다.

| 모델 | `_amul_dw`<br>fps | `_dma2`<br>QoS 전<br>fps | `_dma2`<br>QoS 후<br>fps | `_amul_dw` 대비<br>% |
|---|---|---|---|---|
| Resnet18 | 175.7 | 182.4 | 182.9 | +4.1 |
| Resnet50 | 63.6 | 69.8 | 69.7 | +9.5 |
| Resnet50Tv | 64.0 | 70.1 | 70.1 | +9.5 |
| VGG16 CIFAR-10 | 527.0 | 483.6 | **590.0** | **+11.9** |
| MobileNetV2Tf | 305.9 | 331.6 | **340.4** | +11.3 |
| DeiT-tiny | 46.3 | 46.0 | 46.4 | +0.1 |

- `_amul_dw` 열도 새 vtalib(QoS 0, 7, 7, 0)으로 잰 값이다. QoS 전의 VGG16은 514 fps였다.
- 1 copy는 QoS와 상관없다(VGG16 4.93 ms 그대로).

## 9. 남은 것

- DeiT가 느려진 원인 확인(MAX_OUT 4 / 8, compute LOAD 우선).
- compute 모듈의 uop / bias LOAD도 RTL로.
- `BANK_REG=1`(SRAM bank마다 레지스터 한 단, `VTA_DMA_BANKREG=1`): 원래 전략으로 빌드했지만 compute 안 net 10개의 배선 충돌로 실패했다. 기본은 꺼짐.
- multi4: EVTA 2를 HPC 포트(DDR 포트 1 / 2, CCI 경유)로 옮기면 포트 4의 공유 자체가 없어진다(bitstream 다시 빌드).
