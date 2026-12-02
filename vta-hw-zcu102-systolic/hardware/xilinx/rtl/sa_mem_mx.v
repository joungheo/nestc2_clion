// #### JO added (2026-12-01, docs/evta_fusion_gemm_design.md §10): the inp / acc / out SRAMs of gemm_sa_mx as banks (inferred
// BRAM), with the ports of the other modules seeing one memory each, as before:
//   acc: NB banks by entry mod NB (entry e in bank e % NB at row e / NB), 512 bits, read latency 2 on both ports.
//        port A = sel ? gemm_sa_mx acc read (per bank) : HLS acc A;  port B = sel ? gemm_sa_mx acc write : HLS acc B.
//   out: NB banks the same way, 128 bits.  port A = sel ? gemm_sa_mx out write : HLS out (read latency 1);
//        port B = store read (read latency LS: 1, or 2 with the output register).
//   inp: P = 2 banks by entry parity, 128 bits.  port A = load write; port B = gemm_sa_mx read (read latency 2).
// #### JO changed (2026-12-02): the banks are XPM memories (xpm_memory_tdpram / sdpram, output register in the BRAM).
// A logical port (HLS, load, store) addresses entry e as before (byte address e * bytes per entry); its enable / write
// enables go to bank e % NB at row e / NB, its read data comes from the bank of the address LAT cycles before.
// sel: registered busy of gemm_sa_mx (as gemm_sa_bd): compute never touches acc / out while gemm_sa has work.
`timescale 1ns / 1ps
module sa_mem_mx #(
  parameter DW = 12,                // log2 acc / out entries
  parameter SW = 12,                // log2 inp entries
  parameter NB = 4,                 // acc / out banks
  parameter LB = 2,                 // log2 NB
  parameter LS = 2,                 // store read latency on out port B
  parameter N = 16
) (
  input  wire                  clk,
  input  wire                  sel,
  // gemm_sa_mx
  input  wire [1:0]            mx_inp_en,
  input  wire [2*(SW-1)-1:0]   mx_inp_addr,
  output wire [2*8*N-1:0]      mx_inp_data,
  input  wire [NB-1:0]         mx_acc_rd_en,
  input  wire [NB*(DW-LB)-1:0] mx_acc_rd_addr,
  output wire [NB*32*N-1:0]    mx_acc_rd_data,
  input  wire [NB-1:0]         mx_acc_wr_en,
  input  wire [NB*(DW-LB)-1:0] mx_acc_wr_addr,
  input  wire [NB*32*N-1:0]    mx_acc_wr_data,
  input  wire [NB-1:0]         mx_out_wr_en,
  input  wire [NB*(DW-LB)-1:0] mx_out_wr_addr,
  input  wire [NB*8*N-1:0]     mx_out_wr_data,
  // HLS compute acc A / B (entry addresses), out
  input  wire [DW-1:0]         ha_addr,
  input  wire                  ha_en,
  input  wire [4*N-1:0]        ha_we,
  input  wire [32*N-1:0]       ha_din,
  output wire [32*N-1:0]       ha_dout,
  input  wire [DW-1:0]         hb_addr,
  input  wire                  hb_en,
  input  wire [4*N-1:0]        hb_we,
  input  wire [32*N-1:0]       hb_din,
  output wire [32*N-1:0]       hb_dout,
  input  wire [DW-1:0]         ho_addr,
  input  wire                  ho_en,
  input  wire [N-1:0]          ho_we,
  input  wire [8*N-1:0]        ho_din,
  output wire [8*N-1:0]        ho_dout,
  // load: inp write;  store: out read
  input  wire [SW-1:0]         li_addr,
  input  wire                  li_en,
  input  wire [N-1:0]          li_we,
  input  wire [8*N-1:0]        li_din,
  input  wire [DW-1:0]         so_addr,
  input  wire                  so_en,
  output wire [8*N-1:0]        so_dout
);
  localparam RA = DW - LB;          // bank row bits (acc / out)
  localparam RI = SW - 1;           // inp bank row bits
  genvar b, k;
  integer i;

  // ---------------- acc ----------------
  reg [LB-1:0] ha_b1, ha_b2, hb_b1, hb_b2;
  always @(posedge clk) begin
    ha_b1 <= ha_addr[LB-1:0]; ha_b2 <= ha_b1;
    hb_b1 <= hb_addr[LB-1:0]; hb_b2 <= hb_b1;
  end
  wire [32*N-1:0] acc_qa [0:NB-1];
  wire [32*N-1:0] acc_qb [0:NB-1];
  generate
    for (b = 0; b < NB; b = b + 1) begin : acc
      wire          ea = sel ? 1'b1 : (ha_en && ha_addr[LB-1:0] == b);   // read enable stays 1 for gemm_sa (gemm_sa_bd)
      wire [RA-1:0] aa = sel ? mx_acc_rd_addr[RA*b +: RA] : ha_addr[DW-1:LB];
      wire [4*N-1:0] wa = sel ? {4*N{1'b0}} : (ha_addr[LB-1:0] == b ? ha_we : {4*N{1'b0}});
      wire          eb = sel ? mx_acc_wr_en[b] : (hb_en && hb_addr[LB-1:0] == b);
      wire [RA-1:0] ab = sel ? mx_acc_wr_addr[RA*b +: RA] : hb_addr[DW-1:LB];
      wire [4*N-1:0] wb = sel ? {4*N{mx_acc_wr_en[b]}} : (hb_addr[LB-1:0] == b ? hb_we : {4*N{1'b0}});
      wire [32*N-1:0] db = sel ? mx_acc_wr_data[32*N*b +: 32*N] : hb_din;
      wire [32*N-1:0] qa, qb;
      //#### JO changed (2026-12-02): XPM memory (the inferred BRAM kept its read registers in the fabric: -1.72 ns)
      xpm_memory_tdpram #(
        .MEMORY_SIZE(32 * N * (1 << RA)), .MEMORY_PRIMITIVE("block"), .CLOCKING_MODE("common_clock"),
        .WRITE_DATA_WIDTH_A(32 * N), .READ_DATA_WIDTH_A(32 * N), .BYTE_WRITE_WIDTH_A(8), .ADDR_WIDTH_A(RA), .READ_LATENCY_A(2),
        .WRITE_MODE_A("read_first"),
        .WRITE_DATA_WIDTH_B(32 * N), .READ_DATA_WIDTH_B(32 * N), .BYTE_WRITE_WIDTH_B(8), .ADDR_WIDTH_B(RA), .READ_LATENCY_B(2),
        .WRITE_MODE_B("read_first"), .MEMORY_INIT_FILE("none"), .USE_MEM_INIT(0), .ECC_MODE("no_ecc"),
        .AUTO_SLEEP_TIME(0), .WAKEUP_TIME("disable_sleep"), .MESSAGE_CONTROL(0), .USE_EMBEDDED_CONSTRAINT(0)
      ) m (
        .clka(clk), .rsta(1'b0), .ena(ea), .regcea(1'b1), .wea(wa), .addra(aa), .dina(ha_din), .douta(qa),
        .clkb(clk), .rstb(1'b0), .enb(eb), .regceb(1'b1), .web(wb), .addrb(ab), .dinb(db), .doutb(qb),
        .sleep(1'b0), .injectsbiterra(1'b0), .injectdbiterra(1'b0), .injectsbiterrb(1'b0), .injectdbiterrb(1'b0),
        .sbiterra(), .dbiterra(), .sbiterrb(), .dbiterrb());
      assign acc_qa[b] = qa;
      assign acc_qb[b] = qb;
      assign mx_acc_rd_data[32*N*b +: 32*N] = qa;
    end
  endgenerate
  assign ha_dout = acc_qa[ha_b2];
  assign hb_dout = acc_qb[hb_b2];

  // ---------------- out ----------------
  reg [LB-1:0] ho_b1;
  reg [LB-1:0] so_b [0:LS-1];
  always @(posedge clk) begin
    ho_b1 <= ho_addr[LB-1:0];
    so_b[0] <= so_addr[LB-1:0];
    for (i = 1; i < LS; i = i + 1) so_b[i] <= so_b[i-1];
  end
  wire [8*N-1:0] out_qa [0:NB-1];
  wire [8*N-1:0] out_qb [0:NB-1];
  generate
    for (b = 0; b < NB; b = b + 1) begin : out
      wire          ea = sel ? mx_out_wr_en[b] : (ho_en && ho_addr[LB-1:0] == b);
      wire [RA-1:0] aa = sel ? mx_out_wr_addr[RA*b +: RA] : ho_addr[DW-1:LB];
      wire [N-1:0]  wa = sel ? {N{mx_out_wr_en[b]}} : (ho_addr[LB-1:0] == b ? ho_we : {N{1'b0}});
      wire [8*N-1:0] da = sel ? mx_out_wr_data[8*N*b +: 8*N] : ho_din;
      wire [8*N-1:0] qa, qb;
      xpm_memory_tdpram #(
        .MEMORY_SIZE(8 * N * (1 << RA)), .MEMORY_PRIMITIVE("block"), .CLOCKING_MODE("common_clock"),
        .WRITE_DATA_WIDTH_A(8 * N), .READ_DATA_WIDTH_A(8 * N), .BYTE_WRITE_WIDTH_A(8), .ADDR_WIDTH_A(RA), .READ_LATENCY_A(1),
        .WRITE_MODE_A("read_first"),
        .WRITE_DATA_WIDTH_B(8 * N), .READ_DATA_WIDTH_B(8 * N), .BYTE_WRITE_WIDTH_B(8 * N), .ADDR_WIDTH_B(RA), .READ_LATENCY_B(LS),
        .WRITE_MODE_B("read_first"), .MEMORY_INIT_FILE("none"), .USE_MEM_INIT(0), .ECC_MODE("no_ecc"),
        .AUTO_SLEEP_TIME(0), .WAKEUP_TIME("disable_sleep"), .MESSAGE_CONTROL(0), .USE_EMBEDDED_CONSTRAINT(0)
      ) m (
        .clka(clk), .rsta(1'b0), .ena(ea), .regcea(1'b1), .wea(wa), .addra(aa), .dina(da), .douta(qa),
        .clkb(clk), .rstb(1'b0), .enb(so_en && so_addr[LB-1:0] == b), .regceb(1'b1), .web(1'b0), .addrb(so_addr[DW-1:LB]),
        .dinb({8*N{1'b0}}), .doutb(qb),
        .sleep(1'b0), .injectsbiterra(1'b0), .injectdbiterra(1'b0), .injectsbiterrb(1'b0), .injectdbiterrb(1'b0),
        .sbiterra(), .dbiterra(), .sbiterrb(), .dbiterrb());
      assign out_qa[b] = qa;
      assign out_qb[b] = qb;
    end
  endgenerate
  assign ho_dout = out_qa[ho_b1];
  assign so_dout = out_qb[so_b[LS-1]];

  // ---------------- inp ----------------
  generate
    for (b = 0; b < 2; b = b + 1) begin : inp
      wire [8*N-1:0] q;
      xpm_memory_sdpram #(
        .MEMORY_SIZE(8 * N * (1 << RI)), .MEMORY_PRIMITIVE("block"), .CLOCKING_MODE("common_clock"),
        .WRITE_DATA_WIDTH_A(8 * N), .BYTE_WRITE_WIDTH_A(8), .ADDR_WIDTH_A(RI),
        .READ_DATA_WIDTH_B(8 * N), .ADDR_WIDTH_B(RI), .READ_LATENCY_B(2), .WRITE_MODE_B("read_first"),
        .MEMORY_INIT_FILE("none"), .USE_MEM_INIT(0), .ECC_MODE("no_ecc"),
        .AUTO_SLEEP_TIME(0), .WAKEUP_TIME("disable_sleep"), .MESSAGE_CONTROL(0), .USE_EMBEDDED_CONSTRAINT(0)
      ) m (
        .clka(clk), .ena(li_en && li_addr[0] == b), .wea(li_we), .addra(li_addr[SW-1:1]), .dina(li_din),
        .clkb(clk), .rstb(1'b0), .enb(1'b1), .regceb(1'b1), .addrb(mx_inp_addr[RI*b +: RI]), .doutb(q),   // read enable stays 1
        .sleep(1'b0), .injectsbiterra(1'b0), .injectdbiterra(1'b0), .sbiterrb(), .dbiterrb());
      assign mx_inp_data[8*N*b +: 8*N] = q;
    end
  endgenerate
endmodule
