# 2-clock GEMM(`GEMM=2clk`) 코드 리뷰: RTL, HLS compute, Vivado, 시험

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

2026-12-03. [evta_gemm_2clk.md](evta_gemm_2clk.md)의 2-clock GEMM을 만든 코드를 기능마다 설명한다. 결과는 EVTA 1개 278.1 / 556.25 MHz, `_alux3_dma2`(400 MHz)에 비해 Resnet18 22.93 → 18.76 ms, Resnet50 58.16 → 49.60 ms, MobileNetV2Tf 13.25 → 11.13 ms다(§6.4).
그 뒤 비동기 다리(B 403 / 580, §11), 32 × 16 GEMM(K2 403 / 580: Resnet18 10.86, MobileNetV2Tf 7.37 ms), 32 × 32 GEMM의 DSP 패킹(2b, 시험판 348 / 501)까지 더했다(§12).
그 뒤(2b 이후 weight clip, O2 한 명령, DW2, rq_acc, GRQA, 비동기 실행 등)의 코드는 [evta_2b_rqa_code_review.md](evta_2b_rqa_code_review.md)에 있다.
기능마다 다음을 적는다.
- 무엇을 왜 넣었나
- 어느 파일, 어느 함수인가
- 핵심 코드(전 / 후)
- 어떻게 맞는지 확인했나
- 리뷰에서 본 위험과 한계

**읽는 법.**
- 코드 위치는 `파일:줄`이다(2026-12-03 `main`, commit `782864f`). `X/`는 `vta-hw-zcu102-systolic/hardware/xilinx/`, `L/`은 `vtalib-zcu102-systolic/`이다.
- 우리가 고친 곳에는 `//#### JO added (<날짜>)` 표식이 있다. 그 주석이 설계 설명이므로 함께 읽는다.

## 0. 한눈에

- GEMM(`gemm_sa`)과 uop loop 펼치기를 EVTA 클럭(`clk_s`)의 2배 클럭(`clk_f`)에서 돌린다. HLS compute는 GEMM 명령을 펼치지 않고 한 word로 넘긴다.
- ISA, vtalib, 컴파일러는 바뀌지 않는다. 같은 실행 파일이 그대로 돈다.

| § | 기능 | 층 | 주 파일 | 스위치 |
|---|---|---|---|---|
| 1 | uop loop 펼치기 | RTL | `X/rtl/sa_uexp.v` | – |
| 2 | 두 클럭 core | RTL | `X/rtl/gemm_2clk.v` | – |
| 3 | 600 MHz용 고침 | RTL | `X/rtl/sa_dw.v`, `sa_rmw.v` | – |
| 4 | BD 감싸개 | RTL | `X/rtl/gen_gemm_2clk_bd.py` → `gemm_2clk_bd.v` | – |
| 5 | 명령 한 word로 보내기 | HLS | `X/src/vta.cc` `gemm_2clk_issue`, `vta.h` | `VTA_GEMM_2CLK` |
| 6 | uop LOAD를 RTL uop 메모리에도 | HLS | `X/src/vta.cc` compute | `VTA_GEMM_2CLK` |
| 7 | 빌드 | Make / Tcl | `X/Makefile`, `X/scripts/hls.tcl`, `vivado.tcl` | `GEMM=2clk` |
| 8 | 시험 | tb / C | `X/rtl/tb/*`, `X/sim/g2sys_gen.cc`, `run_csim.sh G2=1` | – |
| 9 | 보드에서 찾은 버그 셋 | – | – | – |
| 11 | wgt HP 2개, uop LOAD, 비동기 다리 `gemm_2clka` | RTL / HLS | `X/rtl/load_dma.v`, `gemm_2clka.v`, `vta.cc` | `LOAD2P=1`, `GEMM=2clka` |
| 12 | ring 좁히기, multi4 2clka, 32 × 16, 32 × 32, DSP 패킹, weight clip | RTL / vtalib | `X/rtl/gemm_sa.v`, `sa_ctrl.v`, `sa_array_pk.v`, `L/.../VTABundle.cpp`, `cmd_queue.h` | `G2ABN`, `K2`, `O2`, `PK` |

§11–12는 12-04 ~ 07에 더했다. 줄 번호는 각 절 머리에 적은 때의 것이다.

## 1. uop loop 펼치기 (`X/rtl/sa_uexp.v`, 187줄)

### 1.1 왜

- 지금 HLS compute는 GEMM 명령마다 iter_out × iter_in × uop loop를 돌며 step 하나씩 `gemm_sa`에 보낸다(`X/src/vta.cc:477` `gemm_sa_issue`의 non-MX 판). 이 loop가 `clk_s`에 있으면 GEMM은 `clk_s` 속도로만 step을 받는다.
- 그래서 같은 일을 RTL로 옮겨 `clk_f`에서 돌린다.

전(HLS, `vta.cc` `gemm_sa_issue`):
```cpp
SA_OUT_LOOP: for (int it_out = 0; it_out < insn.iter_out; it_out++) {
  ...
  SA_IN_LOOP: for (int it_in = 0; it_in < insn.iter_in; it_in++) {
    SA_UOP: for (int upc = insn.uop_bgn; upc < insn.uop_end; upc++) {
#pragma HLS PIPELINE II = 1
      uop_T uop = uop_mem[upc];
      acc_idx_T dst_idx = uop.range(VTA_UOP_GEM_0_1, VTA_UOP_GEM_0_0) + dst_offset_in;
      ...
      gemm_uop.write(u);
```

후(RTL, `sa_uexp.v:90–124`): 세 counter를 아래로 세고 "마지막" flag를 한 cycle 앞서 만든다.
```verilog
wire iss = act && room;
wire fin = iss && u_last && i_last && o_last;   // the instruction's last step goes out now
assign take = nv && (!act || fin);
...
end else if (iss) begin
  if (!u_last) begin
    upc <= upc + 1'b1; u_rem <= u_rem - 1'b1; u_last <= u_rem == 1;
  end else begin
    upc <= a_bgn; u_rem <= a_ul1; u_last <= a_u0;
    if (!i_last) begin
      i_rem <= i_rem - 1'b1; i_last <= i_rem == 1;
      d_in <= d_in + a_dfi; s_in <= s_in + a_sfi; w_in <= w_in + a_wfi;
    end else begin
      i_rem <= a_il1; i_last <= a_i0;
      o_rem <= o_rem - 1'b1; o_last <= o_rem == 1;
      d_in <= d_out + a_dfo; ...
```

### 1.2 600 MHz를 위한 모양

| 무엇 | 어떻게 | 까닭 |
|---|---|---|
| loop 끝 비교 | 남은 수를 아래로 세고 `== 1`을 한 cycle 앞서 register | `it_in == iter_in - 1` 같은 넓은 비교를 없앤다 |
| offset | 바깥 / 안 offset에 adder 하나씩 | 곱셈 없음 |
| 명령 사이 | 다음 명령을 미리 풀어 둔 register(`n_*`)에 받고, 지금 명령의 마지막 step과 같은 cycle에 넘긴다(`take`) | 명령 사이 빈 cycle 0. tb에서 133,090 step / 133,108 cycle |
| 출력 | 16칸 LUT RAM FIFO + 출력 register(`ov` / `od`) | `gemm_sa`의 tready가 내놓은 step에 따라 바뀌어 LUT RAM → tready → 읽기 포인터 고리가 −0.099 ns였다 |
| 흐름 제어 | `room`: FIFO + 읽는 중인 step + 이번 issue가 들어갈 자리가 있을 때만 issue | uop 읽기 pipeline(2 cycle)을 멈추지 않아도 된다 |

### 1.3 확인

- `X/rtl/tb/run_sa_uexp.sh`: 무작위 명령 400개(uop 1–300, loop 1–40, 넘쳐 감기는 offset)를 HLS loop 순서로 만든 참조와 step마다 비교. seed 12개 PASS.

### 1.4 위험

- 명령 형식(§5)과 bit 위치가 `vta.cc` `gemm_2clk_issue`와 맞아야 한다. 한 곳이 바뀌면 다른 곳도 바꿔야 한다. 보드 첫 판에서 여기가 틀렸다(§9 ①).
- `busy`는 `nv || act || f_cnt != 0 || inflight != 0`이다. `gemm_2clk`의 `sel`이 이것을 쓰므로 빠뜨린 상태가 있으면 HLS가 acc에 너무 일찍 닿는다.

## 2. 두 클럭 core (`X/rtl/gemm_2clk.v`, 162줄)

### 2.1 pe

