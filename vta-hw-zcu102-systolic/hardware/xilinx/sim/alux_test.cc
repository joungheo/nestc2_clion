/*
 * #### JO added (2026-11-11, ALU extension, docs/evta_isa_ext.md 8.8): HLS C simulation of the extended ALU against the
 * reference model (vtalib-zcu102-systolic/include/zcu102/vta/alu_ext_ref.h). One vta() call per program:
 *   LOAD UOP, LOAD ACC (2N random entries), CPY of every entry onto itself (defines out), LUTSET of a random table,
 *   ninsn random ALU instructions (operations 0-11, imm / vector, loop factors, rq_*, lut_en, more LUTSETs), each
 *   followed by a STORE of out[0, N), then CPY [0, N) -> [N, 2N) and three SHR 8, each stored, so all 32 bits of acc
 *   are compared too. The same instructions run on the reference model; every stored byte must match.
 * C simulation runs the steps one after another, so it says nothing about steps overlapping in the pipeline (same dst
 * written by close steps); the programs here may do that, the hardware programs must not (docs/evta_isa_ext.md 8.7).
 * #### JO changed (2026-11-23): also for VTA_ALU_MUL ("_amul", ALU MUL with an immediate only): operations 0-4, MUL with
 * use_imm, no lut_en; ADD imm 0 instead of the CPYs, no LUTSET.
 */
#if defined(VTA_ALUX) || defined(VTA_ALU_MUL)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "../src/vta.h"
#include "../../../tests/hardware/common/test_lib.h"
#include "../../../../vtalib-zcu102-systolic/include/zcu102/vta/alu_ext_ref.h"

using vta_alu_ref::kLanes;

#ifdef ALUX_COSIM
void alux_cosim_run(int ninsn, const VTAGenericInsn *insns, const VTAUop *uops, const uint32_t *acc, int8_t *out);
#endif

