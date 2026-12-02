/*
 * #### JO added (2026-12-01, docs/evta_fusion_gemm_design.md §10): HLS C simulation of the gemm_sa_mx uops (VTA_SA_MX, Makefile
 * GEMM=p2c2): a 1x1 conv as vtalib issues it (pixels in consecutive uops, output channel blocks on iter_out with KS =
 * dst_factor_out, input blocks on iter_in), a reset GEMM, the GEMM with rq on, STOREs; compared with the conv in C on inputs
 * clipped to -127..127 (the packed DSP). Cases: KS % 4 == 2 and even KB (two arrays), odd KB or KS % 4 == 0 (one array),
 * odd pixel counts (a single last pixel). The number of steps by kind is printed with VTA_SA_STAT=1.
 * #### JO added (2026-12-02): bias = 1: the reset GEMM is a bias reset as vtalib bias_reset_acc with biasRep4 (the bias of block
 * k LOADed into acc entries BA + 4 k .. + 3, BA % 4 == 0, reset uops src BA, src_factor_out 4: array j reads BA + 4 (k + j)).
 */
#ifdef VTA_SA_MX

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "../src/vta.h"
#include "../../../tests/hardware/common/test_lib.h"

namespace {

int rq_ref(int32_t v, int rnd, int shift, int lo, int hi) {
  uint32_t h = (rnd != 0 && shift != 0) ? (1u << (shift - 1)) : 0;
  if (rnd == 2 && shift != 0 && v < 0) h -= 1;
  int32_t q = (int32_t) ((uint32_t) v + h) >> shift;
  return q < lo ? lo : q > hi ? hi : q;
}

VTAGenericInsn gemm(int bgn, int end, int iout, int iin, int dfo, int dfi, int sfo, int sfi, int wfo, int wfi, bool reset,
                    int pop_prev, int push_next) {
  union VTAInsn c;
  memset(&c, 0, sizeof c);
  VTAGemInsn &g = c.gemm;
  g.opcode = VTA_OPCODE_GEMM;
  g.pop_prev_dep = pop_prev;
  g.push_next_dep = push_next;
  g.reset_reg = reset;
  g.uop_bgn = bgn;
  g.uop_end = end;
  g.iter_out = iout;
  g.iter_in = iin;
  g.dst_factor_out = dfo;
  g.dst_factor_in = dfi;
  g.src_factor_out = sfo;
  g.src_factor_in = sfi;
  g.wgt_factor_out = wfo;
  g.wgt_factor_in = wfi;
  return c.generic;
}

VTAUop uop(int dst, int src, int wgt, bool pair) {
  VTAUop u;
  memset(&u, 0, sizeof u);
  u.dst_idx = dst;
  u.src_idx = src;
  u.wgt_idx = wgt;
  uint64_t b;
  memcpy(&b, &u, sizeof b);
  if (pair) b |= 1ull << VTA_UOP_PAIR;   // as vtalib marks consecutive pixels on a p2c2 bitstream
  memcpy(&u, &b, sizeof b);
  return u;
}

}  // namespace