`gemm_2clk.v:56–63`:
```verilog
reg xs_ts = 1'b0;                        // clk_s toggle
always @(posedge clk_s) xs_ts <= !xs_ts;
(* ASYNC_REG = "false" *) reg ph1 = 1'b0, ph2 = 1'b0;
always @(posedge clk_f) begin ph1 <= xs_ts; ph2 <= ph1; end
(* max_fanout = 32 *) reg pe = 1'b0;
always @(posedge clk_f) pe <= ph1 == ph2;
```
- `ph1`은 `clk_s` edge 사이의 `clk_f` edge에서 바뀐다. 그래서 `pe`는 `clk_s` edge로 끝나는 `clk_f` cycle에서 1이다.
- `xs_ts` → `ph1`만 1 cycle 경로이고(같은 edge에서는 옛 값을 받아야 한다: hold 0), 나머지 두 클럭 사이 경로는 모두 2 cycle이다.

### 2.2 클럭을 건너는 신호

| 신호 | 줄 | 규칙 |
|---|---|---|
| reset | `:66–71` | `pe`에서 받고 `clk_f`에서 두 번 더 register |
| 명령 | `:75–86` | `pe && s_insn_tvalid && xs_irdy`일 때 `xs_ib`에 받는다. `xs_irdy`는 `pe`에서만 바뀐다 |
| done / g2l / g2s | `:120–137` | `clk_f`에서 센다(`dc`, `lc`, `sc`). valid(`xs_dv` 등)는 `pe`에서만 바뀌고 pop(`dpop = pe && xs_dv && tready`)도 `pe`에서만 |
| acc A / B, out A | `:139–161` | `sel`이면 GEMM, 아니면 HLS 포트를 EN = en & pe로 통과 |
| uop 메모리 | `:88–94` | A(쓰기) `clk_s`, B(읽기) `clk_f`. 내용 순서는 compute의 drain이 지킨다(§6) |

`sel`(`:139–146`):
```verilog
(* max_fanout = 16 *) reg sel;
reg busy_r;
always @(posedge clk_f) begin busy_r <= !rst && (g_busy || x_busy || ibv); sel <= !rst && busy_r; end
assign acc_a_en   = sel ? 1'b1 : hls_acc_a_en && pe;
```
- busy를 두 번 register했다(넓은 OR, 한 번이면 −0.093 ns). 늦어도 되는 까닭: GEMM의 첫 acc 접근은 첫 step 뒤 35 cycle 이상, HLS의 첫 acc 접근은 done 뒤 `clk_f` 4 cycle 이상이다.
- HLS 포트를 EN & pe로 막으면 BRAM 출력 register도 EN일 때만 움직이므로(`blk_mem_gen`), BRAM은 `clk_s` BRAM과 같은 순서를 본다. HLS의 읽기 지연 2가 그대로다.

### 2.3 확인

- `X/rtl/tb/run_gemm_2clk.sh`: 같은 무작위 명령을 `gemm_2clk`와 `clk_s` 하나짜리 `sa_uexp` + `gemm_sa`에 넣고 acc / out / done / token을 비교. 사이에 HLS 포트로 acc 쓰기 / 읽기. seed 7개 PASS(`GAP=0` 포함).
- `RSTALL=<%>`: 참조 쪽 step 흐름에 무작위로 멈춤을 넣는다(HLS가 명령 사이에 쉬던 것처럼). `gemm_sa`가 빈 cycle 없는 명령 흐름에서도 같은 결과를 내는지 본다. PASS.
- OOC(`rtl/syn/ooc_gemm_2clk_sync.{v,tcl}`): 600.2 / 300.1 MHz WNS +0.010 ns.

### 2.4 위험

- **정수비 2배와 edge 정렬을 가정한다.** 두 클럭이 같은 MMCM에서 나와야 하고, MMCM 배수를 바꿔도 비율은 그대로여야 한다(`O0 = 2 × O1`). 비정수비는 이 회로로 안 된다.
- `xs_*`가 HLS의 ready / valid 조합 논리를 거쳐 `clk_f`로 돌아오는 경로가 있다(§9 ③). HLS IP가 바뀌면 그 경로도 바뀐다. 제약은 이름(`xs_*_reg`)에 걸려 있다.
- done counter는 8 bit다. compute는 GEMM을 `sa_out`(16 bit)까지 보낼 수 있지만 `gemm_2clk` 안에 동시에 있는 명령은 `ibv` + `sa_uexp`의 두 칸 + `gemm_sa` 안의 것뿐이라 넘치지 않는다.

## 3. 600 MHz용 고침 (`X/rtl/sa_dw.v`, `sa_rmw.v`)

| 곳 | 전 | 후 | 까닭 |
|---|---|---|---|
| `sa_dw.v` | `reg [7:0] xr;` | `(* keep = "true" *) reg [7:0] xr;` | 합성이 `xr`를 곱셈 DSP의 A register로 넣어 inp BRAM 출력이 DSP로 바로 갔다(640 MHz OOC −0.076 ns). keep으로 fabric에 둔다 |
| `sa_rmw.v` | `r1 <= tag_bias ? 0 : row;` | `bz <= tag_bias; r1 <= row; r2 <= bz ? 0 : r1;`(`bz` max_fanout 40) | `tag_bias` 하나가 reset pin 320개를 몰았다(600 MHz OOC −0.060 ns). 0으로 만드는 것을 S2로 옮기고 복제한다 |

- 둘 다 지연과 결과가 같다. `rtl/tb/run_xsim.sh`(C 모델 vector 21개, bias / hazard 포함) PASS, mx tb DWU=1 PASS.

## 4. BD 감싸개 (`X/rtl/gen_gemm_2clk_bd.py` → `gemm_2clk_bd.v`)

- `gemm_sa_bd`(`gen_gemm_sa_bd.py`)와 같은 BD 포트(`s_uop`, `m_done`, `s_g2l` / `m_g2l`, `hls_acc_a/b`, `hls_out`, `mem_*`)에 두 가지를 더했다.
  - `clk_f`: `mem_*` 인터페이스의 클럭(`ASSOCIATED_BUSIF`).
  - `hls_uop`: compute의 `uop_ext` BRAM 포트(쓰기만). byte 주소 `[UA+2:3]`.
- token 합치기도 `gemm_sa_bd`와 같다: `gemm_2clk`의 token이 먼저이고, compute의 push는 `gemm_2clk`가 비었을 때만 온다.
- 주소: HLS acc는 64 byte 단위(`[DW+5:6]`), out은 16 byte 단위(`[DW+3:4]`)로 잘라 넘긴다.

## 5. 명령 한 word로 보내기 (`X/src/vta.cc:523` `gemm_2clk_issue`, `vta.h:78–93`)

`vta.h`:
```cpp
typedef ap_uint<VTA_SA_UOP_WIDTH> sa_step_T;     // one gemm_sa step (was sa_uop_T)
#ifdef VTA_GEMM_2CLK
#define VTA_SA_INSN_LOOPS (2 * VTA_LOG_UOP_BUFF_DEPTH + 1 + 2 * VTA_LOOP_ITER_WIDTH + 2 * VTA_LOG_ACC_BUFF_DEPTH + \
                           2 * VTA_LOG_INP_BUFF_DEPTH + 2 * VTA_LOG_WGT_BUFF_DEPTH)
#define VTA_SA_INSN_WIDTH (VTA_SA_INSN_LOOPS + 29)
typedef ap_uint<VTA_SA_INSN_WIDTH> sa_uop_T;     // what compute sends on gemm_uop
#else
typedef sa_step_T sa_uop_T;
#endif
```

첫 판(보드에서 틀림, commit 안 됨):
```cpp
w.range(VTA_SA_INSN_LOOPS - 1, 0) = insn_raw.range(VTA_OPCODE_BIT_WIDTH + 5 + VTA_SA_INSN_LOOPS - 1, VTA_OPCODE_BIT_WIDTH + 5);
```
고친 판(`vta.cc:533–545`):
```cpp
int p = 0;
w.range(p + VTA_LOG_UOP_BUFF_DEPTH - 1, p) = insn.uop_bgn;       p += VTA_LOG_UOP_BUFF_DEPTH;
w.range(p + VTA_LOG_UOP_BUFF_DEPTH, p) = insn.uop_end;           p += VTA_LOG_UOP_BUFF_DEPTH + 1;
w.range(p + VTA_LOOP_ITER_WIDTH - 1, p) = insn.iter_out;         p += VTA_LOOP_ITER_WIDTH;
...
w.range(p + VTA_LOG_WGT_BUFF_DEPTH - 1, p) = insn.wgt_factor_in;
w[B] = insn.reset_reg; w[B + 1] = insn.bias_reset; w[B + 2] = insn.rq_en; ...
w[B + 26] = insn.dw_win; w[B + 27] = ginsn.push_prev_dep; w[B + 28] = ginsn.push_next_dep;
if (any) gemm_uop.write(w);
```
- `VTAGemInsn`은 `uint64_t` bitfield라 64 bit 경계를 넘는 필드는 다음 word로 밀린다(`iter_in`이 bit 49–62에서 끝나고 `dst_factor_out`은 bit 64부터, `wgt_factor_in`은 bit 128부터). 그래서 한 번에 자르면 안 된다.
- step이 없는 명령(`any` 거짓)은 보내지 않는다. 그 token은 compute가 바로 push한다(전과 같다).
- C 시뮬레이션은 보낸 word를 `sa_uexp`처럼 풀어 `VTAGemInsn`을 다시 만들고 그것으로 `gemm_sa_issue` + `gemm_sa_csim`을 돈다(`vta.cc:1403–1432`). 원래 명령으로 펼치던 첫 판은 이 버그를 지나쳤다.

