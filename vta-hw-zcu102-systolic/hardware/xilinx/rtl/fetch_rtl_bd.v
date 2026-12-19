// #### JO added (2026-12-19, docs/evta_resource_shrink.md 11): block-design wrapper of rtl/fetch_rtl.v (Makefile FRTL=1, "_fr"): the
// interfaces carry the HLS fetch's names (s_axi_CONTROL_BUS, load_queue_V_V, gemm_queue_V_V, store_queue_V_V), so vivado.tcl
// connects the cell fetch_0 as before. The read master is plain pins f_*, wired to axi_thin_0 one by one (needs THINC).
`timescale 1ns / 1ps
module fetch_rtl_bd (
  (* X_INTERFACE_PARAMETER = "ASSOCIATED_BUSIF s_axi_CONTROL_BUS:load_queue_V_V:gemm_queue_V_V:store_queue_V_V, ASSOCIATED_RESET ap_rst_n" *)
  (* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 ap_clk CLK" *) input wire ap_clk,
  (* X_INTERFACE_PARAMETER = "POLARITY ACTIVE_LOW" *)
  (* X_INTERFACE_INFO = "xilinx.com:signal:reset:1.0 ap_rst_n RST" *) input wire ap_rst_n,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS AWADDR" *) (* X_INTERFACE_PARAMETER = "PROTOCOL AXI4LITE, DATA_WIDTH 32, ADDR_WIDTH 6" *) input wire [5:0] s_axi_CONTROL_BUS_AWADDR,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS AWVALID" *) input wire  s_axi_CONTROL_BUS_AWVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS AWREADY" *) output wire  s_axi_CONTROL_BUS_AWREADY,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS WDATA" *) input wire [31:0] s_axi_CONTROL_BUS_WDATA,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS WSTRB" *) input wire [3:0] s_axi_CONTROL_BUS_WSTRB,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS WVALID" *) input wire  s_axi_CONTROL_BUS_WVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS WREADY" *) output wire  s_axi_CONTROL_BUS_WREADY,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS BRESP" *) output wire [1:0] s_axi_CONTROL_BUS_BRESP,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS BVALID" *) output wire  s_axi_CONTROL_BUS_BVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS BREADY" *) input wire  s_axi_CONTROL_BUS_BREADY,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS ARADDR" *) input wire [5:0] s_axi_CONTROL_BUS_ARADDR,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS ARVALID" *) input wire  s_axi_CONTROL_BUS_ARVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS ARREADY" *) output wire  s_axi_CONTROL_BUS_ARREADY,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS RDATA" *) output wire [31:0] s_axi_CONTROL_BUS_RDATA,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS RRESP" *) output wire [1:0] s_axi_CONTROL_BUS_RRESP,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS RVALID" *) output wire  s_axi_CONTROL_BUS_RVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_CONTROL_BUS RREADY" *) input wire  s_axi_CONTROL_BUS_RREADY,
  output wire [31:0] f_araddr, output wire [7:0] f_arlen, output wire f_arvalid, input wire f_arready,
  input wire [255:0] f_rdata, input wire f_rlast, input wire f_rvalid, output wire f_rready,
  (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 load_queue_V_V TDATA" *) output wire [255:0] load_queue_V_V_TDATA,
  (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 load_queue_V_V TVALID" *) output wire load_queue_V_V_TVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 load_queue_V_V TREADY" *) input wire load_queue_V_V_TREADY,
  (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 gemm_queue_V_V TDATA" *) output wire [255:0] gemm_queue_V_V_TDATA,
  (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 gemm_queue_V_V TVALID" *) output wire gemm_queue_V_V_TVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 gemm_queue_V_V TREADY" *) input wire gemm_queue_V_V_TREADY,
  (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 store_queue_V_V TDATA" *) output wire [255:0] store_queue_V_V_TDATA,
  (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 store_queue_V_V TVALID" *) output wire store_queue_V_V_TVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:axis:1.0 store_queue_V_V TREADY" *) input wire store_queue_V_V_TREADY
);
  assign s_axi_CONTROL_BUS_BRESP = 2'b00; assign s_axi_CONTROL_BUS_RRESP = 2'b00;
  fetch_rtl core (.clk(ap_clk), .rstn(ap_rst_n),
    .s_awaddr(s_axi_CONTROL_BUS_AWADDR), .s_awvalid(s_axi_CONTROL_BUS_AWVALID), .s_awready(s_axi_CONTROL_BUS_AWREADY),
    .s_wdata(s_axi_CONTROL_BUS_WDATA), .s_wvalid(s_axi_CONTROL_BUS_WVALID), .s_wready(s_axi_CONTROL_BUS_WREADY),
    .s_bvalid(s_axi_CONTROL_BUS_BVALID), .s_bready(s_axi_CONTROL_BUS_BREADY),
    .s_araddr(s_axi_CONTROL_BUS_ARADDR), .s_arvalid(s_axi_CONTROL_BUS_ARVALID), .s_arready(s_axi_CONTROL_BUS_ARREADY),
    .s_rdata(s_axi_CONTROL_BUS_RDATA), .s_rvalid(s_axi_CONTROL_BUS_RVALID), .s_rready(s_axi_CONTROL_BUS_RREADY),
    .f_araddr(f_araddr), .f_arlen(f_arlen), .f_arvalid(f_arvalid), .f_arready(f_arready),
    .f_rdata(f_rdata), .f_rlast(f_rlast), .f_rvalid(f_rvalid), .f_rready(f_rready),
    .ld_tdata(load_queue_V_V_TDATA), .ld_tvalid(load_queue_V_V_TVALID), .ld_tready(load_queue_V_V_TREADY),
    .gm_tdata(gemm_queue_V_V_TDATA), .gm_tvalid(gemm_queue_V_V_TVALID), .gm_tready(gemm_queue_V_V_TREADY),
    .st_tdata(store_queue_V_V_TDATA), .st_tvalid(store_queue_V_V_TVALID), .st_tready(store_queue_V_V_TREADY));
endmodule
