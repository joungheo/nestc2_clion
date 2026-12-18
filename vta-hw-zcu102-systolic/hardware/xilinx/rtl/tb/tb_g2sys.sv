// #### JO added (2026-12-03, docs/evta_gemm_2clk.md §6): the HLS compute RTL (the exported compute.v of a GEMM=2clk IP) with
// gemm_2clk_bd, BRAM models and AXI read models, running a program of sim/g2sys_gen.cc; acc / out and the token counts are compared
// with the C model's at the end. clk_f = 2 x clk_s (clk_s 4 ns). run_g2sys.sh builds it.  plusargs: dir=<generator output>
// #### JO added (2026-12-05, docs/evta_gemm_2clk.md §10): ASYNC = 1 (xelab -generic_top): gemm_2clk_bd with gemm_2clka and the HLS
// compute of a GEMM=2clka IP (acc latency LH); clocks from plusargs tf / ts / ph (ns; default 1.798 / 2.5 / 0.37)
// #### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9): K2 = 1 (ASYNC): inp inside gemm_2clk_bd, filled from inp.hex (upper halves 0;
// the generator's uops have kp = 0); O2 = 1 (with K2): acc / out inside in two halves (zeroed, gathered into acc.m / out.m before the
// compare), and out read once more through the store port st_out (latency 2) against out_exp
`timescale 1ns / 1ps

// byte-addressed BRAM, two ports, read latency 1 or 2 (output register moves only while EN, as blk_mem_gen)
module g2_bram #(parameter W = 128, parameter LD = 12, parameter LA = 2, parameter LB = 2) (
  input wire clka, input wire ena, input wire [W/8-1:0] wea, input wire [31:0] addra, input wire [W-1:0] dina, output reg [W-1:0] douta,
  input wire clkb, input wire enb, input wire [W/8-1:0] web, input wire [31:0] addrb, input wire [W-1:0] dinb, output reg [W-1:0] doutb
);
  localparam SH = $clog2(W / 8);
  reg [W-1:0] m [0:(1<<LD)-1];
  reg [W-1:0] ra, rb;
  integer i;
  wire [LD-1:0] ia = addra[SH +: LD], ib = addrb[SH +: LD];
  always @(posedge clka) if (ena) begin
    if (LA == 2) begin ra <= m[ia]; douta <= ra; end else douta <= m[ia];
    for (i = 0; i < W / 8; i = i + 1) if (wea[i]) m[ia][8*i +: 8] <= dina[8*i +: 8];
  end
  always @(posedge clkb) if (enb) begin
    if (LB == 2) begin rb <= m[ib]; doutb <= rb; end else doutb <= m[ib];
    for (i = 0; i < W / 8; i = i + 1) if (web[i]) m[ib][8*i +: 8] <= dinb[8*i +: 8];
  end
endmodule

// AXI read slave over a word array (one burst at a time), writes accepted and dropped
module g2_axi_rd #(parameter W = 64, parameter LN = 1024, parameter [31:0] BASE = 0) (
  input wire clk, input wire rstn,
  input wire arvalid, output reg arready, input wire [31:0] araddr, input wire [7:0] arlen,
  output reg rvalid, input wire rready, output reg [W-1:0] rdata, output reg rlast,
  input wire awvalid, output wire awready, input wire wvalid, output wire wready, output wire bvalid
);
  reg [W-1:0] m [0:LN-1];
  reg [31:0] a; reg [7:0] n; reg busy;
  assign awready = 1'b1; assign wready = 1'b1; assign bvalid = 1'b0;
  always @(posedge clk) begin
    if (!rstn) begin arready <= 1'b0; rvalid <= 1'b0; busy <= 1'b0; rlast <= 1'b0; end
    else if (!busy) begin
      arready <= 1'b1; rvalid <= 1'b0;
      if (arvalid && arready) begin busy <= 1'b1; arready <= 1'b0; a <= (araddr - BASE) / (W / 8); n <= arlen; end
    end else begin
      if (!rvalid || rready) begin
        if (rvalid && rlast) begin busy <= 1'b0; rvalid <= 1'b0; rlast <= 1'b0; end
        else begin rvalid <= 1'b1; rdata <= m[a]; rlast <= n == 0; a <= a + 1; n <= n - 1; end
      end
    end
  end
endmodule

module tb_g2sys;
  parameter ASYNC = 0, LH = 9, BN = 0;   // BN: gemm_2clka narrow acc B (2026-12-07)
  parameter K2 = 0, O2 = 0, PK = 0;      // #### JO added (2026-12-07; PK: 2b)
  parameter OPG = 0;                     // #### JO added (2026-12-12): two out pages (O2): out_exp has 8192 entries, st_out reads both
  parameter BF = 0;                      // #### JO added (2026-12-12): bias fold (O2): the instruction word is 168 bits (UB)
  localparam UB = BF ? 168 : 160;
  localparam NO = OPG ? 8192 : 4096, NH = OPG ? 4096 : 2048;
  localparam NWG = 16;
  reg clk_f = 0, clk_s = 0;
  real tf = 1.798, ts = 2.5, ph = 0.37;
  generate if (ASYNC) begin : ck_a
    initial begin
      if ($value$plusargs("tf=%f", tf)) ; if ($value$plusargs("ts=%f", ts)) ; if ($value$plusargs("ph=%f", ph)) ;
      fork
        forever begin #(tf / 2) clk_f = !clk_f; end
        begin #(ph) forever begin #(ts / 2) clk_s = !clk_s; end end
      join
    end
  end else begin : ck_s
    always #1 clk_f = !clk_f;
    initial begin #1 clk_s = 1; forever #2 clk_s = !clk_s; end
  end endgenerate
  reg rstn = 0;
  string dir;

  // ---------------- compute (HLS) ----------------
  wire        u_arvalid, u_arready, u_rvalid, u_rready, u_rlast; wire [31:0] u_araddr; wire [7:0] u_arlen; wire [63:0] u_rdata;
  wire        u_awvalid, u_awready, u_wvalid, u_wready, u_bvalid;
  wire        d_arvalid, d_arready, d_rvalid, d_rready, d_rlast; wire [31:0] d_araddr; wire [7:0] d_arlen; wire [127:0] d_rdata;
  wire        d_awvalid, d_awready, d_wvalid, d_wready, d_bvalid;
  reg  [255:0] q_data; reg q_valid = 0; wire q_ready;
  wire [7:0]  c_g2l_d, c_g2s_d; wire c_g2l_v, c_g2l_r, c_g2s_v, c_g2s_r;
  wire [31:0] c_acc_a_addr, c_acc_b_addr, c_out_addr, c_uop_addr;
  wire        c_acc_a_en, c_acc_b_en, c_out_en, c_uop_en;
  wire [63:0] c_acc_a_we, c_acc_b_we; wire [15:0] c_out_we; wire [7:0] c_uop_we;
  wire [511:0] c_acc_a_din, c_acc_b_din, c_acc_a_dout, c_acc_b_dout; wire [127:0] c_out_din, c_out_dout; wire [63:0] c_uop_din;
  wire [UB-1:0] c_uop_d; wire c_uop_v, c_uop_r; wire [7:0] c_done_d; wire c_done_v, c_done_r;
  reg  [5:0]  s_awaddr = 0, s_araddr = 0; reg s_awvalid = 0, s_wvalid = 0, s_arvalid = 0; reg [31:0] s_wdata = 0;
  wire        s_awready, s_wready, s_arready, s_rvalid, s_bvalid; wire [31:0] s_rdata;

  //#### JO added (2026-12-18, docs/evta_resource_shrink.md 10): `define RTLC (run_g2sys.sh RTLC=1): rtl/compute_rtl.v in place of the HLS compute
