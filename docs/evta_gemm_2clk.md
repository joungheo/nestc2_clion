# GEMM을 따로 빠른 클럭으로 (2-clock GEMM)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

목표:
1. GEMM 하나의 처리량을 2배 가까이 올린다. 픽셀 쌍 / 채널 쌍(GEMM 4배, [evta_fusion_gemm_design.md](evta_fusion_gemm_design.md) §10)은 짝을 지을 수 있는 명령에서만 빨라진다. 이 방법은 모든 명령이 빨라진다.
2. 나머지 EVTA(HLS fetch / ALU, RTL load / store)는 지금 클럭(300–400 MHz)에 둔다.
3. 결과 byte는 지금과 같다(ISA와 vtalib 그대로).

## 1. 생각 (2026-12-02)

- SRAM(BRAM)은 포트가 둘이고 포트마다 클럭이 따로다(true dual port). 그래서 버퍼가 곧 클럭 경계다. FIFO가 따로 필요 없다.
  - inp / wgt: 포트 A = load 쓰기(느린 클럭 `clk_s`), 포트 B = GEMM 읽기(빠른 클럭 `clk_f`).
  - out: 포트 A = GEMM 쓰기(`clk_f`), 포트 B = store 읽기(`clk_s`).
  - 데이터가 다 써진 뒤에 상대 쪽이 시작하는 것은 지금처럼 token(의존성 큐)이 보장한다. token만 클럭을 건너는 작은 동기화 회로가 필요하다.
- 두 클럭이 2배일 필요가 없다(예: GEMM 640, 밖 400 MHz). 안 되면 DPU처럼 밖을 더 낮춘다.
- **acc가 어렵다.** GEMM은 acc를 읽고-더하고-쓰므로(RMW) 두 포트를 모두 `clk_f`에서 쓴다. 그런데 HLS ALU와 acc LOAD(bias)도 같은 acc 두 포트를 `clk_s`에서 쓴다. 답은 셋 중 하나다.
  - ① 정수비 동기 클럭(300 / 600, 320 / 640): 포트를 `clk_f`에 두고 `clk_s` 쪽 요청을 clock enable로 받는다. 같은 PLL에서 나온 두 클럭이라 경로가 정해진다.
  - ② ALU도 `clk_f`로. HLS ALU를 빠르게 할 수 없어 어렵다.
  - ③ acc를 GEMM 전용과 ALU 전용으로 나누고 복사. 버퍼가 두 배라 안 된다.
- **uop loop 펼치기**(HLS compute의 `gemm` loop: iter_out × iter_in × uop)도 `clk_f`로 가야 한다. HLS 쪽은 명령 하나를 넘기고, RTL이 빠른 클럭에서 uop를 펼친다.

## 2. OOC 시험 1: GEMM + 버퍼만 (2026-12-02)

- 파일: `vta-hw-zcu102-systolic/hardware/xilinx/rtl/syn/ooc_gemm_2clk.v`(`ooc_bram2`: 두 클럭 BRAM, `ooc_gemm_2clk`: `gemm_sa` + DWU + 버퍼), `ooc_gemm_2clk.tcl <clk_f 주기> <clk_s 주기> <out> [DWU]`. 출력 `build/ooc_2clk/`.
- 구성: `gemm_sa`(PX 0, 16×16, DWU 1)가 `clk_f`. 버퍼 크기 16/16/19/18(inp 4096 × 128, wgt 16 × 2048 × 128, acc 4096 × 512, out 4096 × 128). 두 클럭은 비동기 그룹. 결함 행 Y219 아래 pblock. `place_design` / `route_design` Explore + phys_opt AggressiveExplore. uop는 `clk_f`의 레지스터 포트로 들어온다(펼치기 없음), HLS의 acc 포트는 없다.
- `clk_s` = 400 MHz:

| clk_f<br>MHz | 버퍼 | WNS<br>ns | 가장 나쁜 경로 |
|---|---|---|---|
| 500 | cascade(추론 기본) | +0.003 | |
| 600 | cascade | −0.108 | RAMB36 4개를 CASDOUT으로 이은 cascade |
| 640 | cascade | −0.212 | 같음 |
| 640 | `cascade_height = 1` | −0.076 | `sa_dw`의 곱셈만. DWU 밖 가장 나쁜 경로 +0.001(0.2 ns 안 약 3,000개) |
| 700 | `cascade_height = 1` | −0.119 | DWU 밖 −0.095: acc 주소 fan-out, `sa_rmw` |

