// #### JO added (2026-10-27, systolic Phase D, docs/evta_systolic_design.md §6): uop FIFO, weight fill engine and issue.
// uop = {last, reset, wgt, src, dst} from the HLS GEMM loop (AXIS). A uop whose wgt differs from the uop enqueued before
// it starts a "run"; its wgt goes to the run queue. The fill engine fills runs in order (bank j address in cycle g+j),
// and the first uop of a run may issue (latch, flag = 1) only 17 cycles after its fill started (g + 17 <= issue).
// The next fill may start in the cycle of that latch (it overwrites B1 only after the latch has passed, sa_array).
// Times below are "presented" cycles (the cycle a registered address is on the memory port).
//   issue presented in P: inp_addr; x and the flag reach sa_array in P+L_RD; the tag reaches the RMW in P+L_RD+33.
// #### JO changed (2026-11-04, bias reset): uop bit DW+SW+WW+5 = bias (reset row that takes acc[src], sa_rmw); the tag
// carries it and src.
// #### JO changed (2026-11-04, requantize): uop bits DW+SW+WW+6 .. +29 = rq {hi, lo, shift, round, en} of the instruction
// (VTAGemInsn rq_*), carried in the FIFO and the tag to sa_rmw (the int8 written to out).
// #### JO changed (2026-11-24, depthwise window, docs/evta_dw_unit.md 4): uop bits DW+SW+WW+30 = dw (insn.dw_win), +31 = emit
// (DWU = 1; 0: both 0). A dw step goes to sa_dw with the inp row (arr_dv); only an emit step's tag is valid (acc written);
// the tag carries dw (row from sa_dw instead of sa_array). The last step of a dw instruction is an emit step (vtalib).
// #### JO changed (2026-12-07, 32 x 16 GEMM, docs/evta_gemm_2clk.md §10.8): K2 = 1 adds {kp, wgt2} on top of the uop: inp
// entries are 32 channels (256 bit); a second 16 x 16 array (gemm_sa) takes the upper half x wgt[wgt2]. A run is a
// (wgt, wgt2) pair. The fill reads bank j at g + j (wgt) and g + j + 1 (wgt2) through the same address chain, so the first
// latch is one cycle later (FX + 1). arr_kp marks the paired steps with the data (P + L_RD). The tag comes one cycle later
// (gemm_sa adds the two rows in a register).
// #### JO changed (2026-12-07, 32 x 32 GEMM, docs/evta_gemm_2clk.md §10.9): O2 = 1 (needs K2) adds op (the output pair k, k + 1)
// on top: two more arrays (gemm_sa) for kernel k + 1 take wgt ^ H, wgt2 ^ H (H = the top wgt index bit: k + 1's weights in
// the other half of wgt). A run is (wgt, wgt2, op); the fill reads bank j at g + j .. g + j + 3 (wgt, wgt2, then for op
// wgt ^ H, wgt2 ^ H, else wgt, wgt2 again: an unpaired step gives the same row to both acc halves and dst bit DW-1 picks the
// half that is written), so the first latch is two cycles later again. tag_op goes with the tag.
`timescale 1ns / 1ps
module sa_ctrl #(
  parameter N = 16,
  parameter DW = 12, SW = 12, WW = 11,   // acc/out, inp, wgt index widths
  parameter L_RD = 2,                   // inp/wgt BRAM read latency (address cycle -> data cycle)
  parameter FD = 5,                     // log2 uop FIFO depth (32)
  parameter RD = 3,                     // log2 run queue depth (8)
  parameter DWU = 0,                    // #### JO added (2026-11-24): depthwise window mode
  parameter FX = 0,                     // #### JO added (2026-11-29, gemm_sa_mx): extra fill cycles (FX more arrays filled
                                        // one cycle apart from the same wgt banks: the first latch FX cycles later)
  parameter K2 = 0,                     // #### JO added (2026-12-07): 32 x 16 (input block pairs)
  parameter O2 = 0,                     // #### JO added (2026-12-07): 32 x 32 (output block pairs; needs K2)
  parameter PK = 0,                     // #### JO added (2026-12-07, 2b): O2 by DSP packing (gemm_sa: the row one cycle later)
  //#### JO added (2026-12-12, out pages, docs/resnet50_optimization.md §5.17): OPG = 1: the step's top bit = the out page, carried
  //#### to tag_pg (gemm_sa: out write address bit DW-1)
  parameter OPG = 0,
  //#### JO added (2026-12-12, bias fold, docs/resnet50_optimization.md §5.18): BF = 1: {bf, of} on top of the step (above the page;
  //#### of = the first step of an outer iteration), bias_base of each bias_add instruction on s_bb (sa_uexp, when it takes it):
  //#### baddr = bias_base at the instruction's first step, + 1 at each later outer iteration -> tag_bf / tag_baddr
  parameter BF = 0,
  //#### JO added (2026-12-12, docs/resnet50_optimization.md §5.18): NR = 1: newrun is the step's top bit (sa_uexp NR computes it), not
  //#### compared here (the compare -> tready path was the GEMM clock's worst)
  parameter NR = 0,
  parameter UOW = DW + SW + WW + 32 + (K2 ? WW + 1 : 0) + O2 + OPG + BF * 2 + NR
) (
  input  wire                 clk,
  input  wire                 rst,
  // uop stream
  input  wire [UOW-1:0]       s_uop_tdata,   // {[op,] [kp, wgt2,] emit, dw, rq, bias, g2s, g2l, first, last, reset, wgt, src, dst}
  input  wire                 s_uop_tvalid,
  output wire                 s_uop_tready,
  input  wire [DW-1:0]        s_bb_tdata,     // #### JO added (2026-12-12, BF): bias_base of a bias_add instruction (sa_uexp m_bb)
  input  wire                 s_bb_tvalid,
  // inp_mem read
  output reg                  inp_en,
  output reg  [SW-1:0]        inp_addr,
  // wgt_mem bank j read (bank j address presented one cycle after bank j-1)
  output reg  [N-1:0]         wgt_en,
  output reg  [WW*N-1:0]      wgt_addr,
  // to sa_array
  output wire                 arr_flag,      // with the inp data (P+L_RD)
  output wire                 arr_go,        // bank 0 data valid (g+L_RD)
  output wire                 arr_dv,        // #### JO added (2026-11-24): a dw step, with the inp data (P+L_RD)
  output wire                 arr_kp,        // #### JO added (2026-12-07, K2): a paired step, with the inp data (P+L_RD)
  // tag to the RMW (P+L_RD+33)
  output wire                 tag_valid,
  output wire [DW-1:0]        tag_dst,
  output wire                 tag_reset,
  output wire                 tag_bias,       // #### JO added (2026-11-04)
  output wire [SW-1:0]        tag_src,
  output wire [23:0]          tag_rq,         // #### JO added (2026-11-04)
  output wire                 tag_last,
  output wire [1:0]           tag_tok,        // {g2s, g2l} of the instruction (on its last step)
  output wire                 tag_dw,         // #### JO added (2026-11-24): the row comes from sa_dw
  output wire                 tag_dw_e,       // #### JO added (2026-12-07, K2): tag_dw one cycle earlier (the row mux before the adder)
  output wire                 tag_op,         // #### JO added (2026-12-07, O2): a paired-output step (both acc halves written)
  output wire                 tag_dw_e2,      // #### JO added (2026-12-07, 2b): tag_dw two cycles early (a replicated select register)
  output wire                 tag_op_e,       // #### JO added (2026-12-09, DW2): tag_op one cycle early (O2 without PK: the half-1 dw row)
  output wire                 tag_op_e3,      // #### JO added (2026-12-09, DW2): tag_op three cycles early (2b: a replicated select register)
  output wire                 tag_pg,         // #### JO added (2026-12-12, OPG): the out page of the step (0 without OPG)
  output wire                 tag_bf,         // #### JO added (2026-12-12, BF): the step adds to acc[tag_baddr] instead of acc[dst]
  output wire [DW-1:0]        tag_baddr,
  output wire [DW-1:0]        tag_ra,         // #### JO added (2026-12-12, BF): the acc read address (bias ? src : bf ? baddr : dst), chosen at stage 1
  output wire                 idle           // nothing queued or in the array
);
  //#### JO changed (2026-11-04): + bias
  //localparam UW = DW + SW + WW + 4;          // FIFO entry: {g2s, g2l, last, reset, wgt, src, dst} (first only makes newrun)
  //localparam UW = DW + SW + WW + 5;          // FIFO entry: {bias, g2s, g2l, last, reset, wgt, src, dst} (first only makes newrun)
  //#### JO changed (2026-11-04): + rq on top; UB0 = the entry without it
  localparam UB0 = DW + SW + WW + 5;
  //localparam UW = UB0 + 24;                  // FIFO entry: {rq, bias, g2s, g2l, last, reset, wgt, src, dst}
  //localparam UW = UB0 + 26;                  // #### JO (2026-11-24): {emit, dw, rq, bias, g2s, g2l, last, reset, wgt, src, dst}
  localparam XB = BF * 2;                    // #### JO (2026-12-12, BF): the step's {bf, of}
  localparam XF = BF * 3;                    // #### JO (2026-12-12, BF): the FIFO entry's {bf, of, if} (if: the instruction's first step)
  localparam UW = UB0 + 26 + OPG + XF;       // #### JO (2026-12-12): {[bf, of, if,] [pg,] emit, dw, rq, bias, g2s, g2l, last, reset, wgt, src, dst}
  localparam UOB = UOW - OPG - XB - NR;      // #### JO (2026-12-12): the step without the page / bias fold / newrun bits
  //localparam TD = L_RD + 33;                 // issue presented -> RMW
  //localparam TD = L_RD + 33 + K2;            // issue presented -> RMW (#### JO 2026-12-07: + the K2 row adder)
  localparam TD = L_RD + 33 + K2 + PK;       // #### JO (2026-12-07, 2b): + the packed arrays' lane split
  //localparam KX = K2 ? WW + 1 : 1;           // {kp, wgt2} bits on top of the FIFO entry (K2 = 0: one unused bit)
  localparam KX = K2 ? WW + 1 + O2 : 1;      // {[op,] kp, wgt2} bits on top of the FIFO entry (K2 = 0: one unused bit)
  localparam [WW-1:0] WH = {1'b1, {(WW-1){1'b0}}};   // #### JO added (2026-12-07, O2): k + 1's weights at wgt ^ WH
  localparam UWK = UW + KX;

  // ---------------- uop FIFO (entry = {newrun, uop}) ----------------
  reg  [UWK:0]  fifo [0:(1<<FD)-1];
  reg  [FD:0]   wp, rp;
  wire          f_empty = wp == rp;
  wire          f_full  = (wp[FD] != rp[FD]) && (wp[FD-1:0] == rp[FD-1:0]);
  // run queue
  reg  [WW-1:0] runq [0:(1<<RD)-1];
  reg  [WW-1:0] runq2 [0:(1<<RD)-1];         // #### JO added (2026-12-07, K2): wgt2 of the run
  reg           runqo [0:(1<<RD)-1];         // #### JO added (2026-12-07, O2): op of the run
  reg  [RD:0]   qw, qr;
  wire          q_empty = qw == qr;
  wire          q_full  = (qw[RD] != qr[RD]) && (qw[RD-1:0] == qr[RD-1:0]);

  wire [WW-1:0] in_wgt = s_uop_tdata[DW+SW+WW-1:DW+SW];
  reg  [WW-1:0] prev_wgt, prev_wgt2;
  reg           prev_op;                     // #### JO added (2026-12-07, O2)
  reg           have_prev;
  //#### JO changed (Phase D board fix): the first uop of each GEMM instruction always starts a run (refill): a LOAD may
  //#### have written new weights at the same address since the last fill (gemmprobe: reset GEMM, LOAD WGT, GEMM, same wgt)
  //wire          in_newrun = !have_prev || in_wgt != prev_wgt;
  wire          in_first = s_uop_tdata[DW+SW+WW+2];
  wire [1:0]    in_tok   = s_uop_tdata[DW+SW+WW+4:DW+SW+WW+3];
  wire          in_bias  = s_uop_tdata[DW+SW+WW+5];
  wire [23:0]   in_rq    = s_uop_tdata[DW+SW+WW+29:DW+SW+WW+6];
  wire [1:0]    in_dwe   = DWU ? s_uop_tdata[DW+SW+WW+31:DW+SW+WW+30] : 2'b00;   // {emit, dw}
  //wire          in_newrun = !have_prev || in_wgt != prev_wgt || in_first;
  wire [WW-1:0] in_wgt2  = K2 ? s_uop_tdata[(DW+SW+WW+32) % UOW +: WW] : {WW{1'b0}};   // #### JO added (2026-12-07)
  wire          in_op    = O2 ? s_uop_tdata[UOB-1] : 1'b0;                                  // #### JO added (2026-12-07) (UOB: 2026-12-12)
  wire          in_pg    = OPG ? s_uop_tdata[UOW-1-NR-XB] : 1'b0;                           // #### JO added (2026-12-12, OPG)
  wire [2:0]    in_bfa   = BF ? {s_uop_tdata[UOW-1-NR -: 2], s_uop_tdata[DW+SW+WW+2]} : 3'b000;   // #### JO added (2026-12-12, BF): {bf, of, if}
  //wire          in_newrun = !have_prev || in_wgt != prev_wgt || in_first || (K2 && in_wgt2 != prev_wgt2);
  //wire          in_newrun = !have_prev || in_wgt != prev_wgt || in_first || (K2 && in_wgt2 != prev_wgt2) || (O2 && in_op != prev_op);
  wire          in_newrun = NR ? s_uop_tdata[UOW-1] :   //#### JO: NR (2026-12-12)
                            !have_prev || in_wgt != prev_wgt || in_first || (K2 && in_wgt2 != prev_wgt2) || (O2 && in_op != prev_op);
  //assign s_uop_tready = !rst && !f_full && !(in_newrun && q_full);
  //#### JO changed (2026-12-08, docs/evta_gemm_2clk.md §10.10, O2 at 580 MHz: wp -> f_full -> tready -> sa_uexp od was -0.166 ns):
  //#### with O2 "room for one more" is a register made a cycle earlier (one FIFO / run queue entry less), so tready no longer
  //#### depends on the pointers combinationally
  //#### JO changed (2026-12-08): f_ok / q_ok are the exact next-cycle "not full" (count after this cycle's enq / issue, start), made
  //#### below the fill engine; the first version ("count + 1 < depth" one cycle late) cost 24 % GEMM cycles (rtl tb, GAP 0)
  reg f_ok = 1'b0, q_ok = 1'b0;
  assign s_uop_tready = O2 ? (!rst && f_ok && !(in_newrun && !q_ok)) : (!rst && !f_full && !(in_newrun && q_full));
  wire          enq = s_uop_tvalid && s_uop_tready;

  // head
  wire [UWK:0]  head = fifo[rp[FD-1:0]];
  wire          h_newrun = head[UWK];
  //wire          h_kp     = K2 ? head[UWK-1] : 1'b0;          // #### JO added (2026-12-07)
  wire          h_op     = O2 ? head[UWK-1] : 1'b0;          // #### JO added (2026-12-07, O2)
  wire          h_kp     = K2 ? head[UWK-1-O2] : 1'b0;       // #### JO added (2026-12-07)
  //#### JO changed (2026-11-04): the fields below rq at the positions of the entry without it (UB0)
  wire [23:0]   h_rq     = head[UB0+23:UB0];
  wire          h_dw     = head[UB0+24];
  wire          h_emit   = head[UB0+25];
  wire          h_pg     = OPG ? head[UB0+26] : 1'b0;   // #### JO added (2026-12-12, OPG)
  wire          h_bf     = BF && head[UB0+26+OPG+2];   // #### JO added (2026-12-12, BF): {bf, of, if}
  wire          h_of     = BF && head[UB0+26+OPG+1];
  wire          h_if     = BF && head[UB0+26+OPG];
  wire          h_wr     = !h_dw || h_emit;   // the step writes acc
  wire          h_bias   = head[UB0-1];
  wire [1:0]    h_tok    = head[UB0-2:UB0-3];
  wire          h_last   = head[UB0-4];
  wire          h_reset  = head[UB0-5];
  wire [SW-1:0] h_src    = head[DW+SW-1:DW];
  wire [DW-1:0] h_dst    = head[DW-1:0];

  // ---------------- fill engine ----------------
  reg           pend;                         // the oldest unlatched run is being filled or is filled
  reg  [4:0]    cnt;                          // cycles since its fill was decided, saturating
  //wire          ready = pend && cnt >= 5'd16 + FX + K2; // issue decided in c >= fill decided + 17 (+ FX, + K2)
  //wire          ready = pend && cnt >= 5'd16 + FX + K2 + 2 * O2; // issue decided in c >= fill decided + 17 (+ FX, + K2, + 2 O2)
  wire          ready = pend && cnt >= 5'd16 + FX + K2 + 2 * O2 + PK; //#### JO (2026-12-07): + PK (sa_array_pk SPLIT packs one cycle later)
  wire          issue = !f_empty && (!h_newrun || ready);
  wire          latch = issue && h_newrun;
  wire          start = !q_empty && (!pend || latch);
  //#### JO added (2026-12-08, O2): the counts after this cycle (FD + 2 / RD + 2 bits)
  wire [FD+1:0] f_next = {1'b0, wp - rp} + enq - issue;
  wire [RD+1:0] q_next = {1'b0, qw - qr} + (enq && in_newrun) - start;
  always @(posedge clk) begin
    f_ok <= !rst && f_next < (1 << FD);
    q_ok <= !rst && q_next < (1 << RD);
  end

  always @(posedge clk) begin
    if (rst) begin
      wp <= 0; rp <= 0; qw <= 0; qr <= 0; have_prev <= 1'b0; pend <= 1'b0; cnt <= 0;
    end else begin
      if (enq) begin
        //fifo[wp[FD-1:0]] <= {in_newrun, in_dwe, in_rq, in_bias, in_tok, s_uop_tdata[DW+SW+WW+1:0]};
        //fifo[wp[FD-1:0]] <= {in_newrun, s_uop_tdata[UOW-1 -: KX], in_dwe, in_rq, in_bias, in_tok, s_uop_tdata[DW+SW+WW+1:0]};
        //#### JO changed (2026-12-12, BF): + {baddr, bf} above pg
        if (BF && OPG) fifo[wp[FD-1:0]] <= {in_newrun, s_uop_tdata[UOB-1 -: KX], in_bfa, in_pg, in_dwe, in_rq, in_bias, in_tok, s_uop_tdata[DW+SW+WW+1:0]};
        else if (BF)   fifo[wp[FD-1:0]] <= {in_newrun, s_uop_tdata[UOB-1 -: KX], in_bfa, in_dwe, in_rq, in_bias, in_tok, s_uop_tdata[DW+SW+WW+1:0]};
        else if (OPG)  fifo[wp[FD-1:0]] <= {in_newrun, s_uop_tdata[UOB-1 -: KX], in_pg, in_dwe, in_rq, in_bias, in_tok, s_uop_tdata[DW+SW+WW+1:0]};
        else           fifo[wp[FD-1:0]] <= {in_newrun, s_uop_tdata[UOB-1 -: KX], in_dwe, in_rq, in_bias, in_tok, s_uop_tdata[DW+SW+WW+1:0]};
        wp <= wp + 1'b1;
        prev_wgt <= in_wgt; prev_wgt2 <= in_wgt2; prev_op <= in_op; have_prev <= 1'b1;
        if (in_newrun) begin runq[qw[RD-1:0]] <= in_wgt; runq2[qw[RD-1:0]] <= in_wgt2; runqo[qw[RD-1:0]] <= in_op; qw <= qw + 1'b1; end
      end
      if (issue) rp <= rp + 1'b1;
      if (start) begin qr <= qr + 1'b1; pend <= 1'b1; cnt <= 0; end
      else begin
        if (latch) pend <= 1'b0;
        if (cnt != 5'd31) cnt <= cnt + 1'b1;
      end
    end
  end

  // ---------------- memory addresses (presented the cycle after the decision) ----------------
  //#### JO changed (2026-12-07, K2): the chain's first stage takes wgt in the cycle after start and wgt2 one cycle later
  //#### (start_d), so bank j reads wgt in g + j and wgt2 in g + j + 1
  //#### JO changed (2026-12-07, O2): two more cycles (start_d2, start_d3) with wgt / wgt2, ^ WH for an op run
  integer j;
  reg           start_d = 1'b0, start_d2 = 1'b0, start_d3 = 1'b0;
  reg  [WW-1:0] w2_d, c1, c2;
  reg           cop;
  always @(posedge clk) begin
    if (rst) begin
      inp_en <= 1'b0; wgt_en <= 0; start_d <= 1'b0; start_d2 <= 1'b0; start_d3 <= 1'b0;
    end else begin
      inp_en <= issue;
      //wgt_en <= {wgt_en[N-2:0], start};
      //wgt_en <= {wgt_en[N-2:0], start || (K2 && start_d)};
      wgt_en <= {wgt_en[N-2:0], start || (K2 && start_d) || (O2 && (start_d2 || start_d3))};
      start_d <= start; start_d2 <= start_d; start_d3 <= start_d2;
    end
    inp_addr <= h_src;
    w2_d <= runq2[qr[RD-1:0]];
    if (start) begin c1 <= runq[qr[RD-1:0]]; c2 <= runq2[qr[RD-1:0]]; cop <= runqo[qr[RD-1:0]]; end
    //wgt_addr[WW-1:0] <= runq[qr[RD-1:0]];
    //wgt_addr[WW-1:0] <= (K2 && start_d) ? w2_d : runq[qr[RD-1:0]];
    wgt_addr[WW-1:0] <= (O2 && start_d3) ? (cop ? c2 ^ WH : c2) :
                        (O2 && start_d2) ? (cop ? c1 ^ WH : c1) :
                        (K2 && start_d)  ? w2_d : runq[qr[RD-1:0]];
    for (j = 1; j < N; j = j + 1) wgt_addr[WW*j +: WW] <= wgt_addr[WW*(j-1) +: WW];
  end

  // ---------------- flag / go pipes (L_RD) and the tag pipe (TD) ----------------
  reg [L_RD:0] flag_p, go_p, dv_p, kp_p;       // [0] = presented cycle
  always @(posedge clk) begin
    if (rst) begin flag_p <= 0; go_p <= 0; dv_p <= 0; kp_p <= 0; end
    else begin
      kp_p   <= {kp_p[L_RD-1:0], issue && h_kp};
      flag_p <= {flag_p[L_RD-1:0], latch};
      go_p   <= {go_p[L_RD-1:0], start};
      dv_p   <= {dv_p[L_RD-1:0], issue && h_dw};
    end
  end
  assign arr_flag = flag_p[L_RD];
  assign arr_go   = go_p[L_RD];
  assign arr_dv   = dv_p[L_RD];
  assign arr_kp   = kp_p[L_RD];

  //#### JO changed (2026-11-04): + {src, bias} on top
  //#### JO changed (2026-11-04): + rq on top
  //reg [DW+SW+5:0] tagp [0:TD];                 // {src, bias, tok[1:0], valid, last, reset, dst}; [0] = presented cycle
  //#### JO changed (2026-11-24): + dw on top; valid only for steps that write (not the window-filling dw steps)
  //reg [DW+SW+30:0] tagp [0:TD];                // {dw, rq, src, bias, tok[1:0], valid, last, reset, dst}; [0] = presented cycle
  //#### JO changed (2026-12-07, O2): + op on top
  //reg [DW+SW+31:0] tagp [0:TD];                // {op, dw, rq, src, bias, tok[1:0], valid, last, reset, dst}; [0] = presented cycle
  //#### JO changed (2026-12-12, OPG): + pg on top
  //#### JO added (2026-12-12, BF): the bias_base queue (at most two bias_add instructions between sa_uexp's take and this issue: each
  //#### has more steps than the FIFOs hold) and the bias row of the head step: bias_base at the instruction's first step, b_cur + 1 at
  //#### the first step of a later outer iteration, else b_cur
  reg  [DW-1:0] bbq [0:3];
  reg  [2:0]    bbw = 3'd0, bbr = 3'd0;
  reg  [DW-1:0] b_cur = 0, b_nx = 0;
  wire [DW-1:0] h_ba = h_if ? bbq[bbr[1:0]] : h_of ? b_nx : b_cur;
  always @(posedge clk) begin
    if (s_bb_tvalid) bbq[bbw[1:0]] <= s_bb_tdata;
    if (rst) begin bbw <= 0; bbr <= 0; end
    else begin
      if (BF && s_bb_tvalid) bbw <= bbw + 1'b1;
      if (BF && issue && h_bf && h_if) bbr <= bbr + 1'b1;
    end
    if (BF && issue && h_bf) begin b_cur <= h_ba; b_nx <= h_ba + 1'b1; end
  end
`ifndef SYNTHESIS
  always @(posedge clk) if (BF && !rst && s_bb_tvalid && bbw - bbr >= 3'd4) $display("ERR sa_ctrl: bias_base queue overflow at %0t", $realtime);
  always @(posedge clk) if (BF && !rst && issue && h_bf && h_if && bbw == bbr) $display("ERR sa_ctrl: bias_base queue empty at %0t", $realtime);
`endif
  //#### JO changed (2026-12-12, BF): + {baddr, bf} on top (DW + 1 bits, always: 0 without BF)
  reg [2*DW+SW+33:0] tagp [0:TD];              // {baddr, bf, pg, op, dw, rq, src, bias, tok[1:0], valid, last, reset, dst}; [0] = presented cycle
  integer t;
  always @(posedge clk) begin
    tagp[0] <= rst ? {(2*DW+SW+34){1'b0}} : {h_ba, h_bf, h_pg, h_op, h_dw, h_rq, h_src, h_bias, h_tok, issue && h_wr, h_last, h_reset, h_dst};
    for (t = 1; t <= TD; t = t + 1) tagp[t] <= rst ? {(2*DW+SW+34){1'b0}} : tagp[t-1];
  end
  assign tag_pg    = tagp[TD][DW+SW+32];
  assign tag_bf    = tagp[TD][DW+SW+33];
  assign tag_baddr = tagp[TD][DW+SW+34 +: DW];
  //#### JO added (2026-12-12, BF): the read address chosen from tagp[0] into a pipeline of its own aligned with tagp (rap[t] with
  //#### tagp[t]), so sa_rmw's acc read address is a register (the 3:1 choice before the BRAM address missed 580 MHz by 0.15 ns)
  reg  [DW-1:0] rap [1:TD];
  wire [DW-1:0] t0_dst = tagp[0][DW-1:0], t0_src = tagp[0][DW+6 +: DW], t0_ba = tagp[0][DW+SW+34 +: DW];
  wire          t0_bias = tagp[0][DW+5], t0_bf = tagp[0][DW+SW+33];
  always @(posedge clk) begin
    rap[1] <= t0_bias ? t0_src : t0_bf ? t0_ba : t0_dst;
    for (t = 2; t <= TD; t = t + 1) rap[t] <= rap[t-1];
  end
  assign tag_ra = rap[TD];
  assign tag_op    = tagp[TD][DW+SW+31];
  assign tag_op_e  = tagp[TD-1][DW+SW+31];
  assign tag_op_e3 = tagp[TD-3][DW+SW+31];
  assign tag_dw_e2 = tagp[TD-2][DW+SW+30];
  assign tag_dw    = tagp[TD][DW+SW+30];
  assign tag_dw_e  = tagp[TD-1][DW+SW+30];
  assign tag_rq    = tagp[TD][DW+SW+29:DW+SW+6];
  assign tag_bias  = tagp[TD][DW+5];
  assign tag_src   = tagp[TD][DW+SW+5:DW+6];
  assign tag_valid = tagp[TD][DW+2];
  assign tag_last  = tagp[TD][DW+1];
  assign tag_reset = tagp[TD][DW];
  assign tag_dst   = tagp[TD][DW-1:0];
  assign tag_tok   = tagp[TD][DW+4:DW+3];

  reg any_tag;
  always @(*) begin
    any_tag = 1'b0;
    for (t = 0; t <= TD; t = t + 1) any_tag = any_tag | tagp[t][DW+2];
  end
  assign idle = f_empty && !any_tag;
endmodule
