# 2b 이후 코드 리뷰: weight clip, O2 한 명령, DW2, rq_acc, GRQA, 비동기 실행

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

2026-12-11. [evta_gemm_2clk_code_review.md](evta_gemm_2clk_code_review.md) §12가 32 × 32 GEMM 2b(commit `542b22f`, 12-08)까지 다뤘다. 이 문서는 그 뒤 코드를 다룬다.
- commit 8개(`01b503c` ~ `ab7866f`, 12-08 ~ 11): weight clip을 하드웨어로, O2 두 반쪽을 한 명령으로, DW2, rq_acc, multi4 배치 스크립트
- 아직 commit하지 않은 작업 다섯(12-11): [resnet50_optimization.md](resnet50_optimization.md) §5.10의 항목 1 ~ 5

single EVTA Resnet50Tv는 2b 21.28 ms(1장)에서 시작했다. rq_acc판 398 / 572 MHz에서 17.21 ms(정상 상태 처리량)가 되었고, 항목 1 · 3 · 5 · 1+를 더해 15.83 ms가 되었다(§8 ~ §10).

기능마다 다음을 적는다.
- 무엇을 왜 넣었나
- 어느 파일, 어느 함수인가
- 핵심 코드
- 어떻게 맞는지 확인했나
- 리뷰에서 본 위험

**읽는 법.**
- 코드 위치는 `파일:줄`이다. 2026-12-11의 작업 트리(commit `ab7866f` + 아직 commit하지 않은 변경) 기준이다.
- 줄임말:
  - `X/` = `vta-hw-zcu102-systolic/hardware/xilinx/`
  - `M/` = `vta-hw-zcu102-multi4/hardware/xilinx/`
  - `L/` = `vtalib-zcu102-systolic/`
  - `B` = `L/lib/Bundle/VTABundle.cpp`
- 우리가 고친 곳에는 `//#### JO added / changed (<날짜>)` 표식이 있다. 그 주석이 설계 설명이므로 함께 읽는다.
- 리뷰 의견에는 무게를 붙인다.
  - **상**: 틀린 결과가 날 수 있다.
  - **중**: 지금은 맞지만 규칙이 코드 밖에 있다.
  - **하**: 정리할 것.

## 0. 한눈에

| § | 기능 | 층 | 주 파일 | 스위치 | commit |
|---|---|---|---|---|---|
| 1 | weight −128 → −127을 load에서,<br>580 MHz용 고침 | RTL / vtalib | `X/rtl/load_dma.v`, `sa_rmw.v`,<br>`sa_ctrl.v`, `B` | `PK=1` → `_o2pkh` | `01b503c` |
| 2 | O2 두 acc 반쪽을 한 명령으로,<br>그룹당 kernel × 2 | vtalib | `B` `HalfSpec` / `gHalf` | `EVTA_O2_MERGE`,<br>`EVTA_O2_NF2` | `88bc31f` |
| 3 | O2 reset / bias reset을 uop 하나로 | vtalib | `B`, `L/include/zcu102/uop_kernel.h` | `EVTA_O2_RESET` | `1301970` |
| 4 | depthwise 채널 블록 둘을 한 step에 | RTL / vtalib | `X/rtl/gemm_sa.v`, `B` | `DW2=1` → `_dw2`,<br>`EVTA_DW2` | `2bec065` |
| 5 | ALU requantize 값을 acc에도 | HLS / vtalib / 컴파일러 | `X/src/vta.cc`, `B`,<br>`VTASave.cpp` | `RQACC=1` → `_rqa`,<br>`EVTA_RQ_ACC`,<br>`-vta-sched-multi` | `c4e758e` |
| 6 | multi main: 복사본마다 따로 | bundle main | `multi_threads_main.cpp` × 15 | `MULTI_FREE` | `db058f9` |
| 7 | 배치 / 클럭 바꾸기 스크립트 | Tcl | `X/scripts/impl_var.tcl` 외,<br>`M/.../retarget.tcl` | – | `ebac33b`,<br>`ab7866f` |
| 8 | conv0 + pool에 K2 / O2,<br>conv0 tile 28 × 28 | vtalib / 컴파일러 | `B`, `VTASave.cpp`,<br>`VTASchedules.h` | `EVTA_POOL_PAIR` | 안 함 |
| 9 | residual add를 O2 한 step으로 | vtalib | `B` `gemm_res_o2` | `EVTA_RES_PAIR` | 안 함 |
| 10 | 마지막 run을 기다리지 않고 돌아옴 | vtalib | `L/include/zcu102/cmd_queue.h`,<br>`L/lib/zcu102/api.cc` | `EVTA_ASYNC` | 안 함 |
| 11 | GEMM requantize 값을 acc에도 | RTL / vtalib | `X/rtl/sa_rmw.v`, `B` | `GRQA=1` → `_grqa`,<br>`EVTA_GEMM_RQA` | 안 함 |
| 12 | store를 HP1으로,<br>inp LOAD를 두 HP 포트로 | RTL / Tcl | `X/scripts/vivado.tcl`,<br>`X/rtl/load_dma.v` | `STHP1=1` → `_st1`,<br>`INP2P=1` → `_w2i` | 안 함 |
| 13 | 시험 | tb / 시뮬레이터 / 보드 | – | – | – |
| 14 | 위험 모음 | – | – | – | – |

## 1. weight clip을 load에서, 580 MHz용 고침 (`01b503c`)

**왜.** 2b(DSP 하나에 weight 둘, `PK=1`)는 weight가 −127..127이어야 한다.
- 처음에는 vtalib가 DRAM의 weight를 고쳤다(`EVTA_WCLIP`).
- 그 비용이 컸다. 첫 장에서 LOAD 영역을 훑는 데 약 130 ms가 들었고, DeiT는 런타임 weight를 매 장 약 3.4 ms 동안 고쳤다.
- 그래서 load DMA가 SRAM에 쓸 때 고치게 했다. 이름은 `_o2pkh`(h = hardware)다.