int mx_test(unsigned seed, int npix, int KB, int CB, int ksmod, int bias) {
  const int B = VTA_BLOCK_IN;
  unsigned r = seed;
  int KS = npix;
  while (KS % 4 != ksmod) KS++;
  std::vector<int8_t> in((size_t) CB * npix * B), w((size_t) KB * CB * B * B);
  for (auto &x : in) x = (rand_r(&r) % 8 == 0) ? -128 : (int8_t) (rand_r(&r) % 256 - 128);
  for (auto &x : w) x = (int8_t) (rand_r(&r) % 256 - 128);
  std::vector<int32_t> bv((size_t) KB * B);
  for (auto &x : bv) x = (int32_t) (rand_r(&r) % 4001) - 2000;
  const int BA = (KB * KS + 3) & ~3;   // bias entries after the output tiles, 4 per block
  const int rnd = 1 + rand_r(&r) % 2, shift = 4 + rand_r(&r) % 8, lo = -128 + (int) (rand_r(&r) % 3), hiq = 127;

  int8_t *inpBuf = static_cast<int8_t *>(allocBuffer(in.size()));
  memcpy(inpBuf, in.data(), in.size());
  int8_t *wgtBuf = static_cast<int8_t *>(allocBuffer(w.size()));
  memcpy(wgtBuf, w.data(), w.size());
  int32_t *accBuf = static_cast<int32_t *>(allocBuffer(bv.size() * 16));
  for (int k = 0; k < KB; k++)
    for (int c = 0; c < 4; c++) memcpy(accBuf + (k * 4 + c) * B, bv.data() + k * B, B * 4);
  int8_t *outBuf = static_cast<int8_t *>(allocBuffer((size_t) KB * npix * B));
  memset(outBuf, 0x5a, (size_t) KB * npix * B);

  std::vector<VTAUop> uops;
  for (int p = 0; p < npix; p += 2) uops.push_back(uop(p, bias ? BA : 0, 0, p + 1 < npix));   // reset, pixel pairs
  const int nu = uops.size();
  for (int p = 0; p < npix; p += 2) uops.push_back(uop(p, p, 0, p + 1 < npix));   // GEMM
  VTAUop *uopBuf = static_cast<VTAUop *>(allocBuffer(sizeof(VTAUop) * uops.size()));
  memcpy(uopBuf, uops.data(), sizeof(VTAUop) * uops.size());

  std::vector<VTAGenericInsn> insns;
  insns.push_back(get1DLoadStoreInsn(VTA_OPCODE_LOAD, VTA_MEM_ID_UOP, 0, 0, uops.size(), 0, 0, 0, 0));
  insns.push_back(get2DLoadStoreInsn(VTA_OPCODE_LOAD, VTA_MEM_ID_INP, 0, 0, 1, CB * npix, CB * npix, 0, 0, 0, 0, 0, 0));
  insns.push_back(get2DLoadStoreInsn(VTA_OPCODE_LOAD, VTA_MEM_ID_WGT, 0, 0, 1, KB * CB, KB * CB, 0, 0, 0, 0, 0, 1));
  if (bias) insns.push_back(get2DLoadStoreInsn(VTA_OPCODE_LOAD, VTA_MEM_ID_ACC, BA, 0, 1, 4 * KB, 4 * KB, 0, 0, 0, 0, 0, 0));
  {
    union VTAInsn c;
    c.generic = gemm(0, nu, KB, 1, KS, 0, bias ? 4 : 0, 0, 0, 0, true, 1, 0);
    c.gemm.bias_reset = bias ? 1 : 0;
    insns.push_back(c.generic);
  }
  {
    union VTAInsn c;
    c.generic = gemm(nu, 2 * nu, KB, CB, KS, 0, 0, npix, CB, 1, false, 0, 1);
    c.gemm.rq_en = 1;
    c.gemm.rq_round = rnd;
    c.gemm.rq_shift = shift;
    c.gemm.rq_lo = lo;
    c.gemm.rq_hi = hiq;
    insns.push_back(c.generic);
  }
  for (int k = 0; k < KB; k++)
    insns.push_back(get2DLoadStoreInsn(VTA_OPCODE_STORE, VTA_MEM_ID_OUT, k * KS, k * npix, 1, npix, npix, 0, 0, k == 0, 0, 0, 0));
  insns.push_back(getFinishInsn(0, 0));
  VTAGenericInsn *insnBuf = static_cast<VTAGenericInsn *>(allocBuffer(sizeof(VTAGenericInsn) * insns.size()));
  memcpy(insnBuf, insns.data(), sizeof(VTAGenericInsn) * insns.size());

  vta(insns.size(), (volatile insn_T *) insnBuf, (volatile uop_T *) uopBuf, (volatile bus_T *) inpBuf,
      (volatile bus_T *) wgtBuf, (volatile bus_T *) accBuf, (volatile bus_T *) outBuf);

  int err = 0;
  for (int k = 0; k < KB; k++)
    for (int p = 0; p < npix; p++)
      for (int oc = 0; oc < B; oc++) {
        int32_t a = bias ? bv[(size_t) k * B + oc] : 0;
        for (int c = 0; c < CB; c++)
          for (int ic = 0; ic < B; ic++) {
            int x = in[((size_t) c * npix + p) * B + ic];
            if (x == -128) x = -127;
            a += x * w[(((size_t) k * CB + c) * B + oc) * B + ic];
          }
        const int ref = rq_ref(a, rnd, shift, lo, hiq), got = outBuf[((size_t) k * npix + p) * B + oc];
        if (ref != got && err++ < 10)
          printf("ERROR - mx npix %d KB %d CB %d KS %d: out k %d p %d ch %d: hls %d ref %d\n", npix, KB, CB, KS, k, p, oc, got, ref);
      }
  printf("INFO - mx 1x1 conv npix %d KB %d CB %d KS %d (%% 4 = %d)%s: %s, %d bytes compared\n", npix, KB, CB, KS, ksmod, bias ? " bias" : "",
         err ? "FAILED" : "ok", KB * npix * B);
  freeBuffer(insnBuf);
  freeBuffer(uopBuf);
  freeBuffer(inpBuf);
  freeBuffer(wgtBuf);
  freeBuffer(outBuf);
  freeBuffer(accBuf);
  return err ? -1 : 0;
}

#endif  // VTA_SA_MX
