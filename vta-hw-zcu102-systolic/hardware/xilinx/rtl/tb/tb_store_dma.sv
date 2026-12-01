// #### JO added (2026-12-01, docs/evta_dma.md): store_dma against a model of the HLS store (one row of x_size out
// entries per y, out_mem entries in order). Random STORE instructions, an AXI write slave with random AW / W ready and
// write-response latency that checks the bursts (<= 256 beats, not across 4 KB, WLAST). A burst's data reaches the
// DRAM model only with its write response, and at every s2g token all the writes of the instructions up to it must
// be there. plusargs: seed, n, lat (B latency), jit, bp (% W stall), rdlat (out_mem read latency 1 / 2),
//                     perf=1 rowb rows (one big STORE, cycles per row)
`timescale 1ns / 1ps
module tb_store_dma;
  reg clk = 0, rstn = 0;
  always #1.25 clk = ~clk;
  parameter integer RDLAT = 1;

  reg  [255:0] insn_tdata; reg insn_tvalid = 0; wire insn_tready;
  reg  [7:0] g2s_tdata = 1; reg g2s_tvalid = 0; wire g2s_tready;
  wire [7:0] s2g_tdata; wire s2g_tvalid; reg s2g_tready = 1;
  wire [31:0] awaddr; wire [7:0] awlen; wire awvalid; reg awready = 0;
  wire [2:0] awsize, awprot; wire [1:0] awburst; wire [3:0] awcache;
  wire [127:0] wdata; wire [15:0] wstrb; wire wlast, wvalid; reg wready = 0;
  reg bvalid = 0; wire bready;
  wire [15:0] out_addr; wire out_en; reg [127:0] out_dout;

  store_dma #(.MAX_OUT(16), .RD_LAT(RDLAT)) dut(.clk(clk), .rstn(rstn),
    .insn_tdata(insn_tdata), .insn_tvalid(insn_tvalid), .insn_tready(insn_tready),
    .g2s_tdata(g2s_tdata), .g2s_tvalid(g2s_tvalid), .g2s_tready(g2s_tready),
    .s2g_tdata(s2g_tdata), .s2g_tvalid(s2g_tvalid), .s2g_tready(s2g_tready), .out_base(32'h1000_0000),
    .awaddr(awaddr), .awlen(awlen), .awvalid(awvalid), .awready(awready), .awsize(awsize), .awburst(awburst),
    .awcache(awcache), .awprot(awprot), .wdata(wdata), .wstrb(wstrb), .wlast(wlast), .wvalid(wvalid), .wready(wready),
    .bvalid(bvalid), .bready(bready), .out_addr(out_addr), .out_en(out_en), .out_dout(out_dout));

  // out_mem: entry -> value; read latency RDLAT
  function automatic [127:0] omem(input int i);
    omem = {i[15:0] * 16'd40503, 16'hbeef, i[15:0], ~i[15:0], 32'h0 + i * 7, 32'h5a5a0000 + i};
  endfunction
  reg [127:0] rpipe [0:1];
  always @(posedge clk) begin
    if (out_en) rpipe[0] <= omem(out_addr % 4096);
    rpipe[1] <= rpipe[0];
  end
  always @* out_dout = RDLAT == 1 ? rpipe[0] : rpipe[1];

  // AXI write slave
  int lat = 40, jit = 20, bp = 20, errors = 0, bursts = 0, dbg = 0;
  typedef struct { longint addr; int len; } aw_t;
  aw_t awq[$];
  typedef struct { longint addr; int len; longint due; reg [127:0] d[$]; } bq_t;
  bq_t pend[$];
  reg [127:0] dram [longint];
  longint cyc = 0;
  always @(posedge clk) cyc <= cyc + 1;
  reg [127:0] wbuf[$]; int wbeat = 0;
  always @(posedge clk) begin
    awready <= ($urandom % 100) >= 10;
    wready <= ($urandom % 100) >= bp;
    if (awvalid && awready) begin
      aw_t a;
      if (awaddr[11:0] + (awlen + 1) * 16 > 4096) begin $display("ERROR AW %h len %0d crosses 4 KB", awaddr, awlen + 1); errors++; end
      if (awsize != 3'd4 || awburst != 2'b01 || awaddr[3:0] != 0) begin $display("ERROR AW %h size %0d", awaddr, awsize); errors++; end
      a.addr = awaddr; a.len = awlen + 1; awq.push_back(a); bursts++;
    end
    if (wvalid && wready) begin
      if (awq.size() == 0) begin $display("ERROR W beat before its AW"); errors++; end
      else begin
        wbuf.push_back(wdata); wbeat++;
        if (wstrb != 16'hffff) begin $display("ERROR wstrb %h", wstrb); errors++; end
        if (wlast != (wbeat == awq[0].len)) begin $display("ERROR wlast %0d at beat %0d of %0d", wlast, wbeat, awq[0].len); errors++; end
        if (wbeat == awq[0].len) begin
          bq_t b; b.addr = awq[0].addr; b.len = awq[0].len; b.due = cyc + lat + ($urandom % (jit + 1)); b.d = wbuf;
          pend.push_back(b); wbuf = {}; wbeat = 0; void'(awq.pop_front());
        end
      end
    end
    // write responses in order; the data lands in DRAM with the response
    bvalid <= 0;
    if (pend.size() > 0 && pend[0].due <= cyc && ($urandom % 3) != 0) begin
      for (int i = 0; i < pend[0].len; i++) dram[(pend[0].addr >> 4) + i] = pend[0].d[i];
      void'(pend.pop_front()); bvalid <= 1;
    end
  end

  // tokens
  int g2s_given = 0, s2g_got = 0, s2g_exp = 0, checked = 0;
  typedef struct { longint ent; reg [127:0] v; } ex_t;
  ex_t expq[$];            // expected DRAM entries, in instruction order
  int exp_end[$];          // per pushing instruction: number of expected entries up to it
  always @(posedge clk) begin
    if (g2s_tvalid && g2s_tready) begin g2s_tvalid <= 0; g2s_given++; end
    else if (!g2s_tvalid && ($urandom % 4) == 0) g2s_tvalid <= 1;
    s2g_tready <= ($urandom % 3) != 0;
    if (s2g_tvalid && s2g_tready) begin
      // every write of the instructions up to this token must be in DRAM
      for (int i = checked; i < exp_end[s2g_got]; i++)
        if (!dram.exists(expq[i].ent) || dram[expq[i].ent] !== expq[i].v) begin
          if (errors < 10) $display("ERROR at s2g %0d: entry %0d not (yet) right", s2g_got, expq[i].ent); errors++; break;
        end
      checked = exp_end[s2g_got];
      s2g_got++;
    end
  end

  task automatic send(input [255:0] ins);
    int s = ins[24:9], ys = ins[79:64], xs = ins[95:80], st = ins[111:96]; longint d = ins[56:25];
    insn_tdata <= ins; insn_tvalid <= 1;
    @(posedge clk); while (!insn_tready) @(posedge clk);
    insn_tvalid <= 0;
    for (int y = 0; y < ys; y++)
      for (int x = 0; x < xs; x++) begin
        ex_t e; e.ent = (64'h1000_0000 >> 4) + d + y * st + x; e.v = omem((s + y * xs + x) % 4096); expq.push_back(e);
      end
    if (ins[5]) begin exp_end.push_back(expq.size()); s2g_exp++; end
  endtask

  function automatic [255:0] mk(int s, longint d, int ys, int xs, int st, int pop, int push);
    reg [255:0] r = 0;
    r[2:0] = 3'd1; r[3] = pop; r[5] = push; r[8:7] = 2'd0; r[24:9] = s; r[56:25] = d; r[79:64] = ys; r[95:80] = xs;
    r[111:96] = st;
    return r;
  endfunction

  int seed = 1, n = 300, perf = 0, rowb = 256, rows = 512;
  longint dnext = 0;
  initial begin
    void'($value$plusargs("seed=%d", seed)); void'($value$plusargs("n=%d", n)); void'($value$plusargs("lat=%d", lat));
    void'($value$plusargs("jit=%d", jit)); void'($value$plusargs("bp=%d", bp)); void'($value$plusargs("perf=%d", perf));
    void'($value$plusargs("rowb=%d", rowb)); void'($value$plusargs("rows=%d", rows)); void'($value$plusargs("dbg=%d", dbg));
    process::self().srandom(seed);
    repeat (5) @(posedge clk); rstn <= 1; repeat (2) @(posedge clk);
    if (perf) begin
      longint t0; int xs = rowb / 16;
      bp = 0; jit = 0; t0 = cyc;
      send(mk(0, 64, rows, xs, 2 * xs, 0, 1));
      wait (s2g_got == s2g_exp);
      $display("PERF rows %0d of %0d bytes (B latency %0d): %0d cycles, %.1f cycles per row, %.2f bytes per cycle", rows, rowb,
               lat, cyc - t0, real'(cyc - t0) / rows, real'(rows * rowb) / (cyc - t0));
    end else begin
      for (int i = 0; i < n; i++) begin
        int ys = $urandom % 12, xs = 1 + $urandom % ((i % 5 == 0) ? 600 : 60), st = xs + ($urandom % 40);
        send(mk($urandom % 4096, dnext, ys, xs, st, $urandom % 2, $urandom % 2));
        dnext += ys * st + xs + 64;
        if ($urandom % 10 == 0) repeat ($urandom % 200) @(posedge clk);
      end
      send(mk(0, 0, 0, 0, 0, 0, 1));   // a last token: after every write before it
      fork
        begin wait (s2g_got == s2g_exp); repeat (100) @(posedge clk); end
        begin repeat (3000000) @(posedge clk); $display("ERROR timeout: s2g %0d of %0d, AW %0d, pend %0d, W beat %0d", s2g_got, s2g_exp, awq.size(), pend.size(), wbeat); errors++; end
      join_any
      for (int i = 0; i < expq.size(); i++)
        if (!dram.exists(expq[i].ent) || dram[expq[i].ent] !== expq[i].v) begin
          if (errors < 10) $display("ERROR entry %0d (expected item %0d)", expq[i].ent, i); errors++; end
      if (awq.size() != 0 || pend.size() != 0) begin $display("ERROR bursts left: AW %0d, B %0d", awq.size(), pend.size()); errors++; end
      $display("RESULT %s: %0d instructions, %0d bursts, %0d entries, s2g %0d / %0d, g2s %0d, %0d cycles, errors %0d",
               errors ? "FAIL" : "PASS", n, bursts, expq.size(), s2g_got, s2g_exp, g2s_given, cyc, errors);
    end
    $finish;
  end
endmodule
