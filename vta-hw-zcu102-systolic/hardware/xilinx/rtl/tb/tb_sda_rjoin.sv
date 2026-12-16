// #### JO added (2026-12-16): sda_rjoin: two random read masters, one in-order slave with random stalls; each master must get
// its own bursts (data = address + beat) in its own order.   run: rtl/tb/run_sda_rjoin.sh [seed ...]
`timescale 1ns / 1ps
module tb_sda_rjoin;
  reg clk = 0, rstn = 0; always #1 clk = ~clk;
  reg [31:0] araddr [0:1]; reg [7:0] arlen [0:1]; reg arvalid [0:1]; wire arready [0:1];
  wire [127:0] rdata [0:1]; wire rlast [0:1]; wire rvalid [0:1]; reg rready [0:1];
  wire [31:0] m_araddr; wire [7:0] m_arlen; wire m_arvalid; reg m_arready;
  reg [127:0] m_rdata; reg m_rlast; reg m_rvalid; wire m_rready;
  sda_rjoin dut (.clk(clk), .rstn(rstn),
    .a_araddr(araddr[0]), .b_araddr(araddr[1]), .a_arlen(arlen[0]), .b_arlen(arlen[1]), .a_arvalid(arvalid[0]), .b_arvalid(arvalid[1]),
    .a_arready(arready[0]), .b_arready(arready[1]), .a_rdata(rdata[0]), .b_rdata(rdata[1]), .a_rlast(rlast[0]), .b_rlast(rlast[1]),
    .a_rvalid(rvalid[0]), .b_rvalid(rvalid[1]), .a_rready(rready[0]), .b_rready(rready[1]),
    .m_araddr(m_araddr), .m_arlen(m_arlen), .m_arvalid(m_arvalid), .m_arready(m_arready),
    .m_rdata(m_rdata), .m_rlast(m_rlast), .m_rvalid(m_rvalid), .m_rready(m_rready));
  integer seed, n, bp, errors = 0, i;
  integer sent [0:1], got [0:1], infl [0:1];
  // per master: the bursts sent (address, len), checked in order
  reg [31:0] qa [0:1][0:4095]; reg [7:0] ql [0:1][0:4095]; integer qw [0:1], qr [0:1], beat [0:1];
  // slave: queue of accepted bursts, answered in order after a latency
  reg [31:0] sa [0:8191]; reg [7:0] sl [0:8191]; integer sw = 0, sr = 0, sb = 0, lat = 0;
  genvar g;
  generate for (g = 0; g < 2; g = g + 1) begin : m
    always @(posedge clk) begin
      if (!rstn) begin arvalid[g] <= 0; rready[g] <= 0; sent[g] = 0; got[g] = 0; qw[g] = 0; qr[g] = 0; beat[g] = 0; infl[g] = 0; end
      else begin
        if (arvalid[g] && arready[g]) begin
          qa[g][qw[g]] = araddr[g]; ql[g][qw[g]] = arlen[g]; qw[g] = qw[g] + 1; sent[g] = sent[g] + 1; infl[g] = infl[g] + 1; arvalid[g] <= 0;
        end
        if (!(arvalid[g] && !arready[g]) && sent[g] + (arvalid[g] && !arready[g] ? 1 : 0) < n && infl[g] < 16 && ($urandom_range(99) < (g ? 30 : 60))) begin
          if (!arvalid[g] || arready[g]) begin
            arvalid[g] <= 1; araddr[g] <= {g[0], 3'd0, $urandom_range(32'hffffff), 4'd0}; arlen[g] <= ($urandom_range(3) == 0) ? $urandom_range(255) : $urandom_range(31);
          end
        end
        rready[g] <= ($urandom_range(99) >= bp);
        if (rvalid[g] && rready[g]) begin
          if (qr[g] >= qw[g]) begin errors = errors + 1; $display("ERROR m%0d beat with no burst", g); end
          else begin
            if (rdata[g] !== {96'd0, qa[g][qr[g]]} + beat[g]) begin errors = errors + 1; if (errors < 10) $display("ERROR m%0d burst %0d beat %0d data %h want addr %h", g, qr[g], beat[g], rdata[g], qa[g][qr[g]]); end
            if (rlast[g] !== (beat[g] == ql[g][qr[g]])) begin errors = errors + 1; if (errors < 10) $display("ERROR m%0d rlast", g); end
            if (rlast[g]) begin qr[g] = qr[g] + 1; beat[g] = 0; got[g] = got[g] + 1; infl[g] = infl[g] - 1; end else beat[g] = beat[g] + 1;
          end
        end
      end
    end
  end endgenerate
  always @(posedge clk) begin
    if (!rstn) begin m_arready <= 0; m_rvalid <= 0; end
    else begin
      m_arready <= ($urandom_range(99) >= bp);
      if (m_arvalid && m_arready) begin sa[sw] = m_araddr; sl[sw] = m_arlen; sw = sw + 1; end
      if (m_rvalid && m_rready) begin
        if (m_rlast) begin sr = sr + 1; sb = 0; lat = $urandom_range(6); end else sb = sb + 1;
        m_rvalid <= 0;
      end
      if (lat > 0) lat = lat - 1;
      else if (sr < sw && $urandom_range(99) >= bp) begin
        m_rvalid <= 1; m_rdata <= {96'd0, sa[sr]} + sb; m_rlast <= (sb == sl[sr]);
      end
    end
  end
  initial begin
    if (!$value$plusargs("seed=%d", seed)) seed = 1;
    if (!$value$plusargs("n=%d", n)) n = 2000;
    if (!$value$plusargs("bp=%d", bp)) bp = 30;
    i = $urandom(seed);
    repeat (8) @(posedge clk); rstn = 1;
    for (i = 0; i < 4000000 && (got[0] < n || got[1] < n); i = i + 1) @(posedge clk);
    if (got[0] < n || got[1] < n) begin errors = errors + 1; $display("ERROR timeout got %0d %0d of %0d", got[0], got[1], n); end
    $display("RESULT %s seed %0d bp %0d bursts %0d + %0d cycles %0d errors %0d", errors ? "FAIL" : "PASS", seed, bp, got[0], got[1], i, errors);
    $finish;
  end
endmodule
