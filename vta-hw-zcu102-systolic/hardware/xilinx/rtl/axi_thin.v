// #### JO added (2026-12-18, docs/evta_resource_shrink.md §7, Makefile THINC=1, "_tc"): a thin replacement of the SmartConnect
// between the EVTA blocks and S_AXI_HP0 (axi_smc0: 9.4k LUT, of which most is per-input address / ID handling, write paths of
// masters that never write, and pipelines). What the EVTA needs is much less:
//   - four read masters on one AXI read channel: f = fetch's instructions (256 bit), u = compute's uops (64 bit),
//     c = compute's acc / bias LOAD (128 bit), d = the store's joined port (128 bit: the load's and the store's reads, sda_rjoin)
//   - one write master (d: the store), passed through as it is
//   - 256 -> 128 (two beats per instruction beat) and 64 -> 128 (a uop burst reads the 128-bit beats that hold its words)
// All bursts go out with one ID, so the read data comes back in AR order: a ring notes whose burst each one is. The clock
// crossing to the HP clock is an axi_clock_converter after this block (vivado.tcl), not in here.
//   AR: a holding register per master (its arready is a register), round robin, one registered stage to the port
//   R:  a skid register on the port's data (m_rready is a register), then the head of the ring routes the beats
// The HLS masters issue INCR bursts of at most 16 beats, aligned to their width (fetch 32 bytes, uop 8 bytes).
`timescale 1ns / 1ps
module axi_thin (
  input  wire          clk,
  input  wire          rstn,
  input  wire [31:0]   f_araddr, u_araddr, c_araddr, d_araddr,
  input  wire [7:0]    f_arlen, u_arlen, c_arlen, d_arlen,
  input  wire          f_arvalid, u_arvalid, c_arvalid, d_arvalid,
  output wire          f_arready, u_arready, c_arready, d_arready,
  output wire [255:0]  f_rdata,
  output wire [63:0]   u_rdata,
  output wire [127:0]  c_rdata, d_rdata,
  output wire          f_rlast, u_rlast, c_rlast, d_rlast,
  output wire          f_rvalid, u_rvalid, c_rvalid, d_rvalid,
  input  wire          f_rready, u_rready, c_rready, d_rready,
  output reg  [31:0]   m_araddr,
  output reg  [7:0]    m_arlen,
  output reg           m_arvalid,
  input  wire          m_arready,
  input  wire [127:0]  m_rdata,
  input  wire          m_rlast,
  input  wire          m_rvalid,
  output wire          m_rready
);
  localparam [1:0] F = 2'd0, U = 2'd1, C = 2'd2, D = 2'd3;
  // ---- AR: holding registers (already converted to 128-bit bursts) ----
  reg [31:0] h_addr [0:3]; reg [7:0] h_len [0:3]; reg [3:0] h_v; reg h_o, h_e;   // h_o / h_e: the uop burst's first / last half
  assign f_arready = !h_v[F]; assign u_arready = !h_v[U]; assign c_arready = !h_v[C]; assign d_arready = !h_v[D];
  wire [8:0] u_sum = {1'b0, u_arlen} + {8'd0, u_araddr[3]};                      // first word's half + words - 1
  // ---- the ring: {uop last word is a low half, uop first word is a high half, master} per burst in flight ----
  reg [3:0] ring [0:63]; reg [6:0] wp, rp; reg room; reg [1:0] last;
  wire [6:0] cnt = wp - rp;
  wire free = !m_arvalid && room;
  // round robin: the first valid master after the one granted last
  wire [1:0] p1 = last + 2'd1, p2 = last + 2'd2, p3 = last + 2'd3;
  wire [1:0] pick = h_v[p1] ? p1 : h_v[p2] ? p2 : h_v[p3] ? p3 : last;
  wire grant = free && (|h_v);
  // ---- R: skid register on the port ----
  reg [127:0] s_data, b_data; reg s_last, b_last, s_v, b_v;
  assign m_rready = !b_v;
  wire take;                                                                     // the routed beat s_* is consumed
  // ---- R: head of the ring ----
  reg hv; reg [1:0] hs; reg he;
  reg fh; reg [127:0] flo;                                                       // fetch: second half next, the first half
  reg uh;                                                                        // uop: the high half is next
  wire sv = s_v && hv;
  wire u_lastw = s_last && (uh || he);                                           // this word is the uop burst's last
  wire u_done = uh || (s_last && he);                                            // after this word the 128-bit beat is used up
  assign f_rdata = {s_data, flo}; assign f_rlast = s_last; assign f_rvalid = sv && hs == F && fh;
  assign u_rdata = uh ? s_data[127:64] : s_data[63:0]; assign u_rlast = u_lastw; assign u_rvalid = sv && hs == U;
  assign c_rdata = s_data; assign c_rlast = s_last; assign c_rvalid = sv && hs == C;
  assign d_rdata = s_data; assign d_rlast = s_last; assign d_rvalid = sv && hs == D;
  assign take = sv && (hs == F ? (!fh || f_rready) : hs == U ? (u_rready && u_done) : hs == C ? c_rready : d_rready);
  wire pop = take && s_last;
  wire hload = (!hv || pop) && (wp != rp);
  wire [3:0] rh = ring[rp[5:0]];
  always @(posedge clk) begin
    if (f_arvalid && !h_v[F]) begin h_addr[F] <= f_araddr; h_len[F] <= {f_arlen[6:0], 1'b1}; end
    if (u_arvalid && !h_v[U]) begin h_addr[U] <= {u_araddr[31:4], 4'd0}; h_len[U] <= u_sum[8:1]; h_o <= u_araddr[3]; h_e <= !u_sum[0]; end
    if (c_arvalid && !h_v[C]) begin h_addr[C] <= c_araddr; h_len[C] <= c_arlen; end
    if (d_arvalid && !h_v[D]) begin h_addr[D] <= d_araddr; h_len[D] <= d_arlen; end
    if (grant) begin m_araddr <= h_addr[pick]; m_arlen <= h_len[pick]; ring[wp[5:0]] <= {h_e, h_o, pick}; end
    // skid: s_* is the beat being routed, b_* the one that arrived while s_* was held
    if (m_rvalid && !b_v) begin
      if (!s_v || take) begin s_data <= m_rdata; s_last <= m_rlast; end
      else begin b_data <= m_rdata; b_last <= m_rlast; end
    end else if (take && b_v) begin s_data <= b_data; s_last <= b_last; end
    if (take && hs == F && !fh) flo <= s_data;
    if (!rstn) begin
      m_arvalid <= 1'b0; wp <= 0; rp <= 0; room <= 1'b0; last <= 2'd0; h_v <= 4'd0;
      s_v <= 1'b0; b_v <= 1'b0; hv <= 1'b0; hs <= 2'd0; he <= 1'b0; fh <= 1'b0; uh <= 1'b0;
    end else begin
      if (f_arvalid && !h_v[F]) h_v[F] <= 1'b1; else if (grant && pick == F) h_v[F] <= 1'b0;
      if (u_arvalid && !h_v[U]) h_v[U] <= 1'b1; else if (grant && pick == U) h_v[U] <= 1'b0;
      if (c_arvalid && !h_v[C]) h_v[C] <= 1'b1; else if (grant && pick == C) h_v[C] <= 1'b0;
      if (d_arvalid && !h_v[D]) h_v[D] <= 1'b1; else if (grant && pick == D) h_v[D] <= 1'b0;
      if (grant) begin m_arvalid <= 1'b1; wp <= wp + 1'b1; last <= pick; end
      else if (m_arready) m_arvalid <= 1'b0;
      room <= cnt < 7'd60;
      if (m_rvalid && !b_v) begin
        if (!s_v || take) s_v <= 1'b1; else b_v <= 1'b1;
      end else if (take) begin s_v <= b_v; b_v <= 1'b0; end
      if (take && hs == F) fh <= !fh;
      if (hs == U && sv && u_rready) uh <= !u_done;
      if (pop) hv <= 1'b0;
      if (hload) begin hs <= rh[1:0]; uh <= rh[2]; he <= rh[3]; fh <= 1'b0; hv <= 1'b1; rp <= rp + 1'b1; end
    end
  end
endmodule

// block-design wrapper: the masters' pins are wired one by one (vivado.tcl, as the load's pins to the store with STALT=2), the
// port side is the AXI interface m_axi (to the axi_clock_converter before S_AXI_HP0). The write channels are the store's.
module axi_thin_bd #(
  parameter integer AXI_CACHE = 3,
  parameter integer AXI_PROT = 0
) (
  (* X_INTERFACE_PARAMETER = "ASSOCIATED_BUSIF m_axi, ASSOCIATED_RESET ap_rst_n" *)
  (* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 ap_clk CLK" *) input wire ap_clk,
  (* X_INTERFACE_PARAMETER = "POLARITY ACTIVE_LOW" *)
  (* X_INTERFACE_INFO = "xilinx.com:signal:reset:1.0 ap_rst_n RST" *) input wire ap_rst_n,
  input  wire [31:0]   f_araddr, u_araddr, c_araddr, d_araddr,
  input  wire [7:0]    f_arlen, u_arlen, c_arlen, d_arlen,
  input  wire          f_arvalid, u_arvalid, c_arvalid, d_arvalid,
  output wire          f_arready, u_arready, c_arready, d_arready,
  output wire [255:0]  f_rdata,
  output wire [63:0]   u_rdata,
  output wire [127:0]  c_rdata, d_rdata,
  output wire          f_rlast, u_rlast, c_rlast, d_rlast,
  output wire          f_rvalid, u_rvalid, c_rvalid, d_rvalid,
  input  wire          f_rready, u_rready, c_rready, d_rready,
  input  wire [31:0]   d_awaddr,
  input  wire [7:0]    d_awlen,
  input  wire          d_awvalid,
  output wire          d_awready,
  input  wire [127:0]  d_wdata,
  input  wire [15:0]   d_wstrb,
  input  wire          d_wlast,
  input  wire          d_wvalid,
  output wire          d_wready,
  output wire          d_bvalid,
  input  wire          d_bready,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi AWADDR" *) (* X_INTERFACE_PARAMETER = "PROTOCOL AXI4, DATA_WIDTH 128, ADDR_WIDTH 32, MAX_BURST_LENGTH 256, NUM_READ_OUTSTANDING 16, NUM_WRITE_OUTSTANDING 16, HAS_BURST 1, HAS_LOCK 0, HAS_QOS 0, HAS_REGION 0, HAS_WSTRB 1, HAS_BRESP 1, HAS_RRESP 1, SUPPORTS_NARROW_BURST 0, ID_WIDTH 0" *) output wire [31:0] m_axi_AWADDR,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi AWLEN" *) output wire [7:0] m_axi_AWLEN,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi AWSIZE" *) output wire [2:0] m_axi_AWSIZE,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi AWBURST" *) output wire [1:0] m_axi_AWBURST,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi AWCACHE" *) output wire [3:0] m_axi_AWCACHE,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi AWPROT" *) output wire [2:0] m_axi_AWPROT,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi AWVALID" *) output wire m_axi_AWVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi AWREADY" *) input wire m_axi_AWREADY,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi WDATA" *) output wire [127:0] m_axi_WDATA,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi WSTRB" *) output wire [15:0] m_axi_WSTRB,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi WLAST" *) output wire m_axi_WLAST,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi WVALID" *) output wire m_axi_WVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi WREADY" *) input wire m_axi_WREADY,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi BRESP" *) input wire [1:0] m_axi_BRESP,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi BVALID" *) input wire m_axi_BVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi BREADY" *) output wire m_axi_BREADY,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi ARADDR" *) output wire [31:0] m_axi_ARADDR,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi ARLEN" *) output wire [7:0] m_axi_ARLEN,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi ARSIZE" *) output wire [2:0] m_axi_ARSIZE,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi ARBURST" *) output wire [1:0] m_axi_ARBURST,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi ARCACHE" *) output wire [3:0] m_axi_ARCACHE,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi ARPROT" *) output wire [2:0] m_axi_ARPROT,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi ARVALID" *) output wire m_axi_ARVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi ARREADY" *) input wire m_axi_ARREADY,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi RDATA" *) input wire [127:0] m_axi_RDATA,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi RRESP" *) input wire [1:0] m_axi_RRESP,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi RLAST" *) input wire m_axi_RLAST,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi RVALID" *) input wire m_axi_RVALID,
  (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 m_axi RREADY" *) output wire m_axi_RREADY
);
  assign m_axi_AWADDR = d_awaddr; assign m_axi_AWLEN = d_awlen; assign m_axi_AWSIZE = 3'd4; assign m_axi_AWBURST = 2'b01;
  assign m_axi_AWCACHE = AXI_CACHE; assign m_axi_AWPROT = AXI_PROT; assign m_axi_AWVALID = d_awvalid; assign d_awready = m_axi_AWREADY;
  assign m_axi_WDATA = d_wdata; assign m_axi_WSTRB = d_wstrb; assign m_axi_WLAST = d_wlast; assign m_axi_WVALID = d_wvalid;
  assign d_wready = m_axi_WREADY; assign d_bvalid = m_axi_BVALID; assign m_axi_BREADY = d_bready;
  assign m_axi_ARSIZE = 3'd4; assign m_axi_ARBURST = 2'b01; assign m_axi_ARCACHE = AXI_CACHE; assign m_axi_ARPROT = AXI_PROT;
  axi_thin u (.clk(ap_clk), .rstn(ap_rst_n),
    .f_araddr(f_araddr), .u_araddr(u_araddr), .c_araddr(c_araddr), .d_araddr(d_araddr),
    .f_arlen(f_arlen), .u_arlen(u_arlen), .c_arlen(c_arlen), .d_arlen(d_arlen),
    .f_arvalid(f_arvalid), .u_arvalid(u_arvalid), .c_arvalid(c_arvalid), .d_arvalid(d_arvalid),
    .f_arready(f_arready), .u_arready(u_arready), .c_arready(c_arready), .d_arready(d_arready),
    .f_rdata(f_rdata), .u_rdata(u_rdata), .c_rdata(c_rdata), .d_rdata(d_rdata),
    .f_rlast(f_rlast), .u_rlast(u_rlast), .c_rlast(c_rlast), .d_rlast(d_rlast),
    .f_rvalid(f_rvalid), .u_rvalid(u_rvalid), .c_rvalid(c_rvalid), .d_rvalid(d_rvalid),
    .f_rready(f_rready), .u_rready(u_rready), .c_rready(c_rready), .d_rready(d_rready),
    .m_araddr(m_axi_ARADDR), .m_arlen(m_axi_ARLEN), .m_arvalid(m_axi_ARVALID), .m_arready(m_axi_ARREADY),
    .m_rdata(m_axi_RDATA), .m_rlast(m_axi_RLAST), .m_rvalid(m_axi_RVALID), .m_rready(m_axi_RREADY));
endmodule
