// #### JO added (2026-12-02, docs/evta_gemm_2clk.md §5): gemm_2clk (clk_f = 2 x clk_s) against the same units on one clock
// (sa_uexp + gemm_sa on clk_s, the single-clock reference) on random GEMM programs:
//   batches of random instructions (random uops, loop counts, factors, reset / bias / rq / dw / emit / token bits), sent on
//   the clk_s side with random gaps; between batches (after every done is back) the clk_s side writes random acc rows
//   through the HLS port B and reads all of acc back through port A (latency 2) and out through the store port.
//   Compared: acc and out after each batch (DUT through its clk_s ports, reference directly), done / g2l / g2s counts.
// plusargs: seed=<n>, b=<batches> (default 4), n=<instructions per batch> (default 40), gap=<% idle>
`timescale 1ns / 1ps
module tb_gemm_2clk;
  localparam N = 16, DW = 12, SW = 12, WW = 11, UA = 13, IT = 14;
  localparam IW = UA + (UA + 1) + 2 * IT + 2 * DW + 2 * SW + 2 * WW + 29;
  localparam OW = DW + SW + WW + 32;
  localparam ADEP = 1 << DW;
  // clk_f period 2, clk_s period 4, rising edges together at 1, 5, 9, ...
  reg clk_f = 0, clk_s = 0;
  always #1 clk_f = !clk_f;
  initial begin #1 clk_s = 1; forever #2 clk_s = !clk_s; end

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
  wire [SW-1:0] inp_addr; wire [127:0] inp_data;
  wire [WW*N-1:0] wgt_addr; wire [128*N-1:0] wgt_data;
  wire aa_en, ab_en, oa_en; wire [63:0] aa_we, ab_we; wire [15:0] oa_we; wire [DW-1:0] aa_addr, ab_addr, oa_addr;
  wire [511:0] aa_din, ab_din, aa_dout, ab_dout; wire [127:0] oa_din;
  gemm_2clk #(.N(N), .DW(DW), .SW(SW), .WW(WW), .DWU(1), .UA(UA), .IT(IT)) dut (
    .clk_f(clk_f), .clk_s(clk_s), .rstn(rstn),
    .s_insn_tdata(it), .s_insn_tvalid(iv), .s_insn_tready(ir),
    .m_done_tvalid(dv), .m_done_tready(1'b1), .m_g2l_tvalid(lv), .m_g2l_tready(1'b1), .m_g2s_tvalid(sv), .m_g2s_tready(1'b1),
    .uw_en(u_e), .uw_addr(u_a), .uw_data(u_d),
    .hls_acc_a_en(a_e), .hls_acc_a_we(a_w), .hls_acc_a_addr(a_a), .hls_acc_a_din(a_d), .hls_acc_a_dout(a_q),
    .hls_acc_b_en(b_e), .hls_acc_b_we(b_w), .hls_acc_b_addr(b_a), .hls_acc_b_din(b_d), .hls_acc_b_dout(b_q),
    .hls_out_en(1'b0), .hls_out_we(16'd0), .hls_out_addr({DW{1'b0}}), .hls_out_din(128'd0), .hls_out_dout(),
    .inp_addr(inp_addr), .inp_data(inp_data), .wgt_addr(wgt_addr), .wgt_data(wgt_data),
    .acc_a_en(aa_en), .acc_a_we(aa_we), .acc_a_addr(aa_addr), .acc_a_din(aa_din), .acc_a_dout(aa_dout),
    .acc_b_en(ab_en), .acc_b_we(ab_we), .acc_b_addr(ab_addr), .acc_b_din(ab_din), .acc_b_dout(ab_dout),
    .out_a_en(oa_en), .out_a_we(oa_we), .out_a_addr(oa_addr), .out_a_din(oa_din));
  genvar j;
  generate for (j = 0; j < N; j = j + 1) begin : dw
    ooc_bram_be #(.AW(WW), .W(128)) m (.clka(clk_s), .a_en(1'b0), .a_we(16'd0), .a_addr({WW{1'b0}}), .a_din(128'd0), .a_dout(),
      .clkb(clk_f), .b_en(1'b1), .b_we(16'd0), .b_addr(wgt_addr[WW*j +: WW]), .b_din(128'd0), .b_dout(wgt_data[128*j +: 128]));
  end endgenerate
  ooc_bram_be #(.AW(SW), .W(128)) d_inp (.clka(clk_s), .a_en(1'b0), .a_we(16'd0), .a_addr({SW{1'b0}}), .a_din(128'd0), .a_dout(),
    .clkb(clk_f), .b_en(1'b1), .b_we(16'd0), .b_addr(inp_addr), .b_din(128'd0), .b_dout(inp_data));
  ooc_bram_be #(.AW(DW), .W(512)) d_acc (.clka(clk_f), .a_en(aa_en), .a_we(aa_we), .a_addr(aa_addr), .a_din(aa_din), .a_dout(aa_dout),
    .clkb(clk_f), .b_en(ab_en), .b_we(ab_we), .b_addr(ab_addr), .b_din(ab_din), .b_dout(ab_dout));
  ooc_bram_be #(.AW(DW), .W(128)) d_out (.clka(clk_f), .a_en(oa_en), .a_we(oa_we), .a_addr(oa_addr), .a_din(oa_din), .a_dout(),
    .clkb(clk_s), .b_en(so_e), .b_we(16'd0), .b_addr(so_a), .b_din(128'd0), .b_dout(so_q));

  // ======================= reference: one clock (clk_s) =======================
  reg rrst = 1;
  reg [IW-1:0] rit; reg riv; wire rir;
  wire [UA-1:0] rua; wire rue; reg [63:0] rud, rud1;
  reg [63:0] rum [0:(1<<UA)-1];
  always @(posedge clk_s) begin rud1 <= rum[rua]; rud <= rud1; end
  wire [OW-1:0] rsu; wire rsv, rsr, rxb;
  sa_uexp #(.DW(DW), .SW(SW), .WW(WW), .UA(UA), .IT(IT), .U_RD(2)) rux (
    .clk(clk_s), .rst(rrst), .s_insn_tdata(rit), .s_insn_tvalid(riv), .s_insn_tready(rir),
    .uop_addr(rua), .uop_en(rue), .uop_data(rud), .m_uop_tdata(rsu), .m_uop_tvalid(rsv), .m_uop_tready(rsr), .busy(rxb));
  wire rdv, rlv, rsv2;
  wire [SW-1:0] r_ia; wire [127:0] r_id; wire [WW*N-1:0] r_wa; wire [128*N-1:0] r_wd;
  wire r_are, r_awe, r_owe; wire [DW-1:0] r_ara, r_awa, r_owa; wire [511:0] r_ard, r_awd; wire [127:0] r_owd;
  // #### JO added (2026-12-03): plusarg rstall=<% of cycles> stalls the reference's step stream (as the HLS gemm_sa_issue loop
  // #### did between instructions), so the DUT's back-to-back steps are compared with paced ones
  integer rstall = 0; reg rgo = 1'b1;
  always @(posedge clk_s) rgo <= ($unsigned($random) % 100) >= rstall;
  wire rsr_sa;
  assign rsr = rsr_sa && rgo;
  gemm_sa #(.N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(2), .DWU(1)) rsa (
    .clk(clk_s), .rstn(!rrst), .s_uop_tdata(rsu), .s_uop_tvalid(rsv && rgo), .s_uop_tready(rsr_sa),
    .m_done_tdata(), .m_done_tvalid(rdv), .m_done_tready(1'b1),
    .m_g2l_tvalid(rlv), .m_g2l_tready(1'b1), .m_g2s_tvalid(rsv2), .m_g2s_tready(1'b1),
    .inp_en(), .inp_addr(r_ia), .inp_data(r_id), .wgt_en(), .wgt_addr(r_wa), .wgt_data(r_wd),
    .acc_rd_en(r_are), .acc_rd_addr(r_ara), .acc_rd_data(r_ard), .acc_wr_en(r_awe), .acc_wr_addr(r_awa), .acc_wr_data(r_awd),
    .out_wr_en(r_owe), .out_wr_addr(r_owa), .out_wr_data(r_owd), .busy());
  generate for (j = 0; j < N; j = j + 1) begin : rw
    ooc_bram_be #(.AW(WW), .W(128)) m (.clka(clk_s), .a_en(1'b1), .a_we(16'd0), .a_addr(r_wa[WW*j +: WW]), .a_din(128'd0), .a_dout(r_wd[128*j +: 128]),
      .clkb(clk_s), .b_en(1'b0), .b_we(16'd0), .b_addr({WW{1'b0}}), .b_din(128'd0), .b_dout());
  end endgenerate
  ooc_bram_be #(.AW(SW), .W(128)) r_inp (.clka(clk_s), .a_en(1'b1), .a_we(16'd0), .a_addr(r_ia), .a_din(128'd0), .a_dout(r_id),
    .clkb(clk_s), .b_en(1'b0), .b_we(16'd0), .b_addr({SW{1'b0}}), .b_din(128'd0), .b_dout());
  ooc_bram_be #(.AW(DW), .W(512)) r_acc (.clka(clk_s), .a_en(1'b1), .a_we(64'd0), .a_addr(r_ara), .a_din(512'd0), .a_dout(r_ard),
    .clkb(clk_s), .b_en(r_awe), .b_we({64{r_awe}}), .b_addr(r_awa), .b_din(r_awd), .b_dout());
  ooc_bram_be #(.AW(DW), .W(128)) r_out (.clka(clk_s), .a_en(r_owe), .a_we({16{r_owe}}), .a_addr(r_owa), .a_din(r_owd), .a_dout(),
    .clkb(clk_s), .b_en(1'b0), .b_we(16'd0), .b_addr({DW{1'b0}}), .b_din(128'd0), .b_dout());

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

  reg [511:0] v;
  integer x, nwr;
  initial begin
    if (!$value$plusargs("seed=%d", seed)) seed = 1;
    seed0 = seed;
    if (!$value$plusargs("b=%d", nb)) nb = 4;
    if (!$value$plusargs("n=%d", ni)) ni = 40;
    if (!$value$plusargs("gap=%d", gap)) gap = 30;
    if (!$value$plusargs("rstall=%d", rstall)) rstall = 0;
    iv = 0; riv = 0;
    // contents: inp / wgt random, acc / out 0, uops 0..299 random (the same in both)
    for (k = 0; k < (1 << SW); k = k + 1) begin v[127:0] = {rnd(), rnd(), rnd(), rnd()}; d_inp.m[k] = v[127:0]; r_inp.m[k] = v[127:0]; end
    for (k = 0; k < (1 << WW); k = k + 1) begin
      for (x = 0; x < N; x = x + 1) begin
        v[127:0] = {rnd(), rnd(), rnd(), rnd()};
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
    // uops into the DUT's uop memory through its clk_s write port
    for (k = 0; k < 300; k = k + 1) begin u_e <= 1; u_a <= k; u_d <= rum[k]; @(posedge clk_s); end
    u_e <= 0;
    repeat (8) @(posedge clk_s);
    sent = 0;
    for (b = 0; b < nb; b = b + 1) begin
      // GEMM batch
      for (i = 0; i < ni; i = i + 1) begin
        reg [IW-1:0] d;
        while (rnd() % 100 < gap) @(posedge clk_s);
        make_insn(d);
        send(d); sent = sent + 1;
      end
      // wait for every done (the clk_s side drains before touching acc)
      while (d_dn != sent || r_dn != sent) @(posedge clk_s);
      repeat (2) @(posedge clk_s);
      // compare acc through HLS port A (latency 2, EN held) and out through the store port (latency 2)
      a_e <= 1;
      for (k = 0; k < ADEP + 1; k = k + 1) begin
        a_a <= k % ADEP; so_e <= 1; so_a <= k % ADEP;
        @(posedge clk_s);
        #0.1;
        if (k >= 1) begin
          if (a_q !== r_acc.m[k-1]) begin if (errs < 10) $display("ERR batch %0d acc[%0d] dut %h ref %h", b, k-1, a_q, r_acc.m[k-1]); errs = errs + 1; end
          if (so_q !== r_out.m[k-1]) begin if (errs < 10) $display("ERR batch %0d out[%0d] dut %h ref %h", b, k-1, so_q, r_out.m[k-1]); errs = errs + 1; end
        end
      end
      a_e <= 0; so_e <= 0;
      // ALU-like writes through HLS port B: random rows, random byte enables
      nwr = 20 + rnd() % 40;
      for (k = 0; k < nwr; k = k + 1) begin
        reg [DW-1:0] ad; reg [63:0] we; reg [511:0] dd;
        ad = rnd(); we = {rnd(), rnd()}; for (x = 0; x < 16; x = x + 1) dd[32*x +: 32] = rnd();
        b_e <= 1; b_a <= ad; b_w <= we; b_d <= dd;
        for (x = 0; x < 64; x = x + 1) if (we[x]) r_acc.m[ad][8*x +: 8] = dd[8*x +: 8];
        @(posedge clk_s);
        if (rnd() % 3 == 0) begin b_e <= 0; @(posedge clk_s); end
      end
      b_e <= 0;
      repeat (3) @(posedge clk_s);
    end
    // final acc check after the last writes
    a_e <= 1;
    for (k = 0; k < ADEP + 1; k = k + 1) begin
      a_a <= k % ADEP; @(posedge clk_s); #0.1;
      if (k >= 1 && a_q !== r_acc.m[k-1]) begin if (errs < 10) $display("ERR final acc[%0d] dut %h ref %h", k-1, a_q, r_acc.m[k-1]); errs = errs + 1; end
    end
    a_e <= 0;
    repeat (4) @(posedge clk_s);
    if (d_l != r_l || d_s != r_s) begin $display("ERR tokens g2l %0d / %0d, g2s %0d / %0d", d_l, r_l, d_s, r_s); errs = errs + 1; end
    $display("RESULT seed %0d: batches %0d insns %0d done %0d / %0d g2l %0d g2s %0d errors %0d -> %s", seed0, nb, sent, d_dn, r_dn,
             d_l, d_s, errs, errs == 0 ? "PASS" : "FAIL");
    $finish;
  end
  // watchdog: done counts unchanged for 20,000 clk_s cycles while instructions are out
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
