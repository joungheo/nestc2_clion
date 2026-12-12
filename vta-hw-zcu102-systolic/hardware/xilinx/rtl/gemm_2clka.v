// #### JO added (2026-12-05, docs/evta_gemm_2clk.md §10 option A): gemm_2clk with the two clocks unrelated in ratio (clk_f >= about
// 1.3 x clk_s, e.g. EVTA 400 MHz / GEMM 556 MHz). gemm_2clk.v moves everything on the edges where clk_f and clk_s line up (clk_f =
// 2 x clk_s); here the acc / out BRAM ports are clk_f only and the HLS side reaches them through a bridge:
//   request FIFO (clk_s -> clk_f, LUT RAM, gray pointers): one entry per clk_s cycle in which the HLS compute enables acc A, acc B,
//   writes out A, sends a GEMM instruction or pushes a g2l / g2s token. One FIFO keeps their order: a GEMM instruction is taken
//   after the acc writes before it, a token after the out writes before it (store reads out only after the token).
//   clk_f executes an entry with acc / out accesses only while gemm_sa and the expander are idle (the HLS compute waits for every
//   sent GEMM's done before any acc access, so this holds as soon as the entry arrives), an entry with an instruction when the
//   instruction buffer is free.
//   responses (clk_f -> clk_s): the BRAM output of every executed acc A / B access is written into a LUT RAM ring per port, slot =
//   access number. The clk_s side emulates a BRAM of read latency LH whose output pipeline moves only while EN is 1 (what HLS
//   assumes of an external BRAM of latency LH: after the n-th EN cycle the output is the data of access n - (LH - 1)): on every EN
//   cycle from the LH-th on it loads the slot of access n - (LH - 1). No pointer synchronizer on this side: the slot was written a
//   bounded time after the access (below), the LUT RAM -> clk_s register paths have a set_max_delay (gemm_2clka.xdc).
//   Round trip, access at clk_s edge s0 to the latest slot write (Tf = clk_f period, Ts = clk_s period): the request register p
//   and the ring write at s1 = s0 + Ts, first clk_f edge after s1 (<= Tf), +1 Tf if the first synchronizer stage resolves late,
//   second stage 1 Tf, x (BRAM inputs) 1 Tf, BRAM 1 Tf, BRAM output register 1 Tf, r (response register) 1 Tf, slot write 1 Tf:
//   <= Ts + 8 Tf, then the LUT RAM read path (max_delay Tf). The output is loaded at s0 + (LH - 1) Ts: (LH - 2) Ts >= 9 Tf.
//   400 / 550 MHz: 9 x 1.82 = 16.4 ns <= 7 x 2.5 = 17.5 ns -> LH = 9 (the most HLS allows for RAM_T2P_BRAM, vta.cc VTA_ACC_LAT);
//   400 / 580: 15.5 ns. (2026-12-05: the request register p added after the first build: compute FSM -> ring write was -0.175 ns
//   at 400 MHz.)
//   done / g2l / g2s (clk_f -> clk_s): 8-bit gray counters, two synchronizer stages.
//   uop memory as in gemm_2clk (port A clk_s write, port B clk_f read: the instruction that uses an entry arrives >= 2 clk_f later).
// The paths between the clocks are only those named in gemm_2clka.xdc (gray pointers, counters, reset, the two LUT RAM rings).
`timescale 1ns / 1ps
module gemm_2clka #(
  parameter N = 16, DW = 12, SW = 12, WW = 11, L_RD = 2, DWU = 1,
  parameter UA = 13, IT = 14,
  //#### JO added (2026-12-12, out pages, docs/resnet50_optimization.md §5.17): OPG = 1 (needs O2): + out_page on top of the
  //#### instruction (sa_uexp OPG) -> the step -> gemm_sa: the out writes of gemm_sa at address bit DW-1 = the page (the out halves
  //#### of gemm_2clk_bd are twice as deep). The HLS compute's out accesses stay on page 0 (bit DW-1 cleared, as before).
  parameter OPG = 0,
  //#### JO added (2026-12-12, bias fold, docs/resnet50_optimization.md §5.18): BF = 1 (needs O2): + {bias_base, bias_add} on top of the
  //#### instruction (sa_uexp / sa_ctrl / gemm_sa / sa_rmw BF): a step with bias_add starts from acc[bias_base + it_out]. (BFOLD here:
  //#### BF is this module's acc B field width)
  parameter BFOLD = 0,
  parameter IW = UA + (UA + 1) + 2 * IT + 2 * DW + 2 * SW + 2 * WW + 29 + OPG + BFOLD * (DW + 1),
  parameter LH = 9,                       // read latency the HLS compute is built with (vta.cc VTA_ACC_LAT)
  parameter FA = 5,                       // request / response ring: 2^FA entries
  //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.7): BN 1 = the acc B write data in the request ring as one 128-bit lane
  //#### (+ lane number, write flag): the HLS compute writes acc B only in its acc LOAD, one AXI beat with we = 16'hFFFF << 16 lane;
  //#### ring 1,492 -> 1,048 bit. Any other B write enable sets err[0] (sticky). Needs N = 16.
  parameter BN = 0,
  //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): K2 = 1: 32 x 16 GEMM (gemm_sa / sa_uexp K2), inp entries 256 bit
  parameter K2 = 0,
  //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9): O2 = 1 (needs K2): 32 x 32 GEMM; acc / out in two halves (index bit
  //#### DW-1): acc_a / acc_b / out_a = half 0, acc1_a / acc1_b / out1_a = half 1 (addresses with bit DW-1 cleared). The HLS
  //#### accesses go to the half of their address bit DW-1; the read responses pick the half's data (a 512-bit 2:1 before r).
  parameter O2 = 0,
  parameter PK = 0,                       // #### JO added (2026-12-07, 2b): O2 by DSP packing (gemm_sa PK; weights -127..127)
  parameter DW2 = 0,                      // #### JO added (2026-12-09): two depthwise channel blocks per step (gemm_sa DW2)
  parameter GRQA = 0                      // #### JO added (2026-12-11): rq round 3 also writes acc (gemm_sa / sa_rmw GRQA)
) (
  input  wire              clk_f,
  input  wire              clk_s,
  input  wire              rstn,              // clk_s
  // ---- clk_s side ----
  input  wire [IW-1:0]     s_insn_tdata,
  input  wire              s_insn_tvalid,
  output wire              s_insn_tready,
  input  wire              s_g2l_tvalid,      // the HLS compute's own tokens (ALU / LOAD instructions), after its acc / out writes
  output wire              s_g2l_tready,
  input  wire              s_g2s_tvalid,
  output wire              s_g2s_tready,
  output wire              m_done_tvalid,
  input  wire              m_done_tready,
  output wire              m_g2l_tvalid,      // gemm_sa's and the HLS compute's tokens
  input  wire              m_g2l_tready,
  output wire              m_g2s_tvalid,
  input  wire              m_g2s_tready,
  input  wire              uw_en,
  input  wire [UA-1:0]     uw_addr,
  input  wire [63:0]       uw_data,
  input  wire              hls_acc_a_en, input wire [63:0] hls_acc_a_we, input wire [DW-1:0] hls_acc_a_addr,
  input  wire [32*N-1:0]   hls_acc_a_din, output reg [32*N-1:0] hls_acc_a_dout,
  input  wire              hls_acc_b_en, input wire [63:0] hls_acc_b_we, input wire [DW-1:0] hls_acc_b_addr,
  input  wire [32*N-1:0]   hls_acc_b_din, output reg [32*N-1:0] hls_acc_b_dout,
  input  wire              hls_out_en, input wire [15:0] hls_out_we, input wire [DW-1:0] hls_out_addr,
  input  wire [8*N-1:0]    hls_out_din, output wire [8*N-1:0] hls_out_dout,
  output wire [1:0]        err,               // sticky, clk_s: [0] request ring overflow (or with BN an acc B write enable not one lane), [1] (simulation) a response read too early
  // ---- clk_f side: BRAM ports ----
  output wire [SW-1:0]     inp_addr,
  input  wire [8*N*(1+K2)-1:0] inp_data,
  output wire [WW*N-1:0]   wgt_addr,
  input  wire [128*N-1:0]  wgt_data,
  output wire              acc_a_en, output wire [63:0] acc_a_we, output wire [DW-1:0] acc_a_addr,
  output wire [32*N-1:0]   acc_a_din, input wire [32*N-1:0] acc_a_dout,
  output wire              acc_b_en, output wire [63:0] acc_b_we, output wire [DW-1:0] acc_b_addr,
  output wire [32*N-1:0]   acc_b_din, input wire [32*N-1:0] acc_b_dout,
  output wire              out_a_en, output wire [15:0] out_a_we, output wire [DW-1:0] out_a_addr,
  output wire [8*N-1:0]    out_a_din,
  // #### JO added (2026-12-07, O2): half 1 (O2 = 0: not driven)
  output wire              acc1_a_en, output wire [63:0] acc1_a_we, output wire [DW-1:0] acc1_a_addr,
  output wire [32*N-1:0]   acc1_a_din, input wire [32*N-1:0] acc1_a_dout,
  output wire              acc1_b_en, output wire [63:0] acc1_b_we, output wire [DW-1:0] acc1_b_addr,
  output wire [32*N-1:0]   acc1_b_din, input wire [32*N-1:0] acc1_b_dout,
  output wire              out1_a_en, output wire [15:0] out1_a_we, output wire [DW-1:0] out1_a_addr,
  output wire [8*N-1:0]    out1_a_din
);
  localparam QD = 1 << FA;
  reg e_ovf = 1'b0, e_late = 1'b0, e_bwe = 1'b0;
  assign err = {e_late, e_ovf || e_bwe};
  function automatic [FA:0] b2g(input [FA:0] b); b2g = b ^ (b >> 1); endfunction
  function automatic [FA:0] g2b(input [FA:0] g); integer i; begin g2b[FA] = g[FA]; for (i = FA - 1; i >= 0; i = i - 1) g2b[i] = g2b[i+1] ^ g[i]; end endfunction
  function automatic [7:0] b2g8(input [7:0] b); b2g8 = b ^ (b >> 1); endfunction
  function automatic [7:0] g2b8(input [7:0] g); integer i; begin g2b8[7] = g[7]; for (i = 6; i >= 0; i = i - 1) g2b8[i] = g2b8[i+1] ^ g[i]; end endfunction

  // ---------------- resets ----------------
  wire rst_s = !rstn;
  (* ASYNC_REG = "TRUE" *) reg xa_rn1 = 1'b0, xa_rn2 = 1'b0;
  always @(posedge clk_f) begin xa_rn1 <= rstn; xa_rn2 <= xa_rn1; end
  reg rn3 = 1'b0;
  always @(posedge clk_f) rn3 <= xa_rn2;
  wire rst = !rn3;

  // ---------------- request ring: clk_s write ----------------
  // entry: {s, l, i, insn, o_en, o_we, o_addr, o_din, b_en, b_we, b_addr, b_din, a_en, a_we, a_addr, a_din}
  localparam AF = 1 + 64 + DW + 32 * N;
  localparam OF = 1 + 16 + DW + 8 * N;
  localparam RWF = AF + AF + OF + IW + 3;            // the request as the HLS side gives it (p_wd)
  localparam FPB = AF, FPO = 2 * AF;
  //#### JO added (2026-12-07): the ring entry; with BN the B field is {en, wr, lane[1:0], addr, data[127:0]}
  localparam BD = BN ? 128 : 32 * N;
  localparam BF = BN ? 1 + 3 + DW + 128 : AF;
  localparam RW = AF + BF + OF + IW + 3;
  localparam PB = AF, PO = AF + BF, PI = AF + BF + OF;
  wire i_push = s_insn_tvalid && s_insn_tready;
  wire l_push = s_g2l_tvalid && s_g2l_tready;
  wire s_push = s_g2s_tvalid && s_g2s_tready;
  wire o_w    = hls_out_en && hls_out_we != 0;
  wire q_push = hls_acc_a_en || hls_acc_b_en || o_w || i_push || l_push || s_push;
  wire [RWF-1:0] q_wd = {s_push, l_push, i_push, s_insn_tdata,
                        o_w, hls_out_we, hls_out_addr, hls_out_din,
                        hls_acc_b_en, hls_acc_b_we, hls_acc_b_addr, hls_acc_b_din,
                        hls_acc_a_en, hls_acc_a_we, hls_acc_a_addr, hls_acc_a_din};
  // p: the request registered once (the HLS FSM -> 1,490 LUT RAM data / WE pins was too far for 400 MHz)
  (* max_fanout = 24 *) reg p_v = 1'b0;
  reg [RWF-1:0] p_wd;
  always @(posedge clk_s) begin p_v <= q_push && !rst_s; p_wd <= q_wd; end
  // head flags {s, l, i, o, b, a} also in a small ring of their own (the clk_f decision reads only these)
  wire [5:0] p_f = {p_wd[RWF-1], p_wd[RWF-2], p_wd[RWF-3], p_wd[FPO+OF-1], p_wd[FPB+AF-1], p_wd[AF-1]};
  //#### JO added (2026-12-07): the ring entry from p (the lane mux after p: HLS -> p stays one register)
  wire          pb_en  = p_wd[FPB+AF-1];
  wire [63:0]   pb_we  = p_wd[FPB+32*N+DW +: 64];
  wire          pb_wr  = |pb_we;
  wire [1:0]    pb_ln  = pb_we[48] ? 2'd3 : pb_we[32] ? 2'd2 : pb_we[16] ? 2'd1 : 2'd0;
  wire [32*N-1:0] pb_d = p_wd[FPB +: 32*N];
  wire [BF-1:0] pb_f;
  generate if (BN) begin : g_bn
    assign pb_f = {pb_en, pb_wr, pb_ln, p_wd[FPB+32*N +: DW], pb_d[128*pb_ln +: 128]};
    always @(posedge clk_s)
      if (rst_s) e_bwe <= 1'b0;
      else if (p_v && pb_en && pb_wr && pb_we != (64'hFFFF << {pb_ln, 4'd0})) e_bwe <= 1'b1;
  end else begin : g_bw
    assign pb_f = p_wd[FPB +: AF];
  end endgenerate
  wire [RW-1:0] r_wd = {p_wd[FPO +: RWF-FPO], pb_f, p_wd[0 +: AF]};
  (* ram_style = "distributed" *) reg [RW-1:0] xa_qm [0:QD-1];
  (* ram_style = "distributed" *) reg [5:0] xa_qf [0:QD-1];
  reg [FA:0] qwb = 0;
  (* DONT_TOUCH = "true" *) reg [FA:0] xa_qwg = 0;   // a register of its own (else synthesis makes it b2g(qwb) in logic)
  always @(posedge clk_s) if (p_v) begin xa_qm[qwb[FA-1:0]] <= r_wd; xa_qf[qwb[FA-1:0]] <= p_f; end
  wire [FA:0] qrg;                                  // clk_f
  (* ASYNC_REG = "TRUE" *) reg [FA:0] xa_qrg1 = 0, xa_qrg2 = 0;
  wire [FA:0] q_used = qwb + p_v - g2b(xa_qrg2);   // as clk_s sees it (>= the true count)
  reg rdy = 1'b0;
  always @(posedge clk_s) begin
    xa_qrg1 <= qrg; xa_qrg2 <= xa_qrg1;
    if (rst_s) begin qwb <= 0; xa_qwg <= 0; rdy <= 1'b0; e_ovf <= 1'b0; end
    else begin
      if (p_v) begin qwb <= qwb + 1'b1; xa_qwg <= b2g(qwb + 1'b1); end
      // room for an instruction / token entry and the accesses after it (the HLS compute cannot be stalled on acc)
      rdy <= q_used + q_push < QD - 8;
      if (q_push && q_used >= QD) e_ovf <= 1'b1;
    end
  end
  assign s_insn_tready = rdy;
  assign s_g2l_tready  = rdy;
  assign s_g2s_tready  = rdy;

  // ---------------- request ring: clk_f read ----------------
  (* ASYNC_REG = "TRUE" *) reg [FA:0] xa_qwg1 = 0, xa_qwg2 = 0;
  reg [FA:0] qrb = 0;
  (* DONT_TOUCH = "true" *) reg [FA:0] qrg_r = 0, qrf = 0;   // qrf: a copy of qrb for the flag ring (kept apart, fan-out)
  assign qrg = qrg_r;
  always @(posedge clk_f) begin xa_qwg1 <= xa_qwg; xa_qwg2 <= xa_qwg1; end
  wire          q_rv = qrg_r != xa_qwg2;
  wire [RW-1:0] q_h  = xa_qm[qrb[FA-1:0]];
  wire [5:0]    h_f = xa_qf[qrf[FA-1:0]];
  wire          h_acc = h_f[0] || h_f[1] || h_f[2];
  wire          h_ins = h_f[3];

  // ---------------- uop memory: A clk_s write, B clk_f read (latency 2) ----------------
  (* ram_style = "block", cascade_height = 1 *) reg [63:0] um [0:(1<<UA)-1];
  always @(posedge clk_s) if (uw_en) um[uw_addr] <= uw_data;
  wire [UA-1:0] ur_addr; wire ur_en;
  reg  [63:0]   ur1, ur2;
  always @(posedge clk_f) begin ur1 <= um[ur_addr]; ur2 <= ur1; end

  // ---------------- instruction buffer, expander and gemm_sa ----------------
  reg            ibv = 1'b0;
  reg [IW-1:0]   ib;
  wire           ix_ready;
  wire           ib_take = ibv && ix_ready;
  reg            g_idle = 1'b0;                     // gemm_sa and the expander idle (registered)
  wire           q_go = q_rv && !rst && (!h_acc || (g_idle && !ibv)) && (!h_ins || !ibv || ib_take);
  always @(posedge clk_f) begin
    if (rst) begin qrb <= 0; qrf <= 0; qrg_r <= 0; ibv <= 1'b0; end
    else begin
      if (q_go) begin qrb <= qrb + 1'b1; qrf <= qrf + 1'b1; qrg_r <= b2g(qrb + 1'b1); end
      ibv <= (ibv && !ib_take) || (q_go && h_ins);
    end
    if (!ibv || ib_take) ib <= q_h[PI +: IW];       // no enable from the ring's contents (timing); valid only with ibv
  end

  //localparam OW = DW + SW + WW + 32;
  //localparam OW = DW + SW + WW + 32 + (K2 ? WW + 1 : 0);
  //localparam OW = DW + SW + WW + 32 + (K2 ? WW + 1 : 0) + O2;
  localparam OW = DW + SW + WW + 32 + (K2 ? WW + 1 : 0) + O2 + OPG + BFOLD * 3;   //#### JO (2026-12-12): + OPG, BFOLD {bf, of} + newrun (NR = BFOLD)
  localparam [OW-1:0] DWM = ~({{(OW-2){1'b0}}, 2'b11} << (DW + SW + WW + 30));   // DWU = 0: emit / dw cleared
  wire [OW-1:0] su_d; wire su_v, su_r, x_busy, g_busy;
  wire [DW-1:0] bb_d; wire bb_v;   //#### JO added (2026-12-12, BFOLD)
  sa_uexp #(.DW(DW), .SW(SW), .WW(WW), .UA(UA), .IT(IT), .U_RD(2), .K2(K2), .O2(O2), .OPG(OPG), .BF(BFOLD), .NR(BFOLD)) uexp (
    .clk(clk_f), .rst(rst), .s_insn_tdata(ib), .s_insn_tvalid(ibv), .s_insn_tready(ix_ready),
    .uop_addr(ur_addr), .uop_en(ur_en), .uop_data(ur2),
    .m_uop_tdata(su_d), .m_uop_tvalid(su_v), .m_uop_tready(su_r), .busy(x_busy),
    .m_bb_tdata(bb_d), .m_bb_tvalid(bb_v));   //#### JO added (2026-12-12, BFOLD): bias_base to gemm_sa's sa_ctrl

  wire d_v, l_v, s_v;
  wire inp_en; wire [N-1:0] wgt_en;
  wire acc_rd_en, acc_wr_en, out_wr_en;
  wire [DW-1:0] acc_rd_addr, acc_wr_addr, out_wr_addr;
  wire [32*N-1:0] acc_wr_data;
  wire [8*N-1:0] out_wr_data;
  wire acc1_rd_en, acc1_wr_en, out1_wr_en;                 // #### JO added (2026-12-07, O2)
  wire [DW-1:0] acc1_rd_addr, acc1_wr_addr, out1_wr_addr;
  wire [32*N-1:0] acc1_wr_data;
  wire [8*N-1:0] out1_wr_data;
  gemm_sa #(.N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(L_RD), .DWU(DWU), .K2(K2), .O2(O2), .PK(PK), .DW2(DW2), .GRQA(GRQA), .OPG(OPG), .BF(BFOLD), .NR(BFOLD)) sa (
    .clk(clk_f), .rstn(!rst), .s_uop_tdata(DWU ? su_d : su_d & DWM), .s_uop_tvalid(su_v), .s_uop_tready(su_r),
    .s_bb_tdata(bb_d), .s_bb_tvalid(bb_v),
    .m_done_tdata(), .m_done_tvalid(d_v), .m_done_tready(1'b1),
    .m_g2l_tvalid(l_v), .m_g2l_tready(1'b1), .m_g2s_tvalid(s_v), .m_g2s_tready(1'b1),
    .inp_en(inp_en), .inp_addr(inp_addr), .inp_data(inp_data), .wgt_en(wgt_en), .wgt_addr(wgt_addr), .wgt_data(wgt_data),
    .acc_rd_en(acc_rd_en), .acc_rd_addr(acc_rd_addr), .acc_rd_data(acc_a_dout),
    .acc_wr_en(acc_wr_en), .acc_wr_addr(acc_wr_addr), .acc_wr_data(acc_wr_data),
    .out_wr_en(out_wr_en), .out_wr_addr(out_wr_addr), .out_wr_data(out_wr_data),
    .acc1_rd_en(acc1_rd_en), .acc1_rd_addr(acc1_rd_addr), .acc1_rd_data(acc1_a_dout),
    .acc1_wr_en(acc1_wr_en), .acc1_wr_addr(acc1_wr_addr), .acc1_wr_data(acc1_wr_data),
    .out1_wr_en(out1_wr_en), .out1_wr_addr(out1_wr_addr), .out1_wr_data(out1_wr_data), .busy(g_busy));

  // sel: gemm_sa or the expander has work (two stages, as gemm_2clk); g_idle for the request ring
  (* max_fanout = 16 *) reg sel = 1'b0;
  reg busy_r = 1'b0;
  always @(posedge clk_f) begin
    busy_r <= !rst && (g_busy || x_busy || ibv); sel <= !rst && busy_r;
    g_idle <= !rst && !(g_busy || x_busy || busy_r || sel);
  end

  // ---------------- x: the executed entry, drives the BRAMs while !sel ----------------
  reg [RW-1:0] x;
  reg x_a = 1'b0, x_b = 1'b0, x_o = 1'b0, x_l = 1'b0, x_s = 1'b0;
  (* max_fanout = 8 *) reg [63:0] x_awe = 0, x_bwe = 0;   // the write enables, already and-ed with the access
  (* max_fanout = 8 *) reg [15:0] x_owe = 0;
  //#### JO added (2026-12-07, O2): the same for half 1; with O2 x_awe / x_bwe / x_owe / x_o are half 0's
  (* max_fanout = 8 *) reg [63:0] x_awe1 = 0, x_bwe1 = 0;
  (* max_fanout = 8 *) reg [15:0] x_owe1 = 0;
  reg x_o1 = 1'b0;
  wire h_ah = O2 && q_h[32*N + DW-1], h_bh = O2 && q_h[PB+BD + DW-1], h_oh = O2 && q_h[PO+8*N + DW-1];   // the halves of the head
  always @(posedge clk_f) begin
    x <= q_h;
    x_a <= q_go && h_f[0];
    x_b <= q_go && h_f[1];
    //x_o <= q_go && h_f[2];
    x_o <= q_go && h_f[2] && !h_oh;
    x_o1 <= O2 && q_go && h_f[2] && h_oh;
    x_l <= q_go && h_f[4];
    x_s <= q_go && h_f[5];
    //x_awe <= (q_go && h_f[0]) ? q_h[32*N+DW +: 64] : 64'd0;
    //x_bwe <= !(q_go && h_f[1]) ? 64'd0 :
    //         BN ? (q_h[PB+BD+DW+2] ? 64'hFFFF << {q_h[PB+BD+DW +: 2], 4'd0} : 64'd0) : q_h[PB+32*N+DW +: 64];
    //x_owe <= (q_go && h_f[2]) ? q_h[PO+8*N+DW +: 16] : 16'd0;
    x_awe <= (q_go && h_f[0] && !h_ah) ? q_h[32*N+DW +: 64] : 64'd0;
    x_bwe <= !(q_go && h_f[1] && !h_bh) ? 64'd0 :
             BN ? (q_h[PB+BD+DW+2] ? 64'hFFFF << {q_h[PB+BD+DW +: 2], 4'd0} : 64'd0) : q_h[PB+32*N+DW +: 64];
    x_owe <= (q_go && h_f[2] && !h_oh) ? q_h[PO+8*N+DW +: 16] : 16'd0;
    x_awe1 <= (O2 && q_go && h_f[0] && h_ah) ? q_h[32*N+DW +: 64] : 64'd0;
    x_bwe1 <= !(O2 && q_go && h_f[1] && h_bh) ? 64'd0 :
              BN ? (q_h[PB+BD+DW+2] ? 64'hFFFF << {q_h[PB+BD+DW +: 2], 4'd0} : 64'd0) : q_h[PB+32*N+DW +: 64];
    x_owe1 <= (O2 && q_go && h_f[2] && h_oh) ? q_h[PO+8*N+DW +: 16] : 16'd0;
  end
  //wire [DW-1:0]  xa_ad = x[32*N +: DW],         xb_ad = x[PB+BD +: DW];
  //#### JO changed (2026-12-07, O2): the half's address (bit DW-1 cleared)
  localparam [DW-1:0] HM = O2 ? {1'b0, {(DW-1){1'b1}}} : {DW{1'b1}};
  wire [DW-1:0]  xa_ad = x[32*N +: DW] & HM,    xb_ad = x[PB+BD +: DW] & HM;
  wire [32*N-1:0] xa_d = x[0 +: 32*N],          xb_d = {(32*N/BD){x[PB +: BD]}};
  wire [DW-1:0]  xo_ad = x[PO+8*N +: DW] & HM;
  wire [8*N-1:0] xo_d  = x[PO +: 8*N];
  // both acc ports always enabled: the BRAM output registers move every cycle, so a read's data is on dout two cycles after x
  assign acc_a_en   = 1'b1;
  assign acc_a_we   = sel ? 64'd0 : x_awe;
  assign acc_a_addr = sel ? acc_rd_addr : xa_ad;
  assign acc_a_din  = xa_d;
  assign acc_b_en   = 1'b1;
  assign acc_b_we   = sel ? {64{acc_wr_en}} : x_bwe;
  assign acc_b_addr = sel ? acc_wr_addr : xb_ad;
  assign acc_b_din  = sel ? acc_wr_data : xb_d;
  assign out_a_en   = sel ? out_wr_en : x_o;
  assign out_a_we   = sel ? {16{out_wr_en}} : x_owe;
  assign out_a_addr = sel ? out_wr_addr : xo_ad;
  assign out_a_din  = sel ? out_wr_data : xo_d;
  assign hls_out_dout = 0;
  //#### JO added (2026-12-07, O2): half 1, the same as half 0 with its own enables
  generate if (O2) begin : g_o2p
    assign acc1_a_en   = 1'b1;
    assign acc1_a_we   = sel ? 64'd0 : x_awe1;
    assign acc1_a_addr = sel ? acc1_rd_addr : xa_ad;
    assign acc1_a_din  = xa_d;
    assign acc1_b_en   = 1'b1;
    assign acc1_b_we   = sel ? {64{acc1_wr_en}} : x_bwe1;
    assign acc1_b_addr = sel ? acc1_wr_addr : xb_ad;
    assign acc1_b_din  = sel ? acc1_wr_data : xb_d;
    assign out1_a_en   = sel ? out1_wr_en : x_o1;
    assign out1_a_we   = sel ? {16{out1_wr_en}} : x_owe1;
    assign out1_a_addr = sel ? out1_wr_addr : xo_ad;
    assign out1_a_din  = sel ? out1_wr_data : xo_d;
  end else begin : g_no2p
    assign acc1_a_en = 1'b0; assign acc1_a_we = 0; assign acc1_a_addr = 0; assign acc1_a_din = 0;
    assign acc1_b_en = 1'b0; assign acc1_b_we = 0; assign acc1_b_addr = 0; assign acc1_b_din = 0;
    assign out1_a_en = 1'b0; assign out1_a_we = 0; assign out1_a_addr = 0; assign out1_a_din = 0;
  end endgenerate

  // ---------------- responses: x -> BRAM -> output register -> r -> ring slot ----------------
  reg a1 = 0, a2 = 0, a3 = 0, b1 = 0, b2 = 0, b3 = 0;
  reg ha1 = 0, ha2 = 0, hb1 = 0, hb2 = 0;   // #### JO added (2026-12-07, O2)
  reg [32*N-1:0] ra, rb;
  (* ram_style = "distributed" *) reg [32*N-1:0] xa_rma [0:QD-1];
  (* ram_style = "distributed" *) reg [32*N-1:0] xa_rmb [0:QD-1];
  reg [FA-1:0] wsa = 0, wsb = 0;
  always @(posedge clk_f) begin
    a1 <= x_a && !rst; a2 <= a1; a3 <= a2;
    b1 <= x_b && !rst; b2 <= b1; b3 <= b2;
    //ra <= acc_a_dout; rb <= acc_b_dout;
    //#### JO changed (2026-12-07, O2): the half of the access two cycles before (x -> BRAM data)
    ha1 <= O2 && x[32*N + DW-1]; ha2 <= ha1; hb1 <= O2 && x[PB+BD + DW-1]; hb2 <= hb1;
    ra <= ha2 ? acc1_a_dout : acc_a_dout; rb <= hb2 ? acc1_b_dout : acc_b_dout;
    if (a3) xa_rma[wsa] <= ra;
    if (b3) xa_rmb[wsb] <= rb;
    if (rst) begin wsa <= 0; wsb <= 0; end
    else begin wsa <= wsa + a3; wsb <= wsb + b3; end
  end

  // clk_s: an EN cycle from the LH-th on loads the slot of the access LH - 1 EN cycles before
  reg [3:0] ca = 0, cb = 0;
  reg [FA-1:0] rsa = 0, rsb = 0;
  always @(posedge clk_s) begin
    if (rst_s) begin ca <= 0; cb <= 0; rsa <= 0; rsb <= 0; end
    else begin
      if (hls_acc_a_en) begin
        if (ca != LH - 1) ca <= ca + 1'b1;
        else begin hls_acc_a_dout <= xa_rma[rsa]; rsa <= rsa + 1'b1; end
      end
      if (hls_acc_b_en) begin
        if (cb != LH - 1) cb <= cb + 1'b1;
        else begin hls_acc_b_dout <= xa_rmb[rsb]; rsb <= rsb + 1'b1; end
      end
    end
  end
`ifndef SYNTHESIS
  // simulation: every slot read must have been written at least one clk_f period before (the max_delay of the ring paths)
  // and not yet overwritten
  realtime twa [0:QD-1], twb [0:QD-1];
  integer nwa = 0, nwb = 0, nra = 0, nrb = 0;
  realtime tf_per = 0, tf_last = 0;
  always @(posedge clk_f) begin
    if (tf_last != 0) tf_per = $realtime - tf_last;
    tf_last = $realtime;
    if (a3 && !rst) begin twa[wsa] = $realtime; nwa = nwa + 1; end
    if (b3 && !rst) begin twb[wsb] = $realtime; nwb = nwb + 1; end
  end
  always @(posedge clk_s) begin
    if (rst_s) e_late <= 1'b0;
    else begin
      if (hls_acc_a_en && ca == LH - 1) begin
        if (nwa <= nra || nwa > nra + QD || $realtime - twa[rsa] < tf_per) begin
          if (!e_late) $display("ERR gemm_2clka: acc A response %0d read at %0t, written %0d (slot time %0t)", nra, $realtime, nwa, twa[rsa]);
          e_late <= 1'b1;
        end
        nra = nra + 1;
      end
      if (hls_acc_b_en && cb == LH - 1) begin
        if (nwb <= nrb || nwb > nrb + QD || $realtime - twb[rsb] < tf_per) begin
          if (!e_late) $display("ERR gemm_2clka: acc B response %0d read at %0t, written %0d (slot time %0t)", nrb, $realtime, nwb, twb[rsb]);
          e_late <= 1'b1;
        end
        nrb = nrb + 1;
      end
    end
  end
