// #### JO added (2026-12-02, GEMM clock study, docs/evta_gemm_2clk.md): gemm_sa (PX 0, DWU) with its memories in two clock
// domains, for an out-of-context place and route: is the GEMM unit fast enough on its own clock (600-640 MHz) when the BRAMs
// are the clock crossing (true dual port, one port per clock)?
//   clk_f (GEMM): gemm_sa, inp / wgt port B (GEMM read), acc ports A / B (RMW read / write), out port A (GEMM write)
//   clk_s (the rest of the EVTA, 400 MHz): inp / wgt port A (LOAD write), out port B (STORE read)
// Not here (next steps): the uop loop expander on clk_f (the uops come in on registered ports of clk_f), the HLS compute's
// acc ports (ALU, acc LOAD: both acc ports are the GEMM's here), the token / done crossing.
// Memories inferred (READ_FIRST, latency 2 = BRAM output register). Sizes as 16/16/19/18: inp 4096 x 128, wgt 16 x 2048 x 128,
// acc 4096 x 512, out 4096 x 128.
`timescale 1ns / 1ps
module ooc_bram2 #(parameter AW = 12, parameter W = 128, parameter CH = 0) (
  input  wire          clka,
  input  wire          a_en, a_we, input wire [AW-1:0] a_addr, input wire [W-1:0] a_din, output reg [W-1:0] a_dout,
  input  wire          clkb,
  input  wire          b_en, b_we, input wire [AW-1:0] b_addr, input wire [W-1:0] b_din, output reg [W-1:0] b_dout
);
  // CH 1: cascade_height 1 (2026-12-02: without it the 4096-deep memories were 4 RAMB36 chained on CASDOUT, -0.212 ns at
  // 640 MHz on the cascade alone; a RAMB36 holds 4096 x 9 by itself)
  reg [W-1:0] ra, rb;
  generate if (CH) begin : g_ch
  (* ram_style = "block", cascade_height = 1 *) reg [W-1:0] m [0:(1<<AW)-1];
  always @(posedge clka) begin
    if (a_en) begin ra <= m[a_addr]; if (a_we) m[a_addr] <= a_din; end
    a_dout <= ra;
  end
  always @(posedge clkb) begin
    if (b_en) begin rb <= m[b_addr]; if (b_we) m[b_addr] <= b_din; end
    b_dout <= rb;
  end
  end else begin : g_nch
  (* ram_style = "block" *) reg [W-1:0] m [0:(1<<AW)-1];
  always @(posedge clka) begin
    if (a_en) begin ra <= m[a_addr]; if (a_we) m[a_addr] <= a_din; end
    a_dout <= ra;
  end
  always @(posedge clkb) begin
    if (b_en) begin rb <= m[b_addr]; if (b_we) m[b_addr] <= b_din; end
    b_dout <= rb;
  end
  end endgenerate
endmodule

module ooc_gemm_2clk #(
  parameter DWU = 1,
  parameter CH = 1,    // cascade_height 1 on the memories
  parameter N = 16, DW = 12, SW = 12, WW = 11, L_RD = 2,
  parameter UWD = DW + SW + WW + 32
) (
  input  wire              clk_f,
  input  wire              clk_s,
  input  wire              rstn,
  // clk_f: uops (later from the loop expander), done / tokens
  input  wire [UWD-1:0]    s_uop_tdata,
  input  wire              s_uop_tvalid,
  output reg               s_uop_tready,
  output reg               m_done_tvalid, m_g2l_tvalid, m_g2s_tvalid,
  // clk_s: LOAD writes, STORE reads
  input  wire              li_en, input wire [SW-1:0] li_addr, input wire [127:0] li_data,
  input  wire [N-1:0]      lw_en, input wire [WW-1:0] lw_addr, input wire [127:0] lw_data,
  input  wire              so_en, input wire [DW-1:0] so_addr, output reg [127:0] so_dout
);
  // registered top inputs, each in its domain
  reg [UWD-1:0] u_d; reg u_v, rn;
  always @(posedge clk_f) begin u_d <= s_uop_tdata; u_v <= s_uop_tvalid; rn <= rstn; end
  reg li_e; reg [SW-1:0] li_a; reg [127:0] li_d;
  reg [N-1:0] lw_e; reg [WW-1:0] lw_a; reg [127:0] lw_d;
  reg so_e; reg [DW-1:0] so_a; wire [127:0] so_do;
  always @(posedge clk_s) begin
    li_e <= li_en; li_a <= li_addr; li_d <= li_data; lw_e <= lw_en; lw_a <= lw_addr; lw_d <= lw_data;
    so_e <= so_en; so_a <= so_addr; so_dout <= so_do;
  end

  wire u_r, d_v, g2l_v, g2s_v, busy;
  wire [7:0] d_d;
  wire inp_en, acc_rd_en, acc_wr_en, out_wr_en;
  wire [SW-1:0] inp_addr;
  wire [DW-1:0] acc_rd_addr, acc_wr_addr, out_wr_addr;
  wire [127:0] inp_data, out_wr_data;
  wire [511:0] acc_rd_data, acc_wr_data;
  wire [N-1:0] wgt_en; wire [WW*N-1:0] wgt_addr; wire [128*N-1:0] wgt_data;

  gemm_sa #(.N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(L_RD), .DWU(DWU)) sa (
    .clk(clk_f), .rstn(rn), .s_uop_tdata(u_d), .s_uop_tvalid(u_v), .s_uop_tready(u_r),
    .m_done_tdata(d_d), .m_done_tvalid(d_v), .m_done_tready(1'b1),
    .m_g2l_tvalid(g2l_v), .m_g2l_tready(1'b1), .m_g2s_tvalid(g2s_v), .m_g2s_tready(1'b1),
    .inp_en(inp_en), .inp_addr(inp_addr), .inp_data(inp_data), .wgt_en(wgt_en), .wgt_addr(wgt_addr), .wgt_data(wgt_data),
    .acc_rd_en(acc_rd_en), .acc_rd_addr(acc_rd_addr), .acc_rd_data(acc_rd_data),
    .acc_wr_en(acc_wr_en), .acc_wr_addr(acc_wr_addr), .acc_wr_data(acc_wr_data),
    .out_wr_en(out_wr_en), .out_wr_addr(out_wr_addr), .out_wr_data(out_wr_data), .busy(busy));
  always @(posedge clk_f) begin
    s_uop_tready <= u_r; m_done_tvalid <= d_v; m_g2l_tvalid <= g2l_v; m_g2s_tvalid <= g2s_v;
  end

  genvar j;
  generate
    for (j = 0; j < N; j = j + 1) begin : wgt
      ooc_bram2 #(.AW(WW), .W(128), .CH(CH)) m (
        .clka(clk_s), .a_en(lw_e[j]), .a_we(1'b1), .a_addr(lw_a), .a_din(lw_d), .a_dout(),
        .clkb(clk_f), .b_en(1'b1), .b_we(1'b0), .b_addr(wgt_addr[WW*j +: WW]), .b_din(128'd0), .b_dout(wgt_data[128*j +: 128]));
    end
  endgenerate
  ooc_bram2 #(.AW(SW), .W(128), .CH(CH)) inp (
    .clka(clk_s), .a_en(li_e), .a_we(1'b1), .a_addr(li_a), .a_din(li_d), .a_dout(),
    .clkb(clk_f), .b_en(1'b1), .b_we(1'b0), .b_addr(inp_addr), .b_din(128'd0), .b_dout(inp_data));
  ooc_bram2 #(.AW(DW), .W(512), .CH(CH)) acc (
    .clka(clk_f), .a_en(1'b1), .a_we(1'b0), .a_addr(acc_rd_addr), .a_din(512'd0), .a_dout(acc_rd_data),
    .clkb(clk_f), .b_en(acc_wr_en), .b_we(1'b1), .b_addr(acc_wr_addr), .b_din(acc_wr_data), .b_dout());
  ooc_bram2 #(.AW(DW), .W(128), .CH(CH)) out (
    .clka(clk_f), .a_en(out_wr_en), .a_we(1'b1), .a_addr(out_wr_addr), .a_din(out_wr_data), .a_dout(),
    .clkb(clk_s), .b_en(so_e), .b_we(1'b0), .b_addr(so_a), .b_din(128'd0), .b_dout(so_do));
endmodule
