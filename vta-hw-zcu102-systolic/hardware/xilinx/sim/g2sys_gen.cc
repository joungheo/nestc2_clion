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
  //#### JO added (2026-12-18, docs/evta_resource_shrink.md 10): ALU=1: ALU instructions too (for rtl/compute_rtl.v; the HLS compute runs
  //#### them as well). Their uops are DRAM [768, 1024) -> SRAM [512, 768): dst / src below 2048, so that with the loop offsets
  //#### (at most 2 x 64 + 3 x 64) every entry stays inside acc (the C model indexes acc_mem with 13 bits).
  const bool with_alu = getenv("ALU") && atoi(getenv("ALU"));
  const int alu_hz = getenv("HZ") ? atoi(getenv("HZ")) : 17;          // no read of an entry written in the HZ steps before
  const bool alu_share = getenv("SHARE") && atoi(getenv("SHARE"));  // one shifter per lane: SHR only with rq_shift 0
  const bool with_pop = getenv("POP") && atoi(getenv("POP"));       // pop tokens (the testbench must supply them)
  const bool with_pad = getenv("PADS") && atoi(getenv("PADS"));     // acc LOADs with rows and pads
  if (with_alu)
    for (int i = 768; i < NU; i++) {
      uop_T u = 0;
      u.range(VTA_UOP_ALU_0_1, VTA_UOP_ALU_0_0) = rnd() % 2048;
      u.range(VTA_UOP_ALU_1_1, VTA_UOP_ALU_1_0) = rnd() % 2048;
      uops[i] = u;
    }
  int n_alu = 0, n_alu_skip = 0, n_pop_l = 0, n_pop_s = 0;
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
  if (with_alu) prog.push_back(mem_insn(VTA_MEM_ID_UOP, 512, 768, 256));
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
    if (r == 1 && with_pad && (rnd() & 1)) {
      //#### JO added (2026-12-18): an acc LOAD with rows and pads (vta.cc load_pad_2d)
      insn_T q = 0;
      VTAMemInsn &m = *((VTAMemInsn *) &q);
      m.opcode = VTA_OPCODE_LOAD; m.memory_type = VTA_MEM_ID_ACC;
      m.y_size = rnd() % 4; m.x_size = rnd() % 9; m.x_stride = m.x_size + rnd() % 4;
      m.x_pad_0 = rnd() % 4; m.x_pad_1 = rnd() % 4; m.y_pad_0 = rnd() % 3; m.y_pad_1 = rnd() % 3;
      m.sram_base = rnd() % (VTA_ACC_BUFF_DEPTH - 256); m.dram_base = rnd() % (NB - 64);
      m.push_prev_dep = rnd() % 3 == 0; m.push_next_dep = rnd() % 3 == 0;
      if (with_pop) { m.pop_prev_dep = rnd() % 3 == 0; m.pop_next_dep = rnd() % 3 == 0; n_pop_l += m.pop_prev_dep; n_pop_s += m.pop_next_dep; }
      prog.push_back(q);
    } else
    if (r == 1) prog.push_back(mem_insn(VTA_MEM_ID_ACC, rnd() % (VTA_ACC_BUFF_DEPTH - 16), (rnd() % (NB - 16)), 1 + rnd() % 16));
    if (with_alu && rnd() % 3 == 0) {
      //#### JO added (2026-12-18): an ALU instruction: MIN / MAX / ADD / SHR over two entries or with the immediate, MUL by the
      //#### immediate, random rq_* / rq_acc; drawn again until no step reads an entry written in the alu_hz steps before it
      //#### (the hardware's pipeline; vta.cc runs the steps one after the other)
      for (int tries = 0; tries < 200; tries++) {
        insn_T q = 0;
        VTAAluInsn &a = *((VTAAluInsn *) &q);
        a.opcode = VTA_OPCODE_ALU;
        int nu = 1 + rnd() % 8;
        a.uop_bgn = 512 + rnd() % (256 - nu); a.uop_end = a.uop_bgn + nu;
        a.iter_out = 1 + rnd() % 3; a.iter_in = 1 + rnd() % 4;
        a.dst_factor_out = rnd() % 65; a.dst_factor_in = rnd() % 65; a.src_factor_out = rnd() % 65; a.src_factor_in = rnd() % 65;
        a.use_imm = rnd() & 1;
        int op = rnd() % (a.use_imm ? 5 : 4);
        if (op == 4) { a.alu_opcode = 0; a.alu_op_ext = 1; } else a.alu_opcode = op;
        a.imm = (rnd() & 1) ? (int) (rnd() % 64) - 32 : (int) (rnd() & 0xffff) - 32768;
        a.rq_en = rnd() & 1; a.rq_round = rnd() % 3; a.rq_shift = rnd() % 32;
        if (alu_share && op == 3) a.rq_shift = 0;
        int lo = (int) (rnd() % 256) - 128, hi = (int) (rnd() % 256) - 128;
        if (hi < lo) { int t = hi; hi = lo; lo = t; }
        a.rq_lo = lo; a.rq_hi = hi;
        a.rq_acc = rnd() & 1;
        std::vector<int> ds, ss;
        for (int io = 0; io < (int) a.iter_out; io++)
          for (int ii = 0; ii < (int) a.iter_in; ii++)
            for (int u = a.uop_bgn; u < (int) a.uop_end; u++) {
              uop_T w = uops[768 + (u - 512)];
              ds.push_back((int) w.range(VTA_UOP_ALU_0_1, VTA_UOP_ALU_0_0) + io * (int) a.dst_factor_out + ii * (int) a.dst_factor_in);
              ss.push_back((int) w.range(VTA_UOP_ALU_1_1, VTA_UOP_ALU_1_0) + io * (int) a.src_factor_out + ii * (int) a.src_factor_in);
            }
        bool hz = false;
        for (size_t t = 0; t < ds.size() && !hz; t++)
          for (size_t b = t > (size_t) alu_hz ? t - alu_hz : 0; b < t; b++)
            if (ds[b] == ds[t] || (!a.use_imm && ds[b] == ss[t])) { hz = true; break; }
        if (hz) { if (tries == 199) n_alu_skip++; continue; }
        a.push_prev_dep = rnd() % 3 == 0; a.push_next_dep = rnd() % 3 == 0;
        if (with_pop) { a.pop_prev_dep = rnd() % 3 == 0; a.pop_next_dep = rnd() % 3 == 0; n_pop_l += a.pop_prev_dep; n_pop_s += a.pop_next_dep; }
        prog.push_back(q);
        n_alu++;
        break;
      }
    }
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
    if (with_pop) { i.pop_prev_dep = rnd() % 4 == 0; i.pop_next_dep = rnd() % 4 == 0; n_pop_l += i.pop_prev_dep; n_pop_s += i.pop_next_dep; }
    prog.push_back(q);
  }
  }
  { insn_T q = 0; VTAGenericInsn &f = *((VTAGenericInsn *) &q); f.opcode = VTA_OPCODE_FINISH; prog.push_back(q); }

  // the C model
  hls::stream<insn_T> gq;
  hls::stream<bool> l2g, s2g, g2lq, g2sq, gdone;
  hls::stream<sa_uop_T> guop;
  for (auto &q : prog) gq.write(q);
  for (int i = 0; i < n_pop_l; i++) l2g.write(1);
  for (int i = 0; i < n_pop_s; i++) s2g.write(1);
  volatile uint32_t done = 0;
  for (size_t n = 0; n < prog.size(); n++)
    compute(done, (volatile uop_T *) uops, (volatile bus_T *) bias, gq, l2g, s2g, g2lq, g2sq, inp_mem, wgt_mem, out_mem,
            acc_mem, guop, gdone, uop_ext);
  int cl = 0, cs = 0;
  while (!g2lq.empty()) { g2lq.read(); cl++; }
  while (!g2sq.empty()) { g2sq.read(); cs++; }
  if (!with_alu && !with_pad && (cl != g2l || cs != g2s)) printf("WARN tokens %d/%d %d/%d\n", cl, g2l, cs, g2s);
  if (with_alu) printf("g2sys_gen: %d ALU instructions (%d not placed), pops l2g %d s2g %d\n", n_alu, n_alu_skip, n_pop_l, n_pop_s);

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