## 6. uop LOAD를 RTL uop 메모리에도 (`X/src/vta.cc:1318–1330`, `:1371–1382`)

```cpp
#ifdef VTA_GEMM_2CLK
  if (insn.generic.opcode != VTA_OPCODE_GEMM) {          // a uop LOAD waits too
#else
  if (insn.generic.opcode != VTA_OPCODE_GEMM &&
      !(insn.generic.opcode == VTA_OPCODE_LOAD && insn.mem.memory_type == VTA_MEM_ID_UOP &&
        !insn.generic.push_prev_dep && !insn.generic.push_next_dep)) {
#endif
    SA_DRAIN: while (sa_out != 0) SA_RETIRE();
```
```cpp
      memcpy(&uop_mem[sram_idx], (const uop_T*) &uops[dram_idx], insn.mem.x_size * sizeof(uop_T));
#ifdef VTA_GEMM_2CLK
      UOP_EXT: for (int i = 0; i < insn.mem.x_size; i++) {
#pragma HLS PIPELINE II = 1
        uop_ext[(uop_idx_T) (sram_idx + i)] = uop_mem[(uop_idx_T) (sram_idx + i)];
      }
#endif
```
- 왜 기다리나: 전에는 compute가 GEMM의 uop를 다 읽은 뒤에 다음 명령으로 갔다. 이제는 `gemm_2clk`가 나중에 읽으므로, uop LOAD가 아직 펼치지 않은 명령의 uop를 덮으면 안 된다.
- 비용: uop LOAD마다 GEMM이 다 끝나기를 기다린다. vtalib의 uop LOAD 합치기(`EVTA_UOP_MERGE`) 뒤로 1장에 수십–수백 번이라 작다. 측정에서 보이지 않았다.
- ALU는 HLS의 `uop_mem`을 그대로 쓴다.

## 7. 빌드 (`X/Makefile:102–135`, `X/scripts/hls.tcl`, `X/scripts/vivado.tcl`)

| 곳 | 줄 | 내용 |
|---|---|---|
| Makefile | `:102–112`, `:117`, `:135` | `GEMM=2clk`: `SYSTOLIC=1`, `FREQ` 필요. IP 이름 `_2clk`, `VTA_GEMM_2CLK` |
| `vivado.tcl` | `:76–78` | `g2clk`, p2c2와 함께 쓰면 멈춘다 |
| | `:150` | `sa_uexp.v`, `gemm_2clk.v`, `gemm_2clk_bd.v` |
| | `:215` | `pll_clk` `CLKOUT2` = 2 × `FREQ` |
| | `:313–331` | `gemm_2clk_bd`, `acc_mem`, `uop_ext` 연결 |
| | `:387`, `:414`, `:445` | inp / wgt / out BRAM `Assume_Synchronous_Clk = false` |
| | `:656` | `clk_out2` → `gemm_sa_0/clk_f` |
| | `:795–` | `gemm_2clk.xdc`: 두 클럭 사이 multicycle 2, `xs_ts` → `ph1` 1 cycle, `xs_*` → `clk_f` 2 cycle |
| multi4 tree | `Makefile`, `hls.tcl`, `vivado.tcl` | 같은 것을 EVTA마다(2026-12-03, `evta_gemm_2clk.md` §8) |

- 600 MHz는 못 맞춘다. 빌드 뒤 MMCM 배수만 낮추는 tcl: `build/g2clk/mmcm_auto.tcl <dcp> <out> [DIVCLK 첫 배수]`(배치·배선 그대로, hold가 모자라면 post-route `phys_opt_design -directive ExploreWithAggressiveHoldFix`). DIVCLK 5인 MMCM은 배수 한 칸이 작아 DIVCLK 1로 바꿔 쓴다.

## 8. 시험

| 시험 | 무엇을 | 결과 |
|---|---|---|
| `rtl/tb/run_sa_uexp.sh` | `sa_uexp` vs HLS loop 순서 참조 | seed 12 PASS |
| `rtl/tb/run_gemm_2clk.sh` (`B N GAP RSTALL`) | `gemm_2clk` vs `clk_s` 하나짜리 `sa_uexp` + `gemm_sa` | seed 7 PASS, `RSTALL=50` 2 PASS |
| `sim/run_csim.sh AMUL=1 DWU=1 G2=1` | HLS C 시뮬레이션(보낸 word를 풀어서) | ALU 20, dwu 8, GEMM 3 PASS |
| `rtl/tb/run_g2sys.sh` (`NG`) | HLS가 만든 compute RTL + `gemm_2clk_bd` + BRAM / AXI 모델 vs C 모델(`sim/g2sys_gen.cc`). `NG=<rec_*.txt>`면 vtalib `EVTA_REPLAY_DUMP`의 compute 명령을 재생 | 무작위 34 명령, ConvTest 재생 PASS |
| 보드 golden(`run_prof.sh -s _pcsysuop -n 1`) | 13개 | PASS |
| 보드 7개 모델 conv dump(`build/g2clk/g2cmp.sh`) | `_alux3_dma2` + `EVTA_ALUX=0`과 파일마다 비교 | 1,267개 같음 |

- `run_gemm_2clk.sh`의 첫 실행은 2시간 뒤 TIMEOUT으로 끝났다. 무작위 dw 명령의 마지막 uop에 emit이 없어 DUT와 참조 둘 다 done 하나를 잃었다(vtalib은 늘 emit으로 끝낸다). 생성기를 고치고, done이 `clk_s` 20,000 cycle 동안 늘지 않으면 끝내는 감시를 넣었다.
- `run_g2sys.sh`의 첫 실행은 `$readmemh({dir, "/x"})`가 xsim에서 파일을 못 열어 멈췄다. `$sformatf`로 이름을 만든다.

## 9. 보드에서 찾은 버그 셋

| | 증상 | 원인 | 시뮬레이션에서 못 본 까닭 | 고침 |
|---|---|---|---|---|
| ① | GEMM 시험이 모두 MISMATCH, 값이 많이 다름 | 명령 bitfield를 한 번에 잘라 보냄(§5) | C 시뮬레이션이 보낸 word가 아니라 원래 명령을 펼쳤다. RTL tb는 SV에서 직접 만든 word를 썼다 | 필드별로, C 시뮬레이션은 보낸 word를 풀어서 |
| ② | 값이 조금씩 틀리고 실행마다 다름, 200 / 400 MHz로 낮춰도 같음 | `Assume_Synchronous_Clk = true` → RAMB `CLOCK_DOMAINS = COMMON`인데 inp / wgt / out의 두 포트가 다른 클럭 | BRAM 모델에 그 모드가 없다 | 2clk에서 세 BRAM만 `false` |
| ③ | timing −0.196 ns(`xs_dv` → `dc`) | `xs_dv` → HLS `gemm_done` TREADY 조합 → `dc`가 `clk_f` 1 cycle로 계산됨 | OOC에서는 HLS가 없어 그 경로가 없었다 | `xs_*` → `clk_f` multicycle 2 |

- ②를 찾은 순서: dump가 실행마다 다름 → 클럭을 크게 낮춰도 같음(timing 아님) → `run_g2sys.sh`(HLS RTL + `gemm_2clk`)와 ConvTest 재생이 PASS(논리 맞음) → 시뮬레이션에 없는 것 = BD의 BRAM IP 설정.

## 10. 위험과 한계

- **600 MHz를 못 맞춘다.** 막는 경로가 판마다 다르다: `sa_dw` 창 → 곱, `sa_ctrl` FIFO 쓰기 포인터 → LUT RAM WE, HLS → acc BRAM 주소(2 cycle 경로인데도 배선이 길다). 그래서 밖의 클럭(278 MHz)이 `_alux3_dma2`(400 MHz)보다 많이 낮다.
- **ALU가 느린 클럭에 있다.** 밖이 0.70배라 VGG16처럼 ALU / DMA 몫이 큰 모델은 이득이 없다. 나아갈 길은 [evta_gemm_2clk.md](evta_gemm_2clk.md) §7.
- **DeiT는 ALU 확장이 없는 판이라 느리다.** `_alux3`와 함께 넣으면 HLS compute가 커지고 timing이 더 어렵다.
- **두 클럭 BRAM의 충돌:** 같은 주소를 두 포트가 동시에 쓰거나 한쪽이 쓰고 다른 쪽이 읽으면 값이 정해지지 않는다. token / done 순서가 이를 막는다. vtalib이 token 없이 같은 버퍼를 쓰는 길을 새로 만들면 여기서 깨진다.
- **uop LOAD가 GEMM을 기다린다(§6).** uop LOAD가 많은 프로그램(합치기를 끈 `EVTA_UOP_MERGE=0`)에서는 GEMM과 겹치지 못한다.

