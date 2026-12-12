// #### JO added (2026-11-29, MAC scaling study, docs/evta_gemm_scaling.md): gemm_sa with CA arrays side by side, one per
// output channel block of a step (C = CA), each of them sa_array (PX 0, one pixel) or sa_array_px (PX 1, two pixels per
// DSP48E2, the pair of gemm_sa_px).  P x C x 256 MACs per cycle (P = PX + 1): CA 1 / 2 / 4 = 256 to 2048 DSPs.
// A step (uop dst d, src s, wgt w, pair bit with PX 1) computes for every array j < CA and pixel i < P
//   acc[d + j KS + i] += inp[s + i] . wgt[w + j WKO]^T
// KS (acc entries between the output tiles of the blocks, vtalib EVTA_ACC_KMOD = P C, EVTA_ACC_KRES = P) and WKO (wgt entries
// between the blocks' weights) are inputs, constant over an instruction (its iter_out dst / wgt factors; the HLS loop then
// steps iter_out by C).  KS % (P C) == P puts the P C entries of a step in P C different banks: acc / out are NB = P C banks
// by entry mod NB (entry e in bank e % NB at e / NB), one sa_rmw per bank, a NB x NB crossbar of rows from (j, i) to banks.
// Bias rows (read acc[src], write acc[dst]): one bias per output channel block, the same for both pixels of a pair.
// #### JO changed (2026-12-02): vtalib LOADs the bias of each block NB times in a row (block k at src0 + NB k .. + NB - 1,
// src0 % NB == 0, reset uop loop src factor NB; vtalib biasRep4), so every bank holds a copy at row src0 / NB + k and the rmw
// of bank b reads row (src + j NB) / NB of its own bank for array j (no read crossbar; the first fix, a crossbar from bias
// entry src + j in bank (src + j) % NB to the dst banks, missed 300 MHz from congestion: 2048 bits of 4:1 muxes). Before:
// read from the dst bank at row (src + j) / NB, right only with src = dst mod NB (board convs 3/4 wrong with bias reset).
// The rmw does not forward into bias rows (sa_rmw BFWD 0: no step writes a bias entry).
// inp: P banks (PX 1 as gemm_sa_px), shared by the arrays (fan-out).
// Weights: the arrays are filled from the same 16 wgt banks one cycle apart (array j reads bank k in cycle g + k + j at
// w + j WKO; a bank is read CA times per fill of >= 17 cycles), so the first latch waits CA - 1 more cycles (sa_ctrl FX).
// #### JO changed (2026-12-02, docs/evta_fusion_gemm_design.md §11): DWU = 1 adds sa_dw (the depthwise window unit of
// gemm_sa, docs/evta_dw_unit.md) beside array 0: a dw step is a single step of array 0 (vtalib: no pair bit; HLS: c1), sa_dw
// gets pixel 0 of the clipped inp (the same x as the arrays: EVTA_XCLIP_EMU covers it), array 0's weight fill (go) and the
// dw flag, and its row replaces array 0 pixel 0 for steps with tag dw (one cycle later than in gemm_sa: D 30).
// #### JO changed (2026-12-01, docs/evta_fusion_gemm_design.md §10): KS, WKO and a c1 bit come with every uop (they were
// ports, constant over a program): uop = {wko, ks, c1, pair, emit, dw, rq, bias, g2s, g2l, first, last, reset, wgt, src, dst};
// c1 = 1: only array 0 writes (an instruction whose iter_out does not pair). KS / c1 ride on the tag to the crossbar, WKO
// with the run's weight fill (sa_ctrl_px side fields). XCLIP = 1: an inp byte -128 enters the arrays as -127 (the packed
// DSP product needs |x| <= 127; vtalib EVTA_XCLIP_EMU=1 emulates it on the other bitstreams). PX 1 only.
`timescale 1ns / 1ps
module gemm_sa_mx #(
  parameter PX = 1,
  parameter CA = 2,
  parameter N = 16,
  parameter DW = 12, SW = 12, WW = 11,
  parameter L_RD = 2,
  parameter PW = 20,
  parameter XCLIP = 1,
  parameter DWU = 0,
  parameter UW = DW + SW + WW + 33 + 1 + DW + WW,
  parameter P = PX + 1,
  parameter NB = P * CA,
  parameter LB = (NB == 1) ? 0 : (NB == 2) ? 1 : (NB == 4) ? 2 : 3,   // log2 NB
  parameter LP = PX                                                    // log2 P
) (
  input  wire                  clk,
  input  wire                  rstn,
  input  wire [UW-1:0]         s_uop_tdata,
  input  wire                  s_uop_tvalid,
  output wire                  s_uop_tready,
  output wire [7:0]            m_done_tdata,
  output wire                  m_done_tvalid,
  input  wire                  m_done_tready,
  output wire                  m_g2l_tvalid,
  input  wire                  m_g2l_tready,
  output wire                  m_g2s_tvalid,
  input  wire                  m_g2s_tready,
  output wire [P-1:0]          inp_en,
  output wire [P*(SW-LP)-1:0]  inp_addr,
  input  wire [P*8*N-1:0]      inp_data,
  output reg  [N-1:0]          wgt_en,
  output reg  [WW*N-1:0]       wgt_addr,
  input  wire [128*N-1:0]      wgt_data,
  output wire [NB-1:0]         acc_rd_en,
  output wire [NB*(DW-LB)-1:0] acc_rd_addr,
  input  wire [NB*32*N-1:0]    acc_rd_data,
  output wire [NB-1:0]         acc_wr_en,
  output wire [NB*(DW-LB)-1:0] acc_wr_addr,
  output wire [NB*32*N-1:0]    acc_wr_data,
  output wire [NB-1:0]         out_wr_en,
  output wire [NB*(DW-LB)-1:0] out_wr_addr,
  output wire [NB*8*N-1:0]     out_wr_data,
  output wire                  busy
);
  reg rst;
  always @(posedge clk) rst <= !rstn;

  wire flag, go, tv, tz, tl, idle, tb, dv, tdw;
  wire swap, tp;
  wire [SW-1:0] ts;
  wire [23:0] trq;
  wire [1:0] tk;
  wire [DW-1:0] td;
  wire [N-1:0] w_en0;
  wire [WW*N-1:0] w_addr0;
  wire [P*8*N-1:0] xin, xraw;
  wire [DW:0]     tside;          // {ks, c1} of the tag's step
  wire [WW*N-1:0] wside;          // WKO of the fill, per bank
  wire [DW-1:0]   ks = tside[DW:1];
  wire            tc1 = tside[0];
  genvar xb;
  generate
    for (xb = 0; xb < P * N; xb = xb + 1) begin : xclip
      wire [7:0] v = xraw[8*xb +: 8];
      assign xin[8*xb +: 8] = (XCLIP && v == 8'h80) ? 8'h81 : v;
    end
  endgenerate

  generate
    if (PX) begin : g_cpx
      sa_ctrl_px #(.N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(L_RD), .DWU(DWU), .FX(CA - 1), .XT(DW + 1), .XF(WW)) ctrl (
        .clk(clk), .rst(rst),
        .s_uop_tdata(s_uop_tdata), .s_uop_tvalid(s_uop_tvalid), .s_uop_tready(s_uop_tready),
        .inp_en(inp_en), .inp_addr(inp_addr), .arr_swap(swap), .wgt_en(w_en0), .wgt_addr(w_addr0),
        .arr_flag(flag), .arr_go(go), .arr_dv(dv), .tag_dw(tdw), .tag_pair(tp),
        .tag_valid(tv), .tag_dst(td), .tag_reset(tz), .tag_bias(tb), .tag_src(ts), .tag_rq(trq), .tag_last(tl), .tag_tok(tk),
        .tag_side(tside), .wgt_side(wside), .idle(idle));
      wire [8*N-1:0] ib0 = inp_data[8*N-1:0], ib1 = inp_data[16*N-1:8*N];
      assign xraw = swap ? {ib0, ib1} : {ib1, ib0};
    end else begin : g_c1
      initial $fatal(1, "gemm_sa_mx: PX 0 is not supported since the side fields (2026-12-01)");
    end
  endgenerate

  // ---------------- weight fill of the arrays: array j = array 0 delayed j cycles at + j WKO ----------------
  wire [N-1:0]    en_d [0:CA-1];
  wire [WW*N-1:0] ad_d [0:CA-1];
  wire [WW*N-1:0] sd_d [0:CA-1];   // WKO with each bank's address
  reg  [CA-1:0]   go_d;
  integer q, k;
  assign en_d[0] = w_en0;
  assign ad_d[0] = w_addr0;
  assign sd_d[0] = wside;
  genvar j, i, b;
  generate
    for (j = 1; j < CA; j = j + 1) begin : wdly
      reg [N-1:0]    en_r;
      reg [WW*N-1:0] ad_r, sd_r;
      always @(posedge clk) begin
        en_r <= rst ? {N{1'b0}} : en_d[j-1];
        sd_r <= sd_d[j-1];
        for (k = 0; k < N; k = k + 1) ad_r[WW*k +: WW] <= ad_d[j-1][WW*k +: WW] + sd_d[j-1][WW*k +: WW];
      end
      assign en_d[j] = en_r;
      assign ad_d[j] = ad_r;
      assign sd_d[j] = sd_r;
    end
  endgenerate
  // bank k: one of the arrays reads it in a cycle (fills >= 17 cycles apart, CA <= 4)
  always @(*) begin
    for (k = 0; k < N; k = k + 1) begin
      wgt_en[k] = 1'b0; wgt_addr[WW*k +: WW] = ad_d[0][WW*k +: WW];
      for (q = CA - 1; q >= 0; q = q - 1)
        if (en_d[q][k]) begin wgt_en[k] = 1'b1; wgt_addr[WW*k +: WW] = ad_d[q][WW*k +: WW]; end
    end
  end
  always @(posedge clk) begin
    go_d[0] <= rst ? 1'b0 : go;
    for (k = 1; k < CA; k = k + 1) go_d[k] <= rst ? 1'b0 : go_d[k-1];
  end

  // ---------------- arrays ----------------
  wire [P*PW*N-1:0] arow [0:CA-1];   // {pixel P-1 .. pixel 0}
  generate
    for (j = 0; j < CA; j = j + 1) begin : arr
      wire goj = (j == 0) ? go : go_d[j-1];
      if (PX) begin : g_px
        sa_array_px #(.N(N), .PW(PW)) a (.clk(clk), .rst(rst), .x_in(xin), .f_in(flag), .go(goj), .wd(wgt_data), .row_out(arow[j]));
      end else begin : g_sa
        sa_array #(.N(N), .PW(PW)) a (.clk(clk), .rst(rst), .x_in(xin), .f_in(flag), .go(goj), .wd(wgt_data), .row_out(arow[j]));
      end
    end
  endgenerate

  // ---------------- depthwise window unit (DWU 1): its row replaces array 0 pixel 0 on dw steps ----------------
  wire [P*PW*N-1:0] arow0;
  generate
    if (DWU) begin : g_dw
      wire [PW*N-1:0] drow;
      sa_dw #(.N(N), .PW(PW), .D(30)) dwu (
        .clk(clk), .rst(rst), .x_in(xin[8*N-1:0]), .f_in(flag), .dv(dv), .go(go), .wd(wgt_data), .row_out(drow));
      assign arow0 = {arow[0][P*PW*N-1:PW*N], tdw ? drow : arow[0][PW*N-1:0]};
    end else begin : g_nodw
      assign arow0 = arow[0];
    end
  endgenerate

  // ---------------- (j, i) -> bank crossbar ----------------
  // entry of (j, i): td + j KS + i; with KS % NB == P its bank is (td + j P + i) % NB, so bank b takes m = (b - td) % NB,
  // j = m / P, i = m % P
  wire [DW-1:0] e  [0:NB-1];    // entry of slot m = j P + i
  wire [DW-1:0] es [0:NB-1];    // bias source of slot m = j P + i: ts + j NB (array j's copy in every bank)
  wire          sv [0:NB-1];    // slot used (pixel 1 only on a pair)
  generate
    for (j = 0; j < CA; j = j + 1) begin : slot_j
      wire [DW-1:0] ej = td + j * ks;
      for (i = 0; i < P; i = i + 1) begin : slot_i
        assign e[j*P+i]  = ej + i;
        assign es[j*P+i] = ts[DW-1:0] + j * NB;
        assign sv[j*P+i] = (i == 0 || tp) && (j == 0 || !tc1);
      end
    end
  endgenerate

  wire [NB-1:0] done_b, busy_b, vbr;
  wire [2*NB-1:0] tok_b;
  generate
    for (b = 0; b < NB; b = b + 1) begin : bank
      wire [LB-1:0] m = b - td[LB-1:0];    // NB >= 2
      wire [PW*N-1:0] row_b = (m / P == 0) ? arow0[PW*N*(m % P) +: PW*N] : arow[m / P][PW*N*(m % P) +: PW*N];
      wire [DW-1:0] eb = e[m], sb = es[m];
      wire vb = tv && sv[m];             // tv first: td (so m) is X when no tag is valid
      // one register stage after the crossbar (OOC 2026-11-29: tag -> td + j KS + i -> bank select -> acc address was the
      // worst path, -0.037 ns at 400 MHz with CA 2)
      reg [PW*N-1:0] row_r; reg [DW-1:0] eb_r, sb_r; reg vb_r, tz_r, tb_r, tl_r; reg [23:0] trq_r; reg [1:0] tk_r;
      always @(posedge clk) begin
        row_r <= row_b; eb_r <= eb; sb_r <= sb; vb_r <= rst ? 1'b0 : vb; tz_r <= tz; tb_r <= tb; tl_r <= tl; trq_r <= trq;
        tk_r <= tk;
      end
      assign vbr[b] = vb_r;
      sa_rmw #(.N(N), .PW(PW), .DW(DW-LB), .BFWD(0)) rmw (
        .clk(clk), .rst(rst), .row(row_r), .tag_valid(vb_r), .tag_dst(eb_r[DW-1:LB]), .tag_reset(tz_r), .tag_bias(tb_r),
        .tag_src(sb_r[DW-1:LB]), .tag_rq(trq_r), .tag_last(tl_r), .tag_tok(tk_r), .tag_bf(1'b0), .tag_baddr({(DW-LB){1'b0}}), .tag_ra({(DW-LB){1'b0}}),   //#### JO: BF unused (2026-12-12)
        .acc_rd_en(acc_rd_en[b]), .acc_rd_addr(acc_rd_addr[(DW-LB)*b +: DW-LB]), .acc_rd_data(acc_rd_data[32*N*b +: 32*N]),
        .acc_wr_en(acc_wr_en[b]), .acc_wr_addr(acc_wr_addr[(DW-LB)*b +: DW-LB]), .acc_wr_data(acc_wr_data[32*N*b +: 32*N]),
        .out_wr_en(out_wr_en[b]), .out_wr_addr(out_wr_addr[(DW-LB)*b +: DW-LB]), .out_wr_data(out_wr_data[8*N*b +: 8*N]),
        .done(done_b[b]), .done_tok(tok_b[2*b +: 2]), .busy(busy_b[b]));
    end
  endgenerate
  // the slots of a step finish in the same cycle: one done / token per instruction
  wire done = |done_b;
  reg [1:0] dtok;
  always @(*) begin
    dtok = 2'b00;
    for (k = 0; k < NB; k = k + 1) dtok = dtok | tok_b[2*k +: 2];
  end

  reg [7:0] ndone;
  always @(posedge clk)
    if (rst) ndone <= 0;
    else ndone <= ndone + done - (m_done_tvalid && m_done_tready);
  assign m_done_tvalid = ndone != 0;
  assign m_done_tdata  = 8'd1;
  reg [7:0] ng2l, ng2s;
  always @(posedge clk)
    if (rst) begin ng2l <= 0; ng2s <= 0; end
    else begin
      ng2l <= ng2l + dtok[0] - (m_g2l_tvalid && m_g2l_tready);
      ng2s <= ng2s + dtok[1] - (m_g2s_tvalid && m_g2s_tready);
    end
  assign m_g2l_tvalid = ng2l != 0;
  assign m_g2s_tvalid = ng2s != 0;
  assign busy = !idle || |busy_b || |vbr;
endmodule