같은 commit에서 403 / 580 MHz를 맞추려고 RTL 셋을 고쳤다.

### 1.1 `load_dma` WCLIP (`X/rtl/load_dma.v:132`)

```verilog
function automatic [127:0] wclip(input [127:0] d);
  ...
  if (WCLIP != 0)
    for (b = 0; b < 16; b = b + 1)
      if (d[8*b +: 8] == 8'h80) wclip[8*b +: 8] = 8'h81;
endfunction
...
wgt_din <= wclip(rdata);          // W_DATA: one port
wgt_din1 <= wclip(rdata1);        // W_W2: the second port (LOAD2P)
```

- byte마다 비교기와 mux 하나씩이다. 16 byte가 병렬이고, 기존 `wgt_din` 레지스터 앞에 들어간다. 단계는 늘지 않는다.
- `vivado.tcl:318`은 `PK`가 켜진 빌드에서만 `CONFIG.WCLIP 1`을 건다.
- vtalib의 `evtaWClip()`과 `cmd_queue.h`의 `WgtClip()`은 이름에 `_o2pk`가 있고 `_o2pkh`가 없을 때만 켜진다. 그래서 `_o2pkh`에서는 소프트웨어 clip이 돌지 않는다.

### 1.2 `sa_rmw` OREG (`X/rtl/sa_rmw.v:32`, `:136`)

out 경로를 두 단계 늘렸다(S7 → S9).
- 산술 shift를 두 번에 나눈다(`>>> {sh[4:3], 3'd0}`, 그다음 `>>> sh[2:0]`).
- clip 비교(`lt8` / `gt8`)를 레지스터에 담은 뒤 고른다.
- 반올림 상수(`hb3` / `hm3`)를 한 단계 앞(`q2`)에서 만들고 lane마다 복사한다(`keep`). 합성이 O2 두 반쪽의 복사본을 합쳐서 fanout이 컸기 때문이다.

acc 쓰기(S4)는 그대로다. `done`과 token만 두 cycle 늦어진다(`vo = OREG ? v9 : v7`). `busy`에 `v8` / `v9`가 들어간다.

### 1.3 `sa_ctrl` tready를 레지스터에서 (`X/rtl/sa_ctrl.v:125`, `:157`)

```verilog
wire [FD+1:0] f_next = {1'b0, wp - rp} + enq - issue;
wire [RD+1:0] q_next = {1'b0, qw - qr} + (enq && in_newrun) - start;
always @(posedge clk) begin
  f_ok <= !rst && f_next < (1 << FD);
  q_ok <= !rst && q_next < (1 << RD);
end
assign s_uop_tready = O2 ? (!rst && f_ok && !(in_newrun && !q_ok)) : ...;
```

- 문제: `wp → f_full → tready → sa_uexp`의 조합 경로가 −0.166 ns였다.
- 첫 판은 "count + 1 < depth"를 한 cycle 늦게 봤다. tb `GAP 0`에서 GEMM cycle이 24 % 늘었고, 보드에서도 보였다.
- 지금 판은 이번 cycle의 enq / issue를 넣은 다음 cycle의 정확한 count로 비교한다. 자리를 버리지 않는다.

### 1.4 out 반쪽 쓰기를 한 cycle 늦게 (`X/rtl/gen_gemm_2clk_bd.py:160`)

`sa_rmw o → om` BRAM이 −0.156 ns였다. 쓰기 주소, 데이터, 바이트 enable을 레지스터에 한 번 담는다.

store는 g2s token을 받은 뒤에 out을 읽는다. token은 clk로 넘어오는 데 두 cycle 이상 걸린다. 그래서 한 cycle 늦은 쓰기도 store보다 앞선다.

### 1.5 vtalib 쪽 (`B:1596` `clip8`, `B:1618` `wclipConst`, `cmd_queue.h:168`)

`_o2pk`(h 없는) 시험판용으로 남긴 소프트웨어 clip을 빠르게 했다.
- `clip8`은 8 byte씩 본다. `x = word ^ 0x80..80`이면 −128인 byte가 0이 된다. 그다음 0 byte 검사식 `(x − 0x01..01) & ~x & 0x80..80`으로 −128이 있는 word만 byte 단위로 고친다.
- `wclipConst`는 bundle 상수 weight 버퍼를 첫 사용 때 통째로 한 번 고친다. 그 뒤 `VTAMarkWgtClipped`가 표시하면 LOAD마다 하던 영역 검사를 건너뛴다.

**확인.**
- tb: `run_gemm_sa_o2` PK 0 / 1, `run_gemm_sa_k2`, `run_gemm_2clka` K2 O2 PK, `run_g2sys` PK, `run_load_dma2p` WCLIP 0 / 1 모두 PASS.
- 보드: 7 모델 conv dump 1,267개가 K2판 + `EVTA_WCLIP=1`과 같았다.
- K2 → 2b 1장 ms: Resnet18 10.86 → 8.98, Resnet50Tv 27.87 → 22.86.

**리뷰.**
- (하) `WgtClippedBufs()`는 lock 없는 `unordered_set`이다. multi4 복사본이 동시에 insert / count할 수 있다. 다만 켜지는 것은 `_o2pk`(h 없는) bitstream뿐이고, 그런 판은 지금 보드에 없다.
- (하) `L/lib/zcu102/api.cc`와 시뮬레이터 `runtime.cc`에서 12-07 `VTAUopPushO2` 설명 주석이 새 함수 `VTAMarkWgtClipped` 위로 밀려 있다. 주석을 제자리로 옮긴다.
- (하) `clip8`의 `*(const uint64_t *)` 읽기는 strict aliasing 위반이다. clang-8에서는 바르게 돈다. `memcpy`로 바꾸면 같은 코드가 나온다.

## 2. O2 두 acc 반쪽을 한 명령으로 (`88bc31f`)

**왜.** O2에서는 tile마다 reset, bias reset, ALU 패스(SHR / MAX / MIN / ADD / relu / LUT), residual GEMM을 반쪽마다 따로 냈다. 명령 수가 두 배였고, 명령마다 고정 비용이 붙었다.

