// #### JO added (2026-12-03, docs/evta_gemm_2clk.md §6): program and expected result for rtl/tb/tb_g2sys.sv (the HLS compute RTL with
// gemm_2clk_bd). A random compute program (uop LOADs, bias LOADs, GEMMs with reset / bias / rq / dw / tokens, FINISH) on random inp /
// wgt, run through vta.cc compute() (C simulation, VTA_GEMM_2CLK: the sent instruction word is decoded and expanded as sa_uexp.v).
// Writes into <dir>: insn.hex (256 bit), uop.hex (64 bit DRAM words), bias.hex (128 bit DRAM words), inp.hex, wgt<k>.hex (128 bit),
// acc_exp.hex (512 bit), out_exp.hex (128 bit), tok.txt (g2l g2s count).   usage: g2sys_gen <dir> <seed> <gemm insns | rec_*.txt>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "../src/vta.h"

static unsigned rs;
static unsigned rnd() { rs = rs * 1103515245u + 12345u; return (rs >> 8) & 0xffffff; }

static bus_T inp_mem[VTA_INP_BUFF_DEPTH][INP_MAT_AXI_RATIO];
static bus_T wgt_mem[VTA_WGT_BUFF_DEPTH][WGT_MAT_AXI_RATIO];
static bus_T out_mem[VTA_OUT_BUFF_DEPTH][OUT_MAT_AXI_RATIO];   //#### JO (2026-12-12): VTA_OUT_BUFF_DEPTH (VTA_OPG: two pages)
static bus_T acc_mem[VTA_ACC_BUFF_DEPTH][ACC_MAT_AXI_RATIO];
static uop_T uop_ext[VTA_UOP_BUFF_DEPTH];

static const int NU = 1024;        // uops in DRAM
static const int NB = 256;         // bias rows in DRAM
static uop_T uops[NU];
static bus_T bias[NB * ACC_MAT_AXI_RATIO];

template <int W> static void hexw(FILE *f, ap_uint<W> v) {
  for (int i = W / 4 - 1; i >= 0; i--) fprintf(f, "%x", (unsigned) v.range(4 * i + 3, 4 * i));
  fprintf(f, "\n");
}

static insn_T mem_insn(int mt, int sram, int dram, int xs) {
  insn_T r = 0;
  VTAMemInsn &m = *((VTAMemInsn *) &r);
  m.opcode = VTA_OPCODE_LOAD;
  m.memory_type = mt;
  m.sram_base = sram; m.dram_base = dram;
  m.y_size = 1; m.x_size = xs; m.x_stride = xs;
  return r;
}