## 11. 2026-12-04 / 05에 더한 것 (`LOAD2P`, uop LOAD, `gemm_2clka`)

설계와 결과는 [evta_gemm_2clk.md](evta_gemm_2clk.md) §9.2, §9.4, §10.1에 있다. 여기는 코드와 리뷰 메모다. `X` = `vta-hw-zcu102-systolic/hardware/xilinx`.

| 파일 | 바뀐 것 |
|---|---|
| `X/rtl/load_dma.v` | `WP2`: wgt LOAD의 entry를 포트 0(짝)과 포트 1(홀)에 번갈아 보내고, writer의 lane 0 / 1이 bank마다 동시에 쓴다(같은 beat면 lane 1이 한 cycle 기다림). 400 MHz용 레지스터: `w_width`를 `W_NEXT`에서, 홀짝 entry가 남았는지(`a0` / `a1`)를 새 상태 `W_W2S`와 entry 끝에서 미리 계산 |
| `X/rtl/gen_load_dma_bd.py` → `load_dma_bd.v`, `load_dma2p_bd.v` | 둘째 AXI 포트와 wgt lane 1 |
| `X/src/vta.cc:1306–1345` | uop LOAD가 보낸 GEMM의 uop 범위 `[sa_ulo, sa_uhi)`와 겹치지 않으면 `SA_DRAIN` 없이 쓴다(§9.2). acc 읽기 지연 `VTA_ACC_LAT` |
| `X/rtl/gemm_2clka.v` (새, 326줄) | 비율 아무거나인 두 클럭 다리(아래) |
| `X/rtl/gen_gemm_2clk_bd.py` → `gemm_2clk_bd.v` | `ASYNC` / `LH` parameter, generate `ga`(gemm_2clka, HLS token도 다리로) / `gs`(옛 합치기) |
| `X/scripts/vivado.tcl` | `VTA_GEMM_ASYNC`: 둘째 MMCM 출력 = `VTA_GFREQ`, `gemm_2clka.xdc`(`set_max_delay -datapath_only` Tf: `xa_*` / `qrg_r` 셀에서 두 클럭으로, reset `-from clk_s -to xa_rn1`, gray 묶음 `set_bus_skew`). `VTA_INCR_DCP` |
| `X/Makefile`, `X/scripts/hls.tcl` | `GEMM=2clka GFREQ= ACCLAT=`, `LOAD2P=1` |
| `X/rtl/tb/tb_gemm_2clka.sv`, `run_gemm_2clka.sh` (새) | 다리 혼자 시험. `tb_g2sys.sv` / `run_g2sys.sh`에 `ASYNC` / `LH` / `UHALF` |

### 11.1 `gemm_2clka`가 하는 일

- **요청 고리**(`clk_s` → `clk_f`, `:88–142`): HLS가 acc A / B를 enable하거나 out을 쓰거나 GEMM 명령 / g2l / g2s token을 보내는 `clk_s` cycle마다 한 칸(1,490 bit LUT RAM 32칸). 한 고리라 순서가 지켜진다: 명령은 그 앞의 acc 쓰기 뒤에, token은 그 앞의 out 쓰기 뒤에 실행된다. 앞에 레지스터 `p`가 한 단 있다(`:104–106`).
- **`clk_f` 실행 조건**(`:157`): acc / out 칸은 GEMM과 펼치기가 쉬고 명령 버퍼가 비었을 때(`g_idle && !ibv`), 명령 칸은 명령 버퍼가 빌 때. 실행 조건은 작은 flag 고리 `xa_qf`만 읽는다(넓은 고리 → 제어 경로를 줄이려고).
- **응답**(`:232–263`): 실행한 acc 읽기의 BRAM 출력을 포트마다 고리 칸(번호 = 접근 순서)에 쓴다. `clk_s` 쪽은 "EN일 때만 움직이는 지연 LH BRAM"을 흉내 낸다: n번째 EN(n ≥ LH)에서 n − (LH − 1)번째 칸을 읽는다. 포인터 동기화가 없고 왕복 시간 한계(9 · Tf ≤ (LH − 2) · Ts)와 `set_max_delay`에 기댄다.
- **done / token**(`:298–325`): 8 bit gray 카운터 + 2단 동기화. HLS 자신의 token(`x_l`, `x_s`)도 고리를 지나 gemm_sa의 것과 더해진다.

### 11.1.1 코드와 메모

**요청 고리 쓰기와 `rdy`** (`X/rtl/gemm_2clka.v:94–130`)
```verilog
wire q_push = hls_acc_a_en || hls_acc_b_en || o_w || i_push || l_push || s_push;
(* max_fanout = 24 *) reg p_v = 1'b0;  reg [RW-1:0] p_wd;
always @(posedge clk_s) begin p_v <= q_push && !rst_s; p_wd <= q_wd; end
always @(posedge clk_s) if (p_v) begin xa_qm[qwb[FA-1:0]] <= p_wd; xa_qf[qwb[FA-1:0]] <= p_f; end
...
      if (p_v) begin qwb <= qwb + 1'b1; xa_qwg <= b2g(qwb + 1'b1); end
      rdy <= q_used + q_push < QD - 8;
```
- 메모: HLS의 acc / out 접근은 멈출 수 없어 `rdy`가 막는 것은 명령과 token뿐이다. 8칸 여유는 "명령 / token 하나 뒤에 HLS가 곧바로 내는 접근"의 몫이다. `xa_qwg`는 따로 레지스터(DONT_TOUCH): 빌드 1에서 합성이 `b2g(qwb)` 논리로 바꾸어 gray가 깨졌다.

**`clk_f` 실행 조건과 acc 포트 선택** (`:157–165`, `:202–229`)
```verilog
wire q_go = q_rv && !rst && (!h_acc || (g_idle && !ibv)) && (!h_ins || !ibv || ib_take);
...
x <= q_h;                                                     // 매 cycle: enable 없는 넓은 레지스터
x_awe <= (q_go && h_f[0]) ? q_h[32*N+DW +: 64] : 64'd0;      // WE를 미리 AND
...
assign acc_a_en = 1'b1;
assign acc_a_we = sel ? 64'd0 : x_awe;
assign acc_b_we = sel ? {64{acc_wr_en}} : x_bwe;
```
- 메모: `x`는 `q_go`와 상관없이 매 cycle 고리 머리를 담는다(1,490 bit에 enable을 걸면 `q_go` fan-out이 너무 커서). 실제로 쓰이는지는 `x_a` / `x_awe` 등 작은 레지스터가 정한다. acc EN을 늘 1로 두어 읽은 값이 정확히 2 cycle 뒤(a1 → a2 → a3)에 있다. `sel` 동안 HLS 칸이 실행되지 않음은 `g_idle`(= `sel`도 0)이 보장한다.

**응답: `clk_s`에서 지연 LH BRAM 흉내** (`:248–263`)
```verilog
if (hls_acc_a_en) begin
  if (ca != LH - 1) ca <= ca + 1'b1;
  else begin hls_acc_a_dout <= xa_rma[rsa]; rsa <= rsa + 1'b1; end
end
```
- 메모: HLS는 읽기 뒤 L − 1 cycle 동안 EN을 켜 둔다(§10.1). 이 가정은 `run_g2sys.sh ASYNC=1`(HLS가 만든 RTL 그대로)과 보드 dump로 확인했다. EN이 꺼진 cycle은 출력이 움직이지 않으므로 그대로 맞다. 다만 HLS가 "읽기 없이 EN만 켜는" cycle을 내면 `ca` / `rsa`가 어긋난다. 지금 HLS RTL에는 그런 cycle이 없고(EN = 읽기 또는 쓰기), 쓰기도 고리 칸이 하나 생기므로 칸 번호와 EN 수가 함께 간다.

**제약** (`X/scripts/vivado.tcl:836–851`)
```tcl
set xa [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/* && (NAME =~ *xa_* || NAME =~ *qrg_r_reg*)}]
set_max_delay -datapath_only $tf -from $xa -to $cf
set_max_delay -datapath_only $tf -from $xa -to $cs
set_max_delay -datapath_only $tf -from $cs -to [get_cells -hier -filter {NAME =~ vta_i/gemm_sa_0/*xa_rn1_reg*}]
set_bus_skew -from [... xa_qwg_reg*] -to [... xa_qwg1_reg*] $tf      ;# qrg / dg / lg / sg도 같음
```
- 메모: 클럭 사이 경로가 이름(`xa_*`)으로만 풀린다. 새 레지스터 이름이 `xa_`로 시작하면 그 경로도 Tf 한계로만 잰다. LUT RAM 매크로 셀에 "not a valid startpoint" 경고가 나오지만 leaf 셀이 잡혀 있고 경로가 timing 보고에 나온다(무해).