### 2.1 `HalfSpec` / `gHalf` (`B:160`)

```cpp
struct HalfSpec {
  uint32_t n = 1, acc = 0, inp = 0, r = 0;   // r: 1301970 (§3)
  bool operator==(const HalfSpec &o) const { ... }
};
thread_local HalfSpec gHalf;
...
struct ResetAcc { uint32_t base_, size_; HalfSpec hs_ = gHalf; ... };
int reset_acc(void *param, VTACommandHandle cmdh) {
  ...
  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 0, 1, p->base_ + k * p->hs_.acc, 0, 0, 0, 0, 0);
```

- uop context를 만들 때 `gHalf`를 복사한다. `n = 2`이면 uop마다 두 번 넣는다. 둘째는 acc 주소 + `ACC_MEM_ENTRY`(위 반쪽)이고, inp 주소 + `KS × nP`(residual GEMM)다.
- uop 캐시의 `operator==`도 `hs_`를 비교한다. 그래서 n 1과 n 2의 uop가 섞이지 않는다.
- context는 9종이다: `ResetAcc`, `ShiftContext`, `AddContext`, `AluContext`, `ResGemmContext`, `BiasResetContext`, 그리고 §4 `DwShrContext`, §8 `PoolMax2Context`, §9.
- `conv_kernel`은 두 반쪽의 kernel 수가 같을 때(`o2m`, `B:1872`) tile의 reset과 epilogue 앞뒤에서 `gHalf`를 켰다가 끈다. `EVTA_O2_MERGE=0`이면 예전처럼 반쪽마다 낸다.

### 2.2 그룹당 kernel × 2 (`B:1847`)

O2에서는 acc / wgt 반쪽마다 thread의 nP kernel이 들어간다. 그래서 그룹당 kernel이 한 반쪽 용량의 두 배까지 된다. 그룹이 줄면 input tile을 다시 LOAD하는 횟수도 준다.

`n`이 될 조건:
- kernel block 수를 나눈다.
- 1 × 1 conv에서 한 반쪽의 weight가 thread의 wgt 몫에 들어간다.
- residual add가 있으면 n개 tile이 thread의 inp 몫에 들어간다.

12-08 Resnet18 layer1 버그(2 × 784 > 1024, inp 4095 너머에 씀)와 같은 조건을 그대로 둔다. `EVTA_O2_NF2=0`이면 끈다.

**확인.**
- 시뮬레이터: `run_o2_test`, `run_epi_test EVTA_O2=1`, Resnet18 bundle O2 on / off dump 40개 같음.
- 보드: 7 모델 dump 1,267개 같음.
- 2b 1장 ms: Resnet50 23.60 → 22.44, Resnet50Tv 22.84 → 21.82, MobileNetV2Tf 7.26 → 7.17.

**리뷰.**
- (중) `gHalf`는 전역 상태(thread_local)다. 켜고 끄는 사이에서 return하거나 예외가 나면 다음 call의 context가 n 2로 만들어진다. 지금은 그 사이에 return이 없다. RAII guard(`struct HalfScope { HalfScope(HalfSpec h) { gHalf = h; } ~HalfScope() { gHalf = {}; } }`)로 바꾸면 규칙이 코드에 들어간다.

## 3. O2 reset / bias reset을 uop 하나로 (`1301970`)

`gemm_sa`는 이미 O2 bit가 선 uop로 두 반쪽에 쓴다. 그래서 reset과 bias reset은 uop 두 개 대신 O2 bit uop 하나로 된다(`uop_kernel.h:186` `PushResetO2`). RTL은 바꾸지 않았다.
- `HalfSpec.r = 1`이면 `reset_acc` / `bias_reset_acc`가 `VTAUopPushResetO2`를 부른다.
- `EVTA_O2_RESET=0`이면 uop 두 개로 낸다.
- 시뮬레이터 `sim_driver.cc`도 O2 bit reset이 두 반쪽을 쓰게 했다. 그동안 시뮬레이터에 없던 bias reset(`acc[dst] = acc[src]`, out에는 requantize 값)도 넣었다.

**확인.** 2b와 d1 bitstream에서 dump가 같았다. Resnet50Tv 21.79 → 21.28 ms.

**리뷰.**
- (하) 시뮬레이터의 O2 reset 세기 `static uint64_t nr`는 lock 없이 여러 thread가 올린다. 진단 출력일 뿐이다.

## 4. DW2: depthwise 채널 블록 둘을 한 step에 (`2bec065`)

**왜.** 32 × 32 GEMM에서도 depthwise(창 유닛 `sa_dw`)는 16 채널씩이었다. MobileNetV2Tf에서 depthwise의 몫이 컸다.

### 4.1 RTL (`X/rtl/gemm_sa.v:118`, `:148`, `:186`)

```verilog
if (DW2 && K2 && O2) begin : g_dw2
  reg gdw2 = 1'b0;
  always @(posedge clk) gdw2 <= rst ? 1'b0 : go;   // one cycle after the first unit (as the second array)
  sa_dw #(.N(N), .PW(PW)) dwu2 (.x_in(inp_data[8*N*(1+K2)-1 -: 8*N]), .go(gdw2), .wd(wgt_data), ..., .row_out(drow2));
end
...
always @(posedge clk) os <= DWU && top_e3;                       // replicated select, three cycles early
always @(posedge clk) begin dd0 <= drow; dd1 <= os ? drow2 : drow; end
```

- 둘째 창 유닛이 inp의 위 반쪽(K2 256-bit entry의 hi)을 받는다. weight는 둘째 array처럼 한 cycle 늦게 읽은 wgt2다.
- O2 bit가 선 dw step에서는 acc 위 반쪽에 둘째 창 유닛의 줄을 쓴다.
- `sa_ctrl`은 `tag_op`를 한 cycle(`tag_op_e`), 세 cycle(`tag_op_e3`) 앞서 내준다. 2b에서는 고르는 신호를 레지스터로 복제한다(`max_fanout 24`).

