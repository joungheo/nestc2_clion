# 자원 줄이기 코드 리뷰: weight 버퍼 절반, 얇은 연결, RTL compute, RTL fetch, 배치 스크립트

<style>table { border-collapse: collapse; } th, td { border: 1px solid #888; padding: 3px 6px; }</style>

[evta_overlap_code_review.md](evta_overlap_code_review.md)가 `_sp`와 vtalib 겹치기까지 다뤘다. 이 문서는 그 뒤 single EVTA의 자원을 DPU B4096 아래로 줄인 코드를 다룬다.
- commit 5개(`7f3ff25` ~ `d9efc66`)와, 그 뒤 작업 트리에 더한 스크립트 넷(§8)
- 다루지 않는 것: store를 load의 두 HP 포트로 보낸 `STALT`(`_st03j`, `dd68f77`, `dc9159a`). 리뷰 문서가 아직 없다

single EVTA는 `_st03j`(LUT 69,694, BRAM36 303, DSP 605)에서 시작했다. 이 기간에 **LUT 47,731, BRAM36 225.5, DSP 593**이 됐다(DPU B4096 53,540 / 257 / 562). 클럭은 그대로 403.07 / 579.4 MHz이고, Resnet50Tv는 9.88 → 9.97 ms(DPU S의 127 → 125 %)다. 판마다의 자원과 속도, 만드는 명령은 [evta_resource_shrink.md](evta_resource_shrink.md) §6 – 11에 있다.

기능마다 다음을 적는다.
- 무엇을 왜 넣었나
- 어느 파일, 어느 모듈인가
- 핵심 코드
- 어떻게 맞는지 확인했나(다시 돌리는 명령 포함)
- 리뷰에서 본 위험

**읽는 법.**
- 코드 위치는 `파일:줄`이다. commit `d9efc66`의 줄 번호다.
- 줄임말:
  - `X/` = `vta-hw-zcu102-systolic/hardware/xilinx/`
  - `L/` = `vtalib-zcu102-systolic/`
  - `B` = `L/lib/Bundle/VTABundle.cpp`
- 용어:
  - **lane** = ALU가 한 entry(32 bit × 16)를 처리할 때의 32 bit 한 칸. 16 lane이 나란히 돈다.
  - **slot** = ALU가 acc 메모리를 한 번 읽는 clock 한 칸. 즉시값 step은 slot 하나, 두 entry를 읽는 step은 둘이다.
  - **다리** = `gemm_2clka` 안의 요청 / 응답 ring. EVTA 클럭의 compute가 GEMM 클럭의 acc / out BRAM을 읽고 쓰는 길이다.
  - **burst** = AXI에서 주소 한 번에 이어 보내는 beat(한 번에 오가는 data 한 덩이) 묶음.
- 우리가 고친 곳에는 `//#### JO added / changed (<날짜>)` 표식이 있다.
- 리뷰 의견의 무게:
  - **상**: 틀린 결과가 날 수 있다.
  - **중**: 지금은 맞지만 규칙이 코드 밖(주석, 이름)에만 있다.
  - **하**: 정리할 것.

## 0. 한눈에

**구성.** ZCU102, EVTA 1개, 32 × 32 GEMM, 클럭 EVTA 403.07 / GEMM 579.4 MHz(모든 줄 같음), 1코어, uint8 입력.

| 기능 | commit | 바꾼 곳 | LUT | BRAM36 | DSP | Resnet50Tv<br>(ms) | 위험 |
|---|---|---|---|---|---|---|---|
| (시작) `_st03j` | `dc9159a` | – | 69,694 | 303 | 605 | 9.88 | – |
| weight 버퍼 절반<br>`WCUT=1`, `_wc512` (§1) | `7f3ff25` | RTL wrapper, vtalib,<br>시뮬레이터, run_prof | 69,535 | 239 | 605 | 10.08 | 중 2, 하 1 |
| 얇은 연결 + 읽기 FIFO<br>`THINC=2`, `_tcf` (§2) | `c53ed79` | RTL `axi_thin.v`,<br>`load_dma.v`, vivado.tcl | 59,354 | 243 | 605 | 10.05 | 중 2, 하 2 |
| RTL ALU lane (§3),<br>RTL compute (§4 – 5)<br>`CRTL=1`, `_cr` | `04e6671`,<br>`037bdbf` | RTL `compute_rtl.v`,<br>`alu_lane.v`, vivado.tcl | 48,473 | 229.5 | 593 | 10.08<br>(398 MHz 판) | 중 3, 하 3 |
| RTL fetch<br>`FRTL=1`, `_fr` (§6 – 7) | `d9efc66` | RTL `fetch_rtl.v`,<br>vivado.tcl, Makefile | 47,731 | 225.5 | 593 | 9.97 | 중 1, 하 3 |
| 배치 / 분석 / 보드 비교<br>스크립트 (§8) | 작업 트리 | Vivado tcl, sh | – | – | – | – | 중 1, 하 2 |

- ms는 uint8 입력, 30회 처리량이다. `_cr` 줄만 398.1 / 572.3 MHz 판의 값이다(403 MHz로는 `_fr`와 같이 닫혔다). `_fr` 줄의 자원은 지금 쓰는 `EarlyBlockPlacement` 배치의 값이다.
- 다시 재기(보드, `vtabundles_xcmpl`): `sudo sh -c "env BIN=<그 판의 .bin> hw/script/run_prof.sh -s _pcsys -n 30 Resnet50TvTest"; grep THROUGHPUT hw/Resnet50TvTest/pcsys.log | tail -1`. 판 이름은 [evta_hw_versions.md](evta_hw_versions.md)에 있다.
- 모든 단계에서 EVTA conv 출력이 byte 단위로 같았다(15개 모델의 `EVTA_DUMP_CONV` 파일 전체 md5). 정확도는 `_st03j`의 값 그대로다(Resnet50Tv 76.15 → 75.29 %).
- `_wc512`만 속도가 바뀐다(큰 1 × 1 conv의 weight를 더 자주 싣는다). 나머지는 하드웨어만 바뀌고 실행 파일은 `_wc512`의 것 그대로다.

## 1. weight 버퍼를 반으로 (`WCUT=1`, `_wc512`, `7f3ff25`)

**왜.** weight 버퍼가 BRAM36 128개로 전체(303개)의 42 %였다. 반으로 하면 DPU B4096(257개) 아래가 된다. `EVTA_WGT_CAP=512`로 미리 재 보니 Resnet50Tv가 2 % 느려지는 값이었다.

**어떻게.** 명령 형식(ISA)과 주소 폭은 그대로 두고, wrapper가 entry 주소의 bit 9를 뺀다. 한 half(1,024 entry)의 entry `e`는 BRAM의 word `e % 512`가 된다.

`X/rtl/load_dma2p_bd.v:275` (bank 16개에 같은 줄), `X/rtl/gemm_2clk_bd.v:458`:

```verilog
wire [15:0] bx0 = BANK_REG ? r_wa0 : ba0; wire [15:0] by0 = WCUT ? {6'd0, bx0[10], bx0[8:0]} : bx0;
assign mem_wgt0_addr = {{(28-WW){1'b0}}, WCUT ? {1'b0, wga0[WW-1], wga0[WW-3:0]} : wga0, 4'd0};
```

vtalib은 bitstream 이름에서 크기를 읽는다. `B:653` `evtaWgtCap()`:

```cpp
const char *q = fgets(name, sizeof(name), f) ? strstr(name, "_wc") : nullptr;   // /tmp/evta_bitstream
if (q && atoi(q + 3) >= 64 && atoi(q + 3) <= 1024) hw = atoi(q + 3);
const int v = e && *e ? std::min(atoi(e), hw) : hw;                             // EVTA_WGT_CAP은 더 줄일 때만
```

- conv(`B:1899`), depthwise / pool / elemadd의 identity weight(`B:3347`, `3757`, `4153`), fc(`B:7041`)가 이 값을 쓴다.
- identity entry 1023 / 1022는 word 511 / 510이 된다. 자리 검사가 이 값을 전제한다.

**검증.**
- 시뮬레이터의 weight 메모리가 word마다 "어느 entry가 썼나"를 기억한다(`L/lib/simulator/sim_driver.cc:158` `SetCut`). 다른 entry가 덮은 word를 읽으면 `EVTA_SIM_WGT_CUT conflict`를 낸다.
- 보드: 15개 모델 dump가 자르지 않은 판에서 `EVTA_WGT_CAP=512`로 돌린 것과 같다.

```bash
vtalib-zcu102-systolic/tests/run_wcut_sim.sh        # PC: 전체 / 자른 메모리의 conv dump 비교, conflict 0이어야 함
```

**리뷰.**
- **중: 이름이 설정이다.** 크기를 bitstream 파일 이름의 `_wc<N>`에서 읽는다. 파일 이름을 바꾸거나 `/tmp/evta_bitstream`을 손으로 쓰면 1,024로 돌아가 틀린 결과가 오류 없이 나온다. 하드웨어에 크기를 읽는 레지스터가 없다.
- **중: 옛 vtalib으로 만든 실행 파일.** `_wc` 판에서 1,024 entry를 다 써서 틀린다. `run_prof.sh:205`가 실행 파일 안의 문자열(`EVTA_WGT_CUT_LOG`)을 찾아 막는다. `run_all.sh`나 실행 파일을 직접 돌리면 이 검사를 지나지 않는다.
- **하:** bank 16개의 같은 줄이 `load_dma_bd.v`와 `load_dma2p_bd.v`에 16번씩 펼쳐져 있다(generate로 묶을 수 있다).

## 2. SmartConnect 대신 얇은 연결 (`THINC=1|2`, `_tc` / `_tcf`, `c53ed79`)

**왜.** HP 포트 앞의 SmartConnect 둘이 11,476 LUT였다. 입력마다 주소 / ID 처리와 쓰기 경로가 있는데, 쓰는 master는 store 하나다.

**어떻게.** `X/rtl/axi_thin.v`(179줄, 271 LUT)가 읽기 master 넷을 읽기 채널 하나로 합친다.

| master | 폭 (bit) | 하는 변환 |
|---|---|---|
| f: fetch의 명령 | 256 | 128 bit beat 둘을 붙여 한 beat로 (`flo`, `fh`) |
| u: compute의 uop | 64 | 128 bit beat의 반쪽씩 (`uh`, `h_o` / `h_e`) |
| c: compute의 acc / bias | 128 | 그대로 |
| d: store와 load의 읽기 | 128 | 그대로. 쓰기 채널도 이 master의 것을 통과 |

- **순서로 주인을 안다.** 모든 burst를 ID 하나로 내므로 data가 주소 순서대로 돌아온다. 낸 순서를 64칸 ring에 적어 두고 머리의 주인에게 beat를 준다(`axi_thin.v:44`, `66 – 68`).

```verilog
if (grant) begin m_araddr <= h_addr[pick]; m_arlen <= h_len[pick]; ring[wp[5:0]] <= {h_e, h_o, pick}; end
wire pop = take && s_last;
wire hload = (!hv || pop) && (wp != rp);
```

- **클럭 건너기는 밖에 있다.** `axi_clock_converter` 둘(`vivado.tcl`). `THINC=2`는 EVTA 클럭 쪽에 포트마다 512 beat 읽기 FIFO(`axi_data_fifo`)를 둔다(`vivado.tcl:980`). 입력 LOAD가 두 포트를 번갈아 읽을 때 쉬는 포트의 data가 미리 쌓여야 겹친다. FIFO 없는 `_tc`는 Resnet50Tv가 1.7 % 느렸다.
- **`load_dma.v`의 비교에서 덧셈 빼기**(`load_dma.v:229`): 줄 끝 / 명령 끝 비교가 `w_x + 1 == w_width`였다. `w_x1 = w_x + 1`을 레지스터로 따로 세어 비교만 남겼다. `_tcf`의 첫 배치가 −0.009 ns였던 경로다.

**검증.**

```bash
vta-hw-zcu102-systolic/hardware/xilinx/rtl/tb/run_axi_thin.sh 1 2 3 4      # N=2000 burst, BP=30 % 멈춤
vta-hw-zcu102-systolic/hardware/xilinx/rtl/tb/run_load_dma2p.sh           # w_x1을 고친 load
```

- 시험대의 메모리 값은 주소의 함수다. master가 받은 beat마다 자기가 청한 주소의 값인지 본다.
- 보드: 일곱 모델 dump가 `_wc512`와 같고 시간이 0.2 % 안이다.

**리뷰.**
- **중: 받을 수 없는 burst를 청하면 모두가 선다.** 읽기 채널이 하나라 머리의 주인이 `rready`를 내리면 뒤의 master들이 기다린다. "청한 data는 바로 받는다"는 규칙은 주석에만 있다. HLS fetch가 이 규칙을 어겼고(queue가 차면 data를 세워 둠) §6의 RTL fetch가 고쳤다. compute(`u_rready`는 uop LOAD 중에만 1)와 store / load는 청할 때 받을 준비가 돼 있다.
- **중: burst 모양의 전제.** 16 beat 이하, 폭에 맞춘 주소, 4 KB 경계를 넘지 않는 burst만 맞게 바꾼다(`h_len[F] <= {f_arlen[6:0], 1'b1}`: fetch burst가 128 beat를 넘으면 잘린다). 검사하는 assertion이 없다.
- **하:** `RRESP` / `BRESP`를 보지 않는다(SmartConnect 때도 EVTA 블록은 보지 않았다).
- **하:** `room <= cnt < 60`이 한 clock 늦다. ring 64칸에 여유 4칸이고 grant가 두 clock에 한 번이라 넘치지 않는다. 숫자 사이의 관계가 주석에 없다.

## 3. RTL ALU의 lane (`alu_lane.v`, `04e6671`, `037bdbf`)

**왜.** HLS compute 20,142 LUT의 88 %가 16 lane ALU 경로 두 벌이었다(HLS는 즉시값 loop와 vector loop에 한 벌씩 만든다). 한 벌이면 된다.

**무엇.** `X/rtl/alu_lane.v`(114줄). lane 하나가 5단(MUL은 7단)이다.

| 단 | 하는 일 | 줄 |
|---|---|---|
| 0 | 명령 필드를 lane 안에서 register (`dont_touch`) | 32 – 42 |
| 1 | 입력 `x`(dst entry), `y`(src entry 또는 즉시값) | 46 |
| 2 | MIN / MAX / ADD / SHR. 곱은 DSP 3단으로 따로 | 50 – 66 |
| 3 | 곱 합류, 반올림 값 더하기 | 68 – 77 |
| 4 | requantize shift | 79 – 82 |
| 5 | clip, `rq_acc`이면 acc에도 int8 | 84 – 90 |

핵심 코드(`alu_lane.v:73 – 77`, 반올림을 carry로):

```verilog
wire cin = rnd_on && !(rnd2 && r3i[31]);                 // half = hm1 + 1 − (round mode 2이고 음수)
always @(posedge clk) begin r3 <= r3i; t3 <= r3i + hm1 + {31'd0, cin}; ... end
```

- `hm1 = 2^(shift−1) − 1`은 명령 필드와 함께 미리 register한다(`alu_lane.v:41`). 처음 판은 3단에서 `1 << (rq_shift − 1)`을 만들었다.
- **lane마다 제어 레지스터.** 명령 레지스터 하나가 16 lane으로 퍼지는 경로가 첫 배치에서 −0.46 ns였다. lane 안에서 한 번 더 잡고 `dont_touch`로 합쳐지지 않게 했다.
- `SHARE=1`이면 SHR과 requantize가 shifter 하나를 같이 쓴다(SHR 명령은 `rq_shift` 0이어야 함). block design은 `SHARE=0`이다(`compute_rtl_bd.v:8`).

**검증.** §4의 임의 명령 시험이 lane을 통째로 본다(MIN / MAX / ADD / SHR / MUL × 즉시값 / vector × 임의의 `rq_*`).

**리뷰.**
- **중: `SHARE`의 기본값이 파일마다 다르다.** `compute_rtl.v:57`은 1, `compute_rtl_bd.v:8`은 0, 시험 스크립트 `run_g2sys.sh`의 `RTLC=1`은 1이다. bitstream에 들어가는 것은 0이므로 시험은 `SHARE=0`을 줘야 만든 것과 같다. **고침:** `compute_rtl.v`와 `run_g2sys.sh`의 기본을 0으로 바꿨다. `SHARE=1`은 주어야만 쓴다.
- **하:** `NOLEFT`(왼쪽 shift를 뺀 lane)는 쓰지 않는다. §9.1의 크기 시험에서 남은 매개변수다.
- **하:** DSP 32개(lane마다 32 × 16 곱에 2개)가 DPU보다 많은 31개의 거의 전부다. MUL 즉시값은 16 bit인데 vtalib이 내는 값의 범위에 맞춰 줄이는 것은 하지 않았다.

## 4. RTL compute (`compute_rtl.v`, `04e6671`, `037bdbf`)

**무엇.** `X/rtl/compute_rtl.v`(403줄)가 HLS `vta.cc compute()`의 single 기본 구성을 같은 핀, 같은 레지스터로 한다. GEMM은 `gemm_2clka`가 하고 compute는 명령을 168 bit 낱말로 넘긴다.

**명령 FSM**(`compute_rtl.v:355 – 400`). 상태 10개다.

```verilog
S_IDLE: if (insn_tvalid && insn_tready) begin ins <= insn_tdata; st <= S_POPL; end
S_POPL: if (!pop_prev || l2g_tvalid) st <= S_POPS;
S_POPS: if (!pop_next || s2g_tvalid) st <= S_WAIT;
S_WAIT: begin
  if (is_gemm) st <= S_GEMM;
  else if (is_ul) begin if (sa_zero || u_ok) begin ... st <= S_ULOAD; end end
  else if (sa_zero && quiet == 2'd3) begin ... end        // acc LOAD, ALU, FINISH: 보낸 GEMM이 다 끝난 뒤
end
```

- **GEMM 세기**(`176 – 195`): 보낸 수 − 끝난 수 = `sa_out`, 쓰는 uop 범위 `sa_ulo` / `sa_uhi`. token이 없고 그 범위 밖인 uop LOAD만 GEMM과 겹친다(`u_ok`). HLS와 같은 규칙이다.
- **uop LOAD**(`207 – 219`): DRAM의 64 bit를 `gemm_2clka`의 uop 메모리에 쓰고, 아래 24 bit를 ALU용 메모리 `umem`(BRAM 5.5개)에 쓴다.
- **acc LOAD**(`222 – 234`, `377 – 391`): pad는 0 entry(lane의 `clr`로 port A에), data는 128 bit beat 넷이 한 entry(port B에 lane 넷씩).
- **AXI 읽기**(`crtl_rd`, `27 – 53`): 16 beat 이하, 4 KB 경계를 넘지 않는 burst로 나눈다.

**ALU: slot과 chain**(`236 – 339`). slot 생성기가 loop 세 겹을 돌며 clock마다 acc 주소 하나를 낸다. 읽은 값이 `LH`(9) clock 뒤에 오고 lane 5단을 지나 쓰인다.

```verilog
reg  [NCH:0] ch_v = 0, ch_s = 0;      // [k]: k clock 전에 읽기를 낸 slot (v: dst, s: src)
wire aw_v = alu_on && (a_mul ? ch_v[LH+LL+1] : ch_v[LH+LL-1]);     // 쓰기 시점
```

**가까운 재사용은 세운다**(`243 – 310`, `037bdbf`). 쓰기가 아직 가는 중인 entry를 읽으려는 slot을 4단에서 세운다.

```verilog
assign hz3[0] = v4 && !s4 && idx4 == idx3;
generate for (gh = 1; gh < 16; gh = gh + 1) begin : HZ
  assign hz3[gh] = ch_v[gh-1] && ch_a[gh-1] == idx3;               // 앞 16 slot의 dst와 주소 비교
end endgenerate
...
if (adv) begin ... m4 <= {NCH{v3}} & hz3; stall4 <= v3 && hz3 != 0; end
else begin m4 <= {m4[NCH-2:0], 1'b0}; stall4 <= m4[NCH-2:0] != 0; end   // 쓰는 slot이 NCH(= LH + 7 = 16)칸 지날 때까지
```

- 처음 판에는 이것이 없어 "16 step 안에 쓴 entry를 다시 읽지 말 것"이 쓰는 쪽의 조건이었다. 지금은 하드웨어가 기다린다. 그런 재사용이 없는 프로그램은 속도가 같다.
- src를 잡는 레지스터의 enable은 lane마다 따로 둔다(`s_ce`, `314 – 319`: 레지스터 하나가 512개의 CE를 몰았다).

**검증.** 시험대 `tb_g2sys.sv`에 HLS compute 대신 RTL을 넣고, 같은 임의 프로그램을 C 모델(`vta.cc`)로 돌려 acc 4,096 entry, out 8,192 entry, token 수를 비교한다.

```bash
cd vta-hw-zcu102-systolic/hardware/xilinx
# ALU + pad + pop, 재사용 거리 제한 없음 (세우기 시험), bitstream과 같은 SHARE=0
RTLC=1 SHARE=0 ASYNC=1 K2=1 O2=1 PK=1 OPG=1 BF=1 ALU=1 PADS=1 POP=1 HZ=0 PAR=1 rtl/tb/run_g2sys.sh 1 2 3 4 5 6
# 재사용 거리 3 (처음 판은 틀렸다)
RTLC=1 SHARE=0 ASYNC=1 K2=1 O2=1 PK=1 OPG=1 BF=1 ALU=1 PADS=1 POP=1 HZ=3 PAR=1 rtl/tb/run_g2sys.sh 1 2 3
# GEMM / LOAD만
RTLC=1 SHARE=0 ASYNC=1 K2=1 O2=1 PK=1 OPG=1 BF=1 rtl/tb/run_g2sys.sh 1 2
```

- 결과: 6 / 6, 3 / 3, 2 / 2 통과([evta_resource_shrink.md](evta_resource_shrink.md) §10.5). 줄마다 `RESULT ... PASS`가 나온다.
- 보드: 15개 모델의 dump가 HLS compute 판과 같다(§8의 `bit_compare.sh`).

**리뷰.**
- **중: 세우는 창 16이 상수다.** `hz3` / `m4`의 폭 16은 `LH = 9`, `LL = 5`에서 MUL의 쓰기가 `ch_v[15]`에 나가는 것에 맞춘 값이다. `LH`는 매개변수(Makefile `ACCLAT`)인데 창은 `NCH`에서 계산하지 않는다. `ACCLAT`를 키우면 창이 모자라 틀린 값을 읽는다. 검사(`initial` 오류)가 없다. **고침:** `hz3` / `m4`의 폭과 비교 수를 `NCH`(`LH + LL + 2`)로 바꿨다. `LH = 9`에서는 같은 회로이고, 시뮬레이션 6개 seed가 PASS다(§9의 첫 명령).
- **중: 실제 모델의 명령으로는 RTL 시뮬레이션을 하지 않았다.** 생성기의 dump 읽기는 LOAD와 GEMM만 안다. ALU는 임의 프로그램과 보드의 15개 모델로만 봤다. DeiT의 확장 ALU(`_alux3`)는 이 compute에 없다(single 기본 구성 한 가지만 한다).
- **하: 파일 머리 주석이 옛 내용이다.** `compute_rtl.v:20 – 22`가 "16 step 규칙"과 "`SHARE=1`"을 전제로 적혀 있었다. 이 리뷰에서 주석을 고쳤다.
- **하:** `umem`의 주소 13 bit를 넘는 uop LOAD(`u_hi > 8192`)는 겹치지 않고 기다렸다가 주소가 돌아간 채로 쓴다. vtalib은 8,192를 넘기지 않는다.
- **하:** `run`은 한 번 켜지면 reset까지 켜져 있다(HLS의 auto-restart와 같다). 0x00을 읽으면 auto-restart bit 7을 켠 값이 나온다.

## 5. RTL compute를 block design에 (`CRTL=1`, `_cr`, `037bdbf`)

**어떻게.** wrapper `X/rtl/compute_rtl_bd.v`(112줄)가 HLS compute의 interface 이름을 그대로 낸다(`s_axi_CONTROL_BUS`, `gemm_queue_V_V`, `acc_mem_V_PORTA` 등). `vivado.tcl`은 cell `compute_0`을 전과 같이 잇는다.

`X/scripts/vivado.tcl:409`:

```tcl
if {$crtl} {
  if {!$thinc || !$opg || !$bfold || !$g2clk} { puts "ERROR: CRTL=1 needs THINC, GEMM=2clka, OPG=1, BFOLD=1"; exit 1 }
  set compute_0 [ create_bd_cell -type module -reference compute_rtl_bd compute_0 ]
} else {
set compute_0 [ create_bd_cell -type ip -vlnv xilinx.com:hls:compute:1.0 compute_0 ]
```

- AXI 읽기 master 둘은 interface가 아니라 핀이다. `axi_thin_0`의 `u_*` / `c_*`에 하나씩 잇는다(`vivado.tcl:958`). 그래서 `THINC`가 있어야 한다.
- HLS IP를 쓰지 않는 블록은 `update_ip_catalog`도 건너뛴다(`vivado.tcl:233 – 235`).

**리뷰.**
- **중: 구성 검사가 일부만 있다.** `vivado.tcl`은 `THINC`, `OPG`, `BFOLD`, `GEMM=2clka`만 본다. RTL compute가 전제하는 `ALUMUL=1 RQACC=1 DWU=1`, ALU 확장 없음(`ALUX` 0), `ACCLAT=9`는 보지 않는다. 다른 값으로 만들면 합성은 되고 동작이 다르다.
- **하:** `Makefile`의 `CRTL` 검사는 `vivado.tcl`에 있어 `make`가 합성을 시작한 뒤에야 오류가 난다.

## 6. RTL fetch (`fetch_rtl.v`, `FRTL=1`, `_fr`, `d9efc66`)

**왜.** 남은 HLS 블록이었다. 256 bit 명령을 읽어 queue 셋 가운데 하나로 보내는 일에 1,782 LUT / 4,009 FF / BRAM36 4개를 썼다. RTL은 373 LUT / 558 FF / BRAM 0이다.

**무엇.** `X/rtl/fetch_rtl.v`(118줄). 레지스터와 분배 규칙은 HLS와 같다.

```verilog
wire to_st = opc == 3'd1;                                         // STORE → store queue
wire to_ld = opc == 3'd0 && (mt == 2'd1 || mt == 2'd2);           // wgt / inp의 LOAD → load queue
... o_v <= {to_st, !to_st && !to_ld, to_ld};                      // 나머지 → compute queue
```

**다른 점: 자리가 있을 때만 읽기를 청한다**(`fetch_rtl.v:67 – 94`).

```verilog
reg [5:0] room = 6'd32;                          // 비어 있고 날아오는 burst에 약속하지도 않은 칸
wire [4:0] to_b = 5'd16 - {1'b0, a_addr[8:5]};   // 512 byte 경계까지 남은 명령 수
wire issue = n_v && !f_arvalid && room >= {1'b0, n_r};
assign f_rready = 1'b1;
```

- 32칸 LUT RAM에 burst 전체(최대 16개)가 들어갈 때만 주소를 낸다. 그래서 읽기 data를 항상 바로 받는다(§2의 규칙).
- 명령 수 0으로 시작하면 바로 done이다(`fetch_rtl.v:43`). 없으면 `run`이 켜진 채 남는다.

**검증.**

```bash
vta-hw-zcu102-systolic/hardware/xilinx/rtl/tb/run_fetch.sh 1 2 3 4 5       # 줄마다 RESULT PASS
```

- 임의 명령 프로그램 12개(명령 수 0, 1, 16, 17, 1 – 3,000)를 이어서 돌린다. 읽기 지연과 세 queue의 막힘을 임의로 주고 queue별 순서와 내용을 비교한다.
- 보드: 15개 모델 dump가 `_tcf`와 같다.

**리뷰.**
- **중: 명령 주소가 32 byte에 맞춰져 있다고 전제한다.** burst 길이를 `a_addr[8:5]`로만 셈한다. 주소의 아래 5 bit가 0이 아니면 512 byte 경계를 넘는 burst가 나가고 `axi_thin`의 4 KB 전제까지 깨질 수 있다. vtalib의 명령 버퍼는 page에 맞춰 잡혀 지금은 맞다. 검사가 없다.
- **하: 명령 수 0의 시작과 상태 읽기가 같은 clock이면 done을 잃는다.** `always` 안에서 읽기의 `done <= 0`(54줄)이 쓰기의 `done <= 1`(43줄)보다 뒤에 있다. 드라이버는 한 thread가 쓰기와 읽기를 차례로 하고 명령 수 0으로 시작하지 않는다. `fin`(60줄)은 맨 뒤라 보통의 끝은 잃지 않는다.
- **하:** fetch와 `axi_thin`을 붙인 RTL 시뮬레이션은 없다(각각 따로 봤고, 붙인 것은 보드에서 봤다).
- **하:** `f_rlast`를 쓰지 않는다(받은 beat 수로 센다).

## 7. HLS 없는 빌드 (`Makefile`, `vivado.tcl`, `d9efc66`)

`X/Makefile:393`:

```make
NO_HLS := $(if $(and $(filter 1,$(FRTL)),$(filter 1,$(CRTL)),$(filter 2,$(DMA))),1)
$(BIT_PATH): $(if $(NO_HLS),,$(IP_PATH)) $(SCRIPT_DIR)/vivado.tcl $(SA_RTL)
```

- fetch, load, compute, store가 모두 RTL이면 `make bin`이 `vivado_hls`를 돌리지 않는다. `src/vta.cc`는 다른 구성(multi4, HLS compute 판)과 RTL 시험의 C 모델로 남는다.
- 이름 조각: `_wc512`, `_tc` / `_tcf`, `_cr`, `_fr`(`Makefile:196`, `utils/hwver/bit_readme.py`).

- RTL 파일은 `SA_RTL := $(wildcard rtl/*.v)`(`Makefile:389`)로 모두 bitstream의 의존 파일이다. RTL을 고치면 `make bin`이 다시 만든다.

## 8. 배치, 분석, 보드 비교 스크립트 (작업 트리)

| 스크립트 | 하는 일 | 상태 |
|---|---|---|
| `X/scripts/impl_var.tcl` | opt checkpoint를 placer directive 하나로 처음부터 배치 배선.<br>불량 행 Y219의 site를 금지하고 `CHK Y219 cells / nets`를 낸다 | 전부터 있음 |
| `X/scripts/place_variants.sh` | 위를 directive 8개로 동시에 돌리고 클럭별 여유를 한 줄씩 낸다 | 새로 씀.<br>`bash -n`만 확인 |
| `X/scripts/incr_impl.tcl` | 증분 배치 배선. 인자 둘을 더했다:<br>고정할 cell 이름 패턴(`-fix_objects`), EVTA 클럭의 엄격한 목표(ns) | 고친 뒤에는<br>돌리지 않음 |
| `X/scripts/timing_paths.tcl` | 배선 뒤 checkpoint의 클럭별 여유 분포와 가장 긴 경로 12개,<br>혼잡 보고서 | 돌려 확인 |
| `X/scripts/write_bit.tcl` | checkpoint 그대로 bitstream과 자원 보고서 | 같은 내용의 `wb.tcl`로 씀 |
| `vtabundles_xcmpl/hwtest/bit_compare.sh` | 보드에서 새 bitstream과 기준 bitstream을 번갈아:<br>모델마다 시간, 종료 값, 분류, conv dump md5 | 돌려 확인 |

`incr_impl.tcl`에 더한 부분:

```tcl
set fixp [expr {[llength $argv] > 4 ? [lindex $argv 4] : "-"}]
if {$fixp ne "-"} {
  set fx [get_cells -hier -filter "IS_PRIMITIVE && NAME =~ $fixp && PRIMITIVE_LEVEL != INTERNAL"]
  read_checkpoint -incremental $ref -directive $dir -fix_objects $fx
} else {
read_checkpoint -incremental $ref -directive $dir
}
```

**쓰는 법.**

```bash
cd vta-hw-zcu102-systolic/hardware/xilinx
scripts/place_variants.sh <빌드 vivado dir>                         # host에서. 1 – 1.5시간, Vivado 8개
# vivado2020-build 안, 빌드 dir에서
vivado -mode batch -nojournal -log ta_x.log -source scripts/timing_paths.tcl -tclargs s_EarlyBlockPlacement.dcp x; grep '^TA' ta_x.log
vivado -mode batch -nojournal -log wb.log -source scripts/write_bit.tcl -tclargs s_EarlyBlockPlacement.dcp ebp_403
# 보드, vtabundles_xcmpl에서 (15개 모델, 30회씩, 약 25분)
sudo hwtest/bit_compare.sh <새 .bin> <기준 .bin> 30
```

**리뷰.**
- **중: `incr_impl.tcl`의 새 인자는 고친 뒤 돌리지 않았다.** GEMM 고정 배치(§10.7의 닫힌 판 하나)는 빌드 dir의 `incr_fixg.tcl`로 돌린 것이고, 그 내용을 인자로 옮긴 것이다. 다음에 쓸 때 `CHK fix_objects <n> cells`가 나오는지 먼저 본다.
- **하:** `place_variants.sh`는 Vivado 8개를 한꺼번에 띄운다(약 56 GB, 64 thread). host PC의 냉각 문제([host_pc_shutdown.md](host_pc_shutdown.md))가 있는 `ubun`에서는 directive를 줄여 준다.
- **하:** `bit_compare.sh`는 끝에 기준 bitstream을 싣는다. 새 판을 기본으로 쓰려면 끝난 뒤 `hw/script/load_bit.sh <새 .bin>`을 따로 한다.

## 9. 시험 모음

| 대상 | 명령 | 통과 기준 |
|---|---|---|
| weight 절반 (PC 시뮬레이터) | `vtalib-zcu102-systolic/tests/run_wcut_sim.sh` | dump 같음, conflict 0 |
| `axi_thin` | `X/rtl/tb/run_axi_thin.sh 1 2 3 4` | `RESULT PASS` |
| RTL compute + GEMM | `RTLC=1 SHARE=0 ASYNC=1 K2=1 O2=1 PK=1 OPG=1 BF=1 ALU=1 PADS=1 POP=1 HZ=0 PAR=1 X/rtl/tb/run_g2sys.sh 1 2 3 4 5 6` | `RESULT PASS` |
| RTL fetch | `X/rtl/tb/run_fetch.sh 1 2 3 4 5` | `RESULT PASS` |
| 배치 결과 | `grep '^CHK' <out>.log` | 두 클럭 WNS ≥ 0,<br>`Y219 cells 0 nets 0` |
| 보드 | `sudo hwtest/bit_compare.sh <새> <기준> 30` | exit 0, top-1 같음,<br>dump md5 같음 |

- RTL 시험은 host에서 돌린다(스크립트가 `vivado2020-build` container의 xsim을 부른다).

## 10. 위험 모음

| 무게 | 위험 | 어디 | 지금 막는 것 |
|---|---|---|---|
| 중 | weight 버퍼 크기를 bitstream 이름에서 읽는다.<br>이름으로 읽는 것은 vtalib의 모든 기능(약 20개 단어)이고, `_wc`만 단어가 빠지면 틀리는 방향이다 | `B:653` | 실행 스크립트가 이름을 `/tmp/evta_bitstream`에 적는다.<br>단어 전체와 위험: [evta_user_manual.md](evta_user_manual.md) §2.2.1 |
| 중 | 옛 vtalib 실행 파일이 `_wc` 판에서 틀린 값을 낸다 | `run_prof.sh:205` | `run_prof.sh`만 막는다 |
| 중 | 받을 수 없는 읽기 burst를 청하면 공용 채널이 선다 | `axi_thin.v` | 주석. 지금의 master 넷은 지킨다 |
| 중 | burst 모양(16 beat, 정렬, 4 KB)의 전제 | `axi_thin.v`, `fetch_rtl.v:78` | 주석 |
| 중 | ALU의 세우는 창 16이 `LH`와 묶여 있지 않다 | `compute_rtl.v:306` | 고침: 창을 `NCH`에서 계산 |
| 중 | `SHARE` 기본값이 시험(1)과 bitstream(0)에서 다르다 | `run_g2sys.sh`, `compute_rtl_bd.v:8` | 고침: 기본을 모두 0으로 |
| 중 | RTL compute의 구성 검사가 일부만 있다 | `vivado.tcl:410` | 고침: `ALUMUL` / `RQACC` 검사, `ACCLAT`를 `LH`로 넘김, 2clka만 통과.<br>실제 빌드로는 아직 안 돌림 |
| 중 | 실제 모델의 ALU 명령으로 RTL 시뮬레이션을 하지 않았다 | `sim/g2sys_gen.cc` | 보드의 15개 모델 dump |
| 중 | `incr_impl.tcl`의 새 인자를 돌려 보지 않았다 | `scripts/incr_impl.tcl` | – |
| 하 | 명령 수 0 시작과 상태 읽기가 겹치면 done을 잃는다 | `fetch_rtl.v:43`, `54` | 드라이버가 그렇게 쓰지 않는다 |
| 하 | `RRESP` / `BRESP`를 보지 않는다 | `axi_thin.v` | – |
| 하 | DSP 593개가 DPU(562)보다 많다 | `alu_lane.v:48` | 다음 후보 |

**먼저 고칠 것(제안).**
1. (함) `compute_rtl.v`에 `LH + LL + 2 == 16`이 아니면 합성을 멈추는 검사를 넣거나, 창 폭을 `NCH`에서 계산한다.
2. (함) `vivado.tcl`의 `CRTL` 검사에 `ALUMUL`, `RQACC`를 더하고 `ACCLAT`를 `compute_rtl_bd`의 `LH`로 넘긴다(전에는 `ACCLAT`가 무엇이든 9였다). `DWU`는 RTL compute와 무관해 검사하지 않는다(GEMM 명령 word 폭이 `DWU`에 따라 바뀌지 않는다).
3. (정함, 다음 bitstream 빌드에) 기능 전체를 읽는 레지스터로 넓힌다: [evta_user_manual.md](evta_user_manual.md) §2.2.1 끝. 처음 제안은: weight 버퍼 크기를 읽는 레지스터 하나(fetch의 빈 주소)를 두고 vtalib이 이름 대신 그것을 읽는다. 옛 실행 파일은 여전히 막아야 한다.
4. (함) `run_g2sys.sh`의 `RTLC=1` 기본을 `SHARE=0`으로 바꾼다.
