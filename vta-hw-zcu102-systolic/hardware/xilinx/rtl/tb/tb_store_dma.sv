// #### JO added (2026-12-01, docs/evta_dma.md): store_dma against a model of the HLS store (one row of x_size out
// entries per y, out_mem entries in order). Random STORE instructions, an AXI write slave with random AW / W ready and
// write-response latency that checks the bursts (<= 256 beats, not across 4 KB, WLAST). A burst's data reaches the
// DRAM model only with its write response, and at every s2g token all the writes of the instructions up to it must
// be there. plusargs: seed, n, lat (B latency), jit, bp (% W stall), rdlat (out_mem read latency 1 / 2),
//                     perf=1 rowb rows (one big STORE, cycles per row)
// #### JO added (2026-12-11, RES = 1): random residual adds (r_en, parameters) on about half the instructions, an AXI read
// slave with random AR ready / R latency / R stalls that checks the bursts (same length as the AW, not across 4 KB), the
// expected bytes from a model of the add (as vtalib's epilogue). plusargs: rbp (% R stall)
// #### JO added (2026-12-13, POOL = 1): random max pool instructions (3 x 3 with / without the halo row / column, 2 x 2), the
// expected bytes from a model of the pool over the out_mem entries of the tile
`timescale 1ns / 1ps
module tb_store_dma;
  reg clk = 0, rstn = 0;
  always #1.25 clk = ~clk;
  parameter integer RDLAT = 1;
  parameter integer RES = 0;
  parameter integer POOL = 0;
  int npool = 0;

  reg  [255:0] insn_tdata; reg insn_tvalid = 0; wire insn_tready;
  reg  [7:0] g2s_tdata = 1; reg g2s_tvalid = 0; wire g2s_tready;
  wire [7:0] s2g_tdata; wire s2g_tvalid; reg s2g_tready = 1;
  wire [31:0] awaddr; wire [7:0] awlen; wire awvalid; reg awready = 0;
  wire [2:0] awsize, awprot; wire [1:0] awburst; wire [3:0] awcache;
  wire [127:0] wdata; wire [15:0] wstrb; wire wlast, wvalid; reg wready = 0;
  reg bvalid = 0; wire bready;
  wire [15:0] out_addr; wire out_en; reg [127:0] out_dout;
  wire [31:0] araddr; wire [7:0] arlen; wire arvalid; reg arready = 0; reg [127:0] rdata; reg rvalid = 0; wire rready;

  store_dma #(.MAX_OUT(16), .RD_LAT(RDLAT), .RES(RES), .POOL(POOL)) dut(.clk(clk), .rstn(rstn),
    .insn_tdata(insn_tdata), .insn_tvalid(insn_tvalid), .insn_tready(insn_tready),
    .g2s_tdata(g2s_tdata), .g2s_tvalid(g2s_tvalid), .g2s_tready(g2s_tready),
    .s2g_tdata(s2g_tdata), .s2g_tvalid(s2g_tvalid), .s2g_tready(s2g_tready), .out_base(32'h1000_0000),
    .awaddr(awaddr), .awlen(awlen), .awvalid(awvalid), .awready(awready), .awsize(awsize), .awburst(awburst),
    .awcache(awcache), .awprot(awprot), .wdata(wdata), .wstrb(wstrb), .wlast(wlast), .wvalid(wvalid), .wready(wready),
    .bvalid(bvalid), .bready(bready), .araddr(araddr), .arlen(arlen), .arvalid(arvalid), .arready(arready),
    .rdata(rdata), .rvalid(rvalid), .rready(rready), .out_addr(out_addr), .out_en(out_en), .out_dout(out_dout));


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

  // residual DRAM: entry -> value
  function automatic [127:0] rmem(input longint e);
    rmem = {e[15:0] * 16'd31337, e[31:16] ^ 16'h3c3c, e[15:0] * 16'd257 + 16'd99, 16'h80ff ^ e[15:0], 32'h0 + e * 13, 32'h7f80_0181 ^ e};
  endfunction
  // AXI read slave: bursts in order, each after a random latency, beats with random stalls
  typedef struct { longint addr; int len; longint due; } ar_t;
  ar_t arq[$]; int rbeat = 0, rbp = 20, rbursts = 0;
  always @(posedge clk) begin
    arready <= ($urandom % 100) >= 20;
    if (arvalid && arready) begin
      ar_t a;
      if (araddr[11:0] + (arlen + 1) * 16 > 4096) begin $display("ERROR AR %h len %0d crosses 4 KB", araddr, arlen + 1); errors++; end
      if (araddr[3:0] != 0) begin $display("ERROR AR %h", araddr); errors++; end
      a.addr = araddr; a.len = arlen + 1; a.due = cyc + 20 + ($urandom % 40); arq.push_back(a); rbursts++;
    end
    if (rvalid && rready) begin
      rbeat++;
      if (rbeat == arq[0].len) begin void'(arq.pop_front()); rbeat = 0; end
    end
    if (!rvalid || rready) begin   // the channel takes the next beat
      if (arq.size() > 0 && arq[0].due <= cyc && ($urandom % 100) >= rbp) begin
        rvalid <= 1; rdata <= rmem((arq[0].addr >> 4) + rbeat);
      end else rvalid <= 0;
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

  // the residual add of one byte (store_dma.v RES)
  function automatic [7:0] radd(input [7:0] v, input [7:0] r, input [47:0] p);
    int s, h, y, u, sh = p[11:8], q2 = p[31:29];
    s = ($signed(v) <<< p[2:0]) + ($signed(r) <<< p[5:3]);
    h = (p[7:6] != 0 && sh != 0) ? (1 << (sh - 1)) - ((p[7:6] == 2 && s < 0) ? 1 : 0) : 0;
    y = (s + h) >>> sh;
    if (y < $signed(p[19:12])) y = $signed(p[19:12]); if (y > $signed(p[27:20])) y = $signed(p[27:20]);
    u = p[28] ? ((y + (q2 ? (1 << (q2 - 1)) : 0)) >>> q2) : (y <<< q2);
    if (u < $signed(p[39:32])) u = $signed(p[39:32]); if (u > $signed(p[47:40])) u = $signed(p[47:40]);
    return u[7:0];
  endfunction

  task automatic send(input [255:0] ins);
    int s = ins[24:9], ys = ins[79:64], xs = ins[95:80], st = ins[111:96]; longint d = ins[56:25];
    insn_tdata <= ins; insn_tvalid <= 1;
    @(posedge clk); while (!insn_tready) @(posedge clk);
    insn_tvalid <= 0;
    for (int y = 0; y < ys; y++)
      for (int x = 0; x < xs; x++) begin
        ex_t e; e.ent = (64'h1000_0000 >> 4) + d + y * st + x; e.v = omem((s + y * xs + x) % 4096);
        if (POOL && ins[191]) begin
          // pooled (y, x): max over the window rows / columns inside the pw x ph tile
          int pw = ins[167:160], ph = ins[175:168], k3 = ins[176], kk = k3 ? 3 : 2;
          int ec = 1 + (k3 & ins[177]), er = 1 + (k3 & ins[178]);
          for (int l = 0; l < 16; l++) begin
            int m = -128;
            for (int rr = er - kk + 1 + 2 * y; rr <= er + 2 * y; rr++)
              for (int cc = ec - kk + 1 + 2 * x; cc <= ec + 2 * x; cc++)
                if (rr >= 0 && rr < ph && cc >= 0 && cc < pw) begin
                  reg [127:0] t = omem((s + rr * pw + cc) % 4096);
                  if ($signed(t[8*l +: 8]) > m) m = $signed(t[8*l +: 8]);
                end
            e.v[8*l +: 8] = m[7:0];
          end
        end
        if (RES && ins[192]) begin
          reg [127:0] r = rmem((64'h1000_0000 >> 4) + ins[159:128] + y * st + x);
          for (int l = 0; l < 16; l++) e.v[8*l +: 8] = radd(e.v[8*l +: 8], r[8*l +: 8], ins[240:193]);
        end
        expq.push_back(e);
      end
    if (ins[5]) begin exp_end.push_back(expq.size()); s2g_exp++; end
  endtask

  function automatic [255:0] mk(int s, longint d, int ys, int xs, int st, int pop, int push);
    reg [255:0] r = 0;
    r[2:0] = 3'd1; r[3] = pop; r[5] = push; r[8:7] = 2'd0; r[24:9] = s; r[56:25] = d; r[79:64] = ys; r[95:80] = xs;
    r[111:96] = st;
    return r;
  endfunction

  //#### JO added (2026-12-13): a watchdog over the whole run (a stuck store never takes the next instruction: send waited forever)
  always @(posedge clk) if (cyc == 64'd5000000) begin
    $display("ERROR watchdog: s2g %0d of %0d, AW %0d, pend %0d, W beat %0d; dut ist %0d w_busy %0d w_pool %0d w_left %0d dq %0d pr_busy %0d r %0d c %0d pq_n %0d",
             s2g_got, s2g_exp, awq.size(), pend.size(), wbeat, dut.ist, dut.w_busy, dut.w_pool, dut.w_left, dut.dq_cnt, dut.pr_busy,
             dut.pr_r, dut.pr_c, dut.pq_n);
    $finish;
  end
  int seed = 1, n = 300, perf = 0, perfres = 0, rowb = 256, rows = 512;
  longint dnext = 0;
  initial begin
    void'($value$plusargs("seed=%d", seed)); void'($value$plusargs("n=%d", n)); void'($value$plusargs("lat=%d", lat));
    void'($value$plusargs("jit=%d", jit)); void'($value$plusargs("bp=%d", bp)); void'($value$plusargs("perf=%d", perf));
    void'($value$plusargs("rbp=%d", rbp));
    void'($value$plusargs("perfres=%d", perfres));
    void'($value$plusargs("rowb=%d", rowb)); void'($value$plusargs("rows=%d", rows)); void'($value$plusargs("dbg=%d", dbg));
    process::self().srandom(seed);
    repeat (5) @(posedge clk); rstn <= 1; repeat (2) @(posedge clk);
    if (perf) begin
      longint t0; int xs = rowb / 16;
      bp = 0; jit = 0; t0 = cyc;
      begin
        reg [255:0] pi = mk(0, 64, rows, xs, 2 * xs, 0, 1);
        if (RES && perfres) begin pi[159:128] = 32'h0020_0000; pi[192] = 1; pi[212:205] = 8'h80; pi[220:213] = 8'h7f; pi[232:225] = 8'h80; pi[240:233] = 8'h7f; end
        send(pi);   //#### JO (2026-12-11): perfres=1 with the residual add
      end
      wait (s2g_got == s2g_exp);
      $display("PERF rows %0d of %0d bytes (B latency %0d): %0d cycles, %.1f cycles per row, %.2f bytes per cycle", rows, rowb,
               lat, cyc - t0, real'(cyc - t0) / rows, real'(rows * rowb) / (cyc - t0));
    end else begin
      for (int i = 0; i < n; i++) begin
        int ys = $urandom % 12, xs = 1 + $urandom % ((i % 5 == 0) ? 600 : 60), st = xs + ($urandom % 40);
        reg [255:0] ins = mk($urandom % 4096, dnext, ys, xs, st, $urandom % 2, $urandom % 2);
        if (POOL && $urandom % 2) begin
          // a pool instruction: pooled ys x xs (xs <= 64) from a tile of pw x ph
          int k3 = $urandom % 3 != 0, hw = $urandom % 2, hh = $urandom % 2;
          ys = 1 + $urandom % 6; xs = 1 + (($urandom % 4 == 0) ? $urandom % 64 : $urandom % 16); st = xs + ($urandom % 40);
          ins[79:64] = ys; ins[95:80] = xs; ins[111:96] = st;
          ins[167:160] = 2 * xs + (k3 & hw); ins[175:168] = 2 * ys + (k3 & hh);
          ins[176] = k3; ins[177] = hw; ins[178] = hh; ins[191] = 1; npool++;
        end else
        if (RES && $urandom % 2) begin
          int lo = -128 + $urandom % 160, hi, a2 = -128 + $urandom % 160, b2;
          hi = lo + $urandom % (128 - lo); b2 = a2 + $urandom % (128 - a2);
          if ($urandom % 3 == 0) begin lo = -128; hi = 127; a2 = -128; b2 = 127; end
          ins[159:128] = dnext + 32'h0100_0000 + $urandom % 256; ins[192] = 1;
          ins[195:193] = ($urandom % 4 == 0) ? $urandom % 8 : $urandom % 4; ins[198:196] = ($urandom % 4 == 0) ? $urandom % 8 : $urandom % 3;
          ins[200:199] = $urandom % 3; ins[204:201] = ($urandom % 4 == 0) ? $urandom % 16 : $urandom % 4;
          ins[212:205] = lo; ins[220:213] = hi; ins[221] = $urandom % 2; ins[224:222] = $urandom % 4;
          ins[232:225] = a2; ins[240:233] = b2;
        end
        send(ins);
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
      if (arq.size() != 0) begin $display("ERROR read bursts left: %0d", arq.size()); errors++; end
      $display("RESULT %s: %0d instructions (%0d pool), %0d bursts (%0d read), %0d entries, s2g %0d / %0d, g2s %0d, %0d cycles, errors %0d",
               errors ? "FAIL" : "PASS", n, npool, bursts, rbursts, expq.size(), s2g_got, s2g_exp, g2s_given, cyc, errors);
    end
    $finish;
  end
endmodule