namespace {

const int N = 128;   // acc entries the random instructions use; [N, 2N) is the scratch of the final acc check

struct Prog {
  std::vector<VTAGenericInsn> insns;
  std::vector<VTAUop> uops;
  std::vector<VTAAluInsn> alus;   // the ALU instructions in order, for the reference model
  std::vector<int> storeOff;      // sram offset of each STORE (out entries [off, off + N))
  unsigned seed;
};

int rnd(Prog &p, int n) { return (int) (rand_r(&p.seed) % (unsigned) n); }

void addStore(Prog &p, int off) {
  p.insns.push_back(get2DLoadStoreInsn(VTA_OPCODE_STORE, VTA_MEM_ID_OUT, off, (int) p.storeOff.size() * N, 1, N, N, 0, 0,
                                       1, 0, 1, 0));
  p.storeOff.push_back(off);
}

// an ALU instruction with one new uop per entry of us ({dst, src}); every ALU instruction is followed by a STORE
void addAlu(Prog &p, VTAAluInsn a, const std::vector<std::pair<int, int>> &us, int storeOff = 0) {
  a.opcode = VTA_OPCODE_ALU;
  a.pop_prev_dep = 0;
  a.pop_next_dep = p.storeOff.empty() ? 0 : 1;
  a.push_prev_dep = 0;
  a.push_next_dep = 1;
  a.uop_bgn = p.uops.size();
  for (auto &u : us) {
    VTAUop o;
    memset(&o, 0, sizeof o);
    o.dst_idx = u.first;
    o.src_idx = u.second;
    p.uops.push_back(o);
  }
  a.uop_end = p.uops.size();
  union VTAInsn c;
  memset(&c, 0, sizeof c);
  c.alu = a;
  p.insns.push_back(c.generic);
  p.alus.push_back(a);
  addStore(p, storeOff);
}

VTAAluInsn blank(int op) {
  VTAAluInsn a;
  memset(&a, 0, sizeof a);
  a.alu_opcode = op & 3;
  a.alu_op_ext = op >> 2;
  a.alu_op_ext2 = (op >> 4) & 1;   //#### JO (2026-11-15): operations 16-31
  a.iter_out = 1;
  a.iter_in = 1;
  return a;
}

// a random instruction over [0, N); for the RTL (ALUX_COSIM) only instructions with no step reading or writing an entry
// written in the 17 steps before it (the vector loop's II 2 / depth 33; docs/evta_isa_ext.md 8.8; depth 39 since 2026-11-14,
// real window 16, see alu_ext_ref.h hazards())
void addRandom(Prog &p) {
 //#### JO changed (2026-11-15): the C simulation too drops instructions whose broadcast src (II 1 slot loop) is written in
 //#### its own inner loop (hazard_slots(..., 0)); the cosim drops those with a stale read in VTA_ALUX_WSLOTS slots
 for (;;) {
#ifdef VTA_ALUX
  //#### JO changed (2026-11-23): VTA_ALUX_OPS=<n> draws operations 0..n-1 (12 for the step 1 source vta_alux1.cc)
  //int op = rnd(p, 18);   // #### JO: 16 since 2026-11-15 (MADD, MULSHR, SHRV, SHRR), 18 (SQACC, LUTC)
  static const int nops = getenv("VTA_ALUX_OPS") ? atoi(getenv("VTA_ALUX_OPS")) : 18;
  int op = rnd(p, nops);
#else
  int op = rnd(p, 5);    // #### JO (2026-11-23): VTA_ALU_MUL: 0-3 and MUL (imm only)
#endif
  VTAAluInsn a = blank(op);
  a.iter_out = 1 + rnd(p, 4);
  a.iter_in = 1 + rnd(p, 4);
  a.dst_factor_out = rnd(p, 5);
  a.dst_factor_in = rnd(p, 5);
  a.src_factor_out = rnd(p, 5);
  a.src_factor_in = rnd(p, 5);
  a.use_imm = rnd(p, 2);
  a.imm = (int16_t) rand_r(&p.seed);
  if (rnd(p, 2)) {
    a.rq_en = 1;
    a.rq_round = rnd(p, 4);
    a.rq_shift = rnd(p, 32);
    a.rq_lo = (int8_t) (rnd(p, 256) - 128);
    a.rq_hi = (int8_t) (rnd(p, 256) - 128);
  }
  a.lut_en = rnd(p, 4) == 0;
#ifndef VTA_ALUX
  a.lut_en = 0;
  if (op == 4) a.use_imm = 1;
#endif
#ifdef VTA_RQ_ACC
  //#### JO added (2026-12-10, "_rqa"): rq_acc on half of the imm ops with rq_en (the requantized int8 into acc too)
  if (a.rq_en && a.use_imm && rnd(p, 2)) a.rq_acc = 1;
#endif
  int dmax = (a.iter_out - 1) * a.dst_factor_out + (a.iter_in - 1) * a.dst_factor_in;
  int smax = (a.iter_out - 1) * a.src_factor_out + (a.iter_in - 1) * a.src_factor_in;
  int nu = 1 + rnd(p, 3);
#ifdef VTA_ALU_BC
  //#### JO added (2026-11-23, "_bc"): one in three a broadcast vector op (one uop, src_factor_in 0: the imm loop's src slot)
  if (op < 4 && rnd(p, 3) == 0) {
    a.use_imm = 0;
    a.src_factor_in = 0;
    nu = 1;
    smax = (a.iter_out - 1) * a.src_factor_out;
  }
#endif
  std::vector<std::pair<int, int>> us;
  for (int u = 0; u < nu; u++)
    us.push_back({rnd(p, N - dmax), rnd(p, N - smax)});
  std::vector<VTAUop> uv(us.size());
  memset(uv.data(), 0, uv.size() * sizeof(VTAUop));
  for (size_t u = 0; u < us.size(); u++) {
    uv[u].dst_idx = us[u].first;
    uv[u].src_idx = us[u].second;
  }
  VTAAluInsn h = a;
  h.uop_bgn = 0;
  h.uop_end = us.size();
  // VTA_ALUX_HAZARD_OK=1 keeps them (the RTL must then differ: shows the cosim compares the RTL's results)
  static const bool hazardOk = getenv("VTA_ALUX_HAZARD_OK") && atoi(getenv("VTA_ALUX_HAZARD_OK"));
  //#### JO added (2026-11-14): VTA_ALUX_WINDOW=<steps> (default 17) to find the RTL's real window (16 since the 400 MHz registers)
#ifdef ALUX_COSIM
#ifdef VTA_ALUX_II2
  static const int window = getenv("VTA_ALUX_WINDOW") ? atoi(getenv("VTA_ALUX_WINDOW")) : 17;
  if (!hazardOk && vta_alu_ref::hazards(h, uv.data(), window) != 0) continue;
#else
  static const int wslots = getenv("VTA_ALUX_WSLOTS") ? atoi(getenv("VTA_ALUX_WSLOTS")) : 34;
  if (!hazardOk && vta_alu_ref::hazard_slots(h, uv.data(), wslots) != 0) continue;
#endif
#else
#if (defined(VTA_ALUX) && !defined(VTA_ALUX_II2)) || defined(VTA_ALU_BC)
  if (vta_alu_ref::hazard_slots(h, uv.data(), 0) != 0) continue;
#endif
#endif
  addAlu(p, a, us);
  return;
 }
}

void ppack(const int32_t (*acc)[kLanes], int n, uint32_t *buf) {
  for (int j = 0; j < n; j++)
    for (int b = 0; b < kLanes; b++)
      buf[j * kLanes + b] = (uint32_t) acc[j][b];
}

}  // namespace

