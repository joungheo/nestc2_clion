// #### JO added (2026-12-16, docs/resnet50_optimization.md §5.33, Makefile STALT=1, "_st03"): the RTL store writing through two
// HP ports that it shares with the load (HP0 and HP3), its bursts alternating between them, instead of a port of its own (HP1,
// STHP1). store_dma (one lane: one out entry a cycle) with bursts of at most MAXB beats; this wrapper sends burst k to port
// k % 2:
//   AW / AR: to the port of the toggle (one toggle per channel), the port noted in a FIFO (wsel / rsel)
//   W: the core's beats into the FIFO of the burst's port (wsel's head, popped at wlast); each port sends from its FIFO, so
//      the core goes on with the next burst (the other port) while a port still drains: the core's rate is one beat per clk
//      cycle, a port's that of its HP clock
//   B: each port's responses counted; the core gets one per burst in burst order (it counts them for the tokens)
//   R (RES): each port's beats into its FIFO; the core gets them in AR order (rsel's head, popped at rlast) through a
//      small output FIFO
// On each port the W bursts are in the order of its AWs, and the R bursts in the order of its ARs (no IDs needed).
`timescale 1ns / 1ps
module sda_fifo #(parameter integer W = 129, parameter integer LG = 6) (
  input wire clk, input wire rstn,
  input wire [W-1:0] din, input wire push, output wire ready,
  output reg [W-1:0] dout, output reg valid, input wire pop
);
  (* ram_style = "distributed" *) reg [W-1:0] mem [0:(1<<LG)-1];
  reg [LG:0] wp, rp;
  reg rdy;                                   // registered: room for one more after this cycle's push
  wire [LG:0] cnt = wp - rp;
  wire empty = (wp == rp);
  wire load = !empty && (!valid || pop);
  assign ready = rdy;
  always @(posedge clk) begin
    if (push && rdy) mem[wp[LG-1:0]] <= din;
    if (load) dout <= mem[rp[LG-1:0]];
    if (!rstn) begin wp <= 0; rp <= 0; valid <= 1'b0; rdy <= 1'b0; end
    else begin
      if (push && rdy) wp <= wp + 1'b1;
      if (load) begin rp <= rp + 1'b1; valid <= 1'b1; end
      else if (pop) valid <= 1'b0;
      rdy <= (cnt + ((push && rdy) ? 1 : 0) - (load ? 1 : 0)) < ((1 << LG) - 1);
    end
  end
endmodule

// #### JO changed (2026-12-16): the alternating logic is its own module (store_dma_altx) beside store_dma, so the block-design
// wrapper keeps store_dma as its instance "core" as store_dma_bd does: the store's cells then have the names they have in the
// one-port builds, and an incremental place and route from such a build reuses their sites (with store_dma inside this wrapper
// all the store's cells were new: placed in what room was left, net delays of 2 ns, -0.3 ns at 403 MHz)
module store_dma_altx #(
  parameter integer RES = 0
) (
  input  wire          clk,
  input  wire          rstn,
  // the core's AXI side
  input  wire [31:0]   c_awaddr, c_araddr,
  input  wire [7:0]    c_awlen, c_arlen,
  input  wire          c_awvalid, c_arvalid,
  output wire          c_awready, c_arready,
  input  wire [127:0]  c_wdata,
  input  wire          c_wlast, c_wvalid,
  output wire          c_wready,
  output reg           c_bvalid,
  output wire [127:0]  c_rdata,
  output wire          c_rvalid,
  input  wire          c_rready,
  // port 0 and port 1
  output wire [31:0]   awaddr0, awaddr1,
  output wire [7:0]    awlen0, awlen1,
  output wire          awvalid0, awvalid1,
  input  wire          awready0, awready1,
  output wire [127:0]  wdata0, wdata1,
  output wire          wlast0, wlast1,
  output wire          wvalid0, wvalid1,
  input  wire          wready0, wready1,
  input  wire          bvalid0, bvalid1,
  output wire [31:0]   araddr0, araddr1,
  output wire [7:0]    arlen0, arlen1,
  output wire          arvalid0, arvalid1,
  input  wire          arready0, arready1,
  input  wire [127:0]  rdata0, rdata1,
  input  wire          rlast0, rlast1,
  input  wire          rvalid0, rvalid1,
  output wire          rready0, rready1
);
  // ---------------------------------------------------------------- AW: toggle, the port into wsel
  reg aw_sel;
  reg [63:0] bsel; reg [6:0] bs_wp, bs_rp;          // bursts between AW and the response given (<= MAX_OUT + its registers)
  wire [6:0] bs_cnt = bs_wp - bs_rp;
  reg [31:0] wsel; reg [5:0] ws_wp, ws_rp;          // 32 bursts (<= MAX_OUT + 15 descriptors are between AW and wlast)
  wire [5:0] ws_cnt = ws_wp - ws_rp;
  wire ws_room = ws_cnt < 6'd32 && bs_cnt < 7'd64;
  assign awaddr0 = c_awaddr; assign awaddr1 = c_awaddr; assign awlen0 = c_awlen; assign awlen1 = c_awlen;
  assign awvalid0 = c_awvalid && ws_room && !aw_sel;
  assign awvalid1 = c_awvalid && ws_room && aw_sel;
  assign c_awready = ws_room && (aw_sel ? awready1 : awready0);
  // ---------------------------------------------------------------- W
  wire w_sel = wsel[ws_rp[4:0]];
  wire [1:0] wf_ready, wf_valid; wire [128:0] wf_out [0:1];
  wire w_go = c_wvalid && ws_cnt != 0 && wf_ready[w_sel];
  assign c_wready = ws_cnt != 0 && wf_ready[w_sel];
  sda_fifo #(.W(129), .LG(6)) wf0 (.clk(clk), .rstn(rstn), .din({c_wlast, c_wdata}), .push(w_go && !w_sel), .ready(wf_ready[0]),
                                   .dout(wf_out[0]), .valid(wf_valid[0]), .pop(wvalid0 && wready0));
  sda_fifo #(.W(129), .LG(6)) wf1 (.clk(clk), .rstn(rstn), .din({c_wlast, c_wdata}), .push(w_go && w_sel), .ready(wf_ready[1]),
                                   .dout(wf_out[1]), .valid(wf_valid[1]), .pop(wvalid1 && wready1));
  assign wvalid0 = wf_valid[0]; assign wdata0 = wf_out[0][127:0]; assign wlast0 = wf_out[0][128];
  assign wvalid1 = wf_valid[1]; assign wdata1 = wf_out[1][127:0]; assign wlast1 = wf_out[1][128];
  // ---------------------------------------------------------------- B
  // The core's token for an instruction goes when as many responses as its bursts are counted, so the responses are given
  // to it in burst order: burst k's when its port (bsel's head) has an uncounted response
  reg [6:0] b_pend0, b_pend1;
  wire b_head = bsel[bs_rp[5:0]];
  wire b_give = bs_cnt != 0 && (b_head ? b_pend1 != 0 : b_pend0 != 0);
  always @(posedge clk) begin
    if (!rstn) begin aw_sel <= 1'b0; ws_wp <= 0; ws_rp <= 0; bs_wp <= 0; bs_rp <= 0; b_pend0 <= 0; b_pend1 <= 0; c_bvalid <= 1'b0; end
    else begin
      if (c_awvalid && c_awready) begin
        wsel[ws_wp[4:0]] <= aw_sel; ws_wp <= ws_wp + 1'b1; aw_sel <= !aw_sel;
        bsel[bs_wp[5:0]] <= aw_sel; bs_wp <= bs_wp + 1'b1;
      end
      if (w_go && c_wlast) ws_rp <= ws_rp + 1'b1;
      c_bvalid <= b_give;
      if (b_give) bs_rp <= bs_rp + 1'b1;
      b_pend0 <= b_pend0 + (bvalid0 ? 7'd1 : 7'd0) - ((b_give && !b_head) ? 7'd1 : 7'd0);
      b_pend1 <= b_pend1 + (bvalid1 ? 7'd1 : 7'd0) - ((b_give && b_head) ? 7'd1 : 7'd0);
    end
  end
  // ---------------------------------------------------------------- AR / R (RES)
  generate if (RES != 0) begin : g_r
    reg ar_sel;
    reg [31:0] rsel; reg [5:0] rs_wp, rs_rp;
    wire [5:0] rs_cnt = rs_wp - rs_rp;
    wire rs_room = rs_cnt < 6'd32;
    assign araddr0 = c_araddr; assign araddr1 = c_araddr; assign arlen0 = c_arlen; assign arlen1 = c_arlen;
    assign arvalid0 = c_arvalid && rs_room && !ar_sel;
    assign arvalid1 = c_arvalid && rs_room && ar_sel;
    assign c_arready = rs_room && (ar_sel ? arready1 : arready0);
    wire r_sel = rsel[rs_rp[4:0]];
    wire [1:0] rf_valid; wire [128:0] rf_out [0:1];
    wire mo_ready;
    wire r_go = rs_cnt != 0 && rf_valid[r_sel] && mo_ready;
    sda_fifo #(.W(129), .LG(6)) rf0 (.clk(clk), .rstn(rstn), .din({rlast0, rdata0}), .push(rvalid0), .ready(rready0),
                                     .dout(rf_out[0]), .valid(rf_valid[0]), .pop(r_go && !r_sel));
    sda_fifo #(.W(129), .LG(6)) rf1 (.clk(clk), .rstn(rstn), .din({rlast1, rdata1}), .push(rvalid1), .ready(rready1),
                                     .dout(rf_out[1]), .valid(rf_valid[1]), .pop(r_go && r_sel));
    wire [128:0] r_mux = r_sel ? rf_out[1] : rf_out[0];
    sda_fifo #(.W(128), .LG(2)) mo (.clk(clk), .rstn(rstn), .din(r_mux[127:0]), .push(r_go), .ready(mo_ready),
                                    .dout(c_rdata), .valid(c_rvalid), .pop(c_rvalid && c_rready));
    always @(posedge clk) begin
      if (!rstn) begin ar_sel <= 1'b0; rs_wp <= 0; rs_rp <= 0; end
      else begin
        if (c_arvalid && c_arready) begin rsel[rs_wp[4:0]] <= ar_sel; rs_wp <= rs_wp + 1'b1; ar_sel <= !ar_sel; end
        if (r_go && r_mux[128]) rs_rp <= rs_rp + 1'b1;
      end
    end
  end else begin : g_nr
    assign araddr0 = 32'd0; assign araddr1 = 32'd0; assign arlen0 = 8'd0; assign arlen1 = 8'd0;
    assign arvalid0 = 1'b0; assign arvalid1 = 1'b0; assign c_arready = 1'b0; assign rready0 = 1'b0; assign rready1 = 1'b0;
    assign c_rdata = 128'd0; assign c_rvalid = 1'b0;
  end endgenerate
endmodule

// store_dma + store_dma_altx (the testbench's unit; the block-design wrapper instantiates the two itself)
module store_dma_alt #(
  parameter integer MAX_OUT = 16,
  parameter integer RD_LAT = 1,
  parameter integer RES = 0,
  parameter integer POOL = 0,
  parameter integer MAXB = 32,           // beats per burst (the port FIFOs hold 64)
  parameter [3:0] AXI_CACHE = 4'b0011,
  parameter [2:0] AXI_PROT = 3'b000
) (
  input  wire          clk,
  input  wire          rstn,
  input  wire [255:0]  insn_tdata,
  input  wire          insn_tvalid,
  output wire          insn_tready,
  input  wire [7:0]    g2s_tdata,
  input  wire          g2s_tvalid,
  output wire          g2s_tready,
  output wire [7:0]    s2g_tdata,
  output wire          s2g_tvalid,
  input  wire          s2g_tready,
  input  wire [31:0]   out_base,
  // port 0 and port 1: AXI4 write and read (128 bits)
  output wire [31:0]   awaddr0, awaddr1,
  output wire [7:0]    awlen0, awlen1,
  output wire          awvalid0, awvalid1,
  input  wire          awready0, awready1,
  output wire [127:0]  wdata0, wdata1,
  output wire          wlast0, wlast1,
  output wire          wvalid0, wvalid1,
  input  wire          wready0, wready1,
  input  wire          bvalid0, bvalid1,
  output wire [31:0]   araddr0, araddr1,
  output wire [7:0]    arlen0, arlen1,
  output wire          arvalid0, arvalid1,
  input  wire          arready0, arready1,
  input  wire [127:0]  rdata0, rdata1,
  input  wire          rlast0, rlast1,
  input  wire          rvalid0, rvalid1,
  output wire          rready0, rready1,
  // out_mem read port
  output wire [15:0]   out_addr,
  output wire          out_en,
  input  wire [127:0]  out_dout
);
  wire [31:0] c_awaddr, c_araddr; wire [7:0] c_awlen, c_arlen; wire c_awvalid, c_arvalid;
  wire [127:0] c_wdata; wire c_wlast, c_wvalid;
  wire c_awready, c_wready, c_arready, c_rready;
  wire c_bvalid;
  wire [127:0] c_rdata; wire c_rvalid;

  store_dma #(.MAX_OUT(MAX_OUT), .RD_LAT(RD_LAT), .RES(RES), .POOL(POOL), .MAXB(MAXB), .AXI_CACHE(AXI_CACHE), .AXI_PROT(AXI_PROT)) core (
    .clk(clk), .rstn(rstn), .insn_tdata(insn_tdata), .insn_tvalid(insn_tvalid), .insn_tready(insn_tready),
    .g2s_tdata(g2s_tdata), .g2s_tvalid(g2s_tvalid), .g2s_tready(g2s_tready),
    .s2g_tdata(s2g_tdata), .s2g_tvalid(s2g_tvalid), .s2g_tready(s2g_tready), .out_base(out_base),
    .awaddr(c_awaddr), .awlen(c_awlen), .awvalid(c_awvalid), .awready(c_awready), .awsize(), .awburst(), .awcache(), .awprot(),
    .wdata(c_wdata), .wstrb(), .wlast(c_wlast), .wvalid(c_wvalid), .wready(c_wready), .bvalid(c_bvalid), .bready(),
    .araddr(c_araddr), .arlen(c_arlen), .arvalid(c_arvalid), .arready(c_arready), .rdata(c_rdata), .rvalid(c_rvalid),
    .rready(c_rready), .out_addr(out_addr), .out_en(out_en), .out_dout(out_dout), .insn_done());

  store_dma_altx #(.RES(RES)) alt (
    .clk(clk), .rstn(rstn),
    .c_awaddr(c_awaddr), .c_araddr(c_araddr), .c_awlen(c_awlen), .c_arlen(c_arlen), .c_awvalid(c_awvalid), .c_arvalid(c_arvalid),
    .c_awready(c_awready), .c_arready(c_arready), .c_wdata(c_wdata), .c_wlast(c_wlast), .c_wvalid(c_wvalid), .c_wready(c_wready),
    .c_bvalid(c_bvalid), .c_rdata(c_rdata), .c_rvalid(c_rvalid), .c_rready(c_rready),
    .awaddr0(awaddr0), .awaddr1(awaddr1), .awlen0(awlen0), .awlen1(awlen1), .awvalid0(awvalid0), .awvalid1(awvalid1),
    .awready0(awready0), .awready1(awready1), .wdata0(wdata0), .wdata1(wdata1), .wlast0(wlast0), .wlast1(wlast1),
    .wvalid0(wvalid0), .wvalid1(wvalid1), .wready0(wready0), .wready1(wready1), .bvalid0(bvalid0), .bvalid1(bvalid1),
    .araddr0(araddr0), .araddr1(araddr1), .arlen0(arlen0), .arlen1(arlen1), .arvalid0(arvalid0), .arvalid1(arvalid1),
    .arready0(arready0), .arready1(arready1), .rdata0(rdata0), .rdata1(rdata1), .rlast0(rlast0), .rlast1(rlast1),
    .rvalid0(rvalid0), .rvalid1(rvalid1), .rready0(rready0), .rready1(rready1));
endmodule
