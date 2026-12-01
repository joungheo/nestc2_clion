// #### JO added (2026-12-01, docs/evta_dma.md): RTL store module (DMA engine) for the systolic EVTA, in place of the HLS
// store (src/vta.cc store: one memcpy per row out_mem -> DRAM). Same instructions, tokens and DRAM contents; the write
// bursts of the next rows (and instructions) go out without waiting for the write responses of the rows before.
//
//   issuer : store_queue -> (pop g2s if pop_prev_dep) -> AW bursts of every row (<= 256 beats, not across 4 KB), a
//            descriptor per burst to the W engine, at the end of the instruction {bursts issued so far, push_prev_dep}
//   W engine: per descriptor, reads its beats from out_mem in order (read latency RD_LAT) and sends them on W
//   B engine: counts the write responses; an instruction's s2g token goes when all its bursts are answered, so the
//            data is in DRAM before compute (and the FINISH that ends the run) sees the token, as with the HLS store
//
// Instruction fields as load_dma.v (VTAMemInsn): pop_prev_dep [3], push_prev_dep [5], sram_base [24:9],
// dram_base [56:25], y_size [79:64], x_size [95:80], x_stride [111:96]; out entries are 16 bytes.
`timescale 1ns / 1ps
module store_dma #(
  parameter integer MAX_OUT = 16,        // write bursts in flight (AW issued, B not yet)
  parameter integer RD_LAT = 1,          // out_mem read latency (1 or 2)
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
  // AXI4 write (128 bits)
  output reg  [31:0]   awaddr,
  output reg  [7:0]    awlen,
  output reg           awvalid,
  input  wire          awready,
  output wire [2:0]    awsize,
  output wire [1:0]    awburst,
  output wire [3:0]    awcache,
  output wire [2:0]    awprot,
  output wire [127:0]  wdata,
  output wire [15:0]   wstrb,
  output wire          wlast,
  output wire          wvalid,
  input  wire          wready,
  input  wire          bvalid,
  output wire          bready,
  // out_mem read port
  output reg  [15:0]   out_addr,
  output reg           out_en,
  input  wire [127:0]  out_dout
);
  assign awsize = 3'd4; assign awburst = 2'b01; assign awcache = AXI_CACHE; assign awprot = AXI_PROT;
  assign wstrb = 16'hffff; assign bready = 1'b1; assign s2g_tdata = 8'd1;

  // ------------------------------------------------------------------------------------------------ issuer
  localparam [2:0] I_IDLE = 0, I_POP = 1, I_CMD = 2, I_ROW = 3, I_AW = 4, I_TOK = 5;
  reg [2:0] ist;
  reg [255:0] ins;
  wire        i_pop  = ins[3];
  wire        i_push = ins[5];
  wire [15:0] i_sram = ins[24:9];
  wire [31:0] i_dram = ins[56:25];
  wire [15:0] i_ys   = ins[79:64];
  wire [15:0] i_xs   = ins[95:80];
  wire [15:0] i_xst  = ins[111:96];
  reg  [15:0] row;
  reg  [31:0] row_addr, cur;
  reg  [15:0] sram;                // next out_mem entry
  reg  [16:0] rem;                 // beats left in the row
  reg  [31:0] issued;              // bursts issued since reset
  reg  [31:0] answered;            // write responses since reset
  wire [31:0] inflight = issued - answered;
  wire [12:0] to4k = 13'd4096 - {1'b0, cur[11:0]};
  wire [8:0]  max4k = to4k[12:4];
  wire [8:0]  blen = (rem < {8'd0, max4k}) ? rem[8:0] : max4k;

  // burst descriptors to the W engine {sram start, len - 1}
  reg [23:0] dq [0:15]; reg [4:0] dq_wp, dq_rp;
  wire [4:0] dq_cnt = dq_wp - dq_rp;
  // token entries to the B engine {bursts issued at the end of the instruction, push}
  reg [32:0] tq [0:15]; reg [4:0] tq_wp, tq_rp;
  wire [4:0] tq_cnt = tq_wp - tq_rp;

  always @(posedge clk) begin
    if (!rstn) begin
      ist <= I_IDLE; insn_tready <= 1'b0; g2s_tready <= 1'b0; awvalid <= 1'b0; issued <= 0; dq_wp <= 0; tq_wp <= 0;
    end else begin
      insn_tready <= 1'b0; g2s_tready <= 1'b0;
      case (ist)
        I_IDLE: if (insn_tvalid && !insn_tready) begin ins <= insn_tdata; insn_tready <= 1'b1; ist <= I_POP; end
        I_POP: if (!i_pop) ist <= I_CMD;
               else if (g2s_tvalid && !g2s_tready) begin g2s_tready <= 1'b1; ist <= I_CMD; end
        I_CMD: begin
          row <= 0; row_addr <= out_base + {i_dram[27:0], 4'd0}; sram <= i_sram;
          ist <= (i_ys != 0 && i_xs != 0) ? I_ROW : I_TOK;
        end
        I_ROW: begin cur <= row_addr; rem <= {1'b0, i_xs}; ist <= I_AW; end
        I_AW: begin
          if (awvalid) begin
            if (awready) begin
              awvalid <= 1'b0; issued <= issued + 1'b1;
              dq[dq_wp[3:0]] <= {sram, awlen}; dq_wp <= dq_wp + 1'b1;
              sram <= sram + {7'd0, awlen} + 16'd1;
              cur <= cur + {20'd0, awlen, 4'd0} + 32'd16;
              if (rem == 0) begin
                row <= row + 1'b1; row_addr <= row_addr + {12'd0, i_xst, 4'd0};
                ist <= (row + 1'b1 == i_ys) ? I_TOK : I_ROW;
              end
            end
          end else if (inflight < MAX_OUT && dq_cnt < 5'd15) begin
            awaddr <= cur; awlen <= blen - 1'b1; awvalid <= 1'b1; rem <= rem - blen;
          end
        end
        I_TOK: if (tq_cnt < 5'd15) begin
          tq[tq_wp[3:0]] <= {i_push, issued}; tq_wp <= tq_wp + 1'b1; ist <= I_IDLE;
        end
        default: ist <= I_IDLE;
      endcase
    end
  end

  // ------------------------------------------------------------------------------------------------ W engine
  // out_mem reads in order; the data with its "last" flag goes through RD_LAT + 1 stages (the address is registered)
  // into a FIFO of 8, W from its head
  reg [15:0] w_sram; reg [7:0] w_left; reg w_busy;
  localparam integer P = RD_LAT + 1;
  reg [P-1:0] rd_v, rd_l;
  reg [128:0] fq [0:7]; reg [3:0] fq_wp, fq_rp;
  wire [3:0] fq_cnt = fq_wp - fq_rp;
  reg [2:0] rd_n;                                  // reads in the pipeline
  wire fq_pop = wvalid && wready;
  wire can_read = w_busy && ({1'b0, fq_cnt} + rd_n) < 4'd7;
  assign wvalid = fq_cnt != 0;
  assign wdata = fq[fq_rp[2:0]][127:0];
  assign wlast = fq[fq_rp[2:0]][128];
  integer k;
  always @(posedge clk) begin
    if (!rstn) begin
      w_busy <= 1'b0; dq_rp <= 0; fq_wp <= 0; fq_rp <= 0; rd_v <= 0; rd_n <= 0; out_en <= 1'b0;
    end else begin
      out_en <= 1'b0;
      if (!w_busy && dq_cnt != 0) begin
        {w_sram, w_left} <= dq[dq_rp[3:0]]; dq_rp <= dq_rp + 1'b1; w_busy <= 1'b1;
      end
      // read pipeline
      rd_v <= {rd_v, can_read}; rd_l <= {rd_l, can_read && w_left == 0};
      if (can_read) begin
        out_addr <= w_sram; out_en <= 1'b1; w_sram <= w_sram + 1'b1;
        if (w_left == 0) w_busy <= 1'b0; else w_left <= w_left - 1'b1;
      end
      if (rd_v[P-1]) begin fq[fq_wp[2:0]] <= {rd_l[P-1], out_dout}; fq_wp <= fq_wp + 1'b1; end
      rd_n <= rd_n + (can_read ? 3'd1 : 3'd0) - (rd_v[P-1] ? 3'd1 : 3'd0);
      if (fq_pop) fq_rp <= fq_rp + 1'b1;
    end
  end

  // ------------------------------------------------------------------------------------------------ B engine
  always @(posedge clk) begin
    if (!rstn) begin answered <= 0; tq_rp <= 0; s2g_tvalid <= 1'b0; end
    else begin
      if (bvalid) answered <= answered + 1'b1;
      if (s2g_tvalid) begin
        if (s2g_tready) begin s2g_tvalid <= 1'b0; tq_rp <= tq_rp + 1'b1; end
      end else if (tq_cnt != 0 && answered >= tq[tq_rp[3:0]][31:0]) begin
        if (tq[tq_rp[3:0]][32]) s2g_tvalid <= 1'b1;
        else tq_rp <= tq_rp + 1'b1;
      end
    end
  end
endmodule