- 자원(640, `cascade_height = 1`): LUT 6.7k, FF 11.5k, BRAM 206.
- 배운 것:
  - Vivado는 4096 깊이 메모리를 RAMB36 4개의 cascade로 만든다(CASDOUT 1.55 ns). `cascade_height = 1`이면 RAMB36 하나가 4096 × 9를 맡아 cascade가 없다.
  - `sa_dw`의 곱셈은 Vivado가 DSP로 옮겼다. 640에서는 BRAM → DSP 배선, 700에서는 DSP 안 경로가 걸린다. 실제 `_alux3_dw` 빌드도 DSP를 48개 더 쓴다(303 → 351).
  - 현실적인 목표는 600 MHz다(밖 300 MHz와 정수비 2).

## 3. `sa_dw` 고치기 (2026-12-02)

- 원인: 합성이 `sa_dw`의 입력 레지스터 `xr`를 곱셈 DSP의 A 레지스터로 넣었다. 그래서 inp BRAM 출력이 바로 DSP로 갔다(fanout 24, 배선 1.05 ns).
- 고침: `xr`에 `(* keep = "true" *)`를 붙여 fabric에 둔다. 지연과 결과는 그대로다.

| clk_f<br>MHz | 고치기 전 WNS<br>ns | 고친 뒤 WNS<br>ns | 남은 가장 나쁜 경로 |
|---|---|---|---|
| 600 | −0.108 (cascade) | **+0.015** | `sa_ctrl` tag → `sa_rmw` |
| 640 | −0.076 | −0.006 | `sa_dw` 창 → 곱 |

- **640 MHz는 BRAM 자체가 막는다.** RAMB36E2의 최소 주기가 1.569 ns(약 637 MHz, -2 등급)라 640(1.563 ns)에서는 pulse width 검사가 −0.006 ns로 실패한다. 목표는 600 MHz로 정했다.

## 4. uop loop 펼치기 RTL `sa_uexp.v` (2026-12-02)

- HLS `gemm_sa_issue`(MX가 아닌 판)가 하는 일을 RTL로: GEMM 명령 하나(uop 범위, iter_out / iter_in, 여섯 factor, reset / bias / rq / dw / token bit, 154 bit)를 받아 uop 메모리를 읽고 offset을 더해 `gemm_sa` step을 한 cycle에 하나 낸다.
- 600 MHz를 위해:
  - loop counter 셋은 아래로 센다. 각 "마지막" flag는 한 cycle 앞서 만든다.
  - offset은 adder 하나씩이다.
  - 다음 명령은 미리 풀어 둔 레지스터에 받는다. 그래서 명령 사이에 빈 cycle이 없다.
  - step은 16칸 FIFO를 거친다. 출력은 레지스터다(`gemm_sa`의 tready가 내놓은 step에 따라 바뀌어서, LUT RAM → tready → 읽기 포인터 고리가 −0.099 ns였다).
- testbench `rtl/tb/run_sa_uexp.sh`: 무작위 명령 400개(uop 1–300개, loop 1–40, 넘쳐 감기는 offset)를 HLS loop와 같은 순서로 낸 참조와 비교. seed 1–12 PASS. 출력이 늘 ready일 때 133,090 step / 133,108 cycle(명령 사이 끊김 없음).

## 5. 300 / 600 동기 분할: `gemm_2clk.v` (2026-12-02)

- clk_f = 2 × clk_s, 한 MMCM에서 나와 edge가 맞는다고 본다.
- **pe:** clk_s edge로 끝나는 clk_f cycle에만 1이다. clk_s toggle을 clk_f로 두 번 받아 만든다.
  - clk_s 쪽에서 오는 것(명령, HLS의 acc / out 포트, reset)은 pe edge에서만 받는다.
  - clk_s 쪽으로 가는 것(명령 ready, done / token valid)은 pe edge에서만 바꾼다.
  - 그래서 두 방향 모두 clk_f 두 cycle(multicycle 2)이다. 예외는 toggle을 받는 레지스터 하나(1 cycle)다.
