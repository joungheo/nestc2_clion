// #### JO added (2026-12-02, GEMM on its own clock, docs/evta_gemm_2clk.md §5): gemm_2clk (gemm_sa + sa_uexp + uop memory
// on clk_f = 2 x clk_s) with the EVTA's buffers, for an out-of-context place and route (ooc_gemm_2clk_sync.tcl).
//   inp / wgt: port A clk_s (load writes), port B clk_f (GEMM reads). acc: both ports clk_f (GEMM RMW, or the HLS ports
//   gated by pe). out: port A clk_f (GEMM / HLS writes), port B clk_s (store reads).
//   The clk_s side (HLS compute's acc / out ports, instructions, done / tokens, load / store ports) are registered top ports.
// Memories as blk_mem_gen in the block design: read latency 2, output register only moves while EN is 1, byte writes.
`timescale 1ns / 1ps
module ooc_bram_be #(parameter AW = 12, parameter W = 128, parameter CA = 0, parameter CB = 0) (
  input  wire              clka, input wire a_en, input wire [W/8-1:0] a_we, input wire [AW-1:0] a_addr,
  input  wire [W-1:0]      a_din, output reg [W-1:0] a_dout,
  input  wire              clkb, input wire b_en, input wire [W/8-1:0] b_we, input wire [AW-1:0] b_addr,
  input  wire [W-1:0]      b_din, output reg [W-1:0] b_dout
);
  (* ram_style = "block", cascade_height = 1 *) reg [W-1:0] m [0:(1<<AW)-1];
  reg [W-1:0] ra, rb;
  integer i;
  always @(posedge clka) if (a_en) begin
    ra <= m[a_addr];
    for (i = 0; i < W / 8; i = i + 1) if (a_we[i]) m[a_addr][8*i +: 8] <= a_din[8*i +: 8];
    a_dout <= ra;
  end
  always @(posedge clkb) if (b_en) begin
    rb <= m[b_addr];
    for (i = 0; i < W / 8; i = i + 1) if (b_we[i]) m[b_addr][8*i +: 8] <= b_din[8*i +: 8];
    b_dout <= rb;
  end
endmodule

module ooc_gemm_2clk_sync #(
  parameter DWU = 1,
  parameter N = 16, DW = 12, SW = 12, WW = 11, UA = 13, IT = 14,
  parameter IW = UA + (UA + 1) + 2 * IT + 2 * DW + 2 * SW + 2 * WW + 29
) (
  input  wire              clk_f,
  input  wire              clk_s,
  input  wire              rstn,
  input  wire [IW-1:0]     s_insn_tdata, input wire s_insn_tvalid, output reg s_insn_tready,
  output reg               m_done_tvalid, m_g2l_tvalid, m_g2s_tvalid,
  input  wire              m_done_tready, m_g2l_tready, m_g2s_tready,
  input  wire              uw_en, input wire [UA-1:0] uw_addr, input wire [63:0] uw_data,
  input  wire              ha_en, input wire [63:0] ha_we, input wire [DW-1:0] ha_addr, input wire [511:0] ha_din,
  input  wire              hb_en, input wire [63:0] hb_we, input wire [DW-1:0] hb_addr, input wire [511:0] hb_din,
  output reg  [511:0]      ha_dout, hb_dout,
  input  wire              ho_en, input wire [15:0] ho_we, input wire [DW-1:0] ho_addr, input wire [127:0] ho_din,
  input  wire              li_en, input wire [SW-1:0] li_addr, input wire [127:0] li_data,
  input  wire [N-1:0]      lw_en, input wire [WW-1:0] lw_addr, input wire [127:0] lw_data,
  input  wire              so_en, input wire [DW-1:0] so_addr, output reg [127:0] so_dout
);
  // clk_s registers in front of / behind every top port (the HLS / load / store registers)
  reg rn; reg [IW-1:0] it; reg iv; reg dr, lr, sr;
  reg u_e; reg [UA-1:0] u_a; reg [63:0] u_d;
  reg a_e, b_e, o_e; reg [63:0] a_w, b_w; reg [15:0] o_w; reg [DW-1:0] a_a, b_a, o_a; reg [511:0] a_d, b_d; reg [127:0] o_d;
  reg li_e; reg [SW-1:0] li_a; reg [127:0] li_d; reg [N-1:0] lw_e; reg [WW-1:0] lw_a; reg [127:0] lw_d;
  reg so_e; reg [DW-1:0] so_a;
  wire ir, dv, lv, sv; wire [511:0] a_q, b_q; wire [127:0] so_q;
  always @(posedge clk_s) begin
    rn <= rstn; it <= s_insn_tdata; iv <= s_insn_tvalid; dr <= m_done_tready; lr <= m_g2l_tready; sr <= m_g2s_tready;
    u_e <= uw_en; u_a <= uw_addr; u_d <= uw_data;
    a_e <= ha_en; a_w <= ha_we; a_a <= ha_addr; a_d <= ha_din; b_e <= hb_en; b_w <= hb_we; b_a <= hb_addr; b_d <= hb_din;
    o_e <= ho_en; o_w <= ho_we; o_a <= ho_addr; o_d <= ho_din;
    li_e <= li_en; li_a <= li_addr; li_d <= li_data; lw_e <= lw_en; lw_a <= lw_addr; lw_d <= lw_data;
    so_e <= so_en; so_a <= so_addr;
    s_insn_tready <= ir; m_done_tvalid <= dv; m_g2l_tvalid <= lv; m_g2s_tvalid <= sv;
    ha_dout <= a_q; hb_dout <= b_q; so_dout <= so_q;
  end

  wire [SW-1:0] inp_addr; wire [127:0] inp_data;
  wire [WW*N-1:0] wgt_addr; wire [128*N-1:0] wgt_data;
  wire aa_en, ab_en, oa_en; wire [63:0] aa_we, ab_we; wire [15:0] oa_we; wire [DW-1:0] aa_addr, ab_addr, oa_addr;
  wire [511:0] aa_din, ab_din, aa_dout, ab_dout; wire [127:0] oa_din;

  gemm_2clk #(.N(N), .DW(DW), .SW(SW), .WW(WW), .DWU(DWU), .UA(UA), .IT(IT)) g (
    .clk_f(clk_f), .clk_s(clk_s), .rstn(rn),
    .s_insn_tdata(it), .s_insn_tvalid(iv), .s_insn_tready(ir),
    .m_done_tvalid(dv), .m_done_tready(dr), .m_g2l_tvalid(lv), .m_g2l_tready(lr), .m_g2s_tvalid(sv), .m_g2s_tready(sr),
    .uw_en(u_e), .uw_addr(u_a), .uw_data(u_d),
    .hls_acc_a_en(a_e), .hls_acc_a_we(a_w), .hls_acc_a_addr(a_a), .hls_acc_a_din(a_d), .hls_acc_a_dout(a_q),
    .hls_acc_b_en(b_e), .hls_acc_b_we(b_w), .hls_acc_b_addr(b_a), .hls_acc_b_din(b_d), .hls_acc_b_dout(b_q),
    .hls_out_en(o_e), .hls_out_we(o_w), .hls_out_addr(o_a), .hls_out_din(o_d), .hls_out_dout(),
    .inp_addr(inp_addr), .inp_data(inp_data), .wgt_addr(wgt_addr), .wgt_data(wgt_data),
    .acc_a_en(aa_en), .acc_a_we(aa_we), .acc_a_addr(aa_addr), .acc_a_din(aa_din), .acc_a_dout(aa_dout),
    .acc_b_en(ab_en), .acc_b_we(ab_we), .acc_b_addr(ab_addr), .acc_b_din(ab_din), .acc_b_dout(ab_dout),
    .out_a_en(oa_en), .out_a_we(oa_we), .out_a_addr(oa_addr), .out_a_din(oa_din));

  genvar j;
  generate
    for (j = 0; j < N; j = j + 1) begin : wgt
      ooc_bram_be #(.AW(WW), .W(128)) m (
        .clka(clk_s), .a_en(lw_e[j]), .a_we({16{1'b1}}), .a_addr(lw_a), .a_din(lw_d), .a_dout(),
        .clkb(clk_f), .b_en(1'b1), .b_we(16'd0), .b_addr(wgt_addr[WW*j +: WW]), .b_din(128'd0), .b_dout(wgt_data[128*j +: 128]));
    end
  endgenerate
  ooc_bram_be #(.AW(SW), .W(128)) inp (
    .clka(clk_s), .a_en(li_e), .a_we({16{1'b1}}), .a_addr(li_a), .a_din(li_d), .a_dout(),
    .clkb(clk_f), .b_en(1'b1), .b_we(16'd0), .b_addr(inp_addr), .b_din(128'd0), .b_dout(inp_data));
  ooc_bram_be #(.AW(DW), .W(512)) acc (
    .clka(clk_f), .a_en(aa_en), .a_we(aa_we), .a_addr(aa_addr), .a_din(aa_din), .a_dout(aa_dout),
    .clkb(clk_f), .b_en(ab_en), .b_we(ab_we), .b_addr(ab_addr), .b_din(ab_din), .b_dout(ab_dout));
  ooc_bram_be #(.AW(DW), .W(128)) out (
    .clka(clk_f), .a_en(oa_en), .a_we(oa_we), .a_addr(oa_addr), .a_din(oa_din), .a_dout(),
    .clkb(clk_s), .b_en(so_e), .b_we(16'd0), .b_addr(so_a), .b_din(128'd0), .b_dout(so_q));
endmodule