`ifdef RTLC
  reg tk_l = 0, tk_s = 0; reg [15:0] tk_r = 16'hace1;   // pop tokens offered now and then (generator POP=1)
  always @(posedge clk_s) begin tk_r <= {tk_r[14:0], tk_r[15] ^ tk_r[13] ^ tk_r[12] ^ tk_r[10]}; tk_l <= tk_r[3:0] == 0 || (tk_l && !c.l2g_tready); tk_s <= tk_r[8:5] == 0 || (tk_s && !c.s2g_tready); end
  assign u_awvalid = 1'b0; assign u_wvalid = 1'b0; assign d_awvalid = 1'b0; assign d_wvalid = 1'b0;
  compute_rtl #(.LH(LH), .SHARE(`RTLC_SHARE), .NOLEFT(0), .UB(UB)) c (
    .clk(clk_s), .rstn(rstn),
    .s_awaddr(s_awaddr), .s_awvalid(s_awvalid), .s_awready(s_awready), .s_wdata(s_wdata), .s_wvalid(s_wvalid), .s_wready(s_wready),
    .s_bvalid(s_bvalid), .s_bready(1'b1), .s_araddr(s_araddr), .s_arvalid(s_arvalid), .s_arready(s_arready),
    .s_rdata(s_rdata), .s_rvalid(s_rvalid), .s_rready(1'b1),
    .u_araddr(u_araddr), .u_arlen(u_arlen), .u_arvalid(u_arvalid), .u_arready(u_arready), .u_rdata(u_rdata), .u_rvalid(u_rvalid), .u_rready(u_rready),
    .d_araddr(d_araddr), .d_arlen(d_arlen), .d_arvalid(d_arvalid), .d_arready(d_arready), .d_rdata(d_rdata), .d_rvalid(d_rvalid), .d_rready(d_rready),
    .insn_tdata(q_data), .insn_tvalid(q_valid), .insn_tready(q_ready),
    .l2g_tvalid(tk_l), .l2g_tready(), .s2g_tvalid(tk_s), .s2g_tready(),
    .g2l_tvalid(c_g2l_v), .g2l_tready(c_g2l_r), .g2s_tvalid(c_g2s_v), .g2s_tready(c_g2s_r),
    .gemm_tdata(c_uop_d), .gemm_tvalid(c_uop_v), .gemm_tready(c_uop_r), .done_tvalid(c_done_v), .done_tready(c_done_r),
    .uop_en(c_uop_en), .uop_we(c_uop_we), .uop_addr(c_uop_addr), .uop_din(c_uop_din),
    .acc_a_en(c_acc_a_en), .acc_a_we(c_acc_a_we), .acc_a_addr(c_acc_a_addr), .acc_a_din(c_acc_a_din),
    .acc_b_en(c_acc_b_en), .acc_b_we(c_acc_b_we), .acc_b_addr(c_acc_b_addr), .acc_b_din(c_acc_b_din), .acc_b_dout(c_acc_b_dout),
    .out_en(c_out_en), .out_we(c_out_we), .out_addr(c_out_addr), .out_din(c_out_din));
  assign c_g2l_d = 8'd1; assign c_g2s_d = 8'd1;
`else
  compute c (
    .ap_clk(clk_s), .ap_rst_n(rstn),
    .m_axi_uop_port_AWVALID(u_awvalid), .m_axi_uop_port_AWREADY(u_awready), .m_axi_uop_port_AWADDR(), .m_axi_uop_port_AWID(),
    .m_axi_uop_port_AWLEN(), .m_axi_uop_port_AWSIZE(), .m_axi_uop_port_AWBURST(), .m_axi_uop_port_AWLOCK(), .m_axi_uop_port_AWCACHE(),
    .m_axi_uop_port_AWPROT(), .m_axi_uop_port_AWQOS(), .m_axi_uop_port_AWREGION(), .m_axi_uop_port_AWUSER(),
    .m_axi_uop_port_WVALID(u_wvalid), .m_axi_uop_port_WREADY(u_wready), .m_axi_uop_port_WDATA(), .m_axi_uop_port_WSTRB(),
    .m_axi_uop_port_WLAST(), .m_axi_uop_port_WID(), .m_axi_uop_port_WUSER(),
    .m_axi_uop_port_ARVALID(u_arvalid), .m_axi_uop_port_ARREADY(u_arready), .m_axi_uop_port_ARADDR(u_araddr), .m_axi_uop_port_ARID(),
    .m_axi_uop_port_ARLEN(u_arlen), .m_axi_uop_port_ARSIZE(), .m_axi_uop_port_ARBURST(), .m_axi_uop_port_ARLOCK(), .m_axi_uop_port_ARCACHE(),
    .m_axi_uop_port_ARPROT(), .m_axi_uop_port_ARQOS(), .m_axi_uop_port_ARREGION(), .m_axi_uop_port_ARUSER(),
    .m_axi_uop_port_RVALID(u_rvalid), .m_axi_uop_port_RREADY(u_rready), .m_axi_uop_port_RDATA(u_rdata), .m_axi_uop_port_RLAST(u_rlast),
    .m_axi_uop_port_RID(1'b0), .m_axi_uop_port_RUSER(1'b0), .m_axi_uop_port_RRESP(2'b00),
    .m_axi_uop_port_BVALID(u_bvalid), .m_axi_uop_port_BREADY(), .m_axi_uop_port_BRESP(2'b00), .m_axi_uop_port_BID(1'b0), .m_axi_uop_port_BUSER(1'b0),
    .m_axi_data_port_AWVALID(d_awvalid), .m_axi_data_port_AWREADY(d_awready), .m_axi_data_port_AWADDR(), .m_axi_data_port_AWID(),
    .m_axi_data_port_AWLEN(), .m_axi_data_port_AWSIZE(), .m_axi_data_port_AWBURST(), .m_axi_data_port_AWLOCK(), .m_axi_data_port_AWCACHE(),
    .m_axi_data_port_AWPROT(), .m_axi_data_port_AWQOS(), .m_axi_data_port_AWREGION(), .m_axi_data_port_AWUSER(),
    .m_axi_data_port_WVALID(d_wvalid), .m_axi_data_port_WREADY(d_wready), .m_axi_data_port_WDATA(), .m_axi_data_port_WSTRB(),
    .m_axi_data_port_WLAST(), .m_axi_data_port_WID(), .m_axi_data_port_WUSER(),
    .m_axi_data_port_ARVALID(d_arvalid), .m_axi_data_port_ARREADY(d_arready), .m_axi_data_port_ARADDR(d_araddr), .m_axi_data_port_ARID(),
    .m_axi_data_port_ARLEN(d_arlen), .m_axi_data_port_ARSIZE(), .m_axi_data_port_ARBURST(), .m_axi_data_port_ARLOCK(), .m_axi_data_port_ARCACHE(),
    .m_axi_data_port_ARPROT(), .m_axi_data_port_ARQOS(), .m_axi_data_port_ARREGION(), .m_axi_data_port_ARUSER(),
    .m_axi_data_port_RVALID(d_rvalid), .m_axi_data_port_RREADY(d_rready), .m_axi_data_port_RDATA(d_rdata), .m_axi_data_port_RLAST(d_rlast),
    .m_axi_data_port_RID(1'b0), .m_axi_data_port_RUSER(1'b0), .m_axi_data_port_RRESP(2'b00),
    .m_axi_data_port_BVALID(d_bvalid), .m_axi_data_port_BREADY(), .m_axi_data_port_BRESP(2'b00), .m_axi_data_port_BID(1'b0), .m_axi_data_port_BUSER(1'b0),
    .gemm_queue_V_V_TDATA(q_data), .gemm_queue_V_V_TVALID(q_valid), .gemm_queue_V_V_TREADY(q_ready),
    .l2g_dep_queue_V_TDATA(8'd1), .l2g_dep_queue_V_TVALID(1'b0), .l2g_dep_queue_V_TREADY(),
    .s2g_dep_queue_V_TDATA(8'd1), .s2g_dep_queue_V_TVALID(1'b0), .s2g_dep_queue_V_TREADY(),
    .g2l_dep_queue_V_TDATA(c_g2l_d), .g2l_dep_queue_V_TVALID(c_g2l_v), .g2l_dep_queue_V_TREADY(c_g2l_r),
    .g2s_dep_queue_V_TDATA(c_g2s_d), .g2s_dep_queue_V_TVALID(c_g2s_v), .g2s_dep_queue_V_TREADY(c_g2s_r),
    .inp_mem_V_Addr_A(), .inp_mem_V_EN_A(), .inp_mem_V_WEN_A(), .inp_mem_V_Din_A(), .inp_mem_V_Dout_A(128'd0), .inp_mem_V_Clk_A(), .inp_mem_V_Rst_A(),
`define WG(k) .wgt_mem_``k``_V_Addr_A(), .wgt_mem_``k``_V_EN_A(), .wgt_mem_``k``_V_WEN_A(), .wgt_mem_``k``_V_Din_A(), .wgt_mem_``k``_V_Dout_A(128'd0), .wgt_mem_``k``_V_Clk_A(), .wgt_mem_``k``_V_Rst_A(),
    `WG(0) `WG(1) `WG(2) `WG(3) `WG(4) `WG(5) `WG(6) `WG(7) `WG(8) `WG(9) `WG(10) `WG(11) `WG(12) `WG(13) `WG(14) `WG(15)
    .out_mem_V_Addr_A(c_out_addr), .out_mem_V_EN_A(c_out_en), .out_mem_V_WEN_A(c_out_we), .out_mem_V_Din_A(c_out_din), .out_mem_V_Dout_A(c_out_dout),
    .out_mem_V_Clk_A(), .out_mem_V_Rst_A(),
    .acc_mem_V_Addr_A(c_acc_a_addr), .acc_mem_V_EN_A(c_acc_a_en), .acc_mem_V_WEN_A(c_acc_a_we), .acc_mem_V_Din_A(c_acc_a_din),
    .acc_mem_V_Dout_A(c_acc_a_dout), .acc_mem_V_Clk_A(), .acc_mem_V_Rst_A(),
    .acc_mem_V_Addr_B(c_acc_b_addr), .acc_mem_V_EN_B(c_acc_b_en), .acc_mem_V_WEN_B(c_acc_b_we), .acc_mem_V_Din_B(c_acc_b_din),
    .acc_mem_V_Dout_B(c_acc_b_dout), .acc_mem_V_Clk_B(), .acc_mem_V_Rst_B(),
    .gemm_uop_V_V_TDATA(c_uop_d), .gemm_uop_V_V_TVALID(c_uop_v), .gemm_uop_V_V_TREADY(c_uop_r),
    .gemm_done_V_TDATA(c_done_d), .gemm_done_V_TVALID(c_done_v), .gemm_done_V_TREADY(c_done_r),
    .uop_ext_V_Addr_A(c_uop_addr), .uop_ext_V_EN_A(c_uop_en), .uop_ext_V_WEN_A(c_uop_we), .uop_ext_V_Din_A(c_uop_din),
    .uop_ext_V_Dout_A(64'd0), .uop_ext_V_Clk_A(), .uop_ext_V_Rst_A(),
    .s_axi_CONTROL_BUS_AWVALID(s_awvalid), .s_axi_CONTROL_BUS_AWREADY(s_awready), .s_axi_CONTROL_BUS_AWADDR(s_awaddr),
    .s_axi_CONTROL_BUS_WVALID(s_wvalid), .s_axi_CONTROL_BUS_WREADY(s_wready), .s_axi_CONTROL_BUS_WDATA(s_wdata), .s_axi_CONTROL_BUS_WSTRB(4'hf),
    .s_axi_CONTROL_BUS_ARVALID(s_arvalid), .s_axi_CONTROL_BUS_ARREADY(s_arready), .s_axi_CONTROL_BUS_ARADDR(s_araddr),
    .s_axi_CONTROL_BUS_RVALID(s_rvalid), .s_axi_CONTROL_BUS_RREADY(1'b1), .s_axi_CONTROL_BUS_RDATA(s_rdata), .s_axi_CONTROL_BUS_RRESP(),
    .s_axi_CONTROL_BUS_BVALID(s_bvalid), .s_axi_CONTROL_BUS_BREADY(1'b1), .s_axi_CONTROL_BUS_BRESP(), .interrupt());
`endif

  g2_axi_rd #(.W(64), .LN(1024), .BASE(32'h0)) um (
    .clk(clk_s), .rstn(rstn), .arvalid(u_arvalid), .arready(u_arready), .araddr(u_araddr), .arlen(u_arlen),
    .rvalid(u_rvalid), .rready(u_rready), .rdata(u_rdata), .rlast(u_rlast),
    .awvalid(u_awvalid), .awready(u_awready), .wvalid(u_wvalid), .wready(u_wready), .bvalid(u_bvalid));
  g2_axi_rd #(.W(128), .LN(1024), .BASE(32'h100000)) dm (
    .clk(clk_s), .rstn(rstn), .arvalid(d_arvalid), .arready(d_arready), .araddr(d_araddr), .arlen(d_arlen),
    .rvalid(d_rvalid), .rready(d_rready), .rdata(d_rdata), .rlast(d_rlast),
    .awvalid(d_awvalid), .awready(d_awready), .wvalid(d_wvalid), .wready(d_wready), .bvalid(d_bvalid));

  // ---------------- gemm_2clk_bd and the BRAMs ----------------
  wire [7:0] m_g2l_d, m_g2s_d; wire m_g2l_v, m_g2s_v;
  wire [31:0] aa_addr, ab_addr, o_addr, i_addr; wire aa_en, ab_en, o_en, i_en; wire [63:0] aa_we, ab_we; wire [15:0] o_we, i_we;
  wire [511:0] aa_din, ab_din, aa_dout, ab_dout; wire [127:0] o_din, i_din, i_dout;
  wire [31:0] w_addr [0:NWG-1]; wire w_en [0:NWG-1]; wire [127:0] w_dout [0:NWG-1];
  reg [31:0] so_addr = 0; reg so_en = 0; wire [127:0] so_dout;   // #### JO added (2026-12-07, O2): the store's read port
  reg [31:0] so1_addr = 0; reg so1_en = 0; wire [127:0] so1_dout; integer e0, e1, pe0, pe1;   // #### JO added (2026-12-15): the store's lane 1 port (half 1)
  gemm_2clk_bd #(.DW(12), .SW(12), .WW(11), .UB(UB), .DWU(1), .ASYNC(ASYNC), .LH(LH), .BN(BN), .K2(K2), .O2(O2), .PK(PK), .OPG(OPG), .BF(BF)) g (
    .clk(clk_s), .clk_f(clk_f), .rstn(rstn),
    .s_uop_tdata(c_uop_d), .s_uop_tvalid(c_uop_v), .s_uop_tready(c_uop_r),
    .m_done_tdata(c_done_d), .m_done_tvalid(c_done_v), .m_done_tready(c_done_r),
    .s_g2l_tdata(c_g2l_d), .s_g2l_tvalid(c_g2l_v), .s_g2l_tready(c_g2l_r), .m_g2l_tdata(m_g2l_d), .m_g2l_tvalid(m_g2l_v), .m_g2l_tready(1'b1),
    .s_g2s_tdata(c_g2s_d), .s_g2s_tvalid(c_g2s_v), .s_g2s_tready(c_g2s_r), .m_g2s_tdata(m_g2s_d), .m_g2s_tvalid(m_g2s_v), .m_g2s_tready(1'b1),
    .hls_acc_a_addr(c_acc_a_addr), .hls_acc_a_clk(clk_s), .hls_acc_a_din(c_acc_a_din), .hls_acc_a_dout(c_acc_a_dout), .hls_acc_a_en(c_acc_a_en),
    .hls_acc_a_we(c_acc_a_we), .hls_acc_a_rst(1'b0),
    .hls_acc_b_addr(c_acc_b_addr), .hls_acc_b_clk(clk_s), .hls_acc_b_din(c_acc_b_din), .hls_acc_b_dout(c_acc_b_dout), .hls_acc_b_en(c_acc_b_en),
    .hls_acc_b_we(c_acc_b_we), .hls_acc_b_rst(1'b0),
    .hls_out_addr(c_out_addr), .hls_out_clk(clk_s), .hls_out_din(c_out_din), .hls_out_dout(c_out_dout), .hls_out_en(c_out_en),
    .hls_out_we(c_out_we), .hls_out_rst(1'b0),
    .hls_uop_addr(c_uop_addr), .hls_uop_clk(clk_s), .hls_uop_din(c_uop_din), .hls_uop_dout(), .hls_uop_en(c_uop_en),
    .hls_uop_we(c_uop_we), .hls_uop_rst(1'b0),
    .mem_acc_a_addr(aa_addr), .mem_acc_a_clk(), .mem_acc_a_din(aa_din), .mem_acc_a_dout(aa_dout), .mem_acc_a_en(aa_en), .mem_acc_a_we(aa_we), .mem_acc_a_rst(),
    .mem_acc_b_addr(ab_addr), .mem_acc_b_clk(), .mem_acc_b_din(ab_din), .mem_acc_b_dout(ab_dout), .mem_acc_b_en(ab_en), .mem_acc_b_we(ab_we), .mem_acc_b_rst(),
    .mem_out_addr(o_addr), .mem_out_clk(), .mem_out_din(o_din), .mem_out_dout(128'd0), .mem_out_en(o_en), .mem_out_we(o_we), .mem_out_rst(),
    .mem_inp_addr(i_addr), .mem_inp_clk(), .mem_inp_din(), .mem_inp_dout(i_dout), .mem_inp_en(i_en), .mem_inp_we(), .mem_inp_rst(),
    .ld_inp_addr(32'd0), .ld_inp_clk(clk_s), .ld_inp_din(128'd0), .ld_inp_dout(), .ld_inp_en(1'b0), .ld_inp_we(16'd0), .ld_inp_rst(1'b0),
    .st_out_addr(so_addr), .st_out_clk(clk_s), .st_out_din(128'd0), .st_out_dout(so_dout), .st_out_en(so_en), .st_out_we(16'd0), .st_out_rst(1'b0),
    .st_out1_addr(so1_addr), .st_out1_clk(clk_s), .st_out1_din(128'd0), .st_out1_dout(so1_dout), .st_out1_en(so1_en), .st_out1_we(16'd0), .st_out1_rst(1'b0),
`define MW(k) .mem_wgt``k``_addr(w_addr[k]), .mem_wgt``k``_clk(), .mem_wgt``k``_din(), .mem_wgt``k``_dout(w_dout[k]), .mem_wgt``k``_en(w_en[k]), .mem_wgt``k``_we(), .mem_wgt``k``_rst()
    `MW(0), `MW(1), `MW(2), `MW(3), `MW(4), `MW(5), `MW(6), `MW(7), `MW(8), `MW(9), `MW(10), `MW(11), `MW(12), `MW(13), `MW(14), `MW(15));

  g2_bram #(.W(512), .LD(12), .LA(2), .LB(2)) acc (.clka(clk_f), .ena(aa_en), .wea(aa_we), .addra(aa_addr), .dina(aa_din), .douta(aa_dout),
    .clkb(clk_f), .enb(ab_en), .web(ab_we), .addrb(ab_addr), .dinb(ab_din), .doutb(ab_dout));
  g2_bram #(.W(128), .LD(12), .LA(1), .LB(1)) out (.clka(clk_f), .ena(o_en), .wea(o_we), .addra(o_addr), .dina(o_din), .douta(),
    .clkb(clk_s), .enb(1'b0), .web(16'd0), .addrb(32'd0), .dinb(128'd0), .doutb());
  g2_bram #(.W(128), .LD(12), .LA(2), .LB(2)) inp (.clka(clk_s), .ena(1'b0), .wea(16'd0), .addra(32'd0), .dina(128'd0), .douta(),
    .clkb(clk_f), .enb(i_en), .web(16'd0), .addrb(i_addr), .dinb(128'd0), .doutb(i_dout));
  genvar j;
  generate for (j = 0; j < NWG; j = j + 1) begin : wg
    g2_bram #(.W(128), .LD(11), .LA(2), .LB(2)) m (.clka(clk_s), .ena(1'b0), .wea(16'd0), .addra(32'd0), .dina(128'd0), .douta(),
      .clkb(clk_f), .enb(w_en[j]), .web(16'd0), .addrb(w_addr[j]), .dinb(128'd0), .doutb(w_dout[j]));
  end endgenerate

  //#### JO added (2026-12-07): K2 / O2 memories inside gemm_2clk_bd
  event snap;
  integer kk;
  generate
    if (ASYNC && K2) begin : gi_k2
      initial begin
        #1;
        for (kk = 0; kk < 4096; kk = kk + 1) begin g.ga.gk2.im0[kk] = inp.m[kk]; g.ga.gk2.im1[kk] = 0; end
      end
    end
    if (ASYNC && K2 && O2) begin : gi_o2
      initial begin
        for (kk = 0; kk < 2048; kk = kk + 1) begin g.ga.go2.am0[kk] = 0; g.ga.go2.am1[kk] = 0; end
        for (kk = 0; kk < NH; kk = kk + 1) begin g.ga.go2.om0[kk] = 0; g.ga.go2.om1[kk] = 0; end   //#### JO: NH (2026-12-12, OPG)
      end
      always @(snap)
        for (kk = 0; kk < 4096; kk = kk + 1) begin
          acc.m[kk] = kk[11] ? g.ga.go2.am1[kk % 2048] : g.ga.go2.am0[kk % 2048];
          out.m[kk] = kk[11] ? g.ga.go2.om1[kk % 2048] : g.ga.go2.om0[kk % 2048];
        end
    end
  endgenerate

  // ---------------- program ----------------
  reg [255:0] prog [0:4095];
  reg [511:0] acc_exp [0:4095];
  reg [127:0] out_exp [0:NO-1];   //#### JO: NO (2026-12-12, OPG)
  integer ea = 0, eo = 0, es = 0;   //#### JO added (2026-12-07): errors per kind
  integer np, ntl, nts, fd, k, errs = 0, sent = 0, dl = 0, ds = 0, idle;
  always @(posedge clk_s) begin if (m_g2l_v) dl = dl + 1; if (m_g2s_v) ds = ds + 1; end
  //#### JO added (2026-12-04): uop_ext writes while gemm_2clk has work (uop LOADs that did not wait, vta.cc sa_ulo / sa_uhi) and
  //#### the clk_s cycles until gemm_2clk was last busy
  integer uw_busy = 0, cyc = 0, last_busy = 0;
  wire gbusy;
  wire [1:0] gerr;
  generate if (ASYNC) begin : gb_a
    assign gbusy = g.ga.g.sel || g.ga.g.busy_r || g.ga.g.ibv || g.ga.g.q_rv;
    assign gerr = g.ga.g.err;
  end else begin : gb_s
    assign gbusy = g.gs.g.sel || g.gs.g.busy_r || g.gs.g.ibv;
    assign gerr = 2'b00;
  end endgenerate
  always @(posedge clk_s) begin
    cyc = cyc + 1;
    if (gbusy) begin last_busy = cyc; if (c_uop_en && c_uop_we != 0) uw_busy = uw_busy + 1; end
  end

  task automatic lite_wr(input [5:0] a, input [31:0] d);
    s_awaddr <= a; s_awvalid <= 1; s_wdata <= d; s_wvalid <= 1;
    @(posedge clk_s); while (!(s_awready)) @(posedge clk_s); s_awvalid <= 0;
    while (!s_wready) @(posedge clk_s); @(posedge clk_s); s_wvalid <= 0;
    repeat (4) @(posedge clk_s);
  endtask

  initial begin
    if (!$value$plusargs("dir=%s", dir)) dir = ".";
    fd = $fopen($sformatf("%s/tok.txt", dir), "r"); k = $fscanf(fd, "%d %d %d", ntl, nts, np); $fclose(fd);
    $readmemh($sformatf("%s/insn.hex", dir), prog);
    $readmemh($sformatf("%s/uop.hex", dir), um.m);
    $readmemh($sformatf("%s/bias.hex", dir), dm.m);
    $readmemh($sformatf("%s/inp.hex", dir), inp.m);   // (K2: copied into gemm_2clk_bd at #1)
    $readmemh($sformatf("%s/wgt0.hex", dir), wg[0].m.m);   $readmemh($sformatf("%s/wgt1.hex", dir), wg[1].m.m);
    $readmemh($sformatf("%s/wgt2.hex", dir), wg[2].m.m);   $readmemh($sformatf("%s/wgt3.hex", dir), wg[3].m.m);
    $readmemh($sformatf("%s/wgt4.hex", dir), wg[4].m.m);   $readmemh($sformatf("%s/wgt5.hex", dir), wg[5].m.m);
    $readmemh($sformatf("%s/wgt6.hex", dir), wg[6].m.m);   $readmemh($sformatf("%s/wgt7.hex", dir), wg[7].m.m);
    $readmemh($sformatf("%s/wgt8.hex", dir), wg[8].m.m);   $readmemh($sformatf("%s/wgt9.hex", dir), wg[9].m.m);
    $readmemh($sformatf("%s/wgt10.hex", dir), wg[10].m.m); $readmemh($sformatf("%s/wgt11.hex", dir), wg[11].m.m);
    $readmemh($sformatf("%s/wgt12.hex", dir), wg[12].m.m); $readmemh($sformatf("%s/wgt13.hex", dir), wg[13].m.m);
    $readmemh($sformatf("%s/wgt14.hex", dir), wg[14].m.m); $readmemh($sformatf("%s/wgt15.hex", dir), wg[15].m.m);
    $readmemh($sformatf("%s/acc_exp.hex", dir), acc_exp);
    $readmemh($sformatf("%s/out_exp.hex", dir), out_exp);
    for (k = 0; k < 4096; k = k + 1) begin acc.m[k] = 0; out.m[k] = 0; end
    repeat (10) @(posedge clk_s);
    rstn <= 1;
    repeat (10) @(posedge clk_s);
    lite_wr(6'h20, 32'h0);          // uops
    lite_wr(6'h28, 32'h100000);     // biases
    lite_wr(6'h00, 32'h81);         // ap_start + auto_restart
    for (k = 0; k < np; k = k + 1) begin
      q_data <= prog[k]; q_valid <= 1;
      @(posedge clk_s); while (!q_ready) @(posedge clk_s);
      q_valid <= 0; sent = sent + 1;
    end
    // wait until gemm_2clk has been idle for 5000 clk_s cycles
    idle = 0;
    while (idle < 5000) begin @(posedge clk_s); idle = gbusy ? 0 : idle + 1; end
    -> snap; #0.1;
    //#### JO added (2026-12-07, O2): out through the store port: the address changes right after an edge (as the store's address
    //#### register), the BRAM takes it on the next edge and its output register on the one after (RD_LAT 2): after the edge
    //#### that ends iteration k the data of address k - 1 is out
    if (O2) begin
      for (k = 0; k < NO + 1; k = k + 1) begin   //#### JO: NO (2026-12-12, OPG: both pages, entry + 4096 = page 1)
        so_addr <= (k % NO) * 16; so_en <= 1;
        @(posedge clk_s); #0.01;
        if (k >= 1 && so_dout !== out_exp[k-1]) begin if (errs < 8) $display("ERR st_out[%0d] dut %h exp %h", k-1, so_dout, out_exp[k-1]); errs = errs + 1; es = es + 1; end
      end
      so_en <= 0;
      //#### JO added (2026-12-15, store_dma2.v): both ports at once: st_out reads half 0 (entry bit 11 clear), st_out1 the same
      //#### row of half 1
      for (k = 0; k < NO / 2 + 1; k = k + 1) begin
        e0 = (((k % (NO / 2)) >> 11) << 12) | (k & 2047); e1 = e0 | 2048;
        so_addr <= e0 * 16; so_en <= 1; so1_addr <= e1 * 16; so1_en <= 1;
        @(posedge clk_s); #0.01;
        if (k >= 1 && (so_dout !== out_exp[pe0] || so1_dout !== out_exp[pe1])) begin
          if (errs < 8) $display("ERR st_out / st_out1 [%0d / %0d] dut %h %h exp %h %h", pe0, pe1, so_dout, so1_dout, out_exp[pe0], out_exp[pe1]);
          errs = errs + 1; es = es + 1;
        end
        pe0 = e0; pe1 = e1;
      end
      so_en <= 0; so1_en <= 0;
    end
    for (k = 0; k < 4096; k = k + 1) begin
      if (acc.m[k] !== acc_exp[k]) begin if (ea < 6) $display("ERR acc[%0d] dut %h exp %h", k, acc.m[k], acc_exp[k]); errs = errs + 1; ea = ea + 1; end
      if (out.m[k] !== out_exp[k]) begin if (eo < 4) $display("ERR out[%0d] dut %h exp %h", k, out.m[k], out_exp[k]); errs = errs + 1; eo = eo + 1; end
    end
    if (errs) $display("ERR count: acc %0d, out %0d, st_out %0d", ea, eo, es);   //#### JO added (2026-12-07)
    if (gerr != 0) begin $display("ERR gemm_2clka err %b", gerr); errs = errs + 1; end
    if (dl != ntl || ds != nts) begin $display("ERR tokens g2l %0d / %0d g2s %0d / %0d", dl, ntl, ds, nts); errs = errs + 1; end
    $display("RESULT %s: %0d instructions, %0d entries differ -> %s (%0d cycles, %0d uop writes beside a busy GEMM)", dir, np, errs,
             errs == 0 ? "PASS" : "FAIL", last_busy, uw_busy);
    $finish;
  end
  initial begin #50000000; $display("TIMEOUT sent %0d / %0d", sent, np); $finish; end
endmodule
