// #### JO added (2026-12-02, GEMM on its own clock, docs/evta_gemm_2clk.md §4): the uop loop expander of a GEMM instruction
// in RTL, so that it can run on the GEMM's clock. It does what vta.cc gemm_sa_issue (non-MX) does in HLS:
//   for it_out < iter_out, for it_in < iter_in, for upc in [uop_bgn, uop_end):
//     uop = uop_mem[upc]; dst = uop.dst + dst_off, src = uop.src + src_off, wgt = uop.wgt + wgt_off (offsets: out * f_out +
//     in * f_in, wrapping at the field width as the HLS index types), one gemm_sa step per uop with the instruction's bits.
// s_insn: one GEMM instruction with at least one step (HLS sends only those, as it counts only those):
//   {g2s, g2l, dw, rq[23:0], bias, reset, wfi, wfo, sfi, sfo, dfi, dfo, iter_in, iter_out, uop_end, uop_bgn}
//   (IW = 13 + 14 + 14 + 14 + 2 DW + 2 SW + 2 WW + 29 bits).
// uop_*: read port of the uop memory (U_RD cycles from address to data).
// m_uop: the gemm_sa steps {emit, dw, rq, bias, g2s, g2l, first, last, reset, wgt, src, dst}, exactly gemm_sa_issue's u.
// One step per cycle while m_uop is ready. The steps go through a small FIFO (depth 16) so the uop read pipeline never
// has to stop: a step is issued only when the FIFO has room for every step still in the pipeline.
// Timing (600 MHz): the loop counters count down with their "last" flag one cycle ahead; the offsets have one adder each.
`timescale 1ns / 1ps
module sa_uexp #(
  parameter DW = 12, SW = 12, WW = 11,
  parameter UA = 13,                    // uop memory address bits (8,192 uops)
  parameter IT = 14,                    // loop iteration bits
  parameter U_RD = 2,                   // uop memory read latency
  //#### JO added (2026-12-12, out pages, docs/resnet50_optimization.md §5.17): OPG = 1: instruction bit 29 of the bits = out_page
  //#### (VTAGemInsn), the top bit of the step (gemm_sa: the out write address bit DW-1, the out page; O2 only)
  parameter OPG = 0,
  //#### JO added (2026-12-12, bias fold, docs/resnet50_optimization.md §5.18): BF = 1: instruction bits {bias_base[DW], bias_add} above
  //#### the page. The step carries only {bf, of} on top (of: the first step of an outer iteration); bias_base goes once per bias_add
  //#### instruction on m_bb to sa_ctrl, which counts baddr = bias_base + the outer loop index (the kernel of a conv GEMM). (The first
  //#### version carried baddr in every step: the od register's enable loop (od -> sa_ctrl tready -> od CE) missed 580 MHz by 0.2 ns)
  parameter BF = 0,
  parameter IW = UA + (UA + 1) + 2 * IT + 2 * DW + 2 * SW + 2 * WW + 29 + OPG + BF * (DW + 1),
  //#### JO added (2026-12-07, 32 x 16 GEMM, docs/evta_gemm_2clk.md §10.8): K2 = 1 adds {kp, wgt2 + wgt offset} on top of the step
  //#### (uop memory bit 61 = kp, bits DW + SW + WW .. + WW - 1 = wgt2)
  parameter K2 = 0,
  //#### JO added (2026-12-07, 32 x 32 GEMM, docs/evta_gemm_2clk.md §10.9): O2 = 1 (needs K2) adds op (uop memory bit 60, the
  //#### output pair k, k + 1) on top
  parameter O2 = 0,
  //#### JO added (2026-12-12, docs/resnet50_optimization.md §5.18): NR = 1: the step's top bit is newrun, computed here when a step
  //#### enters the output register (against the step before it: !earlier || wgt / wgt2 / op differ || first), as sa_ctrl did on
  //#### its input; sa_ctrl NR takes it (the od -> sa_ctrl compare -> tready -> od CE / FIFO WE loop was the GEMM clock's worst path)
  parameter NR = 0,
  parameter OW = DW + SW + WW + 32 + (K2 ? WW + 1 : 0) + O2 + OPG + BF * 2 + NR
) (
  input  wire          clk,
  input  wire          rst,
  input  wire [IW-1:0] s_insn_tdata,
  input  wire          s_insn_tvalid,
  output wire          s_insn_tready,
  output wire [UA-1:0] uop_addr,
  output wire          uop_en,
  input  wire [63:0]   uop_data,
  output wire [OW-1:0] m_uop_tdata,
  output wire          m_uop_tvalid,
  input  wire          m_uop_tready,
  output wire          busy,            // an instruction held or steps in the pipeline / FIFO
  output reg  [DW-1:0] m_bb_tdata,      // #### JO added (2026-12-12, BF): bias_base of a bias_add instruction, when it is taken
  output reg           m_bb_tvalid      //      (a pulse; sa_ctrl queues it, no back pressure)
);
  // ---------------- next instruction register (decoded once) ----------------
  reg            nv;
  reg [UA-1:0]   n_bgn;
  reg [UA:0]     n_ul1;                 // uop_end - uop_bgn - 1
  reg [IT-1:0]   n_il1, n_ol1;          // iter - 1
  reg            n_u0, n_i0, n_o0;      // those are 0
  reg [DW-1:0]   n_dfo, n_dfi;
  reg [SW-1:0]   n_sfo, n_sfi;
  reg [WW-1:0]   n_wfo, n_wfi;
  localparam NBT = 29 + OPG + BF * (DW + 1);   // #### JO (2026-12-12): + out_page (OPG), {bias_base, bias_add} (BF) on top
  localparam XB = BF * 2;                      // #### JO (2026-12-12, BF): the step's top bits {bf, of}
  reg [NBT-1:0]  n_bits;                // {[pg,] g2s, g2l, dw, rq, bias, reset}
  wire           take;                  // active state loads the next instruction
  assign s_insn_tready = !nv || take;

  wire [UA-1:0]  i_bgn  = s_insn_tdata[UA-1:0];
  wire [UA:0]    i_end  = s_insn_tdata[2*UA:UA];
  localparam P_IO = 2 * UA + 1;
  wire [IT-1:0]  i_io   = s_insn_tdata[P_IO +: IT];
  wire [IT-1:0]  i_ii   = s_insn_tdata[P_IO + IT +: IT];
  localparam P_F = P_IO + 2 * IT;
  wire [DW-1:0]  i_dfo  = s_insn_tdata[P_F +: DW];
  wire [DW-1:0]  i_dfi  = s_insn_tdata[P_F + DW +: DW];
  wire [SW-1:0]  i_sfo  = s_insn_tdata[P_F + 2 * DW +: SW];
  wire [SW-1:0]  i_sfi  = s_insn_tdata[P_F + 2 * DW + SW +: SW];
  wire [WW-1:0]  i_wfo  = s_insn_tdata[P_F + 2 * DW + 2 * SW +: WW];
  wire [WW-1:0]  i_wfi  = s_insn_tdata[P_F + 2 * DW + 2 * SW + WW +: WW];
  wire [NBT-1:0] i_bits = s_insn_tdata[P_F + 2 * DW + 2 * SW + 2 * WW +: NBT];
  wire [UA:0]    i_ul1  = i_end - {1'b0, i_bgn} - 1'b1;

  always @(posedge clk) begin
    if (rst) nv <= 1'b0;
    else if (s_insn_tvalid && s_insn_tready) nv <= 1'b1;
    else if (take) nv <= 1'b0;
    if (s_insn_tvalid && s_insn_tready) begin
      n_bgn <= i_bgn; n_ul1 <= i_ul1; n_il1 <= i_ii - 1'b1; n_ol1 <= i_io - 1'b1;
      n_u0 <= i_ul1 == 0; n_i0 <= i_ii == 1; n_o0 <= i_io == 1;
      n_dfo <= i_dfo; n_dfi <= i_dfi; n_sfo <= i_sfo; n_sfi <= i_sfi; n_wfo <= i_wfo; n_wfi <= i_wfi; n_bits <= i_bits;
    end
  end

  // ---------------- active instruction: three down counters ----------------
  reg            act;                   // an instruction is being issued
  reg [UA-1:0]   upc, a_bgn;
  reg [UA:0]     u_rem, a_ul1;          // steps left in this uop pass after the current one
  reg [IT-1:0]   i_rem, a_il1, o_rem;
  reg            u_last, i_last, o_last, a_u0, a_i0, first;
  reg [DW-1:0]   d_in, d_out, a_dfo, a_dfi;
  reg [SW-1:0]   s_in, s_out, a_sfo, a_sfi;
  reg [WW-1:0]   w_in, w_out, a_wfo, a_wfi;
  reg [NBT-1:0]  a_bits;
  reg            ofs;                   // #### JO added (2026-12-12, BF): the step issued next is the first of its outer iteration
  // #### JO added (2026-12-12, BF): bias_base to sa_ctrl when a bias_add instruction is taken
  always @(posedge clk) begin
    m_bb_tvalid <= BF && !rst && take && n_bits[(29 + OPG) % NBT];
    m_bb_tdata  <= n_bits[(29 + OPG + 1) % NBT +: DW];
  end

  // FIFO room: issue only when every step in flight (U_RD + 2 stages) still fits
  localparam FD = 16, FA = 4, PIPE = U_RD + 2;
  reg  [FA:0]    f_cnt;
  reg            room;
  wire           iss = act && room;
  wire           fin = iss && u_last && i_last && o_last;   // the instruction's last step goes out now
  assign take = nv && (!act || fin);

  always @(posedge clk) begin
    if (rst) act <= 1'b0;
    else if (take) act <= 1'b1;
    else if (fin) act <= 1'b0;
    if (take) begin
      upc <= n_bgn; a_bgn <= n_bgn; a_ul1 <= n_ul1; a_il1 <= n_il1; a_u0 <= n_u0; a_i0 <= n_i0;
      u_rem <= n_ul1; i_rem <= n_il1; o_rem <= n_ol1; u_last <= n_u0; i_last <= n_i0; o_last <= n_o0; first <= 1'b1;
      d_in <= 0; d_out <= 0; s_in <= 0; s_out <= 0; w_in <= 0; w_out <= 0;
      a_dfo <= n_dfo; a_dfi <= n_dfi; a_sfo <= n_sfo; a_sfi <= n_sfi; a_wfo <= n_wfo; a_wfi <= n_wfi; a_bits <= n_bits;
      ofs <= 1'b1;   //#### JO added (2026-12-12, BF): the first step starts an outer iteration
    end else if (iss) begin
      ofs <= u_last && i_last;   //#### JO added (2026-12-12, BF): the next step starts the next outer iteration
      first <= 1'b0;
      if (!u_last) begin
        upc <= upc + 1'b1; u_rem <= u_rem - 1'b1; u_last <= u_rem == 1;
      end else begin
        upc <= a_bgn; u_rem <= a_ul1; u_last <= a_u0;
        if (!i_last) begin
          i_rem <= i_rem - 1'b1; i_last <= i_rem == 1;
          d_in <= d_in + a_dfi; s_in <= s_in + a_sfi; w_in <= w_in + a_wfi;
        end else begin
          i_rem <= a_il1; i_last <= a_i0;
          o_rem <= o_rem - 1'b1; o_last <= o_rem == 1;
          d_in <= d_out + a_dfo; s_in <= s_out + a_sfo; w_in <= w_out + a_wfo;
          d_out <= d_out + a_dfo; s_out <= s_out + a_sfo; w_out <= w_out + a_wfo;
        end
      end
    end
  end
  assign uop_addr = upc;
  assign uop_en = iss;

  // ---------------- side information along the uop read (U_RD cycles) ----------------
  localparam SB = DW + SW + WW + 3 + NBT + 1;   // offsets, last, first, valid, bits, ofs (#### JO: + ofs 2026-12-12)
  reg [SB-1:0] sp [0:U_RD-1];
  integer k;
  always @(posedge clk) begin
    sp[0] <= {ofs, a_bits, iss, first, fin, w_in, s_in, d_in};
    for (k = 1; k < U_RD; k = k + 1) sp[k] <= sp[k-1];
    if (rst) for (k = 0; k < U_RD; k = k + 1) sp[k][DW+SW+WW+2] <= 1'b0;
  end
  wire [SB-1:0] sd = sp[U_RD-1];
  wire [DW-1:0] o_d = sd[DW-1:0];
  wire [SW-1:0] o_s = sd[DW +: SW];
  wire [WW-1:0] o_w = sd[DW + SW +: WW];
  wire          p_last = sd[DW + SW + WW];
  wire          p_first = sd[DW + SW + WW + 1];
  wire          p_v = sd[DW + SW + WW + 2];
  wire [NBT-1:0] o_bits = sd[DW + SW + WW + 3 +: NBT];   // {[bias_base, bias_add,] [pg,] g2s, g2l, dw, rq[23:0], bias, reset}
  wire           o_of   = sd[DW + SW + WW + 3 + NBT];   // #### JO added (2026-12-12, BF)

  // ---------------- add the offsets, form the step ----------------
  reg          sv;
  localparam OWS = OW - NR;             // #### JO added (2026-12-12, NR): the step without newrun (st, the LUT RAM)
  reg [OWS-1:0] st;
  wire         s_reset = o_bits[0], s_bias = o_bits[1], s_dw = o_bits[26], s_g2l = o_bits[27], s_g2s = o_bits[28];
  wire [23:0]  s_rq = o_bits[25:2];
  always @(posedge clk) begin
    sv <= !rst && p_v;
    st[DW+SW+WW+31:0] <= {uop_data[63], s_dw, s_rq, s_reset && s_bias, p_last && s_g2s, p_last && s_g2l, p_first, p_last, s_reset,
           uop_data[DW + SW +: WW] + o_w, uop_data[DW +: SW] + o_s, uop_data[DW-1:0] + o_d};
  end
  generate if (K2) begin : g_k2   //#### JO added (2026-12-07)
    //always @(posedge clk) st[OW-1:DW+SW+WW+32] <= {uop_data[61], uop_data[DW + SW + WW +: WW] + o_w};
    always @(posedge clk) st[DW+SW+WW+32 +: WW+1] <= {uop_data[61], uop_data[DW + SW + WW +: WW] + o_w};
    if (O2) begin : g_o2   //#### JO added (2026-12-07, O2)
      //always @(posedge clk) st[OW-1] <= uop_data[60];
      always @(posedge clk) st[OWS-1-OPG-XB] <= uop_data[60];   //#### JO: - XB, OWS (2026-12-12)
    end
  end endgenerate
  generate if (OPG) begin : g_pg   //#### JO added (2026-12-12, OPG): the out page on top
    always @(posedge clk) st[OWS-1-XB] <= o_bits[29];   //#### JO: - XB, OWS (2026-12-12)
  end endgenerate
  generate if (BF) begin : g_bf   //#### JO added (2026-12-12, BF): {bf, of} on top
    always @(posedge clk) st[OWS-1 -: 2] <= {o_bits[(29 + OPG) % NBT], o_of};
  end endgenerate

  // ---------------- step FIFO (distributed RAM) with a registered output ----------------
  // #### JO changed (2026-12-02): the output is a register. gemm_sa's s_uop_tready depends on the step it is offered
  // (sa_ctrl in_newrun), so a LUT RAM read -> tready -> read pointer / count loop missed 600 MHz (-0.099 ns OOC)
  (* ram_style = "distributed" *) reg [OWS-1:0] fm [0:FD-1];
  reg [FA-1:0] wp, rp;
  reg [FA:0]   mc;                      // steps in the LUT RAM
  reg          ov;                      // the output register holds a step
  reg [OW-1:0] od;
  wire         deq = ov && m_uop_tready;
  wire         pop = mc != 0 && (!ov || deq);
  //#### JO added (2026-12-12, NR): newrun of the step entering od, against the step now in od (the one sent before it, also once it
  //#### has left: od keeps it); hp: a step was sent since reset
  wire [OWS-1:0] fr = fm[rp];
  reg            hp;
  wire           nr_in = !hp || fr[DW+SW +: WW] != od[DW+SW +: WW] || fr[DW+SW+WW+2] ||
                         (K2 && fr[(DW+SW+WW+32) % OWS +: WW] != od[(DW+SW+WW+32) % OWS +: WW]) ||
                         (O2 && fr[OWS-1-OPG-XB] != od[OWS-1-OPG-XB]);
  always @(posedge clk) if (rst) hp <= 1'b0; else if (pop) hp <= 1'b1;
  always @(posedge clk) begin
    if (sv) fm[wp] <= st;
    //if (pop) od <= fm[rp];
    if (pop) od <= NR ? {nr_in, fm[rp]} : fm[rp];   //#### JO: + newrun (NR, 2026-12-12)
    if (rst) begin wp <= 0; rp <= 0; mc <= 0; ov <= 1'b0; f_cnt <= 0; end
    else begin
      if (sv) wp <= wp + 1'b1;
      if (pop) rp <= rp + 1'b1;
      mc <= mc + sv - pop;
      if (pop) ov <= 1'b1; else if (deq) ov <= 1'b0;
      f_cnt <= f_cnt + sv - deq;        // all steps held: LUT RAM + output register
    end
  end
  // steps in flight that may still enter the FIFO: iss now, the U_RD read stages and the add stage. room for the next
  // cycle's issue: f_cnt + in flight + this cycle's issue <= FD (one cycle late, so one more margin)
  reg [2:0] inflight;
  integer m;
  always @(*) begin
    inflight = sv;
    for (m = 0; m < U_RD; m = m + 1) inflight = inflight + sp[m][DW+SW+WW+2];
  end
  always @(posedge clk) room <= !rst && (f_cnt + inflight + iss + 2 <= FD);
  assign m_uop_tvalid = ov;
  assign m_uop_tdata = od;
  assign busy = nv || act || f_cnt != 0 || inflight != 0;
endmodule