### 4.2 vtalib (`B:1559` `evtaDw2`, `B:1783`)

- block f와 f + nP를 한 step에 짝짓는다(`VTAUopPushDwO2`). f + nP의 입력은 inp 위 반쪽(`VTA_INP_HI_BIT`)에, 출력은 acc 위 반쪽에 간다.
- n과 virtual thread 수는 GEMM 패스 수(`blocks / n × ceil(n / 2)`)가 가장 적은 것으로 고른다. 홀수 n이면 마지막 block은 혼자 간다.
- 짝이 없을 때만 thread를 1로 줄인다(`EVTA_DW2_VT1`). 보드에서 96채널 2 thread n 3은 379 us였고, 1 thread n 6은 468 us였다. 1 thread에서는 LOAD가 GEMM 뒤에 숨지 못했다.

**확인.** tb `tb_gemm_sa_o2 DWP`, 시뮬레이터 `run_dw_test`. 보드(d1 시험판 373 / 537 MHz): dump 같음, MobileNetV2Tf 7.459 → 7.157 ms. 기본 판은 아니다(2b가 `SYS_BIN`).

**리뷰.**
- (하) `conv_kernel` 안에서 `nVirtualThread`를 바꾼다(`B:1783` 블록). 그 뒤 thread 수로 계산하는 값은 모두 바뀐 값을 쓴다. 바꾸기 전 값이 필요한 곳은 `vt0`뿐이고, 로그에만 쓴다.

## 5. ALU rq_acc (`c4e758e`)

**왜.** residual이 있는 conv(Resnet)는 epilogue가 conv의 int8을 acc에서 읽는다. 그래서 GEMM의 out 쪽 requantize를 쓸 수 없었고, acc에서 ALU 패스 셋(SHR, MAX, MIN)을 돌았다.

### 5.1 ISA와 HLS (`X/src/vta.cc:934`, `:1000`)

```cpp
o_tensor[i][b] = requant(dst_tensor[i][b], o_tensor[i][b], insn.rq_en, insn.rq_round, ...);
#ifdef VTA_RQ_ACC
if (insn.rq_acc && insn.rq_en)
  dst_tensor[i][b] = (acc_T) o_tensor[i][b];   // the requantized int8, sign-extended, into acc too
#endif
```

- `VTAAluInsn`의 pad bit 하나를 `rq_acc`로 쓴다(`hw_spec.h` 세 벌: HLS, vtalib zcu102, 시뮬레이터).
- 두 곳 모두 ALU imm 루프다(slot 루프와 일반 루프). 참조 모델 `alu_ext_ref.h`도 `use_imm`일 때만 쓴다. 둘이 맞다.

### 5.2 vtalib (`B:1074` `evtaRqAcc`, `B:2482`)

```cpp
if (!rqConv && !rqPool && rqOn && evtaRqAcc()) {
  VTARequant(vtaCmdH, 1, 0, 0, lo0, hi0);
  VTARequantAcc(vtaCmdH, 1);
  pushAlu(vtaCmdH, idEVTA, outputSramBaseAddr, outputSramBaseAddr, KS * nFh, RES_ALU_SHR, 1, (int)shift);
  VTARequantAcc(vtaCmdH, 0);
  VTARequant(vtaCmdH, 0, 0, 0, 0, 0);
}
```

SHR의 결과를 rq clip `[lo0, hi0]`(round 0, shift 0)으로 자른다. 그래서 SHR / MAX / MIN 셋과 같은 값이 명령 하나로 나온다.

### 5.3 `-vta-sched-multi` (`VTASave.cpp:133`)

`VTASchedules.h` 끝의 multi-EVTA 목록을 먼저 찾는다. 이 목록은 multi4 g2b에서 4 복사본을 함께 돌리며 찾았다. `gen_multi4_bundles.sh`가 이 옵션을 넘긴다.

**확인.**
- `run_csim.sh RQACC=1`: 무작위 60 프로그램이 참조 모델과 같았다. 틀리게 만든 판은 잡았다.
- `run_epi_test.sh`: 396 경우 0 differ.
- 보드: 7 모델 dump가 2b와 같았다.
- single 1장 Resnet50Tv: 2b 403 / 580에서 18.80, `_rqa` 398 / 572에서 17.22 ms.
- multi4 Resnet50Tv 4 복사본: 83.2 → 84.8 fps(HP 281.7 MHz). `-vta-sched-multi`로 81.9 → 83.4 fps.

**리뷰.**
- (하) `evtaRqAcc()`(그리고 §11의 `evtaGemmRqAcc()`)는 `static int on = -1`로 늦게 정한다. multi4 복사본이 처음 동시에 부르면 data race다. 값은 같으므로 결과는 맞다. 다른 `evta*()`처럼 `static const bool on = [] { ... }();`로 바꾼다.

## 6. multi main: 복사본마다 따로 (`db058f9`)

`multiFree()`의 기본을 1로 바꿨다(`multi_threads_main.cpp:367`). DPU의 multi-thread 시험처럼 복사본이 서로를 기다리지 않는다. `MULTI_FREE=0`이면 예전처럼 추론마다 barrier가 있다. 출력은 같다.

- multi4 g2b Resnet50Tv: 80.6 → 81.6 fps.
- VGG16: 608 → 652 fps.

**리뷰.**
- (중) 같은 `multi_threads_main.cpp`가 15벌 있다(`vta/bundles/*`, `vta/multievta_bundles/*`). 이번에도 같은 수정을 15번 했다. 한 벌을 고치고 다른 벌을 빠뜨리면 모델마다 측정 방식이 달라진다. 한 파일을 두고 `#include`하거나 `gen_multi4_bundles.sh`가 복사하게 바꾸기를 권한다.

## 7. 배치 / 클럭 스크립트 (`ebac33b`, `ab7866f`)