int alux_test(unsigned seed, int ninsn) {
  printf("=====================================================================================\n");
  printf("INFO - ALU extension test: seed %u, %d random instructions\n", seed, ninsn);
  Prog p;
  p.seed = seed;

  // reference state; the initial acc mixes full-range, small, zero and power-of-two values
  static int32_t acc[VTA_ACC_BUFF_DEPTH][kLanes];
  static int8_t out[VTA_ACC_BUFF_DEPTH][kLanes];
  uint8_t T[256];
  memset(acc, 0, sizeof acc);
  memset(out, 0, sizeof out);
  memset(T, 0, sizeof T);
  for (int j = 0; j < 2 * N; j++)
    for (int b = 0; b < kLanes; b++) {
      int k = rnd(p, 4);
      acc[j][b] = k == 0 ? (int32_t) (rand_r(&p.seed) ^ (rand_r(&p.seed) << 16))
                : k == 1 ? rnd(p, 601) - 300
                : k == 2 ? (rnd(p, 2) ? 0 : 1 << rnd(p, 31))
                : rnd(p, 256);
    }

  p.insns.push_back(get2DLoadStoreInsn(VTA_OPCODE_LOAD, VTA_MEM_ID_ACC, 0, 0, 1, 2 * N, 2 * N, 0, 0, 0, 0, 0, 0));
  uint32_t *accBuf = static_cast<uint32_t *>(allocBuffer(VTA_ACC_ELEM_BYTES * 2 * N));
  ppack(acc, 2 * N, accBuf);

  // out of every entry defined: CPY onto itself over [0, 2N) (VTA_ALU_MUL: ADD imm 0)
  {
#ifdef VTA_ALUX
    VTAAluInsn a = blank(VTA_ALUX_CPY);
#else
    VTAAluInsn a = blank(VTA_ALU_OPCODE_ADD);
    a.use_imm = 1;
#endif
    a.iter_in = 2 * N;
    a.dst_factor_in = 1;
    a.src_factor_in = 1;
    addAlu(p, a, {{0, 0}});
  }
  // a whole table, then the random instructions with a new partial table now and then (imm and vector LUTSETs)
#ifdef VTA_ALUX
  {
    VTAAluInsn a = blank(VTA_ALUX_LUTSET);
    a.iter_in = 16;
    a.src_factor_in = 1;
    a.use_imm = 1;
    a.imm = (int16_t) (16 * rnd(p, 100));   // multiples of 16: the start entry wraps to 0
    addAlu(p, a, {{0, rnd(p, N - 16)}});
  }
#endif
#ifdef ALUX_COSIM
  //#### JO added (2026-11-14): VTA_ALUX_DIST=<d>,<d>,... instead of the random instructions: one vector ADD per d whose
  //#### steps add acc[100] to acc[0..d) four times over (uops dst j = 0..d-1, iter_in 4, factors 0), so every step reads the
  //#### entry written exactly d steps before. Store k + 2 is the one of the k-th d: it differs iff d is inside the window.
  //#### JO changed (2026-11-23): an empty VTA_ALUX_DIST (run_cosim.sh always passes it) is not a directed run (it left
  //#### 0 random instructions in every cosim since 2026-11-14)
  //if (getenv("VTA_ALUX_DIST")) {
  if (getenv("VTA_ALUX_DIST") && *getenv("VTA_ALUX_DIST")) {
    std::vector<int> ds;
    for (const char *c = getenv("VTA_ALUX_DIST"); *c;) {
      ds.push_back(atoi(c));
      while (*c && *c != ',') c++;
      if (*c) c++;
    }
    //#### JO added (2026-11-15): VTA_ALUX_DIST_OP=muli: a MUL by the imm 3 instead (one read per step: one slot on the II 1
    //#### slot loop; the ADD reads src and dst: two slots), so the window in slots is found for both
    const bool muli = getenv("VTA_ALUX_DIST_OP") && !strcmp(getenv("VTA_ALUX_DIST_OP"), "muli");
    for (int d : ds) {
      VTAAluInsn a = blank(muli ? VTA_ALUX_MUL : VTA_ALU_OPCODE_ADD);
      a.iter_in = 4;
      if (muli) a.use_imm = 1, a.imm = 3;
      std::vector<std::pair<int, int>> us;
      for (int j = 0; j < d; j++) us.push_back({j, 100});
      printf("INFO - directed: store %d = vector %s with reuse distance %d\n", (int) p.storeOff.size(), muli ? "MUL imm" : "ADD", d);
      addAlu(p, a, us);
    }
    ninsn = 0;
  }
#endif
#ifdef VTA_ALU_BC
  //#### JO added (2026-11-23): broadcast vector ops shaped like the depthwise per-channel shift (iter_out rows of iter_in
  //#### steps, one src entry per row): the board showed the last 2 steps of a row taking the next row's src
  for (int k = 0; k < 6; k++) {
    static const int ops[4] = {VTA_ALU_OPCODE_SHR, VTA_ALU_OPCODE_ADD, VTA_ALU_OPCODE_MIN, VTA_ALU_OPCODE_MAX};
    VTAAluInsn a = blank(ops[k % 4]);
    a.iter_out = 2 + rnd(p, 3);
    a.iter_in = 8 + rnd(p, N / a.iter_out - 8);
    a.dst_factor_out = a.iter_in;
    a.dst_factor_in = 1;
    a.src_factor_out = 1;
    a.src_factor_in = 0;
    if (rnd(p, 2)) {
      a.rq_en = 1;
      a.rq_round = rnd(p, 4);
      a.rq_shift = rnd(p, 8);
      a.rq_lo = -128;
      a.rq_hi = 127;
    }
    // src rows inside [0, N) but not in the dst range of this instruction
    const int len = a.iter_out * a.iter_in;
    const int d0 = rnd(p, N - len + 1);
    int s0 = d0 + len <= N - a.iter_out ? N - a.iter_out : 0;
    if (s0 == 0 && d0 < a.iter_out) continue;
    addAlu(p, a, {{d0, s0}});
  }
#endif
  for (int k = 0; k < ninsn; k++) {
#ifdef VTA_ALUX
    if (rnd(p, 8) == 0) {
#else
    if (false) {
#endif
      VTAAluInsn a = blank(VTA_ALUX_LUTSET);
      a.iter_in = 1 + rnd(p, 16);
      a.src_factor_in = rnd(p, 3);
      a.use_imm = rnd(p, 2);
      a.imm = (int16_t) rand_r(&p.seed);
      addAlu(p, a, {{rnd(p, N), rnd(p, N - 32)}});
    } else {
      addRandom(p);
    }
  }
  // all 32 bits of acc[0, N): CPY to [N, 2N), then the bytes by SHR 8 (out = low 8 bits)
  // (VTA_ALU_MUL: ADD imm 0 copies nothing, so [N, 2N) is copied from [0, N) as the reference does it; see below)
  {
#ifdef VTA_ALUX
    VTAAluInsn a = blank(VTA_ALUX_CPY);
    a.iter_in = N;
    a.dst_factor_in = 1;
    a.src_factor_in = 1;
    addAlu(p, a, {{N, 0}}, N);
#else
    // [N, 2N) = 0 (MIN 0, MAX 0), then ADD of the vector [0, N)
    for (int o : {VTA_ALU_OPCODE_MIN, VTA_ALU_OPCODE_MAX}) {
      VTAAluInsn z = blank(o);
      z.iter_in = N;
      z.dst_factor_in = 1;
      z.use_imm = 1;
      addAlu(p, z, {{N, 0}}, N);
    }
    VTAAluInsn a = blank(VTA_ALU_OPCODE_ADD);
    a.iter_in = N;
    a.dst_factor_in = 1;
    a.src_factor_in = 1;
    addAlu(p, a, {{N, 0}}, N);
#endif
    for (int s = 0; s < 3; s++) {
      VTAAluInsn h = blank(VTA_ALU_OPCODE_SHR);
      h.iter_in = N;
      h.dst_factor_in = 1;
      h.use_imm = 1;
      h.imm = 8;
      addAlu(p, h, {{N, 0}}, N);
    }
  }
  p.insns.push_back(getFinishInsn(0, 1));
  p.insns.insert(p.insns.begin(), get1DLoadStoreInsn(VTA_OPCODE_LOAD, VTA_MEM_ID_UOP, 0, 0, p.uops.size(), 0, 0, 0, 0));

  // reference: the ALU instructions in order, out snapshots at each STORE
  std::vector<int8_t> ref((size_t) p.storeOff.size() * N * kLanes);
  for (size_t k = 0; k < p.alus.size(); k++) {
    vta_alu_ref::run(p.alus[k], p.uops.data(), acc, out, T);
    memcpy(&ref[k * N * kLanes], out[p.storeOff[k]], (size_t) N * kLanes);
  }

  // HLS
  VTAGenericInsn *insnBuf = static_cast<VTAGenericInsn *>(allocBuffer(sizeof(VTAGenericInsn) * p.insns.size()));
  memcpy(insnBuf, p.insns.data(), sizeof(VTAGenericInsn) * p.insns.size());
  VTAUop *uopBuf = static_cast<VTAUop *>(allocBuffer(sizeof(VTAUop) * p.uops.size()));
  memcpy(uopBuf, p.uops.data(), sizeof(VTAUop) * p.uops.size());
  int8_t *outBuf = static_cast<int8_t *>(allocBuffer(ref.size()));
  memset(outBuf, 0x5a, ref.size());
#ifdef ALUX_COSIM
  // compute() alone (C/RTL cosim, sim/alux_cosim_tb.cc): one call per instruction, the STOREs done by the testbench
  alux_cosim_run(p.insns.size(), insnBuf, uopBuf, accBuf, outBuf);
#else
  vta(p.insns.size(), (volatile insn_T *) insnBuf, (volatile uop_T *) uopBuf, (volatile bus_T *) NULL,
      (volatile bus_T *) NULL, (volatile bus_T *) accBuf, (volatile bus_T *) outBuf);
#endif

  int err = 0;
  for (size_t k = 0; k < p.storeOff.size(); k++) {
    int e = 0;
    for (int i = 0; i < N * kLanes; i++)
      if (outBuf[k * N * kLanes + i] != ref[k * N * kLanes + i]) {
        if (err + e < 10) {
          const VTAAluInsn &a = p.alus[k];
          printf("ERROR - store %zu (op %d imm %d use_imm %d rq %d lut_en %d) entry %d lane %d: hls %d ref %d\n", k,
                 VTA_ALU_FULL_OP(a), (int) a.imm, (int) a.use_imm, (int) a.rq_en, (int) a.lut_en,
                 p.storeOff[k] + i / kLanes, i % kLanes, outBuf[k * N * kLanes + i], ref[k * N * kLanes + i]);
        }
        e++;
      }
    err += e;
  }
  int hist[32] = {0};
  for (auto &a : p.alus)
    hist[VTA_ALU_FULL_OP(a)]++;
  printf("INFO - %zu ALU instructions (by op:", p.alus.size());
  for (int o = 0; o < 18; o++)
    printf(" %d", hist[o]);
  printf("), %zu uops, %zu bytes compared\n", p.uops.size(), ref.size());

  freeBuffer(insnBuf);
  freeBuffer(uopBuf);
  freeBuffer(accBuf);
  freeBuffer(outBuf);
  if (err == 0) {
    printf("INFO - ALU extension test successful!\n");
    return 0;
  }
  printf("INFO - ALU extension test failed, %d bytes differ!\n", err);
  return -1;
}

#endif  // VTA_ALUX || VTA_ALU_MUL
