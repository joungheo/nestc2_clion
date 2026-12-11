// #### JO added (2026-12-04, docs/evta_gemm_2clk.md §9): load_dma WP2 = 1 (wgt LOADs over two read ports) against the
// reference model of the HLS load, as tb_load_dma.sv: random inp (pads) / wgt LOADs, two AXI read slaves with their
// own random latency and stalls (bursts checked: <= 256 beats, not across 4 KB; wgt bursts 16 beats on either port,
// inp only on port 0), random token timing. The SRAM contents are compared when the last l2g token arrives (every
// write must be in by then) and again at the end; both lanes' writes to one bank in one cycle are an error.
// plusargs: seed, n, lat, jit, bp (% R stall), lat1 / jit1 / bp1 (port 1; default the same), dbg,
//           perf=1 rowb= rows= (one big LOAD: cycles per row)
`timescale 1ns / 1ps
module axi_rd_slave #(parameter integer P = 0) (
  input wire clk, input wire [31:0] araddr, input wire [7:0] arlen, input wire arvalid, output reg arready,
  output reg [127:0] rdata, output reg rvalid, output reg rlast, input wire rready);
  int lat = 60, jit = 20, bp = 20, errors = 0, bursts = 0, beats = 0;
  typedef struct { int addr; int len; longint due; } req_t;
  req_t rq[$];
  longint cyc = 0;
  int beat = 0;
  initial begin arready = 0; rvalid = 0; rlast = 0; end
  function automatic [127:0] dram_beat(input [31:0] a);
    dram_beat = {a ^ 32'h9e3779b9, a * 32'd2654435761, ~a, a + 32'h01234567};
  endfunction
  always @(posedge clk) begin
    cyc <= cyc + 1;
    arready <= ($urandom % 100) >= 10;
    if (arvalid && arready) begin
      req_t r;
      if (arlen > 255 || (araddr[11:0] + (arlen + 1) * 16) > 4096) begin
        $display("ERROR port %0d burst %h len %0d crosses 4 KB", P, araddr, arlen + 1); errors++;
      end
      if (araddr[3:0] != 0) begin $display("ERROR port %0d AR %h", P, araddr); errors++; end
      r.addr = araddr; r.len = arlen + 1; r.due = cyc + lat + ($urandom % (jit + 1));
      rq.push_back(r); bursts++;
    end
    if (rvalid && rready) begin
      beats++; beat++;
      if (beat == rq[0].len) begin rq.pop_front(); beat = 0; end
    end
    if (rvalid && !rready) ;
    else if (rq.size() > 0 && rq[0].due <= cyc && ($urandom % 100) >= bp) begin
      rvalid <= 1; rdata <= dram_beat(rq[0].addr + 16 * beat); rlast <= (beat == rq[0].len - 1);
    end else rvalid <= 0;
  end
endmodule

// #### JO added (2026-12-11): parameter IP2 = 1: inp bursts alternate over the ports (load_dma IP2), then allowed on port 1
module tb_load_dma2p #(parameter integer WCLIP = 0, parameter integer IP2 = 0);
  function automatic [127:0] clipref(input [127:0] d);   // #### JO added (2026-12-08): load_dma WCLIP
    clipref = d;
    if (WCLIP != 0) for (int b = 0; b < 16; b++) if (d[8*b +: 8] == 8'h80) clipref[8*b +: 8] = 8'h81;
  endfunction   // #### JO: WCLIP (2026-12-08)
  reg clk = 0, rstn = 0;
  always #1.25 clk = ~clk;

  reg  [255:0] insn_tdata; reg insn_tvalid = 0; wire insn_tready;
  reg  [7:0] g2l_tdata = 1; reg g2l_tvalid = 0; wire g2l_tready;
  wire [7:0] l2g_tdata; wire l2g_tvalid; reg l2g_tready = 1;
  wire [31:0] araddr, araddr1; wire [7:0] arlen, arlen1; wire arvalid, arvalid1, arready, arready1;
  wire [2:0] arsize, arprot; wire [1:0] arburst; wire [3:0] arcache;
  wire [127:0] rdata, rdata1; wire rvalid, rlast, rready, rvalid1, rlast1, rready1;
  wire [15:0] inp_addr, wgt_addr, wgt_addr1; wire inp_we; wire [15:0] wgt_we, wgt_we1; wire [127:0] inp_din, wgt_din, wgt_din1;

  load_dma #(.MAX_OUT(16), .WP2(1), .WCLIP(WCLIP), .IP2(IP2)) dut(.clk(clk), .rstn(rstn),
    .insn_tdata(insn_tdata), .insn_tvalid(insn_tvalid), .insn_tready(insn_tready),
    .g2l_tdata(g2l_tdata), .g2l_tvalid(g2l_tvalid), .g2l_tready(g2l_tready),
    .l2g_tdata(l2g_tdata), .l2g_tvalid(l2g_tvalid), .l2g_tready(l2g_tready),
    .inp_base(32'd0), .wgt_base(32'd0),
    .araddr(araddr), .arlen(arlen), .arvalid(arvalid), .arready(arready), .arsize(arsize), .arburst(arburst),
    .arcache(arcache), .arprot(arprot), .rdata(rdata), .rvalid(rvalid), .rlast(rlast), .rready(rready),
    .araddr1(araddr1), .arlen1(arlen1), .arvalid1(arvalid1), .arready1(arready1), .rdata1(rdata1), .rvalid1(rvalid1),
    .rlast1(rlast1), .rready1(rready1),
    .inp_addr(inp_addr), .inp_we(inp_we), .inp_din(inp_din), .wgt_addr(wgt_addr), .wgt_we(wgt_we), .wgt_din(wgt_din),
    .wgt_addr1(wgt_addr1), .wgt_we1(wgt_we1), .wgt_din1(wgt_din1));
  axi_rd_slave #(0) s0(.clk(clk), .araddr(araddr), .arlen(arlen), .arvalid(arvalid), .arready(arready),
    .rdata(rdata), .rvalid(rvalid), .rlast(rlast), .rready(rready));
  axi_rd_slave #(1) s1(.clk(clk), .araddr(araddr1), .arlen(arlen1), .arvalid(arvalid1), .arready(arready1),
    .rdata(rdata1), .rvalid(rvalid1), .rlast(rlast1), .rready(rready1));

  function automatic [127:0] dram_beat(input [31:0] a);
    dram_beat = {a ^ 32'h9e3779b9, a * 32'd2654435761, ~a, a + 32'h01234567};
  endfunction

  reg [127:0] inp_dut [0:4095], inp_ref [0:4095];
  reg [127:0] wgt_dut [0:2047][0:15], wgt_ref [0:2047][0:15];
  int errors = 0, both = 0;
  always @(posedge clk) begin
    if (inp_we) inp_dut[inp_addr[11:0]] <= inp_din;
    if ((wgt_we & wgt_we1) != 0) begin $display("ERROR both lanes write bank(s) %h", wgt_we & wgt_we1); errors++; end
    if (wgt_we != 0 && wgt_we1 != 0) both++;
    for (int b = 0; b < 16; b++) begin
      if (wgt_we[b]) wgt_dut[wgt_addr[10:0]][b] <= wgt_din;
      if (wgt_we1[b]) wgt_dut[wgt_addr1[10:0]][b] <= wgt_din1;
    end
  end
  // inp only on port 0, wgt bursts 16 beats
  always @(posedge clk) begin
    if (arvalid1 && arready1 && arlen1 != 8'd15 && !(IP2 && !dut.i_wgt)) begin $display("ERROR port 1 burst of %0d beats", arlen1 + 1); errors++; end
    if (arvalid && arready && dut.i_wgt && arlen != 8'd15) begin $display("ERROR port 0 wgt burst of %0d beats", arlen + 1); errors++; end
  end

  longint cyc = 0;
  always @(posedge clk) cyc <= cyc + 1;
  int g2l_given = 0, l2g_got = 0, l2g_exp = 0, nsent = 0, dbg = 0;
  always @(posedge clk) begin
    if (g2l_tvalid && g2l_tready) begin g2l_tvalid <= 0; g2l_given++; end
    else if (!g2l_tvalid && ($urandom % 4) == 0) g2l_tvalid <= 1;
    l2g_tready <= ($urandom % 3) != 0;
    if (l2g_tvalid && l2g_tready) l2g_got++;
  end

  task automatic model(input [255:0] ins);
    int mem = ins[8:7], s = ins[24:9], d = ins[56:25], ys = ins[79:64], xs = ins[95:80], st = ins[111:96];
    int yp0 = ins[115:112], yp1 = ins[119:116], xp0 = ins[123:120], xp1 = ins[127:124];
    if (mem == 2) begin
      int w = xp0 + xs + xp1;
      for (int i = 0; i < w * yp0; i++) inp_ref[(s++) % 4096] = 0;
      for (int y = 0; y < ys; y++) begin
        for (int i = 0; i < xp0; i++) inp_ref[(s++) % 4096] = 0;
        for (int x = 0; x < xs; x++) inp_ref[(s++) % 4096] = dram_beat((d + y * st + x) * 16);
        for (int i = 0; i < xp1; i++) inp_ref[(s++) % 4096] = 0;
      end
      for (int i = 0; i < w * yp1; i++) inp_ref[(s++) % 4096] = 0;
    end else if (mem == 1) begin
      for (int y = 0; y < ys; y++)
        for (int x = 0; x < xs; x++) begin
          for (int b = 0; b < 16; b++) wgt_ref[s % 2048][b] = clipref(dram_beat((d + y * st + x) * 256 + 16 * b));
          s++;
        end
    end
  endtask

  task automatic send(input [255:0] ins);
    insn_tdata <= ins; insn_tvalid <= 1;
    @(posedge clk); while (!insn_tready) @(posedge clk);
    insn_tvalid <= 0;
    model(ins);
    if (dbg) $display("insn %0d mem %0d s %0d d %0d ys %0d xs %0d st %0d", nsent, ins[8:7], ins[24:9], ins[56:25], ins[79:64], ins[95:80], ins[111:96]);
    nsent++;
    if (ins[6]) l2g_exp++;
  endtask

  function automatic [255:0] mk(int mem, int s, int d, int ys, int xs, int st, int yp0, int yp1, int xp0, int xp1,
                                int pop, int push);
    reg [255:0] r = 0;
    r[4] = pop; r[6] = push; r[8:7] = mem; r[24:9] = s; r[56:25] = d; r[79:64] = ys; r[95:80] = xs;
    r[111:96] = st; r[115:112] = yp0; r[119:116] = yp1; r[123:120] = xp0; r[127:124] = xp1;
    return r;
  endfunction

  task automatic compare(input string when);
    int e = 0;
    for (int i = 0; i < 4096; i++) if (inp_dut[i] !== inp_ref[i]) begin
      if (e < 5) $display("ERROR (%s) inp[%0d] got %h exp %h", when, i, inp_dut[i], inp_ref[i]); e++; end
    for (int i = 0; i < 2048; i++) for (int b = 0; b < 16; b++) if (wgt_dut[i][b] !== wgt_ref[i][b]) begin
      if (e < 10) $display("ERROR (%s) wgt[%0d][%0d] got %h exp %h", when, i, b, wgt_dut[i][b], wgt_ref[i][b]); e++; end
    errors += e;
  endtask

  int seed = 1, n = 300, perf = 0, rowb = 256, rows = 512, lat = 60, jit = 20, bp = 20, lat1 = -1, jit1 = -1, bp1 = -1;
  initial begin
    void'($value$plusargs("seed=%d", seed)); void'($value$plusargs("dbg=%d", dbg)); void'($value$plusargs("n=%d", n));
    void'($value$plusargs("lat=%d", lat)); void'($value$plusargs("jit=%d", jit)); void'($value$plusargs("bp=%d", bp));
    void'($value$plusargs("lat1=%d", lat1)); void'($value$plusargs("jit1=%d", jit1)); void'($value$plusargs("bp1=%d", bp1));
    void'($value$plusargs("perf=%d", perf)); void'($value$plusargs("rowb=%d", rowb)); void'($value$plusargs("rows=%d", rows));
    process::self().srandom(seed);
    s0.lat = lat; s0.jit = jit; s0.bp = bp;
    s1.lat = lat1 < 0 ? lat : lat1; s1.jit = jit1 < 0 ? jit : jit1; s1.bp = bp1 < 0 ? bp : bp1;
    for (int i = 0; i < 4096; i++) begin inp_dut[i] = 0; inp_ref[i] = 0; end
    for (int i = 0; i < 2048; i++) for (int b = 0; b < 16; b++) begin wgt_dut[i][b] = 0; wgt_ref[i][b] = 0; end
    repeat (5) @(posedge clk); rstn <= 1; repeat (2) @(posedge clk);
    if (perf) begin
      longint t0;
      int xs = rowb >= 256 ? rowb / 256 : 1, mem = rowb >= 256 ? 1 : 2;
      if (mem == 2) xs = rowb / 16;
      s0.bp = 0; s0.jit = 0; s1.bp = 0; s1.jit = 0;
      t0 = cyc;
      send(mk(mem, 0, 64, rows, xs, 2 * xs, 0, 0, 0, 0, 0, 1));
      wait (l2g_got == l2g_exp);
      $display("PERF rows %0d of %0d bytes (lat %0d): %0d cycles, %.1f cycles per row, %.2f bytes per cycle", rows, rowb,
               lat, cyc - t0, real'(cyc - t0) / rows, real'(rows * rowb) / (cyc - t0));
    end else begin
      for (int i = 0; i < n; i++) begin
        int mem = ($urandom % 2) ? 2 : 1, ys, xs, st, s, d;
        if (mem == 2) begin
          ys = $urandom % 12; xs = $urandom % 40; st = xs + ($urandom % 30); s = $urandom % 4096; d = $urandom % 100000;
          send(mk(2, s, d, ys, xs, st, $urandom % 3, $urandom % 3, $urandom % 3, $urandom % 3, $urandom % 2, $urandom % 2));
        end else begin
          ys = $urandom % 10; xs = 1 + $urandom % ((i % 7 == 0) ? 64 : 9); st = xs + ($urandom % 70);
          s = $urandom % 2048; d = $urandom % 20000;
          send(mk(1, s, d, ys, xs, st, 0, 0, 0, 0, $urandom % 2, $urandom % 2));
        end
        if ($urandom % 10 == 0) repeat ($urandom % 200) @(posedge clk);
      end
      send(mk(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1));   // a last token: after every write before it
      fork
        begin wait (l2g_got == l2g_exp); @(posedge clk); compare("at the last token"); repeat (2000) @(posedge clk); end
        begin repeat (2000000) @(posedge clk); $display("ERROR timeout: l2g %0d of %0d, writer %0d n0 %0d n1 %0d tot %0d", l2g_got, l2g_exp, dut.wst, dut.n0, dut.n1, dut.w_tot); errors++; end
      join_any
      compare("end");
      errors += s0.errors + s1.errors;
      if (s0.rq.size() + s1.rq.size() != 0) begin $display("ERROR bursts left %0d %0d", s0.rq.size(), s1.rq.size()); errors++; end
      $display("RESULT %s: %0d instructions, bursts %0d + %0d, beats %0d + %0d, cycles with both lanes %0d, l2g %0d / %0d, %0d cycles, errors %0d",
               errors ? "FAIL" : "PASS", n, s0.bursts, s1.bursts, s0.beats, s1.beats, both, l2g_got, l2g_exp, cyc, errors);
    end
    $finish;
  end
endmodule
