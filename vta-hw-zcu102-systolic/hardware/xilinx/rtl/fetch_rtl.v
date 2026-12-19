// #### JO added (2026-12-19, docs/evta_resource_shrink.md 11, Makefile FRTL=1, "_fr"): the fetch block in RTL, in place of the HLS
// fetch() of src/vta.cc (1,782 LUT / 4,009 FF / 4 BRAM36 for reading 256-bit instructions and passing each to one of three queues).
// Same registers as the HLS block (0x00 ap_ctrl: bit 0 start, 1 done (cleared by a read), 2 idle, 3 ready; 0x10 insn_count,
// 0x18 insns address), same queue rule: STORE -> store queue, LOAD of inp / wgt -> load queue, everything else -> gemm queue.
// Differences from the HLS block:
//   - a read burst (at most 16 instructions, never across a 512-byte boundary) goes out only when the 32-entry buffer has room for
//     all of it, so f_rready is always 1: fetch never holds read data on the shared read channel (axi_thin returns the bursts of
//     all masters in order; the HLS block kept its beats waiting there while a queue was full)
//   - no m_axi write channel, no 64-bit address
`timescale 1ns / 1ps
module fetch_rtl (
  input  wire         clk,
  input  wire         rstn,
  input  wire [5:0]   s_awaddr, input wire s_awvalid, output wire s_awready,
  input  wire [31:0]  s_wdata, input wire s_wvalid, output wire s_wready,
  output reg          s_bvalid = 1'b0, input wire s_bready,
  input  wire [5:0]   s_araddr, input wire s_arvalid, output wire s_arready,
  output reg  [31:0]  s_rdata, output reg s_rvalid = 1'b0, input wire s_rready,
  output reg  [31:0]  f_araddr, output reg [7:0] f_arlen, output reg f_arvalid = 1'b0, input wire f_arready,
  input  wire [255:0] f_rdata, input wire f_rlast, input wire f_rvalid, output wire f_rready,
  output wire [255:0] ld_tdata, output wire ld_tvalid, input wire ld_tready,
  output wire [255:0] gm_tdata, output wire gm_tvalid, input wire gm_tready,
  output wire [255:0] st_tdata, output wire st_tvalid, input wire st_tready
);
  wire rst = !rstn;
  // ---------------- control registers ----------------
  reg        run = 1'b0, done = 1'b0, start_p = 1'b0;
  reg [31:0] cnt = 0, base = 0;
  reg        aw_got = 1'b0, w_got = 1'b0; reg [5:0] aw_a; reg [31:0] w_d;
  assign s_awready = !aw_got && !s_bvalid;
  assign s_wready  = !w_got && !s_bvalid;
  assign s_arready = !s_rvalid;
  wire fin;                                        // the last instruction left for its queue
  always @(posedge clk) begin
    start_p <= 1'b0;
    if (rst) begin run <= 1'b0; done <= 1'b0; aw_got <= 1'b0; w_got <= 1'b0; s_bvalid <= 1'b0; s_rvalid <= 1'b0; end
    else begin
      if (s_awvalid && s_awready) begin aw_got <= 1'b1; aw_a <= s_awaddr; end
      if (s_wvalid && s_wready) begin w_got <= 1'b1; w_d <= s_wdata; end
      if (aw_got && w_got) begin
        aw_got <= 1'b0; w_got <= 1'b0; s_bvalid <= 1'b1;
        case (aw_a[5:2])
          4'h0: if (w_d[0] && !run) begin if (cnt == 32'd0) done <= 1'b1; else begin run <= 1'b1; start_p <= 1'b1; end end
          4'h4: cnt <= w_d;
          4'h6: base <= w_d;
          default: ;
        endcase
      end
      if (s_bvalid && s_bready) s_bvalid <= 1'b0;
      if (s_rvalid && s_rready) s_rvalid <= 1'b0;
      if (s_arvalid && s_arready) begin
        s_rvalid <= 1'b1;
        case (s_araddr[5:2])
          4'h0: begin s_rdata <= {28'd0, done, !run, done, run}; done <= 1'b0; end
          4'h4: s_rdata <= cnt;
          4'h6: s_rdata <= base;
          default: s_rdata <= 32'd0;
        endcase
      end
      if (fin) begin run <= 1'b0; done <= 1'b1; end
    end
  end

  // ---------------- the buffer: 32 instructions, distributed RAM ----------------
  (* ram_style = "distributed" *) reg [255:0] mem [0:31];
  reg [5:0] wp = 0, rp = 0;
  reg [5:0] room = 6'd32;                          // entries neither filled nor promised to a burst in flight
  assign f_rready = 1'b1;
  wire wr = f_rvalid;
  always @(posedge clk) if (wr) mem[wp[4:0]] <= f_rdata;
  wire emp = wp == rp;
  wire [255:0] hd = mem[rp[4:0]];
  wire pop;

  // ---------------- the read bursts ----------------
  reg [31:0] a_addr; reg [31:0] a_rem = 0;         // next burst's address, instructions not requested yet
  reg [31:0] o_rem = 0;                            // instructions not passed to a queue yet
  wire [4:0] to_b = 5'd16 - {1'b0, a_addr[8:5]};   // instructions up to the next 512-byte boundary (1..16)
  wire       few = a_rem[31:5] == 27'd0 && a_rem[4:0] < to_b;
  wire [4:0] n = few ? a_rem[4:0] : to_b;
  reg  [4:0] n_r; reg n_v = 1'b0;                  // the burst length, a register before the room compare
  wire issue = n_v && !f_arvalid && room >= {1'b0, n_r};
  always @(posedge clk) begin
    if (rst) begin f_arvalid <= 1'b0; a_rem <= 0; n_v <= 1'b0; wp <= 0; rp <= 0; room <= 6'd32; end
    else begin
      if (f_arvalid && f_arready) f_arvalid <= 1'b0;
      if (start_p) begin a_addr <= base; a_rem <= cnt; n_v <= 1'b0; end
      else if (issue) begin
        f_arvalid <= 1'b1; f_araddr <= a_addr; f_arlen <= {3'd0, n_r} - 8'd1;
        a_addr <= a_addr + {22'd0, n_r, 5'd0}; a_rem <= a_rem - {27'd0, n_r}; n_v <= 1'b0;
      end else if (!n_v && a_rem != 0) begin n_r <= n; n_v <= 1'b1; end
      if (wr) wp <= wp + 6'd1;
      if (pop) rp <= rp + 6'd1;
      room <= room - (issue ? {1'b0, n_r} : 6'd0) + (pop ? 6'd1 : 6'd0);
    end
  end

  // ---------------- the output register and the three queues ----------------
  reg [255:0] o_d; reg [2:0] o_v = 3'd0;           // o_v: {store, gemm, load}
  wire [2:0] rdy = {st_tready, gm_tready, ld_tready};
  wire o_free = o_v == 3'd0 || |(o_v & rdy);
  assign pop = !emp && o_free;
  wire [2:0] opc = hd[2:0]; wire [1:0] mt = hd[8:7];
  wire to_st = opc == 3'd1;
  wire to_ld = opc == 3'd0 && (mt == 2'd1 || mt == 2'd2);
  assign fin = run && o_rem == 32'd1 && |(o_v & rdy);
  always @(posedge clk) begin
    if (rst) begin o_v <= 3'd0; o_rem <= 0; end
    else begin
      if (start_p) o_rem <= cnt;
      else if (|(o_v & rdy)) o_rem <= o_rem - 32'd1;
      if (pop) begin o_d <= hd; o_v <= {to_st, !to_st && !to_ld, to_ld}; end
      else if (|(o_v & rdy)) o_v <= 3'd0;
    end
  end
  assign ld_tdata = o_d; assign gm_tdata = o_d; assign st_tdata = o_d;
  assign ld_tvalid = o_v[0]; assign gm_tvalid = o_v[1]; assign st_tvalid = o_v[2];
endmodule
