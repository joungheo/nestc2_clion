// #### JO added (2026-12-02, docs/evta_gemm_2clk.md §4): sa_uexp against the loops of vta.cc gemm_sa_issue (non-MX) on random
// instructions (small and large loop counts, offsets that wrap), random gaps on s_insn and random m_uop_tready.
// plusargs: seed=<n>, n=<instructions> (default 400), gap=<% idle insn>, rdy=<% ready> (default 70)
`timescale 1ns / 1ps
module tb_sa_uexp;
  localparam DW = 12, SW = 12, WW = 11, UA = 13, IT = 14, U_RD = 2;
  localparam IW = UA + (UA + 1) + 2 * IT + 2 * DW + 2 * SW + 2 * WW + 29;
  localparam OW = DW + SW + WW + 32;
  reg clk = 0, rst = 1;
  always #1 clk = !clk;

  reg  [IW-1:0] it; reg iv; wire ir;
  wire [UA-1:0] ua; wire ue; reg [63:0] ud;
  wire [OW-1:0] ot; wire ov; reg orr;
  wire busy;
  sa_uexp #(.DW(DW), .SW(SW), .WW(WW), .UA(UA), .IT(IT), .U_RD(U_RD)) dut (
    .clk(clk), .rst(rst), .s_insn_tdata(it), .s_insn_tvalid(iv), .s_insn_tready(ir),
    .uop_addr(ua), .uop_en(ue), .uop_data(ud), .m_uop_tdata(ot), .m_uop_tvalid(ov), .m_uop_tready(orr), .busy(busy));

  // uop memory, read latency 2 (address register + output register)
  reg [63:0] umem [0:(1<<UA)-1];
  reg [63:0] r1;
  always @(posedge clk) begin r1 <= umem[ua]; ud <= r1; end

  // expected steps
  reg [OW-1:0] exq [$];
  integer seed, seed0, n, gap, rdy, errs = 0, got = 0, i;
  function automatic [31:0] rnd(); rnd = $unsigned($random(seed)); endfunction

  task automatic make_insn(output reg [IW-1:0] d);
    reg [UA-1:0] bgn; reg [UA:0] e; reg [IT-1:0] io, ii;
    reg [DW-1:0] dfo, dfi; reg [SW-1:0] sfo, sfi; reg [WW-1:0] wfo, wfi; reg [28:0] bits;
    integer len, r, a, b, u;
    reg [IT-1:0] tmp;
    reg [DW-1:0] doo, di; reg [SW-1:0] so, si; reg [WW-1:0] wo, wi;
    reg [63:0] uop;
    r = rnd() % 10;
    len = (r < 3) ? 1 : (r < 6) ? 1 + rnd() % 4 : (r < 9) ? 1 + rnd() % 40 : 1 + rnd() % 300;
    bgn = rnd() % ((1 << UA) - len); e = bgn + len;
    r = rnd() % 10;
    io = (r < 3) ? 1 : (r < 8) ? 1 + rnd() % 8 : 1 + rnd() % 40;
    r = rnd() % 10;
    ii = (r < 3) ? 1 : (r < 8) ? 1 + rnd() % 8 : 1 + rnd() % 30;
    if (len * io * ii > 6000) begin io = 1 + io % 4; ii = 1 + ii % 4; end
    dfo = rnd(); dfi = rnd(); sfo = rnd(); sfi = rnd(); wfo = rnd(); wfi = rnd();
    if (rnd() % 2) begin dfo = dfo % 64; dfi = dfi % 16; sfo = sfo % 64; sfi = sfi % 16; wfo = wfo % 64; wfi = wfi % 8; end
    bits = rnd();
    d = {bits, wfi, wfo, sfi, sfo, dfi, dfo, ii, io, e, bgn};
    // the uops of [bgn, e) get new random contents now (the tb writes them before sending the instruction; the dut reads
    // them while earlier instructions may still run, so uop ranges of instructions in flight must not be rewritten:
    // keep the contents and only fill entries that are still X)
    for (u = bgn; u < e; u = u + 1) if (^umem[u] === 1'bx) umem[u] = {rnd(), rnd()};
    // reference: gemm_sa_issue
    doo = 0; so = 0; wo = 0;
    for (a = 0; a < io; a = a + 1) begin
      di = doo; si = so; wi = wo;
      for (b = 0; b < ii; b = b + 1) begin
        for (u = bgn; u < e; u = u + 1) begin
          reg [OW-1:0] x; reg last, first;
          uop = umem[u];
          last = a == io - 1 && b == ii - 1 && u == e - 1;
          first = a == 0 && b == 0 && u == bgn;
          x = {uop[63], bits[26], bits[25:2], bits[0] && bits[1], last && bits[28], last && bits[27], first, last, bits[0],
               uop[DW + SW +: WW] + wi, uop[DW +: SW] + si, uop[DW-1:0] + di};
          exq.push_back(x);
        end
        di = di + dfi; si = si + sfi; wi = wi + wfi;
      end
      doo = doo + dfo; so = so + sfo; wo = wo + wfo;
    end
  endtask

  initial begin
    if (!$value$plusargs("seed=%d", seed)) seed = 1;
    seed0 = seed;
    if (!$value$plusargs("n=%d", n)) n = 400;
    if (!$value$plusargs("gap=%d", gap)) gap = 20;
    if (!$value$plusargs("rdy=%d", rdy)) rdy = 70;
    iv = 0; it = 0;
    repeat (5) @(posedge clk);
    rst <= 0;
    for (i = 0; i < n; i = i + 1) begin
      reg [IW-1:0] d;
      while (rnd() % 100 < gap) @(posedge clk);
      make_insn(d);
      it <= d; iv <= 1;
      @(posedge clk);
      while (!ir) @(posedge clk);
      iv <= 0;
    end
  end

  always @(posedge clk) orr <= rst ? 0 : (rnd() % 100 < rdy);
  always @(posedge clk) if (!rst && ov && orr) begin
    reg [OW-1:0] x;
    if (exq.size() == 0) begin
      if (errs < 10) $display("ERR extra step %h", ot); errs = errs + 1;
    end else begin
      x = exq.pop_front();
      if (x !== ot) begin if (errs < 10) $display("ERR step %0d: got %h exp %h", got, ot, x); errs = errs + 1; end
    end
    got = got + 1;
  end

  // throughput: cycles with steps waiting in the reference and the dut idle while ready
  integer cyc = 0, stall = 0;
  always @(posedge clk) if (!rst) begin
    cyc = cyc + 1;
  end
  initial begin
    wait (!rst);
    wait (i == n);
    repeat (20) @(posedge clk);
    while (busy || exq.size() != 0) begin
      @(posedge clk);
      if (cyc > 50000000) begin $display("TIMEOUT"); break; end
    end
    repeat (10) @(posedge clk);
    $display("RESULT seed %0d: insns %0d steps %0d errors %0d left %0d cycles %0d -> %s", seed0, n, got, errs, exq.size(), cyc,
             (errs == 0 && exq.size() == 0) ? "PASS" : "FAIL");
    $finish;
  end
endmodule
