// #### JO added (2026-12-18): axi_thin: four random read masters (fetch 256 bit, uop 64 bit, compute 128 bit, store / load 128 bit)
// on one in-order 128-bit slave with random stalls. The slave's memory is a function of the address (the 64-bit word at byte
// address a is {a, ~a}), so every master checks every beat it gets against the address it asked for, and its rlast.
//   run: rtl/tb/run_axi_thin.sh [seed ...]
`timescale 1ns / 1ps
module tb_axi_thin;
  reg clk = 0, rstn = 0; always #1 clk = ~clk;
  reg [31:0] araddr [0:3]; reg [7:0] arlen [0:3]; reg arvalid [0:3]; wire arready [0:3];
  wire [255:0] f_rdata; wire [63:0] u_rdata; wire [127:0] c_rdata, d_rdata;
  wire rlast [0:3]; wire rvalid [0:3]; reg rready [0:3];
  wire [31:0] m_araddr; wire [7:0] m_arlen; wire m_arvalid; reg m_arready;
  reg [127:0] m_rdata; reg m_rlast; reg m_rvalid; wire m_rready;
  axi_thin dut (.clk(clk), .rstn(rstn),
    .f_araddr(araddr[0]), .u_araddr(araddr[1]), .c_araddr(araddr[2]), .d_araddr(araddr[3]),
    .f_arlen(arlen[0]), .u_arlen(arlen[1]), .c_arlen(arlen[2]), .d_arlen(arlen[3]),
    .f_arvalid(arvalid[0]), .u_arvalid(arvalid[1]), .c_arvalid(arvalid[2]), .d_arvalid(arvalid[3]),
    .f_arready(arready[0]), .u_arready(arready[1]), .c_arready(arready[2]), .d_arready(arready[3]),
    .f_rdata(f_rdata), .u_rdata(u_rdata), .c_rdata(c_rdata), .d_rdata(d_rdata),
    .f_rlast(rlast[0]), .u_rlast(rlast[1]), .c_rlast(rlast[2]), .d_rlast(rlast[3]),
    .f_rvalid(rvalid[0]), .u_rvalid(rvalid[1]), .c_rvalid(rvalid[2]), .d_rvalid(rvalid[3]),
    .f_rready(rready[0]), .u_rready(rready[1]), .c_rready(rready[2]), .d_rready(rready[3]),
    .m_araddr(m_araddr), .m_arlen(m_arlen), .m_arvalid(m_arvalid), .m_arready(m_arready),
    .m_rdata(m_rdata), .m_rlast(m_rlast), .m_rvalid(m_rvalid), .m_rready(m_rready));
  function [63:0] w64(input [31:0] a); w64 = {a, ~a}; endfunction
  integer seed, n, bp, errors = 0, i, k;
  integer sent [0:3], got [0:3], infl [0:3], beats [0:3];
  reg [31:0] qa [0:3][0:8191]; reg [7:0] ql [0:3][0:8191]; integer qw [0:3], qr [0:3], beat [0:3];
  reg [31:0] sa [0:32767]; reg [7:0] sl [0:32767]; integer sw = 0, sr = 0, sb = 0, lat = 0;
  integer rate [0:3]; initial begin rate[0] = 25; rate[1] = 35; rate[2] = 20; rate[3] = 60; end
  wire [255:0] rd [0:3]; assign rd[0] = f_rdata; assign rd[1] = {192'd0, u_rdata}; assign rd[2] = {128'd0, c_rdata}; assign rd[3] = {128'd0, d_rdata};
  genvar g;
  generate for (g = 0; g < 4; g = g + 1) begin : m
    localparam integer BY = g == 0 ? 32 : g == 1 ? 8 : 16;      // bytes per beat of this master
    reg [31:0] a0, na; reg [255:0] want; integer j, nl, room4k;
    always @(posedge clk) begin
      if (!rstn) begin arvalid[g] <= 0; rready[g] <= 0; sent[g] = 0; got[g] = 0; qw[g] = 0; qr[g] = 0; beat[g] = 0; infl[g] = 0; beats[g] = 0; end
      else begin
        if (arvalid[g] && arready[g]) begin
          qa[g][qw[g]] = araddr[g]; ql[g][qw[g]] = arlen[g]; qw[g] = qw[g] + 1; sent[g] = sent[g] + 1; infl[g] = infl[g] + 1; arvalid[g] <= 0;
        end
        if ((!arvalid[g] || arready[g]) && sent[g] + ((arvalid[g] && !arready[g]) ? 1 : 0) < n && infl[g] < 16 && ($urandom_range(99) < rate[g])) begin
          arvalid[g] <= 1;
          // aligned to the master's width; fetch <= 128 beats (HLS: 16), the others up to 256 now and then
          // (a burst stays inside its 4 KB page, as AXI requires: the length is cut to the page's end)
          na = ($urandom_range(32'h3ffffff) * BY) & 32'h7fffffff;
          nl = g == 0 ? $urandom_range($urandom_range(7) == 0 ? 127 : 15) : ($urandom_range(5) == 0 ? $urandom_range(255) : $urandom_range(15));
          room4k = (4096 - na[11:0]) / BY;
          if (nl + 1 > room4k) nl = room4k - 1;
          araddr[g] <= na; arlen[g] <= nl;
        end
        rready[g] <= ($urandom_range(99) >= bp);
        if (rvalid[g] && rready[g]) begin
          if (qr[g] >= qw[g]) begin errors = errors + 1; if (errors < 10) $display("ERROR m%0d beat with no burst", g); end
          else begin
            a0 = qa[g][qr[g]] + beat[g] * BY; want = 256'd0;
            for (j = 0; j < BY / 8; j = j + 1) want[64 * j +: 64] = w64(a0 + 8 * j);
            if (rd[g] !== want) begin errors = errors + 1; if (errors < 10) $display("ERROR m%0d burst %0d beat %0d addr %h data %h want %h", g, qr[g], beat[g], a0, rd[g], want); end
            if (rlast[g] !== (beat[g] == ql[g][qr[g]])) begin errors = errors + 1; if (errors < 10) $display("ERROR m%0d burst %0d beat %0d rlast %b len %0d", g, qr[g], beat[g], rlast[g], ql[g][qr[g]]); end
            beats[g] = beats[g] + 1;
            if (beat[g] == ql[g][qr[g]]) begin qr[g] = qr[g] + 1; beat[g] = 0; got[g] = got[g] + 1; infl[g] = infl[g] - 1; end else beat[g] = beat[g] + 1;
          end
        end
      end
    end
  end endgenerate
  // slave: 128-bit beats, INCR, one ID (in order), random latency and stalls
  reg [31:0] ba;
  always @(posedge clk) begin
    if (!rstn) begin m_arready <= 0; m_rvalid <= 0; end
    else begin
      m_arready <= ($urandom_range(99) >= bp);
      if (m_arvalid && m_arready) begin
        if (m_araddr[3:0] != 0) begin errors = errors + 1; if (errors < 10) $display("ERROR port address %h not aligned", m_araddr); end
        if ({20'd0, m_araddr[11:0]} + (m_arlen + 1) * 16 > 4096) begin errors = errors + 1; if (errors < 10) $display("ERROR port burst %h len %0d crosses 4 KB", m_araddr, m_arlen); end
        sa[sw] = m_araddr; sl[sw] = m_arlen; sw = sw + 1;
      end
      if (m_rvalid && m_rready) begin
        if (m_rlast) begin sr = sr + 1; sb = 0; lat = $urandom_range(6); end else sb = sb + 1;
        m_rvalid <= 0;
      end
      if (lat > 0) lat = lat - 1;
      else if (sr < sw && (!m_rvalid || m_rready) && $urandom_range(99) >= bp) begin
        ba = sa[sr] + sb * 16;
        m_rvalid <= 1; m_rdata <= {w64(ba + 8), w64(ba)}; m_rlast <= (sb == sl[sr]);
      end
    end
  end
  initial begin
    if (!$value$plusargs("seed=%d", seed)) seed = 1;
    if (!$value$plusargs("n=%d", n)) n = 2000;
    if (!$value$plusargs("bp=%d", bp)) bp = 30;
    i = $urandom(seed);
    repeat (8) @(posedge clk); rstn = 1;
    for (i = 0; i < 20000000 && (got[0] < n || got[1] < n || got[2] < n || got[3] < n); i = i + 1) @(posedge clk);
    if (got[0] < n || got[1] < n || got[2] < n || got[3] < n) begin errors = errors + 1; $display("ERROR timeout got %0d %0d %0d %0d of %0d", got[0], got[1], got[2], got[3], n); end
    $display("RESULT %s seed %0d bp %0d bursts %0d %0d %0d %0d beats %0d %0d %0d %0d cycles %0d errors %0d", errors ? "FAIL" : "PASS", seed, bp,
             got[0], got[1], got[2], got[3], beats[0], beats[1], beats[2], beats[3], i, errors);
    $finish;
  end
endmodule