**uop LOAD가 GEMM을 기다리지 않는 조건** (`X/src/vta.cc:1335–1343`, `:1419–1423`)
```cpp
bool u_free = insn.generic.opcode == VTA_OPCODE_LOAD && insn.mem.memory_type == VTA_MEM_ID_UOP &&
              !insn.generic.push_prev_dep && !insn.generic.push_next_dep;
if (u_free && sa_out != 0) {
  ap_uint<VTA_LOG_UOP_BUFF_DEPTH + 2> lo = insn.mem.sram_base, hi = lo + insn.mem.x_size;
  if (hi > VTA_UOP_BUFF_DEPTH || (hi > sa_ulo && lo < sa_uhi)) u_free = false;
}
...
if (sa_out == 0 || ub < sa_ulo) sa_ulo = ub;     // GEMM을 보낼 때 범위를 넓힌다
if (sa_out == 0 || ue > sa_uhi) sa_uhi = ue;
```
- 메모: token을 내는 uop LOAD는 기다린다(token 순서가 바뀌면 안 된다). `sa_out == 0`이면 범위를 새로 시작하므로 오래된 범위가 남지 않는다. `hi`가 한 bit 넓어 끝 넘침을 잡는다.

**RTL load: 홀짝 entry 남음 레지스터** (`X/rtl/load_dma.v:215–220`, `:289–299`)
```verilog
always @(posedge clk) begin a0nx <= n0 + 2 < w_tot; a1nx <= n1 + 2 < w_tot; end
assign rready  = (wst == W_DATA) || (wst == W_W2 && a0);
assign rready1 = WP2 != 0 && wst == W_W2 && a1 && !(a0 && rvalid && k0 == k1);   // 같은 bank: lane 0 먼저
...
W_W2S: begin a0 <= 1'b1; a1 <= w_tot > 1; wst <= W_W2; end
...  if (k0 == 4'd15) begin n0 <= n0 + 2; a0 <= a0nx; end
```
- 메모: `n0`는 16 beat에 한 번만 바뀌므로 한 cycle 늦은 `a0nx`도 entry가 끝날 때는 맞다. entry가 1 beat짜리면 깨지지만 wgt entry는 늘 16 beat다. `W_W2S`는 `w_tot`가 정해진 다음 cycle에 첫 값을 넣으려고 끼운 상태다(1 cycle 손해, 명령당).

### 11.2 확인

- `run_gemm_2clka.sh`: LH 9, 550 / 400, 580 / 403.5, 600 / 400, 556 / 278 PASS. 한계 밖(455 / 400, LH 6)은 기대대로 `err[1]`(늦은 읽기)로 실패.
- `run_g2sys.sh ASYNC=1 LH=9` seed 1–4, `UHALF=1` 11–12 PASS. `run_load_dma2p.sh` seed 1–4, `run_load_dma.sh` PASS.
- 보드 A(400 / 550), B(403 / 579): 7개 모델 conv dump 1,267개가 2clk 판과 같다.
- `tests/hazard_dump.py`로 HLS 깊이가 늘어난 ALU를 봤다(vector 21 / II 2, imm 25): 지금 모델은 vector W 18부터, imm W 20–24에서 hazard 0.

### 11.3 위험

- **왕복 한계가 계산에만 기댄다.** 응답 쪽에 포인터 동기화가 없어서, 클럭을 바꾸면(`GFREQ` / `FREQ`) 9 · Tf ≤ (LH − 2) · Ts를 다시 확인해야 한다. 시험에서 최악 위상이 나오지 않을 수 있다(L 8 550 / 400도 PASS였다).
- **`err`가 밖으로 나오지 않는다**(`gemm_2clk_bd.v:267` `.err()`). 요청 고리 넘침은 HLS가 acc 접근을 멈출 수 없어 생기면 결과가 조용히 틀린다. `rdy`가 명령 / token 앞에 8칸을 남겨 두고, HLS가 acc에 들어갈 때는 GEMM이 끝나 있어 `clk_f`가 매 cycle 비우므로(`clk_f` > `clk_s`) 차지 않는다. `clk_f` < `clk_s`로 빌드하면 깨진다.
- **HLS 깊이**: acc 지연 9로 vector ALU loop가 깊어졌다. 같은 entry를 18 step 안에 다시 읽는 ALU 프로그램이 생기면 hazard다(지금 vtalib에는 없음).
- **`sa_ulo` / `sa_uhi`는 넓어지기만 한다.** `sa_out`이 0이 될 때까지 줄지 않아 uop LOAD가 필요 없이 기다릴 수 있다(맞음에는 문제없음). 범위가 uop 메모리 끝을 넘는 LOAD는 늘 기다린다.
- **`clk_f` WNS 0.000 ns**(B): 여유가 없다. 다시 배선하면 맞지 않을 수 있다.

## 12. 2026-12-06 / 07에 더한 것: BN, multi4 2clka, K2, O2, 2b

설계와 결과는 [evta_gemm_2clk.md](evta_gemm_2clk.md) §10.6–10.10에 있다. 여기는 코드와 리뷰 메모다.
- 줄 번호는 2026-12-07 밤 작업 트리다. K2까지는 commit `a5a340e`, O2 / 2b / weight clip은 아직 commit 전이다.
- `X` = `vta-hw-zcu102-systolic/hardware/xilinx`, `M` = `vta-hw-zcu102-multi4/hardware/xilinx`, `L` = `vtalib-zcu102-systolic`.
- 모든 새 기능은 RTL 파라미터 / Makefile 변수(기본 0)로 켠다. 0이면 생성되는 회로가 전과 같다(`generate` 밖의 식은 상수로 접힌다).

| § | 기능 | Makefile | 이름 | RTL 파라미터 | vtalib 스위치 |
|---|---|---|---|---|---|
| 12.1 | ring의 acc B 좁히기 | `G2ABN=1` | `_bn` | `gemm_2clka` `BN` | – |
| 12.2 | multi4에 2clka | `GEMM=2clka` (multi4) | `_2clka9`, `_g<MHz>` | `ASYNC`, `LH`, `BN` | – |
| 12.3 | 32 × 16 GEMM | `K2=1` | `_k2` | `K2` | `evtaK2`, `EVTA_K2` |
| 12.4 | 32 × 32 GEMM(2a) | `O2=1` | `_o2` | `O2` | `evtaO2`, `EVTA_O2` |
| 12.5 | DSP 하나에 weight 둘(2b) | `PK=1` | `_o2pk` | `PK`, `sa_array_pk` `SPLIT` | – |
| 12.6 | weight −128 → −127 | – | – | – | `WgtClip`, `EVTA_WCLIP` |
| 12.7 | 580 MHz용 고침 | – | – | `max_fanout`, `use_dsp`, `cascade_height` | – |

### 12.1 request ring의 acc B를 128 bit 한 lane으로 (`X/rtl/gemm_2clka.v:112–150`, `BN`)

- **왜:** ring 한 칸은 1,492 bit였다. 그중 acc B 쓰기가 589 bit(en 1 + we 64 + 주소 12 + 데이터 512)다. HLS compute의 B 쓰기는 acc LOAD(AXI beat 하나 = 128 bit)뿐이고, we는 늘 `16'hFFFF << 16 × lane`이다(§10.7).
- **어떻게:** ring에는 `{en, wr, lane[1:0], addr, data[127:0]}`만 싣고, `clk_f` 쪽에서 we와 데이터를 되살린다. ring 폭 1,492 → 1,048 bit.

```verilog
// clk_s: 요청 레지스터 p 다음에 lane을 고른다(HLS → p는 레지스터 한 단 그대로)
wire [1:0]    pb_ln  = pb_we[48] ? 2'd3 : pb_we[32] ? 2'd2 : pb_we[16] ? 2'd1 : 2'd0;
assign pb_f = {pb_en, pb_wr, pb_ln, p_wd[FPB+32*N +: DW], pb_d[128*pb_ln +: 128]};
if (p_v && pb_en && pb_wr && pb_we != (64'hFFFF << {pb_ln, 4'd0})) e_bwe <= 1'b1;   // 다른 모양이면 sticky err
// clk_f: 되살리기
x_bwe <= ... BN ? (q_h[PB+BD+DW+2] ? 64'hFFFF << {q_h[PB+BD+DW +: 2], 4'd0} : 64'd0) : q_h[PB+32*N+DW +: 64];
wire [32*N-1:0] xb_d = {(32*N/BD){x[PB +: BD]}};    // 128 bit을 네 번 복사, we가 한 lane만 쓴다
```

