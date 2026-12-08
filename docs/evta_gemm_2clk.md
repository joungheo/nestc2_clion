# GEMM을 따로 빠른 클럭으로 (2-clock GEMM)

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

코드와 리뷰 메모: [evta_gemm_2clk_code_review.md](evta_gemm_2clk_code_review.md).

목표:
1. GEMM 하나의 처리량을 2배 가까이 올린다. 픽셀 쌍 / 채널 쌍(GEMM 4배, [evta_fusion_gemm_design.md](evta_fusion_gemm_design.md) §10)은 짝을 지을 수 있는 명령에서만 빨라진다. 이 방법은 모든 명령이 빨라진다.
2. 나머지 EVTA(HLS fetch / ALU, RTL load / store)는 지금 클럭(300–400 MHz)에 둔다.
3. 결과 byte는 지금과 같다(ISA와 vtalib 그대로).

## 0. 한눈에 (2026-12-03)

- **무엇:** GEMM(`gemm_sa`)과 uop loop 펼치기(`sa_uexp`)를 EVTA 클럭의 2배 클럭(`clk_f`)에서 돌린다. fetch, HLS compute(ALU, bias LOAD), RTL load / store, AXI는 EVTA 클럭(`clk_s`)에 남는다.
- **지금 기준판 (2026-12-05, §10.1):** `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_rq.bin`(B). EVTA 403.07 MHz, GEMM 579.41 MHz, 서로 비동기(`gemm_2clka` 다리), wgt LOAD HP 포트 2개. Resnet18 16.90, Resnet50Tv 42.28, VGG16 4.56, MobileNetV2Tf 8.88, DeiT 75.64 ms.
- **어디까지 왔나 (12-03):** single `_amul_dw_2clk_dma2`가 보드에서 맞게 돈다(golden 13, 7개 모델 dump 1,267개가 같음). 600 MHz는 못 맞추고 **278.1 / 556.25 MHz**에서 맞췄다. GEMM이 많은 CNN은 `_alux3_dma2`(400 MHz)보다 14–18 % 빠르다. multi4에도 4개가 들어갔다: 262.5 / 525 MHz, 7개 모델 dump가 EVTA 4개 모두 같다(§8). B 구조의 multi4(2026-12-07, §10.6): 309.8 / 445.2 MHz, 4개 동시 Resnet18 182.9 → 194.1, Resnet50Tv 70.0 → 74.1 fps(기본판 대비).

```
             clk_s (278 MHz)                         clk_f = 2 x clk_s (556 MHz)
 fetch -> gemm_queue -> HLS compute --- GEMM 명령 154 bit ---> [pe] -> sa_uexp -> gemm_sa (systolic 16 x 16)
                          |   ^      <-- done / g2l / g2s ---- [pe] <-     |  ^            |  ^
                          |   |      --- uop LOAD (uop_ext) --> uop 메모리(A: clk_s, B: clk_f)
                          |   +--- ALU / bias LOAD: acc 포트 --> [EN & pe] -> acc BRAM (A, B 모두 clk_f)
                          +------- ALU 쓰기: out 포트 -------> [EN & pe] -> out BRAM A (clk_f) --B (clk_s)--> RTL store
 RTL load --(A: clk_s)--> inp / wgt BRAM --(B: clk_f)--> gemm_sa
```

- BRAM은 포트마다 클럭이 따로라 그 자체가 클럭 경계다(inp / wgt / out). acc는 GEMM과 HLS ALU가 함께 쓰므로 두 포트를 `clk_f`에 두고, HLS 쪽 접근은 `pe`일 때만 통과시킨다(§5).
- 클럭이 정수비(2배)이고 한 MMCM에서 나와 edge가 맞으므로 CDC FIFO 없이 multicycle 2로 timing을 잰다.

| 판 | EVTA / GEMM 클럭<br>MHz | Resnet18<br>ms | Resnet50<br>ms | VGG16<br>ms | MobileNetV2Tf<br>ms | DeiT<br>ms |
|---|---|---|---|---|---|---|
| `_alux3_dma2` | 400 / 400 | 22.93 | 58.16 | 6.27 | 13.25 | 34.45 |
| `_amul_dw_2clk_dma2` | 278.1 / 556.25 | 18.76 | 49.60 | 6.25 | 11.13 | 78.06 |
| **`_amul_dw_2clka9_dma2_w2_..._g580`**<br>(B, 12-05) | **403.07 / 579.41** | **16.90** | **43.09** | **4.56** | **8.88** | 75.64 |
| top-1 float → int8 %<br>(%p, 세 판 같음) | | 58.16 → 55.67<br>(−2.49) | 57.50 → 52.92<br>(−4.58) | 86.58 → 86.41<br>(−0.17) | 71.80 → 68.43<br>(−3.37) | 62.41 → 60.50<br>(−1.91) |

- DeiT는 2clk 판에 ALU 확장(`_alux3`)을 넣지 않아 느리다(§7).

**정확도 (이 문서의 모든 성능표)**
- 2clk 판들(G, W, U, A 400 / 550, B)의 출력은 `_alux3`(정확도를 잰 판)와 byte까지 같다. 7개 모델 conv dump 1,267개를 판마다 비교했다(§6.4, §9.4, §10.1). 그래서 정확도를 다시 재지 않고 잰 값을 그대로 쓴다. 판마다 따로 적지 않고 표마다 모델당 한 번 적는다.
- p2c2(C)는 x 제한(−127) 때문에 출력이 조금 달라 이 값이 맞지 않는다. 데이터셋으로 재지 않았다.
- DeiT는 2clk 판에서 ALU 확장 없는 길(layer norm / softmax / elemadd를 CPU 정수식)로 돈다. 같은 정수식이라 대표 3장(281 / 207 / 340)의 결과와 신뢰도가 같지만, 데이터셋 hash로 확인하지는 않았다.

| 모델 | 데이터셋 | float<br>% | int8 EVTA<br>% | 차<br>%p |
|---|---|---|---|---|
| Resnet18 (MXNet) | ImageNetV2 10,000 | 58.16 | 55.67 | −2.49 |
| Resnet50 (Caffe2) | ImageNetV2 10,000 | 57.50 | 52.92 | −4.58 |
| Resnet50Tv (torchvision) | ImageNet val 50,000 | 76.15 | 75.29 | −0.86 |
| VGG16 CIFAR-10 | CIFAR-10 test 10,000 | 86.58 | 86.41 | −0.17 |
| MobileNetV2 (QAT) | ImageNetV2 10,000 | 58.71 | 56.27 | −2.44 |
| MobileNetV2Tf (TF-slim) | ImageNet val 50,000 | 71.80 | 68.43 | −3.37 |
| DeiT-tiny | ImageNetV2 10,000 | 62.41 | 60.50 | −1.91 |

- 출처: `vtabundles_xcmpl/hw/script/accuracy.txt`(2026-11-22 / 23), [evta_accuracy.md](evta_accuracy.md), [evta_dpu_compare.md](evta_dpu_compare.md).

### 0.1 두 클럭이 같이 도는 법

- `pe`는 `clk_s` edge로 끝나는 `clk_f` cycle에서만 1이다. `clk_s`에서 toggle하는 `xs_ts`를 `clk_f`로 두 번 받아(`ph1`, `ph2`) 만든다.

```
clk_s   ___|‾‾‾‾‾‾‾|_______|‾‾‾‾‾‾‾|_______|‾‾‾
clk_f   ___|‾‾‾|___|‾‾‾|___|‾‾‾|___|‾‾‾|___|‾‾‾
pe      ‾‾‾‾‾‾‾‾‾‾‾|_______|‾‾‾‾‾‾‾|_______|‾‾‾    (clk_f cycle 두 개 중 clk_s edge로 끝나는 것)
```

| 방향 | 신호 | 규칙 | 제약 |
|---|---|---|---|
| clk_s → clk_f | 명령, HLS acc / out 포트, reset | `pe` edge에서만 받는다(EN = en & pe) | multicycle 2 |
| clk_f → clk_s | 명령 ready, done / g2l / g2s valid, acc dout | `pe` edge에서만 바꾼다 | multicycle 2 |
| clk_f → clk_f(clk_s 논리를 거쳐) | `xs_*` → HLS ready → 카운터 | `pe`일 때만 쓴다 | multicycle 2 |
| clk_s → clk_f | `xs_ts` → `ph1` | 다음 `clk_f` edge에 받아야 한다 | 1 cycle |
| BRAM 포트 사이 | inp / wgt / out | token이 순서를 지킨다 | `Assume_Synchronous_Clk = false` |

- 정수비가 아니면(예: GEMM 556, 밖 400) `pe`를 쓸 수 없다. 그때는 명령 / done / token을 비동기 FIFO로 넘기고, acc를 HLS ALU와 나눠 쓰는 방법을 새로 찾아야 한다(§7).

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

| 모델 | G<br>ms | A<br>ms | C<br>ms | G − A<br>% | G<br>fps | G<br>GOPS | G 가동률<br>% | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---| --- |
| Resnet18 | **18.76** | 22.93 | 11.05 | −18.2 | 53.3 | 197.2 | 69.3 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | **49.60** | 58.16 | 38.36 | −14.7 | 20.2 | 164.9 | 57.9 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | **53.27** | 62.15 | 42.36 | −14.3 | 18.8 | 153.5 | 53.9 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 6.25 | 6.27 | 4.97 | −0.3 | 159.9 | 100.8 | 35.4 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | **11.11** | 13.23 | 11.06 | −16.0 | 90.0 | 59.2 | 20.8 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | **11.13** | 13.25 | 11.10 | −16.0 | 89.9 | 59.1 | 20.8 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 78.06 | 34.45 | 74.57 | +126.6 | 12.8 | 28.0 | 9.8 | 62.41 → 60.50<br>(−1.91) |

- GOPS = 1장 GOP(Resnet18 3.700, Resnet50 8.178, VGG16 0.630, MobileNetV2 0.658, DeiT 2.182) × fps. 가동률 = GOPS / 284.8.
- top-1: G와 A의 값이다(출력 byte가 `_alux3`와 같다, §0 "정확도"). C는 출력이 조금 달라 재지 않았다.
- **GEMM만 빨라지고 밖은 느려졌다.** GEMM 클럭은 A보다 1.39배, 밖(HLS ALU, load / store, fetch)은 0.70배다. Resnet / MobileNetV2는 GEMM이 많아 15–18 % 빨라졌다. VGG16은 DMA와 ALU 몫이 커서 같다.
- **MobileNetV2는 C(GEMM 4배)와 거의 같다.** 1×1 conv가 GEMM이고 depthwise가 DWU라서, 짝을 지을 수 없는 명령이 많은 모델에서는 클럭 2배가 GEMM 4배만큼 낫다.
- **DeiT는 ALU 확장(`_alux3`)이 없어 2배 넘게 느리다.** C와 같은 까닭이다.

## 7. ALU를 빠른 클럭 안으로 넣으면

- 지금 ALU(HLS compute의 `alu()`), bias LOAD, fetch, load / store는 `clk_s`(278 MHz)에 있다. 그래서 `_alux3_dma2`(400 MHz)보다 0.70배 느려졌다.
- 각 모델의 시간을 "GEMM 클럭을 따르는 몫 g"와 "밖 클럭을 따르는 몫 r"로 나눴다. A(400 / 400)와 G(278 / 556)의 두 측정에서 T_A = g + r, T_G = g × 400/556.25 + r × 400/278.1을 풀었다.
  - CPU 시간은 어느 클럭도 따르지 않는데 이 모델은 그것도 g와 r에 나눠 넣는다(약 6 : 4). 그래서 아래 예상은 대략이다.

| 모델 | A<br>ms | G<br>ms | g<br>ms | r<br>ms | g 몫<br>% | 예상: 밖 400 / GEMM 556<br>ms | 예상: 모두 556<br>ms |
|---|---|---|---|---|---|---|---|
| Resnet18 | 22.93 | 18.76 | 19.77 | 3.16 | 86.2 | 17.38 | 16.49 |
| Resnet50 | 58.16 | 49.60 | 47.35 | 10.81 | 81.4 | 44.86 | 41.82 |
| Resnet50Tv | 62.15 | 53.27 | 50.22 | 11.93 | 80.8 | 48.04 | 44.69 |
| VGG16 CIFAR-10 | 6.27 | 6.25 | 3.85 | 2.42 | 61.4 | 5.19 | 4.51 |
| MobileNetV2 | 13.23 | 11.11 | 11.01 | 2.22 | 83.2 | 10.14 | 9.51 |
| MobileNetV2Tf | 13.25 | 11.13 | 11.02 | 2.23 | 83.2 | 10.15 | 9.53 |

- **밖을 400 MHz로 되돌리기만 해도**(GEMM 556, 비정수비) CNN이 G보다 7–17 % 더 빨라진다. VGG16이 가장 크다(밖의 DMA / ALU 몫이 커서).
- **ALU까지 556 MHz로**(밖은 fetch, DMA만) 하면 그보다 5–13 % 더 나아질 수 있다. 다만 DMA는 HP 포트가 333 MHz까지라 실제 이득은 이보다 작다.

| 방법 | 하는 일 | 어려움 |
|---|---|---|
| ① 밖을 400, GEMM 556(비정수비) | 명령 / done / token을 비동기 FIFO로, acc의 HLS 포트를 비동기로 | acc를 HLS ALU(`clk_s`)와 GEMM(`clk_f`)이 나눠 쓴다. 포트를 나누면(A: GEMM 읽기, B: GEMM 쓰기 + HLS) RMW가 깨진다. HLS acc 접근을 GEMM이 쉴 때만 받는 비동기 handshake가 필요하다 |
| ② ALU를 RTL로 `clk_f`에 | `sa_rmw`처럼 acc 읽기-연산-쓰기 pipeline. HLS compute는 fetch / dispatch만 | ALU 기능이 많다: 기본 ADD / SHR / MIN / MAX / MUL + rq, 확장(`_alux3`)의 LUT, SQACC, RSUM 등. 556 MHz면 DSP(MUL) 앞뒤 register가 필요하다. 지금 HLS ALU도 400 MHz에서 겨우 맞았다(`evta_isa_ext.md` §8.13) |
| ③ ALU만 HLS로 두고 HLS를 `clk_f`에 | – | HLS compute 전체가 556 MHz를 못 맞춘다(fetch / 명령 해독 / m_axi 포함) |

- 결론: ①은 성능 이득이 크고 RTL만 바꾸면 되지만, acc 공유가 핵심 문제다. ②는 DeiT(ALU 확장)까지 생각하면 일이 크다. 먼저 ①, ALU는 ②로 기본 연산(MUL imm / ADD / SHR / MIN / MAX + rq)만 RTL로 옮기는 단계적 방법이 낫다.

## 8. EVTA 4개에 넣기 (multi4, 2026-12-03)

- multi4 tree에 `GEMM=2clk`를 넣었다(Makefile, `hls.tcl`, `vivado.tcl`: EVTA마다 `gemm_2clk_bd`, PLL 두 번째 출력 하나를 넷이 같이, 두 클럭 BRAM 비동기, `gemm_2clk.xdc`).
- `VTA_CONTAIN=1 VTA_PLACE_DIRECTIVE=ExtraNetDelay_high m4_build.sh g2 SYSTOLIC=1 ALUMUL=1 DWU=1 DMA=2 GEMM=2clk FREQ=290 IMPL_STRATEGY=Performance_ExtraTimingOpt`, 그 뒤 Y219 흐름(row Y219에 PIP 있는 net 41 → 0).
- 4개 모두 들어갔다: LUT 176.7k(65 %), FF 218.4k, BRAM 632 / 886, DSP 1328. multi4 `_amul_dw_dma2`보다 LUT가 조금 늘었을 뿐이다.

| 단계 | EVTA / GEMM 클럭<br>MHz | WNS<br>ns | 가장 나쁜 경로 |
|---|---|---|---|
| 배선 후 | 290 / 580 | −0.391 | HP 레지스터 슬라이스 `hpslice2` → PS `SAXIGP4` (row Y219 건넘) |
| | | −0.185 | `clk_f`: `gemm_sa_0` `sa_dw` 창 → 곱 |
| MMCM DIV 1 × 10.5<br>(`build/g2clk/mmcm_auto_m4.tcl`) | **262.5 / 525** | **+0.008**<br>(WHS +0.008) | |

- FREQ < 333이라 HP 포트가 따로 클럭(`hp_pll`)을 받지 않고 EVTA 클럭에 있다. 그래서 multi4 기본판(396 MHz, HP 333 MHz)보다 HP 경로가 EVTA 클럭을 붙잡는다. 다시 빌드한다면 `FREQ`를 333 이상으로 두어 HP를 떼거나, `hp_split`을 FREQ와 상관없이 켜야 한다.
- bitstream: `vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_2clk_dma2_263mhz_rq.bin` (md5 577ed139), 보관 `bit/evta_multi4_amul_dw_2clk_dma2_263MHz_261203/`.
- 보드: 7개 multi4 Dir `_pcsysuop`, copy i를 EVTA i에서(`MULTI_MASK` 1 2 4 8) 돌린 conv dump가 multi4 `_amul_dw_dma2` copy 0과 모두 같다(`build/g2clk/m4g2cmp.sh`; Resnet18 20, Resnet50 / Tv 53, VGG16 13, MobileNetV2 / Tf 52, DeiT 76 파일 × EVTA 4개, 다른 것 0). 그래서 top-1은 multi4 기본판과 같다.
- 4개 동시 fps(`build/g2clk/m4perf.sh`, `-n 25`, 2판을 번갈아 2번): 다른 사용자가 보드에서 빌드(clang 1 core)와 EVTA 실행을 하고 있어 흔들림이 크다(같은 판 두 번이 최대 19 % 차이). 1회차 `_amul_dw_dma2` 값은 `docs/evta_dma.md` §8(VGG16 590, MobileNetV2Tf 340)과 맞는다.

