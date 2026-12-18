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
// #### JO added (2026-12-04, docs/evta_gemm_2clk.md §9, Makefile LOAD2P=1): WP2 = 1 reads the weights through a second
// AXI port as well: the entries of a wgt LOAD go alternately to port 0 (even entries, counted from the instruction's
// first) and port 1 (odd), one 16-beat burst per entry, and the writer puts both streams into the SRAM at once:
// lane 0 (port 0) and lane 1 (port 1) each write beat k of their entry into bank k, at their own entry address
// (wgt_addr / wgt_we / wgt_din and wgt_addr1 / wgt_we1 / wgt_din1; a bank never gets both: lane 1 waits a cycle
// when both are at the same beat). inp LOADs stay on port 0. Tokens, order of instructions and SRAM contents as before.
//
// #### JO added (2026-12-11, docs/resnet50_optimization.md §5.10, Makefile INP2P=1): IP2 = 1 (with WP2) the inp LOADs' bursts too
// alternate over the two ports (burst 0 of an instruction on port 0, 1 on port 1, ...; a 2D LOAD of contiguous rows is one long row
// of 256-beat / 4 KB bursts, so per burst, not per row); the writer takes the bursts in that order, switching port after each
// rlast. One inp write lane as before (16 B a cycle); the two ports' reads are in flight together (one HP port ~5.1 GB/s).
//
// Instruction fields (VTAMemInsn of include/vta/hw_spec.h, memory_type 2 bits): opcode [2:0], pop_next_dep [4],
// push_next_dep [6], memory_type [8:7], sram_base [24:9], dram_base [56:25], y_size [79:64], x_size [95:80],
// x_stride [111:96], y_pad_0 [115:112], y_pad_1 [119:116], x_pad_0 [123:120], x_pad_1 [127:124].
`timescale 1ns / 1ps
module load_dma #(
  parameter integer MAX_OUT = 16,        // read bursts in flight
  parameter integer TOK_DELAY = 0,       // cycles between the last SRAM write and the l2g token (registered SRAM ports)
  parameter [3:0] AXI_CACHE = 4'b0011,
  parameter [2:0] AXI_PROT = 3'b000,
  parameter integer WP2 = 0,             // 1: wgt LOADs over two read ports (see above)
  //#### JO added (2026-12-08, docs/evta_gemm_2clk.md §10.10): WCLIP = 1 writes every weight byte -128 (0x80) as -127 (0x81): the
  //#### packed 32 x 32 GEMM (gemm_sa PK) needs weights in -127..127; done here the runtime does not touch the weights
  parameter integer WCLIP = 0,
  parameter integer IP2 = 0              // #### JO added (2026-12-11): 1 (with WP2): inp bursts alternate over the two ports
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
  // second AXI4 read port (WP2; else unused: arvalid1 0, rready1 0)
  output reg  [31:0]   araddr1,
  output reg  [7:0]    arlen1,
  output reg           arvalid1,
  input  wire          arready1,
  input  wire [127:0]  rdata1,
  input  wire          rvalid1,
  input  wire          rlast1,
  output wire          rready1,
  // SRAM write ports: inp (128 bits) and 16 wgt banks (128 bits each, bank k = beat k of a 256-byte entry)
  output reg  [15:0]   inp_addr,     // entry index
  output reg           inp_we,
  output reg  [127:0]  inp_din,
  output reg  [15:0]   wgt_addr,     // entry index, the same for all banks
  output reg  [15:0]   wgt_we,       // one bit per bank
  output reg  [127:0]  wgt_din,
  // second wgt write lane (WP2): bank k written from lane 1 when wgt_we1[k]
  output reg  [15:0]   wgt_addr1,
  output reg  [15:0]   wgt_we1,
  output reg  [127:0]  wgt_din1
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
  //#### JO added (2026-12-08, WCLIP): a weight beat with each byte 0x80 made 0x81
  function automatic [127:0] wclip(input [127:0] d);
    integer b;
    begin
      wclip = d;
      if (WCLIP != 0)
        for (b = 0; b < 16; b = b + 1)
          if (d[8*b +: 8] == 8'h80) wclip[8*b +: 8] = 8'h81;
    end
  endfunction
  wire        i_wgt  = i_mem == MEM_WGT;
  reg  [15:0] row;               // rows issued
  reg  [31:0] row_addr;          // byte address of the current row
  reg  [31:0] row_step;          // bytes between rows
  reg  [31:0] cur;               // byte address of the next burst
  reg  [20:0] rem;               // beats left in the row
  reg  [20:0] row_beats;
  reg  [5:0]  inflight;          // bursts issued, last beat not yet received
  reg  [5:0]  inflight1;         // the same on port 1 (WP2)
  reg  [8:0]  ilen;              // beats of the burst being issued
  reg         pt;                // WP2: port of the next wgt entry
  wire w2 = WP2 != 0 && i_wgt;   // this instruction's entries alternate over the two ports
  wire i2 = IP2 != 0 && WP2 != 0 && i_mem == MEM_INP;   // #### JO added (2026-12-11): its bursts alternate
  wire r_done = rvalid && rready && rlast;
  wire r_done1 = rvalid1 && rready1 && rlast1;
  wire [12:0] to4k = 13'd4096 - {1'b0, cur[11:0]};
  wire [8:0]  max4k = to4k[12:4];              // beats to the 4 KB boundary (1..256)
  wire [8:0]  blen = (rem < {12'd0, max4k}) ? rem[8:0] : max4k;
  wire can_issue0 = inflight < MAX_OUT || (inflight == MAX_OUT && r_done);
  wire can_issue1 = inflight1 < MAX_OUT || (inflight1 == MAX_OUT && r_done1);
  wire can_issue = ((w2 || i2) && pt) ? can_issue1 : can_issue0;   //#### JO: i2 (2026-12-11)

  always @(posedge clk) begin
    if (!rstn) begin
      ist <= I_IDLE; insn_tready <= 1'b0; g2l_tready <= 1'b0; arvalid <= 1'b0; arvalid1 <= 1'b0; cq_push <= 1'b0;
      inflight <= 0; inflight1 <= 0; row <= 0; pt <= 1'b0;
    end else begin
      insn_tready <= 1'b0; g2l_tready <= 1'b0; cq_push <= 1'b0;
      // bursts in flight
      inflight <= inflight + (arvalid && arready ? 6'd1 : 6'd0) - (r_done ? 6'd1 : 6'd0);
      inflight1 <= inflight1 + (arvalid1 && arready1 ? 6'd1 : 6'd0) - (r_done1 ? 6'd1 : 6'd0);
      case (ist)
        I_IDLE: if (insn_tvalid && !insn_tready) begin
          ins <= insn_tdata; insn_tready <= 1'b1; ist <= I_POP;
        end
        I_POP: if (!i_pop) ist <= I_CMD;
               else if (g2l_tvalid && !g2l_tready) begin g2l_tready <= 1'b1; ist <= I_CMD; end
        I_CMD: if (!cq_full && !cq_push) begin
          cq_in <= {i_push, i_mem, i_sram, i_ys, i_xs, i_pads}; cq_push <= 1'b1;
          row <= 0; pt <= 1'b0;
          row_addr <= i_wgt ? wgt_base + {i_dram[23:0], 8'd0} : inp_base + {i_dram[27:0], 4'd0};
          row_step <= i_wgt ? {8'd0, i_xst, 8'd0} : {12'd0, i_xst, 4'd0};
          row_beats <= i_wgt ? {1'b0, i_xs, 4'd0} : {5'd0, i_xs};
          ist <= ((i_mem == MEM_WGT || i_mem == MEM_INP) && i_ys != 0 && i_xs != 0) ? I_ROW : I_IDLE;
        end
        I_ROW: begin   // start a row
          cur <= row_addr; rem <= row_beats; ist <= I_AR;
        end
        I_AR: begin
          if (arvalid || arvalid1) begin
            if ((arvalid && arready) || (arvalid1 && arready1)) begin
              arvalid <= 1'b0; arvalid1 <= 1'b0;
              cur <= cur + {19'd0, ilen, 4'd0};
              if (w2 || i2) pt <= !pt;   //#### JO: i2 (2026-12-11)
              if (rem == 0) begin   // that was the row's last burst
                row <= row + 1'b1;
                row_addr <= row_addr + row_step;
                ist <= (row + 1'b1 == i_ys) ? I_IDLE : I_ROW;
              end
            end
          end else if (can_issue) begin
            if (w2) begin   // one entry (16 beats; 256-byte aligned, never across 4 KB) on port pt
              if (pt) begin araddr1 <= cur; arlen1 <= 8'd15; arvalid1 <= 1'b1; end
              else begin araddr <= cur; arlen <= 8'd15; arvalid <= 1'b1; end
              ilen <= 9'd16; rem <= rem - 21'd16;
            end else begin
              //#### JO changed (2026-12-11): i2: on port pt
              if (i2 && pt) begin araddr1 <= cur; arlen1 <= blen - 1'b1; arvalid1 <= 1'b1; end
              else begin araddr <= cur; arlen <= blen - 1'b1; arvalid <= 1'b1; end
              ilen <= blen;
              rem <= rem - blen;
            end
          end
        end
        default: ist <= I_IDLE;
      endcase
    end
  end

  // ------------------------------------------------------------------------------------------------ writer
  localparam [3:0] W_IDLE = 0, W_TOP = 1, W_LPAD = 2, W_DATA = 3, W_RPAD = 4, W_BOT = 5, W_TOK = 6, W_NEXT = 7,
                   W_W2 = 8, W_W2S = 9;   // WP2 wgt: both lanes (W_W2S: their first a0 / a1)
  reg [3:0]  wst;
  reg        w_push; reg [1:0] w_mem;
  reg [15:0] w_ys, w_xs;
  reg [3:0]  w_yp0, w_yp1, w_xp0, w_xp1;
  reg [15:0] w_row, w_y, w_x;    // data row, pad row, position in the row
  //#### JO added (2026-12-18, docs/evta_resource_shrink.md 7.8, _tcf at 403 MHz: w_x -> (w_x + 1 == limit) -> w_x reset was -0.009 ns):
  //#### w_x1 = w_x + 1 and w_row1 = w_row + 1 kept as registers, so the end-of-row / end-of-instruction compares have no adder.
  //#### Before: every compare was "w_x + 1'b1 == <limit>" / "w_row + 1'b1 == w_ys" and the counters "<= w_x + 1'b1".
  reg [16:0] w_x1, w_row1;
  reg [15:0] w_sram;             // next entry
  reg [3:0]  w_beat;             // wgt beat in the entry
  reg [2:0]  w_tokd;             // TOK_DELAY countdown
  //#### JO changed (2026-12-05, docs/evta_gemm_2clk.md §10.1, 400 MHz): w_width registered (set in W_NEXT, before any state uses it)
  reg  [16:0] w_width;
  wire w_inp = w_mem == MEM_INP;
  // WP2 lanes: entry n0 (even) / n1 (odd) of the instruction, beat k0 / k1 in it
  reg [31:0] w_tot;              // entries of the instruction (ys x xs)
  reg [31:0] n0, n1;
  reg [3:0]  k0, k1;
  //#### JO changed (2026-12-05, 400 MHz: n0 < w_tot -> rready -> rbeat was -0.22 ns): a0 / a1 registers. n0 / n1 change at most once
  //#### per 16 beats, so a0nx / a1nx (n + 2 < w_tot, one cycle behind n) are current when the next entry ends; W_W2S sets the first values
  reg a0 = 1'b0, a1 = 1'b0, a0nx = 1'b0, a1nx = 1'b0;
  always @(posedge clk) begin a0nx <= n0 + 2 < w_tot; a1nx <= n1 + 2 < w_tot; end
  //#### JO added (2026-12-11, IP2): isel = the port of the inp burst the writer takes now (0 at an instruction's start, flips at rlast)
  reg isel = 1'b0;
  wire i2w = IP2 != 0 && WP2 != 0 && w_inp;
  //assign rready = (wst == W_DATA) || (wst == W_W2 && a0);
  //assign rready1 = WP2 != 0 && wst == W_W2 && a1 && !(a0 && rvalid && k0 == k1);   // same bank: lane 0 first
  assign rready = (wst == W_DATA && !(i2w && isel)) || (wst == W_W2 && a0);
  assign rready1 = WP2 != 0 && ((wst == W_W2 && a1 && !(a0 && rvalid && k0 == k1)) ||   // same bank: lane 0 first
                                (wst == W_DATA && i2w && isel));
  wire rbeat = rvalid && rready;
  wire rbeat1 = rvalid1 && rready1;
  wire           dsel  = i2w && isel;   // W_DATA: the beat from port 1
  wire           dbeat = dsel ? rbeat1 : rbeat;
  wire [127:0]   ddata = dsel ? rdata1 : rdata;
  wire           dlast = dsel ? rlast1 : rlast;

  always @(posedge clk) begin
    if (!rstn) begin
      wst <= W_IDLE; inp_we <= 1'b0; wgt_we <= 16'd0; wgt_we1 <= 16'd0; l2g_tvalid <= 1'b0; cq_pop <= 1'b0;
    end else begin
      inp_we <= 1'b0; wgt_we <= 16'd0; wgt_we1 <= 16'd0; cq_pop <= 1'b0;
      case (wst)
        W_IDLE: if (!cq_empty && !cq_pop) begin
          {w_push, w_mem, w_sram, w_ys, w_xs, w_xp1, w_xp0, w_yp1, w_yp0} <= cq_out;
          cq_pop <= 1'b1; wst <= W_NEXT; w_y <= 0; w_x <= 0; w_x1 <= 17'd1; w_row <= 0; w_row1 <= 17'd1; w_beat <= 0; w_tokd <= TOK_DELAY; isel <= 1'b0;
          n0 <= 0; n1 <= 1; k0 <= 0; k1 <= 0; a0 <= 1'b0; a1 <= 1'b0;
        end
        W_NEXT: begin   // first phase of the instruction
          w_tot <= w_ys * w_xs;
          w_width <= w_xp0 + w_xs + w_xp1;
          if (w_mem == MEM_WGT) wst <= (w_ys != 0 && w_xs != 0) ? (WP2 != 0 ? W_W2S : W_DATA) : W_TOK;
          else if (w_inp) wst <= w_yp0 != 0 ? W_TOP : (w_ys != 0 ? (w_xp0 != 0 ? W_LPAD : (w_xs != 0 ? W_DATA :
                                 (w_xp1 != 0 ? W_RPAD : W_BOT))) : W_BOT);
          else wst <= W_TOK;
        end
        W_TOP, W_BOT: begin   // whole zero rows
          if ((wst == W_TOP ? w_yp0 : w_yp1) == 0 || w_width == 0) begin
            w_y <= 0; w_x <= 0; w_x1 <= 17'd1;
            if (wst == W_TOP) wst <= w_ys != 0 ? (w_xp0 != 0 ? W_LPAD : (w_xs != 0 ? W_DATA : (w_xp1 != 0 ? W_RPAD : W_BOT)))
                                               : W_BOT;
            else wst <= W_TOK;
          end else begin
            inp_addr <= w_sram; inp_din <= 128'd0; inp_we <= 1'b1; w_sram <= w_sram + 1'b1;
            if (w_x1 == w_width) begin
              w_x <= 0; w_x1 <= 17'd1;
              if (w_y + 1'b1 == (wst == W_TOP ? w_yp0 : w_yp1)) begin
                w_y <= 0;
                if (wst == W_TOP) wst <= w_ys != 0 ? (w_xp0 != 0 ? W_LPAD : (w_xs != 0 ? W_DATA : (w_xp1 != 0 ? W_RPAD : W_BOT)))
                                                   : W_BOT;
                else wst <= W_TOK;
              end else w_y <= w_y + 1'b1;
            end else begin w_x <= w_x1[15:0]; w_x1 <= w_x1 + 1'b1; end
          end
        end
        W_LPAD: begin
          inp_addr <= w_sram; inp_din <= 128'd0; inp_we <= 1'b1; w_sram <= w_sram + 1'b1;
          if (w_x1 == w_xp0) begin w_x <= 0; w_x1 <= 17'd1; wst <= w_xs != 0 ? W_DATA : (w_xp1 != 0 ? W_RPAD : W_BOT); end
          else begin w_x <= w_x1[15:0]; w_x1 <= w_x1 + 1'b1; end
          if (w_x1 == w_xp0 && w_xs == 0 && w_xp1 == 0) begin   // row done (no data, no right pad)
            w_row <= w_row1[15:0]; w_row1 <= w_row1 + 1'b1;
            wst <= (w_row1 == w_ys) ? W_BOT : W_LPAD;
          end
        end
        W_DATA: if (dbeat) begin   //#### JO: dbeat / ddata (2026-12-11, IP2; rbeat / rdata without it)
          if (i2w && dlast) isel <= !isel;
          if (w_inp) begin
            inp_addr <= w_sram; inp_din <= ddata; inp_we <= 1'b1; w_sram <= w_sram + 1'b1;
          end else begin
            wgt_addr <= w_sram; wgt_din <= wclip(rdata); wgt_we <= 16'd1 << w_beat; w_beat <= w_beat + 1'b1;
            if (w_beat == 4'd15) w_sram <= w_sram + 1'b1;
          end
          if (!w_inp && w_beat != 4'd15) ;   // more beats of this wgt entry
          else if (w_x1 == w_xs) begin   // last entry of the row
            w_x <= 0; w_x1 <= 17'd1;
            if (w_inp && w_xp1 != 0) wst <= W_RPAD;
            else begin
              w_row <= w_row1[15:0]; w_row1 <= w_row1 + 1'b1;
              if (w_row1 == w_ys) wst <= w_inp ? W_BOT : W_TOK;
              else wst <= (w_inp && w_xp0 != 0) ? W_LPAD : W_DATA;
            end
          end else begin w_x <= w_x1[15:0]; w_x1 <= w_x1 + 1'b1; end
        end
        W_W2S: begin a0 <= 1'b1; a1 <= w_tot > 1; wst <= W_W2; end   // w_tot is set now
        W_W2: begin   // WP2 wgt: lane 0 from port 0, lane 1 from port 1, until both have written their entries
          if (rbeat) begin
            wgt_addr <= w_sram + n0[15:0]; wgt_din <= wclip(rdata); wgt_we <= 16'd1 << k0; k0 <= k0 + 1'b1;
            if (k0 == 4'd15) begin n0 <= n0 + 2; a0 <= a0nx; end
          end
          if (rbeat1) begin
            wgt_addr1 <= w_sram + n1[15:0]; wgt_din1 <= wclip(rdata1); wgt_we1 <= 16'd1 << k1; k1 <= k1 + 1'b1;
            if (k1 == 4'd15) begin n1 <= n1 + 2; a1 <= a1nx; end
          end
          if (!a0 && !a1) wst <= W_TOK;
        end
        W_RPAD: begin
          inp_addr <= w_sram; inp_din <= 128'd0; inp_we <= 1'b1; w_sram <= w_sram + 1'b1;
          if (w_x1 == w_xp1) begin
            w_x <= 0; w_x1 <= 17'd1; w_row <= w_row1[15:0]; w_row1 <= w_row1 + 1'b1;
            if (w_row1 == w_ys) wst <= W_BOT;
            else wst <= w_xp0 != 0 ? W_LPAD : (w_xs != 0 ? W_DATA : W_RPAD);
          end else begin w_x <= w_x1[15:0]; w_x1 <= w_x1 + 1'b1; end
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
