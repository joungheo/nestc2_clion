// #### JO added (2026-10-27, systolic Phase D, docs/evta_systolic_design.md): RTL GEMM unit of the EVTA compute module.
// The HLS compute streams one uop per GEMM step ({last, reset, wgt, src, dst}, final addresses) and keeps going; this
// unit computes acc[dst] += inp[src] . wgt[wgt]^T on a 16 x 16 weight-stationary DSP48E2 array and writes acc and out
// exactly as vta.cc gemm() does. One done token per GEMM instruction (uop with last) goes back on m_done.
// busy: uops queued or in flight (acc_mem / out_mem port muxes select this unit while it is 1).
// #### JO changed (2026-11-24, docs/evta_dw_unit.md 4): DWU = 1 adds sa_dw (depthwise window mode, uop bits dw / emit);
// its row replaces the array's for dw steps. DWU = 0 is the unit as before.
// #### JO changed (2026-12-07, 32 x 16 GEMM, docs/evta_gemm_2clk.md §10.8): K2 = 1: inp entries of 32 channels (256 bit) and a
// second 16 x 16 array for the upper 16: uop {kp, wgt2} on top, acc[dst] += inp[src].lo . wgt[wgt]^T + kp * inp[src].hi .
// wgt[wgt2]^T. The two rows are added in one register stage (PW + 1 bits to the RMW). Unpaired steps feed x = 0 to the
// second array. Bit-exact with two 16 x 16 steps: int32 addition is associative.
`timescale 1ns / 1ps
module gemm_sa #(
  parameter N = 16,
  parameter DW = 12, SW = 12, WW = 11,
  parameter L_RD = 2,                 // inp/wgt read latency; acc read latency is 2
  parameter PW = 20,
  parameter DWU = 0,
  parameter K2 = 0,
  parameter UOW = DW + SW + WW + 32 + (K2 ? WW + 1 : 0)
) (
  input  wire                 clk,
  input  wire                 rstn,
  input  wire [UOW-1:0]       s_uop_tdata,   // {emit, dw, rq, bias, g2s, g2l, first, last, reset, wgt, src, dst} (#### JO 2026-11-04: + bias, rq; 11-24: + dw, emit)
  input  wire                 s_uop_tvalid,
  output wire                 s_uop_tready,
  output wire [7:0]           m_done_tdata,
  output wire                 m_done_tvalid,
  input  wire                 m_done_tready,
  // dependence tokens of finished GEMM instructions (to the g2l / g2s queues, merged with compute's in gemm_sa_bd)
  output wire                 m_g2l_tvalid,
  input  wire                 m_g2l_tready,
  output wire                 m_g2s_tvalid,
  input  wire                 m_g2s_tready,
  output wire                 inp_en,
  output wire [SW-1:0]        inp_addr,
  input  wire [8*N*(1+K2)-1:0] inp_data,     // #### JO changed (2026-12-07): K2: 32 channels, the upper 16 for the second array
  output wire [N-1:0]         wgt_en,
  output wire [WW*N-1:0]      wgt_addr,
  input  wire [128*N-1:0]     wgt_data,
  output wire                 acc_rd_en,
  output wire [DW-1:0]        acc_rd_addr,
  input  wire [32*N-1:0]      acc_rd_data,
  output wire                 acc_wr_en,
  output wire [DW-1:0]        acc_wr_addr,
  output wire [32*N-1:0]      acc_wr_data,
  output wire                 out_wr_en,
  output wire [DW-1:0]        out_wr_addr,
  output wire [8*N-1:0]       out_wr_data,
  output wire                 busy
);
  reg rst;
  always @(posedge clk) rst <= !rstn;

  wire flag, go, tv, tz, tl, idle, done, rbusy;
  wire tb;              // #### JO added (2026-11-04): bias reset row, with its src
  wire [SW-1:0] ts;
  wire [23:0] trq;      // #### JO added (2026-11-04): requantize of the out writes {hi, lo, shift, round, en}
  wire [1:0] tk, dtok;
  wire [DW-1:0] td;
  //wire [PW*N-1:0] row, arow, drow;
  localparam PR = PW + K2;                     // #### JO (2026-12-07): the row width to the RMW
  wire [PR*N-1:0] row;
  wire [PW*N-1:0] arow, drow;
  wire dv, tdw, tdw_e, kp;

  sa_ctrl #(.N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(L_RD), .DWU(DWU), .K2(K2)) ctrl (
    .clk(clk), .rst(rst),
    .s_uop_tdata(s_uop_tdata), .s_uop_tvalid(s_uop_tvalid), .s_uop_tready(s_uop_tready),
    .inp_en(inp_en), .inp_addr(inp_addr), .wgt_en(wgt_en), .wgt_addr(wgt_addr),
    .arr_flag(flag), .arr_go(go), .arr_dv(dv), .arr_kp(kp), .tag_dw(tdw), .tag_dw_e(tdw_e),
    .tag_valid(tv), .tag_dst(td), .tag_reset(tz), .tag_bias(tb), .tag_src(ts), .tag_rq(trq), .tag_last(tl), .tag_tok(tk), .idle(idle));

  sa_array #(.N(N), .PW(PW)) array (
    .clk(clk), .rst(rst), .x_in(inp_data[8*N-1:0]), .f_in(flag), .go(go), .wd(wgt_data), .row_out(arow));

  wire [PW*N-1:0] row1;
  generate
    if (DWU) begin : g_dw
      sa_dw #(.N(N), .PW(PW)) dwu (
        .clk(clk), .rst(rst), .x_in(inp_data[8*N-1:0]), .f_in(flag), .dv(dv), .go(go), .wd(wgt_data), .row_out(drow));
      assign row1 = (K2 ? tdw_e : tdw) ? drow : arow;
    end else begin : g_nodw
      assign drow = 0;
      assign row1 = arow;
    end
    //#### JO added (2026-12-07, K2): the second array (go one cycle later: its banks are read one cycle after the first's),
    //#### x = 0 on unpaired steps; its row is in the same cycle as the first's, both added in a register (the tag is one
    //#### cycle later, sa_ctrl TD)
    if (K2) begin : g_k2
      reg go2 = 1'b0;
      always @(posedge clk) go2 <= rst ? 1'b0 : go;
      wire [PW*N-1:0] brow;
      sa_array #(.N(N), .PW(PW)) array2 (
        .clk(clk), .rst(rst), .x_in(kp ? inp_data[8*N*(1+K2)-1 -: 8*N] : {8*N{1'b0}}), .f_in(flag), .go(go2), .wd(wgt_data), .row_out(brow));
      reg [PR*N-1:0] rs;
      integer c;
      always @(posedge clk)
        for (c = 0; c < N; c = c + 1)
          rs[PR*c +: PR] <= $signed(row1[PW*c +: PW]) + $signed(brow[PW*c +: PW]);
      assign row = rs;
    end else begin : g_k1
      assign row = row1;
    end
  endgenerate

  sa_rmw #(.N(N), .PW(PR), .DW(DW)) rmw (
    .clk(clk), .rst(rst), .row(row), .tag_valid(tv), .tag_dst(td), .tag_reset(tz), .tag_bias(tb), .tag_src(ts[DW-1:0]), .tag_rq(trq), .tag_last(tl), .tag_tok(tk),
    .acc_rd_en(acc_rd_en), .acc_rd_addr(acc_rd_addr), .acc_rd_data(acc_rd_data),
    .acc_wr_en(acc_wr_en), .acc_wr_addr(acc_wr_addr), .acc_wr_data(acc_wr_data),
    .out_wr_en(out_wr_en), .out_wr_addr(out_wr_addr), .out_wr_data(out_wr_data),
    .done(done), .done_tok(dtok), .busy(rbusy));

  // done tokens (the HLS side may read them late)
  reg [7:0] ndone;
  always @(posedge clk)
    if (rst) ndone <= 0;
    else ndone <= ndone + done - (m_done_tvalid && m_done_tready);
  assign m_done_tvalid = ndone != 0;
  assign m_done_tdata  = 8'd1;
  // tokens: counters (a token is only a count)
  reg [7:0] ng2l, ng2s;
  always @(posedge clk)
    if (rst) begin ng2l <= 0; ng2s <= 0; end
    else begin
      ng2l <= ng2l + dtok[0] - (m_g2l_tvalid && m_g2l_tready);
      ng2s <= ng2s + dtok[1] - (m_g2s_tvalid && m_g2s_tready);
    end
  assign m_g2l_tvalid = ng2l != 0;
  assign m_g2s_tvalid = ng2s != 0;
  assign busy = !idle || rbusy;
endmodule