| 파일 | 하는 일 | 결과 |
|---|---|---|
| `X/scripts/impl_var.tcl` | opt dcp를 다른 placer directive로 다시 배치 / 배선 | single `_rqa`:<br>다섯 directive 모두 배선 못 함 |
| `X/scripts/incr_impl.tcl` | 맞춘 dcp에서 incremental 배치 | cell 79.84 % 일치,<br>Vivado 2020.1 하한 80 % 미달 |
| `X/scripts/place_copy.tcl`,<br>`place_copy_match.py` | 같은 이름 · 형의 cell을 예전 자리에 두고 나머지 배치 | slice 하나에서 계속 실패,<br>Vivado가 죽음 |
| `M/scripts/y219route/flow/retarget.tcl` | 배선된 multi4의 MMCM을 바꾸고 2clka max delay를 다시 걸고 post-route phys_opt | 360 / 495 → 350 / 525,<br>Resnet50Tv 4 복사본 86.2 → 89.2 fps |

`retarget.tcl` 주석은 "GEMM ≥ 9/7 EVTA"(gemm_2clka 왕복)를 요구한다.

**리뷰.**
- (중) `retarget.tcl`이 위 조건을 검사하지 않는다. 틀린 인자를 주면 bitstream은 나오지만 보드에서 응답 ring이 틀린다. MMCM 값을 넣은 뒤 `tf * 9 > ts * 7`이면 멈추게 한 줄을 넣기를 권한다.
- (하) `incr_impl.tcl`은 2020.1에서 하한 때문에 쓸 수 없었다. 실패 기록으로 남긴 것이다. 주석에 그렇게 적혀 있다.

## 8. conv0 + pool에 K2 / O2, conv0 tile 28 × 28 (안 함: 항목 1, 1+)

**왜.** Resnet conv0 + max pool(`convolution_wo_tr_pool`)은 `o2ok` / `k2` 조건의 `!pool` 때문에 32 × 32 GEMM의 1/4로 돌았다. 2b + rq_acc에서 Resnet50Tv conv0가 17.21 ms 중 2.27 ms였다.

### 8.1 vtalib (`B:1837`, `B:667`, `B:2752`)

```cpp
static const bool poolPairEnv = !getenv("EVTA_POOL_PAIR") || atoi(getenv("EVTA_POOL_PAIR")) != 0;
const bool o2ok = dw2 || (evtaO2() && !dw && (!pool || poolPairEnv) && ...);
...
const bool k2 = evtaK2() && !dw && (!pool || poolPairEnv) && cBlocks >= 2 && ...;
...
// the pooled areas' STORE: kernel f in half f / nP, slot f % nP
VTAStoreBuffer2D(vtaCmdH, o2 ? pooled + (fIdx / nP) * ACC_MEM_ENTRY + (fIdx % nP) * P : pooled + fIdx * P, ...);
```

- pool 패스(`alu_poolmax2`)에 `hs_`를 붙였다. `o2m`이면 두 반쪽을 한 명령으로 돈다. pool 블록의 `nF`는 반쪽의 kernel 수 `nFh`다.
- pool 패스는 inp를 읽지 않는다. 그래서 K2(입력 블록 쌍)와 함께 써도 된다.

### 8.2 tile 28 × 28 (`VTASchedules.h:68`, `VTASave.cpp:1722`, `B:5856`)

conv0 schedule을 `1, 8, 28`에서 `1, 28, 28`로 바꿨다. multi4 목록은 8 × 28 그대로다. 두 곳의 검사가 너무 엄했다.

- 컴파일러 `getConv0Pack`은 모든 입력 block의 tile 합이 1024 이하여야 했다. vtalib는 block을 하나씩 LOAD한다(K2면 쌍을 같은 entry의 두 반쪽에). 그래서 한 block의 tile(pool halo 포함)이 inp에 맞으면 된다.
  ```cpp
  return outH % th == 0 && outW % tw == 0 &&
         ((th + p->KH2 - 1) * tw * (p->KH2 == 1 ? 1 : p->CO / 16) <= 1024 || (th + p->KH2) * (tw + 1) <= 1024);
  ```
- vtalib `convolution_wo_tr_pool`은 tile만으로 nF를 정한 뒤 bias / pooled 자리까지 넣어 검사했다. 그래서 큰 tile이 작은 nF로는 맞는데도 떨어졌다. 지금은 slot 하나(`per = halo tile + bias 1 + pooled`)로 nF를 정한다.

**확인.**
- `k2_conv_test` PoolShape 100 ~ 104 PASS: conv0 pack 115 × 112 × 48 → 64 4 × 1, tile 8 × 28, vt 1 / 2; 30 × 30 48 → 48; 2 × 2 pool 둘.
- 보드 `EVTA_RES_CHECK`: conv0 + pool 0 / 200,704 differ. 7 모델 dump가 같았다.
- Resnet50Tv(정상 상태 처리량): 17.21 → 16.29 ms(conv0 GEMM step 760k → 271k), tile 28 × 28로 15.95 → 15.83 ms.

**리뷰.**
- (중) Resnet18 / 50 / 50Tv bundle을 다시 만들었다. 이 bundle은 `vta/vtalib`(systolic 아닌 판) 실행 파일에도 쓰인다. 그쪽 `convolution_wo_tr_pool`(`vta/vtalib/lib/Bundle/VTABundle.cpp:3841`)은 예전 검사 그대로다. 28 × 28에서는 nF 2로 2,076 > 2,048이 되어 `!fits`이고, conv + `maxpool_evta` 두 call로 간다. 결과는 같고 느려진다. 재지는 않았다. 그 판을 다시 쓸 일이 있으면 같은 고침을 옮긴다.
- (하) 홀수 nF(반쪽 kernel 수가 다름)에 pool이 붙은 경우는 tb 100 ~ 104에 없다. Resnet conv0는 64 / 16 = 4 block이라 짝수다.

## 9. residual add를 O2 한 step으로 (안 함: 항목 3)

**왜.** O2에서 residual GEMM(identity weight × residual tile)은 반쪽마다 따로 돌았다. 한 반쪽에 GEMM step 하나씩이라 32 × 32 GEMM의 절반만 썼다.

### 9.1 방법 (`B:949`, `B:2114`, `B:2120`)