int main(int argc, char **argv) {
  if (argc < 4) { fprintf(stderr, "usage: %s <dir> <seed> <gemm insns>\n", argv[0]); return 1; }
  std::string dir = argv[1];
  rs = atoi(argv[2]);
  int ng = atoi(argv[3]);   // or a rec_*.txt (below)
  for (int i = 0; i < VTA_INP_BUFF_DEPTH; i++)
    for (int j = 0; j < INP_MAT_AXI_RATIO; j++)
      for (int k = 0; k < VTA_BUS_WIDTH / 32; k++) inp_mem[i][j].range(32 * k + 31, 32 * k) = rnd() ^ (rnd() << 8);
  for (int i = 0; i < VTA_WGT_BUFF_DEPTH; i++)
    for (int j = 0; j < WGT_MAT_AXI_RATIO; j++)
      for (int k = 0; k < VTA_BUS_WIDTH / 32; k++) wgt_mem[i][j].range(32 * k + 31, 32 * k) = rnd() ^ (rnd() << 8);
  //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.10): WCLIP=1: no weight -128 (the packed GEMM, gemm_sa PK)
  if (getenv("WCLIP") && atoi(getenv("WCLIP")))
    for (int i = 0; i < VTA_WGT_BUFF_DEPTH; i++)
      for (int j = 0; j < WGT_MAT_AXI_RATIO; j++)
        for (int k = 0; k < VTA_BUS_WIDTH / 8; k++)
          if (wgt_mem[i][j].range(8 * k + 7, 8 * k) == 0x80) wgt_mem[i][j].range(8 * k + 7, 8 * k) = 0x81;
  for (int i = 0; i < NU; i++) {
    uop_T u = 0;
    u.range(VTA_UOP_GEM_0_1, VTA_UOP_GEM_0_0) = rnd();
    u.range(VTA_UOP_GEM_1_1, VTA_UOP_GEM_1_0) = rnd();
    u.range(VTA_UOP_GEM_2_1, VTA_UOP_GEM_2_0) = rnd();
    u[VTA_UOP_DW_EMIT] = rnd() & 1;
    uops[i] = u;
  }
  for (int i = 0; i < NB * ACC_MAT_AXI_RATIO; i++)
    for (int k = 0; k < VTA_BUS_WIDTH / 32; k++) bias[i].range(32 * k + 31, 32 * k) = (int) (rnd() & 0xfff) - 2048;

  // program: uop LOAD [0, 256) from DRAM 0; per GEMM sometimes a uop LOAD of another 256 (the instructions only use the uops loaded
  // in SRAM [0, 512)), sometimes a bias LOAD; FINISH
  std::vector<insn_T> prog;
  int g2l = 0, g2s = 0;
  //#### a vtalib EVTA_REPLAY_DUMP rec_*.txt instead (3rd argument not a number): its compute-queue instructions (uop / acc LOADs,
  //#### GEMMs; no tokens) and uops, the uop LOADs from DRAM 0 (the dump's uops are listed from SRAM 0), the acc LOADs from bias row 0
  if (argv[3][0] < '0' || argv[3][0] > '9') {
    FILE *rf = fopen(argv[3], "r");
    if (!rf) { perror(argv[3]); return 1; }
    char line[512];
    while (fgets(line, sizeof line, rf)) {
      char op[16], fl[16]; int idx;
      if (!strncmp(line, "uop ", 4)) {
        int i, d, sr, w;
        if (sscanf(line, "uop %d %d %d %d", &i, &d, &sr, &w) == 4 && i < NU) {
          uop_T u = 0;
          u.range(VTA_UOP_GEM_0_1, VTA_UOP_GEM_0_0) = d; u.range(VTA_UOP_GEM_1_1, VTA_UOP_GEM_1_0) = sr;
          u.range(VTA_UOP_GEM_2_1, VTA_UOP_GEM_2_0) = w; uops[i] = u;
        }
        continue;
      }
      if (sscanf(line, "%d %15s %15s", &idx, op, fl) < 2) continue;
      if (!strcmp(op, "LOAD")) {
        int mt, sram, xs; long long dram;
        if (sscanf(line, "%*d LOAD %*s mem %d sram %d dram %lld y %*d x %d", &mt, &sram, &dram, &xs) != 4) continue;
        if (mt == VTA_MEM_ID_UOP && xs > 0) prog.push_back(mem_insn(VTA_MEM_ID_UOP, sram, 0, xs));
        if (mt == VTA_MEM_ID_ACC && xs > 0) prog.push_back(mem_insn(VTA_MEM_ID_ACC, sram, 0, xs));
      } else if (!strcmp(op, "GEMM")) {
        int rs_, ub, ue, io, ii, dfo, dfi, sfo, sfi, wfo, wfi, rqe, rqs, rql, rqh;
        if (sscanf(line, "%*d GEMM %*s reset %d uop %d %d iter %d %d dst %d %d src %d %d wgt %d %d rq %d %d %d %d", &rs_, &ub, &ue,
                   &io, &ii, &dfo, &dfi, &sfo, &sfi, &wfo, &wfi, &rqe, &rqs, &rql, &rqh) != 15) continue;
        insn_T q = 0;
        VTAGemInsn &i = *((VTAGemInsn *) &q);
        i.opcode = VTA_OPCODE_GEMM; i.reset_reg = rs_ != 0; i.bias_reset = rs_ == 2;
        i.uop_bgn = ub; i.uop_end = ue; i.iter_out = io; i.iter_in = ii;
        i.dst_factor_out = dfo; i.dst_factor_in = dfi; i.src_factor_out = sfo; i.src_factor_in = sfi;
        i.wgt_factor_out = wfo; i.wgt_factor_in = wfi; i.rq_en = rqe; i.rq_shift = rqs; i.rq_lo = rql; i.rq_hi = rqh;
        i.rq_round = rqe ? 1 : 0;
        prog.push_back(q);
      }
    }
    fclose(rf);
    ng = 0;
  } else {
  prog.push_back(mem_insn(VTA_MEM_ID_UOP, 0, 0, 256));
  prog.push_back(mem_insn(VTA_MEM_ID_UOP, 256, 256, 256));
  //#### JO added (2026-12-04): UHALF=1: the GEMMs keep to one half of [0, 512) for a while and most uop LOADs go to the other half,
  //#### so the token-free uop LOADs that do not wait for gemm_2clk (vta.cc sa_ulo / sa_uhi) are exercised
  const bool uhalf = getenv("UHALF") && atoi(getenv("UHALF"));
  int half = 0;
  for (int g = 0; g < ng; g++) {
    int r = rnd() % (uhalf ? 4 : 16);
    if (uhalf && rnd() % 8 == 0) half ^= 1;
    if (r == 0) {
      int h = uhalf ? (rnd() % 4 ? half ^ 1 : half) : rnd() % 2;
      prog.push_back(mem_insn(VTA_MEM_ID_UOP, h * 256, (rnd() % 4) * 256, 256));
    }
    if (r == 1) prog.push_back(mem_insn(VTA_MEM_ID_ACC, rnd() % (VTA_ACC_BUFF_DEPTH - 16), (rnd() % (NB - 16)), 1 + rnd() % 16));
    insn_T q = 0;
    VTAGemInsn &i = *((VTAGemInsn *) &q);
    i.opcode = VTA_OPCODE_GEMM;
    int len = (rnd() % 3 == 0) ? 1 : 1 + rnd() % 24;
    i.uop_bgn = uhalf ? half * 256 + rnd() % (256 - len) : rnd() % (512 - len); i.uop_end = i.uop_bgn + len;
    i.iter_out = 1 + rnd() % 4; i.iter_in = 1 + rnd() % 4;
    i.dst_factor_out = rnd(); i.dst_factor_in = rnd(); i.src_factor_out = rnd(); i.src_factor_in = rnd();
    i.wgt_factor_out = rnd(); i.wgt_factor_in = rnd();
    i.reset_reg = rnd() % 4 == 0;
    i.bias_reset = i.reset_reg && (rnd() & 1);
    //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9): NOBIAS=1: no bias reset (an "_o2" gemm_2clk_bd reads a bias row's src
    //#### in the acc half of its dst, the C model the flat acc; the random src / dst here do not keep to that; tb_gemm_sa_o2 tests it)
    if (getenv("NOBIAS") && atoi(getenv("NOBIAS"))) i.bias_reset = 0;
    i.rq_en = rnd() & 1; i.rq_round = rnd() % 3; i.rq_shift = rnd() % 32;
    i.rq_lo = (int) (rnd() % 256) - 128; i.rq_hi = (int) (rnd() % 256) - 128;
    if (i.rq_hi < i.rq_lo) { int t = i.rq_hi; i.rq_hi = i.rq_lo; i.rq_lo = t; }
    i.dw_win = 0;   // dw window steps need emit on the last uop of the run (vtalib); tested by tb_gemm_2clk
#ifdef VTA_OPG
    i.out_page = rnd() & 1;   //#### JO added (2026-12-12): the out page of each GEMM at random
#endif
#ifdef VTA_BFOLD
    //#### JO added (2026-12-12): a third of the GEMMs that are not resets start from bias rows at a random base
    if (!i.reset_reg && rnd() % 3 == 0) { i.bias_add = 1; i.bias_base = rnd() % VTA_ACC_BUFF_DEPTH; }
#endif
    i.push_prev_dep = rnd() % 3 == 0; i.push_next_dep = rnd() % 3 == 0;
    g2l += i.push_prev_dep; g2s += i.push_next_dep;
    prog.push_back(q);
  }
  }
  { insn_T q = 0; VTAGenericInsn &f = *((VTAGenericInsn *) &q); f.opcode = VTA_OPCODE_FINISH; prog.push_back(q); }

  // the C model
  hls::stream<insn_T> gq;
  hls::stream<bool> l2g, s2g, g2lq, g2sq, gdone;
  hls::stream<sa_uop_T> guop;
  for (auto &q : prog) gq.write(q);
  volatile uint32_t done = 0;
  for (size_t n = 0; n < prog.size(); n++)
    compute(done, (volatile uop_T *) uops, (volatile bus_T *) bias, gq, l2g, s2g, g2lq, g2sq, inp_mem, wgt_mem, out_mem,
            acc_mem, guop, gdone, uop_ext);
  int cl = 0, cs = 0;
  while (!g2lq.empty()) { g2lq.read(); cl++; }
  while (!g2sq.empty()) { g2sq.read(); cs++; }
  if (cl != g2l || cs != g2s) printf("WARN tokens %d/%d %d/%d\n", cl, g2l, cs, g2s);

  FILE *f;
  f = fopen((dir + "/insn.hex").c_str(), "w"); for (auto &q : prog) hexw<VTA_INS_WIDTH>(f, q); fclose(f);
  f = fopen((dir + "/uop.hex").c_str(), "w"); for (int i = 0; i < NU; i++) hexw<VTA_UOP_WIDTH>(f, uops[i]); fclose(f);
  f = fopen((dir + "/bias.hex").c_str(), "w"); for (int i = 0; i < NB * ACC_MAT_AXI_RATIO; i++) hexw<VTA_BUS_WIDTH>(f, bias[i]); fclose(f);
  f = fopen((dir + "/inp.hex").c_str(), "w");
  for (int i = 0; i < VTA_INP_BUFF_DEPTH; i++) hexw<VTA_BUS_WIDTH>(f, inp_mem[i][0]);
  fclose(f);
  for (int k = 0; k < WGT_MAT_AXI_RATIO; k++) {
    f = fopen((dir + "/wgt" + std::to_string(k) + ".hex").c_str(), "w");
    for (int i = 0; i < VTA_WGT_BUFF_DEPTH; i++) hexw<VTA_BUS_WIDTH>(f, wgt_mem[i][k]);
    fclose(f);
  }
  f = fopen((dir + "/acc_exp.hex").c_str(), "w");
  for (int i = 0; i < VTA_ACC_BUFF_DEPTH; i++) {
    ap_uint<VTA_BUS_WIDTH * ACC_MAT_AXI_RATIO> w;
    for (int j = 0; j < ACC_MAT_AXI_RATIO; j++) w.range(VTA_BUS_WIDTH * j + VTA_BUS_WIDTH - 1, VTA_BUS_WIDTH * j) = acc_mem[i][j];
    hexw<VTA_BUS_WIDTH * ACC_MAT_AXI_RATIO>(f, w);
  }
  fclose(f);
  f = fopen((dir + "/out_exp.hex").c_str(), "w");
  for (int i = 0; i < VTA_OUT_BUFF_DEPTH; i++) hexw<VTA_BUS_WIDTH>(f, out_mem[i][0]);   //#### JO: both pages with VTA_OPG (2026-12-12)
  fclose(f);
  f = fopen((dir + "/tok.txt").c_str(), "w"); fprintf(f, "%d %d %zu\n", cl, cs, prog.size()); fclose(f);
  printf("g2sys_gen: %zu instructions (%d GEMM), tokens g2l %d g2s %d\n", prog.size(), ng, cl, cs);
  return 0;
}
