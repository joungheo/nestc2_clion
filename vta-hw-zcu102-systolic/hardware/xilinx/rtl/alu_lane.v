// #### JO added (2026-12-18, docs/evta_resource_shrink.md 9): one lane of the RTL ALU (rtl/compute_rtl.v): compute's ALU moved from
// HLS (vta.cc alu(): alu_lane() + the MUL immediate + requant() + rq_acc; two such 16-lane data paths there, one per loop) to
// one data path for both kinds of instruction. Same arithmetic as vta.cc:
//   r = MIN / MAX / ADD / SHR (y[4:0] signed: a negative amount shifts left) of x and y, or the low 32 bits of x * imm
//   o = rq_en ? clip((r + round) >> rq_shift, rq_lo, rq_hi) : r[7:0]        (round as requant(): mode 1 / 2, none with shift 0)
//   d = rq_acc && rq_en ? sign-extended o : r
// SHARE = 0: its own shifter for SHR and for the requantize (every instruction of the ISA).
// SHARE = 1: one shifter. An SHR instruction then has no requantize shift of its own (rq_shift must be 0 with SHR: the
//            shifter takes y[4:0]); its rq clip still works.
// NOLEFT = 1: SHR shifts right only (amount y[4:0] unsigned 0..31; the ISA takes it signed and shifts left when negative).
// Latency: x / y in cycle k -> d / o in cycle k + 5 (MUL: k + 7, the product has two more stages); op and the rq fields are
// constant over an instruction. clr: d = 0 (the zero entries of compute's acc LOAD are written through this register).
`timescale 1ns / 1ps
module alu_lane #(parameter SHARE = 0, parameter NOLEFT = 0) (
  input  wire        clk,
  //#### JO changed (2026-12-19, docs/evta_resource_shrink.md 10.5): the instruction's fields and clr arrive as *_i and are
  //#### registered here, one copy per lane (they fanned out from compute's ins register to 16 lanes: -0.46 ns in the first
  //#### placement). They are constant over an instruction and set cycles before its first entry, so the stage changes
  //#### nothing but clr (d = 0 one cycle later than before; compute delays its write strobe).
  input  wire [2:0]  op_i,          // 0 MIN, 1 MAX, 2 ADD, 3 SHR, 4 MUL (imm)
  input  wire [31:0] x, y_i,        // dst entry, src entry
  input  wire        use_imm_i,
  input  wire [15:0] imm_i,
  input  wire        rq_en_i, rq_acc_i,
  input  wire [1:0]  rq_round_i,
  input  wire [4:0]  rq_shift_i,
  input  wire [7:0]  rq_lo_i, rq_hi_i,
  input  wire        clr_i,
  output reg  [31:0] d,
  output reg  [7:0]  o
);
  (* dont_touch = "true" *) reg [2:0] op; (* dont_touch = "true" *) reg use_imm; (* dont_touch = "true" *) reg [15:0] imm;
  (* dont_touch = "true" *) reg rq_en, rq_acc, clr, rnd_on, rnd2;
  (* dont_touch = "true" *) reg [4:0] rq_shift; (* dont_touch = "true" *) reg [7:0] rq_lo, rq_hi; (* dont_touch = "true" *) reg [31:0] hm1;
  wire shr_sh_i = SHARE != 0 && op_i == 3'd3;
  wire rnd_on_i = !shr_sh_i && rq_round_i != 0 && rq_shift_i != 0;
  always @(posedge clk) begin
    op <= op_i; use_imm <= use_imm_i; imm <= imm_i; rq_en <= rq_en_i; rq_acc <= rq_acc_i; rq_shift <= rq_shift_i;
    rq_lo <= rq_lo_i; rq_hi <= rq_hi_i; clr <= clr_i;
    rnd_on <= rnd_on_i; rnd2 <= rq_round_i == 2'd2;
    hm1 <= rnd_on_i ? (32'd1 << (rq_shift_i - 1'b1)) - 32'd1 : 32'd0;      // half - 1; the + 1 is the adder's carry in
  end
  wire [31:0] y = use_imm ? {{16{imm[15]}}, imm} : y_i;
  // ---- stage 1: inputs ----
  reg [31:0] x1, y1; reg [15:0] m1;
  always @(posedge clk) begin x1 <= x; y1 <= y; m1 <= imm; end
  // ---- the product (DSP, 3 stages) ----
  (* use_dsp = "yes" *) reg signed [31:0] p2, p3;
  reg signed [31:0] xa; reg signed [15:0] ma;
  always @(posedge clk) begin xa <= x1; ma <= m1; p2 <= xa * ma; p3 <= p2; end
  // ---- stage 2: MIN / MAX / ADD / (SHR) ----
  wire lt = $signed(x1) < $signed(y1);
  wire [31:0] mm = (lt ^ (op == 3'd1)) ? x1 : y1;       // MIN: lt ? x : y, MAX: lt ? y : x
  wire [31:0] ad = x1 + y1;
  wire signed [4:0] sa = y1[4:0];
  wire [4:0] nsa = -sa;
  // (the arithmetic shifts in wires of their own: inside a ?: with an unsigned branch >>> would be a logical shift)
  wire signed [31:0] x1s = x1;
  wire [31:0] sr5 = x1s >>> y1[4:0];
  wire [31:0] sr4 = x1s >>> y1[3:0];
  wire [31:0] sh = NOLEFT != 0 ? sr5 : sa[4] ? (x1 << nsa) : sr4;
  reg [31:0] r2; reg [4:0] s2;
  always @(posedge clk) begin
    r2 <= op == 3'd2 ? ad : (op == 3'd3 ? (SHARE != 0 ? x1 : sh) : mm);
    s2 <= y1[4:0];
  end
  // ---- stage 3: the product joins, round add ----
  wire [31:0] r3i = op == 3'd4 ? p3 : r2;
  wire shr_sh = SHARE != 0 && op == 3'd3;
  //wire rnd_on = !shr_sh && rq_round != 0 && rq_shift != 0;
  //wire [31:0] half = rnd_on ? ((32'd1 << (rq_shift - 1'b1)) - ((rq_round == 2'd2 && r3i[31]) ? 32'd1 : 32'd0)) : 32'd0;
  //#### JO changed (2026-12-19): half = hm1 + 1 - (round mode 2 && negative), hm1 registered with the fields
  wire cin = rnd_on && !(rnd2 && r3i[31]);
  wire s_left = NOLEFT == 0 && shr_sh && s2[4];
  wire [4:0] ns2 = -s2;
  reg [31:0] r3, t3; reg [4:0] a3; reg left3;
  always @(posedge clk) begin r3 <= r3i; t3 <= r3i + hm1 + {31'd0, cin}; a3 <= s_left ? ns2 : (shr_sh ? s2 : rq_shift); left3 <= s_left; end
  // ---- stage 4: shift ----
  reg [31:0] q4, r4;
  wire signed [31:0] t3s = t3;
  wire [31:0] qr = t3s >>> a3;
  always @(posedge clk) begin q4 <= left3 ? (t3 << a3) : qr; r4 <= r3; end
  // ---- stage 5: clip, select ----
  wire [31:0] rr = shr_sh ? q4 : r4;                             // the SHR result with one shifter
  wire [7:0]  c = $signed(q4) < $signed(rq_lo) ? rq_lo : ($signed(q4) > $signed(rq_hi) ? rq_hi : q4[7:0]);
  wire [7:0]  ov = rq_en ? c : rr[7:0];
  always @(posedge clk) begin
    o <= ov;
    if (clr) d <= 32'd0; else d <= (rq_acc && rq_en) ? {{24{ov[7]}}, ov} : rr;
  end
endmodule

// 16 lanes
module alu_lanes16 #(parameter SHARE = 0, parameter NOLEFT = 0) (
  input  wire         clk,
  input  wire [2:0]   op,
  input  wire [511:0] x, y,
  input  wire         use_imm,
  input  wire [15:0]  imm,
  input  wire         rq_en, rq_acc,
  input  wire [1:0]   rq_round,
  input  wire [4:0]   rq_shift,
  input  wire [7:0]   rq_lo, rq_hi,
  input  wire         clr,
  output wire [511:0] d,
  output wire [127:0] o
);
  genvar g;
  generate for (g = 0; g < 16; g = g + 1) begin : L
    alu_lane #(.SHARE(SHARE), .NOLEFT(NOLEFT)) u (.clk(clk), .op_i(op), .x(x[32*g +: 32]), .y_i(y[32*g +: 32]),
      .use_imm_i(use_imm), .imm_i(imm), .rq_en_i(rq_en), .rq_acc_i(rq_acc), .rq_round_i(rq_round),
      .rq_shift_i(rq_shift), .rq_lo_i(rq_lo), .rq_hi_i(rq_hi), .clr_i(clr), .d(d[32*g +: 32]), .o(o[8*g +: 8]));
  end endgenerate
endmodule