kernel f의 residual tile을 inp entry `(f % nP) × KS`에 둔다. f ≥ nP면 같은 entry의 위 반쪽(K2 256-bit의 hi)이다. 그러면 O2 step 하나(kp, 입력 쌍)가 두 반쪽을 함께 더한다.

```cpp
int gemm_res_o2(void *param, VTACommandHandle cmdh) {
  ...
  VTAUopPushO2(cmdh, p->acc_, p->inp_, p->wgt_, p->wgt_ - 1, 1);
```

| acc 반쪽 | wgt (lo 입력) | wgt2 (hi 입력) | 결과 |
|---|---|---|---|
| 아래 | `RES_WGT_ENTRY` 1023 = I | 1022 = 0 | I × lo |
| 위 | 1023 + 1024 = 0 | 1022 + 1024 = I | I × hi |

- `idLoad()`가 identity와 zero를 네 자리에 LOAD한다. zero는 identity 버퍼 끝에 새로 둔 entry `RES_ZERO_WGT`다.
- 조건(`pairRes`):
  - `o2m`이어야 한다.
  - `_k2` bitstream이어야 한다.
  - add만 있고 madd는 없어야 한다.
  - thread weight가 1022 아래에서 끝나야 한다(`lastWgt + wFp <= RES_WGT_ENTRY - 1`).
- `EVTA_RES_PAIR=0`이면 예전처럼 한다.

**확인.** Resnet50Tv 16.29 → 16.06 ms(GEMM step 4.84M → 4.66M). 7 모델 dump가 같았다.

**리뷰.**
- (하) `pushResGemm`이 짝 GEMM의 uop 캐시를 나누려고 `ctx.hs_ = HalfSpec{3, 0, 0, 0}`을 쓴다. n 3이라는 뜻 없는 값이다. 누가 `gemm_res`에서 `hs_.n`만큼 돌리면 uop가 세 번 들어간다. `ResGemmContext`에 `bool pair`를 두고 `operator==`에 넣기를 권한다.

## 10. 마지막 run을 기다리지 않고 돌아옴 (안 함: 항목 5)

**왜.** EVTA call은 replay의 마지막 segment가 끝날 때까지 기다렸다가 돌아왔다. 그동안 CPU가 놀았다. 다음 call의 CPU 일(입력 복사, transpose, CPU op)을 그 run과 겹치려고 한다.

### 10.1 코드 (`cmd_queue.h:995`, `:1010`, `:1058`, `:1075`, `:1094`)

```cpp
const bool async = AsyncOn() && !seg_hook_;   // no input stream (its hook runs between segments)
for (size_t s = 0; s < r.segs.size(); s++) {
  WaitPending();
  ...
  if (async && s + 1 == r.segs.size()) {
    pending_ = true; pend_seg_ = &g; pend_bufs_.assign(a, a + nbufs);
    ...PendingQueues().push_back(this)...
    break;                                  // started, not waited for
  }
  int timeout = VTADeviceRunWait(device_, 1u << 31);
```

기다리는 곳:

| 곳 | 기다리는 것 |
|---|---|
| 다음 replay의 각 segment 시작 | 이 queue |
| `Synchronize`, `Shutdown` | 이 queue |
| replay variant를 만들거나 instruction을 고칠 때(`!pick`),<br>`WgtClip` 전 | 이 queue |
| `VTABufferAlloc` pool 경로(`api.cc:66`) | 이 thread에서 그 버퍼 주소를 쓰는 run |
| `VTABufferFree`, `VTABufferCopy`, `VTABufferInvalidate`<br>(`api.cc:96`, `:108`, `:158`) | 이 thread의 모든 run |

- `AsyncOn()`이 켜지는 조건:
  - `EVTA_ASYNC`가 없다.
  - bitstream 이름에 `evta_` / `multi`가 없다(single EVTA).
  - `ReplayLogLevel() < 2`이고 `CallTimeOn()`이 아니다.
- multi4에서는 끈다. 켜면 다음 call의 CPU 일이 네 복사본의 run과 DDR / L2를 다퉈 느려졌다(89.3 → 87.8 fps).
- 걸린(hang) run은 `WaitPending`이 instruction을 `/tmp/evta_hang_*.insn`에 쓰고 `_exit(5)`한다. 동기 경로와 같다.

**확인.** 7 모델 dump가 같았다. Resnet50Tv 16.06 → 15.95 ms, MobileNetV2Tf 6.18 → 6.06 ms.

**리뷰.**
- (중) 지키는 규칙은 "CPU가 run의 버퍼에 손대려면 위 API 중 하나를 먼저 부른다"다. 코드가 강제하지는 않는다.
  - `VTABufferFlush`는 기다리지 않는다. CPU가 pending run이 읽거나 쓰는 버퍼에 쓰고 Flush만 하면 겹친다.
  - 지금 bundle에서는 그런 버퍼가 call 사이에 free / alloc을 거친다(free가 모두 기다림). dump가 같은 것도 그래서다.
  - `VTABufferFlush`에도 `WaitPendingFor(phy, size)`를 넣으면 버퍼 범위만 보므로 값싸게 막을 수 있다.
- (중) `PendingQueues()`는 thread_local이다. 다른 thread(OpenMP worker, 다른 복사본)가 free / copy하는 버퍼는 보지 못한다.
  - 지금은 bundle의 VTA API를 main thread만 부른다. OMP worker는 main이 Invalidate한 뒤에 읽는다.
  - multi4에서는 꺼져 있다.
  - 그래도 `-t 4`로 single을 재면 이 가정에 기댄다.
- (하) `cmd_queue.h:282` `WriteBarrier`는 `DataBuffer::InvalidateCache`를 직접 부른다. 그래서 기다리지 않는다. replay 경로에서는 쓰지 않는다.
- (하) `_timed`(call 시간), `EVTA_REPLAY_LOG=2` 빌드에서는 꺼진다. 그 측정은 동기 실행의 시간이다. 문서 표의 async 이득은 `_pcsysO` 처리량이다.