- **확인:** `run_g2sys.sh ASYNC=1 BN=1`(HLS compute가 만든 RTL 그대로 + acc LOAD를 C 모델과 비교) seed 1–4 PASS, `err` 0. 보드 multi4 g2b와 single k2 bn의 dump가 기준판과 같다.
- **리뷰 메모:**
  - B 포트 **읽기**(ALU)는 응답 ring으로 가므로 그대로다. `BN`은 쓰기만 좁힌다.
  - HLS를 바꾸어 B 포트에 다른 모양의 쓰기가 생기면 결과가 틀린다. 그때 `e_bwe`가 서지만 `err`는 밖으로 나오지 않는다(§11.3과 같은 한계). 시뮬레이션에서만 보인다.
  - lane 고르기는 we의 bit 16 / 32 / 48만 본다. we가 0이면(읽기) lane 0, `wr` 0이다.

### 12.2 multi4에 2clka (`M/Makefile:120–148`, `M/scripts/vivado.tcl:102–111`, `:333–347`)

- multi4 tree는 RTL을 따로 두지 않고 `X/rtl`을 그대로 쓴다(`SA_RTL_DIR`). 그래서 바뀐 것은 Makefile과 `vivado.tcl`뿐이다.
- `vivado.tcl`은 EVTA i마다 `gemm_2clk_bd`(`gemm_sa_$i`)에 `CONFIG.ASYNC 1 CONFIG.LH $acclat CONFIG.BN $g2abn`을 주고, `gemm_2clka.xdc`의 셀 이름을 EVTA마다 만든다.
- 손으로 맞춘 단계(retime, hold, row Y219)는 `M/scripts/y219route/flow/`(`g2a_retime.tcl`, `hold_netreroute.tcl`, `mmcm_slow_s.tcl`, `mmcm_hp_set.tcl`)다.
- **리뷰 메모:**
  - `reset_multicycle.xdc`의 `if` 버그(XDC가 줄을 버림)를 두 tree 모두 고쳤다(§10.6). 그 전 bitstream은 reset 경로를 더 엄하게 잰 것이라 안전하다.
  - multi4는 K2 / O2를 넘기지 않는다. `vivado.tcl`에 `k2` 변수가 없어, `K2=1`을 줘도 single처럼 inp_mem을 빼지 않는다. 넣지 않기로 했으므로(DSP, §10.10) 지금은 맞다. 넣으려면 `ld_inp` 연결과 inp_mem 생략이 필요하다.

### 12.3 32 × 16 GEMM (`K2`)

**uop와 uop 펼치기** (`L/include/zcu102/vta/hw_spec.h:547–550`, `L/include/zcu102/uop_kernel.h:175`, `X/rtl/sa_uexp.v:158–163`)
```cpp
// vtalib: 보통 step을 만든 뒤 bit 61(kp)과 wgt2 필드를 덮어쓴다
void PushK2(uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index) {
  Push(0, 0, dst_index, src_index, wgt_index, 0, 0, 0);
  const uint64_t m = (uint64_t)((1u << VTA_LOG_WGT_BUFF_DEPTH) - 1) << VTA_UOP_WGT2_0;
  b = (b & ~m) | (1ull << VTA_UOP_K2) | ((uint64_t)wgt2_index << VTA_UOP_WGT2_0 & m);
```
```verilog
// sa_uexp: 명령의 wgt offset을 wgt2에도 더한다
always @(posedge clk) st[DW+SW+WW+32 +: WW+1] <= {uop_data[61], uop_data[DW + SW + WW +: WW] + o_w};
```
- 메모: HLS compute는 uop를 그대로 넘긴다. 그래서 HLS IP는 바뀌지 않는다(`_k2`는 Vivado 이름에만 붙는다).

**inp 메모리** (`X/rtl/gen_gemm_2clk_bd.py:177–190`)
```verilog
(* ram_style = "block", cascade_height = 1 *) reg [127:0] im0 [0:(1<<SW)-1];
(* ram_style = "block", cascade_height = 1 *) reg [127:0] im1 [0:(1<<SW)-1];
if (ld_inp_addr[19]) im1[ld_inp_addr[SW+3:4]] <= ld_inp_din;     // byte 주소 bit 19 = index bit 15(VTA_INP_HI_BIT)
else                 im0[ld_inp_addr[SW+3:4]] <= ld_inp_din;
always @(posedge clk_f) begin ir1 <= {im1[inp_addr], im0[inp_addr]}; ir2 <= ir1; end
```
- 메모: load(`clk`)가 쓰고 GEMM(`clk_f`)이 읽는다. 추론된 BRAM은 두 클럭이면 `CLOCK_DOMAINS INDEPENDENT`가 된다(§9의 `Assume_Synchronous_Clk` 버그와 같은 문제가 생기지 않는다). 같은 entry를 쓰는 동안 읽지 않음은 token 순서(load → g2l)가 보장한다.

**채우기와 두 번째 배열** (`X/rtl/sa_ctrl.v:113–116`, `:169–193`; `X/rtl/gemm_sa.v:142–153`)
```verilog
wire in_newrun = !have_prev || in_wgt != prev_wgt || in_first || (K2 && in_wgt2 != prev_wgt2) || (O2 && in_op != prev_op);
wgt_addr[WW-1:0] <= ... (K2 && start_d) ? w2_d : runq[qr[RD-1:0]];   // bank j: g + j에 wgt, g + j + 1에 wgt2
...
sa_array array2 (.x_in(kp ? inp_data[8*N*(1+K2)-1 -: 8*N] : {8*N{1'b0}}), .go(go2), ...);   // go2 = go + 1
rs[PR*c +: PR] <= $signed(row1[PW*c +: PW]) + $signed(brow[PW*c +: PW]);   // 두 행을 레지스터 한 단에서 더함
```
- 메모: run(같은 weight를 쓰는 step 묶음)은 이제 (wgt, wgt2) 쌍이다. 쌍의 한쪽만 달라도 다시 채운다.
- 짝이 아닌 step은 x = 0이라 배열 2의 행이 0이다. 그래서 행 덧셈은 늘 한다(mux 없음).
- 행 폭이 1 bit 늘어 `sa_rmw`에 `PW + K2`를 넘긴다. tag는 `TD`에 +1.

**vtalib 짝 짓기** (`L/lib/Bundle/VTABundle.cpp:1847–1856`, `:1896`, `:1953`, `:2011–2014`)
```cpp
const bool k2 = evtaK2() && !dw && !pool && cBlocks >= 2 &&
                (wgtAll || (wgtQ > 1 && wgtQ % 2 == 0) ||
                 (wgtQ == 1 && k2Fp <= wgtThread && (!(res && res->add) || lastWgt + k2Fp <= RES_WGT_ENTRY)));
const bool pr = k2 && channelIdx + 1 < cBlocks;                       // 블록 c, c + 1을 한 짝으로
... inputSramBaseAddr | (1u << VTA_INP_HI_BIT) ...                     // c + 1은 같은 entry의 위 반쪽
gemm_ctx.wgt_pair_ = k2Each ? KH * KW : 1;                             // wgt2 = wgt + wgt_pair_
```
- 메모: 짝을 지으면 loop가 블록을 하나 건너뛴다(`channelIdx++`가 짝일 때 한 번 더). 홀수 마지막 블록은 혼자 간다.
- weight를 짝마다 LOAD하는 경우(`k2Each`)에는 thread 몫에 두 배가 들어가야 한다. residual add가 있으면 identity weight entry(`RES_WGT_ENTRY`) 아래여야 한다. 조건이 안 맞으면 그 conv 전체가 짝을 짓지 않는다(맞음은 그대로, 느릴 뿐).
- `gemmop_mxn::operator==`에 `wgt_pair_`가 들어가야 uop 사본(cache)이 섞이지 않는다. 들어 있다(`:199`).

### 12.4 32 × 32 GEMM 2a (`O2`)

**두 반쪽** (`X/rtl/gemm_sa.v:180–214`)
```verilog
wire [DW-1:0] tdm = O2 ? {1'b0, td[DW-2:0]} : td;           // 반쪽 안 주소: bit 11을 뺀다
wire          tv0 = tv && (!O2 || top || !td[DW-1]);          // 반쪽 0: 짝 출력이거나 dst가 반쪽 0
sa_rmw rmw  (.row(row),   .tag_valid(tv0), .tag_dst(tdm), .tag_src(tsm), ...);
sa_rmw rmw1 (.row(row_b), .tag_valid(tv && (top || td[DW-1])), .tag_dst(tdm), .tag_src(tsm), ...);
assign done = done0 || done1;  assign dtok = dtok0 | dtok1;
```
- 메모: 결과 행은 늘 정해진 반쪽으로 간다. 그래서 행을 바꾸는 mux가 없다(처음 안의 `EVTA_ACC_KMOD`는 512 bit × 2의 2:1 mux가 필요했다).
- bias row는 `tsm`(src에서 bit 11을 뺀 것)으로 자기 반쪽에서 읽는다. vtalib가 커널 k + 1의 bias를 위 반쪽의 같은 offset에 두므로 맞다.
- `done` / token을 OR로 합친다. `sa_rmw`의 done은 마지막 step을 **쓸 때** 나온다(`sa_rmw.v:158` `done = v7 && l7`).
  - 명령의 마지막 step이 짝 출력이면 두 반쪽이 같은 cycle에 done을 내고, OR로 하나가 된다. 짝이 아니면 그 step을 쓰는 반쪽 하나만 낸다. 어느 경우든 명령당 done이 정확히 하나다.
  - 이것은 두 `sa_rmw`의 깊이가 같고 같은 tag를 받기 때문에 성립한다. 한쪽에만 단을 더하면 done을 두 번 세게 된다. 바꿀 때 조심할 곳이다.

