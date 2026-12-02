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

## 3. 다음 순서

1. `sa_dw` 고치기: 곱셈을 fabric에 두거나(`use_dsp = "no"`) 파이프라인 한 단 더. 640 OOC에서 DWU 경로가 0 이상인지.
2. uop loop 펼치기 RTL(`clk_f`): HLS가 넘기는 GEMM 명령 하나(iter_out / iter_in / 각 factor, uop 범위)를 받아 uop 버퍼를 읽고 `gemm_sa`에 uop를 넣는다. testbench로 HLS 펼치기와 같은 uop 열인지 본다.
3. 300 / 600 동기 분할 OOC: acc 포트를 `clk_f`에 두고 `clk_s`(HLS ALU, acc LOAD) 요청을 clock enable로. acc 주소 fan-out 복제.
4. 전체 빌드.