## 11. GRQA: GEMM requantize 값을 acc에도 (안 함: 항목 2)

**왜.** §5 rq_acc 뒤에도 residual conv는 GEMM이 끝난 뒤 acc에서 ALU SHR 한 패스를 돈다. 1 × 1 conv의 마지막 입력 block GEMM이 requantize 값을 acc에 바로 쓰면 그 패스가 없어진다.

### 11.1 RTL (`X/rtl/sa_rmw.v:39`, `:99`, `:121`, `:215`)

```verilog
wire ra4 = GRQA != 0 && q4[0] && q4[2:1] == 2'd3;          // rq en, round 3 (unused before)
...
wire wl = GRQA != 0 && vo && (OREG ? ra9 : ra7);          // the row's out write (S9 / S7)
assign acc_wr_en   = wl || (v4 && !ra4);
assign acc_wr_addr = wl ? (OREG ? d9 : d7) : d4;
assign acc_wr_data = wl ? o32 : z4 ? {32*N{1'b0}} : s4;   // o32: the out bytes sign-extended
`ifndef SYNTHESIS
always @(posedge clk) if (wl && v4 && !ra4) $display("ERR sa_rmw: GRQA acc write ...");
`endif
```

- rq round 3을 "반올림 없음"으로 바꿨다. GRQA 빌드에서만 그렇고, GRQA가 아니면 예전처럼 1과 같다.
- 참조 모델 `alu_ext_ref.h:48`과 시뮬레이터 `sim_driver.cc:491`도 같게 고쳤다.
- 그런 row는 S4에서 acc에 쓰지 않는다. out을 쓸 때(S9) requantize 값을 acc에 쓴다. acc 쓰기 포트는 하나 그대로다.

### 11.2 vtalib (`B:1056`, `B:1977`, `B:2256`, `B:2479`)

```cpp
const bool gRqa = rqOn && evtaGemmRqAcc() && res && res->accConv && !pool && !dw && KH == 1 && KW == 1 &&
                  (!bias || evtaBiasReset());
...
const bool rqaNow = gRqa && (pr ? channelIdx + 1 : channelIdx) == cBlocks - 1;   // the last input block (pair)
if (rqaNow) VTARequant(vtaCmdH, 1, 3, shift, lo0, hi0);
... the GEMMs ...
if (rqaNow) VTARequant(vtaCmdH, 0, 0, 0, 0, 0);
...
if (gRqa) {   // epilogue: no requantize pass, one ALU ADD 0 on one entry as the barrier
  if (threadIdx == 0 && half == 0) pushAlu(..., outputSramBaseAddr, outputSramBaseAddr, 1, RES_ALU_ADD, 1, 0);
}
```

RTL이 맞으려면 두 규칙이 필요하다. 둘 다 vtalib가 지킨다.
1. **한 GRQA 명령 안에서 dst마다 한 번만 쓴다.** 그래서 forwarding이 필요 없다. 1 × 1 conv의 마지막 입력 block GEMM은 acc entry마다 한 번 쓴다.
2. **그 명령 뒤 acc를 다시 읽기 전에 늦은 쓰기가 끝나 있다.** HLS compute는 ALU 명령 전에 모든 GEMM의 done을 기다린다. done은 `wl`과 같은 cycle이다. 그래서 ALU ADD 0 하나가 벽이 된다. 그 뒤로 residual GEMM, 다음 그룹의 reset이 온다.

bias는 bias reset으로 acc에 처음부터 있어야 한다. ALU ADD로 나중에 더하면 requantize보다 늦다. 그래서 조건에 `!bias || evtaBiasReset()`이 있다.

**확인.**
- tb `tb_gemm_sa_o2 +rqa`: 모델은 rq 명령마다 dst가 겹치지 않게 만들고, 명령 뒤 busy가 내려갈 때까지 기다린다. 2026-12-11 오늘 seed 1 ~ 4를 PK 0 / 1로 다시 돌렸다(NI 30, DWP 20, RQA 40). 모두 PASS, acc_wrong 0, `ERR` 줄 없음.
  - 02:02의 seed 1 FAIL(acc_wrong 115)은 tb를 고치기 전 로그다.
- 시뮬레이터 vtalib: round 3 acc 쓰기.
- 보드 gs1(GRQA + STHP1, 386.8 / 556.2 MHz): 7 모델 dump가 `_rqa`와 같았다. `EVTA_GEMM_RQA=0`으로도 같았다.

Resnet50Tv 1장 ms(정상 상태 처리량):

| 구성 | Resnet50Tv | Resnet18 |
|---|---|---|
| `_rqa` 398 / 572 | 15.84 | 6.45 |
| gs1 386.8 / 556.2,<br>`EVTA_GEMM_RQA=0` | 16.05 | 6.58 |
| gs1 386.8 / 556.2 | 15.59 | 6.58 |

GRQA만의 이득은 같은 판 on / off로 0.47 ms다. 클럭이 3 % 낮아 Resnet18은 느려졌다.

**리뷰.**
- (상 → 중) 위 두 규칙은 RTL이 검사하지 않는다. 시뮬레이션 `$display`만 있다.
  - 규칙을 어긴 프로그램은 조용히 acc를 틀리게 만든다. 1이 깨지면 forwarding된 옛 값이, 2가 깨지면 늦은 쓰기에 덮인 값이 남는다.
  - 지금 이 명령을 만드는 곳은 `conv_kernel`의 `gRqa` 한 곳이다. 조건도 1 × 1 / 마지막 block으로 좁다. 그래서 "중"으로 둔다.
  - 권하는 것:
    - (a) `EVTA_REPLAY_DUMP`에서 round 3 GEMM의 dst 중복과 뒤따르는 ALU 유무를 보는 검사 스크립트(`tests/hazard_dump.py` 옆)
    - (b) RTL에 충돌 횟수 counter(PROFILE 빌드)