- **acc A / B, out A:** clk_f로 돈다.
  - GEMM이 일하는 동안(`sel`)은 `gemm_sa_bd`와 같이 GEMM이 쓴다.
  - 아니면 HLS 포트가 EN = en & pe로 지나간다. BRAM 출력 레지스터도 EN일 때만 움직이므로(blk_mem_gen), BRAM이 clk_s BRAM과 똑같은 순서를 본다. HLS 읽기 지연 2가 그대로다.
- **inp / wgt:** 포트 B만 clk_f다.
- **uop 메모리:** `gemm_2clk` 안에 둔다. A는 clk_s(HLS uop LOAD), B는 clk_f(`sa_uexp`)다.
- **done / g2l / g2s:** clk_f에서 세고 pe edge에 넘긴다.
- `sel` = busy를 두 번 레지스터한 것(busy는 넓은 OR, 한 번이면 −0.093 ns). 안전한 까닭:
  - GEMM의 첫 acc 접근은 첫 step 뒤 35 cycle 이상이다.
  - clk_s 쪽의 첫 접근은 done 뒤 clk_f 4 cycle 이상이다.
- `sa_rmw`: bias 행 0 만들기를 S1(`tag_bias` 한 레지스터 → 320 reset pin, −0.060 ns)에서 S2(복제되는 `bz`)로 옮겼다. 기능은 같다. C 모델 vector 21개(`run_xsim.sh`, bias / hazard 포함) PASS.
- OOC `rtl/syn/ooc_gemm_2clk_sync.{v,tcl}`(버퍼 16/16/19/18, Y219 아래, Explore):

| 판 | clk_f / clk_s<br>MHz | WNS<br>ns | WHS<br>ns | 가장 나쁜 경로 |
|---|---|---|---|---|
| s600 | 600 / 300 | −0.251 | | clk_s 주기 반올림으로 edge가 1 ps 어긋남(제약 실수), FIFO 고리 −0.099 |
| s625 | 625 / 312.5 | −0.081 | | FIFO 고리, `sa_dw` |
| **u600** | **600.2 / 300.1** | **+0.010** | +0.012 | pe → out BRAM EN |
| u625 | 625 / 312.5 | −0.011 | +0.031 | `sa_rmw` |

- u600의 두 방향 crossing 여유: clk_s → clk_f +1.27 ns(1 cycle 요구인 toggle 경로), clk_f → clk_s +1.91 ns.
- 자원(u600): LUT 8.6k, FF 15.6k(uop 메모리 BRAM 포함).
- 기능 시험 `rtl/tb/run_gemm_2clk.sh`(2026-12-03): 같은 무작위 명령을 `gemm_2clk`(clk_f 2 ns, clk_s 4 ns)와 clk_s 하나짜리 `sa_uexp` + `gemm_sa`에 넣는다. 묶음마다 done을 다 받은 뒤 acc(HLS 포트 A, 지연 2)와 out(store 포트)을 비교하고, HLS 포트 B로 무작위 행 / byte enable 쓰기를 한다. done / g2l / g2s 수도 비교한다.
  - dw 명령은 마지막 uop가 emit이어야 한다(vtalib 규칙, `sa_ctrl`은 emit step에서만 acc를 쓰고 done을 낸다). 처음 시험은 이 규칙을 지키지 않아 DUT와 참조 둘 다 done 하나를 잃고 멈췄다. 그래서 dw 명령의 범위를 마지막 emit uop에서 끝내게 고쳤다. done이 clk_s 20,000 cycle 동안 늘지 않으면 끝내는 감시도 넣었다.

| seed | 묶음 × 명령 | 빈 cycle<br>% | done | g2l / g2s | 결과 |
|---|---|---|---|---|---|
| 1 | 2 × 12 | 30 | 24 / 24 | 15 / 16 | PASS |
| 2–5 | 4 × 40 | 30 | 160 / 160 | 79–92 / 71–79 | PASS |
| 6–7 | 3 × 40 | 0 | 120 / 120 | 56–66 / 56 | PASS |

## 6. HLS 연결과 전체 빌드 (2026-12-03)

### 6.1 바꾼 것

