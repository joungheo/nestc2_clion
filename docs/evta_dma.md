# EVTA DMA 엔진: RTL load 모듈 (`load_dma`)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

EVTA의 load 모듈을 HLS에서 RTL로 바꿔, DMA 행 사이의 기다림을 없앤다. 명령 형식, token, SRAM 내용은 그대로라 vtalib과 컴파일러는 바뀌지 않는다.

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

## 5. 남은 것

- DeiT가 느려진 원인 확인(MAX_OUT 4 / 8, compute LOAD 우선).
- store 모듈도 같은 방식으로(행마다 쓰기 응답을 기다리지 않게). compute 모듈의 uop / bias LOAD도.
- `BANK_REG=1`(SRAM bank마다 레지스터 한 단, `VTA_DMA_BANKREG=1`): 원래 전략으로 빌드했지만 compute 안 net 10개의 배선 충돌로 실패했다. 기본은 꺼짐.
- EVTA 4개 bitstream에 넣기.
