// #### JO added (2026-12-19): rtl/fetch_rtl.v against the rule of the HLS fetch(): random programs, a 256-bit AXI read memory
// with random waits, three sinks with random back pressure; several runs in a row (count 0 too). rtl/tb/run_fetch.sh
`timescale 1ns / 1ps
module tb_fetch;
  reg clk = 0, rstn = 0; always #1 clk = ~clk;
  reg [5:0] awaddr = 0, araddr = 0; reg awvalid = 0, wvalid = 0, arvalid = 0; reg [31:0] wdata = 0;
  wire awready, wready, bvalid, arready, rvalid; wire [31:0] rdata;
  wire [31:0] f_araddr; wire [7:0] f_arlen; wire f_arvalid; reg f_arready = 0;
  reg [255:0] f_rdata = 0; reg f_rlast = 0, f_rvalid = 0; wire f_rready;
  wire [255:0] ld_d, gm_d, st_d; wire ld_v, gm_v, st_v; reg ld_r = 0, gm_r = 0, st_r = 0;
  fetch_rtl dut (.clk(clk), .rstn(rstn), .s_awaddr(awaddr), .s_awvalid(awvalid), .s_awready(awready), .s_wdata(wdata), .s_wvalid(wvalid),
    .s_wready(wready), .s_bvalid(bvalid), .s_bready(1'b1), .s_araddr(araddr), .s_arvalid(arvalid), .s_arready(arready), .s_rdata(rdata),
    .s_rvalid(rvalid), .s_rready(1'b1), .f_araddr(f_araddr), .f_arlen(f_arlen), .f_arvalid(f_arvalid), .f_arready(f_arready),
    .f_rdata(f_rdata), .f_rlast(f_rlast), .f_rvalid(f_rvalid), .f_rready(f_rready),
    .ld_tdata(ld_d), .ld_tvalid(ld_v), .ld_tready(ld_r), .gm_tdata(gm_d), .gm_tvalid(gm_v), .gm_tready(gm_r),
    .st_tdata(st_d), .st_tvalid(st_v), .st_tready(st_r));
  reg [63:0] lf = 64'h9E3779B97F4A7C15;
  function automatic [31:0] rnd(input integer dummy); begin lf = lf ^ (lf << 13); lf = lf ^ (lf >> 7); lf = lf ^ (lf << 17); rnd = lf[47:16]; end endfunction
  localparam N = 4096;
  reg [255:0] prog [0:N-1];
  integer seed, errs = 0, base, cnt, nl, ng, ns, el, eg, es, i, bp;
  reg [255:0] xl [0:N-1], xg [0:N-1], xs [0:N-1];
  // the AXI read memory: bursts answered in order, random gaps
  reg [31:0] q_a [0:255]; reg [7:0] q_n [0:255]; integer qw = 0, qr = 0, beat = 0, infl = 0, maxinfl = 0;
  always @(posedge clk) begin
    f_arready <= (rnd(0) % 4) != 0;
    if (f_arvalid && f_arready) begin
      q_a[qw % 256] = f_araddr; q_n[qw % 256] = f_arlen; qw = qw + 1;
      if (f_araddr[4:0] != 0) begin $display("ERR unaligned AR %h", f_araddr); errs = errs + 1; end
      if ((f_araddr[11:0] + (f_arlen + 1) * 32) > 4096) begin $display("ERR AR crosses 4K %h len %0d", f_araddr, f_arlen); errs = errs + 1; end
      if (f_arlen > 15) begin $display("ERR AR len %0d", f_arlen); errs = errs + 1; end
    end
    if (f_rvalid && !f_rready) begin $display("ERR rready low"); errs = errs + 1; end
    f_rvalid <= 0; f_rlast <= 0;
    if (qr != qw && (rnd(0) % 3) != 0) begin
      f_rvalid <= 1; f_rdata <= prog[((q_a[qr % 256] - base) >> 5) + beat]; f_rlast <= beat == q_n[qr % 256];
      if (beat == q_n[qr % 256]) begin beat = 0; qr = qr + 1; end else beat = beat + 1;
    end
  end
  // sinks
  always @(posedge clk) begin
    ld_r <= (rnd(0) % bp) == 0; gm_r <= (rnd(0) % bp) == 0; st_r <= (rnd(0) % bp) == 0;
    if (ld_v && ld_r) begin if (nl >= el || ld_d !== xl[nl]) begin $display("ERR load #%0d", nl); errs = errs + 1; end nl = nl + 1; end
    if (gm_v && gm_r) begin if (ng >= eg || gm_d !== xg[ng]) begin $display("ERR gemm #%0d", ng); errs = errs + 1; end ng = ng + 1; end
    if (st_v && st_r) begin if (ns >= es || st_d !== xs[ns]) begin $display("ERR store #%0d", ns); errs = errs + 1; end ns = ns + 1; end
    if ((ld_v + gm_v + st_v) > 1) begin $display("ERR two valids"); errs = errs + 1; end
  end
  task wr(input [5:0] a, input [31:0] d); begin
    @(posedge clk); awaddr <= a; awvalid <= 1; wdata <= d; wvalid <= 1;
    fork begin : fa forever begin @(posedge clk); if (awready) begin awvalid <= 0; disable fa; end end end
         begin : fw forever begin @(posedge clk); if (wready) begin wvalid <= 0; disable fw; end end end join
    @(posedge clk); while (!bvalid) @(posedge clk);
  end endtask
  task rd(input [5:0] a, output [31:0] d); begin
    @(posedge clk); araddr <= a; arvalid <= 1; @(posedge clk); while (!arready) @(posedge clk); arvalid <= 0;
    while (!rvalid) @(posedge clk); d = rdata;
  end endtask
  integer r, t, op; reg [31:0] st; reg [255:0] w;
  initial begin
    if (!$value$plusargs("seed=%d", seed)) seed = 1;
    lf = lf * (2 * seed + 1);
    repeat (8) @(posedge clk); rstn = 1; repeat (4) @(posedge clk);
    for (r = 0; r < 12; r = r + 1) begin
      cnt = r == 3 ? 0 : r == 4 ? 1 : r == 5 ? 16 : r == 6 ? 17 : 1 + rnd(0) % 3000;
      base = 32'h1000_0000 + (rnd(0) % 4096) * 32;   // instruction buffers are 32-byte aligned, not always 4K aligned
      bp = r % 3 == 0 ? 1 : r % 3 == 1 ? 3 : 12;
      el = 0; eg = 0; es = 0; nl = 0; ng = 0; ns = 0;
      for (i = 0; i < cnt; i = i + 1) begin
        w = {rnd(0), rnd(0), rnd(0), rnd(0), rnd(0), rnd(0), rnd(0), rnd(0)};
        op = w[2:0];
        prog[i] = w;
        if (op == 1) begin xs[es] = w; es = es + 1; end
        else if (op == 0 && (w[8:7] == 1 || w[8:7] == 2)) begin xl[el] = w; el = el + 1; end
        else begin xg[eg] = w; eg = eg + 1; end
      end
      wr(6'h10, cnt); wr(6'h18, base); wr(6'h00, 1);
      t = 0; st = 0;
      while (!st[1] && t < 200000) begin rd(6'h00, st); t = t + 1; end
      repeat (20) @(posedge clk);
      if (!st[1]) begin $display("TIMEOUT run %0d cnt %0d: load %0d/%0d gemm %0d/%0d store %0d/%0d", r, cnt, nl, el, ng, eg, ns, es); errs = errs + 1; end
      if (nl != el || ng != eg || ns != es) begin $display("ERR run %0d counts load %0d/%0d gemm %0d/%0d store %0d/%0d", r, nl, el, ng, eg, ns, es); errs = errs + 1; end
      rd(6'h00, st); if (st[3:0] !== 4'b0100) begin $display("ERR idle status %b", st[3:0]); errs = errs + 1; end
      $display("run %0d cnt %0d bp %0d: load %0d gemm %0d store %0d", r, cnt, bp, nl, ng, ns);
    end
    $display("RESULT seed %0d %s errs %0d", seed, errs == 0 ? "PASS" : "FAIL", errs);
    $finish;
  end
endmodule