- (하) rq round 3의 뜻이 bitstream마다 다르다. GRQA판은 "반올림 없음 + acc", 아닌 판은 1과 같다. 지금 vtalib는 round 3을 `rqaNow`에서만 쓴다. GRQA가 아닌 판에서는 `evtaGemmRqAcc()`가 꺼져 있어 내지 않는다. `EVTA_GEMM_RQA=1`을 GRQA 아닌 판에 주면 결과가 틀린다. 주석에 적혀 있다.

## 12. store를 HP1으로, inp LOAD를 두 HP 포트로 (안 함: 항목 4)

**왜.** single bitstream에서는 fetch, load, compute, store가 모두 HP0(DDR port 3)를 쓴다. LOAD2P는 wgt의 둘째 포트를 HP3(DDR port 5)로 냈다. 숨지 못한 전송 4.47 ms(inp 1.89, wgt 1.21, STORE 1.48)를 줄이려고 한다.

### 12.1 STHP1 (`X/Makefile:214`, `X/scripts/vivado.tcl:74`, `:277`, `:839`)

- RTL store의 master를 새 `axi_smc2`에 이어 `S_AXI_HP1_FPD`(PS 이름 `S_AXI_GP3`, 128 bit)로 보낸다.
- `axi_smc0`는 SI 4개로 줄인다.
- HP1의 주소 구역은 `SAXIGP3/HP1_DDR_LOW` 하나다.
- `DMA=2`가 필요하다. Makefile이 검사한다.
- HP1은 HP2와 DDR port 4를 나눈다. single은 HP2를 쓰지 않는다.

### 12.2 INP2P (`X/rtl/load_dma.v:40`, `:208`, `:243`)

inp LOAD의 burst를 두 포트에 번갈아 낸다. burst 0은 port 0, 1은 port 1이다. writer도 같은 순서로 받는다. `rlast`마다 포트를 바꾸고(`isel`), 명령 시작에서 0으로 돌린다. 내는 쪽 `pt`도 명령 시작에서 0이다(`:180`). 그래서 burst 수가 홀수인 명령 뒤에도 두 쪽 순서가 맞는다.

```verilog
assign rready  = (wst == W_DATA && !(i2w && isel)) || (wst == W_W2 && a0);
assign rready1 = WP2 != 0 && ((wst == W_W2 && a1 && ...) || (wst == W_DATA && i2w && isel));
wire dsel = i2w && isel;   // W_DATA: the beat from port 1
```

inp 쓰기 lane은 하나 그대로다(16 B / cycle). 두 포트의 읽기가 함께 날아가 있을 뿐이다.

**확인.**
- `tb_load_dma2p` IP2: 300 명령 seed 8개 PASS, errors 0.
- gs1(GRQA + STHP1)은 위 §11 표다.
- gsi(+ INP2P): 배선 WNS −0.042 ns, post-route phys_opt 뒤 MMCM을 395.6 / 568.8 MHz로 맞춤. 7 모델 dump가 `_rqa`와 같았다. 1장 ms(`_rqa` → gsi): Resnet50Tv 15.83 → 15.15, Resnet50 16.41 → 15.69, MobileNetV2Tf 6.05 → 5.95, Resnet18 / VGG16 / DeiT 같음. single `SYS_BIN`이 되었다.

**리뷰.**
- (하) STHP1이면 store가 HP0의 fetch / load와 같은 port를 다투지 않는다. 대신 HP1과 HP2가 같은 DDR port 4다. multi4로 옮기려면 그 배치를 다시 봐야 한다. multi4는 HP1 / HP2가 EVTA 1 / 2다.

## 13. 시험

| 시험 | 무엇 | 결과 |
|---|---|---|
| `X/rtl/tb/run_gemm_sa_o2.sh`<br>PK 0 / 1, `DWP`, `RQA` | gemm_sa K2 / O2 / 2b,<br>DW2, GRQA를 모델과 비교 | seed 1 ~ 4 × PK 0 / 1 PASS<br>(2026-12-11 다시 돌림) |
| `X/rtl/tb/run_load_dma2p.sh`<br>WCLIP, IP2 | load_dma 두 포트, weight clip,<br>inp 두 포트 | seed 8개 PASS |
| `X/sim/run_csim.sh RQACC=1` | HLS ALU rq_acc를 참조 모델과 | 60 프로그램 PASS |
| `L/tests/run_o2_test.sh` | O2 / K2 conv, PoolShape 100 ~ 104 | PASS(경고 줄은 `grep -v`) |
| `L/tests/run_epi_test.sh` | epilogue 396 경우 | 0 differ |
| 보드 `EVTA_RES_CHECK=1` | conv0 + pool을 CPU와 비교 | 0 / 200,704 |
| 보드 conv dump | 7 모델 전 단계 | 단계마다 같음 |

## 14. 위험 모음

| 무게 | § | 내용 | 권하는 것 |
|---|---|---|---|
| 중 | 11 | GRQA의 두 규칙(dst 한 번, 뒤에 ALU)이 소프트웨어에만 있다 | replay dump 검사 스크립트,<br>PROFILE counter |
| 중 | 10 | async가 Flush / 다른 thread를 보지 않는다 | `VTABufferFlush`에 `WaitPendingFor` |
| 중 | 8 | 다시 만든 Resnet bundle이 `vta/vtalib`에서는 conv0 + pool 대신 두 call(결과 같음, 느림) | 같은 nF 고침을 옮기거나 그 판은 schedule을 따로 |
| 중 | 6 | `multi_threads_main.cpp` 15벌 | 한 파일로 |
| 중 | 7 | `retarget.tcl`이 GEMM ≥ 9/7 EVTA를 검사하지 않는다 | 한 줄 검사 |
| 중 | 2 | `gHalf` 켜고 끄기가 손으로 짝 | RAII guard |
| 하 | 5, 11 | `static int on = -1` 늦은 초기화 | `static const` lambda |
| 하 | 9 | `HalfSpec{3}`을 캐시 구별에 씀 | `ResGemmContext.pair` |
| 하 | 1 | `WgtClippedBufs` lock 없음,<br>`clip8` aliasing,<br>밀린 주석 | – |
