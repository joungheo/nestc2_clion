// #### JO added (2026-11-29, MAC scaling study, docs/evta_gemm_scaling.md): gemm_sa_mx (PX, CA) with its memories for an
// out-of-context place and route, as ooc_gemm_mem.v (module ooc_bram from there): inp P banks, acc / out NB = P CA banks by
// entry mod NB, wgt 16 banks; the HLS ports go to bank addr % NB and their read data comes back through a NB:1 mux on the
// registered bank.  Every top port is registered.  Total sizes as 16/16/19/18 (inp 4096 x 128, wgt 16 x 2048 x 128, acc
// 4096 x 512, out 4096 x 128): the banks are 4096 / NB deep.
`timescale 1ns / 1ps
module ooc_gemm_mx_mem #(
  parameter PX = 1, CA = 2,
  parameter N = 16, DW = 12, SW = 12, WW = 11, L_RD = 2,
  parameter UWD = (PX ? DW + SW + WW + 33 : DW + SW + WW + 32),
  parameter P = PX + 1, NB = P * CA,
  parameter LB = (NB == 2) ? 1 : (NB == 4) ? 2 : 3, LP = PX
) (
  input  wire              clk,
  input  wire              rstn,
  input  wire [UWD-1:0]    s_uop_tdata,
  input  wire              s_uop_tvalid,
  output reg               s_uop_tready,
  input  wire [DW-1:0]     ks, input wire [WW-1:0] wko,
  output reg               m_done_tvalid, m_g2l_tvalid, m_g2s_tvalid,
  input  wire              li_en, input wire [SW-1:0] li_addr, input wire [127:0] li_data,                 // LOAD inp
  input  wire [N-1:0]      lw_en, input wire [WW-1:0] lw_addr, input wire [127:0] lw_data,                 // LOAD wgt
  input  wire              ha_en, ha_we, input wire [DW-1:0] ha_addr, input wire [511:0] ha_din, output reg [511:0] ha_dout,
  input  wire              hb_en, hb_we, input wire [DW-1:0] hb_addr, input wire [511:0] hb_din, output reg [511:0] hb_dout,
  input  wire              ho_en, ho_we, input wire [DW-1:0] ho_addr, input wire [127:0] ho_din, output reg [127:0] ho_dout
);
  localparam IA = SW - LP, AA = DW - LB;
  reg [UWD-1:0] u_d; reg u_v, rn; reg [DW-1:0] ks_r; reg [WW-1:0] wko_r;
  reg li_e; reg [SW-1:0] li_a; reg [127:0] li_d;
  reg [N-1:0] lw_e; reg [WW-1:0] lw_a; reg [127:0] lw_d;
  reg ha_e, ha_w, hb_e, hb_w, ho_e, ho_w; reg [DW-1:0] ha_a, hb_a, ho_a; reg [511:0] ha_di, hb_di; reg [127:0] ho_di;
  always @(posedge clk) begin
    u_d <= s_uop_tdata; u_v <= s_uop_tvalid; rn <= rstn; ks_r <= ks; wko_r <= wko;
    li_e <= li_en; li_a <= li_addr; li_d <= li_data; lw_e <= lw_en; lw_a <= lw_addr; lw_d <= lw_data;
    ha_e <= ha_en; ha_w <= ha_we; ha_a <= ha_addr; ha_di <= ha_din;
    hb_e <= hb_en; hb_w <= hb_we; hb_a <= hb_addr; hb_di <= hb_din;
    ho_e <= ho_en; ho_w <= ho_we; ho_a <= ho_addr; ho_di <= ho_din;
  end

  wire u_r, d_v, g2l_v, g2s_v, busy;
  wire [7:0] d_d;
  wire [P-1:0] inp_en;
  wire [P*IA-1:0] inp_addr;
  wire [P*128-1:0] inp_data;
  wire [NB-1:0] acc_rd_en, acc_wr_en, out_wr_en;
  wire [NB*AA-1:0] acc_rd_addr, acc_wr_addr, out_wr_addr;
  wire [NB*128-1:0] out_wr_data;
  wire [NB*512-1:0] acc_rd_data, acc_wr_data;
  wire [N-1:0] wgt_en; wire [WW*N-1:0] wgt_addr; wire [128*N-1:0] wgt_data;

  gemm_sa_mx #(.PX(PX), .CA(CA), .N(N), .DW(DW), .SW(SW), .WW(WW), .L_RD(L_RD)) sa (
    .clk(clk), .rstn(rn), .s_uop_tdata(u_d), .s_uop_tvalid(u_v), .s_uop_tready(u_r), .ks(ks_r), .wko(wko_r),
    .m_done_tdata(d_d), .m_done_tvalid(d_v), .m_done_tready(1'b1),
    .m_g2l_tvalid(g2l_v), .m_g2l_tready(1'b1), .m_g2s_tvalid(g2s_v), .m_g2s_tready(1'b1),
    .inp_en(inp_en), .inp_addr(inp_addr), .inp_data(inp_data), .wgt_en(wgt_en), .wgt_addr(wgt_addr), .wgt_data(wgt_data),
    .acc_rd_en(acc_rd_en), .acc_rd_addr(acc_rd_addr), .acc_rd_data(acc_rd_data),
    .acc_wr_en(acc_wr_en), .acc_wr_addr(acc_wr_addr), .acc_wr_data(acc_wr_data),
    .out_wr_en(out_wr_en), .out_wr_addr(out_wr_addr), .out_wr_data(out_wr_data), .busy(busy));
  always @(posedge clk) begin
    s_uop_tready <= u_r; m_done_tvalid <= d_v; m_g2l_tvalid <= g2l_v; m_g2s_tvalid <= g2s_v;
  end

  (* max_fanout = 64 *) reg sel;
  always @(posedge clk) sel <= rn ? busy : 1'b0;

  genvar j, b;
  generate
    for (j = 0; j < N; j = j + 1) begin : wgt
      ooc_bram #(.AW(WW), .W(128)) m (.clk(clk),
        .a_en(lw_e[j]), .a_we(1'b1), .a_addr(lw_a), .a_din(lw_d), .a_dout(),
        .b_en(1'b1), .b_we(1'b0), .b_addr(wgt_addr[WW*j +: WW]), .b_din(128'd0), .b_dout(wgt_data[128*j +: 128]));
    end
    for (b = 0; b < P; b = b + 1) begin : ibank
      wire [IA-1:0] lia = li_a[SW-1:LP];
      ooc_bram #(.AW(IA), .W(128)) inp (.clk(clk),
        .a_en(li_e && (P == 1 || li_a[0] == b)), .a_we(1'b1), .a_addr(lia), .a_din(li_d), .a_dout(),
        .b_en(1'b1), .b_we(1'b0), .b_addr(inp_addr[IA*b +: IA]), .b_din(128'd0), .b_dout(inp_data[128*b +: 128]));
    end
  endgenerate

  reg  [LB-1:0] has [0:1], hbs [0:1], hos [0:1];
  wire [NB*512-1:0] ha_do, hb_do;
  wire [NB*128-1:0] ho_do;
  always @(posedge clk) begin
    has[0] <= ha_a[LB-1:0]; has[1] <= has[0]; hbs[0] <= hb_a[LB-1:0]; hbs[1] <= hbs[0]; hos[0] <= ho_a[LB-1:0]; hos[1] <= hos[0];
    ha_dout <= ha_do[512*has[1] +: 512]; hb_dout <= hb_do[512*hbs[1] +: 512]; ho_dout <= ho_do[128*hos[1] +: 128];
  end
  generate
    for (b = 0; b < NB; b = b + 1) begin : bank
      wire hab = ha_a[LB-1:0] == b, hbb = hb_a[LB-1:0] == b, hob = ho_a[LB-1:0] == b;
      wire [AA-1:0] haa = ha_a[DW-1:LB], hba = hb_a[DW-1:LB], hoa = ho_a[DW-1:LB];
      ooc_bram #(.AW(AA), .W(512)) acc (.clk(clk),
        .a_en(sel ? 1'b1 : ha_e && hab), .a_we(sel ? 1'b0 : ha_w), .a_addr(sel ? acc_rd_addr[AA*b +: AA] : haa),
        .a_din(ha_di), .a_dout(ha_do[512*b +: 512]),
        .b_en(sel ? acc_wr_en[b] : hb_e && hbb), .b_we(sel ? 1'b1 : hb_w), .b_addr(sel ? acc_wr_addr[AA*b +: AA] : hba),
        .b_din(sel ? acc_wr_data[512*b +: 512] : hb_di), .b_dout(hb_do[512*b +: 512]));
      assign acc_rd_data[512*b +: 512] = ha_do[512*b +: 512];
      ooc_bram #(.AW(AA), .W(128)) out (.clk(clk),
        .a_en(sel ? out_wr_en[b] : ho_e && hob), .a_we(sel ? 1'b1 : ho_w), .a_addr(sel ? out_wr_addr[AA*b +: AA] : hoa),
        .a_din(sel ? out_wr_data[128*b +: 128] : ho_di), .a_dout(ho_do[128*b +: 128]),
        .b_en(1'b0), .b_we(1'b0), .b_addr({AA{1'b0}}), .b_din(128'd0), .b_dout());
    end
  endgenerate
endmodule
