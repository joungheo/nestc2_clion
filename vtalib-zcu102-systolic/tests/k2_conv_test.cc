// #### JO added (2026-12-07, 32 x 16 GEMM, docs/evta_gemm_2clk.md §10.8): convs in the vtalib simulator, one line per case with a
// hash of the output bytes and the GEMM steps. tests/run_k2_test.sh runs it with EVTA_K2=0 and EVTA_K2=1 (input blocks in pairs)
// and compares the hashes: the paired convs must give the same bytes (int32 addition is associative).
// usage: k2_conv_test [case]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "Bundle/VTABundle.h"
#include "simulator/vta/runtime.h"

struct Shape {
  int H, W, C, KN, K, pad, stride, nvt, tile;
  int tileW = 0;   // #### JO added (2026-12-08): 0 = tile (square)
};

static void *vbufRand(size_t n, std::mt19937 &g, int lo, int hi) {
  std::uniform_int_distribution<int> u(lo, hi);
  void *b = VTABufferAlloc(n);
  int8_t *p = (int8_t *)VTABufferGetVirtAddr(b);
  for (size_t i = 0; i < n; i++) p[i] = (int8_t)u(g);
  VTABufferFlush(b, 0, n);
  return b;
}

static void run(int idx, const Shape &s, bool relu, int shift) {
  std::mt19937 g(1000 + idx);
  const int OH = (s.H + 2 * s.pad - s.K) / s.stride + 1, OW = (s.W + 2 * s.pad - s.K) / s.stride + 1;
  const size_t nIn = (size_t)s.H * s.W * s.C, nW = (size_t)s.KN * s.K * s.K * s.C, n = (size_t)OH * OW * s.KN;
  void *h = VTATLSCommandHandle(0);
  void *vin = vbufRand(nIn, g, -128, 127), *vw = vbufRand(nW, g, -64, 63);
  std::vector<int32_t> bias(s.KN);
  std::uniform_int_distribution<int> ub(-3000, 3000);
  for (auto &v : bias) v = ub(g);
  void *vb = VTABufferAlloc(bias.size() * 4);
  memcpy(VTABufferGetVirtAddr(vb), bias.data(), bias.size() * 4);
  VTABufferFlush(vb, 0, bias.size() * 4);
  void *vo = VTABufferAlloc(n);
  convolution_wo_tr((int8_t *)vin, (int8_t *)vw, (int32_t *)vb, (int8_t *)vo, 1, s.H, s.W, s.C, s.KN, s.K, s.K, s.pad,
                    s.stride, relu, true, shift, OH, OW, h, s.nvt, s.tile, s.tileW ? s.tileW : s.tile, 0);
  VTABufferInvalidate(vo, 0, n);
  const uint8_t *o = (const uint8_t *)VTABufferGetVirtAddr(vo);
  uint64_t hs = 1469598103934665603ull;
  int nz = 0;
  for (size_t i = 0; i < n; i++) { hs = (hs ^ o[i]) * 1099511628211ull; nz += o[i] != 0; }
  printf("case %2d %2dx%2dx%3d -> %3d %dx%d s%d pad %d nvt %d tile %2d relu %d: %6zu outputs, %6d nonzero, hash %016llx\n",
         idx, s.H, s.W, s.C, s.KN, s.K, s.K, s.stride, s.pad, s.nvt, s.tile, (int)relu, n, nz, (unsigned long long)hs);
  VTABufferFree(vin), VTABufferFree(vw), VTABufferFree(vb), VTABufferFree(vo);
}

int main(int argc, char **argv) {
  const int only = argc > 1 ? atoi(argv[1]) : -1;
  const Shape cases[] = {
      {14, 14, 32, 32, 3, 1, 1, 1, 7},     // 2 input blocks
      {14, 14, 48, 32, 3, 1, 1, 2, 7},     // 3: one pair + one alone
      {14, 14, 64, 64, 3, 1, 1, 2, 14},    // 4
      {12, 12, 80, 32, 3, 1, 1, 1, 6},     // 5
      {28, 28, 32, 64, 1, 0, 1, 1, 14},    // 1x1, 2 blocks
      {28, 28, 96, 32, 1, 0, 1, 2, 14},    // 1x1, 6 blocks
      {14, 14, 144, 48, 1, 0, 1, 1, 7},    // 1x1, 9 blocks (MobileNetV2-like)
      {14, 14, 256, 128, 1, 0, 1, 2, 7},   // 1x1, 16 blocks
      {28, 28, 64, 64, 3, 1, 2, 2, 7},     // 3x3 stride 2
      {7, 7, 512, 64, 3, 1, 1, 2, 7},      // 32 blocks, weights per pair
      {16, 16, 32, 16, 3, 1, 1, 1, 8},     // one output block
      {56, 56, 64, 64, 3, 1, 1, 2, 8, 56}, // #### JO added (2026-12-08): Resnet18 layer1 (vt 2, 8 x 56): nF 1 -> 2 with O2
  };
  const int nc = sizeof(cases) / sizeof(cases[0]);
  for (int i = 0; i < nc; i++)
    if (only < 0 || only == i) run(i, cases[i], i % 2 == 0, 7 + i % 3);
  return 0;
}
