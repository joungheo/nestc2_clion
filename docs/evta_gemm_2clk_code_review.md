# 2-clock GEMM(`GEMM=2clk`) 코드 리뷰: RTL, HLS compute, Vivado, 시험

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

2026-12-03. [evta_gemm_2clk.md](evta_gemm_2clk.md)의 2-clock GEMM을 만든 코드를 기능마다 설명한다. 결과는 EVTA 1개 278.1 / 556.25 MHz, `_alux3_dma2`(400 MHz)에 비해 Resnet18 22.93 → 18.76 ms, Resnet50 58.16 → 49.60 ms, MobileNetV2Tf 13.25 → 11.13 ms다(§6.4).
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
