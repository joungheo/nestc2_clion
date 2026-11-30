// #### JO added (2026-11-30, docs/evta_dma.md): RTL load module (DMA engine) for the systolic EVTA, in place of the HLS
// load (src/vta.cc load / load_2d / load_pad_2d). Same instructions, tokens and SRAM contents; the difference is the
// DMA: the HLS load requested a row, waited for all its data and only then requested the next row (one DDR round
// trip, about 250 ns, per row: runsim rlat / rmin). Here an issuer sends the read bursts of the rows (and of the
// next instructions) ahead, up to MAX_OUT bursts in flight, and a writer puts the returning beats into the SRAM in
// order, with the zero padding of the input tiles in between.
//
//   issuer: load_queue -> (pop g2l if pop_next_dep) -> command to the writer -> AR bursts of every row
//           (<= 256 beats, not across 4 KB)
//   writer: command -> top pad rows, per row: left pad, x_size entries from R, right pad, bottom pad rows (inp)
//           or x_size x 16 beats into the 16 wgt banks (wgt) -> l2g token if push_next_dep
// The writer starts an instruction only after the issuer has popped its g2l token, so the SRAM it overwrites is free
// as before; the l2g token goes after its last SRAM write, as before.
//
// Instruction fields (VTAMemInsn of include/vta/hw_spec.h, memory_type 2 bits): opcode [2:0], pop_next_dep [4],
// push_next_dep [6], memory_type [8:7], sram_base [24:9], dram_base [56:25], y_size [79:64], x_size [95:80],
// x_stride [111:96], y_pad_0 [115:112], y_pad_1 [119:116], x_pad_0 [123:120], x_pad_1 [127:124].
`timescale 1ns / 1ps
module load_dma #(
  parameter integer MAX_OUT = 16,        // read bursts in flight
  parameter integer TOK_DELAY = 0,       // cycles between the last SRAM write and the l2g token (registered SRAM ports)
  parameter [3:0] AXI_CACHE = 4'b0011,
  parameter [2:0] AXI_PROT = 3'b000
) (
  input  wire          clk,
  input  wire          rstn,
  // instruction and token streams
  input  wire [255:0]  insn_tdata,
  input  wire          insn_tvalid,
  output reg           insn_tready,
  input  wire [7:0]    g2l_tdata,
  input  wire          g2l_tvalid,
  output reg           g2l_tready,
  output wire [7:0]    l2g_tdata,
  output reg           l2g_tvalid,
  input  wire          l2g_tready,
  // DRAM base registers (driver writes 0)
  input  wire [31:0]   inp_base,
  input  wire [31:0]   wgt_base,
  // AXI4 read (128 bits)
  output reg  [31:0]   araddr,
  output reg  [7:0]    arlen,
  output reg           arvalid,
  input  wire          arready,
  output wire [2:0]    arsize,
  output wire [1:0]    arburst,
  output wire [3:0]    arcache,
  output wire [2:0]    arprot,
  input  wire [127:0]  rdata,
  input  wire          rvalid,
  input  wire          rlast,
  output wire          rready,
  // SRAM write ports: inp (128 bits) and 16 wgt banks (128 bits each, bank k = beat k of a 256-byte entry)
  output reg  [15:0]   inp_addr,     // entry index
  output reg           inp_we,
  output reg  [127:0]  inp_din,
  output reg  [15:0]   wgt_addr,     // entry index, the same for all banks
  output reg  [15:0]   wgt_we,       // one bit per bank
  output reg  [127:0]  wgt_din
);
  localparam [1:0] MEM_WGT = 2'd1, MEM_INP = 2'd2;
  assign arsize = 3'd4;      // 16 bytes
  assign arburst = 2'b01;    // INCR
  assign arcache = AXI_CACHE;
  assign arprot = AXI_PROT;
  assign l2g_tdata = 8'd1;

  // ------------------------------------------------------------------------------------------------ command FIFO
  // issuer -> writer: {push, mem, sram_base, y_size, x_size, pads}
  localparam integer CW = 1 + 2 + 16 + 16 + 16 + 16;
  localparam integer CD = 8;
  reg [CW-1:0] cq [0:CD-1];
  reg [3:0] cq_wp, cq_rp;
  wire [3:0] cq_cnt = cq_wp - cq_rp;      // 4 bits: the subtraction wraps like the pointers
  wire cq_full = cq_cnt == 4'd8;
  wire cq_empty = cq_wp == cq_rp;
  reg cq_push; reg [CW-1:0] cq_in;
  reg cq_pop;
  always @(posedge clk) begin
    if (!rstn) begin cq_wp <= 0; cq_rp <= 0; end
    else begin
      if (cq_push) begin cq[cq_wp[2:0]] <= cq_in; cq_wp <= cq_wp + 1'b1; end
      if (cq_pop) cq_rp <= cq_rp + 1'b1;
    end
  end
  wire [CW-1:0] cq_out = cq[cq_rp[2:0]];

  // ------------------------------------------------------------------------------------------------ issuer
  localparam [2:0] I_IDLE = 0, I_POP = 1, I_CMD = 2, I_ROW = 3, I_AR = 4;
  reg [2:0] ist;
  reg [255:0] ins;
  wire        i_pop  = ins[4];
  wire        i_push = ins[6];
  wire [1:0]  i_mem  = ins[8:7];
  wire [15:0] i_sram = ins[24:9];
  wire [31:0] i_dram = ins[56:25];
  wire [15:0] i_ys   = ins[79:64];
  wire [15:0] i_xs   = ins[95:80];
  wire [15:0] i_xst  = ins[111:96];
  wire [15:0] i_pads = ins[127:112];
  wire        i_wgt  = i_mem == MEM_WGT;
  reg  [15:0] row;               // rows issued
  reg  [31:0] row_addr;          // byte address of the current row
  reg  [31:0] row_step;          // bytes between rows
  reg  [31:0] cur;               // byte address of the next burst
  reg  [20:0] rem;               // beats left in the row
  reg  [20:0] row_beats;
  reg  [5:0]  inflight;          // bursts issued, last beat not yet received
  wire r_done = rvalid && rready && rlast;
  wire [12:0] to4k = 13'd4096 - {1'b0, cur[11:0]};
  wire [8:0]  max4k = to4k[12:4];              // beats to the 4 KB boundary (1..256)
  wire [8:0]  blen = (rem < {12'd0, max4k}) ? rem[8:0] : max4k;
  wire can_issue = inflight < MAX_OUT || (inflight == MAX_OUT && r_done);

  always @(posedge clk) begin
    if (!rstn) begin
      ist <= I_IDLE; insn_tready <= 1'b0; g2l_tready <= 1'b0; arvalid <= 1'b0; cq_push <= 1'b0;
      inflight <= 0; row <= 0;
    end else begin
      insn_tready <= 1'b0; g2l_tready <= 1'b0; cq_push <= 1'b0;
      // bursts in flight
      inflight <= inflight + (arvalid && arready ? 6'd1 : 6'd0) - (r_done ? 6'd1 : 6'd0);
      case (ist)
        I_IDLE: if (insn_tvalid && !insn_tready) begin
          ins <= insn_tdata; insn_tready <= 1'b1; ist <= I_POP;
        end
        I_POP: if (!i_pop) ist <= I_CMD;
               else if (g2l_tvalid && !g2l_tready) begin g2l_tready <= 1'b1; ist <= I_CMD; end
        I_CMD: if (!cq_full && !cq_push) begin
          cq_in <= {i_push, i_mem, i_sram, i_ys, i_xs, i_pads}; cq_push <= 1'b1;
          row <= 0;
          row_addr <= i_wgt ? wgt_base + {i_dram[23:0], 8'd0} : inp_base + {i_dram[27:0], 4'd0};
          row_step <= i_wgt ? {8'd0, i_xst, 8'd0} : {12'd0, i_xst, 4'd0};
          row_beats <= i_wgt ? {1'b0, i_xs, 4'd0} : {5'd0, i_xs};
          ist <= ((i_mem == MEM_WGT || i_mem == MEM_INP) && i_ys != 0 && i_xs != 0) ? I_ROW : I_IDLE;
        end
        I_ROW: begin   // start a row
          cur <= row_addr; rem <= row_beats; ist <= I_AR;
        end
        I_AR: begin
          if (arvalid) begin
            if (arready) begin
              arvalid <= 1'b0;
              cur <= cur + {20'd0, arlen, 4'd0} + 32'd16;
              if (rem == 0) begin   // that was the row's last burst
                row <= row + 1'b1;
                row_addr <= row_addr + row_step;
                ist <= (row + 1'b1 == i_ys) ? I_IDLE : I_ROW;
              end
            end
          end else if (can_issue) begin
            araddr <= cur; arlen <= blen - 1'b1; arvalid <= 1'b1;
            rem <= rem - blen;
          end
        end
        default: ist <= I_IDLE;
      endcase
    end
  end

  // ------------------------------------------------------------------------------------------------ writer
  localparam [2:0] W_IDLE = 0, W_TOP = 1, W_LPAD = 2, W_DATA = 3, W_RPAD = 4, W_BOT = 5, W_TOK = 6, W_NEXT = 7;
  reg [2:0]  wst;
  reg        w_push; reg [1:0] w_mem;
  reg [15:0] w_ys, w_xs;
  reg [3:0]  w_yp0, w_yp1, w_xp0, w_xp1;
  reg [15:0] w_row, w_y, w_x;    // data row, pad row, position in the row
  reg [15:0] w_sram;             // next entry
  reg [3:0]  w_beat;             // wgt beat in the entry
  reg [2:0]  w_tokd;             // TOK_DELAY countdown
  wire [16:0] w_width = w_xp0 + w_xs + w_xp1;
  wire w_inp = w_mem == MEM_INP;
  assign rready = (wst == W_DATA);
  wire rbeat = rvalid && rready;

  always @(posedge clk) begin
    if (!rstn) begin
      wst <= W_IDLE; inp_we <= 1'b0; wgt_we <= 16'd0; l2g_tvalid <= 1'b0; cq_pop <= 1'b0;
    end else begin
      inp_we <= 1'b0; wgt_we <= 16'd0; cq_pop <= 1'b0;
      case (wst)
        W_IDLE: if (!cq_empty && !cq_pop) begin
          {w_push, w_mem, w_sram, w_ys, w_xs, w_xp1, w_xp0, w_yp1, w_yp0} <= cq_out;
          cq_pop <= 1'b1; wst <= W_NEXT; w_y <= 0; w_x <= 0; w_row <= 0; w_beat <= 0; w_tokd <= TOK_DELAY;
        end
        W_NEXT: begin   // first phase of the instruction
          if (w_mem == MEM_WGT) wst <= (w_ys != 0 && w_xs != 0) ? W_DATA : W_TOK;
          else if (w_inp) wst <= w_yp0 != 0 ? W_TOP : (w_ys != 0 ? (w_xp0 != 0 ? W_LPAD : (w_xs != 0 ? W_DATA :
                                 (w_xp1 != 0 ? W_RPAD : W_BOT))) : W_BOT);
          else wst <= W_TOK;
        end
        W_TOP, W_BOT: begin   // whole zero rows
          if ((wst == W_TOP ? w_yp0 : w_yp1) == 0 || w_width == 0) begin
            w_y <= 0; w_x <= 0;
            if (wst == W_TOP) wst <= w_ys != 0 ? (w_xp0 != 0 ? W_LPAD : (w_xs != 0 ? W_DATA : (w_xp1 != 0 ? W_RPAD : W_BOT)))
                                               : W_BOT;
            else wst <= W_TOK;
          end else begin
            inp_addr <= w_sram; inp_din <= 128'd0; inp_we <= 1'b1; w_sram <= w_sram + 1'b1;
            if (w_x + 1'b1 == w_width) begin
              w_x <= 0;
              if (w_y + 1'b1 == (wst == W_TOP ? w_yp0 : w_yp1)) begin
                w_y <= 0;
                if (wst == W_TOP) wst <= w_ys != 0 ? (w_xp0 != 0 ? W_LPAD : (w_xs != 0 ? W_DATA : (w_xp1 != 0 ? W_RPAD : W_BOT)))
                                                   : W_BOT;
                else wst <= W_TOK;
              end else w_y <= w_y + 1'b1;
            end else w_x <= w_x + 1'b1;
          end
        end
        W_LPAD: begin
          inp_addr <= w_sram; inp_din <= 128'd0; inp_we <= 1'b1; w_sram <= w_sram + 1'b1;
          if (w_x + 1'b1 == w_xp0) begin w_x <= 0; wst <= w_xs != 0 ? W_DATA : (w_xp1 != 0 ? W_RPAD : W_BOT); end
          else w_x <= w_x + 1'b1;
          if (w_x + 1'b1 == w_xp0 && w_xs == 0 && w_xp1 == 0) begin   // row done (no data, no right pad)
            w_row <= w_row + 1'b1;
            wst <= (w_row + 1'b1 == w_ys) ? W_BOT : W_LPAD;
          end
        end
        W_DATA: if (rbeat) begin
          if (w_inp) begin
            inp_addr <= w_sram; inp_din <= rdata; inp_we <= 1'b1; w_sram <= w_sram + 1'b1;
          end else begin
            wgt_addr <= w_sram; wgt_din <= rdata; wgt_we <= 16'd1 << w_beat; w_beat <= w_beat + 1'b1;
            if (w_beat == 4'd15) w_sram <= w_sram + 1'b1;
          end
          if (!w_inp && w_beat != 4'd15) ;   // more beats of this wgt entry
          else if (w_x + 1'b1 == w_xs) begin   // last entry of the row
            w_x <= 0;
            if (w_inp && w_xp1 != 0) wst <= W_RPAD;
            else begin
              w_row <= w_row + 1'b1;
              if (w_row + 1'b1 == w_ys) wst <= w_inp ? W_BOT : W_TOK;
              else wst <= (w_inp && w_xp0 != 0) ? W_LPAD : W_DATA;
            end
          end else w_x <= w_x + 1'b1;
        end
        W_RPAD: begin
          inp_addr <= w_sram; inp_din <= 128'd0; inp_we <= 1'b1; w_sram <= w_sram + 1'b1;
          if (w_x + 1'b1 == w_xp1) begin
            w_x <= 0; w_row <= w_row + 1'b1;
            if (w_row + 1'b1 == w_ys) wst <= W_BOT;
            else wst <= w_xp0 != 0 ? W_LPAD : (w_xs != 0 ? W_DATA : W_RPAD);
          end else w_x <= w_x + 1'b1;
        end
        W_TOK: begin
          if (w_tokd != 0) w_tokd <= w_tokd - 1'b1;   // the registered SRAM writes land first
          else if (!w_push) wst <= W_IDLE;
          else if (!l2g_tvalid) l2g_tvalid <= 1'b1;
          else if (l2g_tready) begin l2g_tvalid <= 1'b0; wst <= W_IDLE; end
        end
        default: wst <= W_IDLE;
      endcase
    end
  end
endmodule
