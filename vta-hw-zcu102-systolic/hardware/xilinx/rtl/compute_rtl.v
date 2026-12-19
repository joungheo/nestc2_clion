// #### JO added (2026-12-18, docs/evta_resource_shrink.md 10): compute in RTL, for the single EVTA configuration of today
// (Makefile SYSTOLIC=1 ALUMUL=1 RQACC=1 DWU=1 GEMM=2clka OPG=1 BFOLD=1: the GEMM is gemm_2clka, compute only passes the
// instruction on). It replaces the HLS compute (vta.cc compute(), 20.1k LUT, of which 88 % are two 16-lane ALU data paths, one per
// HLS loop) with the same behaviour on the same pins:
//   instruction: pop the l2g / s2g tokens asked for, then by opcode
//     GEMM   -> the 168-bit word of vta.cc gemm_2clk_issue() to gemm_2clka (nothing sent, own token pushes, if it has no step)
//     LOAD   -> uop: DRAM words into the ALU's uop memory (the low 24 bits) and gemm_2clka's uop memory (64 bits)
//               acc: load_pad_2d() of vta.cc: zero entries for the pads, four 128-bit beats per entry
//     ALU    -> MIN / MAX / ADD / SHR over two entries or an entry and the immediate, MUL by the immediate, requantize of the
//               int8 written to out, rq_acc (rtl/alu_lane.v: one 16-lane data path for both kinds of instruction)
//     FINISH -> done = 1
//     then its own g2l / g2s pushes (a GEMM's are pushed by gemm_2clka with its last step)
//   GEMM instructions in gemm_2clka are counted (sa_out); every instruction but a GEMM and a token-free uop LOAD outside the
//   uop range in use waits until all are done, as the HLS compute.
// acc / out go through gemm_2clka's bridge exactly as the HLS compute's BRAM ports did (read latency LH with the output
// pipeline moving only on EN cycles): here all reads are on port B with EN held over an ALU instruction, the ALU's writes and
// an acc LOAD's zero entries (512 bit) on port A; an acc LOAD's data on port B, one 128-bit AXI beat = four lanes per write
// (the write the bridge's narrow B path, gemm_2clka BN, was made for). The data of a read presented in cycle c is on
// acc_b_dout in cycle c + LH.
// ALU order: a step's write is presented LH + 5 cycles (MUL: + 7) after its dst read.
//#### JO changed (2026-12-19): the first version asked the program not to read an entry written by the 16 steps before; now a
//#### slot that would do so is held until the write is out (m4 / stall4 below), so any program is right. The window of 16
//#### slots is NCH = LH + LL + 2 (16 with LH = 9); hz3 / m4 are NCH bits wide since 2026-12-19.
// With SHARE = 1 an SHR instruction must have rq_shift 0 (alu_lane.v); the block design uses SHARE = 0 (compute_rtl_bd.v).
// AXI reads: INCR bursts of at most 16 beats that do not cross 4 KB (what rtl/axi_thin.v was written for).
`timescale 1ns / 1ps

// requests the bursts of one transfer: beats of 2^LB bytes from addr
module crtl_rd #(parameter LB = 3) (
  input  wire        clk, rst,
  input  wire        start,
  input  wire [31:0] addr,
  input  wire [17:0] beats,
  output reg  [31:0] araddr,
  output reg  [7:0]  arlen,
  output reg         arvalid,
  input  wire        arready
);
  reg [31:0] a; reg [17:0] rem; reg act = 1'b0, nv = 1'b0; reg [4:0] n_r;
  wire [12-LB:0] tob = {1'b1, {(12-LB){1'b0}}} - {1'b0, a[11:LB]};      // beats to the 4 KB boundary
  wire [4:0] n0 = rem > 18'd16 ? 5'd16 : rem[4:0];
  wire [4:0] n = tob < n0 ? tob[4:0] : n0;
  always @(posedge clk) begin
    if (rst) begin act <= 1'b0; nv <= 1'b0; arvalid <= 1'b0; end
    else begin
      if (arvalid && arready) arvalid <= 1'b0;
      if (start) begin a <= addr; rem <= beats; act <= beats != 0; nv <= 1'b0; end
      else if (act && !nv) begin n_r <= n; nv <= 1'b1; end
      else if (act && nv && (!arvalid || arready)) begin
        araddr <= a; arlen <= n_r - 1'b1; arvalid <= 1'b1;
        a <= a + ({27'd0, n_r} << LB); rem <= rem - n_r; act <= rem != n_r; nv <= 1'b0;
      end
    end
  end
endmodule

module compute_rtl #(
  parameter LH = 9,                 // acc read latency of gemm_2clka's bridge
  //parameter SHARE = 1,              // one shifter per lane (alu_lane.v)
  parameter SHARE = 0,              //#### JO changed (2026-12-19): the default is what the bitstream uses (compute_rtl_bd.v); 1 = one shifter per lane (alu_lane.v)
  parameter NOLEFT = 0,
  parameter UB = 168                // the instruction word to gemm_2clka (OPG + BFOLD)
) (
  input  wire         clk,
  input  wire         rstn,
  // control registers (the HLS map: 0x00 start, 0x18 done, 0x1c done written (clear on read), 0x20 uops, 0x28 biases)
  input  wire [5:0]   s_awaddr, input wire s_awvalid, output wire s_awready,
  input  wire [31:0]  s_wdata,  input wire s_wvalid,  output wire s_wready,
  output reg          s_bvalid = 1'b0, input wire s_bready,
  input  wire [5:0]   s_araddr, input wire s_arvalid, output wire s_arready,
  output reg  [31:0]  s_rdata,  output reg s_rvalid = 1'b0, input wire s_rready,
  // uops (64 bit) and acc / bias data (128 bit) from DRAM
  output wire [31:0]  u_araddr, output wire [7:0] u_arlen, output wire u_arvalid, input wire u_arready,
  input  wire [63:0]  u_rdata,  input wire u_rvalid, output wire u_rready,
  output wire [31:0]  d_araddr, output wire [7:0] d_arlen, output wire d_arvalid, input wire d_arready,
  input  wire [127:0] d_rdata,  input wire d_rvalid, output wire d_rready,
  // instruction and token queues
  input  wire [255:0] insn_tdata, input wire insn_tvalid, output wire insn_tready,
  input  wire         l2g_tvalid, output wire l2g_tready,
  input  wire         s2g_tvalid, output wire s2g_tready,
  output wire         g2l_tvalid, input wire g2l_tready,
  output wire         g2s_tvalid, input wire g2s_tready,
  // gemm_2clka
  output wire [UB-1:0] gemm_tdata, output wire gemm_tvalid, input wire gemm_tready,
  input  wire         done_tvalid, output wire done_tready,
  output reg          uop_en = 1'b0, output wire [7:0] uop_we, output reg [31:0] uop_addr, output reg [63:0] uop_din,
  output wire         acc_a_en, output wire [63:0] acc_a_we, output wire [31:0] acc_a_addr, output wire [511:0] acc_a_din,
  output wire         acc_b_en, output wire [63:0] acc_b_we, output wire [31:0] acc_b_addr, output wire [511:0] acc_b_din,
  input  wire [511:0] acc_b_dout,
  output wire         out_en, output wire [15:0] out_we, output wire [31:0] out_addr, output wire [127:0] out_din
);
  localparam LL = 5;                               // alu_lane latency (MUL: + 2)
  localparam NCH = LH + LL + 2;                    // the longest way from a read to its write (= LH + 7: m4 / hz3 above)
  wire rst = !rstn;

  // ---------------- control registers ----------------
  reg        run = 1'b0, done_o = 1'b0, done_vld = 1'b0;
  reg [31:0] uop_base = 0, bias_base = 0, done_i = 0;
  reg        aw_got = 1'b0, w_got = 1'b0; reg [5:0] aw_a; reg [31:0] w_d;
  assign s_awready = !aw_got && !s_bvalid;
  assign s_wready  = !w_got && !s_bvalid;
  assign s_arready = !s_rvalid;
  reg set_done, set_done_v;                        // from the instruction FSM
  always @(posedge clk) begin
    if (rst) begin run <= 1'b0; aw_got <= 1'b0; w_got <= 1'b0; s_bvalid <= 1'b0; s_rvalid <= 1'b0; done_o <= 1'b0; done_vld <= 1'b0; end
    else begin
      if (s_awvalid && s_awready) begin aw_got <= 1'b1; aw_a <= s_awaddr; end
      if (s_wvalid && s_wready) begin w_got <= 1'b1; w_d <= s_wdata; end
      if (aw_got && w_got) begin
        aw_got <= 1'b0; w_got <= 1'b0; s_bvalid <= 1'b1;
        case (aw_a[5:2])
          4'h0: if (w_d[0]) run <= 1'b1;
          4'h4: done_i <= w_d;
          4'h8: uop_base <= w_d;
          4'ha: bias_base <= w_d;
          default: ;
        endcase
      end
      if (s_bvalid && s_bready) s_bvalid <= 1'b0;
      if (s_rvalid && s_rready) s_rvalid <= 1'b0;
      if (s_arvalid && s_arready) begin
        s_rvalid <= 1'b1;
        case (s_araddr[5:2])
          4'h0: s_rdata <= {24'd0, run, 4'd0, !run, 1'b0, run};
          4'h4: s_rdata <= done_i;
          4'h6: s_rdata <= {31'd0, done_o};
          4'h7: begin s_rdata <= {31'd0, done_vld}; done_vld <= 1'b0; end
          4'h8: s_rdata <= uop_base;
          4'ha: s_rdata <= bias_base;
          default: s_rdata <= 32'd0;
        endcase
      end
      if (set_done_v) begin done_o <= set_done; done_vld <= 1'b1; end
    end
  end

  // ---------------- the instruction ----------------
  reg [255:0] ins;
  wire [2:0]  opc       = ins[2:0];
  wire        pop_prev  = ins[3], pop_next = ins[4], push_prev = ins[5], push_next = ins[6];
  // LOAD
  wire [1:0]  m_type    = ins[8:7];
  wire [15:0] m_sram    = ins[24:9];
  wire [31:0] m_dram    = ins[56:25];
  wire [15:0] m_ysize   = ins[79:64], m_xsize = ins[95:80], m_xstride = ins[111:96];
  wire [3:0]  m_ypad0   = ins[115:112], m_ypad1 = ins[119:116], m_xpad0 = ins[123:120], m_xpad1 = ins[127:124];
  // GEMM / ALU loops
  wire [12:0] i_ubgn    = ins[20:8];
  wire [13:0] i_uend    = ins[34:21];
  wire [13:0] i_iout    = ins[48:35], i_iin = ins[62:49];
  wire [11:0] i_dfo     = ins[75:64], i_dfi = ins[87:76], i_sfo = ins[99:88], i_sfi = ins[111:100];
  wire        i_any0    = i_iout != 0 && i_iin != 0 && i_uend > {1'b0, i_ubgn};
  reg         i_any;                                 // registered: ins is loaded two cycles before S_WAIT
  always @(posedge clk) i_any <= i_any0;
  // ALU
  wire [1:0]  a_opc     = ins[113:112];
  wire        a_imm_en  = ins[114];
  wire [15:0] a_imm     = ins[143:128];
  wire        a_rq_en   = ins[144];
  wire [1:0]  a_rq_rnd  = ins[146:145];
  wire [4:0]  a_rq_sh   = ins[151:147];
  wire [7:0]  a_rq_lo   = ins[159:152], a_rq_hi = ins[167:160];
  wire        a_mul     = a_imm_en && ins[169:168] == 2'd1 && a_opc == 2'd0 && !ins[171];   // vta.cc imm_mul
  wire        a_rq_acc  = ins[172] && a_imm_en;
  // the word to gemm_2clka (vta.cc gemm_2clk_issue)
  wire [167:0] gw = {ins[183:172], ins[168], ins[167], ins[6], ins[5], ins[166], ins[164:157], ins[156:149], ins[148:144],
                     ins[143:142], ins[141], ins[140], ins[7],
                     ins[138:128], ins[122:112], ins[111:100], ins[99:88], ins[87:76], ins[75:64], ins[62:49], ins[48:35],
                     ins[34:21], ins[20:8]};
  assign gemm_tdata = gw[UB-1:0];

  localparam [3:0] S_IDLE = 0, S_POPL = 1, S_POPS = 2, S_WAIT = 3, S_GEMM = 4, S_ULOAD = 5, S_ALOAD = 6, S_ALU = 7,
                   S_PUSHL = 8, S_PUSHS = 9;
  reg [3:0] st = S_IDLE;
  wire is_load = opc == 3'd0, is_gemm = opc == 3'd2, is_fin = opc == 3'd3, is_alu = opc == 3'd4;
  wire is_ul = is_load && m_type == 2'd0, is_al = is_load && m_type == 2'd3;

  // GEMM instructions in gemm_2clka and the uop range they use
  reg [15:0] sa_out = 0; reg [13:0] sa_ulo = 0, sa_uhi = 0; reg [1:0] quiet = 0;
  wire issue = st == S_GEMM && i_any && gemm_tready;
  assign gemm_tvalid = st == S_GEMM && i_any;
  assign done_tready = sa_out != 0;
  wire done_hs = done_tvalid && done_tready;
  wire sa_zero = sa_out == 0;
  wire [16:0] u_hi = {1'b0, m_sram} + {1'b0, m_xsize};
  reg  u_ok;   // a token-free uop LOAD that misses the uops in use
  always @(posedge clk) begin
    u_ok <= !push_prev && !push_next && !(u_hi > 17'd8192 || (u_hi > {3'd0, sa_ulo} && {1'b0, m_sram} < {3'd0, sa_uhi}));
    if (rst) begin sa_out <= 0; quiet <= 0; end
    else begin
      sa_out <= sa_out + issue - done_hs;
      if (issue) begin
        if (sa_zero || {1'b0, i_ubgn} < sa_ulo) sa_ulo <= {1'b0, i_ubgn};
        if (sa_zero || i_uend > sa_uhi) sa_uhi <= i_uend;
      end
      quiet <= (issue || done_hs || !sa_zero) ? 2'd0 : (quiet != 2'd3 ? quiet + 1'b1 : quiet);
    end
  end

  assign insn_tready = run && st == S_IDLE;
  assign l2g_tready = st == S_POPL && pop_prev;
  assign s2g_tready = st == S_POPS && pop_next;
  assign g2l_tvalid = st == S_PUSHL && push_prev;
  assign g2s_tvalid = st == S_PUSHS && push_next;

  reg  [11:0] idx4; reg v4 = 1'b0, s4; reg [LH+6:0] m4 = 0; reg stall4 = 1'b0;   //#### JO changed (2026-12-19): [15:0] -> NCH bits (NCH = LH + 7, declared below)
  wire        adv = !stall4;
  //wire [15:0] hz3;
  wire [LH+6:0] hz3;   //#### JO changed (2026-12-19): NCH bits, the stall window follows LH
  // ---------------- uop LOAD ----------------
  reg         ul_start = 1'b0; reg [15:0] ul_cnt; reg [12:0] ul_idx;
  (* ram_style = "block" *) reg [23:0] umem [0:8191];
  reg [12:0]  um_ra; reg [23:0] um_q1, um_q;
  wire        ul_beat = st == S_ULOAD && u_rvalid && ul_cnt != 0;
  assign u_rready = st == S_ULOAD;
  assign uop_we = 8'hff;
  crtl_rd #(.LB(3)) rdu (.clk(clk), .rst(rst), .start(ul_start), .addr(uop_base + {m_dram[28:0], 3'd0}), .beats({2'd0, m_xsize}),
                         .araddr(u_araddr), .arlen(u_arlen), .arvalid(u_arvalid), .arready(u_arready));
  always @(posedge clk) begin
    if (ul_beat) umem[ul_idx] <= u_rdata[23:0];
    if (adv) begin um_q1 <= umem[um_ra]; um_q <= um_q1; end   //#### JO (2026-12-19): held with the slots
    uop_en <= ul_beat; uop_addr <= {16'd0, ul_idx, 3'd0}; uop_din <= u_rdata;
  end

  // ---------------- acc LOAD ----------------
  localparam [2:0] L_Z0 = 0, L_P0 = 1, L_D = 2, L_P1 = 3, L_Z1 = 4, L_END = 5;
  reg [2:0]   lst; reg [15:0] l_zc, l_sidx, l_row, l_ec; reg [31:0] l_didx; reg [1:0] l_bc;
  reg [15:0]  l_xw, l_yo0, l_yo1;
  reg         al_start = 1'b0;                      // to the burst requester
  wire        al_act = st == S_ALOAD;
  assign d_rready = al_act && lst == L_D;
  wire        l_beat = d_rready && d_rvalid && l_ec != 0;
  wire        l_zero = al_act && (lst == L_Z0 || lst == L_P0 || lst == L_P1 || lst == L_Z1) && l_zc != 0;
  wire        l_ent  = l_beat && l_bc == 2'd3;
  reg         ld_v = 1'b0; reg [11:0] ld_a;         // a zero entry on port A (through the lanes' cleared register)
  reg         ld_v0 = 1'b0; reg [11:0] ld_a0;       //#### JO (2026-12-19): the lanes register clr: one cycle more
  crtl_rd #(.LB(4)) rdd (.clk(clk), .rst(rst), .start(al_start), .addr(bias_base + {l_didx[25:0], 6'd0}), .beats({m_xsize, 2'd0}),
                         .araddr(d_araddr), .arlen(d_arlen), .arvalid(d_arvalid), .arready(d_arready));

  // ---------------- ALU ----------------
  // slots: one acc read each; an immediate step is one slot (its dst), a vector step two (src, then dst)
  reg         alu_start = 1'b0;
  reg         g_act = 1'b0, g_ph; reg [12:0] g_upc; reg [13:0] g_ii, g_io; reg [12:0] g_do, g_di, g_so, g_si;
  reg [12:0]  g_ulast; reg [13:0] g_iilast, g_iolast;
  reg         v1 = 1'b0, v2 = 1'b0, s1, s2; reg [11:0] o1, o2;
  reg  [11:0] idx3;
  //#### JO added (2026-12-19, docs/evta_resource_shrink.md 10.5): a slot must not read an entry that a dst slot presented in the
  //#### 16 cycles before it writes (the write is on the way). Stage 4 (idx4 / v4 / s4 = the slot on port B) holds such a
  //#### slot and everything behind it until the writer is 17 cycles back; the chain gets a bubble. m4[j]: the entry of the
  //#### slot in stage 4 is written by the slot in ch[j]; stall4 = |m4, both registered (found one stage ahead, on idx3).
  // (idx4 / v4 / s4 / m4 / stall4 / adv / hz3 are declared before the uop LOAD, which holds um_q with adv)
  reg  [NCH:0] ch_v = 0, ch_s = 0;                 // [k]: the slot whose read was presented k cycles ago (v: dst slot, s: src slot)
  reg  [11:0] ch_a [0:NCH];
  reg  [5:0]  tail;
  wire        g_src = !a_imm_en && !g_ph;
  wire        g_last_u = g_upc == g_ulast, g_last_i = g_ii == g_iilast, g_last_o = g_io == g_iolast;
  integer k;
  always @(posedge clk) begin
    // slot generator
    if (adv) begin   //#### JO (2026-12-19)
    um_ra <= g_upc;
    v1 <= g_act; s1 <= g_src; o1 <= g_src ? g_si[11:0] : g_di[11:0];
    v2 <= v1; s2 <= s1; o2 <= o1;                  // um_q1 / um_q: the uop two cycles after um_ra... (um_ra is a register: three)
    end
    if (alu_start) begin
      g_act <= 1'b1; g_ph <= 1'b0; g_upc <= i_ubgn; g_ii <= 0; g_io <= 0; g_do <= 0; g_di <= 0; g_so <= 0; g_si <= 0;
      g_ulast <= i_uend[12:0] - 1'b1; g_iilast <= i_iin - 1'b1; g_iolast <= i_iout - 1'b1;
    end else if (g_act && adv) begin
      if (g_src) g_ph <= 1'b1;
      else begin
        g_ph <= 1'b0;
        if (g_last_u) begin
          g_upc <= i_ubgn;
          if (g_last_i) begin
            g_ii <= 0; g_do <= g_do + i_dfo; g_so <= g_so + i_sfo; g_di <= g_do + i_dfo; g_si <= g_so + i_sfo;
            if (g_last_o) g_act <= 1'b0; else g_io <= g_io + 1'b1;
          end else begin g_ii <= g_ii + 1'b1; g_di <= g_di + i_dfi; g_si <= g_si + i_sfi; end
        end else g_upc <= g_upc + 1'b1;
      end
    end
    if (rst) begin g_act <= 1'b0; v1 <= 1'b0; v2 <= 1'b0; end
  end
  // the uop of a slot: g_upc in cycle c -> um_ra c+1 -> um_q1 c+2 -> um_q c+3; the slot's flags are delayed to match
  reg v2b = 1'b0, s2b; reg [11:0] o2b;
  reg v3 = 1'b0, s3;
  always @(posedge clk) begin
    //v2b <= v2 && !rst; s2b <= s2; o2b <= o2;
    //v3 <= v2b && !rst; s3 <= s2b;
    //idx3 <= (s2b ? um_q[23:12] : um_q[11:0]) + o2b;
    //ch_v <= {ch_v[NCH-1:0], v3 && !s3} & {(NCH+1){!rst}};
    //ch_s <= {ch_s[NCH-1:0], v3 && s3} & {(NCH+1){!rst}};
    //ch_a[0] <= idx3;
    if (adv) begin
      v2b <= v2; s2b <= s2; o2b <= o2;
      v3 <= v2b; s3 <= s2b;
      idx3 <= (s2b ? um_q[23:12] : um_q[11:0]) + o2b;
      idx4 <= idx3; v4 <= v3; s4 <= s3;
      //m4 <= {16{v3}} & hz3; stall4 <= v3 && hz3 != 16'd0;
      m4 <= {NCH{v3}} & hz3; stall4 <= v3 && hz3 != 0;   //#### JO changed (2026-12-19): NCH instead of 16
    end else begin
      //m4 <= {m4[14:0], 1'b0}; stall4 <= m4[14:0] != 15'd0;
      m4 <= {m4[NCH-2:0], 1'b0}; stall4 <= m4[NCH-2:0] != 0;
    end
    if (rst) begin v2b <= 1'b0; v3 <= 1'b0; v4 <= 1'b0; m4 <= 0; stall4 <= 1'b0; end
    ch_v <= {ch_v[NCH-1:0], v4 && !s4 && adv} & {(NCH+1){!rst}};
    ch_s <= {ch_s[NCH-1:0], v4 && s4 && adv} & {(NCH+1){!rst}};
    ch_a[0] <= idx4;
    for (k = 1; k <= NCH; k = k + 1) ch_a[k] <= ch_a[k-1];
  end
  // ch_*[0] is the slot whose address idx4 is on port B now... one cycle later: ch_*[k] = presented k + 1 cycles ago
  // hz3: where the writers of idx3's entry will be when the slot in stage 3 is in stage 4 (the next cycle, when adv)
  assign hz3[0] = v4 && !s4 && idx4 == idx3;
  genvar gh;
  //generate for (gh = 1; gh < 16; gh = gh + 1) begin : HZ
  generate for (gh = 1; gh < NCH; gh = gh + 1) begin : HZ   //#### JO changed (2026-12-19)
    assign hz3[gh] = ch_v[gh-1] && ch_a[gh-1] == idx3;
  end endgenerate
  reg  [511:0] s_reg;
  //always @(posedge clk) if (ch_s[LH-1]) s_reg <= acc_b_dout;
  //#### JO changed (2026-12-19): one enable register per lane (one register drove 512 CE pins)
  (* dont_touch = "true" *) reg [15:0] s_ce = 16'd0;
  always @(posedge clk) s_ce <= {16{ch_s[LH-2]}};
  genvar gs;
  generate for (gs = 0; gs < 16; gs = gs + 1) begin : SR
    always @(posedge clk) if (s_ce[gs]) s_reg[32*gs +: 32] <= acc_b_dout[32*gs +: 32];
  end endgenerate
  wire [511:0] ln_d; wire [127:0] ln_o;
  alu_lanes16 #(.SHARE(SHARE), .NOLEFT(NOLEFT)) lanes (
    .clk(clk), .op(a_mul ? 3'd4 : {1'b0, a_opc}), .x(acc_b_dout), .y(s_reg), .use_imm(a_imm_en), .imm(a_imm),
    .rq_en(a_rq_en), .rq_acc(a_rq_acc), .rq_round(a_rq_rnd), .rq_shift(a_rq_sh), .rq_lo(a_rq_lo), .rq_hi(a_rq_hi),
    .clr(l_zero), .d(ln_d), .o(ln_o));
  wire        alu_on = st == S_ALU;
  wire        aw_v = alu_on && (a_mul ? ch_v[LH+LL+1] : ch_v[LH+LL-1]);
  wire [11:0] wr_a = a_mul ? ch_a[LH+LL+1] : ch_a[LH+LL-1];
  assign acc_b_en = alu_on || l_beat;
  assign acc_b_we = l_beat ? (64'hFFFF << {l_bc, 4'd0}) : 64'd0;
  assign acc_b_addr = {14'd0, (l_beat ? l_sidx[11:0] : idx4), 6'd0};
  assign acc_b_din = {4{d_rdata}};
  assign acc_a_en = aw_v || ld_v;
  assign acc_a_we = {64{1'b1}};
  assign acc_a_addr = {14'd0, (ld_v ? ld_a : wr_a), 6'd0};
  assign acc_a_din = ln_d;
  assign out_en = aw_v;
  assign out_we = 16'hffff;
  assign out_addr = {16'd0, wr_a, 4'd0};
  assign out_din = ln_o;

  // ---------------- the instruction FSM ----------------
  always @(posedge clk) begin
    ul_start <= 1'b0; al_start <= 1'b0; set_done_v <= 1'b0; alu_start <= 1'b0;
    //ld_v <= l_zero; ld_a <= l_sidx[11:0];
    ld_v0 <= l_zero; ld_a0 <= l_sidx[11:0]; ld_v <= ld_v0; ld_a <= ld_a0;
    l_xw <= {12'd0, m_xpad0} + m_xsize + {12'd0, m_xpad1};
    l_yo0 <= l_xw * m_ypad0; l_yo1 <= l_xw * m_ypad1;
    if (ul_beat) begin ul_idx <= ul_idx + 1'b1; ul_cnt <= ul_cnt - 1'b1; end
    if (l_zero || l_ent) l_sidx <= l_sidx + 1'b1;
    if (l_zero) l_zc <= l_zc - 1'b1;
    if (l_beat) begin
      l_bc <= l_bc + 1'b1;
      if (l_bc == 2'd3) l_ec <= l_ec - 1'b1;
    end
    case (st)
      S_IDLE: if (insn_tvalid && insn_tready) begin ins <= insn_tdata; st <= S_POPL; end
      S_POPL: if (!pop_prev || l2g_tvalid) st <= S_POPS;
      S_POPS: if (!pop_next || s2g_tvalid) st <= S_WAIT;
      S_WAIT: begin
        if (is_gemm) st <= S_GEMM;
        else if (is_ul) begin
          if (sa_zero || u_ok) begin
            set_done <= 1'b0; set_done_v <= 1'b1;
            ul_start <= 1'b1; ul_cnt <= m_xsize; ul_idx <= m_sram[12:0]; st <= S_ULOAD;
          end
        end else if (sa_zero && quiet == 2'd3) begin
          set_done <= is_fin; set_done_v <= 1'b1;
          if (is_al) begin
            l_sidx <= m_sram; l_didx <= m_dram; l_row <= 0; l_zc <= l_yo0; lst <= L_Z0; l_bc <= 0; st <= S_ALOAD;
          end else if (is_alu && i_any) begin
            alu_start <= 1'b1; tail <= 0; st <= S_ALU;
          end else st <= S_PUSHL;
        end
      end
      S_GEMM: if (!i_any) st <= S_PUSHL; else if (gemm_tready) st <= S_IDLE;
      S_ULOAD: if (ul_cnt == 0) st <= S_PUSHL;
      S_ALOAD: begin
        case (lst)
          L_Z0: if (l_zc == 0) begin
                  if (m_ysize == 0) begin l_zc <= l_yo1; lst <= L_Z1; end else begin l_zc <= {12'd0, m_xpad0}; lst <= L_P0; end
                end
          L_P0: if (l_zc == 0) begin al_start <= 1'b1; l_ec <= m_xsize; lst <= L_D; end
          L_D:  if (l_ec == 0 && !al_start) begin
                  l_zc <= {12'd0, m_xpad1}; l_didx <= l_didx + {16'd0, m_xstride}; l_row <= l_row + 1'b1; lst <= L_P1;
                end
          L_P1: if (l_zc == 0) begin
                  if (l_row == m_ysize) begin l_zc <= l_yo1; lst <= L_Z1; end else begin l_zc <= {12'd0, m_xpad0}; lst <= L_P0; end
                end
          L_Z1: if (l_zc == 0) lst <= L_END;
          default: if (!ld_v0) st <= S_PUSHL;       // L_END: the last write (ld_v) is out
        endcase
      end
      S_ALU: if (!g_act && !alu_start && !(v1 || v2 || v2b || v3 || v4)) begin   // until the last slot's write is out
               tail <= tail + 1'b1;
               if (tail == NCH + 8) st <= S_PUSHL;
             end
      S_PUSHL: if (!push_prev || g2l_tready) st <= S_PUSHS;
      S_PUSHS: if (!push_next || g2s_tready) st <= S_IDLE;
      default: st <= S_IDLE;
    endcase
    if (rst) st <= S_IDLE;
  end
endmodule
