// #### JO added (2026-12-15, docs/resnet50_optimization.md §5.26, Makefile ST2=1, "_s2"): the store with two lanes. The out buffer
// of the 32 x 32 GEMM is two BRAMs (halves, gemm_2clk_bd.v om0 / om1) that the store read at one address, taking one of the two
// entries: 16 bytes per cycle. Here two store_dma engines (lanes) run at once, lane 0 on half 0 and lane 1 on half 1, each with
// its own out read port and its own AXI write / read channels: two STOREs at once, 2 x 16 bytes per cycle.
//
//   dispatcher : store_queue -> (pop g2s if pop_prev_dep) -> the instruction, without its pop / push bits, into the FIFO of
//                its lane (FD entries each, so the STOREs of one half do not hold up those of the other):
//                  par (bit PBIT; vtalib: all its out entries lie in one half) and not a pool : lane = its half (sram_base bit HBIT)
//                  else (may read both halves, as before)                                    : lane 0, alone: it waits until
//                    lane 1 has nothing left, and no instruction goes to lane 1 until it is done
//   lanes      : store_dma (lane 1 without the pool reader); insn_done counts the instructions each has finished
//   tokens     : per instruction with push_prev_dep {instructions given to lane 0, to lane 1 up to it}; its s2g token goes when
//                both lanes have finished that many: every STORE before the token is in DRAM, as with one lane
//
// The STOREs of the two lanes must write (and, with r_en, read) different DRAM areas: lane 1 may run before an earlier
// instruction of lane 0 has finished. vtalib's conv output is so (a kernel's output block is in one half).
`timescale 1ns / 1ps
module store_dma2 #(
  parameter integer MAX_OUT = 16,
  parameter integer RD_LAT = 1,
  parameter integer RES = 0,
  parameter integer POOL = 0,
  parameter integer HBIT = 11,           // the half's bit in the out entry address (DW - 1)
  parameter integer PBIT = 241,          // the instruction's par bit
  parameter [3:0] AXI_CACHE = 4'b0011,
  parameter [2:0] AXI_PROT = 3'b000
) (
  input  wire          clk,
  input  wire          rstn,
  input  wire [255:0]  insn_tdata,
  input  wire          insn_tvalid,
  output reg           insn_tready,
  input  wire [7:0]    g2s_tdata,
  input  wire          g2s_tvalid,
  output reg           g2s_tready,
  output wire [7:0]    s2g_tdata,
  output reg           s2g_tvalid,
  input  wire          s2g_tready,
  input  wire [31:0]   out_base,
  // lane 0: AXI4 write, read (residual), out read port (both halves)
  output wire [31:0]   awaddr,  output wire [7:0] awlen,  output wire awvalid,  input wire awready,
  output wire [2:0]    awsize,  output wire [1:0] awburst, output wire [3:0] awcache, output wire [2:0] awprot,
  output wire [127:0]  wdata,   output wire [15:0] wstrb, output wire wlast,    output wire wvalid, input wire wready,
  input  wire          bvalid,  output wire bready,
  output wire [31:0]   araddr,  output wire [7:0] arlen,  output wire arvalid,  input wire arready,
  input  wire [127:0]  rdata,   input wire rvalid,        output wire rready,
  output wire [15:0]   out_addr, output wire out_en,      input wire [127:0] out_dout,
  // lane 1: the same, out read port of half 1
  output wire [31:0]   awaddr1, output wire [7:0] awlen1, output wire awvalid1, input wire awready1,
  output wire [127:0]  wdata1,  output wire wlast1,       output wire wvalid1,  input wire wready1,
  input  wire          bvalid1,
  output wire [31:0]   araddr1, output wire [7:0] arlen1, output wire arvalid1, input wire arready1,
  input  wire [127:0]  rdata1,  input wire rvalid1,       output wire rready1,
  output wire [15:0]   out_addr1, output wire out_en1,    input wire [127:0] out_dout1
);
  assign s2g_tdata = 8'd1;
  localparam integer FD = 16;
  // ------------------------------------------------------------------------------------------------ lane FIFOs
  reg [255:0] f0 [0:FD-1]; reg [4:0] f0_wp, f0_rp;
  reg [255:0] f1 [0:FD-1]; reg [4:0] f1_wp, f1_rp;
  wire [4:0] f0_cnt = f0_wp - f0_rp, f1_cnt = f1_wp - f1_rp;
  wire f0_full = f0_cnt[4], f1_full = f1_cnt[4];
  wire l0_rdy, l1_rdy, l0_done, l1_done;
  // instructions given to / finished by each lane (modulo 2^16; far fewer are in flight)
  reg [15:0] disp0, disp1, done0, done1;
  // ------------------------------------------------------------------------------------------------ dispatcher
  localparam [1:0] D_IDLE = 0, D_POP = 1, D_RT = 2;
  reg [1:0] dst;
  reg [255:0] ins;
  wire d_par = ins[PBIT] && !ins[191];
  wire d_l1 = d_par && ins[9 + HBIT];
  reg excl; reg [15:0] excl_n;         // an instruction that needs both halves is in lane 0, until done0 reaches excl_n
  // token entries {disp0, disp1} of the instructions with push_prev_dep
  reg [31:0] tq [0:15]; reg [4:0] tq_wp, tq_rp;
  wire [4:0] tq_cnt = tq_wp - tq_rp;
  wire tok_ok = !ins[5] || !tq_cnt[4];
  wire go1 = d_l1 && !f1_full && !excl && tok_ok;
  wire go0 = !d_l1 && !f0_full && tok_ok && (d_par || done1 == disp1);
  wire [255:0] ins_l = ins & ~(256'd1 << 3) & ~(256'd1 << 5);
  wire [15:0] n0 = disp0 + (go0 ? 16'd1 : 16'd0), n1 = disp1 + (go1 ? 16'd1 : 16'd0);
  always @(posedge clk) begin
    if (!rstn) begin
      dst <= D_IDLE; insn_tready <= 1'b0; g2s_tready <= 1'b0; f0_wp <= 0; f1_wp <= 0; f0_rp <= 0; f1_rp <= 0;
      disp0 <= 0; disp1 <= 0; done0 <= 0; done1 <= 0; excl <= 1'b0; tq_wp <= 0;
    end else begin
      insn_tready <= 1'b0; g2s_tready <= 1'b0;
      if (l0_done) done0 <= done0 + 1'b1;
      if (l1_done) done1 <= done1 + 1'b1;
      if (l0_rdy) f0_rp <= f0_rp + 1'b1;
      if (l1_rdy) f1_rp <= f1_rp + 1'b1;
      if (excl && done0 == excl_n) excl <= 1'b0;
      case (dst)
        D_IDLE: if (insn_tvalid && !insn_tready) begin ins <= insn_tdata; insn_tready <= 1'b1; dst <= D_POP; end
        D_POP: if (!ins[3]) dst <= D_RT;
               else if (g2s_tvalid && !g2s_tready) begin g2s_tready <= 1'b1; dst <= D_RT; end
        D_RT: if (go0 || go1) begin
          if (go0) begin f0[f0_wp[3:0]] <= ins_l; f0_wp <= f0_wp + 1'b1; disp0 <= n0; end
          if (go1) begin f1[f1_wp[3:0]] <= ins_l; f1_wp <= f1_wp + 1'b1; disp1 <= n1; end
          if (go0 && !d_par) begin excl <= 1'b1; excl_n <= n0; end
          if (ins[5]) begin tq[tq_wp[3:0]] <= {n0, n1}; tq_wp <= tq_wp + 1'b1; end
          dst <= D_IDLE;
        end
        default: dst <= D_IDLE;
      endcase
    end
  end
  // ------------------------------------------------------------------------------------------------ tokens
  wire [31:0] tqh = tq[tq_rp[3:0]];
  wire [15:0] td0 = done0 - tqh[31:16], td1 = done1 - tqh[15:0];
  always @(posedge clk) begin
    if (!rstn) begin tq_rp <= 0; s2g_tvalid <= 1'b0; end
    else if (s2g_tvalid) begin
      if (s2g_tready) begin s2g_tvalid <= 1'b0; tq_rp <= tq_rp + 1'b1; end
    end else if (tq_cnt != 0 && !td0[15] && !td1[15]) s2g_tvalid <= 1'b1;
  end
  // ------------------------------------------------------------------------------------------------ lanes
  wire [2:0] s1; wire [1:0] b1; wire [3:0] c1; wire [2:0] p1; wire [15:0] st1; wire br1;
  store_dma #(.MAX_OUT(MAX_OUT), .RD_LAT(RD_LAT), .RES(RES), .POOL(POOL), .AXI_CACHE(AXI_CACHE), .AXI_PROT(AXI_PROT)) l0 (
    .clk(clk), .rstn(rstn),
    .insn_tdata(f0[f0_rp[3:0]]), .insn_tvalid(f0_cnt != 0), .insn_tready(l0_rdy),
    .g2s_tdata(8'd0), .g2s_tvalid(1'b0), .g2s_tready(), .s2g_tdata(), .s2g_tvalid(), .s2g_tready(1'b1),
    .out_base(out_base),
    .awaddr(awaddr), .awlen(awlen), .awvalid(awvalid), .awready(awready), .awsize(awsize), .awburst(awburst),
    .awcache(awcache), .awprot(awprot), .wdata(wdata), .wstrb(wstrb), .wlast(wlast), .wvalid(wvalid), .wready(wready),
    .bvalid(bvalid), .bready(bready), .araddr(araddr), .arlen(arlen), .arvalid(arvalid), .arready(arready),
    .rdata(rdata), .rvalid(rvalid), .rready(rready), .out_addr(out_addr), .out_en(out_en), .out_dout(out_dout),
    .insn_done(l0_done));
  store_dma #(.MAX_OUT(MAX_OUT), .RD_LAT(RD_LAT), .RES(RES), .POOL(0), .AXI_CACHE(AXI_CACHE), .AXI_PROT(AXI_PROT)) l1 (
    .clk(clk), .rstn(rstn),
    .insn_tdata(f1[f1_rp[3:0]]), .insn_tvalid(f1_cnt != 0), .insn_tready(l1_rdy),
    .g2s_tdata(8'd0), .g2s_tvalid(1'b0), .g2s_tready(), .s2g_tdata(), .s2g_tvalid(), .s2g_tready(1'b1),
    .out_base(out_base),
    .awaddr(awaddr1), .awlen(awlen1), .awvalid(awvalid1), .awready(awready1), .awsize(s1), .awburst(b1),
    .awcache(c1), .awprot(p1), .wdata(wdata1), .wstrb(st1), .wlast(wlast1), .wvalid(wvalid1), .wready(wready1),
    .bvalid(bvalid1), .bready(br1), .araddr(araddr1), .arlen(arlen1), .arvalid(arvalid1), .arready(arready1),
    .rdata(rdata1), .rvalid(rvalid1), .rready(rready1), .out_addr(out_addr1), .out_en(out_en1), .out_dout(out_dout1),
    .insn_done(l1_done));
endmodule