| 곳 | 파일 | 내용 |
|---|---|---|
| HLS | `src/vta.cc` `gemm_2clk_issue`, `vta.h` `sa_uop_T` | `GEMM=2clk`(`VTA_GEMM_2CLK`)이면 GEMM 명령 하나(154 bit, `sa_uexp` 형식)를 `gemm_uop`로 보낸다. step을 펼치지 않는다 |
| HLS | `src/vta.cc` compute | uop LOAD는 RTL uop 메모리(`uop_ext` BRAM 포트)에도 쓴다. uop LOAD도 보낸 GEMM이 다 끝나기를 기다린다(RTL이 uop를 나중에 읽는다) |
| HLS C 시뮬레이션 | `src/vta.cc`, `sim/run_csim.sh G2=1` | 보낸 154 bit를 `sa_uexp`처럼 풀어서 펼친다 |
| BD 감싸개 | `rtl/gen_gemm_2clk_bd.py` → `gemm_2clk_bd.v` | `gemm_sa_bd`와 같은 BD 포트에 `clk_f`, `hls_uop`를 더했다. token 합치기도 같다 |
| Vivado | `scripts/vivado.tcl` | `pll_clk` 두 번째 출력 = 2 × `FREQ`, acc / out A / inp·wgt B를 `clk_f`에, `gemm_2clk.xdc`(multicycle) |
| Makefile | `Makefile`, `scripts/hls.tcl` | `GEMM=2clk`(`SYSTOLIC=1`, `FREQ` 필요), IP 이름 `_2clk` |
| 시험 | `rtl/tb/run_g2sys.sh`, `sim/g2sys_gen.cc` | HLS가 만든 compute RTL + `gemm_2clk_bd` + BRAM / AXI 모델을 C 모델과 비교. 무작위 프로그램, 또는 vtalib `EVTA_REPLAY_DUMP` 파일 |

### 6.2 보드에서 찾은 버그 셋

1. **명령 묶음:** `VTAGemInsn`은 `uint64_t` bitfield라 64 bit 경계를 넘는 필드는 다음 word로 밀린다(`dst_factor_out` bit 64, `wgt_factor_in` bit 128). 처음 `gemm_2clk_issue`는 bit 8–132를 한 번에 잘라 보냈다. 필드별로 채우게 고쳤다.
   - C 시뮬레이션은 원래 명령을 그대로 펼쳐서 이 버그를 지나쳤다. 이제 보낸 묶음을 풀어서 펼친다.
2. **BRAM 클럭 모드:** `init_bram_property`가 모든 BRAM에 `Assume_Synchronous_Clk = true`를 준다(`CLOCK_DOMAINS = COMMON`). 2clk에서는 inp / wgt / out의 두 포트가 다른 클럭이라 GEMM 결과가 틀리고 실행마다 달랐다(같은 conv 두 번이 서로 다름, 200 / 400 MHz로 낮춰도 같음). 이 셋만 `false`로 했다. acc는 두 포트가 모두 `clk_f`라 그대로다.
   - 시뮬레이션의 BRAM 모델에는 이 모드가 없어서 `run_g2sys.sh`는 PASS였다.
3. **빠진 multicycle:** `xs_dv` → HLS compute의 `gemm_done` TREADY 조합 논리 → `dc`가 `clk_f` 1 cycle 경로로 계산됐다(−0.196 ns). `xs_*`는 pe edge에서만 바뀌고 pe일 때만 쓰이므로 2 cycle이다. `xs_dv / xs_lv / xs_sv / xs_irdy`에서 `clk_f`로 가는 경로에 multicycle 2를 더했다(`vivado.tcl`, OOC tcl).

### 6.3 빌드

- `make ip bin SYSTOLIC=1 ALUMUL=1 DWU=1 DMA=2 GEMM=2clk FREQ=290 BUILD_TAG=xs IMPL_STRATEGY=Performance_ExplorePostRoutePhysOpt`, 환경 `VTA_FENCE_EDGE=1`.
- 290 / 580 MHz는 WNS −0.104 ns(`clk_f`). 배치·배선은 그대로 두고 MMCM만 바꿨다(`build/g2clk/mmcm_auto.tcl`: DIVCLK 1, 배수를 0.125씩 낮춤).

| 판 | clk_s / clk_f<br>MHz | WNS<br>ns | WHS<br>ns | 비고 |
|---|---|---|---|---|
| 첫 판(버그 1, 2) | 287.5 / 575 | +0.002 | 0.000 | 보드 GEMM 틀림 |
| async(버그 2 고침) | 268.75 / 537.5 | +0.004 | +0.010 | 버그 3이 −0.196 ns, 배치가 나빠 많이 낮춤. golden PASS |
| **xs(셋 다 고침)** | **278.1 / 556.25** | **+0.006** | **+0.004** | **보드 측정** |

