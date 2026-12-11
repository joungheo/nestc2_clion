// #### JO added (2026-12-07, 32 x 32 GEMM, docs/evta_gemm_2clk.md §10.9): gemm_sa K2 = 1, O2 = 1 against a model in this bench
// (from tb_gemm_sa_k2.sv). acc in two halves (dst bit 11). Random program: instructions of weight runs (wgt, wgt2, kp, op) of
// random length over random dst / src, some reset and bias-reset instructions. With d = dst without bit 11, H = 1024:
//   op 1: acc0[d] += x.lo . w[wgt] + kp x.hi . w[wgt2],  acc1[d] += x.lo . w[wgt ^ H] + kp x.hi . w[wgt2 ^ H]
//   op 0: acc<dst bit 11>[d] += x.lo . w[wgt] + kp x.hi . w[wgt2]
//   reset: 0 in the half(s); bias reset: acc<h>[d] = acc<h>[src without bit 11] in the half(s).
// plusargs: +seed= +ni= +gap=<% idle uop cycles> +kpp=<% kp runs> +opp=<% op runs> +maxl=<longest run>
//   +rsp=<% reset instructions> +bip=<% of them bias resets>
// #### JO added (2026-12-09, DW2): +dwp=<% depthwise window instructions> (dw steps, kp 0; each starts with two window-filling
// steps): a window per half shifts on every dw step (inp.lo / inp.hi); an emit step with op: acc0[d] += win.lo x w[wgt] (3 taps
// per lane), acc1[d] += win.hi x w[wgt2]; without op: acc<dst bit 11>[d] += win.lo x w[wgt].
// #### JO added (2026-12-11, GRQA): +rqa=<% rq-acc instructions> (not reset / dw): rq en, round 3, a random shift / lo <= hi on
// every step, each dst once in the instruction; the model then puts clip(sum >>> shift, lo, hi) sign-extended into acc, and the
// driver sends the next instruction only after busy falls (vtalib: an ALU instruction after it).
// Prints "RESULT s<seed>: PASS|FAIL acc_wrong <n> cycles <c> steps <s> paired <p> op <o>".
`timescale 1ns / 1ps
// #### JO changed (2026-12-07, 2b): parameter PK = 1: the packed arrays (gemm_sa PK); the weights are then in -127..127
module tb_gemm_sa_o2;
  parameter PK = 0;
  localparam N = 16, DW = 12, SW = 12, WW = 11, L_RD = 2;
  localparam NI = 256, NW = 64, NA = 256, MAXU = 20000, WH = 1024, AH = 2048;
  localparam UOW = DW + SW + WW + 32 + WW + 1 + 1;

  reg clk = 0, rstn = 0;
  always #1.25 clk = ~clk;

  reg  [UOW-1:0]  uop_d;
  reg             uop_v;
  wire            uop_r;
  wire [7:0]      done_d;
  wire            done_v;
  wire            g2l_v, g2s_v;
  wire            inp_en;
  wire [SW-1:0]   inp_addr;
  wire [N-1:0]    wgt_en;
  wire [WW*N-1:0] wgt_addr;
  wire            acc_rd_en, acc_wr_en, out_wr_en, busy;
  wire [DW-1:0]   acc_rd_addr, acc_wr_addr, out_wr_addr;
  wire [32*N-1:0] acc_wr_data;
  wire [8*N-1:0]  out_wr_data;
  wire            acc1_rd_en, acc1_wr_en, out1_wr_en;
  wire [DW-1:0]   acc1_rd_addr, acc1_wr_addr, out1_wr_addr;
  wire [32*N-1:0] acc1_wr_data;
  wire [8*N-1:0]  out1_wr_data;

  reg [127:0] inp0 [0:NI-1], inp1 [0:NI-1];
  reg [127:0] wgt_bank [0:N-1][0:2047];
  reg [511:0] acc_mem [0:NA-1], acc_exp [0:NA-1], acc1_mem [0:NA-1], acc1_exp [0:NA-1];
  reg [UOW-1:0] uops [0:MAXU-1];

  reg [255:0] i_p [0:L_RD-1];
  reg [127:0] w_p [0:N-1][0:L_RD-1];
  reg [511:0] a_p0, a_p1, b_p0, b_p1;
  integer j, s;
  always @(posedge clk) begin
    i_p[0] <= inp_en ? {inp1[inp_addr], inp0[inp_addr]} : 256'bx;
    for (s = 1; s < L_RD; s = s + 1) i_p[s] <= i_p[s-1];
    for (j = 0; j < N; j = j + 1) begin
      w_p[j][0] <= wgt_en[j] ? wgt_bank[j][wgt_addr[WW*j +: WW]] : 128'bx;
      for (s = 1; s < L_RD; s = s + 1) w_p[j][s] <= w_p[j][s-1];
    end
    a_p0 <= acc_rd_en ? acc_mem[acc_rd_addr] : 512'bx;
    a_p1 <= a_p0;
    if (acc_wr_en) acc_mem[acc_wr_addr] <= acc_wr_data;
    b_p0 <= acc1_rd_en ? acc1_mem[acc1_rd_addr] : 512'bx;
    b_p1 <= b_p0;
    if (acc1_wr_en) acc1_mem[acc1_wr_addr] <= acc1_wr_data;
    if ((acc_rd_en && acc_rd_addr >= NA) || (acc_wr_en && acc_wr_addr >= NA) ||
        (acc1_rd_en && acc1_rd_addr >= NA) || (acc1_wr_en && acc1_wr_addr >= NA)) begin
      $display("ERR acc address out of range at %0t", $realtime); $finish;
    end
  end
  wire [128*N-1:0] wgt_data;
  genvar g;
  generate for (g = 0; g < N; g = g + 1) begin : wd
    assign wgt_data[128*g +: 128] = w_p[g][L_RD-1];
  end endgenerate

  gemm_sa #(.N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(L_RD), .DWU(1), .K2(1), .O2(1), .PK(PK), .DW2(1), .GRQA(1)) dut (
    .clk(clk), .rstn(rstn),
    .s_uop_tdata(uop_d), .s_uop_tvalid(uop_v), .s_uop_tready(uop_r),
    .m_done_tdata(done_d), .m_done_tvalid(done_v), .m_done_tready(1'b1),
    .m_g2l_tvalid(g2l_v), .m_g2l_tready(1'b1), .m_g2s_tvalid(g2s_v), .m_g2s_tready(1'b1),
    .inp_en(inp_en), .inp_addr(inp_addr), .inp_data(i_p[L_RD-1]),
    .wgt_en(wgt_en), .wgt_addr(wgt_addr), .wgt_data(wgt_data),
    .acc_rd_en(acc_rd_en), .acc_rd_addr(acc_rd_addr), .acc_rd_data(a_p1),
    .acc_wr_en(acc_wr_en), .acc_wr_addr(acc_wr_addr), .acc_wr_data(acc_wr_data),
    .out_wr_en(out_wr_en), .out_wr_addr(out_wr_addr), .out_wr_data(out_wr_data),
    .acc1_rd_en(acc1_rd_en), .acc1_rd_addr(acc1_rd_addr), .acc1_rd_data(b_p1),
    .acc1_wr_en(acc1_wr_en), .acc1_wr_addr(acc1_wr_addr), .acc1_wr_data(acc1_wr_data),
    .out1_wr_en(out1_wr_en), .out1_wr_addr(out1_wr_addr), .out1_wr_data(out1_wr_data),
    .busy(busy));

`ifdef DBG
  integer nx = 0;
  always @(posedge clk) begin
    if (nx < 3 && dut.row !== dut.row ^ 0 && ^dut.row === 1'bx && dut.tv) begin
      nx = nx + 1;
      $display("%0t X row: arow %0d brow %0d x %0d wd %0d flag %b go %b", $realtime, ^dut.arow === 1'bx, ^dut.g_k2.brow === 1'bx,
               ^dut.inp_data === 1'bx, ^wgt_data === 1'bx, dut.flag, dut.go);
    end
  end
  always @(posedge clk) begin
    if (acc_rd_en) $display("%0t rd0 %0d", $realtime, acc_rd_addr);
    if (acc1_rd_en) $display("%0t rd1 %0d", $realtime, acc1_rd_addr);
    if (acc_wr_en) $display("%0t wr0 %0d x %0d", $realtime, acc_wr_addr, ^acc_wr_data === 1'bx);
    if (acc1_wr_en) $display("%0t wr1 %0d x %0d", $realtime, acc1_wr_addr, ^acc1_wr_data === 1'bx);
    if (dut.tv) $display("%0t tag dst %0d op %b src %0d row x %0d", $realtime, dut.td, dut.top, dut.ts, ^dut.row === 1'bx);
  end
  always @(posedge clk) if (0 && wgt_en != 0) $display("%0t wgt_en %h a0 %0d", $realtime, wgt_en, wgt_addr[WW-1:0]);
`endif
  // ---------------- model ----------------
  function automatic [31:0] dot(input [127:0] x, input [127:0] w);
    integer i; reg signed [31:0] a;
    begin
      a = 0;
      for (i = 0; i < 16; i = i + 1) a = a + $signed(x[8*i +: 8]) * $signed(w[8*i +: 8]);
      dot = a;
    end
  endfunction

  integer seed, nins, gap, kpp, opp, maxl, nu, ins, r, nr, L, t, k, dst, src, src2, wg, wg2, kp, rs, first;
  integer sent, ndone, cyc, cyc0, cyc1, bad, npair, op, bi, hf, nop, rsp, bip;
  integer dwp, isdw, em, ndw, ndw2, nds;
  integer rqp, isrq, nrq, rsh, rlo, rhi, waiting;   // #### JO added (2026-12-11, GRQA)
  reg used [0:NA-1];
  reg hold [0:MAXU-1];
  // rq of one half's dst: clip(v >>> rsh, rlo, rhi) per lane, sign-extended
  task automatic rqa(input integer h, input integer d);
    integer jj, q;
    reg [511:0] ee;
    begin
      ee = h ? acc1_exp[d] : acc_exp[d];
      for (jj = 0; jj < N; jj = jj + 1) begin
        q = $signed(ee[32*jj +: 32]) >>> rsh;
        if (q < rlo) q = rlo;
        if (q > rhi) q = rhi;
        ee[32*jj +: 32] = q;
      end
      if (h) acc1_exp[d] = ee; else acc_exp[d] = ee;
    end
  endtask
  reg [127:0] wl0, wl1, wl2, wh0, wh1, wh2;
  reg [511:0] e;
  // the window rows of lane j: sum_k win_k[j] * w[wa][j][k] (k 0 = the oldest pixel)
  task automatic dwupd(input integer h, input integer d, input integer wa, input [127:0] a0, input [127:0] a1, input [127:0] a2);
    integer jj, sd;   // signed sum (an unsigned part-select in the expression would zero-extend the products)
    begin
      e = h ? acc1_exp[d] : acc_exp[d];
      for (jj = 0; jj < N; jj = jj + 1) begin
        sd = $signed(a0[8*jj +: 8]) * $signed(wgt_bank[jj][wa][7:0]) + $signed(a1[8*jj +: 8]) * $signed(wgt_bank[jj][wa][15:8]) +
             $signed(a2[8*jj +: 8]) * $signed(wgt_bank[jj][wa][23:16]);
        e[32*jj +: 32] = e[32*jj +: 32] + sd;
      end
      if (h) acc1_exp[d] = e; else acc_exp[d] = e;
    end
  endtask
  // one half's update (h 0 / 1) by a step with weights wa / wb
  task automatic upd(input integer h, input integer d, input integer sr, input integer wa, input integer wb);
    begin
      if (rs && bi) begin
        if (h) acc1_exp[d] = acc1_exp[sr]; else acc_exp[d] = acc_exp[sr];
      end else if (rs) begin
        if (h) acc1_exp[d] = 0; else acc_exp[d] = 0;
      end else begin
        e = h ? acc1_exp[d] : acc_exp[d];
        for (j = 0; j < N; j = j + 1)
          e[32*j +: 32] = e[32*j +: 32] + dot(inp0[src], wgt_bank[j][wa]) + (kp ? dot(inp1[src], wgt_bank[j][wb]) : 32'd0);
        if (h) acc1_exp[d] = e; else acc_exp[d] = e;
      end
    end
  endtask
  initial begin
    if (!$value$plusargs("seed=%d", seed)) seed = 1;
    if (!$value$plusargs("ni=%d", nins)) nins = 30;
    if (!$value$plusargs("gap=%d", gap)) gap = 20;
    if (!$value$plusargs("kpp=%d", kpp)) kpp = 70;
    if (!$value$plusargs("maxl=%d", maxl)) maxl = 40;
    if (!$value$plusargs("opp=%d", opp)) opp = 70;
    if (!$value$plusargs("rsp=%d", rsp)) rsp = 15;
    if (!$value$plusargs("bip=%d", bip)) bip = 50;
    if (!$value$plusargs("dwp=%d", dwp)) dwp = 0;
    if (!$value$plusargs("rqa=%d", rqp)) rqp = 0;
    r = $urandom(seed);
    for (k = 0; k < NI; k = k + 1) begin
      inp0[k] = {$urandom, $urandom, $urandom, $urandom}; inp1[k] = {$urandom, $urandom, $urandom, $urandom};
    end
    for (k = 0; k < NW; k = k + 1) for (j = 0; j < N; j = j + 1) begin
      wgt_bank[j][k] = {$urandom, $urandom, $urandom, $urandom};
      wgt_bank[j][k + WH] = {$urandom, $urandom, $urandom, $urandom};
      if (PK)   // no -128 (bytes 0x80 -> 0x81)
        for (r = 0; r < 16; r = r + 1) begin
          if (wgt_bank[j][k][8*r +: 8] == 8'h80) wgt_bank[j][k][8*r +: 8] = 8'h81;
          if (wgt_bank[j][k + WH][8*r +: 8] == 8'h80) wgt_bank[j][k + WH][8*r +: 8] = 8'h81;
        end
    end
    for (k = 0; k < NA; k = k + 1) begin
      acc_mem[k] = {16{$urandom}};
      acc_exp[k] = acc_mem[k];
      acc1_mem[k] = {16{$urandom}};
      acc1_exp[k] = acc1_mem[k];
    end
    // program and expected acc
    nu = 0; npair = 0; nop = 0; ndw = 0; ndw2 = 0; nds = 0; nrq = 0;
    for (k = 0; k < MAXU; k = k + 1) hold[k] = 0;
    for (ins = 0; ins < nins; ins = ins + 1) begin
      rs = ($urandom % 100) < rsp;
      bi = rs && ($urandom % 100) < bip;
      isdw = !rs && ($urandom % 100) < dwp;
      isrq = !rs && !isdw && ($urandom % 100) < rqp;
      if (isrq) begin
        nrq = nrq + 1;
        rsh = $urandom % 20; rlo = -128 + $urandom % 100; rhi = rlo + $urandom % (128 - rlo);
        for (k = 0; k < NA; k = k + 1) used[k] = 0;
      end
      nr = 1 + $urandom % 4;
      first = 1;
      for (r = 0; r < nr; r = r + 1) begin
        wg = $urandom % NW; wg2 = $urandom % NW; kp = !rs && !isdw && ($urandom % 100) < kpp; op = ($urandom % 100) < opp;
        // an unpaired run's weights may be in either half of wgt
        if (!op && ($urandom % 2)) begin wg = wg + WH; wg2 = wg2 + WH; end
        L = 1 + $urandom % maxl;
        if (isdw && r == 0) L = L + 2;   // the first two steps of a dw instruction fill the window; its last step emits
        for (t = 0; t < L && nu < MAXU; t = t + 1) begin
          hf = $urandom % 2;
          dst = $urandom % NA; src = $urandom % NI; src2 = src;
          if (isrq) begin   // each dst once in the instruction (both halves)
            while (used[dst]) dst = (dst + 1) % NA;
            used[dst] = 1;
          end
          // {kp, wgt2, emit, dw, rq, bias, g2s, g2l, first, last, reset, wgt, src, dst}
          uops[nu] = 0;
          uops[nu][DW-1:0] = dst + (hf ? AH : 0); uops[nu][DW +: SW] = src + (bi && hf && ($urandom % 2) ? AH : 0);   // bit 11 of a bias src: ignored
          uops[nu][DW+SW +: WW] = wg; uops[nu][DW+SW+WW+5] = bi;
          uops[nu][DW+SW+WW] = rs; uops[nu][DW+SW+WW+1] = (r == nr - 1) && (t == L - 1); uops[nu][DW+SW+WW+2] = first;
          uops[nu][DW+SW+WW+32 +: WW] = wg2; uops[nu][DW+SW+WW+32+WW] = kp; uops[nu][UOW-1] = op;
          if (isrq) begin   // rq {hi, lo, shift, round 3, en}
            uops[nu][DW+SW+WW+6 +: 24] = {rhi[7:0], rlo[7:0], rsh[4:0], 2'd3, 1'b1};
            hold[nu] = (r == nr - 1) && (t == L - 1);
          end
          if (isdw) begin
            em = !(r == 0 && t < 2) && (($urandom % 3) != 0 || (r == nr - 1 && t == L - 1));
            uops[nu][DW+SW+WW+30] = 1; uops[nu][DW+SW+WW+31] = em;
            wl0 = wl1; wl1 = wl2; wl2 = inp0[src]; wh0 = wh1; wh1 = wh2; wh2 = inp1[src];
            if (em && op) begin dwupd(0, dst, wg, wl0, wl1, wl2); dwupd(1, dst, wg2, wh0, wh1, wh2); ndw2 = ndw2 + 1; end
            else if (em) begin dwupd(hf, dst, wg, wl0, wl1, wl2); ndw = ndw + 1; end
            nds = nds + 1;
            first = 0;
            nu = nu + 1;
            continue;
          end
          first = 0;
          if (op) begin
            upd(0, dst, src, wg, wg2);
            upd(1, dst, src, wg ^ WH, wg2 ^ WH);
            if (isrq) begin rqa(0, dst); rqa(1, dst); end
          end else begin
            upd(hf, dst, src, wg, wg2);
            if (isrq) rqa(hf, dst);
          end
          npair = npair + (kp && !rs); nop = nop + op;
          nu = nu + 1;
        end
      end
    end
    uop_v = 0; sent = 0; ndone = 0; cyc = 0; cyc0 = -1; cyc1 = 0; waiting = 0;
    #200;
    @(posedge clk);
    rstn <= 1;
    repeat (4) @(posedge clk);
    while (ndone < nins || busy) begin
      @(posedge clk);
      cyc = cyc + 1;
      if (uop_v && uop_r) begin sent = sent + 1; if (cyc0 < 0) cyc0 = cyc; if (hold[sent - 1]) waiting = 4; end
      if (done_v) begin ndone = ndone + 1; cyc1 = cyc; end
      // #### JO (2026-12-11, GRQA): after an rq-acc instruction, nothing until busy has fallen (a few cycles after the hold)
      if (waiting > 1) waiting = waiting - 1;
      else if (waiting == 1 && !busy) waiting = 0;
      if (waiting == 0 && !(uop_v && uop_r && hold[sent - 1]) && sent < nu && ($urandom % 100) >= gap) begin uop_v <= 1; uop_d <= uops[sent]; end
      else uop_v <= 0;
      if (uop_v && uop_r && sent >= nu) uop_v <= 0;
      if (cyc > 3000000) begin $display("RESULT s%0d: FAIL timeout sent %0d/%0d done %0d/%0d", seed, sent, nu, ndone, nins); $finish; end
    end
    repeat (8) @(posedge clk);
    bad = 0;
    for (k = 0; k < NA; k = k + 1)
      if (acc_mem[k] !== acc_exp[k]) begin
        bad = bad + 1;
        if (bad <= 3) $display("acc[%0d]\n  got %h\n  exp %h", k, acc_mem[k], acc_exp[k]);
      end
    for (k = 0; k < NA; k = k + 1)
      if (acc1_mem[k] !== acc1_exp[k]) begin
        bad = bad + 1;
        if (bad <= 3) $display("acc1[%0d]\n  got %h\n  exp %h", k, acc1_mem[k], acc1_exp[k]);
      end
    $display("RESULT s%0d: %0s acc_wrong %0d cycles %0d steps %0d paired %0d op %0d dw steps %0d emit %0d emit op %0d rq-acc ins %0d", seed,
             bad == 0 ? "PASS" : "FAIL", bad, cyc1 - cyc0 + 1, nu, npair, nop, nds, ndw, ndw2, nrq);
    $finish;
  end
endmodule
