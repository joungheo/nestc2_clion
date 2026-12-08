// #### JO added (2026-12-05, docs/evta_gemm_2clk.md §10): gemm_2clka (acc / out through the bridge, any clk_f / clk_s ratio) against
// sa_uexp + gemm_sa on clk_s (the single-clock reference), as tb_gemm_2clk.sv, plus:
//   clocks from plusargs (tf / ts periods in ns, ph = clk_s phase), the HLS side reads acc with latency LH (xelab -generic_top LH=..)
//   as a BRAM whose output moves only on EN, with random EN gaps; ALU-like phases (random A / B reads and writes in the same cycles,
//   checked against a model of that BRAM); HLS out writes followed by a g2s token, out read through the store port right after the
//   token; HLS g2l / g2s tokens during the GEMM batches (counts compared). dut.err (ring overflow, response read too early) must stay 0.
// plusargs: seed, b, n, gap, rstall as tb_gemm_2clk; tf=<ns> (default 1.798), ts=<ns> (default 2.5), ph=<ns> (default 0.37)
// #### JO changed (2026-12-07, docs/evta_gemm_2clk.md §10.9): O2 = 1 (with K2 = 1): acc / out in two halves on both sides
// (tb_bram2h: one flat array, the port of half h at {h, address without bit DW-1}), random uop bit 60 = op.
`timescale 1ns / 1ps
// #### JO added (2026-12-07, O2): a BRAM model with ports per half (H = 1: port of half h reaches m[{h, addr[AW-2:0]}]; H = 0: m[addr]),
// read latency 2 with the output moving on EN as ooc_bram_be; r: a flat read port on clkr
module tb_bram2h #(parameter AW = 12, parameter W = 512, parameter H = 0) (
  input  wire clk,
  input  wire a0_en, input wire [W/8-1:0] a0_we, input wire [AW-1:0] a0_addr, input wire [W-1:0] a0_din, output reg [W-1:0] a0_dout,
  input  wire b0_en, input wire [W/8-1:0] b0_we, input wire [AW-1:0] b0_addr, input wire [W-1:0] b0_din, output reg [W-1:0] b0_dout,
  input  wire a1_en, input wire [W/8-1:0] a1_we, input wire [AW-1:0] a1_addr, input wire [W-1:0] a1_din, output reg [W-1:0] a1_dout,
  input  wire b1_en, input wire [W/8-1:0] b1_we, input wire [AW-1:0] b1_addr, input wire [W-1:0] b1_din, output reg [W-1:0] b1_dout,
  input  wire clkr, input wire r_en, input wire [AW-1:0] r_addr, output reg [W-1:0] r_dout
);
  reg [W-1:0] m [0:(1<<AW)-1];
  reg [W-1:0] ra0, rb0, ra1, rb1, rr;
  function automatic [AW-1:0] pa(input h, input [AW-1:0] a); pa = H ? {h, a[AW-2:0]} : a; endfunction
  integer i;
  always @(posedge clk) begin
    if (a0_en) begin ra0 <= m[pa(0, a0_addr)]; a0_dout <= ra0; end
    if (b0_en) begin rb0 <= m[pa(0, b0_addr)]; b0_dout <= rb0; end
    if (a1_en) begin ra1 <= m[pa(1, a1_addr)]; a1_dout <= ra1; end
    if (b1_en) begin rb1 <= m[pa(1, b1_addr)]; b1_dout <= rb1; end
    for (i = 0; i < W / 8; i = i + 1) begin
      if (a0_en && a0_we[i]) m[pa(0, a0_addr)][8*i +: 8] <= a0_din[8*i +: 8];
      if (b0_en && b0_we[i]) m[pa(0, b0_addr)][8*i +: 8] <= b0_din[8*i +: 8];
      if (a1_en && a1_we[i]) m[pa(1, a1_addr)][8*i +: 8] <= a1_din[8*i +: 8];
      if (b1_en && b1_we[i]) m[pa(1, b1_addr)][8*i +: 8] <= b1_din[8*i +: 8];
    end
  end
  always @(posedge clkr) if (r_en) begin rr <= m[r_addr]; r_dout <= rr; end
endmodule

module tb_gemm_2clka;
  parameter LH = 9;
  parameter K2 = 0;   // #### JO added (2026-12-07): 32 x 16 GEMM (inp 256 bit; the random uops' bits 61 / 35.. are kp / wgt2)
  parameter O2 = 0;   // #### JO added (2026-12-07): 32 x 32 GEMM (needs K2; the random uops' bit 60 is op)
  //#### JO added (2026-12-07, 2b): PK = 1: the DUT with the packed arrays, the reference without (2a): the same bytes when no
  //#### weight is -128 (the weights here then have none: 0x80 -> 0x81)
  parameter PK = 0;
  localparam N = 16, DW = 12, SW = 12, WW = 11, UA = 13, IT = 14, IB = 128 * (1 + K2);
  localparam IW = UA + (UA + 1) + 2 * IT + 2 * DW + 2 * SW + 2 * WW + 29;
  localparam OW = DW + SW + WW + 32 + (K2 ? WW + 1 : 0) + O2;
  localparam ADEP = 1 << DW;
  reg clk_f = 0, clk_s = 0;
  real tf = 1.798, ts = 2.5, ph = 0.37;
  initial begin
    if ($value$plusargs("tf=%f", tf)) ; if ($value$plusargs("ts=%f", ts)) ; if ($value$plusargs("ph=%f", ph)) ;
    fork
      forever begin #(tf / 2) clk_f = !clk_f; end
      begin #(ph) forever begin #(ts / 2) clk_s = !clk_s; end end
    join
  end

  integer seed, seed0, nb, ni, gap, errs = 0;
  function automatic [31:0] rnd(); rnd = $unsigned($random(seed)); endfunction

  // ======================= DUT =======================
  reg rstn = 0;
  reg [IW-1:0] it; reg iv; wire ir;
  wire dv, lv, sv;
  reg u_e = 0; reg [UA-1:0] u_a; reg [63:0] u_d;
  reg a_e = 0, b_e = 0; reg [63:0] a_w = 0, b_w = 0; reg [DW-1:0] a_a = 0, b_a = 0; reg [511:0] a_d = 0, b_d = 0;
  wire [511:0] a_q, b_q;
  reg so_e = 0; reg [DW-1:0] so_a = 0; wire [127:0] so_q;
  reg o_e = 0; reg [15:0] o_w = 0; reg [DW-1:0] o_a = 0; reg [127:0] o_d = 0;
  reg tl_v = 0, ts_v = 0; wire tl_r, ts_r; wire [1:0] derr;
  wire [SW-1:0] inp_addr; wire [IB-1:0] inp_data;
  wire [WW*N-1:0] wgt_addr; wire [128*N-1:0] wgt_data;
  wire aa_en, ab_en, oa_en; wire [63:0] aa_we, ab_we; wire [15:0] oa_we; wire [DW-1:0] aa_addr, ab_addr, oa_addr;
  wire [511:0] aa_din, ab_din, aa_dout, ab_dout; wire [127:0] oa_din;
  wire a1a_en, a1b_en, o1a_en; wire [63:0] a1a_we, a1b_we; wire [15:0] o1a_we; wire [DW-1:0] a1a_addr, a1b_addr, o1a_addr;
  wire [511:0] a1a_din, a1b_din, a1a_dout, a1b_dout; wire [127:0] o1a_din;
  gemm_2clka #(.N(N), .DW(DW), .SW(SW), .WW(WW), .DWU(1), .UA(UA), .IT(IT), .LH(LH), .K2(K2), .O2(O2), .PK(PK)) dut (
    .clk_f(clk_f), .clk_s(clk_s), .rstn(rstn),
    .s_insn_tdata(it), .s_insn_tvalid(iv), .s_insn_tready(ir),
    .s_g2l_tvalid(tl_v), .s_g2l_tready(tl_r), .s_g2s_tvalid(ts_v), .s_g2s_tready(ts_r),
    .m_done_tvalid(dv), .m_done_tready(1'b1), .m_g2l_tvalid(lv), .m_g2l_tready(1'b1), .m_g2s_tvalid(sv), .m_g2s_tready(1'b1),
    .uw_en(u_e), .uw_addr(u_a), .uw_data(u_d),
    .hls_acc_a_en(a_e), .hls_acc_a_we(a_w), .hls_acc_a_addr(a_a), .hls_acc_a_din(a_d), .hls_acc_a_dout(a_q),
    .hls_acc_b_en(b_e), .hls_acc_b_we(b_w), .hls_acc_b_addr(b_a), .hls_acc_b_din(b_d), .hls_acc_b_dout(b_q),
    .hls_out_en(o_e), .hls_out_we(o_w), .hls_out_addr(o_a), .hls_out_din(o_d), .hls_out_dout(), .err(derr),
    .inp_addr(inp_addr), .inp_data(inp_data), .wgt_addr(wgt_addr), .wgt_data(wgt_data),
    .acc_a_en(aa_en), .acc_a_we(aa_we), .acc_a_addr(aa_addr), .acc_a_din(aa_din), .acc_a_dout(aa_dout),
    .acc_b_en(ab_en), .acc_b_we(ab_we), .acc_b_addr(ab_addr), .acc_b_din(ab_din), .acc_b_dout(ab_dout),
    .out_a_en(oa_en), .out_a_we(oa_we), .out_a_addr(oa_addr), .out_a_din(oa_din),
    .acc1_a_en(a1a_en), .acc1_a_we(a1a_we), .acc1_a_addr(a1a_addr), .acc1_a_din(a1a_din), .acc1_a_dout(a1a_dout),
    .acc1_b_en(a1b_en), .acc1_b_we(a1b_we), .acc1_b_addr(a1b_addr), .acc1_b_din(a1b_din), .acc1_b_dout(a1b_dout),
    .out1_a_en(o1a_en), .out1_a_we(o1a_we), .out1_a_addr(o1a_addr), .out1_a_din(o1a_din));
  genvar j;
  generate for (j = 0; j < N; j = j + 1) begin : dw
    ooc_bram_be #(.AW(WW), .W(128)) m (.clka(clk_s), .a_en(1'b0), .a_we(16'd0), .a_addr({WW{1'b0}}), .a_din(128'd0), .a_dout(),
      .clkb(clk_f), .b_en(1'b1), .b_we(16'd0), .b_addr(wgt_addr[WW*j +: WW]), .b_din(128'd0), .b_dout(wgt_data[128*j +: 128]));
  end endgenerate
  ooc_bram_be #(.AW(SW), .W(IB)) d_inp (.clka(clk_s), .a_en(1'b0), .a_we({(IB/8){1'b0}}), .a_addr({SW{1'b0}}), .a_din({IB{1'b0}}), .a_dout(),
    .clkb(clk_f), .b_en(1'b1), .b_we({(IB/8){1'b0}}), .b_addr(inp_addr), .b_din({IB{1'b0}}), .b_dout(inp_data));
  //#### JO changed (2026-12-07, O2): acc / out with a port set per half
  tb_bram2h #(.AW(DW), .W(512), .H(O2)) d_acc (.clk(clk_f),
    .a0_en(aa_en), .a0_we(aa_we), .a0_addr(aa_addr), .a0_din(aa_din), .a0_dout(aa_dout),
    .b0_en(ab_en), .b0_we(ab_we), .b0_addr(ab_addr), .b0_din(ab_din), .b0_dout(ab_dout),
    .a1_en(a1a_en), .a1_we(a1a_we), .a1_addr(a1a_addr), .a1_din(a1a_din), .a1_dout(a1a_dout),
    .b1_en(a1b_en), .b1_we(a1b_we), .b1_addr(a1b_addr), .b1_din(a1b_din), .b1_dout(a1b_dout),
    .clkr(clk_f), .r_en(1'b0), .r_addr({DW{1'b0}}), .r_dout());
  tb_bram2h #(.AW(DW), .W(128), .H(O2)) d_out (.clk(clk_f),
    .a0_en(oa_en), .a0_we(oa_we), .a0_addr(oa_addr), .a0_din(oa_din), .a0_dout(),
    .b0_en(1'b0), .b0_we(16'd0), .b0_addr({DW{1'b0}}), .b0_din(128'd0), .b0_dout(),
    .a1_en(o1a_en), .a1_we(o1a_we), .a1_addr(o1a_addr), .a1_din(o1a_din), .a1_dout(),
    .b1_en(1'b0), .b1_we(16'd0), .b1_addr({DW{1'b0}}), .b1_din(128'd0), .b1_dout(),
    .clkr(clk_s), .r_en(so_e), .r_addr(so_a), .r_dout(so_q));

  // ======================= reference: one clock (clk_s) =======================
  reg rrst = 1;
  reg [IW-1:0] rit; reg riv; wire rir;
  wire [UA-1:0] rua; wire rue; reg [63:0] rud, rud1;
  reg [63:0] rum [0:(1<<UA)-1];
  always @(posedge clk_s) begin rud1 <= rum[rua]; rud <= rud1; end
  wire [OW-1:0] rsu; wire rsv, rsr, rxb;
  sa_uexp #(.DW(DW), .SW(SW), .WW(WW), .UA(UA), .IT(IT), .U_RD(2), .K2(K2), .O2(O2)) rux (
    .clk(clk_s), .rst(rrst), .s_insn_tdata(rit), .s_insn_tvalid(riv), .s_insn_tready(rir),
    .uop_addr(rua), .uop_en(rue), .uop_data(rud), .m_uop_tdata(rsu), .m_uop_tvalid(rsv), .m_uop_tready(rsr), .busy(rxb));
  wire rdv, rlv, rsv2;
  wire [SW-1:0] r_ia; wire [IB-1:0] r_id; wire [WW*N-1:0] r_wa; wire [128*N-1:0] r_wd;
  wire r_are, r_awe, r_owe; wire [DW-1:0] r_ara, r_awa, r_owa; wire [511:0] r_ard, r_awd; wire [127:0] r_owd;
  wire r_awe1, r_owe1; wire [DW-1:0] r_ara1, r_awa1, r_owa1; wire [511:0] r_ard1, r_awd1; wire [127:0] r_owd1;
  // #### JO added (2026-12-03): plusarg rstall=<% of cycles> stalls the reference's step stream (as the HLS gemm_sa_issue loop
  // #### did between instructions), so the DUT's back-to-back steps are compared with paced ones
  integer rstall = 0; reg rgo = 1'b1;
  always @(posedge clk_s) rgo <= ($unsigned($random) % 100) >= rstall;
  wire rsr_sa;
  assign rsr = rsr_sa && rgo;
  gemm_sa #(.N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(2), .DWU(1), .K2(K2), .O2(O2)) rsa (
    .clk(clk_s), .rstn(!rrst), .s_uop_tdata(rsu), .s_uop_tvalid(rsv && rgo), .s_uop_tready(rsr_sa),
    .m_done_tdata(), .m_done_tvalid(rdv), .m_done_tready(1'b1),
    .m_g2l_tvalid(rlv), .m_g2l_tready(1'b1), .m_g2s_tvalid(rsv2), .m_g2s_tready(1'b1),
    .inp_en(), .inp_addr(r_ia), .inp_data(r_id), .wgt_en(), .wgt_addr(r_wa), .wgt_data(r_wd),
    .acc_rd_en(r_are), .acc_rd_addr(r_ara), .acc_rd_data(r_ard), .acc_wr_en(r_awe), .acc_wr_addr(r_awa), .acc_wr_data(r_awd),
    .out_wr_en(r_owe), .out_wr_addr(r_owa), .out_wr_data(r_owd),
    .acc1_rd_en(), .acc1_rd_addr(r_ara1), .acc1_rd_data(r_ard1), .acc1_wr_en(r_awe1), .acc1_wr_addr(r_awa1), .acc1_wr_data(r_awd1),
    .out1_wr_en(r_owe1), .out1_wr_addr(r_owa1), .out1_wr_data(r_owd1), .busy());
  generate for (j = 0; j < N; j = j + 1) begin : rw
    ooc_bram_be #(.AW(WW), .W(128)) m (.clka(clk_s), .a_en(1'b1), .a_we(16'd0), .a_addr(r_wa[WW*j +: WW]), .a_din(128'd0), .a_dout(r_wd[128*j +: 128]),
      .clkb(clk_s), .b_en(1'b0), .b_we(16'd0), .b_addr({WW{1'b0}}), .b_din(128'd0), .b_dout());
  end endgenerate
  ooc_bram_be #(.AW(SW), .W(IB)) r_inp (.clka(clk_s), .a_en(1'b1), .a_we({(IB/8){1'b0}}), .a_addr(r_ia), .a_din({IB{1'b0}}), .a_dout(r_id),
    .clkb(clk_s), .b_en(1'b0), .b_we({(IB/8){1'b0}}), .b_addr({SW{1'b0}}), .b_din({IB{1'b0}}), .b_dout());
  tb_bram2h #(.AW(DW), .W(512), .H(O2)) r_acc (.clk(clk_s),
    .a0_en(1'b1), .a0_we(64'd0), .a0_addr(r_ara), .a0_din(512'd0), .a0_dout(r_ard),
    .b0_en(r_awe), .b0_we({64{r_awe}}), .b0_addr(r_awa), .b0_din(r_awd), .b0_dout(),
    .a1_en(O2 != 0), .a1_we(64'd0), .a1_addr(r_ara1), .a1_din(512'd0), .a1_dout(r_ard1),
    .b1_en(r_awe1), .b1_we({64{r_awe1}}), .b1_addr(r_awa1), .b1_din(r_awd1), .b1_dout(),
    .clkr(clk_s), .r_en(1'b0), .r_addr({DW{1'b0}}), .r_dout());
  tb_bram2h #(.AW(DW), .W(128), .H(O2)) r_out (.clk(clk_s),
    .a0_en(r_owe), .a0_we({16{r_owe}}), .a0_addr(r_owa), .a0_din(r_owd), .a0_dout(),
    .b0_en(1'b0), .b0_we(16'd0), .b0_addr({DW{1'b0}}), .b0_din(128'd0), .b0_dout(),
    .a1_en(r_owe1), .a1_we({16{r_owe1}}), .a1_addr(r_owa1), .a1_din(r_owd1), .a1_dout(),
    .b1_en(1'b0), .b1_we(16'd0), .b1_addr({DW{1'b0}}), .b1_din(128'd0), .b1_dout(),
    .clkr(clk_s), .r_en(1'b0), .r_addr({DW{1'b0}}), .r_dout());

  // ======================= counts =======================
  integer d_dn = 0, d_l = 0, d_s = 0, r_dn = 0, r_l = 0, r_s = 0;
  always @(posedge clk_s) begin
    if (dv) d_dn = d_dn + 1; if (lv) d_l = d_l + 1; if (sv) d_s = d_s + 1;
    if (rdv) r_dn = r_dn + 1; if (rlv) r_l = r_l + 1; if (rsv2) r_s = r_s + 1;
  end

  // ======================= program =======================
  reg [IW-1:0] iq [$];
  integer b, i, k, u, e, sent;

  task automatic make_insn(output reg [IW-1:0] d);
    reg [UA-1:0] bgn; reg [UA:0] en; reg [IT-1:0] io, ii;
    reg [DW-1:0] dfo, dfi; reg [SW-1:0] sfo, sfi; reg [WW-1:0] wfo, wfi; reg [28:0] bits;
    integer len, r;
    r = rnd() % 10;
    len = (r < 3) ? 1 : (r < 7) ? 1 + rnd() % 8 : 1 + rnd() % 40;
    bgn = rnd() % 256; en = bgn + len;        // uops 0..299, written once at the start
    io = 1 + rnd() % 4; ii = 1 + rnd() % 4;
    dfo = rnd(); dfi = rnd(); sfo = rnd(); sfi = rnd(); wfo = rnd(); wfi = rnd();
    bits = rnd();
    bits[26] = (rnd() % 4 == 0);                // dw window instructions about 1 / 4
    // a dw instruction's last uop is an emit step (vtalib; sa_ctrl writes acc and gives done only on emit steps):
    // end the range at its last emit uop, else no dw
    if (bits[26]) begin
      while (en > bgn + 1 && !rum[en - 1][63]) en = en - 1;
      if (!rum[en - 1][63]) bits[26] = 0;
    end
    d = {bits, wfi, wfo, sfi, sfo, dfi, dfo, ii, io, en, bgn};
  endtask

  // the slow side: send one instruction to both (DUT through its clk_s handshake, reference likewise)
  task automatic send(input reg [IW-1:0] d);
    it <= d; iv <= 1; rit <= d; riv <= 1;
    fork
      begin @(posedge clk_s); while (!ir) @(posedge clk_s); iv <= 0; end
      begin @(posedge clk_s); while (!rir) @(posedge clk_s); riv <= 0; end
    join
  endtask

  // ======================= HLS-side acc access with latency LH (output moves on EN only) =======================
  // one clk_s cycle: port A / B enable, write enables, address, data; the model is r_acc (the reference's acc, idle here);
  // expected outputs: after the n-th EN of a port, the data of its access n - (LH - 1)
  integer tok_l = 0, tok_s = 0;
  reg [511:0] qa [$], qb [$];
  integer ena = 0, enb = 0;
  task automatic cyc(input ea, input [63:0] wa, input [DW-1:0] aa, input [511:0] da,
                     input eb, input [63:0] wb, input [DW-1:0] ab, input [511:0] db);
    reg [511:0] va, vb; integer y;
    a_e <= ea; a_w <= wa; a_a <= aa; a_d <= da; b_e <= eb; b_w <= wb; b_a <= ab; b_d <= db;
    va = r_acc.m[aa]; vb = r_acc.m[ab];          // read before this cycle's writes
    for (y = 0; y < 64; y = y + 1) begin
      if (ea && wa[y]) r_acc.m[aa][8*y +: 8] = da[8*y +: 8];
      if (eb && wb[y]) r_acc.m[ab][8*y +: 8] = db[8*y +: 8];
    end
    if (ea) begin qa.push_back(va); ena = ena + 1; end
    if (eb) begin qb.push_back(vb); enb = enb + 1; end
    @(posedge clk_s); #0.01;
    if (ea && ena >= LH) begin
      if (a_q !== qa[ena - LH]) begin if (errs < 10) $display("ERR acc A read %0d dut %h exp %h", ena - LH, a_q, qa[ena - LH]); errs = errs + 1; end
    end
    if (eb && enb >= LH) begin
      if (b_q !== qb[enb - LH]) begin if (errs < 10) $display("ERR acc B read %0d dut %h exp %h", enb - LH, b_q, qb[enb - LH]); errs = errs + 1; end
    end
  endtask
  task automatic idle1(); a_e <= 0; b_e <= 0; a_w <= 0; b_w <= 0; @(posedge clk_s); #0.01; endtask
  // the last LH - 1 reads of a sequence come out with the next ENs: flush with reads of address 0
  task automatic flush(); integer y; for (y = 0; y < LH; y = y + 1) cyc(1, 0, 0, 0, 1, 0, 0, 0); idle1(); endtask

  // sweep all of acc through one port, EN gaps of gp %
  task automatic sweep(input integer port, input integer gp);
    integer y;
    for (y = 0; y < ADEP; y = y + 1) begin
      while (rnd() % 100 < gp) idle1();
      if (port == 0) cyc(1, 0, y, 0, 0, 0, 0, 0); else cyc(0, 0, 0, 0, 1, 0, y, 0);
    end
    flush();
  endtask

  // ALU-like: random reads / writes on both ports in the same cycles (no write to an address the other port uses that cycle)
  task automatic alu_mix(input integer nc);
    integer y, z; reg ea, eb; reg [63:0] wa, wb; reg [DW-1:0] aa, ab; reg [511:0] da, db;
    for (y = 0; y < nc; y = y + 1) begin
      if (rnd() % 100 < 15) begin idle1(); continue; end
      ea = rnd() % 8 != 0; eb = rnd() % 8 != 0;
      aa = rnd(); ab = rnd(); if (ab == aa) ab = ab + 1;
      wa = (rnd() % 6 == 0) ? {64{1'b1}} : 64'd0;
      wb = (rnd() % 2 == 0) ? {rnd(), rnd()} : 64'd0;
      for (z = 0; z < 16; z = z + 1) begin da[32*z +: 32] = rnd(); db[32*z +: 32] = rnd(); end
      cyc(ea, wa, aa, da, eb, wb, ab, db);
    end
    flush();
  endtask

  // HLS out writes, then a g2s token; the store port reads the last row right after the token arrives
  task automatic out_tok(input integer nw);
    integer y, z, s0; reg [DW-1:0] ad; reg [15:0] we; reg [127:0] dd;
    for (y = 0; y < nw; y = y + 1) begin
      ad = rnd(); we = (rnd() % 2) ? 16'hffff : rnd(); dd = {rnd(), rnd(), rnd(), rnd()};
      o_e <= 1; o_w <= we; o_a <= ad; o_d <= dd;
      for (z = 0; z < 16; z = z + 1) if (we[z]) r_out.m[ad][8*z +: 8] = dd[8*z +: 8];
      @(posedge clk_s);
    end
    o_e <= 0; o_w <= 0;
    s0 = d_s;
    ts_v <= 1; @(posedge clk_s); while (!ts_r) @(posedge clk_s); ts_v <= 0; tok_s = tok_s + 1;
    while (d_s == s0) @(posedge clk_s);
    so_e <= 1; so_a <= ad; @(posedge clk_s); @(posedge clk_s); @(posedge clk_s); #0.01; so_e <= 0;
    if (so_q !== r_out.m[ad]) begin if (errs < 10) $display("ERR out[%0d] right after the token dut %h exp %h", ad, so_q, r_out.m[ad]); errs = errs + 1; end
  endtask

  task automatic out_cmp(input integer bb);
    integer y;
    so_e <= 1;
    for (y = 0; y < ADEP + 1; y = y + 1) begin
      so_a <= y % ADEP; @(posedge clk_s); #0.01;
      if (y >= 1 && so_q !== r_out.m[y-1]) begin if (errs < 10) $display("ERR batch %0d out[%0d] dut %h ref %h", bb, y-1, so_q, r_out.m[y-1]); errs = errs + 1; end
    end
    so_e <= 0;
  endtask

  // HLS tokens pushed during the GEMM batches
  reg tok_go = 0;
  always @(posedge clk_s) if (tok_go && !tl_v && rnd() % 64 == 0) begin
    tl_v <= 1; @(posedge clk_s); while (!tl_r) @(posedge clk_s); tl_v <= 0; tok_l = tok_l + 1;
  end

  reg [511:0] v;
  integer x;
  initial begin
    if (!$value$plusargs("seed=%d", seed)) seed = 1;
    seed0 = seed;
    if (!$value$plusargs("b=%d", nb)) nb = 4;
    if (!$value$plusargs("n=%d", ni)) ni = 40;
    if (!$value$plusargs("gap=%d", gap)) gap = 30;
    if (!$value$plusargs("rstall=%d", rstall)) rstall = 0;
    iv = 0; riv = 0;
    for (k = 0; k < (1 << SW); k = k + 1) begin
      v[255:0] = {rnd(), rnd(), rnd(), rnd(), rnd(), rnd(), rnd(), rnd()}; d_inp.m[k] = v[IB-1:0]; r_inp.m[k] = v[IB-1:0];
    end
    for (k = 0; k < (1 << WW); k = k + 1) begin
      for (x = 0; x < N; x = x + 1) begin
        v[127:0] = {rnd(), rnd(), rnd(), rnd()};
        if (PK) for (e = 0; e < 16; e = e + 1) if (v[8*e +: 8] == 8'h80) v[8*e +: 8] = 8'h81;
        case (x)
          0: begin dw[0].m.m[k] = v[127:0]; rw[0].m.m[k] = v[127:0]; end   1: begin dw[1].m.m[k] = v[127:0]; rw[1].m.m[k] = v[127:0]; end
          2: begin dw[2].m.m[k] = v[127:0]; rw[2].m.m[k] = v[127:0]; end   3: begin dw[3].m.m[k] = v[127:0]; rw[3].m.m[k] = v[127:0]; end
          4: begin dw[4].m.m[k] = v[127:0]; rw[4].m.m[k] = v[127:0]; end   5: begin dw[5].m.m[k] = v[127:0]; rw[5].m.m[k] = v[127:0]; end
          6: begin dw[6].m.m[k] = v[127:0]; rw[6].m.m[k] = v[127:0]; end   7: begin dw[7].m.m[k] = v[127:0]; rw[7].m.m[k] = v[127:0]; end
          8: begin dw[8].m.m[k] = v[127:0]; rw[8].m.m[k] = v[127:0]; end   9: begin dw[9].m.m[k] = v[127:0]; rw[9].m.m[k] = v[127:0]; end
          10: begin dw[10].m.m[k] = v[127:0]; rw[10].m.m[k] = v[127:0]; end 11: begin dw[11].m.m[k] = v[127:0]; rw[11].m.m[k] = v[127:0]; end
          12: begin dw[12].m.m[k] = v[127:0]; rw[12].m.m[k] = v[127:0]; end 13: begin dw[13].m.m[k] = v[127:0]; rw[13].m.m[k] = v[127:0]; end
          14: begin dw[14].m.m[k] = v[127:0]; rw[14].m.m[k] = v[127:0]; end 15: begin dw[15].m.m[k] = v[127:0]; rw[15].m.m[k] = v[127:0]; end
        endcase
      end
    end
    for (k = 0; k < ADEP; k = k + 1) begin d_acc.m[k] = 0; r_acc.m[k] = 0; d_out.m[k] = 0; r_out.m[k] = 0; end
    for (k = 0; k < 300; k = k + 1) rum[k] = {rnd(), rnd()};
    repeat (4) @(posedge clk_s);
    rstn <= 1; rrst <= 0;
    for (k = 0; k < 300; k = k + 1) begin u_e <= 1; u_a <= k; u_d <= rum[k]; @(posedge clk_s); end
    u_e <= 0;
    repeat (8) @(posedge clk_s);
    sent = 0;
    for (b = 0; b < nb; b = b + 1) begin
      tok_go = 1;
      for (i = 0; i < ni; i = i + 1) begin
        reg [IW-1:0] d;
        while (rnd() % 100 < gap) @(posedge clk_s);
        make_insn(d);
        send(d); sent = sent + 1;
      end
      while (d_dn != sent || r_dn != sent) @(posedge clk_s);
      tok_go = 0;
      while (tl_v) @(posedge clk_s);
      repeat (2) @(posedge clk_s);
      // acc after the GEMMs: port A (gaps), out through the store port; then ALU-like traffic, HLS out writes + token
      sweep(0, b * 10);
      out_cmp(b);
      alu_mix(300 + rnd() % 600);
      out_tok(5 + rnd() % 30);
      repeat (3) @(posedge clk_s);
    end
    sweep(1, 20);
    sweep(0, 0);
    repeat (4) @(posedge clk_s);
    if (d_l != r_l + tok_l || d_s != r_s + tok_s) begin
      $display("ERR tokens g2l %0d / %0d + %0d, g2s %0d / %0d + %0d", d_l, r_l, tok_l, d_s, r_s, tok_s); errs = errs + 1;
    end
    if (derr != 0) begin $display("ERR gemm_2clka err %b", derr); errs = errs + 1; end
    $display("RESULT seed %0d tf %0.3f ts %0.3f LH %0d: batches %0d insns %0d done %0d / %0d g2l %0d g2s %0d errors %0d -> %s", seed0, tf, ts,
             LH, nb, sent, d_dn, r_dn, d_l, d_s, errs, errs == 0 ? "PASS" : "FAIL");
    $finish;
  end
  integer wd_c = 0, wd_d = -1;
  always @(posedge clk_s) begin
    if (d_dn + r_dn != wd_d || (d_dn == sent && r_dn == sent)) begin wd_d = d_dn + r_dn; wd_c = 0; end
    else wd_c = wd_c + 1;
    if (wd_c == 20000) begin
      $display("TIMEOUT sent %0d done %0d / %0d (dut ir %b busy %b %b, ref rir %b busy %b)", sent, d_dn, r_dn, ir,
               dut.x_busy, dut.g_busy, rir, rxb);
      $finish;
    end
  end
endmodule