- 600 MHz 쪽에서 막는 경로는 판마다 다르다: `sa_dw` 창 → 곱, `sa_ctrl` FIFO 쓰기 포인터 → LUT RAM WE, HLS → acc BRAM 주소(2 cycle).
- 자원: LUT 45.6k, BRAM 271, DSP 332.

### 6.4 보드 결과

- **bitstream:** `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clk_dma2_278mhz_rq.bin`(md5 cfba01c0).
- **byte:** golden 13 PASS. 7개 모델의 conv dump 1,267개가 `_alux3_dma2` + `EVTA_ALUX=0`과 모두 같다.
- **1장 시간** (EVTA 1개, CPU thread 1개, `_pcsysuop`, `run_prof.sh -n 25`, G / A / C를 2번 번갈아 잰 평균):

| 구성 | 클럭당 op<br>(MAC) | GEMM 클럭<br>MHz | peak<br>GOPS |
|---|---|---|---|
| **G `_amul_dw_2clk_dma2`** | 512 (256) | 556.25(밖 278.1) | 284.8 |
| A `_alux3_dma2` | 512 (256) | 400 | 204.8 |
| C `_amul_dw_p2c2_dma2` | 2,048 (1,024) | 391.7 | 802.2 |

| 모델 | G<br>ms | A<br>ms | C<br>ms | G − A<br>% | G<br>fps | G<br>GOPS | G 가동률<br>% | top-1 %<br>int8 |
|---|---|---|---|---|---|---|---|---|
| Resnet18 | **18.76** | 22.93 | 11.05 | −18.2 | 53.3 | 197.2 | 69.3 | 55.67 |
| Resnet50 | **49.60** | 58.16 | 38.36 | −14.7 | 20.2 | 164.9 | 57.9 | 52.92 |
| Resnet50Tv | **53.27** | 62.15 | 42.36 | −14.3 | 18.8 | 153.5 | 53.9 | – |
| VGG16 CIFAR-10 | 6.25 | 6.27 | 4.97 | −0.3 | 159.9 | 100.8 | 35.4 | 86.41 |
| MobileNetV2 | **11.11** | 13.23 | 11.06 | −16.0 | 90.0 | 59.2 | 20.8 | 56.27 |
| MobileNetV2Tf | **11.13** | 13.25 | 11.10 | −16.0 | 89.9 | 59.1 | 20.8 | 68.87 |
| DeiT-tiny | 78.06 | 34.45 | 74.57 | +126.6 | 12.8 | 28.0 | 9.8 | – |

- GOPS = 1장 GOP(Resnet18 3.700, Resnet50 8.178, VGG16 0.630, MobileNetV2 0.658, DeiT 2.182) × fps. 가동률 = GOPS / 284.8.
- top-1: 출력 byte가 x 제한 없는 `_alux3_dma2`와 같아 그 값이다(`evta_fusion_gemm_design.md` §10.1 "끔"). DeiT는 ALU 확장이 없어 출력이 다르고 재지 않았다.
- **GEMM만 빨라지고 밖은 느려졌다.** GEMM 클럭은 A보다 1.39배, 밖(HLS ALU, load / store, fetch)은 0.70배다. Resnet / MobileNetV2는 GEMM이 많아 15–18 % 빨라졌다. VGG16은 DMA와 ALU 몫이 커서 같다.
- **MobileNetV2는 C(GEMM 4배)와 거의 같다.** 1×1 conv가 GEMM이고 depthwise가 DWU라서, 짝을 지을 수 없는 명령이 많은 모델에서는 클럭 2배가 GEMM 4배만큼 낫다.
- **DeiT는 ALU 확장(`_alux3`)이 없어 2배 넘게 느리다.** C와 같은 까닭이다.

## 7. 다음 순서

1. 600 MHz에 가깝게: `sa_dw` 창 → 곱, `sa_ctrl` FIFO 포인터 → LUT RAM WE에 레지스터. 밖(278 MHz)도 같이 오른다.
2. 밖의 클럭을 GEMM의 절반이 아닌 다른 비율로(예: GEMM 556, 밖 370): pe를 정수비 아닌 경우로 넓히거나 비동기 FIFO.
3. ALU 확장(`_alux3`)을 더해 DeiT도.
4. p2c2(GEMM 4배)와 합치기: DSP 최대 약 644 MHz라 p2c2 배열은 556 MHz가 어렵다.
