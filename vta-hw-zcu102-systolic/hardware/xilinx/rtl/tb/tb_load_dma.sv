// #### JO added (2026-11-30, docs/evta_dma.md): load_dma against a reference model of the HLS load (load_pad_2d / load_2d).
// Random LOAD instructions (inp with pads, wgt), an AXI read slave with random latency and stalls that checks the
// bursts (<= 256 beats, not across 4 KB), random token / ready timing. At the end the inp and wgt SRAM contents must
// equal the model's, every l2g token must have come, and the bursts per row are reported.
// plusargs: seed, n (instructions), lat (min read latency, cycles), jit (extra random latency), bp (% R stall),
//           perf=1 (one big timing case instead: rows of rowb bytes, cycles per row)
`timescale 1ns / 1ps
module tb_load_dma;
  reg clk = 0, rstn = 0;
  always #1.25 clk = ~clk;

  reg  [255:0] insn_tdata; reg insn_tvalid = 0; wire insn_tready;
  reg  [7:0] g2l_tdata = 1; reg g2l_tvalid = 0; wire g2l_tready;
  wire [7:0] l2g_tdata; wire l2g_tvalid; reg l2g_tready = 1;
  wire [31:0] araddr; wire [7:0] arlen; wire arvalid; reg arready = 0;
  wire [2:0] arsize, arprot; wire [1:0] arburst; wire [3:0] arcache;
  reg [127:0] rdata; reg rvalid = 0, rlast = 0; wire rready;
  wire [15:0] inp_addr, wgt_addr; wire inp_we; wire [15:0] wgt_we; wire [127:0] inp_din, wgt_din;

  load_dma #(.MAX_OUT(16)) dut(.clk(clk), .rstn(rstn),
    .insn_tdata(insn_tdata), .insn_tvalid(insn_tvalid), .insn_tready(insn_tready),
    .g2l_tdata(g2l_tdata), .g2l_tvalid(g2l_tvalid), .g2l_tready(g2l_tready),
    .l2g_tdata(l2g_tdata), .l2g_tvalid(l2g_tvalid), .l2g_tready(l2g_tready),
    .inp_base(32'd0), .wgt_base(32'd0),
    .araddr(araddr), .arlen(arlen), .arvalid(arvalid), .arready(arready), .arsize(arsize), .arburst(arburst),
    .arcache(arcache), .arprot(arprot), .rdata(rdata), .rvalid(rvalid), .rlast(rlast), .rready(rready),
    .inp_addr(inp_addr), .inp_we(inp_we), .inp_din(inp_din), .wgt_addr(wgt_addr), .wgt_we(wgt_we), .wgt_din(wgt_din));

  // DRAM: byte address -> 128-bit beat, a function of the address
  function automatic [127:0] dram_beat(input [31:0] a);
    dram_beat = {a ^ 32'h9e3779b9, a * 32'd2654435761, ~a, a + 32'h01234567};
  endfunction

  // SRAMs: DUT and model
  reg [127:0] inp_dut [0:4095], inp_ref [0:4095];
  reg [127:0] wgt_dut [0:2047][0:15], wgt_ref [0:2047][0:15];
  always @(posedge clk) begin
    if (inp_we) inp_dut[inp_addr[11:0]] <= inp_din;
    for (int b = 0; b < 16; b++) if (wgt_we[b]) wgt_dut[wgt_addr[10:0]][b] <= wgt_din;
  end

  int dbg = 0, nsent = 0;
  int wcmd = -1, bad_w = 0;
  always @(posedge clk) if (dut.cq_pop) wcmd++;
  int exp_addr[$]; int exp_insn[$]; int beat_addr_q[$]; int nbeat = 0, first_bad = -1;
  // AXI read slave
  int lat = 60, jit = 20, bp = 20, errors = 0, bursts = 0;
  typedef struct { int addr; int len; longint due; } req_t;
  req_t rq[$];
  longint cyc = 0;
  always @(posedge clk) cyc <= cyc + 1;
  always @(posedge clk) begin
    arready <= ($urandom % 100) >= 10;
    if (arvalid && arready) begin
      req_t r;
      if (arlen > 255 || (araddr[11:0] + (arlen + 1) * 16) > 4096) begin
        $display("ERROR burst %h len %0d crosses 4 KB", araddr, arlen + 1); errors++;
      end
      if (arsize != 3'd4 || arburst != 2'b01 || araddr[3:0] != 0) begin $display("ERROR AR %h size %0d", araddr, arsize); errors++; end
      r.addr = araddr; r.len = arlen + 1; r.due = cyc + lat + ($urandom % (jit + 1));
      rq.push_back(r); bursts++;
    end
  end
  int beat = 0;
  always @(posedge clk) begin
    if (rvalid && rready) begin
      if (first_bad < 0 && exp_addr.size() > 0 && (rq[0].addr + 16 * beat) != exp_addr[0]) begin
        first_bad = nbeat;
        $display("ERROR beat %0d: address %0d, expected %0d (instruction %0d), writer state %0d row %0d x %0d", nbeat,
                 rq[0].addr + 16 * beat, exp_addr[0], exp_insn[0], dut.wst, dut.w_row, dut.w_x);
      end
      if (!bad_w && exp_insn.size() > 0 && exp_insn[0] != wcmd) begin
        bad_w = 1;
        $display("ERROR beat %0d of instruction %0d taken by the writer in instruction %0d (state %0d mem %0d ys %0d xs %0d pads %0d %0d %0d %0d row %0d x %0d beat %0d)",
                 nbeat, exp_insn[0], wcmd, dut.wst, dut.w_mem, dut.w_ys, dut.w_xs, dut.w_yp0, dut.w_yp1, dut.w_xp0, dut.w_xp1, dut.w_row, dut.w_x, dut.w_beat);
      end
      if (exp_addr.size() > 0) begin void'(exp_addr.pop_front()); void'(exp_insn.pop_front()); end
      nbeat++;
      beat++;
      if (beat == rq[0].len) begin rq.pop_front(); beat = 0; end
    end
    if (rvalid && !rready) ;   // hold the beat
    else if (rq.size() > 0 && rq[0].due <= cyc && ($urandom % 100) >= bp) begin
      rvalid <= 1; rdata <= dram_beat(rq[0].addr + 16 * beat); rlast <= (beat == rq[0].len - 1);
    end else rvalid <= 0;
  end

  // tokens: g2l available at random, l2g ready at random
  int g2l_given = 0, l2g_got = 0, l2g_exp = 0;
  always @(posedge clk) begin
    if (g2l_tvalid && g2l_tready) begin g2l_tvalid <= 0; g2l_given++; end
    else if (!g2l_tvalid && ($urandom % 4) == 0) g2l_tvalid <= 1;
    l2g_tready <= ($urandom % 3) != 0;
    if (l2g_tvalid && l2g_tready) l2g_got++;
  end

  // reference model of the HLS load
  task automatic model(input [255:0] ins);
    int mem = ins[8:7], s = ins[24:9], d = ins[56:25], ys = ins[79:64], xs = ins[95:80], st = ins[111:96];
    int yp0 = ins[115:112], yp1 = ins[119:116], xp0 = ins[123:120], xp1 = ins[127:124];
    if (mem == 2) begin
      int w = xp0 + xs + xp1;
      for (int i = 0; i < w * yp0; i++) inp_ref[(s++) % 4096] = 0;
      for (int y = 0; y < ys; y++) begin
        for (int i = 0; i < xp0; i++) inp_ref[(s++) % 4096] = 0;
        for (int x = 0; x < xs; x++) begin inp_ref[(s++) % 4096] = dram_beat((d + y * st + x) * 16); exp_addr.push_back((d + y * st + x) * 16); exp_insn.push_back(nsent); end
        for (int i = 0; i < xp1; i++) inp_ref[(s++) % 4096] = 0;
      end
      for (int i = 0; i < w * yp1; i++) inp_ref[(s++) % 4096] = 0;
    end else if (mem == 1) begin
      for (int y = 0; y < ys; y++)
        for (int x = 0; x < xs; x++) begin
          for (int b = 0; b < 16; b++) begin wgt_ref[s % 2048][b] = dram_beat((d + y * st + x) * 256 + 16 * b); exp_addr.push_back((d + y * st + x) * 256 + 16 * b); exp_insn.push_back(nsent); end
          s++;
        end
    end
  endtask

  task automatic send(input [255:0] ins);
    insn_tdata <= ins; insn_tvalid <= 1;
    @(posedge clk); while (!insn_tready) @(posedge clk);
    insn_tvalid <= 0;
    model(ins);
    if (dbg) $display("insn %0d mem %0d s %0d d %0d ys %0d xs %0d st %0d pads %0d %0d %0d %0d pop %0d push %0d", nsent, ins[8:7], ins[24:9], ins[56:25], ins[79:64], ins[95:80], ins[111:96], ins[115:112], ins[119:116], ins[123:120], ins[127:124], ins[4], ins[6]);
    nsent++;
    if (ins[6]) l2g_exp++;
  endtask

  function automatic [255:0] mk(int mem, int s, int d, int ys, int xs, int st, int yp0, int yp1, int xp0, int xp1,
                                int pop, int push);
    reg [255:0] r = 0;
    r[2:0] = 3'd0; r[4] = pop; r[6] = push; r[8:7] = mem; r[24:9] = s; r[56:25] = d; r[79:64] = ys; r[95:80] = xs;
    r[111:96] = st; r[115:112] = yp0; r[119:116] = yp1; r[123:120] = xp0; r[127:124] = xp1;
    return r;
  endfunction

  int seed = 1, n = 300, perf = 0, rowb = 256, rows = 512;
  initial begin
    void'($value$plusargs("seed=%d", seed)); void'($value$plusargs("dbg=%d", dbg)); void'($value$plusargs("n=%d", n)); void'($value$plusargs("lat=%d", lat));
    void'($value$plusargs("jit=%d", jit)); void'($value$plusargs("bp=%d", bp)); void'($value$plusargs("perf=%d", perf));
    void'($value$plusargs("rowb=%d", rowb)); void'($value$plusargs("rows=%d", rows));
    process::self().srandom(seed);
    for (int i = 0; i < 4096; i++) begin inp_dut[i] = 0; inp_ref[i] = 0; end
    for (int i = 0; i < 2048; i++) for (int b = 0; b < 16; b++) begin wgt_dut[i][b] = 0; wgt_ref[i][b] = 0; end
    repeat (5) @(posedge clk); rstn <= 1; repeat (2) @(posedge clk);
    if (perf) begin
      // timing: rows of rowb bytes, stride twice the row (not contiguous)
      longint t0;
      int xs = rowb >= 256 ? rowb / 256 : 1, mem = rowb >= 256 ? 1 : 2;
      if (mem == 2) xs = rowb / 16;
      bp = 0; jit = 0;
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
          send(mk(2, s, d, ys, xs, st, $urandom % 3, $urandom % 3, $urandom % 3, $urandom % 3, $urandom % 2,
                  $urandom % 2));
        end else begin
          ys = $urandom % 10; xs = 1 + $urandom % ((i % 7 == 0) ? 64 : 9); st = xs + ($urandom % 70);
          s = $urandom % 2048; d = $urandom % 20000;
          send(mk(1, s, d, ys, xs, st, 0, 0, 0, 0, $urandom % 2, $urandom % 2));
        end
        if ($urandom % 10 == 0) repeat ($urandom % 200) @(posedge clk);
      end
      send(mk(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1));   // a last token: after every write before it
      fork
        begin wait (l2g_got == l2g_exp); repeat (2000) @(posedge clk); end
        begin repeat (2000000) @(posedge clk); $display("ERROR timeout: l2g %0d of %0d", l2g_got, l2g_exp); errors++;
          $display("  issuer %0d row %0d rem %0d inflight %0d | writer %0d mem %0d ys %0d xs %0d pads %0d %0d %0d %0d row %0d x %0d beat %0d | slave q %0d beat %0d rvalid %0d",
            dut.ist, dut.row, dut.rem, dut.inflight, dut.wst, dut.w_mem, dut.w_ys, dut.w_xs, dut.w_yp0, dut.w_yp1, dut.w_xp0, dut.w_xp1,
            dut.w_row, dut.w_x, dut.w_beat, rq.size(), beat, rvalid);
          $display("  beats delivered %0d, expected left %0d (next of instruction %0d), w_sram %0d", nbeat, exp_addr.size(), exp_insn.size() ? exp_insn[0] : -1, dut.w_sram); end
      join_any
      repeat (20) @(posedge clk);
      for (int i = 0; i < 4096; i++) if (inp_dut[i] !== inp_ref[i]) begin
        if (errors < 10) $display("ERROR inp[%0d] got %h exp %h", i, inp_dut[i], inp_ref[i]); errors++; end
      for (int i = 0; i < 2048; i++) for (int b = 0; b < 16; b++) if (wgt_dut[i][b] !== wgt_ref[i][b]) begin
        if (errors < 10) $display("ERROR wgt[%0d][%0d] got %h exp %h", i, b, wgt_dut[i][b], wgt_ref[i][b]); errors++; end
      if (rq.size() != 0) begin $display("ERROR %0d bursts left", rq.size()); errors++; end
      $display("RESULT %s: %0d instructions, %0d bursts, l2g %0d / %0d, g2l %0d, %0d cycles, errors %0d",
               errors ? "FAIL" : "PASS", n, bursts, l2g_got, l2g_exp, g2l_given, cyc, errors);
    end
    $finish;
  end
endmodule
