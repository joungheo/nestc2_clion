// #### JO added (2026-12-16): store_dma_alt (one lane, bursts alternating over two ports) with the testbench of store_dma2
// (tb_store_dma2.sv; the par bit is ignored here, lane 1's out port unused). Original header:
// store_dma2 (two lanes) against the model of tb_store_dma.sv.
// The out buffer as gemm_2clk_bd.v: two halves with two pages (entry = {page, half, row[10:0]}), read latency 2, half 1's read
// address from lane 1 when it reads, else from lane 0 (so a lane 0 read of half 1 during a lane 1 read gives wrong data here
// too). Two AXI write slaves and two read slaves on one DRAM model. Random STOREs: most lie in one half and carry the par bit
// (241), some cross halves or lie in one half without the bit; residual adds and pools as tb_store_dma.sv. At every s2g token
// all the writes of the instructions up to it must be in DRAM. plusargs: seed, n, lat, jit, bp, rbp; perf=1 rowb rows perfres
`timescale 1ns / 1ps
module tb_store_dma_alt;
  reg clk = 0, rstn = 0;
  always #1.25 clk = ~clk;
  parameter integer RES = 0;
  parameter integer POOL = 0;
  int npool = 0, npar = 0;

  reg  [255:0] insn_tdata; reg insn_tvalid = 0; wire insn_tready;
  reg  [7:0] g2s_tdata = 1; reg g2s_tvalid = 0; wire g2s_tready;
  wire [7:0] s2g_tdata; wire s2g_tvalid; reg s2g_tready = 1;
  wire [31:0] awaddr [2]; wire [7:0] awlen [2]; wire awvalid [2]; reg awready [2] = '{0, 0};
  wire [127:0] wdata [2]; wire wlast [2], wvalid [2]; reg wready [2] = '{0, 0};
  reg bvalid [2] = '{0, 0};
  wire [15:0] out_addr [2]; wire out_en [2]; wire [127:0] out_dout [2];
  wire [31:0] araddr [2]; wire [7:0] arlen [2]; wire arvalid [2]; reg arready [2] = '{0, 0}; reg [127:0] rdata [2];
  reg rvalid [2] = '{0, 0}; wire rready [2];
  wire [2:0] awsize; wire [1:0] awburst; wire [15:0] wstrb;

  wire rlast [2]; reg rlast_r [2] = '{0, 0};
  assign rlast[0] = rlast_r[0]; assign rlast[1] = rlast_r[1];
  assign out_en[1] = 0; assign out_addr[1] = 0;
  parameter integer MAXB = 32;
  store_dma_alt #(.MAX_OUT(16), .RD_LAT(2), .RES(RES), .POOL(POOL), .MAXB(MAXB)) dut(.clk(clk), .rstn(rstn),
    .insn_tdata(insn_tdata), .insn_tvalid(insn_tvalid), .insn_tready(insn_tready),
    .g2s_tdata(g2s_tdata), .g2s_tvalid(g2s_tvalid), .g2s_tready(g2s_tready),
    .s2g_tdata(s2g_tdata), .s2g_tvalid(s2g_tvalid), .s2g_tready(s2g_tready), .out_base(32'h1000_0000),
    .awaddr0(awaddr[0]), .awlen0(awlen[0]), .awvalid0(awvalid[0]), .awready0(awready[0]),
    .wdata0(wdata[0]), .wlast0(wlast[0]), .wvalid0(wvalid[0]), .wready0(wready[0]), .bvalid0(bvalid[0]),
    .araddr0(araddr[0]), .arlen0(arlen[0]), .arvalid0(arvalid[0]), .arready0(arready[0]),
    .rdata0(rdata[0]), .rlast0(rlast[0]), .rvalid0(rvalid[0]), .rready0(rready[0]),
    .awaddr1(awaddr[1]), .awlen1(awlen[1]), .awvalid1(awvalid[1]), .awready1(awready[1]),
    .wdata1(wdata[1]), .wlast1(wlast[1]), .wvalid1(wvalid[1]), .wready1(wready[1]), .bvalid1(bvalid[1]),
    .araddr1(araddr[1]), .arlen1(arlen[1]), .arvalid1(arvalid[1]), .arready1(arready[1]),
    .rdata1(rdata[1]), .rlast1(rlast[1]), .rvalid1(rvalid[1]), .rready1(rready[1]),
    .out_addr(out_addr[0]), .out_en(out_en[0]), .out_dout(out_dout[0]));

  // out buffer: entry (13 bits) -> value
  function automatic [127:0] omem(input int i);
    omem = {i[15:0] * 16'd40503, 16'hbeef, i[15:0], ~i[15:0], 32'h0 + i * 7, 32'h5a5a0000 + i};
  endfunction
  int errors = 0;
  reg [127:0] s0r, s0q, s1r, s1q; reg sh1, sh2;
  wire [15:0] a1m = out_en[1] ? out_addr[1] : out_addr[0];
  always @(posedge clk) begin
    s0r <= omem({out_addr[0][12], 1'b0, out_addr[0][10:0]}); s0q <= s0r;
    s1r <= omem({a1m[12], 1'b1, a1m[10:0]}); s1q <= s1r;
    sh1 <= out_addr[0][11]; sh2 <= sh1;
    if (out_en[1] && !out_addr[1][11]) begin if (errors < 10) $display("ERROR lane 1 reads half 0 (%h)", out_addr[1]); errors++; end
    if (out_en[1] && out_en[0] && out_addr[0][11]) begin if (errors < 10) $display("ERROR both lanes read half 1"); errors++; end
  end
  assign out_dout[0] = sh2 ? s1q : s0q;
  assign out_dout[1] = s1q;

  // AXI write slaves
  int lat = 40, jit = 20, bp = 20, bursts [2] = '{0, 0}, dbg = 0;
  typedef struct { longint addr; int len; } aw_t;
  typedef struct { longint addr; int len; longint due; reg [127:0] d[$]; } bq_t;
  reg [127:0] dram [longint];
  longint cyc = 0;
  always @(posedge clk) cyc <= cyc + 1;
  int awleft [2] = '{0, 0}, pendleft [2] = '{0, 0}, arleft [2] = '{0, 0}, rbursts [2] = '{0, 0}, rbp = 20;
  int wbusy [2] = '{0, 0};       // cycles with a W beat (perf)
  // residual DRAM: entry -> value
  function automatic [127:0] rmem(input longint e);
    rmem = {e[15:0] * 16'd31337, e[31:16] ^ 16'h3c3c, e[15:0] * 16'd257 + 16'd99, 16'h80ff ^ e[15:0], 32'h0 + e * 13, 32'h7f80_0181 ^ e};
  endfunction
  typedef struct { longint addr; int len; longint due; } ar_t;
  for (genvar L = 0; L < 2; L++) begin : sl
    aw_t awq[$]; bq_t pend[$]; reg [127:0] wbuf[$]; int wbeat = 0;
    ar_t arq[$]; int rbeat = 0;
    always @(posedge clk) begin
      awready[L] <= ($urandom % 100) >= 10;
      wready[L] <= ($urandom % 100) >= bp;
      if (awvalid[L] && awready[L]) begin
        aw_t a;
        if (awaddr[L][11:0] + (awlen[L] + 1) * 16 > 4096) begin $display("ERROR AW%0d %h len %0d crosses 4 KB", L, awaddr[L], awlen[L] + 1); errors++; end
        if (awaddr[L][3:0] != 0) begin $display("ERROR AW%0d %h", L, awaddr[L]); errors++; end
        a.addr = awaddr[L]; a.len = awlen[L] + 1; awq.push_back(a); bursts[L]++;
      end
      if (wvalid[L] && wready[L]) begin
        wbusy[L]++;
        if (awq.size() == 0) begin $display("ERROR W%0d beat before its AW", L); errors++; end
        else begin
          wbuf.push_back(wdata[L]); wbeat++;
          if (wlast[L] != (wbeat == awq[0].len)) begin $display("ERROR wlast%0d %0d at beat %0d of %0d", L, wlast[L], wbeat, awq[0].len); errors++; end
          if (wbeat == awq[0].len) begin
            bq_t b; b.addr = awq[0].addr; b.len = awq[0].len; b.due = cyc + lat + ($urandom % (jit + 1)); b.d = wbuf;
            pend.push_back(b); wbuf = {}; wbeat = 0; void'(awq.pop_front());
          end
        end
      end
      bvalid[L] <= 0;
      if (pend.size() > 0 && pend[0].due <= cyc && ($urandom % 3) != 0) begin
        for (int i = 0; i < pend[0].len; i++) dram[(pend[0].addr >> 4) + i] = pend[0].d[i];
        void'(pend.pop_front()); bvalid[L] <= 1;
      end
      awleft[L] = awq.size(); pendleft[L] = pend.size();
    end
    always @(posedge clk) begin
      arready[L] <= ($urandom % 100) >= 20;
      if (arvalid[L] && arready[L]) begin
        ar_t a;
        if (araddr[L][11:0] + (arlen[L] + 1) * 16 > 4096) begin $display("ERROR AR%0d %h len %0d crosses 4 KB", L, araddr[L], arlen[L] + 1); errors++; end
        a.addr = araddr[L]; a.len = arlen[L] + 1; a.due = cyc + 20 + ($urandom % 40); arq.push_back(a); rbursts[L]++;
      end
      if (rvalid[L] && rready[L]) begin
        rbeat++;
        if (rbeat == arq[0].len) begin void'(arq.pop_front()); rbeat = 0; end
      end
      if (!rvalid[L] || rready[L]) begin
        if (arq.size() > 0 && arq[0].due <= cyc && ($urandom % 100) >= rbp) begin
          rvalid[L] <= 1; rdata[L] <= rmem((arq[0].addr >> 4) + rbeat); rlast_r[L] <= (rbeat == arq[0].len - 1);
        end else rvalid[L] <= 0;
      end
      arleft[L] = arq.size();
    end
  end

  // tokens
  int g2s_given = 0, s2g_got = 0, s2g_exp = 0, checked = 0;
  typedef struct { longint ent; reg [127:0] v; } ex_t;
  ex_t expq[$];
  int exp_end[$];
  always @(posedge clk) begin
    if (g2s_tvalid && g2s_tready) begin g2s_tvalid <= 0; g2s_given++; end
    else if (!g2s_tvalid && ($urandom % 4) == 0) g2s_tvalid <= 1;
    s2g_tready <= ($urandom % 3) != 0;
    if (s2g_tvalid && s2g_tready) begin
      for (int i = checked; i < exp_end[s2g_got]; i++)
        if (!dram.exists(expq[i].ent) || dram[expq[i].ent] !== expq[i].v) begin
          if (errors < 10) $display("ERROR at s2g %0d: entry %0d not (yet) right", s2g_got, expq[i].ent); errors++; break;
        end
      checked = exp_end[s2g_got];
      s2g_got++;
    end
  end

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
        ex_t e; e.ent = (64'h1000_0000 >> 4) + d + y * st + x; e.v = omem((s + y * xs + x) % 8192);
        if (POOL && ins[191]) begin
          int pw = ins[167:160], ph = ins[175:168], k3 = ins[176], kk = k3 ? 3 : 2;
          int ec = 1 + (k3 & ins[177]), er = 1 + (k3 & ins[178]);
          for (int l = 0; l < 16; l++) begin
            int m = -128;
            for (int rr = er - kk + 1 + 2 * y; rr <= er + 2 * y; rr++)
              for (int cc = ec - kk + 1 + 2 * x; cc <= ec + 2 * x; cc++)
                if (rr >= 0 && rr < ph && cc >= 0 && cc < pw) begin
                  reg [127:0] t = omem((s + rr * pw + cc) % 8192);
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
  // the SRAM start of an instruction of cnt out entries: in one half (and page) with par where it fits, mostly
  function automatic [16:0] place(int cnt);   // {par, sram}
    if (cnt <= 2048 && $urandom % 10 != 0) begin
      int b = ($urandom % 4) * 2048;
      place = {($urandom % 10 != 0), 16'(b + $urandom % (2048 - cnt + 1))};
    end else place = {1'b0, 16'($urandom % (8192 - cnt + 1))};
  endfunction

  always @(posedge clk) if (cyc == 64'd8000000) begin
    $display("ERROR watchdog: s2g %0d of %0d", s2g_got, s2g_exp);
    $finish;
  end
  int seed = 1, n = 300, perf = 0, perfres = 0, rowb = 256, rows = 512;
  longint dnext = 0;
  initial begin
    void'($value$plusargs("seed=%d", seed)); void'($value$plusargs("n=%d", n)); void'($value$plusargs("lat=%d", lat));
    void'($value$plusargs("jit=%d", jit)); void'($value$plusargs("bp=%d", bp)); void'($value$plusargs("perf=%d", perf));
    void'($value$plusargs("rbp=%d", rbp)); void'($value$plusargs("perfres=%d", perfres));
    void'($value$plusargs("rowb=%d", rowb)); void'($value$plusargs("rows=%d", rows)); void'($value$plusargs("dbg=%d", dbg));
    process::self().srandom(seed);
    repeat (5) @(posedge clk); rstn <= 1; repeat (2) @(posedge clk);
    if (perf) begin
      // two STOREs of rows x rowb bytes, one per half (perf=1: with par, perf=2: without)
      longint t0; int xs = rowb / 16;
      bp = 0; jit = 0; t0 = cyc;
      for (int h = 0; h < 2; h++) begin
        reg [255:0] pi = mk(h * 2048, 64 + h * 32'h0010_0000, rows, xs, 2 * xs, 0, h);
        pi[241] = perf == 1;
        if (RES && perfres) begin pi[159:128] = 32'h0020_0000 + h * 32'h0010_0000; pi[192] = 1; pi[212:205] = 8'h80; pi[220:213] = 8'h7f; pi[232:225] = 8'h80; pi[240:233] = 8'h7f; end
        send(pi);
      end
      wait (s2g_got == s2g_exp);
      $display("PERF 2 x %0d rows of %0d bytes (B latency %0d, par %0d): %0d cycles, %.2f bytes per cycle", rows, rowb, lat, perf == 1,
               cyc - t0, real'(2 * rows * rowb) / (cyc - t0));
    end else begin
      for (int i = 0; i < n; i++) begin
        int ys = $urandom % 12, xs = 1 + $urandom % ((i % 5 == 0) ? 600 : 60), st = xs + ($urandom % 40), cnt;
        reg [255:0] ins; reg [16:0] pl;
        if (i % 7 == 3) begin ys = 1 + $urandom % 4; xs = 1 + $urandom % 500; st = xs + ($urandom % 40); end   // one-half sized
        cnt = ys * xs;
        ins = mk(0, dnext, ys, xs, st, $urandom % 2, $urandom % 2);
        if (POOL && $urandom % 3 == 0) begin
          int k3 = $urandom % 3 != 0, hw = $urandom % 2, hh = $urandom % 2;
          ys = 1 + $urandom % 6; xs = 1 + (($urandom % 4 == 0) ? $urandom % 64 : $urandom % 16); st = xs + ($urandom % 40);
          ins[79:64] = ys; ins[95:80] = xs; ins[111:96] = st;
          ins[167:160] = 2 * xs + (k3 & hw); ins[175:168] = 2 * ys + (k3 & hh);
          ins[176] = k3; ins[177] = hw; ins[178] = hh; ins[191] = 1; npool++;
          cnt = ins[167:160] * ins[175:168];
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
        pl = place(cnt); ins[24:9] = pl[15:0]; ins[241] = pl[16]; npar += pl[16];
        send(ins);
        dnext += ys * st + xs + 64;
        if ($urandom % 10 == 0) repeat ($urandom % 200) @(posedge clk);
      end
      send(mk(0, 0, 0, 0, 0, 0, 1));
      fork
        begin wait (s2g_got == s2g_exp); repeat (100) @(posedge clk); end
        begin repeat (3000000) @(posedge clk); $display("ERROR timeout: s2g %0d of %0d", s2g_got, s2g_exp); errors++; end
      join_any
      for (int i = 0; i < expq.size(); i++)
        if (!dram.exists(expq[i].ent) || dram[expq[i].ent] !== expq[i].v) begin
          if (errors < 10) $display("ERROR entry %0d (expected item %0d)", expq[i].ent, i); errors++; end
      for (int l = 0; l < 2; l++) begin
        if (awleft[l] != 0 || pendleft[l] != 0) begin $display("ERROR lane %0d bursts left: AW %0d, B %0d", l, awleft[l], pendleft[l]); errors++; end
        if (arleft[l] != 0) begin $display("ERROR lane %0d read bursts left: %0d", l, arleft[l]); errors++; end
      end
      $display("RESULT %s: %0d instructions (%0d par, %0d pool), bursts %0d + %0d (read %0d + %0d), %0d entries, s2g %0d / %0d, g2s %0d, %0d cycles, errors %0d",
               errors ? "FAIL" : "PASS", n, npar, npool, bursts[0], bursts[1], rbursts[0], rbursts[1], expq.size(), s2g_got, s2g_exp, g2s_given, cyc, errors);
    end
    $finish;
  end
endmodule
