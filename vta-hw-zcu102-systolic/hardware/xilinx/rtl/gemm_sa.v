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
// #### JO changed (2026-12-07, 32 x 32 GEMM, docs/evta_gemm_2clk.md §10.9): O2 = 1 (needs K2): acc / out in two halves (index bit
// DW-1), each with its own sa_rmw and ports (acc_rd / acc_wr / out_wr = half 0, acc1_* / out1_* = half 1; addresses without
// bit DW-1). Two more arrays (go two / three cycles later) take wgt ^ H, wgt2 ^ H (sa_ctrl) and form the row of kernel k + 1
// for half 1. uop op (on top): a paired step writes both halves at dst (bit DW-1 ignored); an unpaired step gives the same
// weights to both array pairs, and only the half of dst bit DW-1 is written. A bias row reads src in the half it writes.
// The rows go straight to their halves: no row mux.
// #### JO changed (2026-12-07, 2b, docs/evta_gemm_2clk.md §10.10): PK = 1 (needs O2): the four 16 x 16 arrays become two packed ones
// (sa_array_pk SPLIT: each DSP takes the weight pair (kernel k, k + 1) of one input channel, lanes 19 bits apart; weights must be
// -127..127). Array A takes inp.lo, B inp.hi (kp); low lanes -> half 0, high lanes -> half 1. The row is one cycle later (the lane
// split), the dw row is delayed to match (sa_ctrl PK).
// #### JO changed (2026-12-09, 32-channel depthwise, docs/evta_gemm_32x32.md §6): DW2 = 1 (with DWU, K2, O2): a second sa_dw takes inp.hi and
// wgt2 (go one cycle later, as the second array). A dw step with op writes both halves at dst: half 0 the window of inp.lo x wgt,
// half 1 the window of inp.hi x wgt2 (two channel blocks per step). A dw step without op is as before (sa_dw over inp.lo, wgt,
// into the half of dst bit DW-1). kp is 0 on dw steps (the second array gets x = 0).
`timescale 1ns / 1ps
module gemm_sa #(
  parameter N = 16,
  parameter DW = 12, SW = 12, WW = 11,
  parameter L_RD = 2,                 // inp/wgt read latency; acc read latency is 2
  parameter PW = 20,
  parameter DWU = 0,
  parameter K2 = 0,
  parameter O2 = 0,                   // #### JO added (2026-12-07): 32 x 32 (needs K2)
  parameter PK = 0,                   // #### JO added (2026-12-07, 2b): O2 by DSP packing (needs O2)
  parameter DW2 = 0,                  // #### JO added (2026-12-09): two depthwise channel blocks per step (needs DWU, O2)
  parameter GRQA = 0,                 // #### JO added (2026-12-11): rq round 3 also writes acc (sa_rmw GRQA)
  //#### JO added (2026-12-12, out pages, docs/resnet50_optimization.md §5.17): OPG = 1 (needs O2): the step's top bit is the out page;
  //#### it goes into bit DW-1 of the half's address (always 0 before): the out halves are 2 x 2^(DW-1) deep (gemm_2clk_bd), the acc
  //#### halves ignore that bit, sa_rmw compares without it (OPG)
  parameter OPG = 0,
  //#### JO added (2026-12-12, bias fold, docs/resnet50_optimization.md §5.18): BF = 1: a step with bf adds its row to acc[baddr] (in the
  //#### half it writes) instead of acc[dst] (sa_rmw reads baddr, as for a bias row, and keeps the row)
  parameter BF = 0,
  parameter NR = 0,                   // #### JO added (2026-12-12): newrun on top of the step (sa_uexp / sa_ctrl NR)
  parameter UOW = DW + SW + WW + 32 + (K2 ? WW + 1 : 0) + O2 + OPG + BF * 2 + NR
) (
  input  wire                 clk,
  input  wire                 rstn,
  input  wire [UOW-1:0]       s_uop_tdata,   // {emit, dw, rq, bias, g2s, g2l, first, last, reset, wgt, src, dst} (#### JO 2026-11-04: + bias, rq; 11-24: + dw, emit)
  input  wire                 s_uop_tvalid,
  output wire                 s_uop_tready,
  input  wire [DW-1:0]        s_bb_tdata,    // #### JO added (2026-12-12, BF): bias_base of each bias_add instruction (sa_uexp m_bb)
  input  wire                 s_bb_tvalid,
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
  // #### JO added (2026-12-07, O2): half 1 of acc / out (O2 = 0: not driven)
  output wire                 acc1_rd_en,
  output wire [DW-1:0]        acc1_rd_addr,
  input  wire [32*N-1:0]      acc1_rd_data,
  output wire                 acc1_wr_en,
  output wire [DW-1:0]        acc1_wr_addr,
  output wire [32*N-1:0]      acc1_wr_data,
  output wire                 out1_wr_en,
  output wire [DW-1:0]        out1_wr_addr,
  output wire [8*N-1:0]       out1_wr_data,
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
  wire top;                                    // #### JO added (2026-12-07, O2)
  wire tpg;                                    // #### JO added (2026-12-12, OPG)
  wire tbf;                                    // #### JO added (2026-12-12, BF)
  wire [DW-1:0] tba, tra;
  wire tdw_e2;                                 // #### JO added (2026-12-07, 2b)
  wire top_e, top_e3;                          // #### JO added (2026-12-09, DW2)
  wire [PR*N-1:0] row_b;                       // #### JO added (2026-12-07, O2): the row of kernel k + 1 (half 1)

  sa_ctrl #(.N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(L_RD), .DWU(DWU), .K2(K2), .O2(O2), .PK(PK), .OPG(OPG), .BF(BF), .NR(NR)) ctrl (
    .clk(clk), .rst(rst),
    .s_uop_tdata(s_uop_tdata), .s_uop_tvalid(s_uop_tvalid), .s_uop_tready(s_uop_tready),
    .s_bb_tdata(s_bb_tdata), .s_bb_tvalid(s_bb_tvalid),
    .inp_en(inp_en), .inp_addr(inp_addr), .wgt_en(wgt_en), .wgt_addr(wgt_addr),
    .arr_flag(flag), .arr_go(go), .arr_dv(dv), .arr_kp(kp), .tag_dw(tdw), .tag_dw_e(tdw_e), .tag_op(top), .tag_dw_e2(tdw_e2), .tag_op_e(top_e), .tag_op_e3(top_e3), .tag_pg(tpg), .tag_bf(tbf), .tag_baddr(tba), .tag_ra(tra),
    .tag_valid(tv), .tag_dst(td), .tag_reset(tz), .tag_bias(tb), .tag_src(ts), .tag_rq(trq), .tag_last(tl), .tag_tok(tk), .idle(idle));

  generate if (!PK) begin : g_a1   //#### JO (2026-12-07, 2b): not with the packed arrays
  sa_array #(.N(N), .PW(PW)) array (
    .clk(clk), .rst(rst), .x_in(inp_data[8*N-1:0]), .f_in(flag), .go(go), .wd(wgt_data), .row_out(arow));
  end endgenerate

  wire [PW*N-1:0] row1;
  wire [PW*N-1:0] drow2;                       // #### JO added (2026-12-09, DW2): the window of inp.hi x wgt2
  generate
    if (DWU) begin : g_dw
      sa_dw #(.N(N), .PW(PW)) dwu (
        .clk(clk), .rst(rst), .x_in(inp_data[8*N-1:0]), .f_in(flag), .dv(dv), .go(go), .wd(wgt_data), .row_out(drow));
      assign row1 = (K2 ? tdw_e : tdw) ? drow : arow;
      if (DW2 && K2 && O2) begin : g_dw2
        reg gdw2 = 1'b0;
        always @(posedge clk) gdw2 <= rst ? 1'b0 : go;
        sa_dw #(.N(N), .PW(PW)) dwu2 (
          .clk(clk), .rst(rst), .x_in(inp_data[8*N*(1+K2)-1 -: 8*N]), .f_in(flag), .dv(dv), .go(gdw2), .wd(wgt_data), .row_out(drow2));
      end else begin : g_nodw2
        assign drow2 = drow;
      end
    end else begin : g_nodw
      assign drow = 0;
      assign drow2 = 0;
      assign row1 = arow;
    end
    //#### JO added (2026-12-07, K2): the second array (go one cycle later: its banks are read one cycle after the first's),
    //#### x = 0 on unpaired steps; its row is in the same cycle as the first's, both added in a register (the tag is one
    //#### cycle later, sa_ctrl TD)
    //#### JO added (2026-12-07, 2b): two packed arrays (go / go + 1), lanes split into the two halves' rows
    if (PK) begin : g_pk
      reg go2 = 1'b0;
      always @(posedge clk) go2 <= rst ? 1'b0 : go;
      wire [2*PW*N-1:0] pa, pb;
      sa_array_pk #(.N(N), .PW(PW), .SPLIT(1)) pka (
        .clk(clk), .rst(rst), .x_in(inp_data[8*N-1:0]), .f_in(flag), .go(go), .wd(wgt_data), .row_out(pa));
      sa_array_pk #(.N(N), .PW(PW), .SPLIT(1)) pkb (
        .clk(clk), .rst(rst), .x_in(kp ? inp_data[8*N*(1+K2)-1 -: 8*N] : {8*N{1'b0}}), .f_in(flag), .go(go2), .wd(wgt_data), .row_out(pb));
      //#### JO changed (2026-12-07, 2b build: tag -> the 2 x 320 select pins and dd -> both adders missed 580 MHz): a copy of the dw row
      //#### per half and the select as registers of their own (from tag_dw two cycles early), replicated
      (* keep = "true" *) reg [PW*N-1:0] dd0, dd1;   // the dw row, one cycle later as the packed rows
      //#### JO changed (2026-12-09, DW2): half 1 takes the second window's row on a dw step with op (os = tag_op_e2, replicated)
      //always @(posedge clk) begin dd0 <= drow; dd1 <= drow; end
      (* max_fanout = 24 *) reg os = 1'b0;
      always @(posedge clk) os <= DWU && top_e3;
      always @(posedge clk) begin dd0 <= drow; dd1 <= os ? drow2 : drow; end
      (* max_fanout = 24 *) reg ds0 = 1'b0, ds1 = 1'b0;   // = tdw_e
      always @(posedge clk) begin ds0 <= DWU && tdw_e2; ds1 <= DWU && tdw_e2; end
      reg [PR*N-1:0] rs0, rs1;
      integer c;
      always @(posedge clk)
        for (c = 0; c < N; c = c + 1) begin
          rs0[PR*c +: PR] <= $signed(ds0 ? dd0[PW*c +: PW] : pa[2*PW*c +: PW]) + $signed(pb[2*PW*c +: PW]);
          rs1[PR*c +: PR] <= $signed(ds1 ? dd1[PW*c +: PW] : pa[2*PW*c+PW +: PW]) + $signed(pb[2*PW*c+PW +: PW]);
        end
      assign row = rs0;
      assign row_b = rs1;
    end else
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
      //#### JO added (2026-12-07, O2): arrays 3 / 4 (kernel k + 1; go two / three cycles after the first's), the dw row also
      //#### into this adder (an unpaired dw step in half 1)
      if (O2) begin : g_o2
        reg go3 = 1'b0, go4 = 1'b0;
        always @(posedge clk) begin go3 <= rst ? 1'b0 : go2; go4 <= rst ? 1'b0 : go3; end
        wire [PW*N-1:0] crow, erow;
        sa_array #(.N(N), .PW(PW)) array3 (
          .clk(clk), .rst(rst), .x_in(inp_data[8*N-1:0]), .f_in(flag), .go(go3), .wd(wgt_data), .row_out(crow));
        sa_array #(.N(N), .PW(PW)) array4 (
          .clk(clk), .rst(rst), .x_in(kp ? inp_data[8*N*(1+K2)-1 -: 8*N] : {8*N{1'b0}}), .f_in(flag), .go(go4), .wd(wgt_data), .row_out(erow));
        //wire [PW*N-1:0] crow1 = (DWU && tdw_e) ? drow : crow;
        wire [PW*N-1:0] crow1 = (DWU && tdw_e) ? (top_e ? drow2 : drow) : crow;   //#### JO (2026-12-09, DW2)
        reg [PR*N-1:0] rs_b;
        integer e;
        always @(posedge clk)
          for (e = 0; e < N; e = e + 1)
            rs_b[PR*e +: PR] <= $signed(crow1[PW*e +: PW]) + $signed(erow[PW*e +: PW]);
        assign row_b = rs_b;
      end else begin : g_no2
        assign row_b = 0;
      end
    end else begin : g_k1
      assign row = row1;
      assign row_b = 0;
    end
  endgenerate

  //#### JO changed (2026-12-07, O2): the half's address (bit DW-1 cleared) and valid; done / tokens / busy of both
  //wire [DW-1:0] tdm = O2 ? {1'b0, td[DW-2:0]} : td;
  wire [DW-1:0] tdm = O2 ? {OPG ? tpg : 1'b0, td[DW-2:0]} : td;   //#### JO (2026-12-12, OPG): the out page in bit DW-1
  wire [DW-1:0] tsm = O2 ? {1'b0, ts[DW-2:0]} : ts[DW-1:0];
  wire [DW-1:0] tbm = O2 ? {1'b0, tba[DW-2:0]} : tba;   //#### JO added (2026-12-12, BF): the bias row in the half written
  wire [DW-1:0] tram = O2 ? {1'b0, tra[DW-2:0]} : tra;   //#### JO added (2026-12-12, BF): the read address in the half
  wire          tv0 = tv && (!O2 || top || !td[DW-1]);
  wire          done0, rbusy0;
  wire [1:0]    dtok0;
  sa_rmw #(.N(N), .PW(PR), .DW(DW), .OREG(O2), .GRQA(GRQA), .OPG(OPG), .RAI(BF)) rmw (   //#### JO: OREG (2026-12-08)
    .clk(clk), .rst(rst), .row(row), .tag_valid(tv0), .tag_dst(tdm), .tag_reset(tz), .tag_bias(tb), .tag_src(tsm), .tag_rq(trq), .tag_last(tl), .tag_tok(tk),
    .tag_bf(BF ? tbf : 1'b0), .tag_baddr(tbm), .tag_ra(tram),
    .acc_rd_en(acc_rd_en), .acc_rd_addr(acc_rd_addr), .acc_rd_data(acc_rd_data),
    .acc_wr_en(acc_wr_en), .acc_wr_addr(acc_wr_addr), .acc_wr_data(acc_wr_data),
    .out_wr_en(out_wr_en), .out_wr_addr(out_wr_addr), .out_wr_data(out_wr_data),
    .done(done0), .done_tok(dtok0), .busy(rbusy0));
  generate
    if (O2) begin : g_rmw1
      wire done1, rbusy1;
      wire [1:0] dtok1;
      sa_rmw #(.N(N), .PW(PR), .DW(DW), .OREG(O2), .GRQA(GRQA), .OPG(OPG), .RAI(BF)) rmw1 (   //#### JO: OREG (2026-12-08)
        .clk(clk), .rst(rst), .row(row_b), .tag_valid(tv && (top || td[DW-1])), .tag_dst(tdm), .tag_reset(tz), .tag_bias(tb),
        .tag_src(tsm), .tag_rq(trq), .tag_last(tl), .tag_tok(tk), .tag_bf(BF ? tbf : 1'b0), .tag_baddr(tbm), .tag_ra(tram),
        .acc_rd_en(acc1_rd_en), .acc_rd_addr(acc1_rd_addr), .acc_rd_data(acc1_rd_data),
        .acc_wr_en(acc1_wr_en), .acc_wr_addr(acc1_wr_addr), .acc_wr_data(acc1_wr_data),
        .out_wr_en(out1_wr_en), .out_wr_addr(out1_wr_addr), .out_wr_data(out1_wr_data),
        .done(done1), .done_tok(dtok1), .busy(rbusy1));
      // a step goes to one half or both in the same cycle: one done per instruction
      assign done = done0 || done1;
      assign dtok = dtok0 | dtok1;
      assign rbusy = rbusy0 || rbusy1;
    end else begin : g_rmw0
      assign done = done0;
      assign dtok = dtok0;
      assign rbusy = rbusy0;
      assign acc1_rd_en = 1'b0; assign acc1_rd_addr = 0; assign acc1_wr_en = 1'b0; assign acc1_wr_addr = 0; assign acc1_wr_data = 0;
      assign out1_wr_en = 1'b0; assign out1_wr_addr = 0; assign out1_wr_data = 0;
    end
  endgenerate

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