**채우기 4 cycle** (`X/rtl/sa_ctrl.v:183–193`)
```verilog
wgt_en <= {wgt_en[N-2:0], start || (K2 && start_d) || (O2 && (start_d2 || start_d3))};
wgt_addr[WW-1:0] <= (O2 && start_d3) ? (cop ? c2 ^ WH : c2) :
                    (O2 && start_d2) ? (cop ? c1 ^ WH : c1) :
                    (K2 && start_d)  ? w2_d : runq[qr[RD-1:0]];
```
- 메모: 커널 k + 1의 weight는 `wgt ^ WH`(WH = wgt 주소 맨 위 bit, 1,024)에 있다. 주소 필드를 늘리지 않으려는 것이다.
- **vtalib는 conv weight를 늘 [0, 1024)에 둬야 한다.** 명령의 wgt offset(`o_w`)을 더한 값이 bit 10으로 넘으면 `^ WH`가 엉뚱한 곳을 읽는다. 지금 `conv_kernel`은 `weightSramBaseAddr`를 thread 몫으로 나눠 아래 반쪽만 쓰고, 위 반쪽은 `wLoad`가 같은 offset에 채운다(`:1885`).
- 짝이 아닌 step(`cop` 0)은 같은 weight를 다시 읽어 두 배열 쌍이 같은 행을 낸다. dst bit 11의 반쪽만 쓴다.

**두 클럭 다리의 반쪽** (`X/rtl/gemm_2clka.v:255–280`, `:300–317`, `:331–332`)
```verilog
wire h_ah = O2 && q_h[32*N + DW-1], h_bh = O2 && q_h[PB+BD + DW-1], h_oh = O2 && q_h[PO+8*N + DW-1];
x_awe  <= (q_go && h_f[0] && !h_ah) ? q_h[32*N+DW +: 64] : 64'd0;     // 반쪽 0
x_awe1 <= (O2 && q_go && h_f[0] && h_ah) ? q_h[32*N+DW +: 64] : 64'd0; // 반쪽 1
...
ha1 <= O2 && x[32*N + DW-1]; ha2 <= ha1;                                // 2 cycle 늦은 bit 11로
ra <= ha2 ? acc1_a_dout : acc_a_dout;                                   // 응답 512 bit 2:1
```
- 메모: HLS는 acc / out을 평평한 주소로 본다. 다리가 bit 11로 반쪽을 고르므로 HLS compute, load, store는 그대로다.
- 응답 mux는 BRAM 출력 레지스터와 `ra` 사이(`clk_f`)에 있다. 2b 빌드의 실패 경로 목록에 없었다.

**acc / out을 wrapper 안에** (`X/rtl/gen_gemm_2clk_bd.py:129–169`)
```verilog
(* ram_style = "block" *) reg [511:0] am0 [0:HD-1];  ...  am1, om0, om1     // HD = 2^(DW-1)
always @(posedge clk) begin
  s0r <= om0[st_out_addr[DW+2:4]]; s0q <= s0r;
  s1r <= om1[st_out_addr[DW+2:4]]; s1q <= s1r;
  sh1 <= st_out_addr[DW+3]; sh2 <= sh1;
end
assign st_out_dout = sh2 ? s1q : s0q;                                    // store 읽기 지연 2
```
- 메모: store가 `st_out`(clk)으로 out을 읽는다. `vivado.tcl`이 store의 `RD_LAT`를 2로 둔다(`:347–348`). acc_mem / out_mem BD 셀은 만들지 않는다(`:362–`).
- out 반쪽은 `clk_f`로 쓰고 `clk`로 읽는다. 같은 entry를 쓰는 중에 읽지 않음은 g2s token(쓰기 뒤에 나감)이 보장한다. 전과 같은 규칙이다.

**vtalib** (`L/lib/Bundle/VTABundle.cpp`)
```cpp
const bool o2 = evtaO2() && !dw && !pool && !(res && res->madd) && !rep4 && nFilterinLoop >= 2 &&
                ACC_BUFF_DEPTH >= 2 * ACC_MEM_ENTRY;                                       // :1642
const uint32_t nP = o2 ? (nFilterinLoop + 1) / 2 : nFilterinLoop;                         // 반쪽마다 커널 slot
auto kOff = [&](uint32_t f) { return o2 ? (f / 2) * KS + (f & 1) * ACC_MEM_ENTRY : f * KS; };   // :1717
auto wLoad = [&](uint32_t off, uint32_t xs, uint32_t st, uint32_t wb) {                    // :1885
  for (uint32_t h = 0; h < (o2 ? 2u : 1u); h++)
    loadBuffer2D(vtaCmdH, vta_filter_buf, off + h * st, xs, nInHalf(h), o2 ? 2 * st : st, ..., wb + h * WGT_MEM_ENTRY, 1);
};
gemm_ctx.n_kernel_ = o2 ? nFilterinLoop / 2 : nFilterinLoop;  gemm_ctx.o2_ = o2;
if (o2 && nFilterinLoop % 2) { struct gemmop_mxn g1 = gemm_ctx; g1.o2_ = 0; g1.n_kernel_ = 1; ... pushG(g1); }   // :2047–2057
for (uint32_t half = 0; half < (o2 ? 2u : 1u); half++) { ... }                            // :2111, ALU / STORE 반쪽마다
```
- 메모:
  - 커널 f는 반쪽 f % 2의 slot f / 2다. bias / residual / weight도 같은 규칙이다(`rOff`).
  - ALU loop를 반쪽마다 돌리며, residual LOAD의 token pop은 반쪽 0에서만 한다(`:2330`). 반쪽 1에서 또 pop하면 token이 모자라 멈춘다.
  - O2 호출은 `accKeepClear`로 bias 재사용(`EVTA_BIAS_KEEP`)을 끈다(`:1646`). bias LOAD가 반쪽마다 두 번이라 기존 키(`accKeepHit`)에 맞지 않기 때문이다. MobileNetV2의 O2 손해 후보 중 하나다(§10.10).
  - 시뮬레이터(`L/lib/simulator/sim_driver.cc:425–438`)는 op step을 두 번 계산한다(반쪽 0은 wgt, 반쪽 1은 `wgt ^ VTA_WGT_HALF`). bias reset GEMM은 시뮬레이터에 없어 그 부분은 보드에서만 확인된다.
- **확인:** `run_gemm_sa_o2.sh` seed 8개, `run_o2_test.sh`(conv 11개 × K2 / O2 넷 다 같은 hash), `run_epi_test.sh EVTA_O2=1 EVTA_K2=1`(66 × 4 0 differ), `run_gemm_2clka.sh K2=1 O2=1`, `run_g2sys.sh ... O2=1`(store `st_out`까지).

### 12.5 2b: DSP 하나에 weight 둘 (`PK`, `X/rtl/sa_array_pk.v`, `sa_pe_pk.v`, `gemm_sa.v:118–141`)