`else
`endif

  // ---------------- done / tokens: clk_f -> clk_s, gray counters ----------------
  reg [7:0] dcn = 0, lcn = 0, scn = 0;
  (* DONT_TOUCH = "true" *) reg [7:0] xa_dg = 0, xa_lg = 0, xa_sg = 0;
  wire [7:0] dcn_n = dcn + d_v, lcn_n = lcn + l_v + x_l, scn_n = scn + s_v + x_s;
  always @(posedge clk_f) begin
    if (rst) begin dcn <= 0; lcn <= 0; scn <= 0; xa_dg <= 0; xa_lg <= 0; xa_sg <= 0; end
    else begin
      dcn <= dcn_n; lcn <= lcn_n; scn <= scn_n;
      xa_dg <= b2g8(dcn_n); xa_lg <= b2g8(lcn_n); xa_sg <= b2g8(scn_n);
    end
  end
  (* ASYNC_REG = "TRUE" *) reg [7:0] xa_dg1 = 0, xa_dg2 = 0, xa_lg1 = 0, xa_lg2 = 0, xa_sg1 = 0, xa_sg2 = 0;
  reg [7:0] drc = 0, lrc = 0, src = 0;
  reg dval = 1'b0, lval = 1'b0, sval = 1'b0;
  wire dpop = dval && m_done_tready, lpop = lval && m_g2l_tready, spop = sval && m_g2s_tready;
  always @(posedge clk_s) begin
    xa_dg1 <= xa_dg; xa_dg2 <= xa_dg1; xa_lg1 <= xa_lg; xa_lg2 <= xa_lg1; xa_sg1 <= xa_sg; xa_sg2 <= xa_sg1;
    if (rst_s) begin drc <= 0; lrc <= 0; src <= 0; dval <= 1'b0; lval <= 1'b0; sval <= 1'b0; end
    else begin
      drc <= drc + dpop; lrc <= lrc + lpop; src <= src + spop;
      dval <= g2b8(xa_dg2) != drc + dpop;
      lval <= g2b8(xa_lg2) != lrc + lpop;
      sval <= g2b8(xa_sg2) != src + spop;
    end
  end
  assign m_done_tvalid = dval;
  assign m_g2l_tvalid  = lval;
  assign m_g2s_tvalid  = sval;
endmodule
