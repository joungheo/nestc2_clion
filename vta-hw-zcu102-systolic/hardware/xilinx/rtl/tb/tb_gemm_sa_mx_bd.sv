// #### JO added (2026-12-01, docs/evta_fusion_gemm_design.md §10): gemm_sa_mx_bd (gemm_sa_mx + its banked SRAMs sa_mem_mx)
// against gemm_sa, from tb_gemm_sa_mx.sv: inp written through ld_inp (the load port), acc initialised through hls_acc_b and out
// cleared through hls_out (the HLS ports, busy 0), the program run, then acc read back through hls_acc_a and out through
// st_out (the store port). usage: rtl/tb/run_gemm_sa_mx.sh with TB=bd.
// ---- the original header:
// #### JO added (2026-11-29, MAC scaling study): gemm_sa_mx (PX 1, CA arrays) against gemm_sa on the same random program
// (from tb_gemm_sa_px.sv).  gemm_sa gets every mx uop as its CA x (pair ? 2 : 1) uops (src + i, dst + j KS + i,
// wgt + j WKO; bias rows src + j); gemm_sa_mx gets the uops on banked memories (inp 2 banks by e[0], acc / out
// NB = 2 CA banks, entry = NB address + bank).  KS (% NB == 2) and WKO random but fixed over the program (the ports of
// gemm_sa_mx are constant per instruction and not carried with the uops).  Final acc and out equal, done / tokens too.
// #### JO changed (2026-12-01, docs/evta_fusion_gemm_design.md §10): KS, WKO and c1 (only array 0) random per instruction in
// the uop; inp has bytes -128, which gemm_sa_mx (XCLIP) takes as -127: the reference reads a copy with -128 -> -127.
// plusargs: +seed=<n> +gap=<0..99>.   usage: rtl/tb/run_gemm_sa_mx.sh [seeds] (CA=<1|2|4>)
`timescale 1ns / 1ps
module tb_gemm_sa_mx_bd;
  parameter CA = 2;
  parameter XC = 1;   // gemm_sa_mx XCLIP (0: the test must fail)
  localparam N = 16, DW = 12, SW = 12, WW = 11, L_RD = 2;
  localparam NI = 256, NWB = 16, NA = 512, NINSN = 16, MAXU = 16384, NB = 2 * CA;

  reg clk = 0, rstn = 0;
  always #1.25 clk = ~clk;

  // ---------------- shared initial memories ----------------
  reg [127:0] inp_mem [0:NI-1];
  reg [127:0] inp_ref [0:NI-1];    // -128 -> -127
  reg [127:0] wgt_bank [0:N-1][0:NWB-1];
  reg [511:0] acc_init [0:NA-1];

  // ---------------- reference: gemm_sa ----------------
  reg  [67:0] ru [0:MAXU-1];  integer nru;      // unpaired program
  reg  [91:0] pu [0:MAXU-1];  integer npu;      // paired program
  reg  [66:0] r_d;  reg r_v;  wire r_r;
  wire [7:0] r_dd; wire r_dv; wire r_g2l, r_g2s;
  wire r_inp_en; wire [SW-1:0] r_inp_addr; wire [N-1:0] r_wgt_en; wire [WW*N-1:0] r_wgt_addr;
  wire r_acc_rd_en, r_acc_wr_en, r_out_wr_en, r_busy;
  wire [DW-1:0] r_acc_rd_addr, r_acc_wr_addr, r_out_wr_addr;
  wire [32*N-1:0] r_acc_wr_data; wire [8*N-1:0] r_out_wr_data;
  reg [511:0] r_acc [0:NA-1]; reg [127:0] r_out [0:NA-1];
  reg [127:0] r_inp_p [0:L_RD-1]; reg [127:0] r_wgt_p [0:N-1][0:L_RD-1]; reg [511:0] r_acc_p0, r_acc_p1;

  // ---------------- DUT: gemm_sa_mx ----------------
  localparam LB = (NB == 2) ? 1 : (NB == 4) ? 2 : 3;
  reg  [91:0] p_d;  reg p_v;  wire p_r;
  wire [7:0] p_dd; wire p_dv; wire p_g2l, p_g2s;
  wire [1:0] p_inp_en; wire [2*SW-3:0] p_inp_addr; wire [N-1:0] p_wgt_en; wire [WW*N-1:0] p_wgt_addr;
  wire [NB-1:0] p_acc_rd_en, p_acc_wr_en, p_out_wr_en; wire p_busy;
  wire [NB*(DW-LB)-1:0] p_acc_rd_addr, p_acc_wr_addr, p_out_wr_addr;
  wire [NB*32*N-1:0] p_acc_wr_data; wire [NB*8*N-1:0] p_out_wr_data;
  reg [511:0] p_acc [0:NA-1]; reg [127:0] p_out [0:NA-1];
  reg [255:0] p_inp_p [0:L_RD-1]; reg [127:0] p_wgt_p [0:N-1][0:L_RD-1]; reg [NB*512-1:0] p_acc_p0, p_acc_p1;

  integer j, s, bk;
  always @(posedge clk) begin
    // reference memories
    r_inp_p[0] <= r_inp_en ? inp_ref[r_inp_addr] : 128'bx;
    for (s = 1; s < L_RD; s = s + 1) r_inp_p[s] <= r_inp_p[s-1];
    for (j = 0; j < N; j = j + 1) begin
      r_wgt_p[j][0] <= r_wgt_en[j] ? wgt_bank[j][r_wgt_addr[WW*j +: WW]] : 128'bx;
      for (s = 1; s < L_RD; s = s + 1) r_wgt_p[j][s] <= r_wgt_p[j][s-1];
    end
    r_acc_p0 <= r_acc_rd_en ? r_acc[r_acc_rd_addr] : 512'bx; r_acc_p1 <= r_acc_p0;
    if (r_acc_wr_en) r_acc[r_acc_wr_addr] <= r_acc_wr_data;
    if (r_out_wr_en) r_out[r_out_wr_addr] <= r_out_wr_data;
    for (j = 0; j < N; j = j + 1) begin
      p_wgt_p[j][0] <= p_wgt_en[j] ? wgt_bank[j][p_wgt_addr[WW*j +: WW]] : 128'bx;
      for (s = 1; s < L_RD; s = s + 1) p_wgt_p[j][s] <= p_wgt_p[j][s-1];
    end
  end
  wire [128*N-1:0] r_wgt_data, p_wgt_data;
  genvar g;
  generate for (g = 0; g < N; g = g + 1) begin : wd
    assign r_wgt_data[128*g +: 128] = r_wgt_p[g][L_RD-1];
    assign p_wgt_data[128*g +: 128] = p_wgt_p[g][L_RD-1];
  end endgenerate

  gemm_sa #(.N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(L_RD), .DWU(0)) ref_sa (
    .clk(clk), .rstn(rstn), .s_uop_tdata(r_d), .s_uop_tvalid(r_v), .s_uop_tready(r_r),
    .m_done_tdata(r_dd), .m_done_tvalid(r_dv), .m_done_tready(1'b1),
    .m_g2l_tvalid(r_g2l), .m_g2l_tready(1'b1), .m_g2s_tvalid(r_g2s), .m_g2s_tready(1'b1),
    .inp_en(r_inp_en), .inp_addr(r_inp_addr), .inp_data(r_inp_p[L_RD-1]),
    .wgt_en(r_wgt_en), .wgt_addr(r_wgt_addr), .wgt_data(r_wgt_data),
    .acc_rd_en(r_acc_rd_en), .acc_rd_addr(r_acc_rd_addr), .acc_rd_data(r_acc_p1),
    .acc_wr_en(r_acc_wr_en), .acc_wr_addr(r_acc_wr_addr), .acc_wr_data(r_acc_wr_data),
    .out_wr_en(r_out_wr_en), .out_wr_addr(r_out_wr_addr), .out_wr_data(r_out_wr_data), .busy(r_busy));

  // HLS / load / store ports of the wrapper
  reg [31:0] ha_addr = 0, hb_addr = 0, ho_addr = 0, li_addr = 0, so_addr = 0;
  reg ha_en = 0, hb_en = 0, ho_en = 0, li_en = 0, so_en = 0;
  reg [63:0] hb_we = 0; reg [15:0] ho_we = 0, li_we = 0;
  reg [511:0] hb_din = 0; reg [127:0] ho_din = 0, li_din = 0;
  wire [511:0] ha_dout, hb_dout; wire [127:0] ho_dout, so_dout, li_dout;
  wire [128*N-1:0] wd_bd;
  wire [31:0] wa_bd [0:N-1];
  gemm_sa_mx_bd #(.CA(CA), .LS(2), .UB(96)) dut (
    .clk(clk), .rstn(rstn), .s_uop_tdata({4'd0, p_d}), .s_uop_tvalid(p_v), .s_uop_tready(p_r),
    .m_done_tdata(p_dd), .m_done_tvalid(p_dv), .m_done_tready(1'b1),
    .s_g2l_tdata(8'd0), .s_g2l_tvalid(1'b0), .s_g2l_tready(), .m_g2l_tdata(), .m_g2l_tvalid(p_g2l), .m_g2l_tready(1'b1),
    .s_g2s_tdata(8'd0), .s_g2s_tvalid(1'b0), .s_g2s_tready(), .m_g2s_tdata(), .m_g2s_tvalid(p_g2s), .m_g2s_tready(1'b1),
    .hls_acc_a_addr(ha_addr), .hls_acc_a_clk(clk), .hls_acc_a_din(512'd0), .hls_acc_a_dout(ha_dout), .hls_acc_a_en(ha_en), .hls_acc_a_we(64'd0), .hls_acc_a_rst(1'b0),
    .hls_acc_b_addr(hb_addr), .hls_acc_b_clk(clk), .hls_acc_b_din(hb_din), .hls_acc_b_dout(hb_dout), .hls_acc_b_en(hb_en), .hls_acc_b_we(hb_we), .hls_acc_b_rst(1'b0),
    .hls_out_addr(ho_addr), .hls_out_clk(clk), .hls_out_din(ho_din), .hls_out_dout(ho_dout), .hls_out_en(ho_en), .hls_out_we(ho_we), .hls_out_rst(1'b0),
    .ld_inp_addr(li_addr), .ld_inp_clk(clk), .ld_inp_din(li_din), .ld_inp_dout(li_dout), .ld_inp_en(li_en), .ld_inp_we(li_we), .ld_inp_rst(1'b0),
    .st_out_addr(so_addr), .st_out_clk(clk), .st_out_din(128'd0), .st_out_dout(so_dout), .st_out_en(so_en), .st_out_we(16'd0), .st_out_rst(1'b0),
    .mem_wgt0_addr(wa_bd[0]), .mem_wgt0_clk(), .mem_wgt0_din(), .mem_wgt0_dout(wd_bd[128*0 +: 128]), .mem_wgt0_en(), .mem_wgt0_we(), .mem_wgt0_rst(),
    .mem_wgt1_addr(wa_bd[1]), .mem_wgt1_clk(), .mem_wgt1_din(), .mem_wgt1_dout(wd_bd[128*1 +: 128]), .mem_wgt1_en(), .mem_wgt1_we(), .mem_wgt1_rst(),
    .mem_wgt2_addr(wa_bd[2]), .mem_wgt2_clk(), .mem_wgt2_din(), .mem_wgt2_dout(wd_bd[128*2 +: 128]), .mem_wgt2_en(), .mem_wgt2_we(), .mem_wgt2_rst(),
    .mem_wgt3_addr(wa_bd[3]), .mem_wgt3_clk(), .mem_wgt3_din(), .mem_wgt3_dout(wd_bd[128*3 +: 128]), .mem_wgt3_en(), .mem_wgt3_we(), .mem_wgt3_rst(),
    .mem_wgt4_addr(wa_bd[4]), .mem_wgt4_clk(), .mem_wgt4_din(), .mem_wgt4_dout(wd_bd[128*4 +: 128]), .mem_wgt4_en(), .mem_wgt4_we(), .mem_wgt4_rst(),
    .mem_wgt5_addr(wa_bd[5]), .mem_wgt5_clk(), .mem_wgt5_din(), .mem_wgt5_dout(wd_bd[128*5 +: 128]), .mem_wgt5_en(), .mem_wgt5_we(), .mem_wgt5_rst(),
    .mem_wgt6_addr(wa_bd[6]), .mem_wgt6_clk(), .mem_wgt6_din(), .mem_wgt6_dout(wd_bd[128*6 +: 128]), .mem_wgt6_en(), .mem_wgt6_we(), .mem_wgt6_rst(),
    .mem_wgt7_addr(wa_bd[7]), .mem_wgt7_clk(), .mem_wgt7_din(), .mem_wgt7_dout(wd_bd[128*7 +: 128]), .mem_wgt7_en(), .mem_wgt7_we(), .mem_wgt7_rst(),
    .mem_wgt8_addr(wa_bd[8]), .mem_wgt8_clk(), .mem_wgt8_din(), .mem_wgt8_dout(wd_bd[128*8 +: 128]), .mem_wgt8_en(), .mem_wgt8_we(), .mem_wgt8_rst(),
    .mem_wgt9_addr(wa_bd[9]), .mem_wgt9_clk(), .mem_wgt9_din(), .mem_wgt9_dout(wd_bd[128*9 +: 128]), .mem_wgt9_en(), .mem_wgt9_we(), .mem_wgt9_rst(),
    .mem_wgt10_addr(wa_bd[10]), .mem_wgt10_clk(), .mem_wgt10_din(), .mem_wgt10_dout(wd_bd[128*10 +: 128]), .mem_wgt10_en(), .mem_wgt10_we(), .mem_wgt10_rst(),
    .mem_wgt11_addr(wa_bd[11]), .mem_wgt11_clk(), .mem_wgt11_din(), .mem_wgt11_dout(wd_bd[128*11 +: 128]), .mem_wgt11_en(), .mem_wgt11_we(), .mem_wgt11_rst(),
    .mem_wgt12_addr(wa_bd[12]), .mem_wgt12_clk(), .mem_wgt12_din(), .mem_wgt12_dout(wd_bd[128*12 +: 128]), .mem_wgt12_en(), .mem_wgt12_we(), .mem_wgt12_rst(),
    .mem_wgt13_addr(wa_bd[13]), .mem_wgt13_clk(), .mem_wgt13_din(), .mem_wgt13_dout(wd_bd[128*13 +: 128]), .mem_wgt13_en(), .mem_wgt13_we(), .mem_wgt13_rst(),
    .mem_wgt14_addr(wa_bd[14]), .mem_wgt14_clk(), .mem_wgt14_din(), .mem_wgt14_dout(wd_bd[128*14 +: 128]), .mem_wgt14_en(), .mem_wgt14_we(), .mem_wgt14_rst(),
    .mem_wgt15_addr(wa_bd[15]), .mem_wgt15_clk(), .mem_wgt15_din(), .mem_wgt15_dout(wd_bd[128*15 +: 128]), .mem_wgt15_en(), .mem_wgt15_we(), .mem_wgt15_rst(),
    .busy(p_busy));
  // wgt banks as BRAM port B with the output register (latency 2), enable always on
  reg [127:0] wq1 [0:N-1]; reg [127:0] wq2 [0:N-1];
  generate for (g = 0; g < N; g = g + 1) begin : wbd
    always @(posedge clk) begin wq1[g] <= wgt_bank[g][wa_bd[g][4 +: WW]]; wq2[g] <= wq1[g]; end
    assign wd_bd[128*g +: 128] = wq2[g];
  end endgenerate

  // ---------------- program ----------------
  integer seed0, seed, gap, k, i, n, L, w, rs, bi, dst, src, pr, nl, b, jj, ii, KS, WKO, nx, xi, c1, ncx;
  reg [23:0] rq;
  function integer rnd(input integer lo, input integer hi);
    rnd = lo + ($unsigned($random(seed)) % (hi - lo + 1));
  endfunction
  // uop = {pair, emit, dw, rq, bias, g2s, g2l, first, last, reset, wgt, src, dst}
  function [67:0] mk(input pair, input [23:0] q, input bias, input [1:0] tok, input first, input last, input reset,
                     input [WW-1:0] wg, input [SW-1:0] sr, input [DW-1:0] ds);
    mk = {pair, 2'b00, q, bias, tok, first, last, reset, wg, sr, ds};
  endfunction

  integer r_sent, p_sent, r_done, p_done, r_ng2l, r_ng2s, p_ng2l, p_ng2s, cyc, bad_acc, bad_out, cpx0, cpx1, cr0, cr1;
  initial begin
    if (!$value$plusargs("seed=%d", seed)) seed = 1;
    seed0 = seed;
    if (!$value$plusargs("gap=%d", gap)) gap = 0;
    for (k = 0; k < NI; k = k + 1)
      for (i = 0; i < N; i = i + 1) begin
        inp_mem[k][8*i +: 8] = (rnd(0, 9) == 0) ? -128 : rnd(-127, 127);
        inp_ref[k][8*i +: 8] = (inp_mem[k][8*i +: 8] == 8'h80) ? 8'h81 : inp_mem[k][8*i +: 8];
      end
    for (b = 0; b < NWB; b = b + 1)
      for (j = 0; j < N; j = j + 1)
        for (i = 0; i < N; i = i + 1) wgt_bank[j][b][8*i +: 8] = rnd(-128, 127);
    for (k = 0; k < NA; k = k + 1) begin
      for (i = 0; i < N; i = i + 1) acc_init[k][32*i +: 32] = rnd(-100000, 100000);
      if (k >= NA - 16 && k % NB != 0) acc_init[k] = acc_init[k - k % NB];   // bias rows: NB copies (vtalib biasRep4, 2026-12-02)
      r_acc[k] = acc_init[k]; p_acc[k] = acc_init[k]; r_out[k] = 0; p_out[k] = 0;
    end
    nru = 0; npu = 0; nl = 0; ncx = 0;
    for (n = 0; n < NINSN; n = n + 1) begin
      KS = 2 + NB * rnd(1, 4); WKO = rnd(1, 3); c1 = (rnd(0, 3) == 0); ncx = ncx + c1;
      w  = rnd(0, NWB - 1 - (CA - 1) * WKO);
      rs = (rnd(0, 3) == 0);                      // reset instruction
      bi = rs && rnd(0, 1);                       // bias reset
      rq = 0;
      if (rnd(0, 1)) begin
        rq[0] = 1; rq[2:1] = rnd(0, 2); rq[7:3] = rnd(0, 12);
        rq[15:8] = rnd(-128, -1); rq[23:16] = rnd(0, 127);
      end
      L = rnd(1, 40);
      for (k = 0; k < L; k = k + 1) begin
        pr  = (rnd(0, 4) != 0);
        dst = (rnd(0, 2) == 0) ? rnd(0, 9) : rnd(0, NA - 18 - (CA - 1) * KS);  // a third into a small pool: forwarding; writes below NA - 16
        if (bi) begin
          src = NB * rnd((NA - 16) / NB, NA / NB - CA);   // bias rows: NB copies per block, array j reads src + j NB (2026-12-02)
        end else src = rnd(0, NI - 2);
        pu[npu] = {WKO[WW-1:0], KS[DW-1:0], c1[0], mk(pr, rq, bi, (k == L - 1) ? rnd(0, 3) : 2'd0, k == 0, k == L - 1, rs, w, src, dst)};
        nx = (c1 ? 1 : CA) * (pr ? 2 : 1);
        for (jj = 0; jj < (c1 ? 1 : CA); jj = jj + 1)
          for (ii = 0; ii < (pr ? 2 : 1); ii = ii + 1) begin
            xi = jj * (pr ? 2 : 1) + ii;
            ru[nru] = mk(0, rq, bi, (k == L - 1 && xi == nx - 1) ? pu[npu][39:38] : 2'd0, k == 0 && xi == 0,
                         k == L - 1 && xi == nx - 1, rs, w + jj * WKO, bi ? src + jj * NB : src + ii, dst + jj * KS + ii);
            nru = nru + 1;
          end
        npu = npu + 1;
      end
      nl = nl + 1;
    end

    r_v = 0; p_v = 0; r_sent = 0; p_sent = 0; r_done = 0; p_done = 0; cyc = 0;
    r_ng2l = 0; r_ng2s = 0; p_ng2l = 0; p_ng2s = 0; cr0 = -1; cpx0 = -1; cr1 = 0; cpx1 = 0;
    #200;                                       // glbl GSR
    @(posedge clk); rstn <= 1;
    repeat (4) @(posedge clk);
    // fill the wrapper's SRAMs through the load / HLS ports (busy 0)
    for (k = 0; k < 4096; k = k + 1) begin
      @(posedge clk);
      li_en <= k < NI; li_we <= 16'hffff; li_addr <= k * 16; li_din <= k < NI ? inp_mem[k] : 0;
      hb_en <= k < NA; hb_we <= {64{1'b1}}; hb_addr <= k * 64; hb_din <= k < NA ? acc_init[k] : 0;
      ho_en <= k < NA; ho_we <= 16'hffff; ho_addr <= k * 16; ho_din <= 0;
    end
    @(posedge clk); li_en <= 0; hb_en <= 0; ho_en <= 0; li_we <= 0; hb_we <= 0; ho_we <= 0;
    repeat (4) @(posedge clk);
    while (r_done < nl || p_done < nl || r_busy || p_busy) begin
      @(posedge clk);
      cyc = cyc + 1;
      if (r_v && r_r) begin r_sent = r_sent + 1; if (cr0 < 0) cr0 = cyc; end
      if (p_v && p_r) begin p_sent = p_sent + 1; if (cpx0 < 0) cpx0 = cyc; end
      if (r_dv) begin r_done = r_done + 1; cr1 = cyc; end
      if (p_dv) begin p_done = p_done + 1; cpx1 = cyc; end
      if (r_g2l) r_ng2l = r_ng2l + 1;  if (r_g2s) r_ng2s = r_ng2s + 1;
      if (p_g2l) p_ng2l = p_ng2l + 1;  if (p_g2s) p_ng2s = p_ng2s + 1;
      if (r_sent < nru && ($urandom % 100) >= gap) begin r_v <= 1; r_d <= ru[r_sent][66:0]; end else r_v <= 0;
      if (r_v && r_r && r_sent >= nru) r_v <= 0;
      if (p_sent < npu && ($urandom % 100) >= gap) begin p_v <= 1; p_d <= pu[p_sent]; end else p_v <= 0;
      if (p_v && p_r && p_sent >= npu) p_v <= 0;
      if (cyc > 400000) begin $display("RESULT FAIL timeout seed %0d: ref %0d/%0d mx %0d/%0d sent %0d/%0d", seed0, r_done, nl, p_done, nl, p_sent, npu); $finish; end
    end
    repeat (8) @(posedge clk);
    // read back acc (hls_acc_a, latency 2) and out (st_out, latency 2)
    for (k = 0; k < NA + 3; k = k + 1) begin
      @(posedge clk);
      ha_en <= 1; ha_addr <= k * 64; so_en <= 1; so_addr <= k * 16;
      if (k >= 3) begin p_acc[k-3] = ha_dout; p_out[k-3] = so_dout; end   // address seen one edge later, latency 2
    end
    @(posedge clk); ha_en <= 0; so_en <= 0;
    bad_acc = 0; bad_out = 0;
    for (k = 0; k < NA; k = k + 1) begin
      if (p_acc[k] !== r_acc[k]) begin
        bad_acc = bad_acc + 1;
        if (bad_acc <= 3) $display("acc[%0d]\n  bd  %h\n  ref %h", k, p_acc[k], r_acc[k]);
      end
      if (p_out[k] !== r_out[k]) begin
        bad_out = bad_out + 1;
        if (bad_out <= 3) $display("out[%0d] px %h ref %h", k, p_out[k], r_out[k]);
      end
    end
    $display("RESULT %0s CA %0d c1 insns %0d seed %0d: acc_wrong %0d out_wrong %0d | uops ref %0d mx %0d, cycles ref %0d mx %0d | done %0d/%0d tokens g2l %0d/%0d g2s %0d/%0d",
      (bad_acc == 0 && bad_out == 0 && r_done == p_done && r_ng2l == p_ng2l && r_ng2s == p_ng2s) ? "PASS" : "FAIL",
      CA, ncx, seed0, bad_acc, bad_out, nru, npu, cr1 - cr0 + 1, cpx1 - cpx0 + 1, p_done, r_done, p_ng2l, r_ng2l, p_ng2s, r_ng2s);
    $finish;
  end
endmodule