<style>table, th, td { border: 1px solid #999; border-collapse: collapse; }</style>

| 모델 | GOP | 2clk 262.5 / 525<br>fps 1회 / 2회 | 기본 396 (HP 333)<br>fps 1회 / 2회 | 2clk<br>GOPS (평균) | 기본<br>GOPS (평균) | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---| --- |
| Resnet18 | 3.700 | 215.8 / 183.2 | 180.8 / 163.9 | 738 | 638 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 8.178 | 77.6 / 67.5 | 64.3 / 65.8 | 593 | 532 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 8.178 | 78.3 / 73.4 | 70.0 / 68.2 | 620 | 565 | 76.15 → 75.29<br>(−0.86) |
| VGG16 | 0.630 | 500.8 / 588.7 | 593.0 / 480.4 | 343 | 338 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2Tf | 0.658 | 324.4 / 295.7 | 340.5 / 282.2 | 204 | 205 | 71.80 → 68.43<br>(−3.37) |
| DeiT | 2.182 | 34.3 / 34.4 | 46.4 / 33.5 | 75 | 87 | 62.41 → 60.50<br>(−1.91) |

- op/clk: 둘 다 EVTA마다 256 MAC(512 op)/clk. 최대 성능 4개 합: 2clk 512 × 525 MHz × 4 = 1,075 GOPS, 기본판 512 × 395.8 × 4 = 811 GOPS.
- 경향은 single(§6.4)과 같다: GEMM이 많은 Resnet은 2clk가 빠르고(약 +10–15 %), VGG16 / MobileNetV2Tf는 비슷, ALU가 많은 DeiT는 느리다(밖 클럭 262.5 < 396). 보드가 조용할 때 다시 재야 정확하다.
- MultiEVTAMobileNetV2Test(`_pcsysuop`, 12-02 빌드)는 두 판 모두에서 534(신뢰도 0.0066, 25 wrong)로 틀린다. 같은 Dir의 `_sys` / `_pcsystimed` 실행파일은 282로 맞다: 하드웨어가 아니라 이 실행파일 문제다(따로 볼 것).

## 9. 밖의 시간: load / store가 더 숨기 어려워졌나 (2026-12-04)

**물음:** 2clk로 GEMM이 빨라졌으니 load / store가 compute 뒤에 숨기 더 어려워졌나? p2c2(GEMM 4배)는 compute 안쪽을 더 줄이는 것인데, 밖의 시간은 어떻게 줄이나?

**방법:** 보드에서 잡은 `_alux3_dma2`(400 MHz, DWU 없음)의 명령 dump를 비용 모델 `runsim.py`([evta_runsim.md](evta_runsim.md), 매개변수 `runsim_params_dma.json`)에 넣고 클럭만 바꿨다.
- G(지금 2clk): GEMM 사이클 × 400 / 556.25, 나머지(ALU, 명령 overhead, DMA 지연, SRAM 쓰기) × 400 / 278.1, HP 대역 × 278.1 / 333(FREQ < 333이라 HP가 EVTA 클럭에 있다).
- 모델의 G − A(EVTA 시간 차)는 보드에서 잰 1장 시간 차와 Resnet18 4.25 / 4.17, Resnet50 7.85 / 8.56, VGG16 +0.06 / −0.02 ms로 맞는다.
- **MobileNetV2Tf는 dump를 잡은 bitstream에 DWU(depthwise 창 장치)가 없다.** 그래서 모델의 depthwise가 DWU가 아니라 GEMM으로 계산되어, 2clk 판(DWU 있음)의 실제 이득(2.12 ms)보다 작게(0.68 ms) 나온다. 2clk 판 자체에는 DWU가 들어 있다(`_amul_dw_2clk`).
- 코드: `vtalib-zcu102-systolic/tests/runsim.py`의 `load_model` / `run_model`에 명령을 바꾸는 `mod`(GEMM `cyc`, ALU `steps`, LOAD / STORE `ent`, `n`)와 바꾼 매개변수를 넘겼다.

시간은 EVTA run 합이다(CPU 시간 빼고).
- 기다림: compute 모듈이 load / store token을 기다린 시간(숨지 못한 DMA).
- uop/acc: compute 모듈이 직접 하는 uop / bias LOAD. 다른 일과 겹치지 않는다.
- P: 밖을 400 MHz로 되돌리고(HP 333) GEMM을 556 MHz에서 3배로 둔 가정(2clk + p2c2). 보드에서 p2c2 Resnet18 이득이 1.9배였으니 낙관적이다.

| 모델 | `_dma2`<br>ms (기다림 %) | G 2clk<br>ms (기다림 %) | G<br>uop/acc ms | G에서 GEMM 0<br>ms | P<br>ms (기다림 %) | P에서 load/store 0<br>ms |
|---|---|---|---|---|---|---|
| Resnet18 | 21.23 (1.7) | 16.98 (2.9) | 0.94 | 8.23 | 8.95 (13.7) | 7.77 |
| Resnet50 | 53.81 (6.0) | 45.96 (9.7) | 3.06 | 26.40 | 24.37 (26.5) | 18.08 |
| VGG16 CIFAR-10 | 4.86 (11.3) | 4.92 (34.6) | 0.14 | 4.00 | 3.46 (65.6) | 1.22 |
| MobileNetV2Tf | 11.27 (14.1) | 10.59 (20.2) | 1.69 | 6.29 | 6.10 (35.4) | 4.07 |
| DeiT-tiny | 25.64 (8.5) | 26.42 (10.6) | 4.06 | 18.64 | 14.00 (18.5) | 11.64 |

| 다른 가정 (G에서) | Resnet18<br>ms | Resnet50<br>ms | VGG16<br>ms | MobileNetV2Tf<br>ms | DeiT<br>ms |
|---|---|---|---|---|---|
| G | 16.98 | 45.96 | 4.92 | 10.59 | 26.42 |
| 밖 400 MHz(HP 333), GEMM 556 | 16.47 | 42.34 | 4.31 | 9.37 | 21.89 |
| + ALU도 556 MHz | 16.31 | 41.38 | 4.30 | 9.18 | 20.25 |
| load / store 대역 2배 | 16.71 | 43.34 | 3.35 | 9.54 | 25.01 |
| load / store 시간 0 | 16.52 | 41.56 | 3.24 | 8.58 | 23.93 |

**읽을 것**
- **숨기 더 어려워졌다.** 기다림의 몫이 모든 모델에서 늘었다(Resnet50 6.0 → 9.7 %, VGG16 11.3 → 34.6 %). 까닭은 둘이다.
  - GEMM이 짧아져 load / store를 덮을 시간이 줄었다.
  - load / store, ALU, uop LOAD가 278 MHz로 느려졌다. 2clk의 본질이 아니라 지금 빌드가 밖을 EVTA 클럭에 둔 탓이다. VGG16은 GEMM이 28 % 줄었는데 전체가 그대로다.
- **compute 안쪽만 키우면 곧 바닥에 닿는다.** GEMM이 시간 0이어도 G에서 Resnet18 8.2, Resnet50 26.4 ms가 남는다.
- **p2c2를 더하면 밖이 주 병목이 된다.** P에서 load / store만 없애도 Resnet50 24.4 → 18.1, MobileNetV2Tf 6.1 → 4.1, VGG16 3.5 → 1.2 ms다.
- 1장 전체 − EVTA 합(CPU 시간)도 남는다: Resnet18 약 1.8, Resnet50 약 3.6, VGG16 약 1.3, DeiT 약 9 ms. 처리량이 목표면 다음 이미지의 EVTA와 이번 이미지의 CPU를 겹치는 것이 낫다.

**밖의 시간을 줄일 순서**

| 순서 | 방법 | 종류 | 기대 (G 기준) |
|---|---|---|---|
| 1 | 밖 클럭 되돌리기: GEMM 556, 밖 400(비정수비). acc를 HLS ALU와 GEMM이 같이 쓰는 문제를 먼저 풀어야 한다(§7 ①, §10) | 하드웨어 | Resnet50 −3.6, MobileNetV2Tf −1.2, VGG16 −0.6 ms |
| 2 | compute 모듈의 uop / bias LOAD 줄이기와 미리 읽기: 지금은 전혀 겹치지 않는다 | 소프트웨어, 하드웨어 | DeiT 4.1, Resnet50 3.1, MobileNetV2Tf 1.7 ms 중 일부 |
| 3 | schedule 다시 찾기(`sched_search.py`): tile이 400 MHz의 GEMM : DMA 비율에 맞춰져 있다 | 소프트웨어 | 모양마다 다름(11-22: 0–5.5 %) |
| 4 | single EVTA에 HP 포트 2개(inp와 wgt를 다른 포트로) | 하드웨어 | VGG16 −1.6, MobileNetV2Tf −1.1, Resnet50 −2.6 ms(대역 2배 가정) |
| 5 | byte 줄이기: 층 묶기, halo 재읽기 줄이기 | 소프트웨어, 하드웨어 | 400 MHz에서 Resnet50 −1.4 ms, p2c2 위에서 더 큼 |

### 9.1 다시 잰 1장 시간 (2026-12-04)

- §6.4의 single 시간은 PC에 남아 있던 11-25 이전 bundle로 만든 실행 파일로 잰 값이었다. 그 bundle에는 `-vta-skip-evta-invalidate`가 없고 MobileNetV2 schedule도 옛것이었다. 세 판(G / A / C)을 같은 실행 파일로 쟀으므로 서로의 비교는 맞지만, 절대값은 그만큼 느리게 나왔다.
- 보드의 bundle과 main(11-25 컴파일러)을 PC로 가져와 다시 build했다(`_pcsysU`).
- 새벽에 보드가 조용할 때 G / A / C를 번갈아 2번 쟀다(`build/g2clk/perf4.sh`, `-n 25`). 두 번의 차이는 0.5 % 안이다.

| 모델 | G 2clk<br>ms | A `_alux3_dma2`<br>ms | C `_p2c2`<br>ms | G − A<br>% | top-1 float → int8<br>% (%p) |
|---|---|---|---|---| --- |
| Resnet18 | 18.47 | 22.58 | 10.67 | −18.2 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 48.74 | 57.30 | 37.49 | −14.9 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 47.65 | 56.48 | 36.64 | −15.6 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 6.24 | 6.23 | 4.91 | +0.2 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 10.20 | 12.24 | 10.09 | −16.7 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 10.22 | 12.32 | 10.10 | −17.0 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 77.17 | 33.43 | 73.66 | +131 | 62.41 → 60.50<br>(−1.91) |
- top-1: G와 A(출력이 같다, §0). C는 출력이 조금 달라 재지 않았다.

- C Resnet18은 2회차에 CMA 할당 실패(`dat_queue.h:94 fpga_buff_ != nullptr`)로 돌지 않아 1회차 값이다.
- 2clk 판 자체에서 다시 잡은 dump로 비용 모델을 돌리면 측정과 맞는다(EVTA run 합, 모델 / 측정): Resnet18 16.83 / 17.01, Resnet50Tv 43.64 / 44.02, VGG16 4.89 / 4.80, MobileNetV2Tf 8.53 / 9.09, DeiT 13.06 / 13.29 ms.

### 9.2 2번: compute 모듈의 uop / bias LOAD (2026-12-04)

- 2clk 판에서 다시 잡은 dump(`runsim_capture.sh`, `CAP_SUFFIX=_pcsysU`)로 셌다. uop LOAD 합치기(`EVTA_UOP_MERGE`, [evta_dma.md](evta_dma.md) §7) 뒤라 uop LOAD는 이미 적다. Resnet50Tv의 uop 행은 4,048에서 71이다.
- 2clk HLS compute는 GEMM이 아닌 명령 앞에서 보낸 GEMM을 모두 기다린다(`SA_DRAIN`, uop LOAD 포함). 그래서 이 LOAD들은 전혀 겹치지 않는다.
- 비용 모델로 각각을 0으로 두었을 때 줄어드는 시간(EVTA run 합, 위쪽 한계):

| 모델 | G<br>ms | uop LOAD 0<br>ms | bias(acc) LOAD 0<br>ms | 둘 다 0<br>ms |
|---|---|---|---|---|
| Resnet18 | 16.83 | −0.20 | −0.07 | −0.30 |
| Resnet50Tv | 43.64 | −0.39 | −0.45 | −1.23 |
| VGG16 | 4.89 | −0.05 | −0.02 | −0.17 |
| MobileNetV2Tf | 8.53 | −0.13 | −0.52 | −0.75 |
| DeiT | 13.06 | −0.18 | −0.31 | −0.66 |

- 한계가 작다(MobileNetV2Tf 9 %, Resnet50Tv 3 %).
- 할 수 있는 것은 둘이다. 어느 쪽도 다른 항목보다 먼저 할 만큼 크지 않다.
  - bias를 tile마다 다시 LOAD하지 않기(vtalib-systolic, 필터 묶음이 하나인 conv).
  - 2clk HLS가 uop LOAD에서 쓰고 있는 uop 범위와 겹칠 때만 기다리게 하기(`vta.cc`, uop SRAM은 run 안에서 위로 채워지므로 보통 겹치지 않는다).
- 결정(2026-12-04): uop 쪽은 지금 한다. bias 쪽은 acc 포트를 HLS와 GEMM이 `sel`로 번갈아 쓰는 데서 오므로(`rtl/gemm_2clk.v` 147–155) §10의 다리에서 함께 푼다.

**uop 쪽 구현 (2026-12-04)**
- `vta.cc` compute(`VTA_GEMM_2CLK`): GEMM을 보낼 때 그 uop 범위를 `[sa_ulo, sa_uhi)`에 더한다(`sa_out`이 0이면 새로 시작). token 없는 uop LOAD는 쓸 범위 `[sram_base, sram_base + x_size)`가 이것과 겹치지 않으면 `SA_DRAIN` 없이 바로 `uop_ext`에 쓴다. 범위가 uop 메모리 끝을 넘으면 기다린다.
- `uop_ext`는 포트 A(clk_s, HLS 쓰기)와 B(clk_f, expander 읽기)가 따로인 BRAM이라, 주소만 다르면 동시에 써도 된다. RTL은 바꾸지 않았다.
- 시험: `rtl/tb/run_g2sys.sh`(HLS compute RTL + `gemm_2clk_bd` 대 C 모델). 기존 무작위 seed 1–4 PASS. 새 `UHALF=1`(`sim/g2sys_gen.cc`: GEMM이 한동안 [0, 512)의 한쪽 절반만 쓰고 uop LOAD는 대개 다른 절반으로) seed 11–18, 21–24 PASS. `tb_g2sys.sv`가 GEMM이 도는 동안 쓴 uop entry를 센다: seed마다 1,882–4,073개(256 entry LOAD 7–16개가 기다리지 않음).
- 빌드: W와 같은 명령에 `BUILD_TAG=w2u`, `VTA_INCR_DCP=<W 290 routed dcp>`(`vivado.tcl`, incremental 배치·배선). HLS를 다시 합성해 셀 이름이 바뀌어 일치가 71.3 %라 Vivado 기준 80 %에 못 미쳐 보통 흐름으로 돌았다. 그래도 290 / 580 MHz를 맞췄다(clk_s +0.086, clk_f 0.000 ns).
- 보드 `..._sa_amul_dw_2clk_dma2_w2u_290mhz_rq.bin`(md5 39011107): 7개 모델 conv dump 1,267개가 W와 같다.

| 모델 | W 290<br>ms | W + uop<br>ms | top-1 float → int8<br>% (%p) |
|---|---|---| --- |
| Resnet18 | 17.71 | 17.75 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 45.81 | 45.94 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 45.17 | 44.66 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 4.70 | 4.69 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 9.66 | 9.55 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 9.65 | 9.63 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 78.53 | 78.27 | 62.41 → 60.50<br>(−1.91) |

- 낮에 보드를 다른 사용자와 같이 쓸 때 번갈아 2번 잰 평균이다. W 자체가 새벽보다 0.5–1 % 느리게 나왔다(Resnet50Tv 44.50 → 45.17). 차이는 잡음 안이다. 비용 모델의 상한(Resnet50Tv −0.39, Resnet18 −0.20 ms)도 이 잡음보다 작다.

### 9.3 3번: schedule 다시 찾기 (2026-12-04)

- 2clk 판에서 `sched_search.py`로 5개 모델의 모든 conv 모양을 다시 찾았다(PC `_pcsysT` = `build_pc_systimed`, `SCHED_SUFFIX`).
- 뽑은 값은 `EVTA_SCHED`로 넣고 검증했다(`vsched.sh`).
  - 모든 EVTA conv dump가 지금 schedule과 byte 단위로 같다: Resnet50Tv / Resnet50 212, Resnet18 80, MobileNetV2Tf 208, VGG16 52개.
  - 시간은 지금 / 새 schedule을 번갈아 2번 쟀다.

| 모델 | 바꾼 모양 | G 2clk 지금 → 새<br>ms | A `_alux3_dma2` 지금 → 새<br>ms |
|---|---|---|---|
| Resnet50Tv | 7 | 47.64 → **46.79** (−1.8 %) | 56.44 → 56.46 |
| Resnet50 | 7 | 48.75 → **47.83** (−1.9 %) | 57.32 → 57.15 |
| Resnet18 | 4 | 18.39 → **17.92** (−2.6 %) | 22.57 → 22.54 |
| MobileNetV2Tf | 7 | 10.22 → **10.01** (−2.0 %) | 12.25 → 12.30 |
| VGG16 | 2 | 6.20 → 6.19 | 6.22 → 6.22 |

- 가장 큰 것은 conv0(packed 입력 115 × 112 × 48, 4 × 1)이다. 2, 16, 16 → 1, 8, 28(Resnet50은 1, 28, 28)로 3.03 → 2.74 ms다.
- 다른 것은 1 × 1 conv의 tile을 좁게(2, 8, 56 → 2, 8, 28), 3 × 3 conv를 넓게(2, 8, 56 → 2, 28, 28) 하는 쪽이다.
- 400 MHz 판(A)에서는 거의 같거나 MobileNetV2Tf가 0.05 ms 느리다. 그래서 `VTASchedules.h`는 바꾸지 않았다. 2clk 판에서는 아래 `EVTA_SCHED`로 넣는다.
  - 2026-12-06: B 판에서 다시 찾은 값은 `VTASchedules.h`에 넣었다(§10.4). 아래 문자열은 2clk 판 기록이다.
  - Resnet50의 conv0 1, 28, 28은 입력 tile이 VTASave `getConv0Pack`의 1,024 entry를 넘어 bundle로는 넣을 수 없다. 실행할 때 `EVTA_SCHED`로만 쓴다.

```sh
# 2clk 판 (..._sa_amul_dw_2clk_dma2_278mhz_rq.bin)
Resnet50TvTest:    EVTA_SCHED='115,112,48,64,4,1:1,8,28;56,56,64,64,3,1:2,28,28;56,56,64,256,1,1:2,8,28;56,56,256,128,1,1:2,8,28;28,28,512,128,1,1:2,28,7;28,28,128,128,3,1:2,28,28;28,28,512,256,1,1:2,14,7'
Resnet50Test:      EVTA_SCHED='115,112,48,64,4,1:1,28,28;56,56,64,64,3,1:2,28,28;56,56,64,256,1,1:2,8,28;56,56,256,128,1,1:2,8,28;28,28,512,128,1,1:2,28,7;28,28,128,128,3,1:2,28,28;28,28,512,256,1,1:2,14,7'
Resnet18Test:      EVTA_SCHED='115,112,48,64,4,1:1,8,28;56,56,64,64,3,1:2,28,28;28,28,128,128,3,1:2,28,28;28,28,128,256,3,2:2,7,14'
MobileNetV2TfTest: EVTA_SCHED='112,112,32,0,3,1:2,14,56;112,112,16,96,1,1:1,16,56;112,112,96,0,3,2:1,14,28;56,56,96,32,1,1:2,56,14;56,56,144,32,1,1:2,56,14;28,28,192,0,3,1:2,14,28;28,28,192,0,3,2:2,14,7'
```

### 9.4 4번: wgt LOAD를 HP 포트 2개로 (`LOAD2P=1`, 2026-12-04)

**무엇:** single EVTA의 RTL load(`rtl/load_dma.v`, 매개변수 `WP2`)가 wgt entry를 번갈아 두 포트로 읽는다.
- 짝수 entry는 포트 0(HP0, DDR 컨트롤러 포트 3)으로, 홀수 entry는 포트 1(HP3, `SAXIGP5`, DDR 포트 5)로 간다. 한 entry가 16-beat burst(128 bit × 16 = 256 B)다. HP1 / HP2는 DDR 포트 4를 같이 쓰므로 피했다.
- 쓰기 쪽은 레인이 둘이다(lane 0 / 1, `n0` / `n1`이 0 / 1부터 2씩). wgt 은행 k는 한 레인만 쓴다. 두 레인이 같은 beat에 있으면 lane 1이 기다린다.
- inp LOAD는 포트 0만 쓴다. 명령 하나 안에서 wgt 대역이 2배가 된다.
- BD: `rtl/gen_load_dma_bd.py`가 `load_dma2p_bd.v`(AXI4 master `m_axi_wgt_port`, 쓰기 채널 묶어 둠)를 만든다. `vivado.tcl`이 `VTA_LOAD_2P`일 때 `axi_smc1`을 거쳐 `S_AXI_HP3_FPD`에 잇는다. Makefile `LOAD2P=1` → 이름에 `_w2`.
- multi4에서는 HP 4개를 EVTA 4개가 하나씩 쓰므로 그대로는 안 된다. 남은 FPD 포트(HPC0 / HPC1, CCI를 거쳐 DDR 포트 1 / 2)를 쓰면 multi3에서는 셋 다, multi4에서는 둘이 두 번째 포트를 가질 수 있다.

**시험:** `rtl/tb/run_load_dma2p.sh`(`tb_load_dma2p.sv`: AXI slave 둘, 지연 / 흔들림 / backpressure를 따로; 두 레인이 같은 은행을 쓰지 않는지, 포트 1 burst가 16 beat인지, 마지막 token과 끝에 SRAM 내용 비교) seed 8개 PASS, `PERF=1`로 15.95 → 31.78 byte/clk. 원래 `run_load_dma.sh` seed 1–3 PASS.

**빌드:** `make ip bin SYSTOLIC=1 ALUMUL=1 DWU=1 DMA=2 GEMM=2clk FREQ=290 LOAD2P=1 BUILD_TAG=w2 IMPL_STRATEGY=Performance_ExplorePostRoutePhysOpt`, 환경 `VTA_FENCE_EDGE=1`(G와 같은 명령에 `LOAD2P=1`만 더함).

| 판 | clk_s / clk_f<br>MHz | clk_s WNS<br>ns | clk_f WNS<br>ns | LUT | FF | BRAM | DSP |
|---|---|---|---|---|---|---|---|
| G `_xs` (290 목표) | 290 / 580 | +0.059 | −0.104 (322 경로) | 45,605 | 57,036 | 271 | 332 |
| **W `_w2`** | **290 / 580** | **+0.062** | **0.000** | 48,823 | 59,108 | 271 | 333 |

- G는 clk_f를 못 맞춰 MMCM만 바꿔 278.1 / 556.25 MHz로 낮췄다(§6.3). W는 같은 GEMM 회로가 이번 배치에서 맞았다. 여유가 0이라 배치 운이다.
- W를 278.1 / 556.25 MHz로도 만들었다(배치·배선 그대로, MMCM 11.125; WNS +0.110, WHS +0.001 ns). 같은 클럭에서 포트 2개의 효과만 보려는 것이다.
- bitstream: `vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clk_dma2_w2_290mhz_rq.bin`(md5 bfdddb3a), 비교용 `..._w2_278mhz_rq.bin`.

**보드:** 7개 모델 EVTA conv dump가 G와 byte 단위로 같다. 1장 시간(`perf4.sh`, `-n 25`, G / W 번갈아 2번, W 278은 1번):

| 모델 | G 278 / 556<br>ms | W 278 / 556<br>ms | 포트 2개<br>% | W 290 / 580<br>ms | 클럭<br>% | G → W 290<br>% | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---| --- |
| Resnet18 | 18.40 | 18.47 | +0.4 | 17.61 | −4.7 | −4.3 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 48.76 | | | 45.54 | | −6.6 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 47.64 | 46.22 | −3.0 | 44.50 | −3.7 | −6.6 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 6.22 | 4.80 | **−22.7** | 4.67 | −2.7 | −24.9 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 10.19 | | | 9.49 | | −6.9 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 10.22 | 9.84 | −3.7 | 9.51 | −3.4 | −6.9 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 77.19 | | | 76.05 | | −1.5 | 62.41 → 60.50<br>(−1.91) |

| 모델 (W 290 / 580) | op/clk<br>MAC | 최대<br>GOPS | ms | fps | GOPS | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---| --- |
| Resnet18 | 256 (clk_f) | 297 | 17.61 | 56.8 | 210 | 58.16 → 55.67<br>(−2.49) |
| Resnet50Tv | 256 | 297 | 44.50 | 22.5 | 184 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 256 | 297 | 4.67 | 214 | 135 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2Tf | 256 | 297 | 9.51 | 105 | 69 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 256 | 297 | 76.05 | 13.1 | 29 | 62.41 → 60.50<br>(−1.91) |

- 결과 byte가 G와 같으므로 top-1은 G와 같다([evta_dpu_compare.md](evta_dpu_compare.md), [evta_accuracy.md](evta_accuracy.md)).
- **VGG16은 wgt LOAD가 병목이라 크게 줄었다.** 비용 모델(§9 "load / store 대역 2배")은 G 4.92 → 3.35 ms였다. 모델보다 덜 준 것은 inp LOAD와 store가 포트 0에 남았기 때문이다.
- **Resnet18은 줄지 않았다.** wgt LOAD가 이미 GEMM 뒤에 숨어 있다. 남은 밖의 시간은 inp LOAD, store, uop / bias 기다림이다.
- 이제 single 2clk의 기준판은 W(`_w2` 290 MHz)다(12-04 U `_w2u`, 12-05 B, §10.1).

## 10. 밖 클럭을 되돌리는 방안: 클럭비가 2가 아닐 때 acc를 같이 쓰기 (2026-12-04, 설계)

**지금 구조에서 막히는 곳**
- 지금은 `clk_f` = 2 × `clk_s`이고 edge가 맞아서, 클럭 사이의 모든 신호를 `pe` edge에서만 넘긴다(§5, multicycle 2). 클럭비가 2가 아니면 이 방식이 성립하지 않는다.
- inp / wgt / out / uop BRAM은 포트마다 클럭이 따로라 클럭비와 상관없다(포트 A `clk_s`, 포트 B `clk_f`).
- **acc만 문제다.** GEMM(`sa_rmw`의 읽기-더하기-쓰기)이 두 포트를 모두 `clk_f`로 쓰고, HLS compute(bias LOAD, ALU)도 같은 두 포트를 쓴다.
- 다만 둘이 **동시에 쓰지는 않는다.** HLS compute는 GEMM이 아닌 명령 앞에서 보낸 GEMM이 다 끝나기를 기다린다(`vta.cc` `SA_DRAIN`). 그동안 `sel`이 1이라 GEMM이 acc를 갖는다. 그래서 필요한 것은 "HLS 쪽 접근을 다른 클럭에서 받아 주는 것"뿐이다.
- 명령 / done / token은 지금도 handshake라 비동기 FIFO로 바꾸면 된다.

| 방안 | 하는 일 | 좋은 점 | 어려움 |
|---|---|---|---|
| A. 비동기 다리, 고정 latency | HLS의 acc 요청(주소, 쓰기 data, we)을 비동기 FIFO로 `clk_f`에 넘기고, `!sel`일 때 BRAM에 낸다. 읽은 값은 비동기 FIFO로 돌려보내고, `clk_s`에서 요청 뒤 정확히 L cycle째에 꺼낸다. HLS는 acc를 latency L인 BRAM으로 본다(`RAM_T2P_BRAM latency = L`) | 클럭 둘이 아무 값이어도 된다(400 / 556, 333 / 600). 바뀌는 곳이 `gemm_2clk.v`와 HLS pragma 하나다 | L(약 6)만큼 ALU pipeline이 깊어진다. ALU의 RAW 거리 규칙(지금 17 step)이 늘어 vtalib 프로그램을 `hazard_dump.py`로 다시 확인해야 한다. 고정 latency는 `clk_f` ≥ `clk_s`일 때만 보장된다 |
| B. acc 클럭 바꾸기 (BUFGCTRL) | acc BRAM 클럭을 GEMM이 가질 때 `clk_f`, HLS가 가질 때 `clk_s`로 바꾼다 | HLS latency 2가 그대로다 | 바꿀 때마다 두 클럭 몇 cycle을 기다린다(GEMM 묶음마다). 클럭 mux 뒤 timing 제약(`physically_exclusive`)과 BUFG 배치가 까다롭다 |
| C. 유리수비 3 : 2 등, `pe` 확장 | 같은 MMCM에서 3 : 2(예: 556 / 371)로 내고, edge가 맞는 때에만 넘긴다 | 동기식이라 지금 방식의 연장이다 | HLS acc 접근이 2 cycle에 1번으로 줄어 ALU가 느려진다. 밖도 371 MHz까지만이다 |
| D. ALU를 RTL로 `clk_f`에(§7 ②) | HLS가 acc를 아예 만지지 않는다. bias LOAD는 RTL로 | 클럭 문제가 사라지고 ALU도 빨라진다 | ALU 기능이 많아 일이 가장 크다 |

**추천: A.**
- 클럭을 마음대로 고를 수 있다(밖 400, GEMM 556 그대로).
- 바뀌는 곳이 다리 하나에 모인다.
- B는 클럭 mux의 timing / 배치 위험이 크고, C는 ALU 처리량이 줄어 얻는 것이 적다.
- D는 A 뒤에 ALU가 병목일 때 한다.

A의 순서:
1. `gemm_2clk.v`에 다리(요청 FIFO, 응답 FIFO, L 단 지연)를 넣고 명령 / done / token을 비동기 FIFO로 바꾼다. xsim으로 여러 클럭비(400 / 556, 333 / 600, 278 / 556)에서 무작위 요청을 BRAM 모델과 비교한다.
2. `vta.cc` acc latency 2 → L, HLS C/RTL 시뮬레이션.
3. ALU 프로그램의 RAW 거리를 7개 모델의 `EVTA_REPLAY_DUMP`로 확인한다(`hazard_dump.py`, 새 depth).
4. OOC에서 `clk_s` 400, `clk_f` 556 timing을 본다. MMCM은 VCO 1112.5 MHz에서 556.25(÷ 2)와 404.5(÷ 2.75) 또는 387.0(÷ 2.875)를 낸다. HP는 `hp_split`로 333.
5. 전체 빌드와 보드 시험.

기대(§9 비용 모델, G → 밖 400 / GEMM 556): Resnet50 45.96 → 42.34, MobileNetV2Tf 10.59 → 9.37, VGG16 4.92 → 4.31 ms. DeiT 26.42 → 21.89 ms는 ALU 확장을 넣을 때의 값이다.

### 10.1 방안 A 구현: `gemm_2clka` (2026-12-05)

**HLS가 허용하는 latency.** 작은 시험 함수로 보니 Vivado HLS 2020.1의 `RAM_T2P_BRAM`은 latency를 9까지만 받는다(12를 주면 9로 줄인다). 또 HLS는 외부 BRAM을 "EN이 1인 cycle에만 출력 pipeline이 한 칸 움직이는 BRAM"으로 본다. 읽기를 낸 뒤 L − 1 cycle 동안 EN을 계속 켜 두고, L번째 cycle에 값을 가져간다. 그래서 왕복이 (L − 1) × `clk_s` 안에 들어와야 한다.

**구조** (`rtl/gemm_2clka.v`, `gemm_2clk_bd` `ASYNC=1`)

| 부분 | 하는 일 |
|---|---|
| 요청 고리<br>(`clk_s` → `clk_f`) | LUT RAM 32칸, gray 포인터 2단 동기화. 요청은 `clk_s`에서 한 번 레지스터(p)에 담은 뒤 쓴다.<br>머리 칸의 종류(a, b, o, i, l, s)는 작은 고리에 따로 두어 `clk_f`의 판단이 그것만 읽는다.<br>HLS가 acc A / acc B를 켜거나, out A에 쓰거나, GEMM 명령을 보내거나, g2l / g2s token을 내는 `clk_s` cycle마다 한 칸(1,490 bit).<br>한 고리라 순서가 지켜진다. GEMM 명령은 그 앞의 acc 쓰기 뒤에, token은 그 앞의 out 쓰기 뒤에 나간다(store는 token을 받은 뒤 out을 읽는다) |
| 실행<br>(`clk_f`) | acc / out 접근이 든 칸은 `gemm_sa`와 expander가 쉴 때만 낸다(HLS는 acc를 만지기 전에 보낸 GEMM의 done을 모두 받으므로 칸이 도착할 때 이미 쉰다).<br>명령이 든 칸은 명령 버퍼가 비면 낸다.<br>acc 두 포트는 EN을 늘 켜서, 읽은 값이 2 cycle 뒤 출력 레지스터에 있다 |
| 응답 고리<br>(`clk_f` → `clk_s`) | 포트마다 LUT RAM 32칸, 칸 번호 = 접근 번호.<br>`clk_s` 쪽은 n번째 EN cycle(n ≥ L)에 접근 n − (L − 1)의 칸을 출력 레지스터에 넣는다. HLS가 기대하는 latency L BRAM과 같은 동작이다.<br>포인터 동기화는 없다. 칸이 정해진 시간 안에 쓰이고, LUT RAM → `clk_s` 경로에 `set_max_delay`가 걸려 있다 |
| done / g2l / g2s<br>(`clk_f` → `clk_s`) | 8 bit gray 카운터, 2단 동기화. g2l / g2s는 `gemm_sa`와 HLS의 것을 합해 센다 |
| uop 메모리 | `gemm_2clk`와 같다(포트 A `clk_s` 쓰기, B `clk_f` 읽기) |

- 왕복 한계: 접근 edge부터 따진다.
  - p 레지스터와 고리 쓰기 1 Ts.
  - `clk_f`의 첫 edge(≤ Tf), 동기화 1단이 늦게 풀릴 때 +Tf, 동기화 2단째, x(BRAM 입력), BRAM, 출력 레지스터, 응답 레지스터, 칸 쓰기: ≤ 8 Tf.
  - LUT RAM 읽기 경로(max delay Tf).
  - 합해서 Ts + 9 Tf ≤ (L − 1) Ts, 곧 9 Tf ≤ (L − 2) Ts여야 한다. 400 / 550 MHz: 9 × 1.82 = 16.4 ns ≤ 7 × 2.5 = 17.5 ns이므로 L = 9(HLS 최대)다. 400 / 580 MHz는 15.5 ns다.
  - 첫 빌드는 p 없이 L = 8이었다(아래 빌드 1).
- 클럭: VCO 1,100 MHz(M 11)에서 GEMM = ÷2 = 550 MHz, EVTA = ÷2.75 = 400 MHz. HP 포트는 `hp_split` 333 MHz.
- 제약(`gemm_2clka.xdc`, `vivado.tcl`): 두 클럭 사이 경로는 `xa_*` 셀(gray 포인터, 카운터, 두 LUT RAM 고리)과 `qrg_r`, reset 동기화뿐이다. 모두 `set_max_delay -datapath_only` Tf를 걸고, gray 코드에는 `set_bus_skew` Tf를 건다. multicycle은 쓰지 않는다. 그 밖의 경로가 있으면 같은 MMCM의 관련 클럭으로 timing되어 위반으로 드러난다.
- 쓰는 법: `make ... GEMM=2clka FREQ=400 GFREQ=550 ACCLAT=9`. IP 이름에 `_2clka9`, 빌드 이름에 `_g550`이 붙는다. HLS `vta.cc`는 `VTA_ACC_LAT`로 acc latency를 정한다.

**HLS가 바뀐 곳** (acc latency 2 → 8 → 9)

| loop | II | 깊이<br>2clk | 깊이<br>2clka8 | 깊이<br>2clka9 | 겹치는 step<br>2clk | 겹치는 step<br>2clka9 |
|---|---|---|---|---|---|---|
| 벡터 ALU | 2 | 14 | 20 | 21 | 약 7 | 약 11 |
| imm ALU | 1 | 15 | 23 | 25 | 약 12 | 약 22 |
| bias LOAD | 1 | 4 | 7 | 8 | – | – |

- ALU 위험 거리: 2clk 보드에서 잡은 7개 모델의 `EVTA_REPLAY_DUMP`(`build/g2clk/runsim_g2`)를 `hazard_dump.py WS=10,11,12,20,21,22,23,24`로 보았다. 벡터 W 10–12, imm W 20–24 모두 위험 0이다.
- 벡터 명령은 W 18부터 위험이 생긴다(Resnet50 / MobileNetV2 global avgpool의 ADD, 안쪽 반복 18–20). 벡터 loop가 더 깊어지면 vtalib의 묶음 크기를 바꿔야 한다.
- DeiT dump에는 이 bitstream에서 ALU 명령이 없다.

**시험**

시험(L = 8, 첫 빌드 전):

| 시험 | 클럭<br>`clk_f` / `clk_s` | 결과 |
|---|---|---|
| `run_gemm_2clka.sh`<br>(단일 클럭 기준과 비교, EN 틈 있는 읽기, A / B 섞인 ALU식 접근, out 쓰기 직후 token 뒤 store 읽기, HLS token) | 556 / 400 (seed 1, 5 gap 0)<br>600 / 400 (seed 2, 3)<br>556 / 278 (seed 4) | 모두 PASS, `err` 0 |
| `run_g2sys.sh ASYNC=1`<br>(HLS compute RTL `_2clka8` + `gemm_2clk_bd` 대 C 모델) | 556 / 400 | seed 1–4, `UHALF=1` seed 11–12 PASS |
| `run_g2sys.sh` (ASYNC 0, 기존 2clk) | 2 : 1 | seed 1 PASS(wrapper 바꾼 뒤) |
| `run_gemm_2clka.sh`, 한계 밖 | 526 / 400 (seed 7)<br>455 / 400 (seed 8)<br>556 / 400, L = 6 (seed 9) | PASS<br>FAIL: 응답을 너무 일찍 읽음(`err[1]`)<br>FAIL: 같은 이유 |

- 455 / 400과 L = 6에서 `err[1]`이 잡혀, 응답 고리를 시간으로만 맞추는 방식의 한계를 시뮬레이션이 알려 준다.

**빌드 1** (`..._2clka8_dma2_w2_400mhz_g550`, Explore, L = 8): WNS −0.968 ns로 실패했다.

| 실패 무리 | WNS<br>ns | 끝점 | 까닭과 고친 것 |
|---|---|---|---|
| reset → `xa_rn1` | −0.968 | 1 | `-datapath_only`에 `-from`이 없어 제약이 안 걸렸다. `-from $cs`를 넣었다 |
| `qwb` → `xa_qwg1` | −0.942 | 1 | 합성이 `xa_qwg`(= gray(`qwb`))를 `qwb`의 XOR 논리로 바꿔 없앴다. gray 코드가 깨지고(넘어가는 동안 여러 bit가 바뀔 수 있다) `xa_*` 제약도 빠졌다. gray 레지스터에 DONT_TOUCH를 걸었다 |
| RTL load(400 MHz) | −0.217 | 약 300 | `LOAD2P`의 `n0 < w_tot` 32 bit 비교 → `rready`. `a0` / `a1`을 미리 계산한 레지스터로 바꾸고 `w_width`도 레지스터로 바꿨다(`run_load_dma2p.sh` seed 1–4, `run_load_dma.sh` PASS) |
| HLS FSM → 요청 고리 쓰기 | −0.175 | 752 | 1,490 bit LUT RAM의 data / WE로 바로 간다. p 레지스터를 넣었다(L 8 → 9) |
| GEMM 클럭 안(x → acc WE, `qrb` → x) | −0.135 | 126 | 쓰기 enable을 미리 AND한 레지스터로 두고, 머리 칸 종류를 작은 고리로 뺐다 |
| HLS compute 안(400 MHz) | −0.182 | 약 100 | 고치지 않았다(빌드마다 다르다) |

시험(L = 9, p와 머리 칸 고리를 넣은 뒤): `run_gemm_2clka.sh` 550 / 400(seed 1, 2), 580 / 403.5(seed 3, gap 0), 600 / 400(seed 4), 556 / 278(seed 5) PASS. `run_g2sys.sh ASYNC=1 LH=9`(HLS `_2clka9`) seed 1–4, `UHALF=1` 11–12 PASS. L = 8로 돌린 550 / 400 seed 6도 PASS였다. 한계 밖이라도 최악의 위상이 시험에서 나오지 않을 수 있어, 한계는 계산으로 정한다.

**빌드 2** (`..._2clka9_dma2_w2_400mhz_g550`, Explore): 399.96 / 549.95 MHz(VCO 1,099.9 MHz). WNS +0.001 ns. 클럭 사이 경로는 +0.349(`clk_s` → `clk_f`), +0.538 ns다.

| 빌드 | `clk_s`<br>MHz | `clk_f`<br>MHz | WNS<br>ns | LUT | FF | BRAM | DSP |
|---|---|---|---|---|---|---|---|
| W(`_w2`) | 290 | 580 | 0.000 | 48,823 | 59,108 | 271 | 333 |
| A(`_2clka9_..._g550`) | 400 | 550 | +0.001 | 51,166 | 65,261 | 271 | 333 |

**보드** (2026-12-05 새벽, 보드 조용함, load 0.00): `..._2clka9_dma2_w2_400mhz_g550_rq.bin`(md5 2cd81b9b).
- 7개 모델 conv dump 1,267개가 G와 같다.
- 1장 시간: U(`_w2u`, 290 / 580)와 번갈아 2번 잰 평균이다.

| 모델 | U 290 / 580<br>ms | A 400 / 550<br>ms | 차<br>ms | top-1 float → int8<br>% (%p) |
|---|---|---|---| --- |
| Resnet18 | 17.61 | 17.61 | 0.00 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 45.56 | 44.60 | −0.96 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 44.50 | 43.76 | −0.73 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 4.67 | 4.71 | +0.04 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 9.50 | 8.99 | −0.51 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 9.52 | 9.01 | −0.51 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 75.99 | 76.04 | +0.05 | 62.41 → 60.50<br>(−1.91) |

- 밖이 290 → 400 MHz(+38 %)로 빨라졌지만, GEMM은 580 → 550 MHz(−5 %)로 느려졌다. 그래서 GEMM에 묶인 Resnet18은 그대로다. load / ALU가 많은 Resnet50과 MobileNetV2가 0.5–1.0 ms 줄었다.
- §9 비용 모델이 기대한 Resnet50 −3.6, MobileNetV2Tf −1.2 ms보다 작다. 그 모델은 GEMM 556 MHz와 ALU latency 2를 가정했다.

**빌드 3** (`..._2clka9_dma2_w2_403mhz_g580`, 같은 소스, Explore): MMCM M 81.125 / D 7, VCO 1,158.8 MHz에서 403.07(÷2.875) / 579.41(÷2) MHz다.
- WNS는 `clk_f` 0.000, `clk_s` +0.030, 클럭 사이 +0.416 / +0.582 ns다.
- 왕복 한계: 9 × 1.726 = 15.5 ns ≤ 7 × 2.481 = 17.4 ns.
- 보드 `..._2clka9_dma2_w2_403mhz_g580_rq.bin`(md5 fbb797bc): 7개 모델 conv dump 1,267개가 G와 같다.

| 모델 | U 290 / 580<br>ms | A 400 / 550<br>ms | B 403 / 579<br>ms | U → B<br>ms | top-1 float → int8<br>% (%p) |
|---|---|---|---|---| --- |
| Resnet18 | 17.61 | 17.61 | **16.90** | −0.71 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 45.56 | 44.60 | **43.09** | −2.47 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 44.50 | 43.78 | **42.28** | −2.22 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 4.67 | 4.69 | **4.56** | −0.11 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 9.57 | 9.04 | **8.80** | −0.77 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 9.58 | 9.01 | **8.88** | −0.70 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 76.13 | 76.05 | **75.64** | −0.49 | 62.41 → 60.50<br>(−1.91) |

- 2026-12-05 새벽(보드 조용함), U / A / B를 번갈아 2번 잰 평균이다.

B의 성능(single EVTA, GEMM 256 MAC / clk × 579.41 MHz, 최고 296.7 GOPS):

| 모델 | op/clk<br>MAC | GEMM 클럭<br>MHz | 최고<br>GOPS | 1장<br>ms | fps | GOPS | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---| --- |
| Resnet18 | 256 | 579.4 | 296.7 | 16.90 | 59.2 | 219 | 58.16 → 55.67<br>(−2.49) |
| Resnet50Tv | 256 | 579.4 | 296.7 | 42.28 | 23.7 | 193 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 256 | 579.4 | 296.7 | 4.56 | 219.3 | 138 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2Tf | 256 | 579.4 | 296.7 | 8.88 | 112.6 | 74 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 256 | 579.4 | 296.7 | 75.64 | 13.2 | 29 | 62.41 → 60.50<br>(−1.91) |

- GOPS = GOP × fps(GOP: Resnet18 3.700, Resnet50 8.178, VGG16 0.630, MobileNetV2 0.658, DeiT 2.182).
- top-1: conv 출력이 정확도를 잰 판과 byte까지 같아 그 값이다(§0 "정확도").
- **결정(2026-12-05): single 2clk의 기준판을 U에서 B로 바꾼다.** B가 모든 모델에서 가장 빠르고 결과 byte가 같다. 약점은 `clk_f` WNS 0.000 ns(W와 같은 여유 없음)다.
- 보관: 보드 `bit/evta_single_amul_dw_2clka9_dma2_w2_403MHz_g580_261205/`(B), `bit/evta_single_amul_dw_2clk_dma2_w2u_290MHz_261204/`(U). A는 `/lib/firmware`에만 있다.
- 만드는 명령(B): `make ip bin SYSTOLIC=1 ALUMUL=1 DWU=1 DMA=2 LOAD2P=1 GEMM=2clka ACCLAT=9 FREQ=403 GFREQ=580 IMPL_STRATEGY=Performance_ExplorePostRoutePhysOpt`, `VTA_FENCE_EDGE=1`. 출력 이름에 `_rq`를 붙여 `/lib/firmware`에 둔다. 실행 파일은 2clk 판과 같다(vtalib-systolic, `_pcsys*`).
- 남은 일: bias LOAD를 GEMM과 겹치기. 다리는 HLS를 멈출 수 없어 고리가 차면 안 된다. 그래서 bias 쓰기는 따로 길이 필요하다(HLS가 stream으로 넘기고 RTL이 빈 포트 cycle에 쓰기).

### 10.2 bias를 tile마다 다시 LOAD하지 않기 (`EVTA_BIAS_KEEP`, 2026-12-05)

- 왜: GEMM을 더 빠르게 해도 compute 모듈 안의 bias(acc) LOAD는 그대로 남는다. RTL로 겹치기(§10.1 끝) 전에 소프트웨어로 줄일 수 있는 만큼 줄였다.
- 바꾼 것(vtalib-systolic `VTABundle.cpp` `conv_kernel`, `accKeepHit`):
  - bias reset의 bias LOAD와 depthwise의 shift LOAD는 tile마다 같은 DRAM 행을 같은 acc entry로 다시 LOAD했다(필터 묶음이 하나이고 tile 크기가 같을 때).
  - 이제 EVTA·thread·종류마다 마지막 LOAD(버퍼, offset, 행 수, acc 주소)를 기억하고 같으면 LOAD를 넣지 않는다.
  - 그 사이에 이 entry를 쓰는 것은 없다. tile GEMM은 `biasAt` 아래에, shift / residual Y / pool 결과는 그 뒤에 쓴다.
  - 기억은 conv 호출의 첫 tile(offset 0, 0)과 출력 LUT LOAD(acc 0..15)에서 지운다. depthwise shift는 multiplied add(Y가 `afterBias`에서 시작)일 때 늘 LOAD한다.
  - `EVTA_BIAS_KEEP=0`이면 예전처럼 tile마다 LOAD한다. 필터 묶음이 여럿인 conv는 묶음마다 bias가 달라 그대로 LOAD한다.
- 보드(B 판, `_pcsysbk` 실행 파일 하나로 `EVTA_BIAS_KEEP=0` / `1`):
  - 7개 모델 conv dump 1,267개가 byte까지 같다. 분류와 confidence도 같다.
  - 시간은 번갈아 2번(100장씩) 잰 평균이다.

| 모델 | 끔<br>ms | 켬<br>ms | 차이<br>ms | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|
| Resnet18 | 16.90 | 16.84 | −0.06 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 43.10 | 43.00 | −0.10 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 42.28 | 42.16 | −0.11 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 4.56 | 4.56 | 0.00 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 8.79 | 8.64 | −0.15 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 8.81 | 8.66 | −0.15 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 75.69 | 75.53 | −0.17 | 62.41 → 60.50<br>(−1.91) |

- 비용 모델이 본 남은 bias 몫(0.06–0.26 ms)과 맞는다. MobileNetV2는 depthwise shift LOAD도 빠져 가장 크다(−1.7 %).

### 10.3 GEMM이 2배 빨라지면 밖에서 무엇이 남나 (비용 모델, 2026-12-05)

- 2clk 판 dump(`build/g2clk/runsim_g2`)를 B의 클럭(403 / 579 MHz)과 wgt HP 2개로 돌리고, GEMM 시간을 반으로 둔 것(H)에서 하나씩 0으로 했다. EVTA run 합, CPU 시간 빼고.

| H에서 0으로 | Resnet18<br>ms | Resnet50Tv<br>ms | VGG16<br>ms | MobileNetV2Tf<br>ms | DeiT<br>ms |
|---|---|---|---|---|---|
| H 그대로 | 8.38 | 23.68 | 2.20 | 5.17 | 6.92 |
| uop + bias LOAD | −0.39 | −0.64 | −0.04 | −0.29 | −0.24 |
| inp LOAD | −0.06 | −1.27 | −0.01 | −0.48 | −0.18 |
| wgt LOAD | −0.07 | −0.95 | −0.62 | −0.20 | −0.42 |
| out STORE | −0.26 | −1.35 | −0.03 | −1.00 | −1.01 |
| inp + wgt + STORE | −0.38 | −3.61 | −0.66 | −1.75 | −1.65 |

- 1장의 byte로 보면 모델마다 다르다.
  - Resnet50Tv: inp를 30 MB 읽어 출력(10.5 MB)의 2.9배다. filter 묶음마다 입력을 다시 읽고 tile 경계를 다시 읽는다. → schedule로 줄인다.
  - MobileNetV2Tf / DeiT: STORE byte는 출력 크기 그대로(6.7 MB)다. run이 많아(60 / 98개) run 끝 STORE가 겹치지 못한다. → 층 묶기(inverted residual)나 STORE 포트.
  - VGG16: weight 15 MB를 한 번 읽는 것 자체다. → wgt LOAD 포트를 더.
- 평균 DDR 사용은 약 2 GB/s로 포트 최고(약 5 GB/s)보다 낮다. 대역폭보다 GEMM 뒤에 숨지 못하는 시간이다.
- 순서(2026-12-05): ① schedule 다시 찾기 ② MobileNetV2 inverted residual 층 묶기 ③ STORE 포트 따로, VGG16 wgt 포트 4개.

### 10.4 B 판에서 schedule 다시 찾기, `VTASchedules.h`와 기본 판 (2026-12-05 / 06)

- **찾기:** B 판에서 `sched_search.py`로 5개 모델의 모든 conv 모양을 다시 찾았다.
  - 실행 파일은 §10.2의 `EVTA_BIAS_KEEP`이 들어간 PC 빌드다(`_pcsysTB` = `build_pc_systimedB`, `SCHED_SUFFIX`).
  - 22개 모양이 바뀌었다: Resnet50 / Resnet50Tv 8개, Resnet18 4개(3개는 Resnet50과 같은 모양), MobileNetV2Tf 11개, VGG16 2개.
  - conv0(packed 115 × 112 × 48)은 두 Resnet50 모두 1, 8, 28이다. §9.3의 1, 28, 28과 달리 입력 tile이 924 entry라 `getConv0Pack`의 1,024 안에 든다.
- **`EVTA_SCHED`로 검증(`vsched.sh`):** 모든 EVTA conv dump가 bundle의 schedule과 byte까지 같다.
  - Resnet50Tv / Resnet50 212, Resnet18 80, MobileNetV2Tf / MobileNetV2 208, VGG16 52개다(MobileNetV2는 MobileNetV2Tf의 문자열).
- **`VTASchedules.h`에 넣음(2026-12-06):** 줄마다 `was <예전 값>`을 달았다.
  - 6개 Dir의 bundle을 `gen_calib_bundle.sh`(지금 쓰는 profile)로 다시 만들었다: Resnet18, Resnet50, Resnet50Tv, MobileNetV2, MobileNetV2Tf, VGG16.
  - weights는 6개 모두 보드의 것과 byte까지 같다. `.cpp`는 conv 호출의 schedule 인자(`vtaCmdH` 뒤)만 다르다.
  - 새 실행 파일(`_pcsyssch`)과 지금 실행 파일(`_pcsysbk`)의 conv dump가 6개 모두 같다. 분류와 confidence도 같다.
  - 다시 만들지 않은 것: multi4 bundle(`gen_multi4_bundles.sh`), `MobileNetV2ValTest`. 다음에 만들 때 새 schedule이 들어간다.

B 판 1장 시간(single EVTA, OMP 1, `_pcsysbk` / `_pcsyssch` 번갈아 2번, 25장씩, 평균):

| 모델 | op/clk<br>MAC | GEMM 클럭<br>MHz | 최고<br>GOPS | 지금 → 새<br>ms | fps | GOPS | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|
| Resnet18 | 256 | 579.4 | 296.7 | 16.84 → **16.53**<br>(−1.8 %) | 60.5 | 224 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 256 | 579.4 | 296.7 | 43.06 → **42.16**<br>(−2.1 %) | 23.7 | 194 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 256 | 579.4 | 296.7 | 42.19 → **41.34**<br>(−2.0 %) | 24.2 | 198 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 256 | 579.4 | 296.7 | 4.54 → **4.54**<br>(0.0 %) | 220.3 | 139 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 256 | 579.4 | 296.7 | 8.65 → **8.37**<br>(−3.2 %) | 119.5 | 79 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 256 | 579.4 | 296.7 | 8.68 → **8.40**<br>(−3.2 %) | 119.0 | 78 | 71.80 → 68.43<br>(−3.37) |

- fps와 GOPS는 새 schedule의 값이다. GOPS = GOP × fps(§10.1 표 아래의 GOP).
- top-1: conv 출력이 정확도를 잰 판과 byte까지 같아 그 값이다(§0 "정확도").
- 12-05 아침 B(§10.1)부터 보면 bias(§10.2)와 schedule로 Resnet50Tv 42.28 → 41.34, MobileNetV2Tf 8.88 → 8.40 ms(−5.4 %)다.

다른 판에서 같은 schedule(기존 실행 파일에 `EVTA_SCHED`, 지금 / 새 번갈아 2번 평균):

| 모델 | `_alux3_400`<br>(RTL DMA 없음)<br>ms | `_alux3_dma2_400`<br>ms | multi4 `_amul_dw_dma2_396`<br>4개 동시 images/s |
|---|---|---|---|
| Resnet18 | 23.28 → 23.92 | 22.53 → 22.57 | 182.9 → 182.8 |
| Resnet50 | 62.13 → 68.39 | 57.21 → 56.95 | 69.8 → 69.6 |
| Resnet50Tv | 61.27 → 67.53 | 56.44 → 56.14 | 70.1 → 70.4 |
| VGG16 CIFAR-10 | 7.97 → 8.08 | 6.21 → 6.21 | 587.8 → 589.5 |
| MobileNetV2 | 13.39 → 16.89 | 12.08 → 11.98 | – |
| MobileNetV2Tf | 13.35 → 16.96 | 12.10 → 12.01 | 339.5 → 331.0 |

- top-1은 위 표와 같다(dump가 같다).
- RTL DMA가 없는 `_alux3_400`에서는 크게 느리다(MobileNetV2 +27 %, Resnet50 +10 %). 새 schedule은 tile이 좁은 것(예: 2, 56, 14)이 많아 짧은 DMA가 늘고, HLS load / store는 그것이 느리다.
- RTL DMA 판(`_alux3_dma2_400`)에서는 같거나 조금 빠르다. multi4는 MobileNetV2Tf만 −2.5 %고 나머지는 흔들림 안이다.
- **결정(2026-12-06): 기본 single 판 `SYS_BIN`을 B로 바꾼다**(`hw/script/run_all.sh`, `collect_hw_bundles.py`). 예전 기본은 `..._sa_alux3_400mhz_rq.bin`이다.
  - 이유: 가장 빠르고, 2clk / w2u 구조로 더 키울 수 있고, 새 schedule이 맞는 판이다.
  - 약점: B에는 ALU 확장 3이 없어 DeiT의 softmax / layer norm이 CPU로 간다(75.5 ms). DeiT는 `BIN=vtahw_zcu102_1x16_i8w8a32_16_16_19_18_sa_alux3_dma2_400mhz_rq.bin`으로 잰다.
  - DMA 없는 예전 판에서 예전 schedule로 재려면 아래 `EVTA_SCHED`(예전 값)를 준다.

```sh
# DMA 없는 예전 판(_alux3_400 등)에서 예전 schedule로 (새 bundle에)
Resnet50TvTest / Resnet50Test: EVTA_SCHED='115,112,48,64,4,1:2,16,16;56,56,64,64,3,1:2,8,56;56,56,64,256,1,1:2,8,56;56,56,256,128,1,1:2,8,56;28,28,128,512,1,1:2,7,28;28,28,512,128,1,1:2,7,28;28,28,128,128,3,1:2,14,28;28,28,512,256,1,1:2,14,28'
Resnet18Test:      EVTA_SCHED='115,112,48,64,4,1:2,16,16;56,56,64,64,3,1:2,8,56;28,28,128,128,3,1:2,14,28;28,28,128,256,3,2:2,14,14'
MobileNetV2TfTest / MobileNetV2Test: EVTA_SCHED='112,112,32,16,1,1:1,16,112;112,112,96,0,3,2:2,4,56;56,56,96,32,1,1:2,14,56;56,56,144,0,3,1:1,28,56;56,56,144,32,1,1:2,14,56;28,28,32,192,1,1:2,14,28;28,28,192,0,3,1:2,28,28;28,28,192,0,3,2:2,14,14;14,14,64,384,1,1:2,14,14;14,14,96,576,1,1:2,14,14;14,14,576,0,3,2:2,7,7'
Vgg16Cifar10Test:  EVTA_SCHED='34,32,16,64,3,1:1,16,32;16,16,64,128,3,1:2,16,16'
```

- 명령과 기록: 보드 `/home/xilinx/JO/sched/gB/`(`run_bsched.sh`, `vsched.sh`, `vsched4.sh`, `vexe.sh`, `vlist.txt`, 로그 `vsched.log`, `run400.log`, `vexe.log`).

### 10.5 GEMM 32 × 32와 DSP 한 개에 두 곱 넣기 (생각, 2026-12-06)

- **추정 도구:** `vtalib-zcu102-systolic/tests/gemm32_est.py`. 16 × 16 판의 `EVTA_REPLAY_DUMP`에서 conv마다 32 × 32 블록(입력 32채널 × 출력 32채널, 1,024 MAC/clk)의 GEMM cycle을 세고 run 시간에 바꿔 넣는다.
  - 어느 기록이 어느 conv 모양인지는 `EVTA_SCHED_LOG=2`(이번에 넣음: `schedOverride`가 호출마다 `EVTA_SCHED_CALL H,W,C,KN,KH,s:vt,th,tw`를 stderr에)로 맞춘다.
  - GEMM이 밖 시간과 다 겹친다고 보는 낙관적인 상한이다.
- **DSP 한 개에 두 곱(패킹):** 27-bit A 포트에 두 값을 2^19 간격으로 넣고 같은 B를 곱한다.
  - 입력 둘을 묶으려면 둘이 같은 weight를 곱해야 한다. 그러니 옆 픽셀이나 batch 2개만 된다(= p2c2의 p2, [evta_fusion_gemm_design.md](evta_fusion_gemm_design.md) §10).
  - weight(출력 채널) 둘을 묶으면 같은 입력을 곱하므로 어느 두 채널이든 된다. `w[o]`와 `w[o+1]`도 되지만, `w[o]`와 `w[o+16]`이면 16채널 layout을 그대로 두고 한 step에 블록 둘을 낸다. p2c2의 c2, `EVTA_ACC_KMOD`를 다시 쓴다.
  - −128을 빼는 제한(−127까지)은 A 포트에 들어가는 쪽에만 필요하다. weight면 compile 때 하므로 공짜다. 입력이면 실행 때 비교기 하나(0 cycle)다. p2c2에서 잰 정확도 변화는 0 – +0.11 %p였다.
  - 32단 cascade는 DSP 열 길이 때문에 16 + 16으로 끊어야 한다. 16단 p2c2는 끊을 필요가 없다.
- **순서(2026-12-07):** 한 축씩 늘려 각각을 잰다.
  - 0단계: 추정(아래 표).
  - 1단계: 32 × 16(입력 블록 둘씩, DSP 패킹 없이, single B). 결과 byte가 지금과 같다. int32 덧셈은 넘침까지 결합법칙이 성립해 acc + (위 + 아래) = acc + 위 + 아래이기 때문이다.
  - 2단계: 그 위에 출력 쌍(o, o + 16)을 DSP 패킹으로 넣어 32 × 32. 그 뒤 multi4 / 2클럭과 합친다.
- **0단계 추정(2026-12-07):** `gemm32_est.py`에 `32x16`(입력 블록 쌍만, 512 MAC/clk)을 더했다.
  - 원자료: B 판(GEMM 579.41 MHz)의 `EVTA_REPLAY_DUMP`, PC `build/g32/cur`, vt 1 capture `build/g32/vt1`.
  - 값은 EVTA run 시간의 합(1장, CPU 시간 빼고)이다. GEMM 시간만 바꾸고 밖(LOAD / STORE / ALU)과 다 겹친다고 본 낙관적 상한이다.
  - `F32` 17은 weight를 한 cycle에 두 줄씩 채우는 경우, 33은 한 줄씩이다.

| 모델 | 16 × 16 지금<br>256 MAC/clk<br>ms | 32 × 16<br>512 MAC/clk<br>ms | 16 × 32<br>512 MAC/clk<br>ms | 32 × 32<br>1,024 MAC/clk<br>ms | B 1장 전체<br>ms | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|
| Resnet18 | 15.19 | 9.01 / 9.50<br>(−41 %) | 8.66 / 9.15<br>(−43 %) | 5.71 / 5.95<br>(−62 %) | 16.53 | 58.16 → 55.67<br>(−2.49) |
| Resnet50Tv | 37.85 | 23.72 / 24.14<br>(−37 %) | 22.91 / 23.32<br>(−39 %) | 16.07 / 16.28<br>(−58 %) | 41.34 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 3.12 | 2.27 / 2.43<br>(−27 %) | 2.24 / 2.40<br>(−28 %) | 1.92 / 1.92<br>(−38 %) | 4.54 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2Tf | 7.29 | 6.28 / 6.28<br>(−14 %) | 5.48 / 5.50<br>(−25 %) | 4.97 / 4.99<br>(−32 %) | 8.40 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 11.64 | 7.61 / 7.63<br>(−35 %) | 7.28 / 7.30<br>(−37 %) | 5.28 / 5.29<br>(−55 %) | 75.5 | 62.41 → 60.50<br>(−1.91) |

- 칸 = `F32` 17 / 33, 괄호는 17일 때 줄어든 비율이다. 32 × 32는 B(버퍼 2배, vt 2를 픽셀로 나눔)의 값이고, A(지금 버퍼)는 MobileNetV2Tf 5.25, DeiT 4.66 ms다.
- top-1: 32 × 16은 출력 byte가 같아 지금 값 그대로다. 출력 쌍(16 × 32, 32 × 32)은 weight −127 제한으로 조금 바뀔 수 있다(p2c2 x 제한 때 0 – +0.11 %p).
- **읽은 것:**
  - Resnet / DeiT / VGG16은 32 × 16과 16 × 32가 거의 같다(차이 1–2 %p). 둘 다 2배 중 1.5–1.7배 쪽만 얻고 나머지는 밖 시간이다.
  - MobileNetV2Tf는 32 × 16이 약하다(−14 %). depthwise는 K가 없고, 1 × 1 projection / expansion conv의 입력 채널이 작아(16–96, 블록 1–6개) 홀수 블록이 많다. 16 × 32(−25 %)가 낫다.
  - weight 채우기(17 / 33)는 VGG16 말고는 거의 상관없다. VGG16은 tile이 작아 run이 짧다.
  - 32 × 32에서도 밖 시간이 남는다. Resnet50Tv는 16.07 ms 중 GEMM이 약 8 ms뿐이다. §10.3처럼 그 다음은 LOAD / STORE다.

### 10.6 multi4에 2clka (2026-12-06 / 07)

- **무엇:** multi4 tree에 `GEMM=2clka`를 넣었다. EVTA 4개 각각에 single B의 `gemm_2clka`(비동기 두 클럭 다리, acc 읽기 지연 9)가 들어간다.
  - multi4 Makefile(`GEMM=2clka`, `ACCLAT`, `GFREQ`, 이름 `_2clka9`, `_g<GFREQ>`), `hls.tcl`(`VTA_ACC_LAT`), `vivado.tcl`(EVTA마다 `CONFIG.ASYNC 1`, `CONFIG.LH`, EVTA 4개의 `gemm_2clka.xdc`).
  - `vta.cc`는 systolic tree 것을 그대로 가져왔다(acc 지연 pragma, `_w2u`의 uop LOAD 범위 검사).
- **빌드:** `VTA_CONTAIN=1 VTA_PLACE_DIRECTIVE=ExtraNetDelay_high m4_build.sh g2a SYSTOLIC=1 ALUMUL=1 DWU=1 DMA=2 GEMM=2clka ACCLAT=9 FREQ=396 GFREQ=550 IMPL_STRATEGY=Performance_ExtraTimingOpt`.
  - 자원: LUT 189.7k(69.8 %), LUT RAM 24.7k, FF 247k, BRAM 632, DSP 1,328. multi4 2clk(§8)보다 LUT 13k, LUT RAM 5.6k, FF 29k 더 쓴다. 대부분 request ring(1,490 bit × 32)과 그 레지스터다.
  - 396 / 550 MHz는 못 맞췄다. EVTA 클럭 WNS −0.737 ns, GEMM 클럭 −0.277 ns였다. PS 가까이(INT X8–55, Y159–211)의 배선 혼잡이 레벨 5 / 6이었다.
- **reset multicycle 버그:** `vivado.tcl`이 쓰는 `reset_multicycle.xdc`에 Tcl `if`가 있었다. XDC는 `if`를 못 읽어 그 줄을 통째로 버렸다(CRITICAL WARNING Designutils 20-1307).
  - 그래서 systolic 빌드는 2026-11-14부터, multi4 빌드는 2026-11-22부터 reset 경로 multicycle 2가 없었다. timing을 더 엄하게 잰 것이므로 그동안의 bitstream은 안전하다.
  - 고침(두 tree): cell 찾기를 `set_multicycle_path -from [get_cells -quiet ...]` 안에 바로 넣었다. 이번 빌드의 가장 나쁜 EVTA 클럭 경로가 이 reset 경로였다.
- **손으로 맞추기:** 배치 / 배선은 그대로 두고 클럭만 낮추고, hold와 row Y219를 정리했다. 스크립트는 `vta-hw-zcu102-multi4/hardware/xilinx/scripts/y219route/flow/`에 있다(README).

| 단계 | EVTA / GEMM 클럭<br>MHz | WNS / WHS<br>ns | row Y219 net |
|---|---|---|---|
| 빌드 그대로 | 396 / 550 | −0.737 / – | – |
| `g2a_retime.tcl`: reset multicycle 넣기, MMCM mult 71.25<br>(`gemm_2clka` max delay를 새 GEMM 주기로 다시) | 323.8 / 445.2 | 맞음 | – |
| `Y219RWRoute.java -Dtd=0` + `route_s.tcl`, `holdpin.tcl` | 323.8 / 445.2 | +0.004 / −0.011 | 0 |
| `hold_netreroute.tcl`: hold 경로의 출발 net(fanout 6)을 통째로 다시 배선 | 323.8 / 445.2 | +0.027 / +0.007 | 2 |
| RW + `route_s.tcl`, `route_s.tcl opt`, RW + `route_s.tcl` | 323.8 / 445.2 | −0.136 / +0.007 | 0 |
| `mmcm_slow_s.tcl`: EVTA 클럭만 `CLKOUT0_DIVIDE_F` 2.75 → 2.875 | **309.8 / 445.2** | **+0.003 / +0.007** | **0** |

- 남은 hold 위반(−0.011 ns, `gemm_sa_0` `rmw/s4_reg[15]` → `p3_reg[15]`)은 클럭을 낮춰도 그대로다. hold는 주기와 상관없이 경로 지연과 클럭 skew(0.207 ns)로 정해지기 때문이다.
  - 플롭을 옆 slice로 옮기기(96곳)는 못 했다. 대부분 control set(CLK / SR / CE)이 달라 배치가 거부됐고, 들어간 곳은 주변이 붐벼 net이 이어지지 않았다.
  - `route_design -pins -delay -min_delay`로는 지연을 더하지 못했다.
- 마지막 setup 경로는 `store_3/bv_reg` → `axi_xbar` `s_bresp_acc_reg/CE`다. EVTA 3(row 위)과 crossbar(row 아래) 사이로, RapidWright가 row를 비켜 돌아간 길이다.
- 9 Tf ≤ 7 Ts(GEMM 클럭 ≥ EVTA 클럭 × 9/7)는 445.2 / 309.8 = 1.44로 맞다. stuckchk는 base 밖 0이다.
- **bitstream:** `vtahw_zcu102_1x16_i8w8a32_16_15_18_17_4evta_sa_amul_dw_2clka9_dma2_310mhz_g445_hp333_rq.bin`(HP 333 MHz). 보관 `bit/evta_multi4_amul_dw_2clka9_dma2_310MHz_g445_261207/`(README, `build_info.txt`에 위 단계).
- **보드 결과(2026-12-07):** 7개 multi4 Dir(`_pcsysuop`, 12-02 빌드)을 copy i만 EVTA i에서(`MULTI_MASK` 1 2 4 8) 돌렸다. conv dump가 multi4 기본판 copy 0과 모두 같다(Resnet18 20, Resnet50 / Tv 53, VGG16 13, MobileNetV2 / Tf 52, DeiT 76 파일 × EVTA 4개, 다른 것 0). 그래서 top-1은 기본판과 같다.

4개 동시(`build/g2clk/m4perf.sh`, `-n 25`, 두 판 번갈아 2번 평균; 보드에 다른 사용자 없음, 두 번의 차이 1 % 안):

| 모델 | GOP | 기본 396 (HP 333)<br>copy당 ms / fps / GOPS | 2clka 309.8 / 445.2<br>copy당 ms / fps / GOPS | fps 차 | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|
| Resnet18 | 3.700 | 21.88 / 182.9 / 677 | 20.61 / **194.1** / 718 | +6.1 % | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 8.178 | 57.47 / 69.6 / 569 | 54.47 / **73.5** / 601 | +5.6 % | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 8.178 | 57.12 / 70.0 / 572 | 53.97 / **74.1** / 606 | +5.9 % | 76.15 → 75.29<br>(−0.86) |
| VGG16 | 0.630 | 6.79 / 588.7 / 371 | 6.70 / **597.0** / 376 | +1.4 % | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2Tf | 0.658 | 11.71 / 341.5 / 225 | 11.58 / **345.3** / 227 | +1.1 % | 71.80 → 68.43<br>(−3.37) |
| DeiT | 2.182 | 86.04 / 46.5 / 101 | 84.48 / **47.4** / 103 | +1.9 % | 62.41 → 60.50<br>(−1.91) |

- op/clk: 둘 다 EVTA마다 256 MAC(512 op)/clk. 최대 성능 4개 합: 기본 512 × 395.8 × 4 = 811 GOPS, 2clka 512 × 445.2 × 4 = 912 GOPS.
- MultiEVTAMobileNetV2Test는 `_pcsysuop` 실행 파일 문제(§8 끝)로 throughput 줄이 없다.
- EVTA 클럭이 22 % 낮은데도 빠르다. 4개가 같이 돌 때 밖(LOAD / ALU) 시간은 DDR 대기에 묻히고, GEMM 클럭 +12 %가 그대로 보이는 것으로 본다. `_w2u`(uop LOAD가 GEMM을 기다리지 않음)도 들어 있어 몫을 나누지는 못했다.
- 다음(②): ring을 좁혀(§10.7) 혼잡을 줄이고, reset multicycle을 고친 채 EVTA 360 MHz 근처로 다시 빌드한다.

### 10.7 request ring 좁히기 (설계, 2026-12-07)

- **ring의 크기:** request ring은 `clk_s`에서 `clk_f`로 가는 LUT RAM 줄이다. 한 줄(entry) 폭이 1,492 bit고 깊이가 32다.
  - 폭 = acc A 589 + acc B 589 + out 157 + GEMM 명령 154 + 표시 3. acc 포트 하나가 en 1 + we 64 + 주소 12 + 데이터 512다.
  - 깊이를 줄여서는 얻을 것이 없다. LUT RAM은 LUT 하나가 32(또는 64) 깊이라 32보다 얕게 해도 LUT 수가 같다. 깊이는 왕복 규칙(9 Tf ≤ 7 Ts)과 넘침 여유로 정한 것이다.
  - 비용은 폭에 비례한다. LUT RAM, 앞뒤 레지스터(`p_wd`, `x`), 그리고 row마다 1,492가닥 넓은 버스가 배선 혼잡을 만든다.
- **acc B는 128 bit만 쓴다:** HLS compute(`compute.v`)를 보면 B 포트 쓰기는 acc LOAD(`load_2d`의 memcpy)뿐이다.
  - 쓰기 enable은 늘 `16'hFFFF << (16 × lane)`이다(lane 0–3). AXI 한 beat(128 bit)를 512 bit 줄의 한 lane에 쓴다.
  - 그래서 ring에는 그 lane의 128 bit와 lane 번호 2 bit만 싣는다. `clk_f` 쪽에서 `{4{d}}`와 `16'hFFFF << 16 lane`으로 되살린다.
  - B 포트 읽기(ALU)는 응답 ring으로 가므로 그대로다.
  - 줄 폭 1,492 → 1,048 bit(−30 %). EVTA마다 LUT RAM 약 250개, FF 약 900개가 준다.
- **안전 장치:** `gemm_2clka` 파라미터 `BN`(기본 0 = 지금 그대로)로 켠다. B 쓰기 enable이 위 모양이 아니면 sticky `err` bit를 세운다. single B 판은 그대로 다시 만들 수 있다.
- **얼마나 오를지:** 원래 빌드는 EVTA 클럭이 −0.737 ns였다. 그중 가장 나쁜 경로들은 reset 경로였고, 이제 multicycle로 빠진다. ring 폭 −30 %가 PS 근처 혼잡을 얼마나 푸는지는 빌드해 봐야 안다. 목표는 EVTA 360 / GEMM 500 MHz다.
- **재빌드 g2b(2026-12-07):** `m4_build.sh g2b ... G2ABN=1 FREQ=360 GFREQ=500`(나머지는 §10.6과 같다).
  - EVTA 359.96 MHz +0.016 ns, GEMM 494.95 MHz(PLL이 낼 수 있는 값) +0.018 ns로 맞았다. HP만 −0.161 ns였다(RapidWright가 row를 비켜 돌린 `hpslice3` → PS `SAXIGP5` 한 net).
  - `mmcm_hp_set.tcl ... 45.0`으로 HP만 313.0 MHz로 내렸다: +0.022 ns, WHS +0.010 ns, row Y219 0, stuckchk 0. 손으로 더 고칠 것이 없었다.
  - 자원(g2a → g2b): LUT 189.7k → 184.2k, LUT RAM 24.7k → 23.7k, FF 247.3k → 237.4k.
  - bitstream `..._4evta_sa_amul_dw_2clka9_dma2_360mhz_g495_bn_hp313_rq.bin`, 보관 `bit/evta_multi4_amul_dw_2clka9_dma2_360MHz_g495_bn_261207/`.
  - 보드: 7개 모델 conv dump가 EVTA 0–3 모두 기본판과 같다(0 differ).

4개 동시 fps(`m4perf.sh`, 세 판 번갈아 2번 평균):

| 모델 | GOP | 기본 396 (HP 333) | g2a 310 / 445 | **g2b 360 / 495**<br>(HP 313) | g2b<br>GOPS | 기본 대비 | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|
| Resnet18 | 3.700 | 182.9 | 192.4 | **215.4** | 797 | +17.8 % | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 8.178 | 69.4 | 73.4 | **79.5** | 650 | +14.5 % | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 8.178 | 70.0 | 74.1 | **79.9** | 653 | +14.1 % | 76.15 → 75.29<br>(−0.86) |
| VGG16 | 0.630 | 592.1 | 597.3 | **614.0** | 387 | +3.7 % | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2Tf | 0.658 | 340.7 | 344.1 | **356.8** | 235 | +4.7 % | 71.80 → 68.43<br>(−3.37) |
| DeiT | 2.182 | 46.8 | 47.4 | **47.9** | 105 | +2.5 % | 62.41 → 60.50<br>(−1.91) |

- op/clk: EVTA마다 256 MAC. 최대 4개 합 g2b 512 × 495.0 × 4 = 1,014 GOPS(기본 811).

### 10.8 32 × 16 GEMM (`K2`, 1단계, 2026-12-07)

- **무엇:** 한 step에 입력 32채널 × 출력 16채널(512 MAC)을 계산한다. DSP 패킹은 쓰지 않는다. 16 × 16 배열 둘이 입력 블록 짝(c, c + 1)을 하나씩 맡고, 두 행을 더해 acc에 넣는다.
  - int32 덧셈은 넘침까지 결합법칙이 성립한다. 그래서 결과 byte가 16 × 16 두 step과 같다.
- **inp entry 32채널(256 bit):** inp를 128 bit 반쪽 둘로 만들고, 같은 주소의 두 반쪽을 한 번에 읽는다.
  - LOAD는 반쪽 하나씩 쓴다. inp sram index의 bit 15(`VTA_INP_HI_BIT`)가 1이면 위 반쪽이다.
  - DRAM layout(N{C/16}HW16)과 컴파일러는 그대로다. 나중에 layout을 32로 바꾸면 LOAD 한 번으로 entry를 채운다.
  - inp BRAM이 2배가 된다(64 → 128 KB, single 16 → 32 BRAM36).
- **uop:** bit 61 = `kp`(짝 step), bit 35–45 = `wgt2`(두 번째 블록의 weight). `src`는 하나라 두 반쪽이 같은 주소다.
  - `sa_uexp`가 명령의 wgt 오프셋을 `wgt2`에도 더한다. HLS compute는 바뀌지 않는다(uop를 그대로 전달한다).
- **RTL(`K2` 파라미터, 기본 0 = 지금 그대로):**
  - `sa_ctrl`: run은 (wgt, wgt2) 쌍이다. weight 채우기는 같은 주소 체인으로 bank j를 g + j(wgt), g + j + 1(wgt2)에 읽는다. wgt 메모리는 그대로다. 첫 latch는 1 cycle 늦다(17 → 18).
  - `gemm_sa`: 두 번째 `sa_array`(go 1 cycle 늦게), 짝이 아닌 step은 x = 0, 두 행을 레지스터 한 단에서 더한다(21 bit, tag + 1 cycle). DSP는 EVTA마다 256개 더 쓴다.
  - `gemm_2clka` / `gemm_2clk_bd`: `K2`를 넘긴다. inp 메모리를 wrapper 안에 두고, load가 `ld_inp`로 쓴다(clk_s 쓰기, clk_f 읽기, 지연 2).
  - single tree Makefile `K2=1`(이름 `_k2`, `GEMM=2clka DMA=2` 필요), `vivado.tcl` `CONFIG.K2`, inp_mem 대신 `ld_inp` 연결.
- **vtalib(`vtalib-zcu102-systolic`):**
  - `VTAUopPushK2`(보드 / 시뮬레이터), `evtaK2()`(`/tmp/evta_bitstream`에 `_k2`, `EVTA_K2=0|1`; 시뮬레이터는 `EVTA_K2=1`).
  - `conv_kernel`: 입력 블록을 둘씩 묶는다. c는 아래 반쪽, c + 1은 위 반쪽에 LOAD한다.
  - weight 배치:
    - `wgtAll`, 짝수 `wgtQ`(1 × 1)면 다음 entry를 쓴다(`wgt_pair_` 1).
    - 그 밖은 짝마다 [kernel][c, c + 1][KH × KW]로 LOAD한다(`wgt_pair_` KH × KW). 두 배가 된 weight가 thread 몫에 들어가고, residual add가 있으면 identity entry 아래에 있어야 짝을 짓는다.
  - 홀수 마지막 블록과 depthwise / pool conv는 짝을 짓지 않는다.
  - 시뮬레이터: inp 위 반쪽(`inp_hi_`), 짝 step의 덧셈. 시뮬레이터 `Push`가 uop의 남는 bit를 0으로 두지 않던 것도 고쳤다(보드판은 2026-12-02부터 0).
- **시험:**
  - `rtl/tb/run_gemm_sa_k2.sh`: gemm_sa K2를 bench 안의 모델과 비교한다(짝 / 혼자 run, reset 명령, 짧은 run, 빈 cycle 0 / 20 / 50 %). 7 seed 모두 PASS(첫 판의 `src2` 설계로 10 seed, 256 bit entry로 다시 7 seed).
  - `rtl/tb/run_gemm_2clka.sh` `K2=1`: 두 클럭 다리와 한 클럭 참조를 비교한다(random uop의 bit 61 / 35–45가 `kp` / `wgt2`).
  - `vtalib-zcu102-systolic/tests/run_k2_test.sh`: 시뮬레이터 conv 11개(입력 블록 2–32, 1 × 1 / 3 × 3, stride 1 / 2, vt 1 / 2, 홀수 블록)를 `EVTA_K2=0`과 `1`로 돌려 출력 hash가 모두 같다(짝 step 95,600개).
  - `run_gemm_2clka.sh` `K2=1` seed 1–3 PASS, `K2=0` seed 1–2 PASS(회귀).
- **빌드(2026-12-07):** B의 옵션에 `K2=1`(`make bin SYSTOLIC=1 ALUMUL=1 DWU=1 DMA=2 LOAD2P=1 GEMM=2clka FREQ=403 GFREQ=580 ACCLAT=9 K2=1 IMPL_STRATEGY=Performance_ExplorePostRoutePhysOpt`).
  - 403 / 580 MHz는 못 맞췄다: GEMM 클럭 −0.168 ns(2,762 endpoint), EVTA 클럭 −0.028 ns.
  - 실패 endpoint를 묶으면 request ring 읽기(`qrb` → `x`) 390, 두 배열의 weight PISO load 258, uop FIFO 167, 새 inp 메모리의 BRAM cascade 181, sa_rmw 차선 경로들이다.
  - `g2a_retime.tcl`(single도 되게 고침, `bit`)로 두 클럭을 같은 비로 내렸다: **363.4 / 522.2 MHz**, WNS +0.222 / +0.001 ns, WHS +0.007 ns.
  - 자원: DSP 589(B +256), BRAM 287(+16), LUT 54.2k, FF 71.1k.
  - bitstream `..._sa_amul_dw_2clka9_dma2_w2_363mhz_g522_k2_rq.bin`, 보관 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_363MHz_g522_261207/`.
- **보드(2026-12-07):**
  - 실행 파일 `_pcsysk2`(PC `build_pcsysk2`, 이 vtalib)를 썼다.
  - 7개 모델 conv dump 1,267개가 B(`_pcsyssch`)와 byte까지 같다(`k2cmp.sh`). 그래서 top-1은 그대로다.
  - 1장 시간은 `perfk.sh`로 쟀다(2번 번갈아 평균, 25장). `짝 끔`은 같은 판에서 `EVTA_K2=0`이다. 같은 클럭에서 32 × 16만의 효과다.

| 모델 | op/clk<br>MAC | B 403 / 580<br>ms | k2 363 / 522<br>짝 끔 ms | k2 363 / 522<br>짝 켬 ms | 짝 효과 | B 대비 | fps | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|---|
| Resnet18 | 256 / 512 | 16.54 | 18.10 | **11.80** | −34.8 % | −28.7 % | 84.7 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 256 / 512 | 42.14 | 45.92 | **30.56** | −33.5 % | −27.5 % | 32.7 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 256 / 512 | 41.34 | 45.02 | **29.83** | −33.7 % | −27.8 % | 33.5 | 76.15 → 75.29<br>(−0.86) |
| VGG16 CIFAR-10 | 256 / 512 | 4.53 | 4.95 | **4.29** | −13.2 % | −5.3 % | 233.1 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 256 / 512 | 8.37 | 8.91 | **7.78** | −12.7 % | −7.0 % | 128.5 | 58.71 → 56.27<br>(−2.44) |
| MobileNetV2Tf | 256 / 512 | 8.39 | 8.93 | **7.79** | −12.7 % | −7.1 % | 128.4 | 71.80 → 68.43<br>(−3.37) |
| DeiT-tiny | 256 / 512 | 75.65 | 76.49 | **72.04** | −5.8 % | −4.8 % | 13.9 | 62.41 → 60.50<br>(−1.91) |

- op/clk 256 / 512: 짝이 아닌 step / 짝 step. DeiT는 B처럼 ALU 확장이 없어 CPU 몫이 크다.
- 0단계 추정(§10.5)과 맞다. Resnet18은 EVTA run 15.19 → 9.01 ms(−6.18) 추정이었고, 짝 끔 → 켬 실측이 18.10 → 11.80 ms(−6.30)다.
- **403 / 580으로 다시 빌드(2026-12-07 오후, ②):** 363 / 522 빌드의 실패 경로(GEMM 클럭 끝점 기준)를 고쳤다.

| 실패 경로 묶음 | 363 / 522 빌드를 403 / 580에서<br>끝점 수 | 고친 것 | 다시 빌드<br>끝점 수 |
|---|---|---|---|
| request ring 읽기 `qrb` → `x` | 390 | `G2ABN=1`(§10.7, single tree Makefile / `vivado.tcl`에도 넣음, 이름 `_bn`) | 12 |
| PISO load `gcr` → `piso.sr`(배열 둘) | 258 | `sa_array.v` `gcr`에 `max_fanout 16`(합성이 복제) | 0 |
| inp BRAM cascade `im` → `im` | 181 | `gen_gemm_2clk_bd.py` `im0` / `im1`에 `cascade_height 1` | 0 |
| `sa_dw` 곱(LUT 8 × 8) | 50 | 곱을 2단으로, delay line 한 칸 짧게(지연 그대로) | 다음 빌드에서 0 |

  - 첫 빌드(위 세 가지): EVTA +0.015, GEMM −0.042 ns(104: `sa_dw` 46, uop 확장기 → `sa_ctrl` FIFO 16 …). 배선 뒤 `phys_opt_design -directive AggressiveExplore` 한 번으로 0.000이 됐다(`build/arch_k2bn_po/`, 보드 시험만 하고 보관하지 않음).
  - 둘째 빌드(+ `sa_dw`, `BUILD_TAG=dwp`): 빌드만으로 EVTA 403.07 +0.030, GEMM 579.41 0.000, HP +0.109 ns, WHS +0.010. LUT 53.5k, FF 71.5k, DSP 589, BRAM 287.
  - 시험: `run_gemm_2clka.sh` K2=1, `run_g2sys.sh` ASYNC=1 BN=1, `run_gemm_sa_k2.sh` PASS; `sa_dw`는 `gen_dw_vectors.py` + `run_xsim.sh` 3 seed PASS.
  - bitstream `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_rq.bin`(이름에서 `_dwp` 뺌), 보관 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_403MHz_g580_261207/`. **single 기본 `SYS_BIN`(12-07 오후부터).**
  - 보드: 7개 모델 conv dump 1,267개가 B와 같다. 1장 ms(B / k2 363 / 이 판, 번갈아 2번): Resnet18 16.54 / 11.81 / **10.86**, Resnet50 42.14 / 30.57 / **28.50**, Resnet50Tv 41.34 / 29.84 / **27.85**, VGG16 4.54 / 4.29 / **4.17**, MobileNetV2 8.36 / 7.78 / **7.39**, MobileNetV2Tf 8.38 / 7.80 / **7.37**, DeiT 75.47 / 72.02 / **71.51**([evta_perf_latest.md](evta_perf_latest.md) §0에 op/clk, fps, top-1 표).
  - 클럭 비(10 %)만큼 줄지 않는 것(Resnet18 −8 %)은 GEMM 밖(LOAD / STORE, CPU) 몫이다.
- 다음: 2단계 32 × 32(§10.9).
- **k2 판에서 schedule 다시 찾기(2026-12-07, ③):** `sched_search.py`로 5개 모델(Resnet18, Resnet50 / Tv, MobileNetV2Tf, VGG16)의 모든 conv 모양을 k2 판(363 / 522, 짝 켬, `_pcsysTK` = PC `build_pc_systimedK`)에서 찾았다. 22분 걸렸다.
  - 가장 빠른 후보와 지금 값(B에서 찾은 `VTASchedules.h`)의 차이가 모양마다 0.04 ms 이하, conv 문장 합으로 0.3 % 이하다(Resnet18 10.400 → 10.374, Resnet50Tv 26.878 → 26.804, MobileNetV2Tf 6.624 → 6.617, VGG16 2.851 → 2.847, Resnet50 27.500 → 27.415 ms).
  - 흔들림 안이라 바꾸지 않는다. 짝 짓기는 tile 모양이 아니라 입력 블록을 둘씩 묶을 뿐이라, 가장 좋은 tile이 B와 같다.
  - 기록: 보드 `/home/xilinx/JO/sched/gK/`(`run_ksched.sh`, `run.log`, 모델별 dir; 171 MB).

### 10.9 32 × 32 GEMM 설계 (`O2`, 2단계, 2026-12-07)

- **무엇:** 한 step에 입력 32채널 × 출력 32채널(1,024 MAC/clk)을 계산한다. 32 × 16(`K2`)에 출력 블록 쌍(커널 k, k + 1)을 더한 것이다.
- **두 단계로 나눈다:**
  - 2a: 16 × 16 배열 4개, DSP 패킹 없음. 이것이 32 × 32다. 결과가 지금과 byte까지 같아 dump 비교로 검증된다.
  - 2b: 배열 안만 DSP 패킹(DSP 하나에 weight 둘, §10.5)으로 바꾼다. weight −127 제한이 bundle에 들어가 출력이 조금 바뀐다. multi4에 넣으려면 이것이 필요하다.
- **2a의 DSP:** single은 지금 589 / 2,520이다. 배열 2개(+512)를 더하면 약 1,100(44 %)이라 들어간다.
- **원칙: K2의 inp처럼 entry를 32채널로 넓히고, 위 / 아래 반쪽을 위치로 고정한다.** 그러면 결과 행을 bank에 바꿔 넣는 mux가 없다.
  - inp: K2 그대로(256 bit entry, 반쪽 = 입력 블록 c / c + 1).
  - wgt: 커널 k의 16 × 16 entry(c, c + 1)는 아래 반쪽, 커널 k + 1의 것은 같은 offset의 위 반쪽(+ 1,024 = bit 10)이다. 채우기는 bank j를 g + j .. g + j + 3에 wgt, wgt2, wgt ^ H, wgt2 ^ H로 읽어 위 배열 둘(k), 아래 배열 둘(k + 1)에 넣는다.
  - acc / out: entry 32채널(1,024 bit) = 반쪽 둘(각 2,048 × 512 bit). 위 반쪽 = 커널 k, 아래 반쪽 = 커널 k + 1. 주소 bit 11(`VTA_ACC_HI_BIT`)이 반쪽을 고른다.
  - 행 합: 위 두 배열 → `sa_rmw` 0(acc 아래 반쪽), 아래 두 배열 → `sa_rmw` 1(위 반쪽). 배선이 고정이다.

| 부분 | 지금 (`K2`) | 2a (`K2` + `O2`) |
|---|---|---|
| 배열 | 2개: (c, k), (c + 1, k) | 4개: 위 둘 + (c, k + 1), (c + 1, k + 1) |
| wgt 메모리 | 그대로 | 그대로(커널 k + 1은 위 반쪽, bit 10) |
| weight 채우기 | bank j를 g + j, g + j + 1, 첫 latch 18 cycle | g + j .. g + j + 3(wgt, wgt2, ^ H), 첫 latch 20 cycle |
| 행 합 | 2행 → 1행 | 2행 → 1행이 둘, 각자 `sa_rmw`로 |
| acc / out | BD 메모리 하나(4,096 × 512 bit) | 반쪽 둘(bit 11), RTL 안(K2의 inp처럼) |
| `sa_rmw` | 하나 | 반쪽마다 하나, 같은 주소(bit 11 뺀 것) |
| uop | bit 61 `kp`, 35–45 `wgt2` | + bit 60 `op`(출력 짝) |
| HLS compute, load, store | acc / out을 한 메모리로 봄 | 그대로(평평한 주소, bit 11로 반쪽) |

- **짝 짓기(K2와 O2 모두):** 하드웨어로는 "entry가 32채널"이라는 뜻일 뿐이다. vtalib가 짝을 짓는 이유는 DRAM layout N{C/16}HW16에서 블록 c와 c + 1이 떨어져 있기 때문이다.
  - 입력: 한 entry의 두 반쪽을 LOAD 두 번(아래 / 위)으로 채운다. 출력: 커널 k + 1의 tile은 acc / out 위 반쪽의 같은 offset이고, STORE는 지금처럼 커널마다 따로 한다.
  - 블록 수가 홀수면 마지막 블록은 혼자다(MobileNetV2 144채널 = 9블록 등). uop의 `kp` / `op`가 0이면 그쪽 배열은 쉰다(x = 0, 행을 쓰지 않음).
  - layout을 N{C/32}HW32로 바꾸면 LOAD / STORE 한 번이 되지만 CPU 연산, transpose, depthwise가 모두 16 블록 layout이라 지금은 하지 않는다.
- **짝이 아닌 출력(`op` = 0: depthwise, 홀수 마지막 커널, fc, matmul, pool, identity GEMM):** 위 / 아래 배열 쌍에 같은 weight(wgt, wgt2)를 넣어 두 반쪽에 같은 행이 가고, dst bit 11의 반쪽만 쓴다. 고르는 것은 채우기 주소와 쓰기 enable뿐이고 결과 행에는 mux가 없다.
  - depthwise는 나중에 (c, k) = (k, k), (k + 1, k + 1)만 대각 weight로 두면 블록 둘을 한 step에 할 수 있다(교차 배열 weight 0).
- **bias reset:** 커널 k의 bias는 아래 반쪽, k + 1의 bias는 위 반쪽의 같은 offset에 LOAD한다. `sa_rmw`마다 자기 반쪽에서 읽으므로 복사(`biasRep`)가 필요 없다.
- **명령:** GEMM insn은 바꾸지 않는다. 짝 표시는 uop bit 60(빈 bit 46–60 중 하나)이라 HLS IP도 K2처럼 그대로다.
- **vtalib (`evtaO2`, 이름 `_o2`):**
  - `conv_kernel`: thread의 커널을 둘씩 묶어 k는 acc 아래 반쪽, k + 1은 위 반쪽의 같은 offset에 둔다. 한 반쪽에 커널 `nFilterinLoop` / 2개가 들어간다.
  - weight LOAD: 짝수 커널의 행은 아래 반쪽, 홀수 커널의 행은 같은 offset + 1,024에(LOAD 둘, DRAM stride 2배).
  - 시뮬레이터가 같은 규칙으로 계산해 PC에서 `run_k2_test.sh`처럼 비교한다.
- **처음 안(버림):** acc를 entry % 2로 나누고 `EVTA_ACC_KMOD=2`(커널 간격 KS 홀수)로 k / k + 1을 다른 bank에 두는 안이었다. 어느 행이 bank 0인지 dst에 따라 바뀌어 512 bit × 2의 2:1 mux와 insn 필드(`ks`, `wks`)가 필요했다. 반쪽을 위치로 고정하면 셋 다 없어진다.
- **구현(2026-12-07, RTL 파라미터 `O2`, 기본 0 = 지금 그대로; `K2`가 필요):**
  - weight는 처음 안의 "4 entry 연속" 대신 acc처럼 반쪽으로 둔다. vtalib의 conv는 wgt [0, 1024), acc [0, 2048)만 쓰므로 커널 k + 1은 같은 offset의 위 반쪽(wgt + 1024 = bit 10, acc + 2048 = bit 11)이다. 하드웨어는 `wgt ^ H`로 읽어 주소 필드가 필요 없다.
  - `sa_uexp`: uop bit 60(`op`)을 step 맨 위에 싣는다.
  - `sa_ctrl`: run = (wgt, wgt2, op). 채우기 4 cycle: wgt, wgt2, op면 wgt ^ H, wgt2 ^ H, 아니면 wgt, wgt2를 한 번 더(짝이 아닌 step은 두 배열 쌍이 같은 행을 내고 dst bit 11의 반쪽만 쓴다). 첫 latch 20 cycle. tag에 `op`.
  - `gemm_sa`: 배열 3 / 4(go 2 / 3 cycle 늦게), 아래 행 합(dw 행도 같은 mux로), 반쪽마다 `sa_rmw`(주소는 bit 11을 뺀 것; 유효 = op 또는 dst bit 11이 그 반쪽). bias row는 자기 반쪽에서 src를 읽는다. done / token은 두 `sa_rmw`의 OR.
  - `gemm_2clka`: 반쪽 1의 acc A / B, out port. HLS 접근은 주소 bit 11로 반쪽을 고르고, 읽기 응답만 2 cycle 늦은 bit 11로 512 bit 2:1(GEMM 클럭, BRAM 출력 register와 `r` 사이).
  - `gemm_2clk_bd`(`gen_gemm_2clk_bd.py`): acc 반쪽 2 × 2,048 × 512 bit, out 반쪽 2 × 2,048 × 128 bit를 안에 둔다. store는 `st_out`(clk, 지연 2, 2 cycle 늦은 bit 11로 128 bit 2:1)으로 읽는다.
  - Makefile `O2=1`(이름 `_o2`, `K2=1` 필요), `vivado.tcl`: acc_mem / out_mem을 만들지 않고 store를 `st_out`에 연결, store `RD_LAT 2`.
  - vtalib(`vtalib-zcu102-systolic`): `VTAUopPushO2`, `evtaO2()`(`_o2`, `EVTA_O2=0|1`; 시뮬레이터 `EVTA_O2=1`), `conv_kernel`의 `o2`: 커널 f를 반쪽 f % 2의 slot f / 2에 둔다(acc tile, bias, weight, residual은 짝수 커널 tile 다음 홀수 커널 tile). GEMM은 nF / 2 짝을 op step으로, 홀수 마지막 커널은 따로. reset / bias reset / ALU / epilogue는 반쪽마다, STORE는 커널마다(burst는 반쪽마다 하나). depthwise, 붙인 pool, 곱셈 더하기(`madd`)는 아직 O2를 쓰지 않는다. `nFilterinLoop`는 지금과 같다(반쪽마다 자리가 남으므로 2배로 늘리는 것은 다음).
  - 시뮬레이터: op step은 두 반쪽을 계산한다(`VTA_UOP_O2`, `VTA_ACC_HALF`, `VTA_WGT_HALF`). bias reset GEMM은 시뮬레이터에 없어 보드에서만 확인된다.
- **시험(2026-12-07):**
  - `rtl/tb/run_gemm_sa_o2.sh`: gemm_sa K2 + O2를 bench 안의 모델과 비교(짝 / 혼자 출력, kp, reset, bias reset의 src 반쪽, 빈 cycle 0 / 20 / 50 %). seed 8개 PASS(op 0 %, 100 % 포함).
  - `vtalib-zcu102-systolic/tests/run_o2_test.sh`: conv 11개를 `EVTA_K2` 0 / 1 × `EVTA_O2` 0 / 1로 돌려 출력 hash가 넷 다 같다(op step 44,100개). `run_epi_test.sh`를 `EVTA_O2=1 EVTA_K2=1`로: epilogue 66가지 × 4 방식 모두 0 differ.
  - `run_gemm_2clka.sh K2=1 O2=1`, `run_g2sys.sh ASYNC=1 BN=1 K2=1 O2=1`(store port `st_out`으로 out 전체도 읽어 비교): 결과는 아래 빌드와 함께 적는다.
- **시험 순서:** `tb_gemm_sa_k2`를 O2로 넓힘 → `tb_gemm_2clka` / `tb_g2sys`(반쪽, bias) → vtalib 시뮬레이터 비교 → 빌드 → 보드 dump 비교.
- **얼마나:** 0단계 추정(§10.5, B 판 기준)으로 Resnet18 EVTA run 9.01 ms(32 × 16) → 5.71 ms(32 × 32)다. 32 × 16의 실측이 추정과 맞았으므로(−6.30 / −6.18 ms) 약 −3 ms를 상한으로 본다.
- **걱정:** 배열 4개가 580 MHz를 지킬지(weight PISO fan-out, 행 합). acc가 BD에서 RTL로 들어오며 HLS 쪽 읽기 port가 반쪽 둘을 고르는 mux(512 bit 2:1)가 하나 생긴다. 이것은 HLS 클럭(403 MHz) 쪽이다.

### 10.10 32 × 32 GEMM 2b: DSP 하나에 weight 둘 (`PK`, 2026-12-07)

- **왜 2a를 보드에 못 올렸나:** 2a(16 × 16 배열 4개) 빌드는 배치에서 실패했다. 배열 DSP 1,024개(16개씩 세로 cascade)가 필요한데 Y219 아래 pblock에는 828개뿐이다. 2a는 시뮬레이션으로만 검증하고(§10.9) 2b로 간다.
- **무엇:** K2의 16 × 16 배열 두 개를 11-28 packing 실험 배열(`sa_array_pk`, `sa_pe_pk`)로 바꾼다. DSP 하나의 A port(27 bit)에 커널 k와 k + 1의 weight를 2^19 간격으로 넣고, 같은 x를 곱해 곱 둘을 얻는다.
  - 열 아래에서 두 lane을 나눈다: 아래 = P[18:0], 위 = P[38:19] + P[18]. 아래 lane은 acc 아래 반쪽, 위 lane은 위 반쪽으로 간다.
  - 배열 DSP는 512개로 K2 판과 같다. acc / out 반쪽, `op` bit, 두 클럭 다리, BD wrapper, vtalib 배치는 O2(2a) 그대로다.
- **weight 채우기(`sa_array_pk` `SPLIT`):** `sa_ctrl` O2는 bank j를 g + j에 wgt(커널 k), g + j + 2에 wgt ^ H(커널 k + 1)로 읽는다.
  - 배열은 아래 lane을 g + j에 잡아 두고(`stg`), 위 lane을 한 번 register에 받은 뒤(`hr`) g + j + 3에 둘을 합쳐 PISO에 넣는다. 채우기가 g + 3부터 sa_array와 같아 첫 latch는 21 cycle이다(`sa_ctrl` `PK` +1).
  - 짝이 아닌 step은 두 lane에 같은 weight가 들어가 2a와 같은 행이 나온다.
  - 열 아래 lane 분리로 행이 1 cycle 늦어(tag `TD` + `PK`), dw 행도 1 cycle 늦춰 같은 덧셈기에 넣는다.
- **weight −128 제한:** 위 lane의 −128 × 2^19와 음수 아래 lane이 27 bit A를 넘고, 아래 lane에 −128 × −128 16개가 들어오면 19 bit를 넘는다. 그래서 GEMM weight는 −127..127이어야 한다.
  - vtalib(`_o2pk` 판, 또는 `EVTA_WCLIP=1`): 런타임의 wgt LOAD(`cmd_queue.h` `ClipWgt`)가 LOAD 전에 DRAM의 그 영역에서 −128을 −127로 바꾸고 flush한다. 상수 weight는 처음 한 번만 바뀐다.
  - 실행 때 만드는 weight(attention matmul 셋)는 만드는 곳에서 바꾼다(`wclipBuf`). replay는 런타임 LOAD를 지나지 않기 때문이다.
  - 같은 실행 파일을 K2 판에서 `EVTA_WCLIP=1`로 돌리면 2b와 같은 byte가 나와야 한다. 이것이 보드 검증의 기준이다.
  - K2 판, `EVTA_WCLIP=1` 대 끔(7개 모델 conv dump): Resnet18 / Resnet50 / VGG16은 −128 weight가 없어 0 differ다. Resnet50Tv 160 / 212, MobileNetV2 168 / 208, MobileNetV2Tf 192 / 208, DeiT 257 / 295 file이 바뀐다. 정확도는 따로 잰다.
  - 새 vtalib(`_pcsysO`)는 O2 / clip이 꺼진 K2 판에서 기존 `_pcsys`와 7개 모델 dump가 같다.
- **시험(2026-12-07):**
  - `rtl/tb/run_gemm_sa_o2.sh` `PK=1`(weight −127..127): seed 3개 + 조건 5가지(짝 0 / 100 %, 빈 cycle 0 / 50 %, bias reset 많이) PASS. `PK=0`(2a), `run_gemm_sa_k2.sh` 회귀 PASS.
  - `rtl/tb/run_gemm_2clka.sh K2=1 O2=1 PK=1`: DUT는 2b, 기준(`gemm_sa` 한 클럭)은 2a로 두고 byte 비교(dw / bias / rq / 짝 / 혼자 무작위): PASS.
  - `rtl/tb/run_g2sys.sh ASYNC=1 BN=1 K2=1 O2=1 PK=1`(생성기 `WCLIP`, `NOBIAS`): seed 3개 PASS.
- **첫 빌드(403 / 580, `..._403mhz_g580_bn_k2_o2pk`):** 배치는 됐지만 timing을 못 맞췄다: GEMM −0.233 ns(2,734 끝점), EVTA −0.124 ns(593, HLS compute 쪽). LUT 66.2k, FF 87.1k, BRAM 287.

| GEMM 클럭 실패 묶음 | 끝점 | 최악<br>ns | 고친 것(다시 빌드 `t2`) |
|---|---|---|---|
| request ring 읽기 `qrb` → `x` | 201 | −0.214 | (그대로) |
| uop 확장기 출력 `od` → `od` | 80 | −0.237 | (그대로) |
| `sa_dw` 곱 | 70 | −0.233 | 곱을 DSP로(`use_dsp`, 48개, 지연 같음) |
| dw 행 선택(tag → 2 × 320 mux) | 94 | −0.217 | 선택을 2 cycle 일찍 받아 register 둘로 복제, dw 행도 반쪽마다 복사 |
| `sa_rmw` 둘의 round 상수 → 덧셈 | 221 | −0.167 | 합성이 두 반쪽 것을 하나로 합쳐 fan-out 2배: `max_fanout 16` |
| wgt BRAM → pack 덧셈 → PISO | 97 | −0.200 | 위 lane을 register에 받고 한 cycle 뒤 pack(채우기 +1 cycle) |
| 아래 lane 저장 enable(`glr`, `g1`) | 190 | −0.107 | `max_fanout 16` |

- **첫 빌드를 클럭만 낮춰 보드에(`g2a_retime.tcl`):** 배치 / 배선은 그대로 두고 두 클럭을 같은 비로 내렸다.
  - **348.4 / 500.8 MHz**, WNS +0.234 / +0.002 ns, HP 333.0 MHz +0.014 ns, WHS +0.001 ns.
  - 자원: LUT 66.2k, FF 87.1k, DSP 589(K2 판과 같음), BRAM 287. 2a(DSP 약 1,100)보다 DSP가 511개 적다.
  - bitstream `..._sa_amul_dw_2clka9_dma2_w2_348mhz_g501_bn_k2_o2pk_rq.bin`(시험판, 보관하지 않음; `t2`를 기다림).
- **보드 검증(2026-12-07):** 실행 파일 `_pcsysO`(PC `build_pcsysO`, 이 vtalib). 기준은 같은 실행 파일을 K2 판(403 / 580)에서 `EVTA_WCLIP=1`로 돌린 dump다(`o2cmp.sh`).
  - **첫 비교는 틀렸다.** Resnet50Tv, MobileNetV2Tf, DeiT의 몇 file이 기준과 달랐고, 한 conv 안에서 한 출력 채널만 틀렸다(MobileNetV2Tf conv 29, 블록 3의 lane 2).
  - **원인: replay가 runtime clip을 지나지 않았다.** 모양이 같은 conv는 첫 conv의 기록(record)을 다른 buffer로 relocate해 다시 쓴다. 그 wgt LOAD는 `LoadBuffer2D`를 거치지 않으므로, 둘째 conv weight의 −128이 그대로 위 lane에 들어갔다. conv 29는 conv 23의 기록을 썼다.
  - **고침(`cmd_queue.h` `RunReplay`):** relocate한 wgt LOAD 영역을 replay 전에 clip한다. DRAM 주소(`phy / elem_bytes + elem_offset`)마다 한 번만 한다(`ClippedWgt`).
  - 고친 뒤 7개 모델 conv dump 1,267개가 기준과 **byte까지 같다.** 같은 2b 판에서 `EVTA_O2=0`(짝 출력 없이 packed 배열만)도 같다. 그래서 packed 배열의 짝이 아닌 step도 맞다.
- **1장 시간(2026-12-07 밤, `perfk.sh`, 25장, 두 판 번갈아 2번 평균):**

| 모델 | op/clk<br>MAC | K2 bn<br>403 / 580 ms | 2b, O2 끔<br>348 / 501 ms | 2b, O2 켬<br>348 / 501 ms | 같은 클럭<br>O2 효과 | fps<br>(2b, O2 켬) | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|---|
| Resnet18 | 512 / 1,024 | **10.87** | 13.63 | 12.14 | −10.9 % | 82.4 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 512 / 1,024 | **28.55** | 35.09 | 32.69 | −6.8 % | 30.6 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 512 / 1,024 | **27.89** | 34.16 | 31.75 | −7.1 % | 31.5 | 75.54 → 75.50<br>(val 10,000장) |
| VGG16 CIFAR-10 | 512 / 1,024 | **4.12** | 5.91 | 5.82 | −1.5 % | 171.8 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 512 / 1,024 | **7.37** | 8.62 | 9.12 | +5.8 % | 109.6 | 58.71 → 56.27 → 56.08<br>(10,000장) |
| MobileNetV2Tf | 512 / 1,024 | **7.39** | 8.63 | 9.13 | +5.8 % | 109.5 | 68.87 → 68.91<br>(val 10,000장) |
| DeiT-tiny | 512 / 1,024 | **71.49** | 76.07 | 75.76 | −0.4 % | 13.2 | 60.50 → 60.53<br>(10,000장) |

- op/clk: K2 판 / 2b 판의 짝 step. 2b의 짝이 아닌 출력(`op` = 0)은 512 MAC이다.
- top-1: Resnet18 / Resnet50 / VGG16은 −128 weight가 없어 출력이 K2와 같다(값 그대로). 나머지 넷은 2b 판에서 10,000장을 다시 쟀다. 화살표 왼쪽이 K2 판(clip 없음), 오른쪽이 2b 판이다(MobileNetV2 / DeiT ImageNetV2, MobileNetV2Tf / Resnet50Tv ImageNet val 앞 10,000장). 차이는 ±0.2 %p 안으로, 10,000장의 흔들림 수준이다.
- **같은 클럭의 O2 이득이 추정보다 작다.** Resnet18 −1.49 ms로, 0단계 추정(§10.5, 32 × 16 → 32 × 32에서 약 −3.3 ms)의 절반쯤이다.
- **MobileNetV2 둘은 O2로 오히려 6 % 느리다.** 아직 재지 않았다. 후보는 다음과 같다.
  - weight 채우기가 18 → 21 cycle이라 짧은 weight run이 많은 1 × 1 conv에서 손해다.
  - vtalib 첫 판이 reset, bias LOAD, ALU, 잔차 GEMM, STORE를 반쪽마다 따로 내어 명령 수가 늘었다.
  - `nFilterinLoop`를 그대로 둬서 GEMM만 반이 되고 입력 LOAD와 tile 수는 그대로다.
  - O2 호출은 bias 재사용(`EVTA_BIAS_KEEP`)을 끈다(`accKeepClear`).
- **2b 판은 아직 K2 판보다 느리다.** 클럭이 14 % 낮기 때문이다. O2를 꺼도 Resnet18 13.63 ms로, 클럭 비만이면 12.6 ms여야 한다. 짝이 아닌 step의 채우기(+3 cycle)와 반쪽마다 낸 명령이 그 차이로 보인다.
- **다시 빌드 `t2`(403 / 580, 위 표의 고친 것, `Performance_ExplorePostRoutePhysOpt`): 실패(2026-12-08 01:07).**
  - 배선 중간까지는 WNS −0.142 ns였다. 그러나 row Y219 바로 아래 한 노드(`INT_X53Y218`)에서 HLS compute net 둘이 겹친 채 끝났다(DRC RTSTAT-6, bitstream 없음).
  - 그 겹침을 풀려던 배선이 timing을 무너뜨렸다: EVTA −2.875 ns, GEMM −2.334 ns, HP −0.011 ns.
  - 첫 빌드(같은 RTL에서 위 고침만 없음)는 배선이 끝났으므로, 고침 자체보다 배치의 운으로 본다.
  - 다른 전략 둘로 동시에 다시 빌드했다(01:09 → 02:10).

| 빌드 | 전략 | GEMM 클럭 WNS<br>ns (끝점) | EVTA 클럭 WNS<br>ns (끝점) | HP<br>ns |
|---|---|---|---|---|
| `t2` | `Performance_ExplorePostRoutePhysOpt` | 배선 실패 | 배선 실패 | – |
| `t3` | `Performance_ExtraTimingOpt` | −0.252 (1,819) | −0.008 (13) | +0.409 |
| **`t4`** | `Congestion_SpreadLogic_high` | **−0.167** (1,361) | −0.023 (29) | +0.424 |

- **t4의 남은 GEMM 클럭 경로**(`pkpaths.tcl`): uop FIFO 포인터 → 펼치기 출력(`wp` → `od`) 80, `sa_rmw` requantize 단 `h6` → `o7` 두 반쪽 121, round 상수 → `t5` 약 150, `o7` → out 반쪽 BRAM 약 50, ring `qrb` → `x` 25. 한 곳이 아니라 RMW가 둘이 된 뒤 고르게 퍼져 있다.
  - 배선 뒤 `phys_opt_design`(AggressiveExplore, AlternateFlowWithRetiming, 다시 AggressiveExplore)은 EVTA를 0.000으로 만들었지만 GEMM은 −0.167 그대로였다.
- **t4를 클럭만 낮춰(`g2a_retime.tcl`, MMCM mult 73.25):** **363.9 / 523.2 MHz**, WNS EVTA +0.246 / GEMM 0.000 / HP +0.424 ns, WHS +0.010 ns. 자원 LUT 64.9k, FF 88.5k, BRAM 287, DSP 605(`sa_dw` 곱을 DSP로 옮겨 +16).
  - bitstream `..._sa_amul_dw_2clka9_dma2_w2_364mhz_g523_bn_k2_o2pk_rq.bin`, 보관 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_o2pk_364MHz_g523_261208/`(README, `build_info.txt`에 위 단계).
  - 보드: 7개 모델 conv dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다(0 differ).
- **1장 시간(2026-12-08 새벽, `perfk.sh`, 25장, 세 줄 번갈아 2번 평균):**

| 모델 | K2 bn<br>403 / 580 ms | 2b, O2 끔<br>364 / 523 ms | 2b, O2 켬<br>364 / 523 ms | 같은 클럭<br>O2 효과 | fps<br>(2b, O2 켬) | 348 / 501 판<br>O2 켬 ms |
|---|---|---|---|---|---|---|
| Resnet18 | **10.87** | 13.20 | 11.79 | −10.7 % | 84.8 | 12.14 |
| Resnet50 | **28.55** | 34.12 | 31.95 | −6.4 % | 31.3 | 32.69 |
| Resnet50Tv | **27.88** | 33.27 | 31.00 | −6.8 % | 32.3 | 31.75 |
| VGG16 CIFAR-10 | **4.13** | 5.85 | 5.77 | −1.4 % | 173.3 | 5.82 |
| MobileNetV2 | **7.37** | 8.42 | 8.91 | +5.8 % | 112.2 | 9.12 |
| MobileNetV2Tf | **7.39** | 8.44 | 8.94 | +5.9 % | 111.9 | 9.13 |
| DeiT-tiny | **71.52** | 75.75 | 75.48 | −0.4 % | 13.2 | 75.76 |

- op/clk(GEMM 클럭): K2 512, 2b 짝 step 1,024 MAC. top-1은 위 348 / 501 표와 같다(출력 byte가 같은 판).
- 클럭이 4.5 % 올라 2b가 3 % 안팎 빨라졌지만 아직 K2 판보다 느리다.
- **O2를 꺼도 클럭 비보다 느리다.** Resnet18 K2 10.87 ms를 클럭 비(403.07 / 363.94)로 늘리면 12.04 ms인데 2b O2 끔은 13.20 ms(+9.6 %)다. 후보:
  - 짝이 아닌 step의 weight 채우기(K2 18 → 2b 21 cycle).
  - 이름의 `_o2pk`로 켜지는 weight clip: replay마다 relocate 목록을 돌며 hash를 찾는다(§12.6 리뷰 메모). K2 판에서 `EVTA_WCLIP=1`로 따로 재면 나뉜다.
- **두 후보를 나눠 잼(2026-12-08):** 같은 실행 파일로 `EVTA_WCLIP` 0 / 1, `EVTA_O2` 0 / 1을 번갈아 쟀다(25장 × 4, 2번 평균, ms).

| 모델 | K2 판<br>clip 끔 | K2 판<br>clip 켬 | 2b O2 끔<br>clip 끔 | 2b O2 켬<br>clip 끔 | 2b O2 켬<br>clip 켬 |
|---|---|---|---|---|---|
| Resnet18 | 10.89 | 12.26 | 11.80 | **10.36** | 11.79 |
| Resnet50Tv | 27.88 | 31.20 | 29.96 | **27.57** | 31.03 |
| VGG16 CIFAR-10 | 4.13 | 5.62 | 4.36 | 4.26 | 5.77 |
| MobileNetV2Tf | 7.40 | 7.99 | 7.85 | 8.31 | 8.94 |
| DeiT-tiny | 71.38 | 75.28 | 71.99 | 71.62 | 75.42 |

  - **"O2를 꺼도 느린" 것은 거의 다 weight clip이었다.** clip을 빼면 2b O2 끔 Resnet18 11.80 ms는 K2를 클럭 비로 늘린 12.04 ms보다 빠르다. 채우기 3 cycle은 보이지 않는다.
  - **clip은 첫 장에 한 번 드는 비용이다(약 130 ms).** K2 판에서 장 수를 20 / 200장으로 바꿔도 clip 켬 / 끔의 전체 시간 차가 VGG16 143.5 / 125.6, Resnet18 128.8 / 131.3 ms로 같다. 첫 장이 weight 전체(VGG16 15 MB)를 캐시를 쓰지 않는 buffer에서 byte씩 훑기 때문이다. `perfk.sh`는 전체 시간 / 장 수라 이것이 장마다 1.3–1.5 ms로 보였다.
  - replay마다 relocation 목록을 도는 부분은 사본마다 한 번으로 고쳤다(`cmd_queue.h` `wclip_done`). dump 1,267개는 그대로 같고 시간은 0.1 ms쯤 줄었다.
  - **그래서 장당 시간은 clip 끔 열이 맞다.** 2b(364 / 523)가 K2(403 / 580)보다 Resnet18(10.36 < 10.89), Resnet50Tv(27.57 < 27.88)에서 이미 빠르다. 첫 장 비용은 64 bit 단위로 훑거나 bundle을 만들 때 weight를 −127로 고치면 없어진다.
- **MobileNetV2의 O2 손해(`EVTA_REPLAY_LOG=2`, `EVTA_REPLAY_DUMP`):** EVTA run 합이 5.54 → 5.77 ms다. GEMM 반복은 12 %만 줄고(depthwise는 O2를 쓰지 않음) 명령이 7,824 → 9,316개다. 느려진 run 일곱 개(+0.27 ms)는 모두 ALU를 쓰지 않는 1 × 1 conv이고, 명령을 비교하면 원인이 셋이다.

| run | O2 | wgt LOAD | acc(bias) LOAD | GEMM | bias reset GEMM | STORE | 시간 차<br>µs |
|---|---|---|---|---|---|---|---|
| 3 | 끔 / 켬 | 112 / 224 | **2 / 224** | 112 / 224 | 112 / 224 | 113 / 225 | +101 |
| 27 | 끔 / 켬 | 2 / 4 | 2 / 16 | 24 / 24 | 8 / 16 | 145 / 145 | +28 |
| 6 | 끔 / 켬 | 1 / 2 | 1 / 28 | 14 / 28 | 14 / 28 | 15 / 29 | +24 |

  1. **bias 재사용이 꺼진다.** O2 호출은 `accKeepClear`로 `EVTA_BIAS_KEEP`을 끈다. 그래서 tile마다 bias를 반쪽 둘에 다시 LOAD한다(run 3: acc LOAD 2 → 224).
  2. **bias / weight LOAD가 작은 행으로 쪼개진다.** 짝수 / 홀수 커널을 DRAM stride 2로 골라 읽어, O2 끔의 한 행(bias `y 1 x 18`, weight `y 1 x 108`, DMA 묶기)이 반쪽마다 행 여럿(bias `y 9 x 1 stride 2`, weight `y 9 x 6 stride 12`)이 된다.
  3. **thread의 커널 수가 홀수면 GEMM이 둘이다.** 짝 GEMM 다음에 남은 커널 하나를 짝 아닌 GEMM으로 따로 낸다(run 3, 6: GEMM 2배). 그 GEMM마다 채우기와 명령 시작이 붙는다.
- **vtalib 고침(2026-12-08, `VTABundle.cpp` `conv_kernel`):**
  - ② 짝을 (2i, 2i + 1) 대신 (f, f + nP)로 한다(nP = 반쪽의 커널 수). 커널 f는 반쪽 f / nP, slot f % nP다. 반쪽마다 커널이 DRAM에서 연속이라 bias / weight / STORE가 원래 배치 그대로 연속 행 하나다(사본이 필요 없어 replay relocation과 실행 때 만드는 weight에 문제가 없다). residual은 inp에 f × KS로 O2 없을 때와 같다.
  - ① bias 재사용을 되살렸다. 반쪽 1은 `AccKeep` 종류 2로 따로 기억한다.
  - ③ O2면 thread의 커널 수를 짝수로 한다(nF + 1, 안 되면 nF − 1; `EVTA_O2_EVEN=0` 끔). 반쪽은 nP ≤ nF slot이라 acc / wgt는 늘 들어간다. weight가 들어가는지의 검사(`wgtAll`, `wgtQ`, `k2Fp`, `canUp`)는 반쪽의 행 수 nP로 센다.
  - **③의 버그(보드에서 찾음):** residual add가 있는 conv는 inp에도 thread마다 nF 개의 tile을 둔다. Resnet18 layer1(28 × 28 tile, thread 2)이 nF 1 → 2가 되자 thread 1의 residual이 3,072 + 2 × 784 = 4,640 > 4,096 entry로 넘쳤다(보드 dump 80개 중 72개 틀림). 같은 bundle을 PC 시뮬레이터 vtalib에 붙여 돌리니 재현됐다(배열 밖 쓰기로 `double free`). nF + 1은 (nF + 1) × padT가 inp의 thread 몫에 들어갈 때만 한다. 그 뒤 시뮬레이터 Resnet18 conv dump 40개가 O2 켬 / 끔으로 같다. `tests/k2_conv_test.cc`에 그 모양(56 × 56 × 64, tile 8 × 56, thread 2)을 넣었다.
  - weight clip: `LoadBuffer2D`는 같은 영역(주소, 행, 길이, stride)을 한 번만 훑고, 8 byte씩 −128을 찾는다. 첫 장 비용 약 130 → 30 ms(VGG16 30.2, Resnet18 26.5–27.3 ms, 20장 / 200장에서 같음).
- **보드(2026-12-08, 고친 `_pcsysO`):** 7개 모델 conv dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다(0 differ). 1장 ms(25장 × 4, 번갈아 2번 평균, 첫 장 포함):

| 모델 | K2 bn<br>403 / 580 | 2b, O2 끔<br>364 / 523 | **2b, O2 켬**<br>364 / 523 | 2b O2 켬<br>clip 끔 | K2 대비 | O2 효과 |
|---|---|---|---|---|---|---|
| Resnet18 | 10.87 | 12.07 | **9.88** | 9.61 | −9.1 % | −18.1 % |
| Resnet50 | 28.54 | 31.24 | **25.58** | 25.04 | −10.4 % | −18.1 % |
| Resnet50Tv | 27.93 | 30.52 | **24.76** | 24.18 | −11.3 % | −18.9 % |
| VGG16 CIFAR-10 | 4.12 | 4.66 | **4.51** | 4.20 | +9.5 % | −3.2 % |
| MobileNetV2 | 7.37 | 7.91 | **7.72** | 7.64 | +4.7 % | −2.4 % |
| MobileNetV2Tf | 7.40 | 7.93 | **7.74** | 7.65 | +4.6 % | −2.4 % |
| DeiT-tiny | 71.38 | 75.17 | **73.99** | 70.55 | +3.7 % | −1.6 % |

  - 2b O2 켬(굵게)이 실제로 쓰는 설정이다(clip 켬). "clip 끔"은 첫 장 clip과 DeiT의 실행 때 weight clip(`wclipBuf`, 장마다 약 3.4 ms)을 뺀 시간이다(−128 weight가 있는 모델은 출력이 틀린 채 잰 시간).
  - **2b가 클럭이 10 % 낮은데도 Resnet 셋은 K2보다 9–11 % 빠르다.** O2가 같은 클럭에서 18 % 줄인다(전에는 7–11 %).
  - MobileNetV2 둘도 O2가 이득이 됐다(+5.8 % → −2.4 %). EVTA run 합 5.52 → 5.33 ms, 명령 9,316 → 8,998개. 다만 클럭이 낮아 K2보다 4.6 % 느리다.
  - VGG16의 차이 대부분은 첫 장 clip(30 ms / 100장)이다. DeiT는 `wclipBuf`(장마다 약 3.4 ms, byte 단위 loop)가 남았다.
- **weight clip 비용 줄이기(vtalib, 2026-12-08):** `wclipBuf`를 8 byte 단위로(DeiT 장마다 3.4 → 약 0.9 ms). conv가 bundle 상수 weight buffer를 처음 쓸 때 buffer 전체를 한 번에 고치고 표시한다(`wclipConst`, `VTAMarkWgtClipped`). 첫 장 비용(약 29 ms)은 줄지 않았다. 훑기 자체가 아닌 다른 첫 장 처리로 보이며, 아래 하드웨어 clip으로 이 경로 자체를 쓰지 않게 됐다.
- **하드웨어 weight clip(`load_dma` `WCLIP`, 2026-12-08):** load DMA가 wgt SRAM에 쓰는 세 곳(1 포트, 2 포트의 두 lane)에서 beat의 16 byte마다 0x80을 0x81로 쓴다(같은 cycle 안의 비교와 선택). `PK=1`일 때 `vivado.tcl`이 켜고, 이름은 `_o2pkh`다(h: 하드웨어 clip). vtalib는 `_o2pkh` 판에서 소프트웨어 clip을 하지 않는다. 시험: `run_load_dma2p.sh WCLIP=1`(기대값도 clip, 시험 데이터에 0x80 2,814 byte) PASS.
- **580 MHz용 RTL(O2 판에서만 켜짐):**
  - `sa_rmw` `OREG`: out 쪽 shift를 두 단으로, clip은 비교와 선택을 나누고, round 상수를 한 단 일찍 만들어 차선마다 `keep` 사본을 둔다. out 쓰기 / done / token이 2 cycle 늦다(acc 쪽 그대로).
  - `sa_ctrl`: `s_uop_tready`를 레지스터에서(`wp` → tready → `sa_uexp` `od` 경로를 끊음).
  - BD: out 반쪽 BRAM 쓰기 앞에 레지스터 한 단(store는 g2s token 뒤에 읽는다).
  - **tready 버그:** 첫 판은 "한 cycle 전 개수 + 1 < depth"로 판단해 자리가 있어도 막는 cycle이 생겼다. 그래서 GEMM cycle이 24 % 늘었다(`tb_gemm_sa_o2` GAP 0, seed 1: 1,960 → 2,421). 보드에서도 그 판(396 / 570 MHz, 하드웨어 clip, dump는 같음)이 클럭이 9 % 높은데 364 / 523 판보다 빠르지 않았다(Resnet18 10.16 대 9.61 ms; GEMM이 많은 run이 17 % 느림). 이번 cycle의 넣기 / 꺼내기를 반영한 다음 cycle의 정확한 개수로 고쳤다(`f_next`, `q_next`). cycle은 이전 RTL + 2(`OREG` 지연)다.
  - 시험: `run_gemm_sa_o2.sh` PK=1 / 0, `run_gemm_sa_k2.sh`, `run_gemm_2clka.sh K2=1 O2=1 PK=1`, `run_g2sys.sh ... PK=1` 모두 PASS.

| 빌드(403 / 580) | 전략 | GEMM WNS<br>ns | 결과 |
|---|---|---|---|
| t5(tready 버그 판) | `Congestion_SpreadLogic_high` | −0.029 | phys_opt −0.025 → 396.2 / 569.6 MHz로 낮춤(시험판) |
| t6 | `Performance_ExtraTimingOpt` | – | row Y219 근처 배선 충돌로 실패 |
| t7 | `Congestion_SpreadLogic_high` | – | 배선 충돌로 실패 |
| **t8** | `Congestion_SpreadLogic_medium` | −0.002 | **phys_opt로 0.000: 403.07 / 579.41 MHz 그대로** |

- t8: WNS EVTA +0.031, GEMM 0.000, HP +0.180 ns, WHS 0.000 ns. bitstream `..._sa_amul_dw_2clka9_dma2_w2_403mhz_g580_bn_k2_o2pkh_rq.bin`, 보관 `bit/evta_single_amul_dw_2clka9_dma2_w2_k2_bn_o2pkh_403MHz_g580_261208/`.
- timing 위주 전략은 이 보드에서 row Y219 바로 아래 HLS compute net이 겹쳐 세 번 실패했다(t2, t6, t7). 혼잡을 펴는 전략이 맞다.
- **보드(2026-12-08 밤):** 7개 모델 conv dump 1,267개가 K2 판 + `EVTA_WCLIP=1`과 같다(0 differ; 소프트웨어 clip 없이 하드웨어 clip). 1장 ms(25장 × 4, 번갈아 2번 평균):

| 모델 | K2 bn<br>403 / 580 | 2b O2 끔<br>403 / 580 | **2b O2 켬**<br>403 / 580 | K2 대비 | fps | top-1 float → int8<br>% (%p) |
|---|---|---|---|---|---|---|
| Resnet18 | 10.86 | 10.88 | **8.98** | −17.3 % | 111.4 | 58.16 → 55.67<br>(−2.49) |
| Resnet50 | 28.53 | 28.62 | **23.60** | −17.3 % | 42.4 | 57.50 → 52.92<br>(−4.58) |
| Resnet50Tv | 27.87 | 27.96 | **22.86** | −18.0 % | 43.7 | 75.54 → 75.50<br>(val 10,000장) |
| VGG16 CIFAR-10 | 4.13 | 4.19 | **4.05** | −1.9 % | 246.9 | 86.58 → 86.41<br>(−0.17) |
| MobileNetV2 | 7.39 | 7.41 | **7.25** | −1.9 % | 137.9 | 56.27 → 56.08<br>(10,000장) |
| MobileNetV2Tf | 7.39 | 7.43 | **7.27** | −1.6 % | 137.6 | 68.87 → 68.91<br>(val 10,000장) |
| DeiT-tiny | 71.45 | 71.41 | **70.41** | −1.5 % | 14.2 | 60.50 → 60.53<br>(10,000장) |

- 클럭당 MAC(밖 클럭, GEMM 2배로 셈): K2 1,024, 2b 2,048. peak(실제 GEMM 클럭): K2 593.3, 2b 1,186.6 GOPS.
- top-1: −128 weight가 있는 넷은 K2 판(clip 없음) → 2b 판(10,000장)이다. 나머지 셋은 출력이 K2와 같아 그 값이다.
- **2b가 7개 모델 모두 K2보다 빠르다.** O2를 끄면 K2와 같다(packing과 넓어진 채우기의 손해가 없다). Resnet 셋은 O2가 GEMM step을 거의 반으로 줄여 17–18 % 빠르다. MobileNetV2 / VGG16 / DeiT는 GEMM 밖(depthwise, LOAD / STORE, CPU)이 커서 2 % 안팎이다.
- 다음 후보: ALU / reset을 반쪽 둘에 명령 하나로(바깥 loop 2, dst 간격 2,048), O2에서 `nFilterinLoop` 2배(입력 재LOAD 반). 2b를 single 기본(`SYS_BIN`)으로 할지는 정확도(−128 weight가 있는 모델이 ±0.2 %p 바뀜)를 보고 정한다.
- **다음:**
  - `EVTA_REPLAY_LOG=2`로 run마다 GEMM / ALU 반복 수와 시간을 O2 켬 / 끔으로 비교한다.
  - vtalib: ALU를 반쪽 둘에 명령 하나로(바깥 loop 2, dst 간격 2,048), `nFilterinLoop` 2배, bias 재사용 되살리기.
  - multi4에 K2는 넣지 않는다. K2 EVTA 하나가 DSP 589개인데, row Y219 아래 DSP는 1,044개, 위는 1,440개뿐이다. 2 + 2개(아래 1,178)도, 1 + 3개(위 1,767)도 넘친다(2026-12-07).

## 11. 다음 순서

0. ~~multi4 2clk: HP 포트를 따로 클럭에 두고 다시 빌드.~~ 2026-12-07 multi4 2clka(309.8 / 445.2 MHz, HP 333, §10.6)로 했다. 남은 것: ring을 좁혀(§10.7) EVTA 360 MHz 근처로 다시 빌드, 그 뒤 `_w2`(HPC 포트로 EVTA 2개에).
1. 600 MHz에 가깝게: `sa_dw` 창 → 곱, `sa_ctrl` FIFO 포인터 → LUT RAM WE에 레지스터.
2. ~~밖을 400 MHz로(§7 ①).~~ 2026-12-05 B(403 / 579 MHz, §10.1)로 했다. 남은 것: bias LOAD를 GEMM과 겹치기(HLS → RTL 따로 쓰는 길). 소프트웨어 쪽(tile마다 다시 LOAD 안 하기)은 §10.2에서 했다.
3. ALU를 RTL로 `clk_f`에(§7 ②), 또는 ALU 확장(`_alux3`)을 더해 DeiT도.
4. p2c2(GEMM 4배)와 합치기: DSP 최대 약 644 MHz라 p2c2 배열은 556 MHz가 어렵다.