- **PE** (`sa_pe_pk.v`, 11-28 실험 그대로): A port(27 bit)에 `w_hi · 2^19 + w_lo`, B port에 x. 곱 둘이 P의 다른 bit 자리에 나온다. 열 16개 합은 lane마다 19 bit 안이다(|w| ≤ 127이면 |합| ≤ 260,096 < 2^18).
- **lane 나누기** (`sa_array_pk.v:150–156`)
```verilog
sp <= {pb[38:19] + {19'd0, pb[18]}, {(PW-19){pb[18]}}, pb[18:0]};   // 아래 lane 부호가 위 lane에서 1을 빌린다
```
- **SPLIT 채우기** (`sa_array_pk.v:64–110`): 아래 lane(커널 k)은 g + j에 `stg`에 잡고, 위 lane(커널 k + 1)은 매 cycle `hr`에 받아 두었다가, g + 3 + j에 둘을 묶어 PISO에 넣는다.
```verilog
always @(posedge clk) if (gl[j]) stg[j] <= wd[128*j +: 128];      // gl[j] = go 지연 j
always @(posedge clk) hr[128*j +: 128] <= wd[128*j +: 128];        // 1 cycle 늦은 사본
wire signed [7:0] lo = SPLIT ? stg[j][8*k +: 8] : ...;
wire signed [7:0] hi = SPLIT ? hr[128*j+8*k +: 8] : ...;
assign pk[j][27*k+26:27*k] = {hi, 19'd0} + {{19{lo[7]}}, lo};
sr[j] <= gc[j] ? pk[j] : {sr[j][404:0], 27'd0};                    // gc[j] = gf 지연 j, gf = go 지연 3
```
- 메모: `sa_ctrl`은 bank j를 g + j에 wgt, g + j + 2에 `wgt ^ WH`로 읽는다(O2의 채우기 순서 그대로). 배열 B는 go가 1 cycle 늦어 wgt2 / `wgt2 ^ WH`를 같은 상대 시각에 받는다. 그래서 `hr`(1 cycle 늦은 사본)이 g + 3 + j에 커널 k + 1의 bank를 갖고 있다. 이 타이밍은 `sa_ctrl`의 채우기 순서에 묶여 있다. 둘 중 하나를 바꾸면 다른 쪽도 바꿔야 한다.
- **행 합** (`gemm_sa.v:126–140`): 두 packed 배열의 낮은 lane끼리 → `rs0`(반쪽 0), 높은 lane끼리 → `rs1`(반쪽 1). dw 행은 반쪽마다 사본(`dd0`, `dd1`, `keep`)과 선택 레지스터(`ds0`, `ds1`, `tag_dw_e2`에서 2 cycle 일찍)를 따로 둔다(580 MHz 실패 경로였다).
- **리뷰 메모:**
  - **weight −128을 넣으면 조용히 틀린다.** 하드웨어에 검사가 없다. 위 lane의 −128 · 2^19와 음수 아래 lane이 27 bit A를 넘는다. 그래서 vtalib의 clip(§12.6)이 맞음의 일부다.
  - 짝이 아닌 step은 두 lane에 같은 weight가 들어간다(2a와 같은 행). `EVTA_O2=0`으로 보드 dump가 같아 확인됐다.
  - `sa_array_pk`의 `SPLIT=0` 경로(11-28 실험)는 `wd` 2N bank를 쓴다. 지금 빌드에서는 쓰지 않는다.

### 12.6 weight −128 → −127 (`L/include/zcu102/cmd_queue.h:128–154`, `:173–175`, `:929–940`; `L/lib/Bundle/VTABundle.cpp:1461–1481`)

```cpp
// 1) runtime의 wgt LOAD: LOAD 전에 DRAM 영역을 고치고 flush
if (dst_memory_type == VTA_MEM_ID_WGT && WgtClip()) ClipWgt(src, src_elem_offset, x_size, y_size, x_stride);
// 2) replay: relocate한 wgt LOAD마다, DRAM 주소당 한 번
if (WgtClip())
  for (auto &c : owner.relocs) {
    VTAMemInsn *m = reinterpret_cast<VTAMemInsn *>(InsnAt(owner.segs[c.seg].insn, c.idx));
    if (m->opcode != VTA_OPCODE_LOAD || m->memory_type != VTA_MEM_ID_WGT || !bufs[c.buf]) continue;
    const uint64_t key = (uint64_t)(b->phy_addr() / c.elem_bytes) + c.elem_offset;
    if (!ClippedWgt().insert(key).second) continue;
    ClipWgt(b, c.elem_offset, m->x_size, m->y_size, m->x_stride);
  }
// 3) 실행 때 만드는 weight(attention matmul 셋): 만든 곳에서
wclipBuf(wgt[i], (size_t)Np * Kp);                                     // VTABundle.cpp:5345, :5429, :5502
```
- **왜 셋인가:** 1)만으로는 첫 호출만 고친다. 2) 모양이 같은 conv는 첫 호출의 기록을 다른 buffer로 다시 쓰므로 `LoadBuffer2D`를 지나지 않는다. 보드에서 이것 때문에 MobileNetV2Tf conv 29의 한 채널이 틀렸다(§10.10). 3) 실행 때 만드는 weight는 매 실행 값이 바뀌므로 만들 때마다 고친다.
- **켜는 조건:** `/tmp/evta_bitstream`에 `_o2pk`, 또는 `EVTA_WCLIP=1`. 같은 실행 파일을 K2 판에서 `EVTA_WCLIP=1`로 돌린 dump가 2b와 같아야 한다. 이것이 보드 검증의 기준이었다.
- **리뷰 메모:**
  - **키가 시작 주소뿐이다.** 같은 시작 주소에서 더 큰 영역을 LOAD하는 기록이 뒤에 오면 나머지가 고쳐지지 않는다. 지금 conv는 같은 weight buffer를 같은 모양으로만 LOAD해 문제가 없다. 키에 `x_size`, `y_size`를 넣는 것이 안전하다.
  - **buffer pool이 주소를 다시 쓰면 놓친다.** 상수 weight는 해제되지 않고, 실행 때 만드는 weight는 3)이 고치므로 지금은 맞다. 실행 때 weight를 만드는 새 경로가 생기면 `wclipBuf`를 잊기 쉽다.
  - 2)는 replay마다 reloc 목록을 돈다(hash 찾기). Resnet18은 짧지만 0이 아니다. 판이 `_o2pk`가 아니면 돌지 않는다.
  - `WgtClip`(cmd_queue.h)과 `evtaWClip`(VTABundle.cpp)이 같은 판정을 두 번 쓴다. 하나로 합치는 것이 좋다.
  - weight를 바꾸므로 출력이 K2 판과 조금 다르다. 정확도는 MobileNetV2 −0.19, MobileNetV2Tf +0.04, DeiT +0.03 %p(10,000장)였다.

### 12.7 580 MHz용 고침 (`a5a340e` 이후)

| 파일:줄 | 고친 것 | 실패하던 경로 |
|---|---|---|
| `X/rtl/sa_array.v` `gcr` | `max_fanout 16` | PISO load(배열 둘) |
| `X/rtl/gen_gemm_2clk_bd.py:179–180` | `cascade_height 1` | 새 inp BRAM cascade |
| `X/rtl/sa_dw.v:62–64` | 곱을 2단으로, 2b에서는 `use_dsp`(48 DSP) | `sa_dw` LUT 곱 |
| `X/rtl/sa_rmw.v:82–83` | `hb4`, `hm4`, `m4`에 `max_fanout 16` | 합성이 두 반쪽의 round 상수를 하나로 합침 |
| `X/rtl/sa_array_pk.v:65–70` | `g1`, `gcr`, `glr`에 `max_fanout 16`, `hr` 레지스터 | 아래 lane 저장 enable, BRAM → pack → PISO |
| `X/rtl/gemm_sa.v:128–131` | dw 행 사본, 선택 레지스터 복제 | tag → 2 × 320 mux |

- 메모: `max_fanout`은 합성이 레지스터를 복제하게 한다. 논리는 같으므로 시뮬레이션 결과가 바뀌지 않는다. `use_dsp`는 DSP를 48개 더 쓴다(2b DSP 589는 이것을 포함한 값).

### 12.8 시험 (이 절에서 더한 것)

| 시험 | 무엇 | 결과 |
|---|---|---|
| `X/rtl/tb/run_gemm_sa_k2.sh` | gemm_sa K2 대 bench 모델 | 7 seed PASS |
| `X/rtl/tb/run_gemm_sa_o2.sh` (`PK=0/1`) | gemm_sa O2 / 2b 대 bench 모델(짝 / 혼자, kp, reset, bias 반쪽) | 2a 8 seed, 2b 3 seed + 조건 5가지 PASS |
| `X/rtl/tb/run_gemm_2clka.sh K2=1 O2=1 PK=1` | 두 클럭 다리 + 2b 대 한 클럭 2a | seed 1–2 PASS |
| `X/rtl/tb/run_g2sys.sh ASYNC=1 BN=1 K2=1 O2=1 PK=1` | HLS compute RTL + BD 대 C 모델(`g2sys_gen.cc` `NOBIAS`, `WCLIP`) | seed 1–3 PASS |
| `L/tests/run_k2_test.sh`, `run_o2_test.sh` | 시뮬레이터 conv 11개를 K2 / O2 켜고 끄고 | hash 같음 |
| 보드 `o2cmp.sh` | 7개 모델 dump 1,267개(2b 대 K2 + `EVTA_WCLIP=1`) | 0 differ |

- `tb_g2sys`는 O2에서 bias 행을 쓰지 않는다(`NOBIAS`). C 모델의 acc가 평평해 "bias row는 자기 반쪽에서 src를 읽는다"는 규칙을 흉내 내지 못하기 때문이다. bias 반쪽 규칙은 `tb_gemm_sa_o2`와 보드 dump가 확인한다.
