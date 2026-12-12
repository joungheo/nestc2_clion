// #### JO added (2026-12-02, GEMM on its own clock, docs/evta_gemm_2clk.md §5): gemm_sa and its uop loop expander (sa_uexp)
// on clk_f, the rest of the EVTA (HLS fetch / compute / ALU, load, store) on clk_s, clk_f = 2 x clk_s from one MMCM (edges
// aligned: every second clk_f edge is a clk_s edge).
//   pe: 1 in the clk_f cycle that ends on a clk_s edge. Everything clk_s drives into the clk_f side is taken only on those
//   edges (enables gated by pe), and everything the clk_f side drives back to clk_s changes only on them, so both ways the
//   paths have two clk_f cycles (multicycle 2: ooc_gemm_2clk_sync.tcl / the build's xdc, -to / -from the cells named *xs_*
//   and the acc / out BRAMs).
//   acc A / B and out A: clocked by clk_f. While gemm_sa or the expander has work (sel), gemm_sa drives them as in
//   gemm_sa_bd; else the HLS ports pass through with EN = en & pe: the BRAM then sees the same sequence as a clk_s BRAM
//   (its output register too, which only moves while EN is 1), so the HLS read latency (2) is unchanged.
//   inp / wgt port B: clk_f (their port A stays on clk_s for load). uop memory: in here, port A clk_s (HLS uop LOAD writes),
//   port B clk_f (sa_uexp reads).
//   s_insn (clk_s): one GEMM instruction with >= 1 step (sa_uexp's format). m_done / m_g2l / m_g2s (clk_s): one per
//   finished instruction / its tokens, counted on clk_f and handed over on pe edges.
`timescale 1ns / 1ps
module gemm_2clk #(
  parameter N = 16, DW = 12, SW = 12, WW = 11, L_RD = 2, DWU = 1,
  parameter UA = 13, IT = 14,
  parameter IW = UA + (UA + 1) + 2 * IT + 2 * DW + 2 * SW + 2 * WW + 29
) (
  input  wire              clk_f,
  input  wire              clk_s,
  input  wire              rstn,              // clk_s
  // ---- clk_s side ----
  input  wire [IW-1:0]     s_insn_tdata,
  input  wire              s_insn_tvalid,
  output wire              s_insn_tready,
  output wire              m_done_tvalid,
  input  wire              m_done_tready,
  output wire              m_g2l_tvalid,
  input  wire              m_g2l_tready,
  output wire              m_g2s_tvalid,
  input  wire              m_g2s_tready,
  input  wire              uw_en,
  input  wire [UA-1:0]     uw_addr,
  input  wire [63:0]       uw_data,
  input  wire              hls_acc_a_en, input wire [63:0] hls_acc_a_we, input wire [DW-1:0] hls_acc_a_addr,
  input  wire [32*N-1:0]   hls_acc_a_din, output wire [32*N-1:0] hls_acc_a_dout,
  input  wire              hls_acc_b_en, input wire [63:0] hls_acc_b_we, input wire [DW-1:0] hls_acc_b_addr,
  input  wire [32*N-1:0]   hls_acc_b_din, output wire [32*N-1:0] hls_acc_b_dout,
  input  wire              hls_out_en, input wire [15:0] hls_out_we, input wire [DW-1:0] hls_out_addr,
  input  wire [8*N-1:0]    hls_out_din, output wire [8*N-1:0] hls_out_dout,
  // ---- clk_f side: BRAM ports ----
  output wire [SW-1:0]     inp_addr,
  input  wire [8*N-1:0]    inp_data,
  output wire [WW*N-1:0]   wgt_addr,
  input  wire [128*N-1:0]  wgt_data,
  output wire              acc_a_en, output wire [63:0] acc_a_we, output wire [DW-1:0] acc_a_addr,
  output wire [32*N-1:0]   acc_a_din, input wire [32*N-1:0] acc_a_dout,
  output wire              acc_b_en, output wire [63:0] acc_b_we, output wire [DW-1:0] acc_b_addr,
  output wire [32*N-1:0]   acc_b_din, input wire [32*N-1:0] acc_b_dout,
  output wire              out_a_en, output wire [15:0] out_a_we, output wire [DW-1:0] out_a_addr,
  output wire [8*N-1:0]    out_a_din
);
  // ---------------- phase: pe = 1 in the clk_f cycle before a clk_s edge ----------------
  reg xs_ts = 1'b0;                        // clk_s toggle
  always @(posedge clk_s) xs_ts <= !xs_ts;
  (* ASYNC_REG = "false" *) reg ph1 = 1'b0, ph2 = 1'b0;   // ph1 samples xs_ts on the clk_f edge between two clk_s edges
  always @(posedge clk_f) begin ph1 <= xs_ts; ph2 <= ph1; end
  (* max_fanout = 32 *) reg pe = 1'b0;
  always @(posedge clk_f) pe <= ph1 == ph2;   // ph1 just changed (mid edge) -> the next cycle ends on a clk_s edge
  // (ph1 changes on the mid edges; ph1 != ph2 in the cycle after a mid edge, so the registered pe is 1 one cycle later:
  //  pe <= (ph1 == ph2) is 1 in that cycle; see tb_gemm_2clk.sv for the check against clk_s)

  // reset: rstn (clk_s) taken on a pe edge, then two more clk_f stages
  reg xs_rn = 1'b0, rn1 = 1'b0, rn2 = 1'b0;
  always @(posedge clk_f) begin
    if (pe) xs_rn <= rstn;
    rn1 <= xs_rn; rn2 <= rn1;
  end
  wire rst = !rn2;

  // ---------------- instruction: clk_s -> clk_f ----------------
  reg            xs_irdy;                  // s_insn_tready as clk_s sees it (moves on pe edges only)
  reg            ibv;
  reg [IW-1:0]   xs_ib;
  wire           ix_ready;
  wire           ib_take = ibv && ix_ready;
  always @(posedge clk_f) begin
    if (rst) begin ibv <= 1'b0; xs_irdy <= 1'b0; end
    else begin
      if (pe && s_insn_tvalid && xs_irdy) begin xs_ib <= s_insn_tdata; ibv <= 1'b1; end
      else if (ib_take) ibv <= 1'b0;
      if (pe) xs_irdy <= !(ibv && !ib_take) && !(s_insn_tvalid && xs_irdy);
    end
  end
  assign s_insn_tready = xs_irdy;

  // ---------------- uop memory: A clk_s write, B clk_f read (latency 2) ----------------
  (* ram_style = "block", cascade_height = 1 *) reg [63:0] um [0:(1<<UA)-1];
  always @(posedge clk_s) if (uw_en) um[uw_addr] <= uw_data;
  wire [UA-1:0] ur_addr; wire ur_en;
  reg  [63:0]   ur1, ur2;
  always @(posedge clk_f) begin ur1 <= um[ur_addr]; ur2 <= ur1; end

  // ---------------- expander and gemm_sa ----------------
  localparam OW = DW + SW + WW + 32;
  wire [OW-1:0] su_d; wire su_v, su_r, x_busy, g_busy;
  sa_uexp #(.DW(DW), .SW(SW), .WW(WW), .UA(UA), .IT(IT), .U_RD(2)) uexp (
    .clk(clk_f), .rst(rst), .s_insn_tdata(xs_ib), .s_insn_tvalid(ibv), .s_insn_tready(ix_ready),
    .uop_addr(ur_addr), .uop_en(ur_en), .uop_data(ur2),
    .m_uop_tdata(su_d), .m_uop_tvalid(su_v), .m_uop_tready(su_r), .busy(x_busy));

  wire d_v, l_v, s_v;
  wire inp_en; wire [N-1:0] wgt_en;
  wire acc_rd_en, acc_wr_en, out_wr_en;
  wire [DW-1:0] acc_rd_addr, acc_wr_addr, out_wr_addr;
  wire [32*N-1:0] acc_wr_data;
  wire [8*N-1:0] out_wr_data;
  gemm_sa #(.N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(L_RD), .DWU(DWU)) sa (
    .clk(clk_f), .rstn(!rst), .s_uop_tdata(DWU ? su_d : {2'b00, su_d[OW-3:0]}), .s_uop_tvalid(su_v), .s_uop_tready(su_r),
    .s_bb_tdata({DW{1'b0}}), .s_bb_tvalid(1'b0),   //#### JO: BF unused (2026-12-12)
    .m_done_tdata(), .m_done_tvalid(d_v), .m_done_tready(1'b1),
    .m_g2l_tvalid(l_v), .m_g2l_tready(1'b1), .m_g2s_tvalid(s_v), .m_g2s_tready(1'b1),
    .inp_en(inp_en), .inp_addr(inp_addr), .inp_data(inp_data), .wgt_en(wgt_en), .wgt_addr(wgt_addr), .wgt_data(wgt_data),
    .acc_rd_en(acc_rd_en), .acc_rd_addr(acc_rd_addr), .acc_rd_data(acc_a_dout),
    .acc_wr_en(acc_wr_en), .acc_wr_addr(acc_wr_addr), .acc_wr_data(acc_wr_data),
    .out_wr_en(out_wr_en), .out_wr_addr(out_wr_addr), .out_wr_data(out_wr_data), .busy(g_busy));

  // ---------------- done / tokens: clk_f -> clk_s (counters, handed over on pe edges) ----------------
  // gemm_sa pushes them with tready 1 (at most one each per cycle); the clk_s side pops one per clk_s cycle
  reg [7:0] dc, lc, sc;
  reg xs_dv, xs_lv, xs_sv;
  wire dpop = pe && xs_dv && m_done_tready;
  wire lpop = pe && xs_lv && m_g2l_tready;
  wire spop = pe && xs_sv && m_g2s_tready;
  wire [7:0] dc_n = dc + d_v - dpop, lc_n = lc + l_v - lpop, sc_n = sc + s_v - spop;
  always @(posedge clk_f) begin
    if (rst) begin dc <= 0; lc <= 0; sc <= 0; xs_dv <= 0; xs_lv <= 0; xs_sv <= 0; end
    else begin
      dc <= dc_n; lc <= lc_n; sc <= sc_n;
      if (pe) begin xs_dv <= dc_n != 0; xs_lv <= lc_n != 0; xs_sv <= sc_n != 0; end
    end
  end
  assign m_done_tvalid = xs_dv;
  assign m_g2l_tvalid = xs_lv;
  assign m_g2s_tvalid = xs_sv;

  // ---------------- acc / out ports ----------------
  // sel: gemm_sa or the expander has work (registered, as gemm_sa_bd). The clk_s side only touches acc / out after it has
  // read the done of every instruction it sent, so sel is 0 by then (done is counted one cycle after gemm_sa's last write
  // and reaches clk_s on a later pe edge)
  (* max_fanout = 16 *) reg sel;   // #### 64 -> 16 (2026-12-02: sel -> acc / out BRAM pins -0.07 ns at 600 MHz OOC)
  // #### JO changed (2026-12-02): two stages (busy is a wide OR; busy -> sel -0.093 ns at 600 MHz OOC). Still safe: gemm_sa's
  // first acc access is >= 35 cycles after its first step, the clk_s side's first access >= 4 clk_f cycles after the done
  reg busy_r;
  always @(posedge clk_f) begin busy_r <= !rst && (g_busy || x_busy || ibv); sel <= !rst && busy_r; end
  assign acc_a_en   = sel ? 1'b1 : hls_acc_a_en && pe;
  assign acc_a_we   = sel ? 64'd0 : hls_acc_a_we;
  assign acc_a_addr = sel ? acc_rd_addr : hls_acc_a_addr;
  assign acc_a_din  = hls_acc_a_din;
  assign hls_acc_a_dout = acc_a_dout;
  assign acc_b_en   = sel ? acc_wr_en : hls_acc_b_en && pe;
  assign acc_b_we   = sel ? {64{acc_wr_en}} : hls_acc_b_we;
  assign acc_b_addr = sel ? acc_wr_addr : hls_acc_b_addr;
  assign acc_b_din  = sel ? acc_wr_data : hls_acc_b_din;
  assign hls_acc_b_dout = acc_b_dout;
  assign out_a_en   = sel ? out_wr_en : hls_out_en && pe;
  assign out_a_we   = sel ? {16{out_wr_en}} : hls_out_we;
  assign out_a_addr = sel ? out_wr_addr : hls_out_addr;
  assign out_a_din  = sel ? out_wr_data : hls_out_din;
  assign hls_out_dout = 0;     // out is written by compute, read by store (port B)
endmodule
