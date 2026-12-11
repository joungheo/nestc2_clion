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
//
// #### JO added (2026-12-11, docs/resnet50_optimization.md §5.13, Makefile STRES=1 -> RES = 1, "_sr"): the residual add in the
// store. An instruction with r_en reads, for every write burst, the same beats of a residual tensor (an AR burst on the read
// channel at the same offsets from r_dram) and writes per byte, v the out_mem int8 and r the residual int8:
//   s = (v << shlV) + (r << shlT);  y = clip((s + round) >> shift, lo, hi)          (round 1: 2^(shift-1), 2: and - 1 if s < 0)
//   z = clip(m2 ? (y + 2^(q2-1)) >> q2 : y << q2, a2, b2)                            (q2 0: no rounding)
// what vtalib's residual epilogue (conv_kernel: identity GEMM with rq, or the ALU ADD / SHR / MAX / MIN steps) computed in acc.
// Fields in the pad bits of VTAMemInsn: r_dram [159:128] (16-byte entries from out_base, as dram_base), r_en [192],
// shlV [195:193], shlT [198:196], round [200:199], shift [204:201], lo [212:205], hi [220:213], m2 [221], q2 [224:222],
// a2 [232:225], b2 [240:233]. Bursts end at 4 KB of either address. The read data comes back before the write of the same
// addresses can (its W beats need it), so the residual may be the output itself.
`timescale 1ns / 1ps
module store_dma #(
  parameter integer MAX_OUT = 16,        // write bursts in flight (AW issued, B not yet)
  parameter integer RD_LAT = 1,          // out_mem read latency (1 or 2)
  parameter integer RES = 0,             // #### JO added (2026-12-11): the residual add (read channel used)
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
  // #### JO added (2026-12-11, RES): AXI4 read (128 bits) of the residual
  output reg  [31:0]   araddr,
  output reg  [7:0]    arlen,
  output reg           arvalid,
  input  wire          arready,
  input  wire [127:0]  rdata,
  input  wire          rvalid,
  output wire          rready,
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
  wire [31:0] i_rdram = ins[159:128];
  wire        i_ren  = (RES != 0) && ins[192];
  wire [47:0] i_rpar = ins[240:193];   // shlV .. b2
  reg  [15:0] row;
  reg  [31:0] row_addr, cur;
  reg  [31:0] rrow_addr, rcur;     // #### JO (2026-12-11, RES): the residual's
  reg  [15:0] sram;                // next out_mem entry
  reg  [16:0] rem;                 // beats left in the row
  reg  [31:0] issued;              // bursts issued since reset
  reg  [31:0] answered;            // write responses since reset
  wire [31:0] inflight = issued - answered;
  wire [12:0] to4k = 13'd4096 - {1'b0, cur[11:0]};
  wire [8:0]  max4k = to4k[12:4];
  wire [12:0] rto4k = 13'd4096 - {1'b0, rcur[11:0]};
  wire [8:0]  rmax4k = i_ren ? rto4k[12:4] : 9'd256;
  wire [8:0]  m4k = (rmax4k < max4k) ? rmax4k : max4k;
  //#### JO (2026-12-11, RES): the 4 KB limits registered (m4k_r, valid with m_ok the cycle after cur / rcur change): the two
  //#### limits, their min, the compare with rem and rem's update in one cycle were -0.69 ns at 403 MHz
  reg  [8:0]  m4k_r; reg m_ok;
  wire [8:0]  blen = (rem < {8'd0, m4k_r}) ? rem[8:0] : m4k_r;
  reg         busy;                // AW (and AR) of a burst out, not yet all taken
  wire        aw_ok = !awvalid || awready;
  wire        ar_ok = !arvalid || arready;

  // burst descriptors to the W engine {ren, rpar, sram start, len - 1}
  reg [72:0] dq [0:15]; reg [4:0] dq_wp, dq_rp;
  wire [4:0] dq_cnt = dq_wp - dq_rp;
  // token entries to the B engine {bursts issued at the end of the instruction, push}
  reg [32:0] tq [0:15]; reg [4:0] tq_wp, tq_rp;
  wire [4:0] tq_cnt = tq_wp - tq_rp;

  always @(posedge clk) begin
    if (!rstn) begin
      ist <= I_IDLE; insn_tready <= 1'b0; g2s_tready <= 1'b0; awvalid <= 1'b0; arvalid <= 1'b0; busy <= 1'b0;
      issued <= 0; dq_wp <= 0; tq_wp <= 0; m_ok <= 1'b0;
    end else begin
      insn_tready <= 1'b0; g2s_tready <= 1'b0;
      m4k_r <= m4k; m_ok <= 1'b1;   // cleared below where cur / rcur change
      case (ist)
        I_IDLE: if (insn_tvalid && !insn_tready) begin ins <= insn_tdata; insn_tready <= 1'b1; ist <= I_POP; end
        I_POP: if (!i_pop) ist <= I_CMD;
               else if (g2s_tvalid && !g2s_tready) begin g2s_tready <= 1'b1; ist <= I_CMD; end
        I_CMD: begin
          row <= 0; row_addr <= out_base + {i_dram[27:0], 4'd0}; rrow_addr <= out_base + {i_rdram[27:0], 4'd0};
          sram <= i_sram;
          ist <= (i_ys != 0 && i_xs != 0) ? I_ROW : I_TOK;
        end
        I_ROW: begin cur <= row_addr; rcur <= rrow_addr; rem <= {1'b0, i_xs}; ist <= I_AW; m_ok <= 1'b0; end
        I_AW: begin
          if (busy) begin
            if (awvalid && awready) awvalid <= 1'b0;
            if (arvalid && arready) arvalid <= 1'b0;
            if (aw_ok && ar_ok) begin
              busy <= 1'b0; issued <= issued + 1'b1;
              dq[dq_wp[3:0]] <= {i_ren, i_rpar, sram, awlen}; dq_wp <= dq_wp + 1'b1;
              sram <= sram + {7'd0, awlen} + 16'd1;
              cur <= cur + {20'd0, awlen, 4'd0} + 32'd16;
              rcur <= rcur + {20'd0, awlen, 4'd0} + 32'd16; m_ok <= 1'b0;
              if (rem == 0) begin
                row <= row + 1'b1; row_addr <= row_addr + {12'd0, i_xst, 4'd0}; rrow_addr <= rrow_addr + {12'd0, i_xst, 4'd0};
                ist <= (row + 1'b1 == i_ys) ? I_TOK : I_ROW;
              end
            end
          end else if (m_ok && inflight < MAX_OUT && dq_cnt < 5'd15) begin
            awaddr <= cur; awlen <= blen - 1'b1; awvalid <= 1'b1; rem <= rem - blen;
            araddr <= rcur; arlen <= blen - 1'b1; arvalid <= i_ren; busy <= 1'b1;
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
  // into a FIFO of 8, W from its head (RES: through the residual add first)
  reg [15:0] w_sram; reg [7:0] w_left; reg w_busy; reg w_ren; reg [47:0] w_rpar;
  localparam integer P = RD_LAT + 1;
  reg [P-1:0] rd_v, rd_l;
  reg [128:0] fq [0:7]; reg [3:0] fq_wp, fq_rp;
  reg [48:0]  fp [0:7];                            // {ren, rpar} of each fq entry (RES)
  reg [48:0]  rd_p [0:P-1];
  wire [3:0] fq_cnt = fq_wp - fq_rp;
  reg [2:0] rd_n;                                  // reads in the pipeline
  wire fq_pop;
  wire can_read = w_busy && ({1'b0, fq_cnt} + rd_n) < 4'd7;
  integer k;
  always @(posedge clk) begin
    if (!rstn) begin
      w_busy <= 1'b0; dq_rp <= 0; fq_wp <= 0; fq_rp <= 0; rd_v <= 0; rd_n <= 0; out_en <= 1'b0;
    end else begin
      out_en <= 1'b0;
      if (!w_busy && dq_cnt != 0) begin
        {w_ren, w_rpar, w_sram, w_left} <= dq[dq_rp[3:0]]; dq_rp <= dq_rp + 1'b1; w_busy <= 1'b1;
      end
      // read pipeline
      rd_v <= {rd_v, can_read}; rd_l <= {rd_l, can_read && w_left == 0};
      rd_p[0] <= {w_ren, w_rpar};
      for (k = 1; k < P; k = k + 1) rd_p[k] <= rd_p[k - 1];
      if (can_read) begin
        out_addr <= w_sram; out_en <= 1'b1; w_sram <= w_sram + 1'b1;
        if (w_left == 0) w_busy <= 1'b0; else w_left <= w_left - 1'b1;
      end
      if (rd_v[P-1]) begin
        fq[fq_wp[2:0]] <= {rd_l[P-1], out_dout}; fp[fq_wp[2:0]] <= rd_p[P-1]; fq_wp <= fq_wp + 1'b1;
      end
      rd_n <= rd_n + (can_read ? 3'd1 : 3'd0) - (rd_v[P-1] ? 3'd1 : 3'd0);
      if (fq_pop) fq_rp <= fq_rp + 1'b1;
    end
  end

  generate if (RES == 0) begin : g_plain
    assign fq_pop = wvalid && wready;
    assign wvalid = fq_cnt != 0;
    assign wdata = fq[fq_rp[2:0]][127:0];
    assign wlast = fq[fq_rp[2:0]][128];
    assign rready = 1'b1;   // arvalid stays 0 (i_ren 0)
  end else begin : g_res
    // residual beats from R, in the order of the AR bursts (= of the descriptors with ren)
    //#### JO (2026-12-11): counts as registers (rf_n: entries; occ: cq entries + beats in the stages), not pointer differences
    //#### (rf_wp -> rf_cnt -> rready / fq_pop was -0.45 ns); rready from rf_n of the cycle before, so at most 13 of 16 entries
    reg [127:0] rf [0:15]; reg [3:0] rf_wp, rf_rp; reg [4:0] rf_n;
    assign rready = rf_n < 5'd12;
    // the add: S stages after the pop of fq (and rf), into cq (16 entries) that feeds W
    localparam integer S = 6;
    reg [128:0] cq [0:15]; reg [3:0] cq_wp, cq_rp; reg [4:0] cq_n, occ;
    reg [S-1:0] pv;                                 // a beat in stage i
    wire [48:0] hp = fp[fq_rp[2:0]];
    wire h_ren = hp[48];
    assign fq_pop = fq_cnt != 0 && (!h_ren || rf_n != 0) && occ < 5'd15;
    assign wvalid = cq_n != 0;
    assign wdata = cq[cq_rp];
    assign wlast = cq[cq_rp][128];
    // per stage: the beat's flags and parameters
    reg [S-1:0] p_last, p_ren;
    reg [47:0] p_par [0:S-1];
    // per lane values
    reg signed [16:0] s1 [0:15];                    // S1: (v << shlV) + (r << shlT)
    reg signed [17:0] s2 [0:15];                    // S2: + round
    reg signed [17:0] s3 [0:15];                    // S3: >> shift
    reg signed [7:0]  s4 [0:15];                    // S4: clip lo, hi
    reg signed [15:0] s5 [0:15];                    // S5: << q2 or (+ 2^(q2-1)) >> q2
    reg signed [7:0]  s6 [0:15];                    // S6: clip a2, b2
    reg [7:0] pass [0:S-2][0:15];                   // the out byte, for a beat without ren
    wire [127:0] hv = fq[fq_rp[2:0]][127:0];
    wire [127:0] hr = rf[rf_rp];
    integer l, st;
    always @(posedge clk) begin
      if (!rstn) begin
        rf_wp <= 0; rf_rp <= 0; rf_n <= 0; cq_wp <= 0; cq_rp <= 0; cq_n <= 0; occ <= 0; pv <= 0;
      end else begin
        if (rvalid && rready) begin rf[rf_wp] <= rdata; rf_wp <= rf_wp + 1'b1; end
        if (fq_pop && h_ren) rf_rp <= rf_rp + 1'b1;
        rf_n <= rf_n + ((rvalid && rready) ? 5'd1 : 5'd0) - ((fq_pop && h_ren) ? 5'd1 : 5'd0);
        pv <= {pv[S-2:0], fq_pop};
        if (wvalid && wready) cq_rp <= cq_rp + 1'b1;
        cq_n <= cq_n + (pv[S-1] ? 5'd1 : 5'd0) - ((wvalid && wready) ? 5'd1 : 5'd0);
        occ <= occ + (fq_pop ? 5'd1 : 5'd0) - ((wvalid && wready) ? 5'd1 : 5'd0);
        if (pv[S-1]) begin
          cq[cq_wp] <= {p_last[S-1], s6[15], s6[14], s6[13], s6[12], s6[11], s6[10], s6[9], s6[8], s6[7], s6[6], s6[5],
                             s6[4], s6[3], s6[2], s6[1], s6[0]};
          cq_wp <= cq_wp + 1'b1;
        end
      end
      // the data path (no reset)
      p_last <= {p_last[S-2:0], fq[fq_rp[2:0]][128]};
      p_ren <= {p_ren[S-2:0], h_ren};
      p_par[0] <= hp[47:0];
      for (st = 1; st < S; st = st + 1) p_par[st] <= p_par[st - 1];
      for (l = 0; l < 16; l = l + 1) begin
        // S1
        s1[l] <= ($signed({{9{hv[8*l+7]}}, hv[8*l +: 8]}) <<< hp[2:0]) + ($signed({{9{hr[8*l+7]}}, hr[8*l +: 8]}) <<< hp[5:3]);
        pass[0][l] <= hv[8*l +: 8];
        // S2: round (p_par[0]: round [7:6], shift [11:8])
        s2[l] <= s1[l] + ((p_par[0][7:6] != 2'd0 && p_par[0][11:8] != 4'd0) ?
                          ($signed(18'd1 <<< (p_par[0][11:8] - 1'b1)) - ((p_par[0][7:6] == 2'd2 && s1[l] < 0) ? 18'sd1 : 18'sd0)) :
                          18'sd0);
        pass[1][l] <= pass[0][l];
        // S3
        s3[l] <= s2[l] >>> p_par[1][11:8];
        pass[2][l] <= pass[1][l];
        // S4: lo [19:12], hi [27:20]
        s4[l] <= (s3[l] < $signed(p_par[2][19:12])) ? $signed(p_par[2][19:12]) :
                 (s3[l] > $signed(p_par[2][27:20])) ? $signed(p_par[2][27:20]) : s3[l][7:0];
        pass[3][l] <= pass[2][l];
        // S5: m2 [28], q2 [31:29]
        s5[l] <= p_par[3][28] ? (($signed({{8{s4[l][7]}}, s4[l]}) +
                                  (p_par[3][31:29] != 3'd0 ? $signed(16'd1 <<< (p_par[3][31:29] - 1'b1)) : 16'sd0)) >>> p_par[3][31:29])
                              : ($signed({{8{s4[l][7]}}, s4[l]}) <<< p_par[3][31:29]);
        pass[4][l] <= pass[3][l];
        // S6: a2 [39:32], b2 [47:40]; a beat without ren: the out byte
        s6[l] <= !p_ren[4] ? pass[4][l] :
                 (s5[l] < $signed(p_par[4][39:32])) ? $signed(p_par[4][39:32]) :
                 (s5[l] > $signed(p_par[4][47:40])) ? $signed(p_par[4][47:40]) : s5[l][7:0];
      end
    end
  end endgenerate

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
