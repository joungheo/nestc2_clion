#include <atomic>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include <ctime>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <vector>
#include <fstream>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <cassert>
#include <cstring>
#include <map>
#include <set>   //#### JO added (2026-12-08): wclipConst
#include <tuple>
#include <mutex>
#include "llvm/ADT/ArrayRef.h"

#if(!VTALIB_ONLY)
#if(NESTC_USE_VTASIM)
#include "runtime.h"
#else
#include "vta/vtalib/include/zcu102/vta/runtime.h"
#endif
#include "vta/vtalib/include/Bundle/VTABundle.h"
#else
#if(NESTC_USE_VTASIM)
#include "simulator/vta/runtime.h"
#else
#include "zcu102/vta/runtime.h"
#endif
#include "Bundle/VTABundle.h"
#endif
//#### JO added (2026-11-25): the int8 input API (not in vta/vtalib's VTABundle.h, which this file is built with)
#include "../../include/Bundle/VTAInputInt8.h"
//#### JO added (2026-11-24, docs/evta_dw_unit.md): declared here as VTARequant below (the board build includes vta/vtalib's
//#### runtime.h); defined in this copy's lib/zcu102/api.cc and lib/simulator/runtime.cc
extern "C" void VTAUopPushDw(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t emit);
extern "C" void VTAUopPushDwO2(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index,
                               uint32_t emit);   //#### JO added (2026-12-09)
extern "C" void VTAUopPushResetO2(VTACommandHandle cmd, uint32_t reset_out, uint32_t dst_index, uint32_t src_index);   //#### JO added (2026-12-09)
extern "C" void VTAUopPushK2(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index);
extern "C" void VTAUopPushO2(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, uint32_t kp);   //#### JO added (2026-12-07)

#define RESET_IOCTL _IOWR('X', 101, unsigned long)

using namespace std;

#define MIN_W_SIZE 7
#define MIN_H_SIZE 7
#define OUT_TILE_SIZE_W 14
#define OUT_TILE_SIZE_H 14

//#define NESTC_EVTA_PROFILE_AUTOTUNE
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
uint32_t f0 = 0;
uint32_t f1 = 0;
uint32_t f2 = 0;
uint32_t f3 = 0;
uint32_t f4 = 0;
uint32_t f5 = 0;
uint32_t f6 = 0;
uint32_t f7 = 0;
uint32_t f8 = 0;
uint32_t f9 = 0;
uint32_t f10 = 0;
uint32_t f11 = 0;
uint32_t f12 = 0;
uint32_t f13 = 0;
uint32_t f14 = 0;
uint32_t f15 = 0;
uint32_t f16 = 0;
uint32_t f17 = 0;
uint32_t b0 = 0;
#endif



//#### JO added (2026-11-06): the constant VTA buffers of a bundle's load_module (weights, bias, tables; VTASave.cpp),
//#### one buffer for every request with the same bytes in the process: the multi-EVTA executables run one bundle copy
//#### per EVTA with the same weights (Resnet50 x 4 copies = 4 x 25.6 MB of the board's 128 MB CMA). The EVTAs only
//#### read them. Reference counted; EVTA_CONST_SHARE=0 gives every request its own buffer.
struct ConstBuffer {
  void *buf;
  size_t size;
  uint64_t hash;
  int refs;
};
static std::mutex constBufferMutex;
static std::vector<ConstBuffer> constBuffers;

void *VTAConstBufferAlloc(const void *src, size_t size) {
  static int share = -1;
  if (share < 0) {
    const char *e = getenv("EVTA_CONST_SHARE");
    share = !e || atoi(e) != 0;
  }
  uint64_t h = 1469598103934665603ull;  // FNV-1a
  for (size_t i = 0; share && i < size; i++)
    h = (h ^ ((const uint8_t *)src)[i]) * 1099511628211ull;
  std::lock_guard<std::mutex> lock(constBufferMutex);
  for (auto &c : constBuffers)
    if (share && c.size == size && c.hash == h && !memcmp(VTABufferGetVirtAddr(c.buf), src, size)) {
      c.refs++;
      return c.buf;
    }
  void *b = VTABufferAlloc(size);
  VTABufferCopy(src, 0, b, 0, size, 1);
  constBuffers.push_back({b, size, h, 1});
  return b;
}

//#### JO added (2026-12-08): the size of a constant buffer (0 when buf is not one)
static size_t constBufferSize(const void *buf) {
  std::lock_guard<std::mutex> lock(constBufferMutex);
  for (auto &c : constBuffers)
    if (c.buf == buf) return c.size;
  return 0;
}

void VTAConstBufferFree(void *buf) {
  std::lock_guard<std::mutex> lock(constBufferMutex);
  for (size_t i = 0; i < constBuffers.size(); i++)
    if (constBuffers[i].buf == buf) {
      if (--constBuffers[i].refs == 0) {
        VTABufferFree(buf);
        constBuffers.erase(constBuffers.begin() + i);
      }
      return;
    }
  VTABufferFree(buf);
}

void xlnk_reset() {
#if(!(NESTC_USE_VTASIM==1))
  int xlnkfd = open("/dev/xlnk", O_RDWR | O_CLOEXEC);
  if (xlnkfd < 0) {
    printf("Reset failed - could not open device: %d\n", xlnkfd);
    return;
  }
  if (ioctl(xlnkfd, RESET_IOCTL, 0) < 0) {
    printf("Reset failed - IOCTL failed: %d\n", errno);
  }
  close(xlnkfd);
#endif
}




//#### JO added (2026-12-08, docs/evta_gemm_32x32.md §5): the two O2 acc halves in one instruction: a context made while gHalf.n is 2
//#### pushes each uop twice, the second at + acc (acc entries: dst, and src when it is in acc) / + inp (src in inp) (conv_kernel sets
//#### it around a tile's resets / ALU passes / residual GEMM when both halves hold the same number of kernels). n 1 = as before.
//#### JO added (2026-12-09, docs/evta_gemm_32x32.md §7): r = 1: a reset / bias reset context pushes one uop with the O2 bit instead of
//#### n (gemm_sa writes both halves in one step; acc must be ACC_MEM_ENTRY, the half bit); EVTA_O2_RESET=0: n uops as before
struct HalfSpec {
  uint32_t n = 1, acc = 0, inp = 0, r = 0;
  bool operator==(const HalfSpec &o) const { return n == o.n && acc == o.acc && inp == o.inp && r == o.r; }
};
thread_local HalfSpec gHalf;
struct ResetAcc {
//  VTACommandHandle *cmdH;
  uint32_t base_;
  uint32_t size_;
  HalfSpec hs_ = gHalf;   //#### JO added (2026-12-08)
  bool operator==(ResetAcc &op) {
    if (base_ == op.base_ && size_ == op.size_ && hs_ == op.hs_)
      return true;
    return false;
  }
};

int reset_acc(void *param,VTACommandHandle cmdh) {
  ResetAcc *p = (ResetAcc *) (param);
  VTAUopLoopBegin(cmdh, p->size_, 1, 0, 0);
  if (p->hs_.r) VTAUopPushResetO2(cmdh, 1, p->base_, 0);   //#### JO added (2026-12-09): both halves in one step
  else
  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 0, 1, p->base_ + k * p->hs_.acc, 0, 0, 0, 0, 0);   //#### JO: hs_ (2026-12-08)
  VTAUopLoopEnd(cmdh);
  return 0;
}


struct gemmop_mxn {
  uint32_t tile_size_h_;
  uint32_t tile_size_w_;
  uint32_t in_tile_size_h_;
  uint32_t in_tile_size_w_;
  uint32_t src_factor_;
  uint32_t kernel_h_;
  uint32_t kernel_w_;
  uint32_t stride_h_;
  uint32_t stride_w_;
  uint32_t n_kernel_;
  uint32_t input_base_addr_;
  uint32_t weight_base_addr_;
  uint32_t output_base_addr_;
  //#### JO added (2026-11-08, depthwise): inp entries between the input tiles of consecutive kernels (0: one input tile
  //#### for all n_kernel_ kernels, a dense conv; the depthwise conv has one input tile per 16-channel block)
  uint32_t in_kernel_factor_ = 0;
  //#### JO added (2026-11-10, EVTA_CONV_BURST): wgt entries between the weights of consecutive kernels in gemmop_1x1 (1: one
  //#### input channel block's weights loaded per GEMM; cBlocks: all of a thread's weights loaded at once, [kernel][channel])
  uint32_t wgt_kernel_factor_ = 1;
  //#### JO added (2026-11-24, docs/evta_dw_unit.md): 1 = the depthwise window program (gemmop_dw), another uop kernel
  uint32_t dw_win_ = 0;
  //#### JO added (2026-11-29, EVTA_ACC_KMOD): acc / out entries between the output tiles of consecutive kernels (0: tile_h x
  //#### tile_w, the tiles back to back)
  uint32_t out_kernel_factor_ = 0;
  uint32_t outKF() const { return out_kernel_factor_ ? out_kernel_factor_ : tile_size_h_ * tile_size_w_; }
  //#### JO added (2026-12-07, 32 x 16 GEMM, docs/evta_gemm_2clk.md §10.8): wgt2 - wgt of the paired steps (0: not paired). The input
  //#### block pair is in the lower / upper half of the same inp entries; the weights of the second block wgt_pair_ entries on.
  //#### gemmop_mxn: a paired call has [kernel][2 blocks][KH x KW] weights (mxnWKF)
  uint32_t wgt_pair_ = 0;
  uint32_t mxnWKF() const { return kernel_h_ * kernel_w_ * (wgt_pair_ ? 2 : 1); }
  //#### JO added (2026-12-07, 32 x 32 GEMM, docs/evta_gemm_2clk.md §10.9): 1 = every step is an output pair (uop bit VTA_UOP_O2):
  //#### the n_kernel_ loop runs over kernel pairs, kernel 2i + 1's tile / weights at the same offsets in the upper acc / wgt half
  uint32_t o2_ = 0;
  //#### JO added (2026-12-15, EVTA_TAP_SKIP): bit ky = no steps for kernel row ky (all its weights of this input block / pair
  //#### are 0: the packed conv0's taps past the filter, gConvTapSkip); gemmop_mxn only
  uint32_t tap_skip_ = 0;
  bool operator==(gemmop_mxn &op){
    if(tile_size_h_==op.tile_size_h_ &&
       tap_skip_ == op.tap_skip_ &&
       wgt_pair_ == op.wgt_pair_ &&
       o2_ == op.o2_ &&
       out_kernel_factor_ == op.out_kernel_factor_ &&
       dw_win_ == op.dw_win_ &&
       in_kernel_factor_ == op.in_kernel_factor_ &&
       wgt_kernel_factor_ == op.wgt_kernel_factor_ &&
       tile_size_w_ == op.tile_size_w_ &&
       in_tile_size_h_ == op.in_tile_size_h_ &&
       in_tile_size_w_ == op.in_tile_size_w_ &&
       src_factor_ == op.src_factor_ &&
       kernel_h_ == op.kernel_h_ &&
       kernel_w_ == op.kernel_w_ &&
       stride_h_ == op.stride_h_ &&
       stride_w_ == op.stride_w_ &&
       n_kernel_ == op.n_kernel_ &&
       input_base_addr_ == op.input_base_addr_ &&
       weight_base_addr_ == op.weight_base_addr_ &&
       output_base_addr_ == op.output_base_addr_)
      return true;
    return false;
  }

};

//#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): a GEMM step of a conv, paired (VTAUopPushK2) when the call is
static inline void pushGemm(VTACommandHandle cmdh, const struct gemmop_mxn *ctx, uint32_t dst, uint32_t src, uint32_t wgt) {
  if (ctx->o2_) VTAUopPushO2(cmdh, dst, src, wgt, wgt + ctx->wgt_pair_, ctx->wgt_pair_ != 0);   //#### JO added (2026-12-07)
  else if (ctx->wgt_pair_) VTAUopPushK2(cmdh, dst, src, wgt, wgt + ctx->wgt_pair_);
  else VTAUopPush(cmdh, 0, 0, dst, src, wgt, 0, 0, 0);
}

//#### JO changed (2026-10-27, systolic GEMM, docs/vta_synth_notes.md §8.4): weight-stationary uop order.
//#### The same weight block is used for all tile_h x tile_w output pixels in a row (was tile_h cycles), so a
//#### systolic GEMM that needs 16 cycles to load a weight block can hide the load. The result is the same
//#### (only the order of the integer accumulation changes); on the current GEMM the time is the same.
//#### Old order: it_out = x, it_in = kx, uops = ky x kernelIdx x y.
//#### New order: it_out = kernelIdx, it_in = kx, uops = ky x y x x (KH x tile_h x tile_w uops).
//#### Uop kernels larger than a quarter of the uop buffer (two virtual threads keep one each) keep the old order.
//#### hw_spec.h is not included here: the uop buffer depth comes from vtalib's -DVTA_LOG_UOP_BUFF_SIZE (64-bit uops).
//#### JO added (2026-12-07): inp index bit of the upper half of an inp entry (hw_spec.h VTA_INP_HI_BIT, "_k2" bitstreams)
#ifndef VTA_INP_HI_BIT
#define VTA_INP_HI_BIT 15
#endif
#ifdef VTA_LOG_UOP_BUFF_SIZE
#define GEMM_UOP_BUFF_DEPTH ((1 << VTA_LOG_UOP_BUFF_SIZE) / 8)
#else
#define GEMM_UOP_BUFF_DEPTH 8192
#endif
//#### JO added (2026-11-06): the acc depth the same way (-DVTA_LOG_ACC_BUFF_SIZE, 16 x 32-bit entries): 4096 on the
//#### single-EVTA buffers, 2048 on the multi-EVTA ones (vtalib's conv code uses ACC_MEM_ENTRY = 2048 of it)
#ifdef VTA_LOG_ACC_BUFF_SIZE
#define ACC_BUFF_DEPTH ((1 << VTA_LOG_ACC_BUFF_SIZE) / 64)
#else
#define ACC_BUFF_DEPTH 4096
#endif
//#### JO added (2026-11-15): the inp depth (16-byte entries): 4096 single, 2048 multi-EVTA (conv code uses INP_MEM_ENTRY 2048)
#ifdef VTA_LOG_INP_BUFF_SIZE
#define INP_BUFF_DEPTH ((1 << VTA_LOG_INP_BUFF_SIZE) / 16)
#else
#define INP_BUFF_DEPTH 4096
#endif
static bool evtaP2c2();
//#### JO added (2026-12-02, docs/evta_fusion_gemm_design.md §10.7): the old order's consecutive uops are a tile row apart
//#### (dst + tile_w), so a GEMM=p2c2 bitstream pairs none of them (MobileNetV2Tf: the stride-1 depthwise convs, 1.41 of
//#### 3.6 ms GEMM steps). Row order: it_out = kernelIdx (dst + outKF, src + in_kernel_factor, wgt + KH KW), it_in = the
//#### tile rows (dst + tile_w, src + stride_h in_tile_w), uops = ky x kx x x (KH KW tile_w), x innermost: stride 1 gives
//#### dst + 1, src + 1, the same wgt (PairPixels). Same steps, each dst still summed once per (ky, kx). Only on "_p2c2"
//#### (else the order before) and only depthwise (in_kernel_factor_ > 0): VGG16's large-tile 3 x 3 convs were 0.3-2 %
//#### slower with it (weight runs of tile_w / 2 steps). EVTA_MXN_ROW=0 turns it off.
static bool gemmMxnRow(const struct gemmop_mxn *ctx) {
  static const bool on = [] { const char *e = getenv("EVTA_MXN_ROW"); return !e || atoi(e) != 0; }();
  return on && evtaP2c2() && ctx->in_kernel_factor_ > 0 && ctx->stride_w_ == 1 && ctx->tile_size_w_ >= 2 &&
         ctx->kernel_h_ * ctx->kernel_w_ * ctx->tile_size_w_ <= GEMM_UOP_BUFF_DEPTH / 4;
}
static int gemmop_mxn_old(struct gemmop_mxn *ctx, VTACommandHandle cmdh) {
  if (gemmMxnRow(ctx)) {
    VTAUopLoopBegin(cmdh, ctx->n_kernel_, ctx->outKF(), ctx->in_kernel_factor_, ctx->mxnWKF());
    VTAUopLoopBegin(cmdh, ctx->tile_size_h_, ctx->tile_size_w_, ctx->stride_h_ * ctx->in_tile_size_w_, 0);
    for (uint32_t dy = 0; dy < ctx->kernel_h_; dy++)
      for (uint32_t dx = 0; dx < ctx->kernel_w_; dx++)
        for (uint32_t x = 0; x < ctx->tile_size_w_; x++)
          pushGemm(cmdh, ctx, ctx->output_base_addr_ + x, ctx->input_base_addr_ + dy * ctx->in_tile_size_w_ + dx + x,
                     ctx->weight_base_addr_ + dy * ctx->kernel_w_ + dx);
    VTAUopLoopEnd(cmdh);
    VTAUopLoopEnd(cmdh);
    return 0;
  }
  VTAUopLoopBegin(cmdh, ctx->tile_size_w_, 1, ctx->stride_w_, 0);
  VTAUopLoopBegin(cmdh, ctx->kernel_w_, 0, 1, 1);

  for (int dx = 0; dx < ctx->kernel_h_; dx++) {
    if (ctx->tap_skip_ >> dx & 1) continue;   //#### JO added (2026-12-15, EVTA_TAP_SKIP)
    for (int kernelIdx = 0; kernelIdx < ctx->n_kernel_; kernelIdx++) {
      for (int inTileHIdx = 0; inTileHIdx < ctx->tile_size_h_; inTileHIdx++) {
        pushGemm(cmdh, ctx, ctx->output_base_addr_ + kernelIdx * ctx->outKF() + inTileHIdx * ctx->tile_size_w_,
                   ctx->input_base_addr_ + kernelIdx * ctx->in_kernel_factor_ +
                       (inTileHIdx * ctx->stride_h_ + dx) * (ctx->in_tile_size_w_),
                   ctx->weight_base_addr_ + dx * ctx->kernel_w_ + kernelIdx * ctx->mxnWKF());
      }
    }
  }

  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);

  return 0;
}

int gemmop_mxn(void *param,VTACommandHandle cmdh ) {

  struct gemmop_mxn *ctx = (struct gemmop_mxn *) (param);
  if (ctx->kernel_h_ * ctx->tile_size_h_ * ctx->tile_size_w_ > GEMM_UOP_BUFF_DEPTH / 4)
    return gemmop_mxn_old(ctx, cmdh);
  VTAUopLoopBegin(cmdh, ctx->n_kernel_, ctx->outKF(), ctx->in_kernel_factor_, ctx->mxnWKF());
  VTAUopLoopBegin(cmdh, ctx->kernel_w_, 0, 1, 1);

  for (int dx = 0; dx < ctx->kernel_h_; dx++) {
    if (ctx->tap_skip_ >> dx & 1) continue;   //#### JO added (2026-12-15, EVTA_TAP_SKIP)
    for (int inTileHIdx = 0; inTileHIdx < ctx->tile_size_h_; inTileHIdx++) {
      for (int outTileWIdx = 0; outTileWIdx < ctx->tile_size_w_; outTileWIdx++) {
        pushGemm(cmdh, ctx, ctx->output_base_addr_ + inTileHIdx * ctx->tile_size_w_ + outTileWIdx,
                   ctx->input_base_addr_ + (inTileHIdx * ctx->stride_h_ + dx) * (ctx->in_tile_size_w_) +
                       outTileWIdx * ctx->stride_w_,
                   ctx->weight_base_addr_ + dx * ctx->kernel_w_);
      }
    }
  }

  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);

  return 0;
}

//#### JO added (2026-11-24, docs/evta_dw_unit.md 3, 5): the depthwise 3 x 3 conv in window mode (bitstreams "_dw"). Weights:
//#### KH entries per block (entry ky: row j = channel j, column kx). it_out = the blocks (dst + T, src + one input tile,
//#### wgt + KH), it_in = ky (src + one input row, wgt + 1); uops = the output rows x the input pixels of a row
//#### ((tile_w - 1) * s + KW steps; the first two fill the window, then every s-th writes the next output pixel). One weight
//#### block per (block, ky) over the whole tile: the run is longer than gemm_sa's 17-cycle weight fill.
int gemmop_dw(void *param, VTACommandHandle cmdh) {
  struct gemmop_mxn *ctx = (struct gemmop_mxn *)(param);
  const uint32_t s = ctx->stride_w_, wi = (ctx->tile_size_w_ - 1) * s + ctx->kernel_w_;
  VTAUopLoopBegin(cmdh, ctx->n_kernel_, ctx->outKF(), ctx->in_kernel_factor_, ctx->kernel_h_);
  VTAUopLoopBegin(cmdh, ctx->kernel_h_, 0, ctx->in_tile_size_w_, 1);
  for (uint32_t oy = 0; oy < ctx->tile_size_h_; oy++)
    for (uint32_t x = 0; x < wi; x++) {
      const bool e = x + 1 >= ctx->kernel_w_ && (x + 1 - ctx->kernel_w_) % s == 0;
      const uint32_t d = ctx->output_base_addr_ + oy * ctx->tile_size_w_ + (e ? (x + 1 - ctx->kernel_w_) / s : 0);
      const uint32_t sx = ctx->input_base_addr_ + oy * ctx->stride_h_ * ctx->in_tile_size_w_ + x;
      //#### JO added (2026-12-09, docs/evta_gemm_32x32.md §6): o2_: the blocks f and f + nP in one step (the upper inp half, the
      //#### upper acc half, wgt + wgt_pair_)
      if (ctx->o2_) VTAUopPushDwO2(cmdh, d, sx, ctx->weight_base_addr_, ctx->weight_base_addr_ + ctx->wgt_pair_, e);
      else
      VTAUopPushDw(cmdh, d, sx, ctx->weight_base_addr_, e);
    }
  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);
  return 0;
}

//#### JO changed (2026-10-27, systolic GEMM): weight-stationary order as gemmop_mxn, same number of uops.
//#### Old order: it_out = x, it_in = kernelIdx, uops = y. New order: it_out = kernelIdx, it_in = x, uops = y.
//#### JO changed (2026-11-29, pixel pairs, rtl/gemm_sa_px.v, vtalib-zcu102-systolic/tests/gemm_pair_est.py): x innermost.
//#### it_out = kernelIdx (as before), it_in = y, uops = ky x x: consecutive steps of a weight run are the pixels x, x+1 of a
//#### row (dst + 1, src + stride_w) instead of the rows y, y+1 (dst + tile_w), so a two-pixel GEMM can pair them (Resnet50 /
//#### MobileNetV2 / DeiT 1x1 convs: 43 / 39 / 16 % -> 84 / 76 / 99 % of the steps pairable). The same steps in another
//#### order (the integer accumulation of one dst is unchanged: each dst once per kernel); tile_w uops instead of tile_h.
//#### EVTA_1X1_XINNER=0: the order before.
static bool Gemm1x1XInner() {
  static const bool on = [] { const char *e = getenv("EVTA_1X1_XINNER"); return !e || atoi(e) != 0; }();
  return on;
}
static int gemmop_1x1_xinner(struct gemmop_mxn *ctx, VTACommandHandle cmdh) {
  VTAUopLoopBegin(cmdh, ctx->n_kernel_, ctx->outKF(), 0, ctx->wgt_kernel_factor_);
  VTAUopLoopBegin(cmdh, ctx->tile_size_h_, ctx->tile_size_w_, ctx->stride_h_ * ctx->in_tile_size_w_, 0);
  for (int dx = 0; dx < ctx->kernel_h_; dx++)
    for (int x = 0; x < ctx->tile_size_w_; x++)
      pushGemm(cmdh, ctx, ctx->output_base_addr_ + x, ctx->input_base_addr_ + dx * ctx->in_tile_size_w_ + x * ctx->stride_w_,
                 ctx->weight_base_addr_ + dx * ctx->kernel_w_);
  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);
  return 0;
}

int gemmop_1x1(void *param,VTACommandHandle cmdh) {

  struct gemmop_mxn *ctx = (struct gemmop_mxn *) (param);
  if (Gemm1x1XInner()) return gemmop_1x1_xinner(ctx, cmdh);
  // VTAUopLoopBegin(cmdh, ctx->tile_size_w_, 1, ctx->stride_w_, 0);
  // VTAUopLoopBegin(cmdh, ctx->n_kernel_, ctx->tile_size_w_ * ctx->tile_size_h_, 0, 1);
  // VTAUopLoopBegin(cmdh, ctx->n_kernel_, ctx->tile_size_w_ * ctx->tile_size_h_, 0, 1);
  VTAUopLoopBegin(cmdh, ctx->n_kernel_, ctx->outKF(), 0, ctx->wgt_kernel_factor_);
  VTAUopLoopBegin(cmdh, ctx->tile_size_w_, 1, ctx->stride_w_, 0);

  for (int dx = 0; dx < ctx->kernel_h_; dx++) {
    for (int inTileHIdx = 0; inTileHIdx < ctx->tile_size_h_; inTileHIdx++) {
      auto outTileHIdx = inTileHIdx;
      pushGemm(cmdh, ctx, ctx->output_base_addr_ + outTileHIdx * ctx->tile_size_w_,
                 ctx->input_base_addr_ + (inTileHIdx * ctx->stride_h_ + dx) * (ctx->in_tile_size_w_),
                 ctx->weight_base_addr_ + dx * ctx->kernel_w_);
    }

  }

  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);

  return 0;
}
// alu func
struct ShiftContext {
  uint32_t base_;
  uint32_t size_;
  uint8_t shift_;
  HalfSpec hs_ = gHalf;   //#### JO added (2026-12-08)
  bool operator==(ShiftContext &op){
    if(hs_ == op.hs_ && base_==op.base_ &&
       size_ == op.size_ &&
       shift_ == op.shift_)
      return true;
    return false;
  }
};
int alu_shr(void *param,VTACommandHandle cmdh) {
  ShiftContext *p = (ShiftContext *) (param);
  VTAUopLoopBegin(cmdh, p->size_, 1, 1, 0);
  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 1, 0, p->base_ + k * p->hs_.acc, p->base_ + k * p->hs_.acc, 0, 3, 1, p->shift_);
  VTAUopLoopEnd(cmdh);
  return 0;
}

struct AddContext {
  uint32_t dst_;
  uint32_t src_;
  uint32_t size_;
  uint32_t iter_;
  HalfSpec hs_ = gHalf;   //#### JO added (2026-12-08)
  bool operator==(AddContext &op){
    if(hs_ == op.hs_ && dst_==op.dst_ &&
       src_ == op.src_ &&
       size_ == op.size_ &&
       iter_ == op.iter_)
      return true;
    return false;
  }
};

int alu_add(void *param,VTACommandHandle cmdh) {
  AddContext *p = (AddContext *) (param);
  VTAUopLoopBegin(cmdh, p->iter_, p->size_, 1, 0);
  VTAUopLoopBegin(cmdh, p->size_, 1, 0, 0);

  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 1, 0, p->dst_ + k * p->hs_.acc, p->src_ + k * p->hs_.acc, 0, 2, 0, 0);

  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);
  return 0;
}
int alu_max(void *param,VTACommandHandle cmdh) {
  ResetAcc *p = (ResetAcc *) (param);
  VTAUopLoopBegin(cmdh, p->size_, 1, 1, 0);
  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 1, 0, p->base_ + k * p->hs_.acc, p->base_ + k * p->hs_.acc, 0, 1, 1, -128);
  VTAUopLoopEnd(cmdh);
  return 0;
}

int alu_relu(void *param,VTACommandHandle cmdh) {
  ResetAcc *p = (ResetAcc *) (param);
  VTAUopLoopBegin(cmdh, p->size_, 1, 1, 0);
  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 1, 0, p->base_ + k * p->hs_.acc, p->base_ + k * p->hs_.acc, 0, 1, 1, 0);
  VTAUopLoopEnd(cmdh);
  return 0;
}

int alu_min(void *param,VTACommandHandle cmdh) {
  ResetAcc *p = (ResetAcc *) (param);
  VTAUopLoopBegin(cmdh, p->size_, 1, 1, 0);
  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 1, 0, p->base_ + k * p->hs_.acc, p->base_ + k * p->hs_.acc, 0, 0, 1, 127);
  VTAUopLoopEnd(cmdh);
  return 0;
}

struct MulContext {
  uint32_t dst_;
  uint32_t src_;
  uint32_t size_;
  uint32_t iter_;
  bool operator==(MulContext &op){
    if(dst_==op.dst_ &&
       src_ == op.src_ &&
       size_ == op.size_ &&
       iter_ == op.iter_)
      return true;
    return false;
  }
};

int alu_mul(void *param,VTACommandHandle cmdh) {
  MulContext *p = (MulContext *) (param);
  VTAUopLoopBegin(cmdh, p->iter_, p->size_, 1, 0);
  VTAUopLoopBegin(cmdh, p->size_, 1, 0, 0);

  VTAUopPush(cmdh, 1, 0, p->dst_, p->src_, 0, 4, 0, 0);

  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);
  return 0;
}

struct GemmUOpHandle{
  struct gemmop_mxn strGemm;
  void *uopHandle_gemm[2];
  GemmUOpHandle(){
    uopHandle_gemm[0] = nullptr;
  }
};

std::vector<GemmUOpHandle*> vGemmUOpHandle[4];

struct XPGemmUOpHandle{
  struct gemmop_mxn strGemm;
  void *uopHandle_xp_gemm[2];
  XPGemmUOpHandle(){
    uopHandle_xp_gemm[0] = nullptr;
  }
};

std::vector<XPGemmUOpHandle*> vXPGemmUOpHandle[4];


struct AddUopHandle{
  struct AddContext strAdd;
  void *uopHandle_add[2];
  AddUopHandle(){
    uopHandle_add[0] = nullptr;
  }
};

std::vector<AddUopHandle*> vAddUOpHandle[4];

struct ResetUopHandle{
  struct ResetAcc strReset;
  void *uopHandle_reset[2];
  ResetUopHandle(){
    uopHandle_reset[0] = nullptr;
  }
};

std::vector<ResetUopHandle*> vResetUopHandle[4];

std::vector<ResetUopHandle*> vReluUopHandle[4];
std::vector<ResetUopHandle*> vMaxUopHandle[4];
std::vector<ResetUopHandle*> vMinUopHandle[4];


struct ShiftUopHandle{
  struct ShiftContext strShift;
  void *uopHandle_shift[2];
  ShiftUopHandle(){
    uopHandle_shift[0] = nullptr;
  }
};

std::vector<ShiftUopHandle*> vShiftUopHandle[4];

struct MulUopHandle{
  struct MulContext strMul;
  void *uopHandle_mul[2];
  MulUopHandle(){
    uopHandle_mul[0] = nullptr;
  }
};

std::vector<MulUopHandle*> vMulUopHandle[4];


//#### JO added (2026-10-31): residual of a conv fused with the elementadd (+ relu) after it (convolution_wo_tr_res).
//#### After the conv's own requantization (bias, >> shift, clip to int8), still in the acc buffer:
//####   acc = conv << convShl                                  (ALU ADD acc, acc; convShl times)
//####   acc += residual * (2^resShl I)                         (residual tile LOADed into the inp buffer at the acc layout
//####                                                           of the output tile, GEMM with a scaled identity weight)
//####   acc = (acc + 2^(sumShr-1)) >> sumShr                   (ALU ADD imm, SHR)
//####   acc = min(max(acc, relu ? 0 : -128), 127)              (ALU MAX, MIN)
//#### = round(conv * 2^convShl + residual * 2^resShl) / 2^sumShr) as the CPU elemadd for power-of-two scales (rounding
//#### up at .5 where the CPU rounds away from zero: equal for a non-negative sum, and with relu for every sum).
//#### Only ALU MIN / MAX / ADD / SHR (2-bit alu_opcode) and GEMM; the identity weight goes to the last wgt entry and
//#### the residual to the inp buffer after the conv's GEMMs of the tile (load waits on them), so the schedule is unchanged.
//#### JO changed (2026-11-14): the general conv epilogue (VTASetConvEpilogue, docs/evta_alux_epilogue.md) lowered for
//#### conv_kernel (lowerEpilogue); the residual of convolution_wo_tr_res and the output LUT of VTASetOutputLut are made into
//#### epilogue programs too. Was: struct ConvResidual {buf, idWgt, resShl, convShl, sumShr, relu, reluShl}.
//#### Per tile, in acc:
//####   conv requantize: on the GEMM writes (rq, accConv false) or ALU SHR / MAX lo0 / MIN hi0 (accConv)
//####   f1 (unary on the conv's int8): kind1 1: y = clip(x << q1, a1, b1) (ALU SHR -q1 / MAX / MIN), 2: table (accConv: ALU
//####      LUT in acc; else, no add: ALU CPY with the conv's rq and lut_en)
//####   add: acc <<= shlV (ALU SHR -shlV), residual tile LOADed into inp, GEMM with 2^shlT I
//####   the sum's requantize (rnd, shift, lo, hi): on the residual GEMM / the CPY of the table (rqSum) or ALU ADD / SHR / MAX / MIN
//####   f2 (unary on the sum's int8): as f1 (kind 0: folded into lo / hi)
struct ConvEpi {
  bool accConv;
  int lo0, hi0;
  int kind1, q1, a1, b1;
  bool add;
  void *buf, *idWgt;
  uint32_t shlV, shlT;
  int rnd, shift, lo, hi;
  int kind2, q2, a2, b2;
  bool rqSum;
  const int8_t *T; // the one table (kind1 or kind2 2), by the byte
  //#### JO added (2026-11-15, docs/evta_isa_ext.md 8.18): the add as conv * mulV + residual * mulT (a MUL step right before
  //#### the ADD, the ADD's d): the residual tile GEMMed into acc Y beside the tile (after the bias entries), Y *= mulT
  //#### (ALU MUL), then tile = tile * mulV + Y (MADD; without it MUL and ADD) with the sum's requantize (rq)
  bool madd;
  int mulV, mulT;
  //#### JO added (2026-12-11, docs/resnet50_optimization.md §5.13): the add in the store (store_dma.v RES, "_sr"): the conv runs as the
  //#### plain conv (rq to out with lo0 / hi0) and its STOREs add the residual (VTASetStoreResidual); no residual LOAD, identity
  //#### GEMM or ALU pass (convEpilogue sets it, evtaStoreRes / storeResCfg)
  bool storeRes;
};
#define RES_MAX_SHL 6
#define RES_WGT_ENTRY 1023  // last entry of WGT_MEM_ENTRY (1024) in conv_kernel
//#### JO added (2026-12-17): EVTA_WGT_CAP=<entries> (64..1024, default 1024): conv_kernel and the EVTA fc use only that many
//#### entries of each wgt half, to measure on today's bitstream what a smaller weight buffer costs (512 = half the BRAMs,
//#### docs/evta_resource_shrink.md). The upper half stays at + WGT_HALF_OFF and the identity entries stay at RES_WGT_ENTRY
//#### (the hardware is unchanged); the fit checks use the entry a smaller buffer would have (cap - 1).
#define WGT_HALF_OFF 1024
static uint32_t evtaWgtCap() {
  static const uint32_t c = [] {
    const char *e = getenv("EVTA_WGT_CAP");
    //#### JO changed (2026-12-18, docs/evta_resource_shrink.md 6): a "_wc<N>" bitstream (Makefile WCUT=1: "_wc512", the wgt
    //#### banks 2 x 512 entries, entry address bit 9 dropped) -> N entries per half unless the variable says less. There
    //#### entry e of a half is BRAM word e % 512: the identity entries 1023 / 1022 are words 511 / 510, as the checks assume.
    //const int v = e ? atoi(e) : 1024;
    //return (uint32_t)(v >= 64 && v <= 1024 ? v : 1024);
    int hw = 1024;
    char name[256] = {0};
    FILE *f = fopen("/tmp/evta_bitstream", "r");
    if (f) {
      const char *q = fgets(name, sizeof(name), f) ? strstr(name, "_wc") : nullptr;
      if (q && atoi(q + 3) >= 64 && atoi(q + 3) <= 1024) hw = atoi(q + 3);
      fclose(f);
    }
    const int v = e && *e ? std::min(atoi(e), hw) : hw;
    //#### JO added (2026-12-18): EVTA_WGT_CUT_LOG=1 prints the size in use. The name is also the mark the run scripts look for
    //#### in an executable before they run it on a "_wc<N>" bitstream (run_prof.sh: an older vtalib uses all 1024 entries there
    //#### and computes wrong results without any error).
    const int r = v >= 64 && v <= 1024 ? v : hw;
    if (const char *l = getenv("EVTA_WGT_CUT_LOG"))
      if (atoi(l) > 0) fprintf(stderr, "EVTA wgt buffer: %d entries per half (bitstream %d)\n", r, hw);
    //return (uint32_t)(v >= 64 && v <= 1024 ? v : hw);
    return (uint32_t)r;
  }();
  return c;
}
#define RES_ZERO_WGT (RES_MAX_SHL + 1)   //#### JO added (2026-12-11): the identity buffer's zero entry
// alu_opcode as the alu_* functions above use them (hw_spec.h VTA_ALU_OPCODE_*)
#define RES_ALU_MIN 0
#define RES_ALU_MAX 1
#define RES_ALU_ADD 2
#define RES_ALU_SHR 3

//#### JO added (2026-11-02): max pool 3x3 / stride 2 / pad 1 fused into a conv with relu (convolution_wo_tr_pool).
//#### The conv's output tiles (even th x tw, dividing the output) are computed with one more row above and one more column
//#### to the left (the halo of the pool window, recomputed; not at the image border, where it is the pad): after the
//#### requantize / relu the tile is in acc as [block][th(+1)][tw(+1)]. The max in two passes of ALU MAX, each a 2-level
//#### loop with one uop per output block of the thread (consecutive uops write different entries):
//####   rows: the pool's centre columns 2j + haloW of every tile row take the max with the columns left and right of them
//####         (2 instructions, in place; the left column of j = 0 is the pad at the image border, left out),
//####   cols: an area of th/2 x tw/2 entries per block after the bias entries, reset to 0, takes the max of the centre
//####         columns of rows 2i + haloH + dy - 1, dy = 0..2 (3 instructions; row -1 at the image border is the pad).
//#### The conv values are >= 0 (relu), so 0 plus the in-bounds max is the CPU's max. The pooled area is STOREd to the
//#### pool output; the conv output is not. (One instruction per window position and block took 2.7x longer, 2026-11-02.)
struct ConvPool {
  void *out;            // pool output, EVTA layout, KN x PH x PW
  uint32_t PH, PW;      // pool output size
  uint32_t py0, px0;    // this tile's first pooled pixel
  uint32_t pth, ptw;    // this tile's pooled pixels (conv tile / 2)
  bool haloH, haloW;    // the conv tile has the extra row above / column to the left
  uint32_t k = 3;       //#### JO added (2026-11-17): 3 (3 x 3 / 2 / pad 1, halo) or 2 (2 x 2 / 2 / pad 0, no halo: VGG16)
};
// acc[out + i * outRow + j * outCol + f * outF] = max(itself, acc[in + i * inRow + j * inCol + f * inF]),
// i < oh, j < ow, f < nF (one uop per f)
//#### JO changed (2026-12-11): + hs_ (gHalf): with O2 the passes of both acc halves in one instruction (conv0 + pool on O2 / K2)
struct PoolMax2Context {
  uint32_t out_, in_, oh_, ow_, outRow_, outCol_, inRow_, inCol_, nF_, outF_, inF_;
  HalfSpec hs_ = gHalf;
  bool operator==(PoolMax2Context &op) {
    return out_ == op.out_ && in_ == op.in_ && oh_ == op.oh_ && ow_ == op.ow_ && outRow_ == op.outRow_ &&
           outCol_ == op.outCol_ && inRow_ == op.inRow_ && inCol_ == op.inCol_ && nF_ == op.nF_ &&
           outF_ == op.outF_ && inF_ == op.inF_ && hs_ == op.hs_;
  }
};
int alu_poolmax2(void *param, VTACommandHandle cmdh) {
  PoolMax2Context *p = (PoolMax2Context *)(param);
  VTAUopLoopBegin(cmdh, p->oh_, p->outRow_, p->inRow_, 0);
  VTAUopLoopBegin(cmdh, p->ow_, p->outCol_, p->inCol_, 0);
  for (uint32_t k = 0; k < p->hs_.n; k++)   //#### JO: hs_ (2026-12-11)
    for (uint32_t f = 0; f < p->nF_; f++)
      VTAUopPush(cmdh, 1, 0, p->out_ + f * p->outF_ + k * p->hs_.acc, p->in_ + f * p->inF_ + k * p->hs_.acc, 0, RES_ALU_MAX, 0, 0);
  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);
  return 0;
}
struct PoolMax2UopHandle {
  PoolMax2Context ctx;
  void *uopHandle[2];
  PoolMax2UopHandle() { uopHandle[0] = nullptr; }
};
std::vector<PoolMax2UopHandle *> vPoolMax2UopHandle[4];
static void pushPoolMax2(VTACommandHandle &cmdh, uint32_t idEVTA, const PoolMax2Context &c) {
  PoolMax2Context ctx = c;
  void **h = nullptr;
  for (auto u : vPoolMax2UopHandle[idEVTA])
    if (u->ctx == ctx) { h = u->uopHandle; break; }
  if (!h) {
    auto u = new PoolMax2UopHandle();
    u->ctx = ctx;
    h = u->uopHandle;
    vPoolMax2UopHandle[idEVTA].push_back(u);
  }
  VTAPushALUOp(cmdh, h, &alu_poolmax2, &ctx, 0);
}
static void pushReset(VTACommandHandle &cmdh, uint32_t idEVTA, uint32_t base, uint32_t size);

static void *getIdentityWeights(uint32_t idEVTA) {
  static void *idWgt[4] = {nullptr, nullptr, nullptr, nullptr};
  if (!idWgt[idEVTA]) {
    const size_t esz = 16 * 16;
    //#### JO changed (2026-12-11): + a zero entry at RES_ZERO_WGT (the paired residual GEMM, conv_kernel pairRes)
    void *b = VTABufferAlloc(esz * (RES_MAX_SHL + 2));
    int8_t *p = (int8_t *)VTABufferGetVirtAddr(b);
    for (uint32_t k = 0; k <= RES_MAX_SHL + 1; k++)
      for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++)
          p[k * esz + i * 16 + j] = i == j && k <= RES_MAX_SHL ? (int8_t)(1 << k) : 0;
    VTABufferFlush(b, 0, esz * (RES_MAX_SHL + 2));
    idWgt[idEVTA] = b;
  }
  return idWgt[idEVTA];
}

// one ALU op over size acc entries: acc[base + i] = op(acc[base + i], use_imm ? imm : acc[src + i])
struct AluContext {
  uint32_t base_;
  uint32_t src_;
  uint32_t size_;
  int opcode_;
  int useImm_;
  int imm_;
  HalfSpec hs_ = gHalf;   //#### JO added (2026-12-08)
  bool operator==(AluContext &op) {
    return base_ == op.base_ && src_ == op.src_ && size_ == op.size_ && opcode_ == op.opcode_ &&
           useImm_ == op.useImm_ && imm_ == op.imm_ && hs_ == op.hs_;
  }
};
int alu_generic(void *param, VTACommandHandle cmdh) {
  AluContext *p = (AluContext *)(param);
  VTAUopLoopBegin(cmdh, p->size_, 1, 1, 0);
  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 1, 0, p->base_ + k * p->hs_.acc, p->src_ + k * p->hs_.acc, 0, p->opcode_, p->useImm_, p->imm_);
  VTAUopLoopEnd(cmdh);
  return 0;
}
struct AluUopHandle {
  AluContext ctx;
  void *uopHandle[2];
  AluUopHandle() { uopHandle[0] = nullptr; }
};
std::vector<AluUopHandle *> vAluUopHandle[4];

static void pushAlu(VTACommandHandle &cmdh, uint32_t idEVTA, uint32_t base, uint32_t src, uint32_t size, int opcode,
                    int useImm, int imm) {
  AluContext ctx = {base, src, size, opcode, useImm, imm};
  void **h = nullptr;
  for (auto u : vAluUopHandle[idEVTA])
    if (u->ctx == ctx) { h = u->uopHandle; break; }
  if (!h) {
    auto u = new AluUopHandle();
    u->ctx = ctx;
    h = u->uopHandle;
    vAluUopHandle[idEVTA].push_back(u);
  }
  VTAPushALUOp(cmdh, h, &alu_generic, &ctx, 0);
}

//#### JO added (2026-11-06): upper clip of a fused relu, e.g. ReLU6 = Clip(0, 6) -> round(6 / output scale); VTASave sets it
//#### around a conv with a fused Clip (VTASetActivationClip(hi) ... VTASetActivationClip(127)). conv_kernel puts it in the
//#### requantize (rq_hi) or an ALU MIN, the CPU convs (CPUBundle_generic.cpp) clip to it; 127 = a plain relu
thread_local int gEvtaClipHi = 127;
void VTASetActivationClip(int hi) { gEvtaClipHi = hi < 127 ? hi : 127; }

//#### JO added (2026-11-11, ALU extension, docs/evta_isa_ext.md 8.8): an elementwise int8 -> int8 table on the output of the
//#### plain EVTA convs (GELU after fc1, ...), on an "_alux" bitstream: VTASetOutputLut(T) ... VTASetOutputLut(nullptr) around
//#### the conv; out[i] = T[(uint8_t) conv out[i]]. conv_kernel LOADs T into acc 0..15 and LUTSETs it, then before each
//#### thread's STORE runs one ALU CPY over the tile (dst = src) with the conv's rq_* (if on) and lut_en: the GEMM keeps the
//#### 32-bit sum in acc, so this pass requantizes and looks up in one step (GEMM lut_en, bit 165, stays reserved).
//#### T is copied into a VTA buffer once per table pointer (the replay keeps that buffer's address).
#ifndef VTA_ALUX_CPY   // this file sees vta/vtalib's hw_spec.h, which has no extended operation numbers
#define VTA_ALUX_CPY 6
#define VTA_ALUX_LUTSET 8
#endif
#ifndef VTA_ALUX_LUT   //#### JO added (2026-11-14): the epilogue's table in acc
#define VTA_ALUX_LUT 7
#endif
#ifndef VTA_ALUX_MUL   //#### JO added (2026-11-15): the epilogue's multiplied add
#define VTA_ALUX_MUL 4
#endif
#ifndef VTA_ALUX_MADD
#define VTA_ALUX_MADD 12
#endif
thread_local const int8_t *gOutLut = nullptr;
void VTASetOutputLut(const int8_t *T) { gOutLut = T; }
//#### JO added (2026-11-12, ALU extension step 6): whether the EVTA has the extended ALU operations: "_alux" in the name of
//#### the bitstream the run scripts loaded (/tmp/evta_bitstream), always in the simulator (sim_driver.cc runs them through
//#### alu_ext_ref.h); EVTA_ALUX=0|1 overrides. Without it the extended paths fall back to the CPU (VTASetOutputLut: the
//#### table over the conv output after the run, convolution_wo_tr) or report that they did not run (layernorm_evta).
bool VTAHasAluExt() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_ALUX");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_alux") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
#endif
    }
  }
  return on;
}

//#### JO added (2026-11-15, docs/evta_isa_ext.md 8.14): the fused ALU operations MADD / MULSHR / SHRV / SHRR and the II 1
//#### slot loop: "_alux2" in /tmp/evta_bitstream (always in the simulator), EVTA_ALUX2=0|1 overrides
bool VTAHasAluExt2() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_ALUX2");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      //#### JO changed (2026-11-15): "_alux<k>" with k >= 2 (the _alux3 bitstream has the fused operations too)
      // on = f && fgets(name, sizeof(name), f) && strstr(name, "_alux2") && strncmp(name, "FAILED", 6);
      const char *q = f && fgets(name, sizeof(name), f) && strncmp(name, "FAILED", 6) ? strstr(name, "_alux") : nullptr;
      on = q && q[5] >= '2' && q[5] <= '9';
      if (f) fclose(f);
#endif
    }
    on = on && VTAHasAluExt();
  }
  return on;
}
//#### JO added (2026-11-15, docs/evta_isa_ext.md 8.15): operations 16 SQACC / 17 LUTC (alu_op_ext2): "_alux<k>" with k >= 3
//#### in /tmp/evta_bitstream (always in the simulator), EVTA_ALUX3=0|1 overrides
bool VTAHasAluExt3() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_ALUX3");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      const char *q = f && fgets(name, sizeof(name), f) && strncmp(name, "FAILED", 6) ? strstr(name, "_alux") : nullptr;
      on = q && q[5] >= '3' && q[5] <= '9';
      if (f) fclose(f);
#endif
    }
    on = on && VTAHasAluExt2();
  }
  return on;
}
//#### JO added (2026-11-23): ALU MUL with an immediate (operation 4, the imm loop): every "_alux" bitstream, and "_amul" (HLS
//#### ALUMUL=1: that operation only, no other extended operation; multi4 for the CNNs), always in the simulator;
//#### EVTA_ALUMUL=0|1 overrides. Only for paths that need nothing else (avgpool_evta)
bool VTAHasAluMul() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_ALUMUL");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_amul") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
#endif
      on = on || VTAHasAluExt();
    }
  }
  return on;
}

//#### JO added (2026-11-24, docs/evta_dw_unit.md): the depthwise window unit of gemm_sa (Makefile DWU=1, "_dw" in the bitstream
//#### name), always in the simulator; EVTA_DWU=0|1 overrides. dw_convolution_evta then runs 3 x 3 depthwise convs in window mode
bool VTAHasDwUnit() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_DWU");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_dw") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
#endif
    }
  }
  return on;
}
static void *outLutBuffer(const int8_t *T) {
  static std::mutex m;
  static std::map<const int8_t *, std::pair<void *, std::vector<int8_t>>> bufs;
  std::lock_guard<std::mutex> g(m);
  //#### JO changed (2026-11-12): remade when the table at that address changed (a freed table's address can come back)
  auto &e = bufs[T];
  void *&b = e.first;
  if (b && memcmp(e.second.data(), T, 256)) {
    VTABufferFree(b);
    b = nullptr;
  }
  if (!b) {
    e.second.assign(T, T + 256);
    b = VTABufferAlloc(256 * sizeof(int32_t));
    int32_t *p = (int32_t *)VTABufferGetVirtAddr(b);
    for (int k = 0; k < 256; k++) p[k] = (uint8_t)T[k];   // entry k / 16, lane k % 16
    VTABufferFlush(b, 0, 256 * sizeof(int32_t));
  }
  return b;
}

// acc[acc + i] += inp[inp + i] x wgt[wgt], i < size
struct ResGemmContext {
  uint32_t acc_;
  uint32_t inp_;
  uint32_t wgt_;
  uint32_t size_;
  HalfSpec hs_ = gHalf;   //#### JO added (2026-12-08)
  bool operator==(ResGemmContext &op) {
    return acc_ == op.acc_ && inp_ == op.inp_ && wgt_ == op.wgt_ && size_ == op.size_ && hs_ == op.hs_;
  }
};
int gemm_res(void *param, VTACommandHandle cmdh) {
  ResGemmContext *p = (ResGemmContext *)(param);
  VTAUopLoopBegin(cmdh, p->size_, 1, 1, 0);
  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 0, 0, p->acc_ + k * p->hs_.acc, p->inp_ + k * p->hs_.inp, p->wgt_, 0, 0, 0);
  VTAUopLoopEnd(cmdh);
  return 0;
}
//#### JO added (2026-12-11, conv_kernel pairRes): the residual of kernel k in the lower and of k + nP in the upper half of the same
//#### K2 inp entry, one O2 step with the block pair (kp) for both acc halves: acc[a] += I x lo + 0 x hi (wgt RES_WGT_ENTRY, wgt2
//#### RES_WGT_ENTRY - 1), acc[a | VTA_ACC_HALF] += 0 x lo + I x hi (the same ^ VTA_WGT_HALF): half the steps of a GEMM per half
int gemm_res_o2(void *param, VTACommandHandle cmdh) {
  ResGemmContext *p = (ResGemmContext *)(param);
  VTAUopLoopBegin(cmdh, p->size_, 1, 1, 0);
  VTAUopPushO2(cmdh, p->acc_, p->inp_, p->wgt_, p->wgt_ - 1, 1);
  VTAUopLoopEnd(cmdh);
  return 0;
}
struct ResGemmUopHandle {
  ResGemmContext ctx;
  void *uopHandle[2];
  ResGemmUopHandle() { uopHandle[0] = nullptr; }
};
std::vector<ResGemmUopHandle *> vResGemmUopHandle[4];

static void pushResGemm(VTACommandHandle &cmdh, uint32_t idEVTA, uint32_t acc, uint32_t inp, uint32_t size, bool o2 = false) {
  //#### JO: o2 (2026-12-11): the paired residual GEMM (gemm_res_o2; hs_ n 3 keeps its uops apart from the per-half ones)
  ResGemmContext ctx = {acc, inp, RES_WGT_ENTRY, size};
  if (o2) ctx.hs_ = HalfSpec{3, 0, 0, 0};
  void **h = nullptr;
  for (auto u : vResGemmUopHandle[idEVTA])
    if (u->ctx == ctx) { h = u->uopHandle; break; }
  if (!h) {
    auto u = new ResGemmUopHandle();
    u->ctx = ctx;
    h = u->uopHandle;
    vResGemmUopHandle[idEVTA].push_back(u);
  }
  VTAPushGEMMOp(cmdh, h, o2 ? &gemm_res_o2 : &gemm_res, &ctx, 0);
}

//#### JO added (2026-11-04, bias reset): the conv bias as the start of the accumulation. The bias entries are LOADed into
//#### acc (bias + f, f < nF) before the reset GEMM, and the reset writes acc[base + f * T + p] = acc[bias + f] (GEMM
//#### bias_reset, VTAUopPush reset_out 2) instead of 0, so the ALU ADD of the bias after the GEMMs goes away (same sums,
//#### integer). Only on a bitstream that has it (gemm_sa sa_rmw.v, 2026-11-04): "bias" in the name of the bitstream the
//#### run scripts loaded (/tmp/evta_bitstream); EVTA_BIAS_RESET=0|1 overrides.
static bool evtaBiasReset() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_BIAS_RESET");
    if (e && *e) on = atoi(e) > 0;
    else {
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      //#### JO changed (2026-11-04): an "_rq" bitstream (requantize, below) has the bias reset too
      //on = f && fgets(name, sizeof(name), f) && strstr(name, "bias") && strncmp(name, "FAILED", 6);
      on = f && fgets(name, sizeof(name), f) && (strstr(name, "bias") || strstr(name, "_rq")) && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
    }
  }
  return on;
}
//#### JO added (2026-12-05, EVTA_BIAS_KEEP): the bias (bias reset) and depthwise shift entries a conv tile LOADs into acc
//#### stay there for the next tile of the same call when the next tile LOADs the same DRAM rows to the same acc entries
//#### (one filter group, same tile size): nothing between writes them (the tile GEMMs write below biasAt, the shift /
//#### residual Y / pooled area lie after them). One record per EVTA, thread and kind; cleared at a call's first tile
//#### (offset 0, 0) and by the output LUT LOAD into acc 0..15. EVTA_BIAS_KEEP=0: LOAD every tile as before.
struct AccKeep {
  const void *buf;
  uint32_t off, n, sram;
};
//#### JO changed (2026-12-09): + 3 dw shift of the upper acc half (DW2)
static AccKeep gAccKeep[4][4][4];   // [idEVTA][thread][0 bias, 1 dw shift, 2 bias of the O2 upper acc half (2026-12-08), 3 dw shift upper]
static bool evtaBiasKeep() {
  static const bool on = !getenv("EVTA_BIAS_KEEP") || atoi(getenv("EVTA_BIAS_KEEP")) != 0;
  return on;
}
static void accKeepClear(uint32_t idEVTA) { memset(gAccKeep[idEVTA & 3], 0, sizeof(gAccKeep[0])); }
// true: the entries already hold these rows (skip the LOAD); else records them (the caller LOADs)
static bool accKeepHit(uint32_t idEVTA, uint32_t thread, int kind, const void *buf, uint32_t off, uint32_t n,
                       uint32_t sram) {
  if (!evtaBiasKeep() || thread >= 4) return false;
  AccKeep &k = gAccKeep[idEVTA & 3][thread][kind];
  if (k.buf == buf && k.off == off && k.n == n && k.sram == sram) return true;
  k = {buf, off, n, sram};
  return false;
}
//#### JO added (2026-11-04): declared here: this file includes vta/vtalib's runtime.h (not this copy's include/zcu102/vta/runtime.h,
//#### where it is declared); defined in this copy's lib/zcu102/api.cc
extern "C" void VTARequant(VTACommandHandle cmd, int en, int round, int shift, int lo, int hi);
extern "C" void VTAAluLut(VTACommandHandle cmd, int en);   //#### JO added (2026-11-11, ALU extension)
extern "C" void VTARequantAcc(VTACommandHandle cmd, int en);   //#### JO added (2026-12-10, "_rqa")
extern "C" void VTASetStorePool(VTACommandHandle cmd, uint32_t cfg);   //#### JO added (2026-12-13, "_sp")
extern "C" void VTASetStoreResidual(VTACommandHandle cmd, void *out, void *res, uint64_t cfg);   //#### JO added (2026-12-11, "_sr")
extern "C" void VTASetOutPage(VTACommandHandle cmd, int page);   //#### JO added (2026-12-12, "_opg")
//#### JO added (2026-12-15, EVTA_RUN_TAIL)
extern "C" int VTATailOn(VTACommandHandle cmd);
extern "C" int VTASetPreWaitHook(VTACommandHandle cmdH, void (*hook)(void *ctx), void *ctx);   //#### JO (2026-12-15, EVTA_INPUT_PRE)
extern "C" uint32_t VTATailTake(VTACommandHandle cmd, uint64_t *info, int *from_prev);
extern "C" void VTATailSet(VTACommandHandle cmd, uint32_t n, uint64_t info);
extern "C" void VTASetBiasAdd(VTACommandHandle cmd, int en, uint32_t base);   //#### JO added (2026-12-12, "_bf")
//#### JO added (2026-11-04, requantize): the requantize of conv / fc outputs on the write to out (VTARequant, GEMM / ALU rq_*)
//#### instead of the ALU SHR / MAX / MIN (+ the rounding ADD); only on a bitstream that has it (gemm_sa sa_rmw.v, vta.cc
//#### alu(), 2026-11-04): "_rq" in the name of the bitstream the run scripts loaded (/tmp/evta_bitstream); EVTA_REQUANT=0|1
//#### overrides. Used by conv_kernel (plain conv: on its GEMMs; fused max pool: on the column MAX passes; fused residual: on
//#### the residual GEMM) and fc_evta_core (on its GEMMs).
static bool evtaRequant() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_REQUANT");
    if (e && *e) on = atoi(e) > 0;
    else {
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_rq") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
    }
  }
  return on;
}
//#### JO added (2026-12-10, docs/evta_alu_rqacc.md): the ALU writes the requantized int8 into acc with rq_acc (HLS RQACC=1,
//#### "_rqa" in the bitstream name; always in the simulator); EVTA_RQ_ACC=0|1 overrides. conv_kernel then does a conv's
//#### requantize in acc (the epilogues that need the conv's int8 in acc: Resnet's residual adds) as one ALU SHR with the rq
//#### clip [lo0, hi0] instead of SHR, MAX, MIN (the same values)
//#### JO added (2026-12-11, docs/resnet50_optimization.md §5.10): GEMM rq into acc (sa_rmw GRQA, "_grqa" in the bitstream name;
//#### always in the simulator; EVTA_GEMM_RQA=0|1 overrides): a GEMM instruction with rq round 3 also writes clip(acc >> shift, lo,
//#### hi) sign-extended into acc (each dst at most once in it, and an ALU instruction before the next acc access: conv_kernel gRqa)
static bool evtaGemmRqAcc() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_GEMM_RQA");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_grqa") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
#endif
    }
  }
  return on > 0;
}
//#### JO added (2026-12-11, docs/resnet50_optimization.md §5.13): the store adds a residual (store_dma.v RES, Makefile STRES=1, "_sr_" in
//#### the bitstream name; always in the simulator); EVTA_STORE_RES=0|1 overrides
//#### JO added (2026-12-12, docs/resnet50_optimization.md §5.17): two out pages (Makefile OPG=1, "_opg" in the bitstream name; always in
//#### the simulator): a GEMM's int8 goes to out entry dst + page x VTA_ACC_BUFF_DEPTH (VTASetOutPage); EVTA_OUT_PAGE=0|1 overrides
//#### JO added (2026-12-12, docs/resnet50_optimization.md §5.18): the bias in the first GEMM (Makefile BFOLD=1, "_bf" in the bitstream name;
//#### always in the simulator): VTASetBiasAdd; EVTA_BIAS_FOLD=0|1 overrides
static bool evtaBiasFold() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_BIAS_FOLD");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_bf_") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
#endif
    }
  }
  return on > 0;
}
static bool evtaOutPage() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_OUT_PAGE");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_opg") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
#endif
    }
  }
  return on > 0;
}
//#### JO added (2026-12-13, docs/resnet50_optimization.md §5.22, "_sp", store_dma.v POOL): the fused max pool in the STORE (the
//#### conv's GEMMs write the requantized int8 to out, the STORE reads the tile and writes its pool; no ALU passes). Default:
//#### the simulator, a bitstream with "_sp_" in its name; EVTA_STORE_POOL=0|1 overrides
static bool evtaStorePool() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_STORE_POOL");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_sp_") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
#endif
    }
  }
  return on > 0;
}
static bool evtaStoreRes() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_STORE_RES");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_sr_") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
#endif
    }
  }
  return on > 0;
}
static bool evtaRqAcc() {
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_RQ_ACC");
    if (e && *e) on = atoi(e) > 0;
    else {
#if (NESTC_USE_VTASIM)
      on = 1;
#else
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      on = f && fgets(name, sizeof(name), f) && strstr(name, "_rqa") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
#endif
    }
  }
  return on;
}
//#### JO added (2026-11-05): smallest conv output tile (conv_kernel pads smaller tiles with dummy rows / columns), default
//#### MIN_H_SIZE / MIN_W_SIZE. The HLS GEMM (vta/vtalib) needs it: its acc read-modify-write has no hazard check and the same
//#### dst comes back every tile_h * tile_w uops (gemmop_mxn). The systolic GEMM forwards in-flight dsts (sa_rmw.v), so a
//#### smaller tile only saves the dummy GEMM / ALU work: 1 on a systolic bitstream (_sa_ in /tmp/evta_bitstream; VGG16 EVTA
//#### 13.3 -> 7.0 ms with nVirtualThread 2 on its 4 x 4 / 2 x 2 convs, dumps identical), else dflt. EVTA_MIN_TILE=<n> overrides it.
static bool evtaSystolic() {   // systolic GEMM bitstream loaded (_sa_ in /tmp/evta_bitstream)
  static int on = -1;
  if (on < 0) {
    char name[256] = {0};
    FILE *f = fopen("/tmp/evta_bitstream", "r");
    on = f && fgets(name, sizeof(name), f) && strstr(name, "_sa_") && strncmp(name, "FAILED", 6);
    if (f) fclose(f);
  }
  return on;
}
static uint32_t evtaMinTile(uint32_t dflt) {
  static int m = -1;
  if (m < 0) {
    const char *e = getenv("EVTA_MIN_TILE");
    m = e && *e ? std::max(1, atoi(e)) : evtaSystolic() ? 1 : 0;
  }
  return m ? m : dflt;
}
//#### JO changed (2026-12-02): srcF_ = bias entries from one block to the next (1; 4 with the bias in 4 banks, biasRep4)
struct BiasResetContext {
  uint32_t base_, bias_, T_, nF_, srcF_;
  HalfSpec hs_ = gHalf;   //#### JO added (2026-12-08)
  bool operator==(BiasResetContext &op) {
    return base_ == op.base_ && bias_ == op.bias_ && T_ == op.T_ && nF_ == op.nF_ && srcF_ == op.srcF_ && hs_ == op.hs_;
  }
};
int bias_reset_acc(void *param, VTACommandHandle cmdh) {
  BiasResetContext *p = (BiasResetContext *)(param);
  VTAUopLoopBegin(cmdh, p->nF_, p->T_, p->srcF_, 0);
  VTAUopLoopBegin(cmdh, p->T_, 1, 0, 0);
  if (p->hs_.r) VTAUopPushResetO2(cmdh, 2, p->base_, p->bias_);   //#### JO added (2026-12-09): both halves in one step
  else
  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 0, 2, p->base_ + k * p->hs_.acc, p->bias_ + k * p->hs_.acc, 0, 0, 0, 0);
  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);
  return 0;
}
struct BiasResetUopHandle {
  BiasResetContext ctx;
  void *uopHandle[2];
  BiasResetUopHandle() { uopHandle[0] = nullptr; }
};
std::vector<BiasResetUopHandle *> vBiasResetUopHandle[4];
static void pushBiasReset(VTACommandHandle &cmdh, uint32_t idEVTA, uint32_t base, uint32_t bias, uint32_t T, uint32_t nF,
                          uint32_t srcF) {
  BiasResetContext ctx = {base, bias, T, nF, srcF};
  void **h = nullptr;
  for (auto u : vBiasResetUopHandle[idEVTA])
    if (u->ctx == ctx) { h = u->uopHandle; break; }
  if (!h) {
    auto u = new BiasResetUopHandle();
    u->ctx = ctx;
    h = u->uopHandle;
    vBiasResetUopHandle[idEVTA].push_back(u);
  }
  VTAPushGEMMOp(cmdh, h, &bias_reset_acc, &ctx, 0);
}

//#### JO added (2026-11-08, docs/evta_runtime_compare.md 7.21): depthwise conv on the EVTA (dw_convolution_evta). One
//#### 16-channel block of the EVTA layout N{C/16}HW16 is a plane of H x W x 16, so the depthwise conv is a 16 -> 16 conv
//#### per block whose weights are diagonal (diag(w[c][ky][kx]), one wgt entry per tap, written by VTASave): conv_kernel
//#### with one input tile per output block (LOADed per block into the thread's inp half, gemmop_mxn in_kernel_factor_)
//#### and no loop over input blocks. The per-channel power-of-two scales are a per-channel shift: the shifts (int32, one
//#### acc entry of 16 per block, after the bias entries) are LOADed into acc and an ALU SHR with that vector operand
//#### (dst = the tile, src = the block's shift entry) shifts the sum; the round half up is 2^(shift - 1) in the bias
//#### (VTASave). The clip to [lo, hi] (relu6) by the requantize of that SHR (rq shift 0) or ALU MAX / MIN.
//#### 1/16 of the GEMM's MACs are used, but the A53's NEON (no int8 dot product) is slower still.
struct ConvDw {
  void *shift;   // int32 per channel, VTA buffer
  int lo, hi;
  //#### JO added (2026-11-24, docs/evta_dw_unit.md): the weights for the window mode (KH entries per block, gemmop_dw),
  //#### else nullptr (the diagonal weights of the bundle, gemmop_mxn)
  void *winW = nullptr;
};
// acc[base + f * T + i] >>= acc[src + f], i < T, f < nF
struct DwShrContext {
  uint32_t base_, src_, T_, nF_;
  HalfSpec hs_ = gHalf;   //#### JO added (2026-12-09, DW2): both acc halves in one instruction
  bool operator==(DwShrContext &op) { return base_ == op.base_ && src_ == op.src_ && T_ == op.T_ && nF_ == op.nF_ && hs_ == op.hs_; }
};
int alu_dw_shr(void *param, VTACommandHandle cmdh) {
  DwShrContext *p = (DwShrContext *)(param);
  VTAUopLoopBegin(cmdh, p->nF_, p->T_, 1, 0);
  VTAUopLoopBegin(cmdh, p->T_, 1, 0, 0);
  for (uint32_t k = 0; k < p->hs_.n; k++) VTAUopPush(cmdh, 1, 0, p->base_ + k * p->hs_.acc, p->src_ + k * p->hs_.acc, 0, 3, 0, 0);
  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);
  return 0;
}
struct DwShrUopHandle {
  DwShrContext ctx;
  void *uopHandle[2];
  DwShrUopHandle() { uopHandle[0] = nullptr; }
};
std::vector<DwShrUopHandle *> vDwShrUopHandle[4];
static void pushDwShr(VTACommandHandle &cmdh, uint32_t idEVTA, uint32_t base, uint32_t src, uint32_t T, uint32_t nF) {
  DwShrContext ctx = {base, src, T, nF};
  void **h = nullptr;
  for (auto u : vDwShrUopHandle[idEVTA])
    if (u->ctx == ctx) { h = u->uopHandle; break; }
  if (!h) {
    auto u = new DwShrUopHandle();
    u->ctx = ctx;
    h = u->uopHandle;
    vDwShrUopHandle[idEVTA].push_back(u);
  }
  VTAPushALUOp(cmdh, h, &alu_dw_shr, &ctx, 0);
}

//#### JO added (2026-11-10): EVTA_CONV_BURST (default 1): longer DMA transfers in the conv tiles. A 2D LOAD / STORE whose rows
//#### are contiguous in DRAM (stride = row) and in SRAM (no pads) becomes one row: the load / store modules move a row as one
//#### transfer, and a 1x1 output tile 9 x 11 went out as 9 rows of 176 bytes. A 1x1 conv (no residual / pool / depthwise)
//#### loads all of a thread's weights ([kernel][channel], rows of cBlocks x 256 bytes) with the first input channel block
//#### when they fit its wgt part (was one 256-byte row per kernel and channel block); its GEMMs read them at
//#### channel + kernel x cBlocks (gemmop_mxn wgt_kernel_factor_). Same instructions otherwise, same results.
static bool evtaConvBurst() {
  static const bool on = [] {
    const char *e = getenv("EVTA_CONV_BURST");
    return !e || atoi(e) != 0;
  }();
  return on;
}
static void loadBuffer2D(VTACommandHandle cmd, void *buf, uint32_t off, uint32_t x, uint32_t y, uint32_t stride,
                         uint32_t xp0, uint32_t yp0, uint32_t xp1, uint32_t yp1, uint32_t sram, uint32_t type) {
  if (evtaConvBurst() && y > 1 && stride == x && !xp0 && !yp0 && !xp1 && !yp1 && (uint64_t)x * y < 65536) {
    x *= y;
    y = 1;
  }
  VTALoadBuffer2D(cmd, buf, off, x, y, stride, xp0, yp0, xp1, yp1, sram, type);
}
static void storeBuffer2D(VTACommandHandle cmd, uint32_t sram, uint32_t type, void *buf, uint32_t off, uint32_t x,
                          uint32_t y, uint32_t stride) {
  if (evtaConvBurst() && y > 1 && stride == x && (uint64_t)x * y < 65536) {
    x *= y;
    y = 1;
  }
  VTAStoreBuffer2D(cmd, sram, type, buf, off, x, y, stride);
}

//#### JO added (2026-11-16, docs/evta_isa_ext.md 8.21): EVTA_LOAD_AHEAD (default 2): the first LOADs of a filter group /
//#### tile of conv_kernel no longer wait for the group before it to be stored. Before, the load queue's first pops took
//#### the tokens of the group's acc resets, which come after the previous group's epilogue and STORE (compute waits for
//#### the store there), so the input and weights of every group were LOADed while compute stood still. Now, inside one
//#### EVTA run of convolution_wo_tr_impl, the next group's first LOADs take the tokens of the last GEMMs before (inp / wgt
//#### are free then; the resets push no token), and the epilogue residual (ADD) goes into the inp entries above
//#### INP_MEM_ENTRY after the first input, behind one more token per thread that compute pushes when that thread's
//#### epilogue has read the residual before. The last group of the run (gAhead.last) ends as before, so every run
//#### leaves the queues as before. 2: also no weight LOAD when a 1x1 conv's weights all fit (one filter group) and the
//#### group before in the run LOADed the same weights. 0 = as before; not with a residual the upper inp cannot hold.
//#### The inp half (double buffer) alternates across the groups: the next group's first input LOAD waits only for thread
//#### 0's last GEMM, whose half (odd block count) the other threads may still read. Board (_alux3, OMP 1, dumps identical):
//#### Resnet50 68.85 -> 65.41, MobileNetV2 17.29 -> 15.29, Resnet18 23.05 -> 22.55, DeiT 47.09 -> 46.23 ms.
struct ConvAhead {
  bool on = false, open = false, last = false;   // in convolution_wo_tr_impl; tokens of the group before; last of the run
  const void *wgt = nullptr;                     // weights resident from the group before (level 2)
  uint32_t wgtKey = 0;
  uint32_t inpPtr = 0;                           // inp half of the last input LOAD (conv_kernel inputSramPtr)
  //#### JO added (2026-12-12, EVTA_ST_PP): the store -> compute tokens not popped yet (oldest first: count, acc part, ping-pong)
  //#### and the acc part of the next ping-pong group
  //struct StPend { uint32_t n; uint32_t par; bool pp; } st[3];
  struct StPend { uint32_t n; uint32_t par; bool pp; bool opg; } st[3];   //#### JO: + opg (out page mode, 2026-12-12)
  uint32_t nSt = 0, par = 0;
};
static thread_local ConvAhead gAhead;
static int evtaLoadAhead() {
  static const int v = getenv("EVTA_LOAD_AHEAD") ? atoi(getenv("EVTA_LOAD_AHEAD")) : 2;
  return v;
}
struct ConvAheadScope {
  ConvAheadScope() { gAhead = ConvAhead(); gAhead.on = evtaLoadAhead() > 0; }
  ~ConvAheadScope() { gAhead = ConvAhead(); }
};

//#### JO added (2026-11-14): conv epilogue (VTASetConvEpilogue, VTABundle.h; docs/evta_alux_epilogue.md)
thread_local const VTAEpilogue *gConvEpi = nullptr;
void VTASetConvEpilogue(const VTAEpilogue *e) { gConvEpi = e; }

static int32_t epiRq(int32_t v, int rnd, int shift, int lo, int hi) {
  uint32_t h = (rnd != 0 && shift != 0) ? (uint32_t)1 << (shift - 1) : 0;
  if (rnd == 2 && shift != 0 && v < 0)
    h -= 1;
  const int32_t q = (int32_t)((uint32_t)v + h) >> shift;
  return q < lo ? lo : q > hi ? hi : q;
}
// steps [b, e) on v; tv: the tensors' values (nullptr: no ADD in [b, e))
static int32_t epiRun(const VTAEpilogue &E, int b, int e, int32_t v, const int8_t *tv) {
  for (int i = b; i < e; i++) {
    const VTAEpiStep &s = E.s[i];
    switch (s.op) {
    //#### JO changed (2026-11-15, docs/evta_isa_ext.md 8.18): ADD d (the tensor's multiplier, 0 = 1), MUL
    case VTA_EPI_ADD:
      v = (int32_t)(((uint32_t)v << s.b) + ((uint32_t)(int32_t)tv[s.a] << s.c) * (uint32_t)(s.d ? s.d : 1));
      break;
    case VTA_EPI_RQ: v = epiRq(v, s.a, s.b, s.c, s.d); break;
    case VTA_EPI_CLIP: v = v < s.a ? s.a : v > s.b ? s.b : v; break;
    case VTA_EPI_SHL: v = (int32_t)((uint32_t)v << s.a); break;
    case VTA_EPI_LUT: v = E.lut[s.a][(uint8_t)v]; break;
    case VTA_EPI_MUL: v = (int32_t)((uint32_t)v * (uint32_t)s.a); break;
    default: break;
    }
  }
  return v;
}
int8_t VTAEpilogueRef(const VTAEpilogue *e, int8_t x, const int8_t *tv) {
  const int32_t v = epiRun(*e, 0, e->n, x, tv);
  return (int8_t)(v < -128 ? -128 : v > 127 ? 127 : v);
}
// the unary steps [b, e) on x in [lo, hi]: kind 0 = clip(x, a, bb) (also nothing), 1 = clip(x << q, a, bb) (q 1..7),
// 2 = a table (T by the byte, x clipped to [lo, hi] first); *ok = false when a value leaves int8
static int epiUnary(const VTAEpilogue &E, int b, int e, int lo, int hi, int *q, int *a, int *bb, int8_t *T, bool *ok) {
  int32_t f[256];
  for (int x = lo; x <= hi; x++) {
    f[x + 128] = epiRun(E, b, e, x, nullptr);
    if (f[x + 128] < -128 || f[x + 128] > 127)
      *ok = false;
  }
  const int A = f[lo + 128], B = f[hi + 128];
  for (int k = 0; k < 8 && A <= B; k++) {
    bool m = true;
    for (int x = lo; x <= hi && m; x++) {
      const int32_t y = x * (1 << k);
      m = (y < A ? A : y > B ? B : y) == f[x + 128];
    }
    if (m) {
      *q = k, *a = A, *bb = B;
      return k ? 1 : 0;
    }
  }
  //#### JO added (2026-11-24): kind 3 = clip((x + 2^(q-1)) >> q, a, bb) (q 1..7; a relu to a 2^q larger scale, torchvision
  //#### ResNet50 layer4.0): base ALU ADD / SHR / MAX / MIN, no table (so also without the ALU extension)
  for (int k = 1; k < 8 && A <= B; k++) {
    bool m = true;
    for (int x = lo; x <= hi && m; x++) {
      const int32_t y = (x + (1 << (k - 1))) >> k;
      m = (y < A ? A : y > B ? B : y) == f[x + 128];
    }
    if (m) {
      *q = k, *a = A, *bb = B;
      return 3;
    }
  }
  for (int k = 0; k < 256; k++) {
    const int x = (int8_t)k;
    T[k] = (int8_t)f[(x < lo ? lo : x > hi ? hi : x) + 128];
  }
  return 2;
}
// a table that stays (outLutBuffer keeps a VTA buffer per table address)
static const int8_t *epiTable(const int8_t *T) {
  static std::mutex m;
  static std::vector<int8_t *> all;
  std::lock_guard<std::mutex> g(m);
  for (auto *t : all)
    if (!memcmp(t, T, 256))
      return t;
  int8_t *t = new int8_t[256];
  memcpy(t, T, 256);
  all.push_back(t);
  return t;
}
static void *getIdentityWeights(uint32_t idEVTA);
static void pushAlu2(VTACommandHandle cmdh, uint32_t idEVTA, int op, int io, int ii, int d, int dfo, int dfi, int s, int sfo,
                     int sfi, bool useImm, int imm);   //#### JO (2026-11-15)
// the program for conv_kernel on this bitstream; false: the CPU does it (convolution_wo_tr: the plain conv, VTAEpilogueRef)
static bool lowerEpilogueUncached(const VTAEpilogue &E, bool relu, uint32_t idEVTA, ConvEpi *p) {
  memset(p, 0, sizeof(*p));
  const bool rqOn = evtaRequant(), alux = VTAHasAluExt();
  if (E.n < 0 || E.n > VTA_EPI_MAX_STEPS)
    return false;
  int add = -1;
  for (int i = 0; i < E.n; i++) {
    const VTAEpiStep &s = E.s[i];
    if (s.op == VTA_EPI_ADD) {
      // one add (a second residual would need its own inp area and LOAD)
      if (add >= 0 || s.a < 0 || s.a > 1 || !E.t[s.a] || s.b < 0 || s.b > 15 || s.c < 0 || s.c > RES_MAX_SHL ||
          s.d < -32768 || s.d > 32767)
        return false;
      add = i;
    } else if (s.op == VTA_EPI_MUL) {   //#### JO added (2026-11-15): only right before the ADD (checked below)
      if (s.a < -32768 || s.a > 32767)
        return false;
    } else if (s.op == VTA_EPI_LUT) {
      if (s.a < 0 || s.a > 1 || !E.lut[s.a])
        return false;
    } else if (s.op == VTA_EPI_RQ) {
      //#### JO changed (2026-11-15): shift up to 31 (rq_shift 5 bits); 15 where the ALU SHR does it (below)
      if (s.a < 0 || s.a > 2 || s.b < 0 || s.b > 31 || s.c > s.d)
        return false;
    } else if (s.op == VTA_EPI_SHL) {
      if (s.a < 0 || s.a > 15)
        return false;
    } else if (s.op != VTA_EPI_CLIP)
      return false;
  }
  bool ok = true;
  int8_t T1[256], T2[256];
  int q, a, b;
  p->lo0 = relu ? 0 : -128;
  p->hi0 = relu ? gEvtaClipHi : 127;
  p->add = add >= 0;
  //#### JO added (2026-11-15): MUL only as the conv's multiplier right before the ADD
  int f1End = p->add ? add : E.n;
  p->mulV = p->mulT = 1;
  if (p->add && add > 0 && E.s[add - 1].op == VTA_EPI_MUL)
    p->mulV = E.s[add - 1].a, f1End = add - 1;
  for (int i = 0; i < E.n; i++)
    if (E.s[i].op == VTA_EPI_MUL && !(p->add && i == add - 1))
      return false;
  if (p->add && E.s[add].d)
    p->mulT = E.s[add].d;
  p->madd = p->add && (p->mulV != 1 || p->mulT != 1);
  const int k1 = epiUnary(E, 0, f1End, p->lo0, p->hi0, &q, &a, &b, T1, &ok);
  if (k1 == 0)
    p->lo0 = a, p->hi0 = b;
  //else if (k1 == 1)
  else if (k1 == 1 || k1 == 3)   //#### JO changed (2026-11-24): kind 3 (right shift with rounding)
    p->q1 = q, p->a1 = a, p->b1 = b;
  p->kind1 = k1;
  if (k1 == 2)
    p->T = epiTable(T1);
  if (!p->add) {
    //p->accConv = !rqOn || k1 == 1;
    p->accConv = !rqOn || k1 == 1 || k1 == 3;   //#### JO changed (2026-11-24): kind 3 in acc too
    return ok && (k1 != 2 || alux);
  }
  p->accConv = true;
  const VTAEpiStep &s = E.s[add];
  p->buf = E.t[s.a];
  p->idWgt = getIdentityWeights(idEVTA);
  p->shlV = s.b;
  p->shlT = s.c;
  // the sum to int8: an RQ, or a CLIP inside int8 (RQ with shift 0)
  int j = add + 1;
  if (j < E.n && E.s[j].op == VTA_EPI_RQ)
    p->rnd = E.s[j].a, p->shift = E.s[j].b, p->lo = E.s[j].c, p->hi = E.s[j].d;
  else if (j < E.n && E.s[j].op == VTA_EPI_CLIP)
    p->rnd = 0, p->shift = 0, p->lo = E.s[j].a, p->hi = E.s[j].b;
  else
    return false;
  j++;
  if (p->lo < -128 || p->hi > 127)
    return false;
  if (!p->shift)
    p->rnd = 0;
  // round 2 rounds negative halves down, round 1 up: the same result when the rest gives one value for all of
  // [lo, min(0, hi)] (a relu after the add), so round 1 (no requantize needed)
  if (p->rnd == 2) {
    bool same = true;
    const int32_t v0 = epiRun(E, j, E.n, p->lo, nullptr);
    for (int x = p->lo; x <= std::min(0, p->hi) && same; x++)
      same = epiRun(E, j, E.n, x, nullptr) == v0;
    if (same)
      p->rnd = 1;
  }
  const int k2 = epiUnary(E, j, E.n, p->lo, p->hi, &q, &a, &b, T2, &ok);
  if (k2 == 0)
    p->lo = a, p->hi = b;
  //else if (k2 == 1)
  else if (k2 == 1 || k2 == 3)   //#### JO changed (2026-11-24): kind 3 (right shift with rounding)
    p->q2 = q, p->a2 = a, p->b2 = b;
  p->kind2 = k2;
  if (k2 == 2) {
    if (k1 == 2)
      return false; // one table per conv (LUTSET once before the tiles)
    p->T = epiTable(T2);
  }
  //p->rqSum = rqOn && k2 != 1;
  p->rqSum = rqOn && k2 != 1 && k2 != 3;   //#### JO changed (2026-11-24): kind 3 after the sum in acc
  //#### JO added (2026-11-15): the multiplied add needs the ALU MUL and the rq on the ALU write, no table / shift after it
  if (p->madd && (!alux || !rqOn || k2 != 0 || p->shlV || p->shlT))
    return false;
  if (!p->rqSum && p->rnd == 2)
    return false; // the ALU ADD / SHR cannot round half away from zero
  if (!p->rqSum && p->shift > 15)
    return false; // ALU SHR -16..15
  return ok && (p->T == nullptr || alux);
}
// cached by the program (with its tables' contents), relu and the clip; the tensors are filled in each call
static bool lowerEpilogue(const VTAEpilogue &E, bool relu, uint32_t idEVTA, ConvEpi *p) {
  struct Entry {
    VTAEpilogue e;
    int8_t lut[2][256];
    bool relu;
    int clipHi;
    uint32_t id;
    bool ok;
    ConvEpi p;
  };
  static std::mutex m;
  static std::vector<Entry *> cache;
  std::lock_guard<std::mutex> g(m);
  auto same = [&](const Entry *c) {
    if (c->relu != relu || c->clipHi != gEvtaClipHi || c->id != idEVTA || c->e.n != E.n ||
        memcmp(c->e.s, E.s, sizeof(VTAEpiStep) * E.n))
      return false;
    for (int i = 0; i < 2; i++)
      if ((c->e.lut[i] == nullptr) != (E.lut[i] == nullptr) || (E.lut[i] && memcmp(c->lut[i], E.lut[i], 256)))
        return false;
    for (int i = 0; i < 2; i++)
      if ((c->e.t[i] == nullptr) != (E.t[i] == nullptr))
        return false;
    return true;
  };
  Entry *c = nullptr;
  for (auto *x : cache)
    if (same(x)) { c = x; break; }
  if (!c) {
    c = new Entry();
    c->e = E;
    for (int i = 0; i < 2; i++)
      if (E.lut[i]) memcpy(c->lut[i], E.lut[i], 256);
    c->relu = relu, c->clipHi = gEvtaClipHi, c->id = idEVTA;
    c->ok = lowerEpilogueUncached(E, relu, idEVTA, &c->p);
    cache.push_back(c);
  }
  *p = c->p;
  if (p->add)
    for (int i = 0; i < E.n; i++)
      if (E.s[i].op == VTA_EPI_ADD) p->buf = E.t[E.s[i].a];
  return c->ok;
}

//#### JO added (2026-11-29, MAC scaling study, docs/evta_gemm_scaling.md): EVTA_ACC_KMOD=M (default 0 = off), EVTA_ACC_KRES=R
//#### (default M / 2): in conv_kernel the output tiles of consecutive kernels lie KS entries apart in acc / out, KS the least
//#### KS >= T (tile_h x tile_w) with KS % M == R (was KS = T). A GEMM that writes C output channel blocks x P pixels per step
//#### (dst + j KS + i, banks dst mod P C) needs M = P C, R = P: M = 2 (C 2, P 1): KS odd; M = 4, R = 2 (C 2, P 2). The entries
//#### between the tiles are not stored (one STORE per kernel instead of the burst), the ALU passes run over them.
//#### JO added (2026-12-02): "_p2c2" in /tmp/evta_bitstream (EVTA_P2C2=0|1 overrides), as VTAHasPixelPair in uop_kernel.h
//#### (that header needs the runtime's logging macros)
//#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): 32 x 16 GEMM: "_k2" in /tmp/evta_bitstream (EVTA_K2=0|1 overrides; the
//#### simulator: EVTA_K2=1)
static bool evtaK2() {
#if (NESTC_USE_VTASIM)
  static const bool on = getenv("EVTA_K2") && atoi(getenv("EVTA_K2")) > 0;
#else
  static const bool on = [] {
    const char *e = getenv("EVTA_K2");
    if (e && *e) return atoi(e) > 0;
    char name[256] = {0};
    FILE *f = fopen("/tmp/evta_bitstream", "r");
    bool r = f && fgets(name, sizeof(name), f) && strstr(name, "_k2") && strncmp(name, "FAILED", 6);
    if (f) fclose(f);
    return r;
  }();
#endif
  return on;
}
//#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9): 32 x 32 GEMM: "_o2" in /tmp/evta_bitstream (EVTA_O2=0|1 overrides; the
//#### simulator: EVTA_O2=1)
static bool evtaO2() {
#if (NESTC_USE_VTASIM)
  static const bool on = getenv("EVTA_O2") && atoi(getenv("EVTA_O2")) > 0;
#else
  static const bool on = [] {
    const char *e = getenv("EVTA_O2");
    if (e && *e) return atoi(e) > 0;
    char name[256] = {0};
    FILE *f = fopen("/tmp/evta_bitstream", "r");
    bool r = f && fgets(name, sizeof(name), f) && strstr(name, "_o2") && strncmp(name, "FAILED", 6);
    if (f) fclose(f);
    return r;
  }();
#endif
  return on;
}
//#### JO added (2026-12-09, docs/evta_gemm_32x32.md §6): two depthwise channel blocks per step (gemm_sa DW2: Makefile DW2=1, "_dw2" in
//#### the bitstream name; with EVTA_O2 in the simulator). EVTA_DW2=0|1 overrides (1 on a bitstream without it gives wrong results).
static bool evtaDw2() {
  static const bool on = [] {
    const char *e = getenv("EVTA_DW2");
    if (e && *e) return atoi(e) > 0;
#if (NESTC_USE_VTASIM)
    return true;
#else
    char name[256] = {0};
    FILE *f = fopen("/tmp/evta_bitstream", "r");
    bool r = f && fgets(name, sizeof(name), f) && strstr(name, "_dw2") && strncmp(name, "FAILED", 6);
    if (f) fclose(f);
    return r;
#endif
  }();
  return on;
}
//#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.10): weights in -127..127 for the packed 32 x 32 GEMM ("_o2pk"; EVTA_WCLIP=0|1
//#### overrides, as the runtime's wgt LOAD clip in cmd_queue.h). wclipBuf: for weights written at run time (the attention matmuls),
//#### which replays LOAD without the runtime seeing them
static bool evtaWClip() {
  static const bool on = [] {
    const char *e = getenv("EVTA_WCLIP");
    if (e && *e) return atoi(e) > 0;
#if (NESTC_USE_VTASIM)
    return false;
#else
    char name[256] = {0};
    FILE *f = fopen("/tmp/evta_bitstream", "r");
    //#### JO changed (2026-12-08): not on "_o2pkh" (the load clips the weights in hardware)
    bool r = f && fgets(name, sizeof(name), f) && strstr(name, "_o2pk") && !strstr(name, "_o2pkh") && strncmp(name, "FAILED", 6);
    if (f) fclose(f);
    return r;
#endif
  }();
  return on;
}
//#### JO changed (2026-12-08): 8 bytes at a time (DeiT's run-time weights took about 3.4 ms per image byte by byte)
static bool clip8(int8_t *p, size_t n) {
  bool ch = false;
  size_t i = 0;
  if (((uintptr_t)p & 7) == 0)
    for (; i + 8 <= n; i += 8) {
      const uint64_t x = *(const uint64_t *)(p + i) ^ 0x8080808080808080ull;   // a byte -128 becomes 0
      if (!((x - 0x0101010101010101ull) & ~x & 0x8080808080808080ull)) continue;
      for (int k = 0; k < 8; k++)
        if (p[i + k] == -128) { p[i + k] = -127; ch = true; }
    }
  for (; i < n; i++)
    if (p[i] == -128) { p[i] = -127; ch = true; }
  return ch;
}
static void wclipBuf(void *buf, size_t n) {
  if (!evtaWClip()) return;
  clip8((int8_t *)VTABufferGetVirtAddr(buf), n);
}
extern "C" void VTAMarkWgtClipped(const void *buf);
static size_t constBufferSize(const void *buf);
//#### JO added (2026-12-08, docs/evta_gemm_2clk.md §10.10): a conv's weight buffer, when it is a bundle constant (VTAConstBufferAlloc),
//#### is clipped whole the first time a conv uses it (one pass, 8 bytes at a time) and marked, so its LOADs skip the per-region scan
static void wclipConst(void *buf) {
  if (!buf || !evtaWClip()) return;
  static std::mutex m;
  static std::set<void *> done;
  {
    std::lock_guard<std::mutex> lock(m);
    if (!done.insert(buf).second) return;
  }
  const size_t n = constBufferSize(buf);
  if (!n) return;   // not a constant: the LOAD clips its region
  if (clip8((int8_t *)VTABufferGetVirtAddr(buf), n)) VTABufferFlush(buf, 0, n);
  VTAMarkWgtClipped(buf);
}
static bool evtaP2c2() {
#if (NESTC_USE_VTASIM)
  static const bool on = getenv("EVTA_P2C2") && atoi(getenv("EVTA_P2C2")) > 0;
#else
  static const bool on = [] {
    const char *e = getenv("EVTA_P2C2");
    if (e && *e) return atoi(e) > 0;
    char name[256] = {0};
    FILE *f = fopen("/tmp/evta_bitstream", "r");
    bool r = f && fgets(name, sizeof(name), f) && strstr(name, "_p2c2") && strncmp(name, "FAILED", 6);
    if (f) fclose(f);
    return r;
  }();
#endif
  return on;
}
//#### JO changed (2026-12-02, docs/evta_fusion_gemm_design.md §10): default M = 4 (R = 2) on a GEMM=p2c2 bitstream
//#### (VTAHasPixelPair, "_p2c2"): the compute module then sends two output channel blocks per step
static uint32_t evtaAccKStride(uint32_t T) {
  static const uint32_t M = getenv("EVTA_ACC_KMOD") ? (uint32_t)atoi(getenv("EVTA_ACC_KMOD")) : (evtaP2c2() ? 4 : 0);
  static const uint32_t R = getenv("EVTA_ACC_KRES") ? (uint32_t)atoi(getenv("EVTA_ACC_KRES")) : M / 2;
  if (M < 2) return T;
  uint32_t k = T;
  while (k % M != R % M) k++;
  return k;
}
//#### JO added (2026-12-02, docs/evta_fusion_gemm_design.md §10): the bias reset on a GEMM=p2c2 bitstream (gemm_sa_mx): its
//#### 4 acc banks (entry % 4) each read the bias from their own bank, so the bias of every output channel block is LOADed
//#### 4 times in a row (block k at bias + 4 k .. 4 k + 3, bias % 4 == 0; reset uop loop src factor 4). biasRep4 makes that
//#### DRAM copy (block k's 16 int32 4 times) of a bias buffer once and keeps it; it is rewritten when the source's contents
//#### change (pooled buffers come back with other contents). The conv entries pass the copy on (replays relocate it).
static bool evtaBiasRep4() { return evtaBiasReset() && evtaP2c2(); }
static void *biasRep4(void *bias, uint32_t KN) {
  if (!bias || !evtaBiasRep4()) return bias;
  struct Rep {
    void *buf = nullptr;
    std::vector<int32_t> src;
  };
  static std::mutex m;
  static std::map<void *, Rep> reps;
  const int32_t *s = (const int32_t *)VTABufferGetVirtAddr(bias);
  std::lock_guard<std::mutex> lock(m);
  Rep &r = reps[bias];
  if (r.buf && r.src.size() == KN && !memcmp(r.src.data(), s, KN * 4)) return r.buf;
  if (r.buf && r.src.size() != KN) { VTABufferFree(r.buf); r.buf = nullptr; }
  if (!r.buf) r.buf = VTABufferAlloc(KN * 16);
  r.src.assign(s, s + KN);
  int32_t *d = (int32_t *)VTABufferGetVirtAddr(r.buf);
  for (uint32_t k = 0; k < KN / 16; k++)
    for (int c = 0; c < 4; c++) memcpy(d + (k * 4 + c) * 16, s + k * 16, 64);
  VTABufferFlush(r.buf, 0, KN * 16);
  return r.buf;
}
//#### JO added (2026-12-15, EVTA_TAP_SKIP, docs/resnet50_optimization.md §5.29): per input channel block of the conv being
//#### recorded, the kernel rows whose weights are 0 for every kernel (bit ky). The packed conv0 (constant weights) has such
//#### rows: the taps past the 7 x 7 filter, and with 4 image rows per packed row (-vta-conv0-rows) the middle tap. Their GEMM
//#### steps add 0, so conv_kernel leaves them out (a pair: rows that are 0 in both blocks). Set by convolution_wo_tr_impl for
//#### the streamed conv only (its weights are the bundle's constants; a matmul's weights change between calls). EVTA_TAP_SKIP=0 off
static thread_local std::vector<uint32_t> gConvTapSkip;
static void convTapSkipScan(void *filterBuf, int KN, int C, int KH, int KW) {
  static const bool on = !getenv("EVTA_TAP_SKIP") || atoi(getenv("EVTA_TAP_SKIP")) != 0;
  gConvTapSkip.clear();
  if (!on || KH < 2 || KH > 32)
    return;
  const int KB = KN / 16, CB = C / 16;
  const int8_t *w = (const int8_t *)VTABufferGetVirtAddr(filterBuf);
  const size_t tap = (size_t)KW * 256;
  gConvTapSkip.assign(CB, 0);
  for (int c = 0; c < CB; c++)
    for (int ky = 0; ky < KH; ky++) {
      bool zero = true;
      for (int k = 0; zero && k < KB; k++) {
        const int8_t *q = w + (((size_t)k * CB + c) * KH + ky) * tap;
        for (size_t i = 0; zero && i < tap; i++)
          zero = q[i] == 0;
      }
      if (zero)
        gConvTapSkip[c] |= 1u << ky;
    }
}
void conv_kernel(uint32_t sizeOutTileH,
                 uint32_t sizeOutTileW,
                 uint32_t pad_size,
                 uint32_t stride_size,
                 uint32_t x_pad_before,
                 uint32_t x_pad_after,
                 uint32_t y_pad_before,
                 uint32_t y_pad_after,
                 uint32_t outputWOffset,
                 uint32_t outputHOffset,
                 uint32_t sizeInTileH,
                 uint32_t sizeInTileW,
                 uint32_t numInputChannel,
                 uint32_t inputHStride,
                 uint32_t inputWStride,
                 void *vta_input_buf,
                 uint32_t KN,
                 uint32_t KH,
                 uint32_t KW,
                 void *vta_filter_buf,
                 uint32_t out_h,
                 uint32_t out_w,
                 void *vta_output_buf,
                 bool relu,
                 uint8_t shift,
                 bool bias,
                 void *vta_bias_buf,
                 VTACommandHandle& vtaCmdH,
                 uint32_t idEVTA = 0,
                 uint32_t nVirtualThread = 1,
                 const ConvEpi *res = nullptr,       //#### JO added (2026-10-31): res; 2026-11-14: the epilogue (ConvEpi)
                 const ConvPool *pool = nullptr,     //#### JO added (2026-11-02): pool
                 const ConvDw *dw = nullptr) {       //#### JO added (2026-11-08): depthwise

  wclipConst(vta_filter_buf);   //#### JO added (2026-12-08)
  uint32_t resizedOutTileH = (sizeInTileH-KH) / stride_size + 1;
  uint32_t resizedOutTileW = (sizeInTileW-KW) / stride_size + 1;
  //#### JO added (2026-12-13, docs/resnet50_optimization.md §5.22, evtaStorePool): sPool: the fused pool in the STORE (the tile
  //#### with its halo <= 255 x 255 entries, <= 64 pooled columns: store_dma.v's line buffer), the conv requantized by its GEMMs
  const bool sPool = pool && evtaStorePool() && evtaRequant() && pool->ptw <= 64 && resizedOutTileW <= 255 &&
                     resizedOutTileH <= 255 && resizedOutTileH >= evtaMinTile(MIN_H_SIZE) &&
                     resizedOutTileW >= evtaMinTile(MIN_W_SIZE);
  uint32_t resizedInTileH =  (resizedOutTileH - 1) * stride_size + KH;
  uint32_t resizedInTileW =  (resizedOutTileW - 1) * stride_size + KW;


  uint32_t ACC_MEM_ENTRY = 2048;
  uint32_t INP_MEM_ENTRY = 2048;
  //uint32_t WGT_MEM_ENTRY = 1024;
  //#### JO changed (2026-12-17): EVTA_WGT_CAP (see evtaWgtCap); RES_CHK = the identity entry of a buffer of that size
  uint32_t WGT_MEM_ENTRY = evtaWgtCap();
  const uint32_t RES_CHK = WGT_MEM_ENTRY - 1;

  //#### JO changed (2026-11-05): a thread's half of acc holds the tile padded to the minimum (padT) x nFilterinLoop entries
  //#### and the nFilterinLoop bias entries after them (not with the bias reset: the reset of thread 1 rewrites those rows) (was: the tile before the padding, no
  //#### bias entries; the bias LOAD of thread 0 overwrote the first rows of thread 1 when T x nFilterinLoop filled the half,
  //#### VGG16 conv0 nVirtualThread 2 / 16 x 32 on the HLS GEMM)
  //#### JO changed (2026-11-29): padT = the kernel stride of the padded tile (evtaAccKStride; the padded tile when off)
  const uint32_t padT = evtaAccKStride(max(resizedOutTileH, evtaMinTile(MIN_H_SIZE)) * max(resizedOutTileW, evtaMinTile(MIN_W_SIZE)));
  //#### JO changed (2026-11-06): with the bias reset too when the last thread's bias entries (its base + T x nFilterinLoop)
  //#### would lie past the physical acc: the multi-EVTA buffers have 2048 acc entries (the single ones 4096), VGG16 conv0
  //#### (nVirtualThread 2, 16 x 32, nFilterinLoop 2) on the multi4 systolic bitstream was wrong
  //#### JO added (2026-11-15): the multiplied add's residual (acc Y) needs another tile of entries per block: in the acc
  //#### entries above ACC_MEM_ENTRY when the bitstream has them (single EVTA: 4096; the tile keeps its nFilterinLoop), else
  //#### beside the tile (multi-EVTA, 2048: half the blocks per tile; DeiT out-proj / fc2 6 -> 3 was slower than elemadd_evta)
  const bool yHigh = ACC_BUFF_DEPTH >= 2 * ACC_MEM_ENTRY;
  const uint32_t yT = res && res->madd && !yHigh ? padT : 0;
  //#### JO changed (2026-11-17): + the pooled area of a fused max pool (after the bias entries; it was not counted)
  const uint32_t poolP = pool && !sPool ? pool->pth * pool->ptw : 0;   //#### JO: sPool (2026-12-13): no pooled area in acc
  //#### JO changed (2026-12-02): biasRep4: 4 bias entries per block in the thread's part, + up to 3 to align them to 4
  const bool rep4 = bias && evtaBiasRep4();
  //#### JO added (2026-12-12, EVTA_ST_PP, docs/resnet50_optimization.md §5.16): STORE ping-pong. The compute of the next group waited
  //#### for this group's STOREs (its resets / GEMMs write the acc / out entries the STOREs read). ppWant: each thread's acc part
  //#### is halved and the groups of a run alternate between the halves (accPart), so a group's compute waits only for the STOREs
  //#### of the group two back (the s2g pops are taken at a group's start for the stores of the same half, gAhead.st). When the
  //#### half part holds fewer kernels per group (nF), the groups double and the input tile is LOADed twice as often: then only
  //#### where the input is small against the output (KN >= 4 C: Resnet50 conv3); where nF stays (ppFree) it costs nothing.
  //#### Board (Resnet50Tv, docs/resnet50_optimization.md §5.16): conv3 / layer1-2 conv1 / downsample faster, layer3-4 conv1 and
  //#### the layer3 downsample (nF halved, 1024 / 512 input channels) and the 3 x 3 convs slower. EVTA_ST_PP=0 off, 1 (default)
  //#### 1 x 1 convs (free or KN >= 4 C), 2 every plain conv (the same rule), 3 every plain conv always. Not with depthwise, a
  //#### fused pool, an epilogue add / table (the residual in inp, the LUT in acc 0..15) or without EVTA_LOAD_AHEAD
  static const int stPpEnv = getenv("EVTA_ST_PP") ? atoi(getenv("EVTA_ST_PP")) : 1;
  //#### JO changed (2026-12-13): also a pool in the STORE (sPool: the STOREs read out only, as a plain conv's)
  const bool ppOk = stPpEnv > 0 && gAhead.on && !dw && (!pool || sPool) && !(res && (res->add || res->madd || res->T));
  //#### JO added (2026-12-12, docs/resnet50_optimization.md §5.17): opgOn: two out pages ("_opg"): the groups alternate between the
  //#### out pages instead of the acc halves (the STOREs read out only), so the acc part and nF stay whole and every plain conv
  //#### takes it. Only where no ALU instruction writes out in the group (the ALU writes page 0): the requantize in the GEMMs (rq),
  //#### the bias by the bias reset, no epilogue (res). EVTA_OUT_PAGE=0: the acc halves as before
  const bool opgOn = ppOk && evtaOutPage() && evtaRequant() && !res && (!bias || evtaBiasReset());
  //const bool ppWant = ppOk && (stPpEnv >= 2 || (KH == 1 && KW == 1));
  const bool ppWant = !opgOn && ppOk && (stPpEnv >= 2 || (KH == 1 && KW == 1));
  const bool ppRule = stPpEnv >= 3 || (KH == 1 && KW == 1 && KN >= 4 * numInputChannel);   // even with nF halved
  uint32_t ppDiv = ppWant ? 2 : 1;
  auto accPart = [&]() { return ACC_MEM_ENTRY / nVirtualThread / ppDiv; };
  auto pickNF = [&](uint32_t rows) {
    uint32_t n = min(KN / nVirtualThread / 16, (accPart() - (rep4 ? 3 : 0)) / (padT + yT + rows + poolP));
    for (; n > 0; n--)
      if ((KN / 16) % (n * nVirtualThread) == 0) break;
    return n;
  };
  //#### JO changed (2026-12-12, EVTA_ST_PP): as a function of ppDiv (baseNF); + the upper ping-pong part in the bias check
  auto baseNF = [&]() {
  uint32_t biasRows = bias && !evtaBiasReset() ? 1 : rep4 ? 4 : 0;
  uint32_t nFilterinLoop = pickNF(biasRows);
  if (bias && !biasRows &&
      (nVirtualThread - 1) * (ACC_MEM_ENTRY / nVirtualThread) + (ppDiv - 1) * accPart() + (padT + yT) * nFilterinLoop +
              nFilterinLoop > ACC_BUFF_DEPTH)
    nFilterinLoop = pickNF(biasRows = 1);
  return nFilterinLoop;
  };
  uint32_t nFilterinLoop = baseNF();
  if (!nFilterinLoop && ppDiv == 2) ppDiv = 1, nFilterinLoop = baseNF();   //#### JO: EVTA_ST_PP: the tile needs the whole part
  //#### JO added (2026-11-08, depthwise): per thread nF blocks: acc nF x (tile + bias + shift entry), inp nF input tiles,
  //#### wgt nF x KH x KW entries (dw_convolution_evta checked that one block fits)
  const uint32_t cBlocks = dw ? 1 : numInputChannel / 16;
  bool dw2 = false;   //#### JO added (2026-12-09): depthwise blocks in pairs (O2)
  const uint32_t vt0 = nVirtualThread;
  if (dw) {
    const uint32_t minH0 = evtaMinTile(MIN_H_SIZE), minW0 = evtaMinTile(MIN_W_SIZE);
    const uint32_t inTile0 = ((max(resizedOutTileH, minH0) - 1) * stride_size + KH) *
                             ((max(resizedOutTileW, minW0) - 1) * stride_size + KW);
    uint32_t n = min(KN / nVirtualThread / 16, ACC_MEM_ENTRY / nVirtualThread / (padT + 2));
    n = min(n, INP_MEM_ENTRY / nVirtualThread / inTile0);
    n = min(n, WGT_MEM_ENTRY / nVirtualThread / (dw->winW ? KH : KH * KW));   //#### JO: window mode KH (2026-11-24)
    for (; n > 0; n--)
      if ((KN / 16) % (n * nVirtualThread) == 0) break;
    nFilterinLoop = n;
    //#### JO added (2026-12-09, 32-channel depthwise, docs/evta_gemm_32x32.md §6): window mode on an "_o2" bitstream: blocks in
    //#### pairs (f, f + nP), the second in the upper inp / acc half, so a half holds nP = nF / 2 blocks: an even n up to twice the
    //#### one-half capacity (acc tile + bias + shift entry, inp tile; the KH window weights of all n in the thread's wgt part).
    //#### Only on a "_dw2" bitstream (evtaDw2; EVTA_DW2=0: one block per step as before).
    //#### JO changed (2026-12-09): also an odd n (the last block alone, as O2's odd kernel) and one virtual thread when that
    //#### needs fewer GEMM passes (MobileNetV2Tf's largest depthwise layers: 32 channels on 2 threads is one block per thread,
    //#### 96 = 6 blocks and 144 = 9 blocks have no even n that divides them: they were not paired). Passes = blocks / n x
    //#### ceil(n / 2) (one block per step: blocks); the fewest, then the larger n. One thread only when the schedule's threads
    //#### give no pair: on the board (d1 bitstream) 112 x 112 x 32 2 threads -> 1, n 2: 392 -> 359 us, but 96 channels 2 threads
    //#### n 3: 379 us, 1 thread n 6: 468 us (the LOADs no longer overlap the GEMMs). EVTA_DW2_VT1=0: never one thread.
    if (evtaDw2() && dw->winW && evtaO2() && !rep4 && !(res && res->madd) && ACC_BUFF_DEPTH >= 2 * ACC_MEM_ENTRY) {
      static const bool vt1Env = !getenv("EVTA_DW2_VT1") || atoi(getenv("EVTA_DW2_VT1")) != 0;
      uint32_t bestCost = KN / 16, bestM = 0, bestVt = nVirtualThread;
      for (uint32_t i = 0; i < 2; i++) {
        const uint32_t vt = i ? 1u : nVirtualThread;
        if (i && (nVirtualThread == 1 || !vt1Env || bestM)) continue;
        uint32_t mMax = min(KN / vt / 16, 2 * (ACC_MEM_ENTRY / vt / (padT + 2)));
        mMax = min(mMax, 2 * (INP_MEM_ENTRY / vt / inTile0));
        mMax = min(mMax, WGT_MEM_ENTRY / vt / KH);
        for (uint32_t m = mMax; m >= 2; m--) {
          if ((KN / 16) % (m * vt)) continue;
          const uint32_t cost = (KN / 16) / m * ((m + 1) / 2);
          if (cost < bestCost) bestCost = cost, bestM = m, bestVt = vt;
        }
      }
      if (bestM) nFilterinLoop = bestM, nVirtualThread = bestVt, dw2 = true;
    }
    static const bool dw2Log = getenv("EVTA_DW2_LOG") && atoi(getenv("EVTA_DW2_LOG")) > 0;   //#### JO added (2026-12-09)
    if (dw2Log && outputHOffset == 0 && outputWOffset == 0)
      printf("EVTA_DW2 KN %u tile %ux%u padT %u inTile %u winW %d o2 %d rep4 %d madd %d: vt %u -> %u nF %u dw2 %d\n", KN,
             resizedOutTileH, resizedOutTileW, padT, inTile0, dw->winW != nullptr, (int)evtaO2(), (int)rep4,
             (int)(res && res->madd), vt0, nVirtualThread, nFilterinLoop, (int)dw2);
  }
  //#### JO added (2026-11-26, docs/mobilenetv2_multi4_sw.md 7): a 1x1 conv whose thread weights (nFilterinLoop x cBlocks
  //#### entries) do not fit the thread's wgt part takes fewer filter blocks per group so that they do (wgtAll below: one
  //#### LOAD per thread and group instead of nFilterinLoop rows of 256 bytes per input block). MobileNetV2 7x7 960 -> 320:
  //#### 10 x 60 = 600 > 512 entries, 5 blocks in 2 groups (the input, 49 entries per block, is LOADed twice).
  //#### EVTA_WGT_FIT=0: as before.
  static const bool wgtFitEnv = !getenv("EVTA_WGT_FIT") || atoi(getenv("EVTA_WGT_FIT")) != 0;
  static const bool poolPairEnv = !getenv("EVTA_POOL_PAIR") || atoi(getenv("EVTA_POOL_PAIR")) != 0;
  const bool o2ok = dw2 || (evtaO2() && !dw && (!pool || poolPairEnv) && !(res && res->madd) && !rep4 && ACC_BUFF_DEPTH >= 2 * ACC_MEM_ENTRY);
  static const bool o2EvenEnv = !getenv("EVTA_O2_EVEN") || atoi(getenv("EVTA_O2_EVEN")) != 0;
  static const bool o2Nf2Env = !getenv("EVTA_O2_NF2") || atoi(getenv("EVTA_O2_NF2")) != 0;
  //#### JO changed (2026-12-12, EVTA_ST_PP): the weight fit and the O2 kernel count as a function of ppDiv (adjNF)
  auto adjNF = [&](uint32_t nFilterinLoop) {
  if (wgtFitEnv && evtaConvBurst() && !dw && !pool && KH == 1 && KW == 1 && cBlocks > 1 &&
      nFilterinLoop * cBlocks > WGT_MEM_ENTRY / nVirtualThread) {
    uint32_t n = min(nFilterinLoop, WGT_MEM_ENTRY / nVirtualThread / cBlocks);
    for (; n > 0; n--)
      if ((KN / 16) % (n * nVirtualThread) == 0) break;
    if (n > 0)
      nFilterinLoop = n;
  }
  //#### JO added (2026-12-07, 32 x 32 GEMM, docs/evta_gemm_2clk.md §10.9): on an "_o2" bitstream the kernels of a thread go in pairs:
  //#### kernel f's tile at slot f % nP (KS entries each) of the thread's part, in the lower acc half for f < nP, at the same offset
  //#### + ACC_MEM_ENTRY (the upper half, VTA_ACC_HALF) for f >= nP (2026-12-08; was slot f / 2, half f % 2); the same for its
  //#### weights (+ WGT_MEM_ENTRY = VTA_WGT_HALF) and bias entries (after the nP slots of each half); the residual in inp at f x KS. The GEMMs run
  //#### over the nF / 2 pairs with output-pair steps (gemm_ctx.o2_), an odd last kernel alone; the ALU passes run per half,
  //#### the STOREs per kernel (or one per half). Not for depthwise, a fused pool or the multiplied add (not changed yet).
  //#### JO changed (2026-12-08, docs/evta_gemm_2clk.md §10.10): the pairs are (f, f + nP), not (2i, 2i + 1): kernel f of the thread
  //#### goes to acc half f / nP, slot f % nP, so each half's kernels are consecutive in DRAM and its bias, weights and STOREs are one
  //#### LOAD / STORE of contiguous rows (with 2i / 2i + 1 they were rows of one entry at DRAM stride 2: MobileNetV2 1 x 1 convs
  //#### were slower with O2). The residual tiles in inp are then f x KS as without O2.
  //#### JO added (2026-12-08): an even nFilterinLoop with O2 (nF + 1, else nF - 1, when it still divides the kernel blocks): an odd
  //#### one leaves a kernel without a pair, a second GEMM with its own fill per group. A half takes nP <= nF slots, so nF + 1 fits.
  //#### JO changed (2026-12-09): or the depthwise pairs (dw2: nFilterinLoop already even; the nF x 2 / even steps below skip it)
  //const bool o2ok = evtaO2() && !dw && !pool && !(res && res->madd) && !rep4 && ACC_BUFF_DEPTH >= 2 * ACC_MEM_ENTRY;
  //#### JO changed (2026-12-11): also with a fused max pool (EVTA_POOL_PAIR=0: not): each half's pooled area after its bias entries,
  //#### the pool passes per half (or both in one instruction, PoolMax2Context hs_); Resnet conv0 + pool ran on a quarter of the
  //#### 32 x 32 GEMM (Resnet50Tv conv0 2.27 of 17.21 ms, GEMM steps 1.33 ms)
  //#### JO changed (2026-12-08): nF + 1 only when a residual add's tiles (nF x the padded tile, in inp from the thread's base or
  //#### above INP_MEM_ENTRY) still fit the thread's inp part (Resnet18 layer1, 28 x 28 tiles, 2 threads: 2 x 784 > 1024 wrote
  //#### past inp entry 4095: wrong on the board, heap corruption in the simulator)
  //#### JO added (2026-12-08, docs/evta_gemm_32x32.md §5): with O2 each acc / wgt half holds a thread's nP kernels, so up to twice the
  //#### kernels per group fit (fewer groups: the input tiles are LOADed fewer times). The largest n <= 2 x the one-half capacity
  //#### (tile + yT + a bias entry + pooled area per slot) that divides the kernel blocks, keeps a 1 x 1 conv's weights of a half
  //#### in the thread's wgt part and a residual add's n tiles in its inp part. EVTA_O2_NF2=0: as before.
  if (o2ok && o2Nf2Env && !dw) {
    const uint32_t cap = (accPart() - (rep4 ? 3 : 0)) / (padT + yT + 1 + poolP);   //#### JO: accPart (EVTA_ST_PP, 2026-12-12)
    const uint32_t nMax = min(KN / nVirtualThread / 16, 2 * cap);
    for (uint32_t n = nMax; n > nFilterinLoop; n--) {
      if ((KN / 16) % (n * nVirtualThread) != 0) continue;
      if (wgtFitEnv && evtaConvBurst() && KH == 1 && KW == 1 && cBlocks > 1 && (n + 1) / 2 * cBlocks > WGT_MEM_ENTRY / nVirtualThread)
        continue;
      if (res && res->add && n * padT > INP_MEM_ENTRY / nVirtualThread) continue;
      nFilterinLoop = n;
      break;
    }
  }
  const bool o2Up = !(res && res->add) || (nFilterinLoop + 1) * padT <= INP_MEM_ENTRY / nVirtualThread;
  if (o2ok && o2EvenEnv && nFilterinLoop % 2 && !dw) {
    if (o2Up && (KN / 16) % ((nFilterinLoop + 1) * nVirtualThread) == 0) nFilterinLoop++;
    else if (nFilterinLoop > 1 && (KN / 16) % ((nFilterinLoop - 1) * nVirtualThread) == 0) nFilterinLoop--;
  }
  return nFilterinLoop;
  };
  nFilterinLoop = adjNF(nFilterinLoop);
  //#### JO added (2026-12-12, EVTA_ST_PP): ping-pong only when the half part keeps nF (ppFree) or ppRule
  if (ppDiv == 2 && !ppRule) {
    ppDiv = 1;
    const uint32_t nFull = adjNF(baseNF());
    ppDiv = 2;
    if (nFull > nFilterinLoop) ppDiv = 1, nFilterinLoop = nFull;
  }
  const bool o2 = o2ok && nFilterinLoop >= 2;
  const uint32_t nP = o2 ? (nFilterinLoop + 1) / 2 : nFilterinLoop;   // kernel slots per half
  auto nInHalf = [&](uint32_t h) { return o2 ? (h ? nFilterinLoop / 2 : nP) : nFilterinLoop; };
  const uint32_t nWR = nP;   // weight rows (kernels) of a thread in one wgt half (= nFilterinLoop without O2)
  //#### JO added (2026-12-08, docs/evta_gemm_32x32.md §5): o2m: both halves hold nP kernels, so a tile's resets, ALU passes and
  //#### residual GEMM are one instruction for both (gHalf: each uop twice, + ACC_MEM_ENTRY); EVTA_O2_MERGE=0: one per half
  static const bool o2MergeEnv = !getenv("EVTA_O2_MERGE") || atoi(getenv("EVTA_O2_MERGE")) != 0;
  const bool o2m = o2 && o2MergeEnv && nInHalf(0) == nInHalf(1);
  //#### JO added (2026-12-09, docs/evta_gemm_32x32.md §7): o2m resets as one O2 step for both halves (EVTA_O2_RESET=0: a uop per half)
  static const bool o2rEnv = !getenv("EVTA_O2_RESET") || atoi(getenv("EVTA_O2_RESET")) != 0;
  const HalfSpec resetHalf = {2, ACC_MEM_ENTRY, 0, o2rEnv ? 1u : 0u};
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
  f7 = nFilterinLoop;
  f8 = KN / nFilterinLoop / nVirtualThread / 16;
#endif
    uint32_t outDummyH = 0;
    uint32_t inDummyH = 0;
    uint32_t outDummyW = 0;
    uint32_t inDummyW = 0;

  //#### JO added (2026-11-11, ALU extension): the output LUT (VTASetOutputLut) into the ALU table: T LOADed into acc 0..15
  //#### (overwritten by the tiles below) and one LUTSET of 16 steps
  //#### JO changed (2026-11-14): the table of the epilogue (ConvEpi T; VTASetOutputLut is one too)
  // const bool outLut = gOutLut && !res && !pool && !dw;
  //#### JO added (2026-12-05, EVTA_BIAS_KEEP): a call's first tile and the LUT LOAD (acc 0..15) forget the kept entries
  if ((outputHOffset == 0 && outputWOffset == 0) || (res && res->T)) accKeepClear(idEVTA);
  if (res && res->T) {
    VTALoadBuffer2D(vtaCmdH, (int32_t *)outLutBuffer(res->T), 0, 16, 1, 16 * 16, 0, 0, 0, 0, 0, 3);
    pushAlu(vtaCmdH, idEVTA, 0, 0, 16, VTA_ALUX_LUTSET, 1, 0);
  }
  //#### JO added (2026-11-14): the conv's own clip (relu / ReLU6, narrowed by the epilogue)
  const int lo0 = res ? res->lo0 : (relu ? 0 : -128), hi0 = res ? res->hi0 : (relu ? gEvtaClipHi : 127);
  const uint32_t nGroups = KN / nFilterinLoop / nVirtualThread / 16;
  //#### JO added (2026-11-16): EVTA_LOAD_AHEAD (see ConvAhead). canUp: the residual fits the inp entries above INP_MEM_ENTRY
  //#### and the identity entry RES_WGT_ENTRY stays clear of the last thread's weights (as resPre below)
  const uint32_t wgtThread = WGT_MEM_ENTRY / nVirtualThread, lastWgt = (nVirtualThread - 1) * wgtThread;
  const bool wgtAllFits = KH == 1 && KW == 1 && cBlocks > 1 && nWR * cBlocks <= wgtThread;   //#### JO: nWR (2026-12-08)
  const bool canUp = res && res->add && !dw && !pool && INP_BUFF_DEPTH >= 2 * INP_MEM_ENTRY &&
                     lastWgt + (wgtAllFits && evtaConvBurst() ? nWR * cBlocks : KH * KW * nWR) <=   //#### JO: nWR (2026-12-08)
                         RES_CHK;   //#### JO: was RES_WGT_ENTRY (2026-12-17, EVTA_WGT_CAP)
  const bool ahead = gAhead.on && !(res && res->add && !canUp);
  const bool resAhead = ahead && res && res->add;
  static const bool aheadLog = getenv("EVTA_AHEAD_LOG") && atoi(getenv("EVTA_AHEAD_LOG"));
  if (aheadLog)
    fprintf(stderr, "EVTA_AHEAD %s ahead %d res %d open %d last %d groups %u nF %u C %u nvt %u pp %u par %u\n",
            gAhead.on ? "on" : "off", ahead, resAhead, gAhead.open, gAhead.last, nGroups, nFilterinLoop, cBlocks,
            nVirtualThread, (ppDiv == 2 || opgOn) && ahead ? (opgOn ? 2u : 1u) : 0u, gAhead.par);   //#### JO: pp (2: out pages), par (EVTA_ST_PP, 2026-12-12)
  for (uint32_t filterIdx = 0; filterIdx < nGroups; filterIdx++) {
    const bool tokIn = !(ahead && gAhead.open);                      // the resets give the first LOADs their tokens
    const bool closeOut = !ahead || (gAhead.last && filterIdx + 1 == nGroups);   // end this group as before
    //#### JO added (2026-12-12, EVTA_ST_PP): pp: this group's acc part (par) is the upper half of each thread's part when par is 1;
    //#### accBase: thread t's base. The s2g pops of the stores that read the entries this group writes (and of all before
    //#### them: the tokens are counted in order) go with this group's first compute instruction (was: right after each STORE)
    //#### JO changed (2026-12-12, opgOn): pp with out pages: the group's GEMMs write out page par (VTASetOutPage) and its STOREs read
    //#### there (outOff); acc and the bias records stay whole (ppAcc 0). A pending STORE is no conflict only if it is of the same
    //#### mode and the other par
    //const bool pp = ppDiv == 2 && ahead;
    const bool pp = (ppDiv == 2 || opgOn) && ahead;
    //#### JO added (2026-12-15, EVTA_RUN_TAIL, docs/resnet50_optimization.md 5.27): the store tokens the run before left (out page
    //#### STOREs of its last groups; cmd_queue.h TailTake) go on as this run's pending ones: those of this group's out page are
    //#### popped below as within a run, so the next page goes on alternating (gAhead.par). tailInp: the rest is popped after
    //#### thread 0's reset (tailPop) and the first input LOAD, moved behind thread 0's weight LOADs, waits for that pop (the
    //#### STOREs write the DRAM it reads): thread 0's bias / weight LOADs and reset overlap the run before's last STOREs. Not
    //#### taken in this way (all popped here, as a run's end did): a group that is not an out page one, depthwise, tokens set
    //#### aside earlier in this same run
    //#### JO added (2026-12-16, docs/resnet50_optimization.md 5.31): tailPre: a group that cannot write another out page than the
    //#### STOREs read (no out pages, depthwise, the same page) still overlaps what does not touch out: the tokens are popped
    //#### before thread 0's first reset (tailPreAt below; thread 0's bias LOADs before it), a compute -> load token pushed
    //#### before those pops lets thread 0's weight LOAD go, and the first input LOAD (behind that weight LOAD, inpLate) takes
    //#### the reset's token. Not with an ALU epilogue's residual LOADs (their own tokens). EVTA_RUN_TAIL_PRE=0: popped here as before
    static const bool tailPreOn = !getenv("EVTA_RUN_TAIL_PRE") || atoi(getenv("EVTA_RUN_TAIL_PRE")) != 0;
    uint32_t tailPreN = 0;
    bool tailInp = false;
    if (gAhead.nSt == 0 && VTATailOn(vtaCmdH)) {
      uint64_t info = 0;
      int fromPrev = 0;
      const uint32_t tn = VTATailTake(vtaCmdH, &info, &fromPrev);
      if (tn) {
        gAhead.nSt = (uint32_t)(info & 3);
        for (uint32_t i = 0; i < gAhead.nSt; i++)
          gAhead.st[i] = {(uint32_t)(info >> (3 + 5 * i) & 15), (uint32_t)(info >> (7 + 5 * i) & 1), true, true};
        if (fromPrev) gAhead.par = (uint32_t)(info >> 2 & 1);
        tailInp = fromPrev && tokIn && pp && opgOn && !dw;
        //#### JO added (2026-12-16): a page group whose page the STOREs read gets nothing from tailInp: tailPre too
        if (tailInp) {
          bool other = false;
          for (uint32_t i = 0; i < gAhead.nSt; i++) other = other || gAhead.st[i].par != gAhead.par;
          if (!other && tailPreOn) tailInp = false;
        }
        if (!tailInp) {
          //for (uint32_t k = 0; k < tn; k++) VTADepPop(vtaCmdH, 3, 2);
          if (tailPreOn && fromPrev && tokIn && !(res && res->add)) tailPreN = tn;
          else for (uint32_t k = 0; k < tn; k++) VTADepPop(vtaCmdH, 3, 2);
          gAhead.nSt = 0;
        }
      }
    }
    const uint32_t par = pp ? gAhead.par : 0;
    const uint32_t ppAcc = ppDiv == 2 ? par : 0;
    const uint32_t outOff = pp && opgOn ? par * ACC_BUFF_DEPTH : 0;
    auto accBase = [&](uint32_t t) { return t * ACC_MEM_ENTRY / nVirtualThread + ppAcc * accPart(); };
    auto keepT = [&](uint32_t t) { return t + ppAcc * nVirtualThread; };   // EVTA_BIAS_KEEP record of the part
    {
      int lastHit = -1;
      for (uint32_t i = 0; i < gAhead.nSt; i++)
        //if (!pp || !gAhead.st[i].pp || gAhead.st[i].par == par) lastHit = (int)i;
        if (!pp || !gAhead.st[i].pp || gAhead.st[i].opg != opgOn || gAhead.st[i].par == par) lastHit = (int)i;
      for (int i = 0; i <= lastHit; i++)
        for (uint32_t k = 0; k < gAhead.st[i].n; k++) VTADepPop(vtaCmdH, 3, 2);
      const uint32_t nPop = (uint32_t)(lastHit + 1);
      for (uint32_t i = nPop; i < gAhead.nSt; i++) gAhead.st[i - nPop] = gAhead.st[i];
      gAhead.nSt -= nPop;
    }
    //#### JO added (2026-12-15, EVTA_RUN_TAIL): tailPop: after thread 0's reset the tokens left of the run before, then the
    //#### first input LOAD's token. Only thread 0's reset token is pushed before it, and only thread 0's first weight LOAD
    //#### pops before that input LOAD, so the input LOAD cannot take an earlier token
    //#### tailAll (EVTA_RUN_TAIL=2; slower on the board, Resnet50Tv 10.19 against 10.09 ms: thread 0's GEMMs then wait for the
    //#### other threads' weights): the pop after every thread's reset, and the input LOAD behind every thread's first
    //#### weight LOADs (nVirtualThread tokens before the pop, as many pops before the input LOAD; the threads' load -> compute
    //#### tokens all after the input LOAD): the other threads' weight LOADs and resets overlap the STOREs too. 1 (default): thread 0 only
    static const int tailMode = getenv("EVTA_RUN_TAIL") ? atoi(getenv("EVTA_RUN_TAIL")) : 1;
    if (gAhead.nSt == 0) tailInp = false;
    const bool tailAll = tailInp && tailMode >= 2;
    auto tailPop = [&] {
      for (uint32_t i = 0; i < gAhead.nSt; i++)
        for (uint32_t k = 0; k < gAhead.st[i].n; k++) VTADepPop(vtaCmdH, 3, 2);
      gAhead.nSt = 0;
      VTADepPush(vtaCmdH, 2, 1);
    };
    //#### JO added (2026-12-16, tailPre): before thread 0's first instruction that writes out (or its reset token when there is none)
    auto tailPreAt = [&](uint32_t t) {
      if (!tailPreN || t != 0) return;
      VTADepPush(vtaCmdH, 2, 1);
      for (uint32_t k = 0; k < tailPreN; k++) VTADepPop(vtaCmdH, 3, 2);
      tailPreN = 0;
    };
    const bool tailPre = tailPreN != 0;
    if (outOff) VTASetOutPage(vtaCmdH, 1);   //#### JO added (2026-12-12, opgOn): back to 0 before the STOREs

    //#### JO changed (2026-11-16, EVTA_LOAD_AHEAD): the inp half alternates across the groups of a run (was: channel 0
    //#### always in the upper half). The next group's first input LOAD waits only for thread 0's last GEMM; with an odd
    //#### number of input blocks that GEMM's half is the upper one, still read by the other threads' last GEMMs (DeiT
    //#### A x V, 198 -> 13 blocks: wrong on the board, not in the simulator)
    uint32_t inputSramPtr = tokIn ? 0 : gAhead.inpPtr;
    //#### JO changed (2026-11-05): evtaMinTile (was MIN_H_SIZE / MIN_W_SIZE)
    const uint32_t minH = evtaMinTile(MIN_H_SIZE), minW = evtaMinTile(MIN_W_SIZE);
    if (resizedOutTileH < minH) {
      outDummyH = minH - resizedOutTileH;
      resizedOutTileH = minH;
      resizedInTileH = (resizedOutTileH - 1) * stride_size + KH;
      inDummyH = resizedInTileH - sizeInTileH;
    }

    if (resizedOutTileW < minW) {
      outDummyW = minW - resizedOutTileW;
      resizedOutTileW = minW;
      resizedInTileW = (resizedOutTileW - 1) * stride_size + KW;
      inDummyW = resizedInTileW - sizeInTileW;
    }
    //#### JO added (2026-11-29, EVTA_ACC_KMOD): acc / out entries from one kernel's output tile to the next (T when off)
    const uint32_t KS = evtaAccKStride(resizedOutTileH * resizedOutTileW);
    //#### JO added (2026-12-02): the bias entries (from the thread's base, a multiple of 4) and the first entry after them
    //#### (shift entries, residual Y, pooled area); biasRep4: 4 per block, aligned to 4
    //#### JO changed (2026-12-07, O2): nP slots (= nFilterinLoop without O2)
    //const uint32_t biasAt = rep4 ? (KS * nFilterinLoop + 3) & ~3u : KS * nFilterinLoop;
    //const uint32_t afterBias = biasAt + (rep4 ? 4 : 1) * nFilterinLoop;
    const uint32_t biasAt = rep4 ? (KS * nFilterinLoop + 3) & ~3u : KS * nP;
    const uint32_t afterBias = biasAt + (rep4 ? 4 : 1) * nP;
    //#### JO added (2026-12-07, O2): kernel f's acc / out offset in the thread's part, its residual's inp offset
    //auto kOff = [&](uint32_t f) { return o2 ? (f / 2) * KS + (f & 1) * ACC_MEM_ENTRY : f * KS; };
    //auto rOff = [&](uint32_t f) { return o2 ? (f & 1) * KS * nP + (f / 2) * KS : f * KS; };
    //#### JO changed (2026-12-08): pairs (f, f + nP)
    auto kOff = [&](uint32_t f) { return o2 ? (f % nP) * KS + (f / nP) * ACC_MEM_ENTRY : f * KS; };
    auto rOff = [&](uint32_t f) { return f * KS; };
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
    if(b0==0){
      f9 = outDummyH;
      f11 = resizedOutTileH;
      f12 = resizedInTileH;
    }
    else{
      f10 = outDummyH;
      f13 = resizedOutTileH;
      f14 = resizedInTileH;
    }
#endif
    //#### JO added (2026-11-04): bias reset (evtaBiasReset): the bias LOAD of the bias / shift / relu part below comes here
    const bool biasReset = bias && evtaBiasReset();
    //#### JO added (2026-12-12, docs/resnet50_optimization.md §5.18): bfold: a 1 x 1 conv's first input block's GEMM (gemmop_1x1 with x
    //#### innermost: it_out = the kernel, every tile entry once) starts each step from the kernel's bias row (bias_add, bias_base =
    //#### the thread's bias rows + it_out, in the acc half written) instead of a bias reset pass before it. Not with biasRep4 (p2c2)
    const bool bfold = biasReset && evtaBiasFold() && KH == 1 && KW == 1 && !dw && !pool && !rep4 && Gemm1x1XInner();
    //#### JO added (2026-11-04, requantize, evtaRequant): rqConv: the GEMMs of this tile (and the bias ADD without the bias
    //#### reset) write the requantized int8 (out = clip(acc >> shift, relu ? 0 : -128, 127), what SHR / MAX / MIN did);
    //#### rqPool: the column MAX passes of the fused pool write it (pool on the raw acc: max and requantize commute, the
    //#### pooled area starts at 0 = relu); rqRes: the residual GEMM writes it (round + sumShr + clip after the residual add)
    const bool rqOn = evtaRequant();
    //#### JO changed (2026-11-14): rqConv unless the epilogue needs the conv's int8 in acc (accConv); lo0 / hi0
    //#### JO changed (2026-12-13): sPool: the GEMMs write the conv's int8 to out (the STORE pools it), no rqPool
    const bool rqConv = rqOn && !(res && res->accConv) && (!pool || sPool) && !dw, rqPool = rqOn && pool && relu && !sPool;
    //#### JO added (2026-12-11, "_grqa"): gRqa: the conv's requantize for its epilogue (accConv) by the GEMMs of the last input block
    //#### (rq round 3: clip(acc >> shift, lo0, hi0) also into acc) instead of the ALU pass after them; a 1 x 1 conv (its last GEMM
    //#### writes every acc entry once), the bias in acc from the start (bias reset) or none. An ALU instruction (ADD 0 on one entry)
    //#### then comes before the next acc access (the residual GEMM): the HLS compute waits for the GEMMs' done before it, so the
    //#### late acc writes have landed (sa_rmw GRQA). Resnet50's residual convs: one ALU pass over the tile less
    const bool gRqa = rqOn && evtaGemmRqAcc() && res && res->accConv && !pool && !dw && KH == 1 && KW == 1 &&
                      (!bias || evtaBiasReset());
    //#### JO added (2026-12-11, timing only, results wrong): EVTA_TIME_NO_RES_GEMM=1 leaves out the barrier and the residual GEMM
    //#### of a requantized residual add after gRqa (the time of a GEMM that adds the residual on its out write)
    static const int noResGemm = getenv("EVTA_TIME_NO_RES_GEMM") ? atoi(getenv("EVTA_TIME_NO_RES_GEMM")) : 0;   // 2: + no residual LOAD
    //#### JO changed (2026-11-06): the relu's upper clip (gEvtaClipHi)
    // if (rqConv) VTARequant(vtaCmdH, 1, 0, shift, relu ? 0 : -128, 127);
    if (rqConv) VTARequant(vtaCmdH, 1, 0, shift, lo0, hi0);
    // Push operations for resetting Acc memory
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
      // acc buffer reset
      uint32_t outputSramBaseAddr = accBase(threadIdx);   //#### JO: accBase (EVTA_ST_PP, 2026-12-12)
      if (biasReset) {
        //#### JO added (2026-12-12, timing only, results wrong): EVTA_TIME_NO_BRESET=1: a 1 x 1 conv's bias reset GEMM is left out
        //#### (the bias rows are still LOADed): the bound of the bias added by the first input block's GEMM instead of a reset pass
        static const bool noBReset = getenv("EVTA_TIME_NO_BRESET") && atoi(getenv("EVTA_TIME_NO_BRESET"));
        //#### JO changed (2026-12-12, docs/resnet50_optimization.md §5.18): bfold: no reset either, the first input block's GEMM starts
        //#### from the bias rows (VTASetBiasAdd below)
        const bool skipBR = (noBReset || bfold) && KH == 1 && KW == 1;
        uint32_t T = KS;   //#### JO: KS (2026-11-29)
        //#### JO changed (2026-12-02): biasRep4: the 4 copies of each block (biasAt, biasRep4)
        const uint32_t R = rep4 ? 4 : 1;
        uint32_t sram_offset = outputSramBaseAddr + biasAt;
        const uint32_t bOff = R * (filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop);
        //#### JO changed (2026-12-05, EVTA_BIAS_KEEP): not when the previous tile left the same rows there
        //#### JO changed (2026-12-07, O2): the even kernels' bias into the lower half, the odd ones' into the upper, a reset per half
        if (o2) {
          for (uint32_t h = 0; h < 2; h++) {
            //#### JO changed (2026-12-08): the half's kernels are consecutive (bOff + h nP, one row), kept across tiles (kind 2 = half 1)
            if (!accKeepHit(idEVTA, keepT(threadIdx), h ? 2 : 0, vta_bias_buf, bOff + h * nP, nInHalf(h), sram_offset + h * ACC_MEM_ENTRY))
              VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_bias_buf, bOff + h * nP, nInHalf(h), 1, 16 * nInHalf(h), 0, 0, 0, 0,
                              sram_offset + h * ACC_MEM_ENTRY, 3);
            if (!o2m && !skipBR) tailPreAt(threadIdx);   //#### JO added (2026-12-16)
            if (!o2m && !skipBR)
              pushBiasReset(vtaCmdH, idEVTA, outputSramBaseAddr + h * ACC_MEM_ENTRY, sram_offset + h * ACC_MEM_ENTRY, T,
                            nInHalf(h), 1);
          }
          if (o2m && !skipBR) {   //#### JO added (2026-12-08): one bias reset for both halves
            gHalf = resetHalf;   //#### JO: resetHalf (2026-12-09)
            tailPreAt(threadIdx);   //#### JO added (2026-12-16)
            pushBiasReset(vtaCmdH, idEVTA, outputSramBaseAddr, sram_offset, T, nP, 1);
            gHalf = HalfSpec();
          }
        } else {
        if (!accKeepHit(idEVTA, keepT(threadIdx), 0, vta_bias_buf, bOff, R * nFilterinLoop, sram_offset))
          VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_bias_buf, bOff,
                          R * nFilterinLoop, 1, 16 * R * nFilterinLoop, 0, 0, 0, 0, sram_offset, 3);
        if (!skipBR) tailPreAt(threadIdx);   //#### JO added (2026-12-16)
        if (!skipBR) pushBiasReset(vtaCmdH, idEVTA, outputSramBaseAddr, sram_offset, T, nFilterinLoop, R);
        }
        tailPreAt(threadIdx);   //#### JO added (2026-12-16): no reset (skipBR): the pops on a NOP that pushes the token below
        if (tokIn) VTADepPush(vtaCmdH, 2, 1);   //#### JO: tokIn (2026-11-16, EVTA_LOAD_AHEAD)
        if (tailInp && !tailAll && threadIdx == 0) tailPop();   //#### JO added (2026-12-15, EVTA_RUN_TAIL)
        continue;
      }
      //#### JO changed (2026-12-07, O2): a reset per half
      //#### JO changed (2026-12-08): o2m: one reset for both halves (gHalf)
      if (o2m) gHalf = resetHalf;   //#### JO: resetHalf (2026-12-09)
      tailPreAt(threadIdx);   //#### JO added (2026-12-16)
      for (uint32_t h = 0; h < (o2 && !o2m ? 2u : 1u); h++) {
      ResetAcc reset;
      reset.base_ = outputSramBaseAddr + h * ACC_MEM_ENTRY;
      reset.size_ = KS * nInHalf(h);

      void **uopHandle_reset;

      bool isFound = false;
      for(auto resetUOpHandle : vResetUopHandle[idEVTA]){
        if(resetUOpHandle->strReset==reset){
          uopHandle_reset = resetUOpHandle->uopHandle_reset;
          isFound = true;
          break;
        }
      }
      if(!isFound){
        auto newHandle = new ResetUopHandle();
        newHandle->strReset = reset;
        uopHandle_reset = newHandle->uopHandle_reset;
        vResetUopHandle[idEVTA].push_back(newHandle);
      }

      VTAPushGEMMOp(vtaCmdH, uopHandle_reset, &reset_acc, &reset, 0);
      }   //#### JO: h (2026-12-07)
      gHalf = HalfSpec();
      if (tokIn) VTADepPush(vtaCmdH, 2, 1);   //#### JO: tokIn (2026-11-16, EVTA_LOAD_AHEAD)
      if (tailInp && !tailAll && threadIdx == 0) tailPop();   //#### JO added (2026-12-15, EVTA_RUN_TAIL)
    }
    if (tailAll) tailPop();   //#### JO added (2026-12-15, EVTA_RUN_TAIL)
    //#### JO added (2026-11-16): resAhead: the first residual LOADs of the run take these (later: the epilogue's tokens)
    if (resAhead && tokIn)
      for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++)
        VTADepPush(vtaCmdH, 2, 1);

    uint32_t inputWOffset = (int)(outputWOffset * stride_size - pad_size) < 0
                            ? 0
                            : outputWOffset * stride_size - pad_size;
    uint32_t inputHOffset = (int)(outputHOffset * stride_size - pad_size) < 0
                            ? 0
                            : outputHOffset * stride_size - pad_size;

    //#### JO added (2026-11-10, EVTA_CONV_BURST): a 1x1 conv's weights of a thread all at once (see evtaConvBurst)
    //#### JO added (2026-11-15, docs/evta_isa_ext.md 8.19): resPre: the residual of the epilogue's ADD is LOADed into the inp
    //#### entries above INP_MEM_ENTRY (thread k at INP_MEM_ENTRY + k * INP_MEM_ENTRY / nVirtualThread) together with channel
    //#### 0's input of the tile (behind the same compute -> load token: the tile's reset, pushed after the previous tile's
    //#### epilogue), so it overlaps the tile's GEMMs (was: LOADed into the thread's input half after the GEMMs, compute
    //#### waiting for it); the identity weight once per call. Needs the inp entries (single EVTA 4096; multi-EVTA 2048: as
    //#### before) and the identity entry RES_WGT_ENTRY clear of the last thread's weights. EVTA_RES_PREFETCH=1 turns it on.
    //#### Default off (board 2026-11-15, _alux3, OMP 1): the same bytes but no gain: DeiT (fused MUL add) 47.91 -> 47.93,
    //#### MobileNetV2 17.25 -> 17.26, Resnet18 23.03 -> 23.22, Resnet50 68.86 -> 69.85 ms: the residual LOAD already overlapped
    //#### the other thread's work; the fused add costs compute steps (the conv requantize as 3 ALU passes in acc), not waits.
    static const int resPreEnv = getenv("EVTA_RES_PREFETCH") ? atoi(getenv("EVTA_RES_PREFETCH")) : 0;
    //#### JO changed (2026-11-16): canUp / wgtAllFits above the group loop; not with EVTA_LOAD_AHEAD (resAhead: the
    //#### residual in the same upper entries, LOADed after the first input behind the epilogue's token)
    const bool resPre = resPreEnv && canUp && !ahead;
    const bool resUp = resPre || resAhead;   // the residual above INP_MEM_ENTRY
    //#### JO changed (2026-11-15): also with a residual when resPre keeps the identity entry clear
    //const bool wgtAll = evtaConvBurst() && wgtAllFits && !dw && (!(res && res->add) || resUp) && !pool;
    //#### JO changed (2026-11-26): also with the residual LOADed after the GEMMs (not resUp: the multi-EVTA inp has no
    //#### upper entries) when the last thread's weights end below the identity entry RES_WGT_ENTRY (MobileNetV2 7x7
    //#### 960 -> 160 on multi4: 512 + 5 x 60 <= 1023; the residual goes into inp after the tile's GEMMs as before)
    const bool resLowOk = !(res && res->add) || resUp || (wgtFitEnv && lastWgt + nWR * cBlocks <= RES_CHK);   //#### JO: nWR (2026-12-08)
    //const bool wgtAll = evtaConvBurst() && wgtAllFits && !dw && resLowOk && !pool;
    bool wgtAll = evtaConvBurst() && wgtAllFits && !dw && resLowOk && !pool;   //#### JO: not const (wgtAlt, 2026-12-12)
    //#### JO added (2026-11-30, EVTA_WGT_CHUNK, docs/evta_runsim.md): a 1x1 conv that cannot take all its weights at once
    //#### (wgtAll) LOADs them wgtQ input blocks at a time: rows of wgtQ x 256 bytes at every wgtQ-th input block (was one
    //#### 256-byte row per kernel and input block). wgtQ: the largest divisor of cBlocks whose nFilterinLoop x wgtQ entries fit
    //#### the thread's wgt part and, with a residual add, keep the last thread clear of the identity entry RES_WGT_ENTRY.
    //#### Resnet50 conv5 with the add: nFilterinLoop x cBlocks = 8 x 64 = 512 entries filled thread 1 up to 1023, the
    //#### identity entry. EVTA_WGT_CHUNK=0: as before.
    static const bool wgtChunkEnv = !getenv("EVTA_WGT_CHUNK") || atoi(getenv("EVTA_WGT_CHUNK")) != 0;
    uint32_t wgtQ = 1;
    if (wgtChunkEnv && evtaConvBurst() && !wgtAll && KH == 1 && KW == 1 && cBlocks > 1 && !dw && !pool)
      for (uint32_t q = cBlocks; q > 1; q--)
        if (cBlocks % q == 0 && nWR * q <= wgtThread &&   //#### JO: nWR (2026-12-08)
            (!(res && res->add) || resUp || lastWgt + nWR * q <= RES_CHK)) {
          wgtQ = q;
          break;
        }
    //#### JO added (2026-12-12, EVTA_WGT_PP, docs/resnet50_optimization.md §5.19): wgtAlt: a 1 x 1 conv that would LOAD all its weights
    //#### with block 0 (wgtAll) and has more than one group LOADs them in chunks of WQ input blocks (WQ / 2 pair steps) into a ring of
    //#### 3 chunk slots of the thread's wgt part ([slot][kernel][WQ blocks], the wgtQ layout): chunk j + 1 with the first step of
    //#### chunk j, so the weights come in while the GEMMs run (with wgtAll every group's weights waited for the GEMMs of the group
    //#### before: LOAD and GEMM in series; Resnet50 layer4 1 x 1: run 210 us = weights 115 + GEMM 94). Chunk j + 1's slot held chunk
    //#### j - 2, whose GEMMs are two steps back or earlier (inp2's token). Tried first: two half-part chunks (a long LOAD held up the
    //#### input LOADs behind it in the load queue: 210 -> 207 us) and one pair a step (rows of 512 bytes: about 6 GB/s, 180 us).
    //#### wChain: the groups of this call follow each other without a break in the load queue: the inp2 extra token stays across
    //#### the group boundary (not taken back at the end, not pushed again at the next start: the next group's first LOADs wait for
    //#### the GEMMs two steps back, as inside a group; the inp halves already alternate across groups, gAhead.inpPtr), the chunk index
    //#### runs on across the groups and the last chunk of a group LOADs the next group's first. Needs ahead (else every group closes
    //#### its tokens). Pairs (k2), cBlocks a multiple of WQ. Not with one group (wgtKeep keeps wgtAll's weights for the next tile
    //#### call). EVTA_WGT_PP=0: as before; EVTA_WGT_PP_Q=<blocks per chunk> (default 2: one pair; board Resnet50Tv run sum, the pair
    //#### a step ahead 11.22 ms, chunks of 4 / 8 / 16 blocks 11.35 / 11.52 / 11.63: a longer LOAD holds up the input LOADs)
    static const bool wgtPPEnv = !getenv("EVTA_WGT_PP") || atoi(getenv("EVTA_WGT_PP")) != 0;
    static const uint32_t wgtPPQ = getenv("EVTA_WGT_PP_Q") ? (uint32_t)atoi(getenv("EVTA_WGT_PP_Q")) : 2u;
    const uint32_t WQ = wgtPPQ < 2 ? 2u : wgtPPQ & ~1u, WR = 3;
    bool wgtAlt = false;
    if (wgtPPEnv && wgtAll && evtaK2() && nGroups > 1 && !(res && res->add) && !dw && !pool && cBlocks % WQ == 0 &&
        cBlocks / WQ >= 2 && WR * WQ * nWR <= wgtThread && (!getenv("EVTA_INP2") || atoi(getenv("EVTA_INP2")) != 0)) {
      wgtAll = false; wgtQ = WQ; wgtAlt = true;
    }
    const bool wChainNext = wgtAlt && ahead && filterIdx + 1 < nGroups;
    const bool wChainPrev = wgtAlt && ahead && filterIdx > 0;
    //#### the slot of group f's block c's chunk in the thread's wgt part (wgtAlt)
    auto wSlotG = [&](uint32_t f, uint32_t c) { return ((f * (cBlocks / WQ) + c / WQ) % WR) * WQ * nWR; };
    auto wHalf = [&](uint32_t c) { return wgtAlt ? wSlotG(filterIdx, c) : 0u; };
    //#### JO added (2026-12-07, 32 x 16 GEMM, docs/evta_gemm_2clk.md §10.8): on a "_k2" bitstream the input blocks go in pairs: block c
    //#### into the lower, c + 1 into the upper half of the same inp entries (index bit VTA_INP_HI_BIT), one GEMM with the steps
    //#### paired (pushGemm). The weights of c + 1: the next entry (wgtAll, wgtQ even: [kernel][channel]) or LOADed with c
    //#### ([kernel][c, c + 1][KH x KW], twice the entries: they must fit the thread's part and, with a residual add, stay
    //#### below the identity entry). An odd last block goes alone.
    const uint32_t k2Fp = 2 * KH * KW * nWR;   //#### JO: nWR (2026-12-08)
    //#### JO changed (2026-12-11): also with a fused max pool (EVTA_POOL_PAIR; the pool passes do not read inp)
    const bool k2 = evtaK2() && !dw && (!pool || poolPairEnv) && cBlocks >= 2 &&
                    (wgtAll || (wgtQ > 1 && wgtQ % 2 == 0) ||
                     (wgtQ == 1 && k2Fp <= wgtThread && (!(res && res->add) || lastWgt + k2Fp <= RES_CHK)));
    const bool k2Each = k2 && !wgtAll && wgtQ == 1;   // the pair's weights LOADed per pair
    //#### JO added (2026-12-11): pairRes: the residual add as one paired identity GEMM step for both acc halves (gemm_res_o2): kernel f's
    //#### residual tile into inp entry (f % nP) x KS, the upper inp half (VTA_INP_HI_BIT) for f >= nP; identity / zero weights at
    //#### RES_WGT_ENTRY, - 1 and the same + WGT_MEM_ENTRY (the upper wgt half; so the thread weights must end below RES_WGT_ENTRY - 1). Both halves hold
    //#### nP kernels (o2m), a "_k2" bitstream (256-bit inp entries). Was: one identity GEMM step per half. EVTA_RES_PAIR=0: as before
    static const bool resPairEnv = !getenv("EVTA_RES_PAIR") || atoi(getenv("EVTA_RES_PAIR")) != 0;
    const uint32_t wFp = wgtAll ? nWR * cBlocks : wgtQ > 1 ? nWR * wgtQ : k2Each ? k2Fp : KH * KW * nWR;
    const bool pairRes = resPairEnv && o2m && evtaK2() && res && res->add && !res->madd && !dw &&
                         lastWgt + wFp <= RES_CHK - 1;
    //#### the inp entry of kernel f's residual (+ e entries)
    auto rAt = [&](uint32_t base, uint32_t f, uint32_t e) {
      return pairRes ? (base + (f % nP) * KS + e) | (f >= nP ? 1u << VTA_INP_HI_BIT : 0u) : base + rOff(f) + e;
    };
    auto idLoad = [&]() {
      VTALoadBuffer2D(vtaCmdH, res->idWgt, res->shlT, 1, 1, 1, 0, 0, 0, 0, RES_WGT_ENTRY, 1);
      if (pairRes) {
        VTALoadBuffer2D(vtaCmdH, res->idWgt, RES_ZERO_WGT, 1, 1, 1, 0, 0, 0, 0, RES_WGT_ENTRY - 1, 1);
        VTALoadBuffer2D(vtaCmdH, res->idWgt, RES_ZERO_WGT, 1, 1, 1, 0, 0, 0, 0, RES_WGT_ENTRY + WGT_HALF_OFF, 1);   //#### JO: was + WGT_MEM_ENTRY (2026-12-17)
        VTALoadBuffer2D(vtaCmdH, res->idWgt, res->shlT, 1, 1, 1, 0, 0, 0, 0, RES_WGT_ENTRY - 1 + WGT_HALF_OFF, 1);
      }
    };
    //#### JO added (2026-11-16, EVTA_LOAD_AHEAD 2): the weights LOADed by the group before stay (one filter group)
    const uint32_t wgtKey = nFilterinLoop | cBlocks << 10 | nVirtualThread << 22;
    const bool wgtKeep = ahead && evtaLoadAhead() >= 2 && wgtAll && nGroups == 1 && gAhead.open &&
                         gAhead.wgt == vta_filter_buf && gAhead.wgtKey == wgtKey;
    auto resPreLoad = [&](uint32_t threadIdx) {
      const uint32_t base = INP_MEM_ENTRY + threadIdx * (INP_MEM_ENTRY / nVirtualThread);
      if (outDummyW == 0) {
        for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++)
          VTALoadBuffer2D(vtaCmdH, res->buf,
                          (filterIdx * nVirtualThread + threadIdx) * nFilterinLoop * out_w * out_h +
                              outputHOffset * out_w + outputWOffset + fIdx * out_w * out_h,
                          sizeOutTileW, sizeOutTileH, out_w, 0, 0, 0, 0,
                          rAt(base, fIdx, 0), 2);   //#### JO: rOff (2026-12-07; was fIdx * KS); rAt (2026-12-11)
      } else {
        for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++)
          for (uint32_t hIdx = 0; hIdx < sizeOutTileH; hIdx++)
            VTALoadBuffer2D(vtaCmdH, res->buf,
                            ((filterIdx * nVirtualThread + threadIdx) * nFilterinLoop + fIdx) * out_w * out_h +
                                (outputHOffset + hIdx) * out_w + outputWOffset,
                            sizeOutTileW, 1, out_w, 0, 0, 0, 0,
                            //#### JO changed (2026-12-07, O2): base + rOff(fIdx) + hIdx * tile_w
                            o2 ? rAt(base, fIdx, hIdx * resizedOutTileW) :   //#### JO: rAt (2026-12-11)
                            base + (hIdx + fIdx * sizeOutTileH) * resizedOutTileW + fIdx * outDummyH * resizedOutTileW +
                                fIdx * (KS - resizedOutTileH * resizedOutTileW), 2);   //#### JO: + the KS gap (2026-11-29)
      }
    };
    //#### JO added (2026-12-07, O2): the thread's weights, rows = kernels (DRAM stride st): with O2 the even kernels' rows into the
    //#### lower wgt half, the odd ones' at the same offsets + WGT_MEM_ENTRY
    auto wLoad = [&](uint32_t off, uint32_t xs, uint32_t st, uint32_t wb) {
      for (uint32_t h = 0; h < (o2 ? 2u : 1u); h++)
        loadBuffer2D(vtaCmdH, vta_filter_buf, off + h * nP * st, xs, nInHalf(h), st, 0, 0, 0, 0,   //#### JO: + h nP st, stride st (2026-12-08)
                     wb + h * WGT_HALF_OFF, 1);   //#### JO: was h * WGT_MEM_ENTRY (2026-12-17, EVTA_WGT_CAP)
    };
    //#### JO changed (2026-11-16): resAhead: once per run (its first group; nothing reads wgt before it)
    if (resPre ? filterIdx == 0 : resAhead && tokIn)
      idLoad();   //#### JO: idLoad (2026-12-11)
    //#### JO added (2026-12-12, EVTA_INP2, docs/resnet50_optimization.md §5.14): inp2: the input blocks alternate between the two inp
    //#### halves (inputSramPtr), so block c + 1's input LOAD only overwrites what block c - 1's GEMMs read. That LOAD (thread 0's
    //#### part of block c + 1, the first of its nVirtualThread pops) used to wait for block c's first GEMM: with one GEMM token per
    //#### thread step, pops nV (c + 1) + 1 <= nV + steps done. One more token from compute here (after this group's reset, so the
    //#### GEMMs before have read their half) makes it steps >= nV c: all of block c - 1's GEMMs (every thread), not one of block c.
    //#### Taken back after the last block (the next LOAD then waits as before). Only when nothing else is LOADed between the GEMMs
    //#### of the group: the weights all with block 0 (wgtAll), no residual LOAD, no pool / depthwise. Resnet50 1 x 1 reduce convs
    //#### (input 0.8 MB, GEMM 0.1 ms). EVTA_INP2=0: as before
    static const bool inp2Env = !getenv("EVTA_INP2") || atoi(getenv("EVTA_INP2")) != 0;
    //#### JO added (2026-12-12, timing only, results wrong): EVTA_TIME_INP2_ANY=1 also when the weights are LOADed per block / chunk
    //#### into the same entries (the bound of double-buffered weights)
    static const bool inp2Any = getenv("EVTA_TIME_INP2_ANY") && atoi(getenv("EVTA_TIME_INP2_ANY"));
    //const bool inp2 = inp2Env && (wgtAll || inp2Any) && !dw && !pool && !(res && res->add) && cBlocks > (k2 ? 2u : 1u);
    //#### JO changed (2026-12-15, timing only): EVTA_TIME_INP2_ANY=2 also with a fused pool (the packed conv0, pool in the store)
    //const bool inp2 = inp2Env && (wgtAll || wgtAlt || inp2Any) && !dw && !pool && !(res && res->add) && cBlocks > (k2 ? 2u : 1u);   //#### JO: wgtAlt (2026-12-12)
    static const bool inp2Pool = getenv("EVTA_TIME_INP2_ANY") && atoi(getenv("EVTA_TIME_INP2_ANY")) >= 2;
    const bool inp2 = inp2Env && (wgtAll || wgtAlt || inp2Any) && !dw && (!pool || inp2Pool) && !(res && res->add) && cBlocks > (k2 ? 2u : 1u);
    //if (inp2) VTADepPush(vtaCmdH, 2, 1);
    if (inp2 && !wChainPrev) VTADepPush(vtaCmdH, 2, 1);   //#### JO: wChainPrev (2026-12-12): the token is still out
    if (aheadLog && filterIdx == 0)   //#### JO added (2026-12-12): the weight LOAD mode
      fprintf(stderr, "EVTA_WGT all %d q %u alt %d inp2 %d k2 %d nWR %u C %u groups %u\n", (int)wgtAll, wgtQ, (int)wgtAlt, (int)inp2,
              (int)k2, nWR, cBlocks, nGroups);
    // Push operations for loading input and weight then gemming
    for (uint32_t channelIdx = 0; channelIdx < cBlocks;
         channelIdx++) {
      const bool pr = k2 && channelIdx + 1 < cBlocks;   //#### JO added (2026-12-07): blocks channelIdx, + 1 as a pair
      uint32_t src_offset = channelIdx * inputHStride * inputWStride +
                            inputHOffset * inputWStride + inputWOffset;
      uint32_t y_size =
          (inputHStride - inputHOffset + y_pad_before) < resizedInTileH
          ? inputHStride - inputHOffset
          : resizedInTileH - y_pad_before;
      uint32_t x_size =
          (inputWStride - inputWOffset + x_pad_before) < resizedInTileW
          ? inputWStride - inputWOffset
          : resizedInTileW - x_pad_before;

      uint32_t inputSramBaseAddr = 0;
      if(inputSramPtr==0){
        inputSramPtr = INP_MEM_ENTRY / 2;
        inputSramBaseAddr = inputSramPtr;
      }
      else
        inputSramPtr = 0;

      for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
        uint32_t filter_offset =
            filterIdx * nVirtualThread * nFilterinLoop * cBlocks * KH * KW +
            threadIdx * nFilterinLoop * cBlocks * KH * KW +
            channelIdx * KH * KW;

        uint32_t weightSramBaseAddr =
            threadIdx * (WGT_MEM_ENTRY / nVirtualThread);
        VTADepPop(vtaCmdH, 2, 1);
        //const bool inpLate = tailInp && channelIdx == 0 && (threadIdx == 0 || tailAll);   //#### JO added (2026-12-15, EVTA_RUN_TAIL)
        const bool inpLate = (tailInp || tailPre) && channelIdx == 0 && (threadIdx == 0 || tailAll);   //#### JO: + tailPre (2026-12-16)
        if (resPre && channelIdx == 0)   //#### JO added (2026-11-15): the residual with the tile's first input
          resPreLoad(threadIdx);
        //#### JO added (2026-11-08, depthwise): each output block's own input block, into the thread's inp half
        //#### JO changed (2026-12-16, tailPre): dwIn; thread 0's after its weight LOAD when inpLate
        auto dwIn = [&] {
          const uint32_t inTile = resizedInTileH * resizedInTileW;
          for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++) {
            const uint32_t blk = (filterIdx * nVirtualThread + threadIdx) * nFilterinLoop + fIdx;
            VTALoadBuffer2D(vtaCmdH, vta_input_buf,
                            blk * inputHStride * inputWStride + inputHOffset * inputWStride + inputWOffset, x_size,
                            y_size, inputWStride, x_pad_before, y_pad_before, resizedInTileW - x_pad_before - x_size,
                            resizedInTileH - y_pad_before - y_size,
                            //#### JO changed (2026-12-09, DW2): with O2 block f at slot f % nP, the upper inp half for f >= nP
                            //threadIdx * (INP_MEM_ENTRY / nVirtualThread) + fIdx * inTile, 2);
                            threadIdx * (INP_MEM_ENTRY / nVirtualThread) + (fIdx % nP) * inTile |
                                (fIdx >= nP ? 1u << VTA_INP_HI_BIT : 0u), 2);
          }
        };
        if (dw) {
          if (!inpLate) dwIn();
        } else
        //#### JO changed (2026-12-15, EVTA_RUN_TAIL): inpLate: after the thread's weight LOADs, with the tail pop's token (below)
        //if(threadIdx==0) {
        if(threadIdx==0 && !inpLate) {
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
          f15 ++;
#endif
          //#### JO changed (2026-11-10): loadBuffer2D (one row when contiguous, EVTA_CONV_BURST)
          loadBuffer2D(vtaCmdH, vta_input_buf, src_offset, x_size, y_size,
                          inputWStride, x_pad_before, y_pad_before,
                          resizedInTileW - x_pad_before - x_size,
                          resizedInTileH - y_pad_before - y_size,
                          inputSramBaseAddr, // index
                          2);                // type
          if (pr)   //#### JO added (2026-12-07): the pair's second block into the upper half
            loadBuffer2D(vtaCmdH, vta_input_buf, src_offset + inputHStride * inputWStride, x_size, y_size, inputWStride,
                         x_pad_before, y_pad_before, resizedInTileW - x_pad_before - x_size,
                         resizedInTileH - y_pad_before - y_size, inputSramBaseAddr | (1u << VTA_INP_HI_BIT), 2);
        }
        //#### JO changed (2026-11-10, EVTA_CONV_BURST): wgtAll: the thread's nFilterinLoop x cBlocks weights with channel 0
        // VTALoadBuffer2D(vtaCmdH, vta_filter_buf, filter_offset, KH * KW,
        //                 nFilterinLoop, KH * KW * cBlocks, 0, 0, 0,
        //                 0, weightSramBaseAddr, 1);
        if (wgtAll) {
          if (channelIdx == 0 && !wgtKeep)   //#### JO: + !wgtKeep (2026-11-16)
            wLoad(filter_offset, cBlocks, cBlocks, weightSramBaseAddr);   //#### JO: wLoad (2026-12-07)
        } else if (wgtQ > 1) {   //#### JO added (2026-11-30, EVTA_WGT_CHUNK): wgtQ input blocks of the thread's kernels
          //if (channelIdx % wgtQ == 0)
          //  wLoad(filter_offset, wgtQ, cBlocks, weightSramBaseAddr);   //#### JO: wLoad (2026-12-07)
          //#### JO changed (2026-12-12, wgtAlt): chunk 0 with block 0, chunk j + 1 with the second loop step of chunk j (one step
          //#### = k2 ? 2 : 1 blocks): it waits for the GEMMs two steps back (inp2), the last of chunk j - 1 in the half it fills
          if (!wgtAlt) {
            if (channelIdx % wgtQ == 0)
              wLoad(filter_offset, wgtQ, cBlocks, weightSramBaseAddr);   //#### JO: wLoad (2026-12-07)
          } else {
            //#### JO (2026-12-12, wgtAlt): chunk 0 with step 0 (unless the group before LOADed it), chunk j + 1 with the first step
            //#### of chunk j (the next group's chunk 0 with the last chunk's, wChainNext)
            const uint32_t f0 = filter_offset - channelIdx * KH * KW;
            if (channelIdx == 0 && !wChainPrev)
              wLoad(f0, WQ, cBlocks, weightSramBaseAddr + wHalf(0));
            if (channelIdx % WQ == 0) {
              const uint32_t nx = channelIdx + WQ;
              if (nx < cBlocks) wLoad(f0 + nx * KH * KW, WQ, cBlocks, weightSramBaseAddr + wHalf(nx));
              else if (wChainNext)
                wLoad(f0 + nVirtualThread * nFilterinLoop * cBlocks * KH * KW, WQ, cBlocks,
                      weightSramBaseAddr + wSlotG(filterIdx + 1, 0));
            }
          }
        } else if (dw && dw->winW)   //#### JO added (2026-11-24): window-mode weights, KH entries per block
          loadBuffer2D(vtaCmdH, dw->winW, filter_offset / KW, KH, nFilterinLoop, KH, 0, 0, 0, 0, weightSramBaseAddr, 1);
        else if (pr && k2Each)   //#### JO added (2026-12-07): the pair's weights, [kernel][c, c + 1][KH x KW]
          wLoad(filter_offset, 2 * KH * KW, KH * KW * cBlocks, weightSramBaseAddr);   //#### JO: wLoad (2026-12-07)
        else
          wLoad(filter_offset, KH * KW, KH * KW * cBlocks, weightSramBaseAddr);   //#### JO: wLoad (2026-12-07)
        const bool lateAll = tailAll && channelIdx == 0;   // the input LOAD after the last thread's weights, then every token
        if (inpLate && (!lateAll || threadIdx == nVirtualThread - 1)) {   //#### JO added (2026-12-15, EVTA_RUN_TAIL): the first input LOAD, after the STOREs of the run before
          VTADepPop(vtaCmdH, 2, 1);
          if (dw) dwIn(); else   //#### JO added (2026-12-16, tailPre)
          loadBuffer2D(vtaCmdH, vta_input_buf, src_offset, x_size, y_size, inputWStride, x_pad_before, y_pad_before,
                       resizedInTileW - x_pad_before - x_size, resizedInTileH - y_pad_before - y_size, inputSramBaseAddr, 2);
          if (pr)
            loadBuffer2D(vtaCmdH, vta_input_buf, src_offset + inputHStride * inputWStride, x_size, y_size, inputWStride,
                         x_pad_before, y_pad_before, resizedInTileW - x_pad_before - x_size,
                         resizedInTileH - y_pad_before - y_size, inputSramBaseAddr | (1u << VTA_INP_HI_BIT), 2);
        }
        if (lateAll) {
          for (uint32_t t = 0; threadIdx == nVirtualThread - 1 && t < nVirtualThread; t++) VTADepPush(vtaCmdH, 1, 2);
        } else
        VTADepPush(vtaCmdH, 1, 2);
      }
      //#### JO added (2026-11-16, EVTA_LOAD_AHEAD): the residual after the first input, once the epilogue before has read
      //#### the upper entries (its token; the first group of the run: the reset's)
      if (resAhead && channelIdx == 0)
        for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
          VTADepPop(vtaCmdH, 2, 1);
          if (!(noResGemm >= 2 && gRqa)) resPreLoad(threadIdx);
          VTADepPush(vtaCmdH, 1, 2);
        }
      //#### JO added (2026-12-11, gRqa): the last input block's GEMMs write the requantized int8 into acc
      const bool rqaNow = gRqa && (pr ? channelIdx + 1 : channelIdx) == cBlocks - 1;
      if (rqaNow) VTARequant(vtaCmdH, 1, 3, shift, lo0, hi0);
      for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

        uint32_t outputSramBaseAddr = accBase(threadIdx);   //#### JO: accBase (EVTA_ST_PP, 2026-12-12)
        uint32_t weightSramBaseAddr =
            threadIdx * (WGT_MEM_ENTRY / nVirtualThread);
        VTADepPop(vtaCmdH, 1, 2);
        struct gemmop_mxn gemm_ctx;
        gemm_ctx.tile_size_h_ = resizedOutTileH;
        gemm_ctx.tile_size_w_ = resizedOutTileW;
        gemm_ctx.src_factor_ = resizedInTileW;
        gemm_ctx.in_tile_size_h_ = resizedInTileH;
        gemm_ctx.in_tile_size_w_ = resizedInTileW;
        gemm_ctx.kernel_h_ = KH;
        gemm_ctx.kernel_w_ = KW;
        gemm_ctx.stride_h_ = stride_size;
        gemm_ctx.stride_w_ = stride_size;
        gemm_ctx.n_kernel_ = o2 ? nFilterinLoop / 2 : nFilterinLoop;   //#### JO: O2 the pairs (2026-12-07)
        gemm_ctx.o2_ = o2;
        gemm_ctx.input_base_addr_ = inputSramBaseAddr;
        gemm_ctx.output_base_addr_ = outputSramBaseAddr;
        gemm_ctx.weight_base_addr_ = weightSramBaseAddr;
        gemm_ctx.out_kernel_factor_ = KS == resizedOutTileH * resizedOutTileW ? 0 : KS;   //#### JO (2026-11-29)
        if (wgtAll) {   //#### JO added (2026-11-10): [kernel][channel] in the thread's wgt part
          gemm_ctx.weight_base_addr_ = weightSramBaseAddr + channelIdx;
          gemm_ctx.wgt_kernel_factor_ = cBlocks;
        } else if (wgtQ > 1) {   //#### JO added (2026-11-30, EVTA_WGT_CHUNK): [kernel][wgtQ channels]
          gemm_ctx.weight_base_addr_ = weightSramBaseAddr + wHalf(channelIdx) + channelIdx % wgtQ;   //#### JO: wHalf (the slot, 2026-12-12)
          gemm_ctx.wgt_kernel_factor_ = wgtQ;
        }
        //#### JO added (2026-12-15, EVTA_TAP_SKIP): kernel rows that are 0 in this block (in both blocks of a pair); never all rows
        if (KH > 1 && !dw && channelIdx < gConvTapSkip.size()) {
          uint32_t m = gConvTapSkip[channelIdx];
          if (pr) m &= channelIdx + 1 < gConvTapSkip.size() ? gConvTapSkip[channelIdx + 1] : 0;
          if (m != (1u << KH) - 1) gemm_ctx.tap_skip_ = m;
        }
        if (pr) {   //#### JO added (2026-12-07): paired steps
          gemm_ctx.wgt_pair_ = k2Each ? KH * KW : 1;
          if (k2Each && KH == 1 && KW == 1) gemm_ctx.wgt_kernel_factor_ = 2;   // gemmop_1x1: [kernel][c, c + 1]
        }
        if (dw) {   //#### JO added (2026-11-08)
          gemm_ctx.input_base_addr_ = threadIdx * (INP_MEM_ENTRY / nVirtualThread);
          gemm_ctx.in_kernel_factor_ = resizedInTileH * resizedInTileW;
          gemm_ctx.dw_win_ = dw->winW != nullptr;   //#### JO added (2026-11-24)
          if (o2) gemm_ctx.wgt_pair_ = nP * KH;      //#### JO added (2026-12-09, DW2): block f + nP's window weights
        }

        //#### JO changed (2026-12-07, O2): a lambda (the odd last kernel of an O2 call is a second GEMM)
        auto pushG = [&](struct gemmop_mxn &gemm_ctx) {
        void **uopHandle_gemm;

        bool isFound = false;
        for(auto gemmUOpHandle : vGemmUOpHandle[idEVTA]){
          if(gemmUOpHandle->strGemm==gemm_ctx){
            uopHandle_gemm = gemmUOpHandle->uopHandle_gemm;
            isFound = true;
            break;
          }
        }
        if(!isFound){
          auto newHandle = new GemmUOpHandle();
          newHandle->strGemm = gemm_ctx;
          uopHandle_gemm = newHandle->uopHandle_gemm;
          vGemmUOpHandle[idEVTA].push_back(newHandle);
        }

        if (gemm_ctx.dw_win_)   //#### JO added (2026-11-24, docs/evta_dw_unit.md): depthwise window mode
          VTAPushGEMMOp(vtaCmdH, uopHandle_gemm, &gemmop_dw, &gemm_ctx, 0);
        else
        if(KH>1)
          VTAPushGEMMOp(vtaCmdH, uopHandle_gemm, &gemmop_mxn, &gemm_ctx, 0);
        else
          VTAPushGEMMOp(vtaCmdH, uopHandle_gemm, &gemmop_1x1, &gemm_ctx, 0);
        };
        //#### JO added (2026-12-12, bfold): the first input block's GEMMs start from the bias rows (slot k: row biasAt + k of the half)
        const bool bfNow = bfold && channelIdx == 0;
        if (bfNow) VTASetBiasAdd(vtaCmdH, 1, outputSramBaseAddr + biasAt);
        pushG(gemm_ctx);
        //#### JO added (2026-12-07, O2): the odd last kernel (slot nF / 2 of the lower half) with plain steps
        if (o2 && nFilterinLoop % 2) {
          struct gemmop_mxn g1 = gemm_ctx;
          const uint32_t slot = nFilterinLoop / 2;
          g1.o2_ = 0;
          g1.n_kernel_ = 1;
          g1.output_base_addr_ += slot * KS;
          if (dw) {   //#### JO added (2026-12-09, DW2 odd n): the block's input tile and KH window weights, no pair
            g1.input_base_addr_ += slot * g1.in_kernel_factor_;
            g1.weight_base_addr_ += slot * KH;
            g1.wgt_pair_ = 0;
          } else
          g1.weight_base_addr_ += slot * (KH > 1 ? g1.mxnWKF() : g1.wgt_kernel_factor_);
          if (bfNow) VTASetBiasAdd(vtaCmdH, 1, outputSramBaseAddr + biasAt + slot);   //#### JO (2026-12-12): slot's bias row
          pushG(g1);
        }
        if (bfNow) VTASetBiasAdd(vtaCmdH, 0, 0);   //#### JO added (2026-12-12, bfold)
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
        f16 ++;
#endif

        VTADepPush(vtaCmdH, 2, 1);
      }
      if (rqaNow) VTARequant(vtaCmdH, 0, 0, 0, 0, 0);   //#### JO added (2026-12-11, gRqa)
      if (resAhead && channelIdx == 0)   //#### JO added (2026-11-16): the residual LOADs' tokens (in their order)
        for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++)
          VTADepPop(vtaCmdH, 1, 2);
      if (pr) channelIdx++;   //#### JO added (2026-12-07): the pair's second block is done
    }

    //#### JO added (2026-12-12, EVTA_INP2): the extra token back (the LOAD side; it goes with the next LOAD or a NOP)
    //if (inp2) VTADepPop(vtaCmdH, 2, 1);
    if (inp2 && !wChainNext) VTADepPop(vtaCmdH, 2, 1);   //#### JO: wChainNext (2026-12-12): the next group keeps it
    //#### JO changed (2026-11-16, EVTA_LOAD_AHEAD): left to the next group's first LOADs unless closeOut
    for (uint32_t threadIdx = 0; closeOut && threadIdx < nVirtualThread; threadIdx++) {
      VTADepPop(vtaCmdH, 2, 1);
    }

    //#### JO added (2026-10-31): residual of the fused elementadd (ConvResidual): the identity weight, then per thread the
    //#### residual tile into the inp buffer at the acc layout of the output tile (the addresses of the store below);
    //#### the pops above make these loads wait for the GEMMs of this tile
    if (res && res->add && !resUp) {   //#### JO: + !resPre (2026-11-15), resUp (2026-11-16)
      idLoad();   //#### JO: idLoad (2026-12-11)
      for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
        uint32_t resSramBaseAddr = threadIdx * (INP_MEM_ENTRY / nVirtualThread);
        if (noResGemm >= 2 && gRqa) {
        } else
        if (outDummyW == 0) {
          for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++)
            VTALoadBuffer2D(vtaCmdH, res->buf,
                            (filterIdx * nVirtualThread + threadIdx) * nFilterinLoop * out_w * out_h +
                                outputHOffset * out_w + outputWOffset + fIdx * out_w * out_h,
                            sizeOutTileW, sizeOutTileH, out_w, 0, 0, 0, 0,
                            rAt(resSramBaseAddr, fIdx, 0), 2);   //#### JO: rOff (2026-12-07; was fIdx * KS); rAt (2026-12-11)
        } else {
          for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++)
            for (uint32_t hIdx = 0; hIdx < sizeOutTileH; hIdx++)
              VTALoadBuffer2D(vtaCmdH, res->buf,
                              ((filterIdx * nVirtualThread + threadIdx) * nFilterinLoop + fIdx) * out_w * out_h +
                                  (outputHOffset + hIdx) * out_w + outputWOffset,
                              sizeOutTileW, 1, out_w, 0, 0, 0, 0,
                              //#### JO changed (2026-12-07, O2): base + rOff(fIdx) + hIdx * tile_w
                              o2 ? rAt(resSramBaseAddr, fIdx, hIdx * resizedOutTileW) :   //#### JO: rAt (2026-12-11)
                              resSramBaseAddr + (hIdx + fIdx * sizeOutTileH) * resizedOutTileW +
                                  fIdx * outDummyH * resizedOutTileW + fIdx * (KS - resizedOutTileH * resizedOutTileW),
                              2);   //#### JO: + the KS gap (2026-11-29)
        }
        VTADepPush(vtaCmdH, 1, 2);
      }
    }

    // Push operations for adding bias, shifting and relu
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

      //#### JO changed (2026-12-07, O2): once per acc half (nFh kernels from the half's base; one half without O2)
      //#### JO changed (2026-12-08): o2m: the body once with gHalf (both halves in each instruction)
      if (o2m) gHalf = {2, ACC_MEM_ENTRY, KS * nP};
      for (uint32_t half = 0; half < (o2 && !o2m ? 2u : 1u); half++) {
      const uint32_t nFh = nInHalf(half);
      //uint32_t outputSramBaseAddr = threadIdx * ACC_MEM_ENTRY / nVirtualThread;
      uint32_t outputSramBaseAddr = accBase(threadIdx) + half * ACC_MEM_ENTRY;   //#### JO: accBase (EVTA_ST_PP, 2026-12-12)
      uint32_t inputSramBaseAddr = threadIdx * (INP_MEM_ENTRY / nVirtualThread);
      uint32_t weightSramBaseAddr =
          threadIdx * (WGT_MEM_ENTRY / nVirtualThread);
      //#### JO changed (2026-11-04): not with the bias reset (the bias is already in acc)
      //if(bias) {
      if(bias && !biasReset) {
        //#### JO changed (2026-12-07, O2): biasAt; the half's kernels (every other one from kernel half)
        uint32_t sram_offset = outputSramBaseAddr + biasAt;
        if (o2)
          for (uint32_t hh = 0; hh < (o2m ? 2u : 1u); hh++)   //#### JO: o2m: both halves' bias (2026-12-08)
            VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_bias_buf,
                            filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop + (half + hh) * nP,   //#### JO: + half nP (2026-12-08)
                            nFh, 1, 16 * nFh, 0, 0, 0, 0, sram_offset + hh * ACC_MEM_ENTRY, 3);
        else
        VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_bias_buf,
                        filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop,
                        nFilterinLoop, 1, 16 * nFilterinLoop, 0, 0, 0, 0,
                        sram_offset, // index
                        3);          // type

        AddContext add_ctx;
        add_ctx.dst_ = outputSramBaseAddr;
        add_ctx.size_ = KS;
        add_ctx.src_ = sram_offset;
        add_ctx.iter_ = nFh;


        void **uopHandle_add;

        bool isFound = false;
        for(auto addUOpHandle : vAddUOpHandle[idEVTA]){
          if(addUOpHandle->strAdd==add_ctx){
            uopHandle_add = addUOpHandle->uopHandle_add;
            isFound = true;
            break;
          }
        }
        if(!isFound){
          auto newHandle = new AddUopHandle();
          newHandle->strAdd = add_ctx;
          uopHandle_add = newHandle->uopHandle_add;
          vAddUOpHandle[idEVTA].push_back(newHandle);
        }

        VTAPushALUOp(vtaCmdH, uopHandle_add, &alu_add, &add_ctx, 0);
      }

      ShiftContext shift_ctx;
      shift_ctx.base_ = outputSramBaseAddr;
      shift_ctx.size_ = KS * nFh;
      shift_ctx.shift_ = shift;

      //#### JO added (2026-11-08, depthwise): the per-channel shift (ALU SHR by the shift entries), clip to [lo, hi]
      if (dw) {
        const uint32_t T = KS;   //#### JO: KS (2026-11-29)
        const uint32_t shiftSram = outputSramBaseAddr + afterBias;   //#### JO: afterBias (2026-12-02)
        const uint32_t sOff = filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop;
        //#### JO: EVTA_BIAS_KEEP (2026-12-05); not with the multiplied add (its Y starts at afterBias too)
        //#### JO changed (2026-12-09, DW2): with O2 the half's blocks (sOff + half nP, nFh rows; o2m: both halves), kept per half
        for (uint32_t hh = 0; hh < (o2m ? 2u : 1u); hh++) {
          const uint32_t hb = half + hh, so = sOff + (o2 ? hb * nP : 0);
          if ((res && res->madd) || !accKeepHit(idEVTA, threadIdx, hb ? 3 : 1, dw->shift, so, nFh, shiftSram + hh * ACC_MEM_ENTRY))
            VTALoadBuffer2D(vtaCmdH, dw->shift, so, nFh, 1, 16 * nFh, 0, 0, 0, 0, shiftSram + hh * ACC_MEM_ENTRY, 3);
        }
        if (evtaRequant()) {
          VTARequant(vtaCmdH, 1, 0, 0, dw->lo, dw->hi);
          pushDwShr(vtaCmdH, idEVTA, outputSramBaseAddr, shiftSram, T, nFh);
          VTARequant(vtaCmdH, 0, 0, 0, 0, 0);
        } else {
          pushDwShr(vtaCmdH, idEVTA, outputSramBaseAddr, shiftSram, T, nFh);
          pushAlu(vtaCmdH, idEVTA, outputSramBaseAddr, outputSramBaseAddr, T * nFh, RES_ALU_MAX, 1, dw->lo);
          pushAlu(vtaCmdH, idEVTA, outputSramBaseAddr, outputSramBaseAddr, T * nFh, RES_ALU_MIN, 1, dw->hi);
        }
      } else
      //#### JO added (2026-12-10, "_rqa"): the requantize in acc as one ALU SHR whose rq clip [lo0, hi0] also goes to acc
      //#### (rq_acc): clip(acc >> shift, lo0, hi0), the value of the SHR / MAX / MIN below
      //#### JO added (2026-12-11, gRqa): the GEMMs did it; one ALU instruction (ADD 0 on one entry) as the barrier before the
      //#### next acc access (thread 0, first half: the HLS compute waits for all GEMMs' done before it)
      if (gRqa) {
        if (threadIdx == 0 && half == 0 && !(noResGemm && res->add && res->rqSum && !res->madd && res->kind2 != 2))
          pushAlu(vtaCmdH, idEVTA, outputSramBaseAddr, outputSramBaseAddr, 1, RES_ALU_ADD, 1, 0);
      } else
      if (!rqConv && !rqPool && rqOn && evtaRqAcc()) {
        VTARequant(vtaCmdH, 1, 0, 0, lo0, hi0);
        VTARequantAcc(vtaCmdH, 1);
        pushAlu(vtaCmdH, idEVTA, outputSramBaseAddr, outputSramBaseAddr, KS * nFh, RES_ALU_SHR, 1, (int)shift);
        VTARequantAcc(vtaCmdH, 0);
        VTARequant(vtaCmdH, 0, 0, 0, 0, 0);
      } else
      //#### JO added (2026-11-04, requantize): no SHR / MAX / MIN when the out write requantizes
      if (!rqConv && !rqPool) {
      {
        void **uopHandle_shift;

        bool isFound = false;
        for (auto shiftUOpHandle : vShiftUopHandle[idEVTA]) {
          if (shiftUOpHandle->strShift == shift_ctx) {
            uopHandle_shift = shiftUOpHandle->uopHandle_shift;
            isFound = true;
            break;
          }
        }
        if (!isFound) {
          auto newHandle = new ShiftUopHandle();
          newHandle->strShift = shift_ctx;
          uopHandle_shift = newHandle->uopHandle_shift;
          vShiftUopHandle[idEVTA].push_back(newHandle);
        }

        VTAPushALUOp(vtaCmdH, uopHandle_shift, &alu_shr, &shift_ctx, 0);
      }
      //#### JO added (2026-11-15, timing only, results wrong): EVTA_TIME_NO_CONV_CLIP=1 leaves out the MAX / MIN of the
      //#### conv requantize when an epilogue needs it in acc (accConv): the time a one-pass ALU RQ op would give
      static const bool noConvClip = getenv("EVTA_TIME_NO_CONV_CLIP") && atoi(getenv("EVTA_TIME_NO_CONV_CLIP"));
      if (!(noConvClip && res && res->accConv)) {
      {
        //#### JO changed (2026-11-14): lo0 (the epilogue may narrow the clip; MAX -128 or MAX 0, then MAX lo0 if other)
        // if (!relu) {
        if (lo0 != 0) {
          ResetAcc alu_ctx;
          alu_ctx.base_ = outputSramBaseAddr;
          alu_ctx.size_ = KS * nFh;
          void **uopHandle_reset;

          bool isFound = false;
          for (auto resetUOpHandle : vMaxUopHandle[idEVTA]) {
            if (resetUOpHandle->strReset == alu_ctx) {
              uopHandle_reset = resetUOpHandle->uopHandle_reset;
              isFound = true;
              break;
            }
          }
          if (!isFound) {
            auto newHandle = new ResetUopHandle();
            newHandle->strReset = alu_ctx;
            uopHandle_reset = newHandle->uopHandle_reset;
            vMaxUopHandle[idEVTA].push_back(newHandle);
          }
          VTAPushALUOp(vtaCmdH, uopHandle_reset, &alu_max, &alu_ctx, 0);
        } else {
          ResetAcc alu_ctx;
          alu_ctx.base_ = outputSramBaseAddr;
          alu_ctx.size_ = KS * nFh;
          void **uopHandle_reset;

          bool isFound = false;
          for (auto resetUOpHandle : vReluUopHandle[idEVTA]) {
            if (resetUOpHandle->strReset == alu_ctx) {
              uopHandle_reset = resetUOpHandle->uopHandle_reset;
              isFound = true;
              break;
            }
          }
          if (!isFound) {
            auto newHandle = new ResetUopHandle();
            newHandle->strReset = alu_ctx;
            uopHandle_reset = newHandle->uopHandle_reset;
            vReluUopHandle[idEVTA].push_back(newHandle);
          }
          VTAPushALUOp(vtaCmdH, uopHandle_reset, &alu_relu, &alu_ctx, 0);
        }
      }
      {
        ResetAcc alu_ctx;
        alu_ctx.base_ = outputSramBaseAddr;
        alu_ctx.size_ = KS * nFh;
        void **uopHandle_reset;

        bool isFound = false;
        for (auto resetUOpHandle : vMinUopHandle[idEVTA]) {
          if (resetUOpHandle->strReset == alu_ctx) {
            uopHandle_reset = resetUOpHandle->uopHandle_reset;
            isFound = true;
            break;
          }
        }
        if (!isFound) {
          auto newHandle = new ResetUopHandle();
          newHandle->strReset = alu_ctx;
          uopHandle_reset = newHandle->uopHandle_reset;
          vMinUopHandle[idEVTA].push_back(newHandle);
        }
        VTAPushALUOp(vtaCmdH, uopHandle_reset, &alu_min, &alu_ctx, 0);
      }
      //#### JO added (2026-11-06): the relu's upper clip (gEvtaClipHi < 127: ReLU6)
      //#### JO changed (2026-11-14): lo0 / hi0
      // if (relu && gEvtaClipHi < 127)
      if (lo0 != 0 && lo0 != -128)
        pushAlu(vtaCmdH, idEVTA, outputSramBaseAddr, outputSramBaseAddr,
                KS * nFh, RES_ALU_MAX, 1, lo0);
      if (hi0 < 127)
        pushAlu(vtaCmdH, idEVTA, outputSramBaseAddr, outputSramBaseAddr,
                KS * nFh, RES_ALU_MIN, 1, hi0);
      }   //#### JO: EVTA_TIME_NO_CONV_CLIP
      }   //#### JO: !rqConv && !rqPool
      //#### JO changed (2026-11-14): the epilogue (ConvEpi) on the conv's tile (was: the fused elementadd (+ relu) of
      //#### ConvResidual: convShl ALU ADD passes, the residual GEMM and its requantize)
      if (res) {
        const uint32_t size = KS * nFh, base = outputSramBaseAddr;
        //#### JO changed (2026-11-15): resPre: the residual above INP_MEM_ENTRY, already there (no token)
        //#### JO changed (2026-12-07, O2): + the even kernels' residual tiles for the upper half (rOff)
        const uint32_t resSramBaseAddr = (resUp ? INP_MEM_ENTRY : 0) + threadIdx * (INP_MEM_ENTRY / nVirtualThread) + half * KS * nP;
        auto alu = [&](int op, int imm) { pushAlu(vtaCmdH, idEVTA, base, base, size, op, 1, imm); };
        // values in [lo, hi] -> clip(v << q, a, b)
        auto shlClip = [&](int q, int a, int b, int lo, int hi) {
          alu(RES_ALU_SHR, -q);
          if (a > lo * (1 << q)) alu(RES_ALU_MAX, a);
          if (b < hi * (1 << q)) alu(RES_ALU_MIN, b);
        };
        // the table: ALU LUT in acc (sign-extended) of an int8 value there, or an ALU CPY with the rq set and lut_en
        auto lutInAcc = [&]() { alu(VTA_ALUX_LUT, 1); };
        auto lutCpy = [&]() {
          VTAAluLut(vtaCmdH, 1);
          pushAlu(vtaCmdH, idEVTA, base, base, size, VTA_ALUX_CPY, 0, 0);
          VTAAluLut(vtaCmdH, 0);
        };
        //#### JO added (2026-11-24): values in [lo, hi] -> clip((v + 2^(q-1)) >> q, a, b) (kind 3)
        auto shrClip = [&](int q, int a, int b, int lo, int hi) {
          alu(RES_ALU_ADD, 1 << (q - 1));
          alu(RES_ALU_SHR, q);
          if (a > ((lo + (1 << (q - 1))) >> q)) alu(RES_ALU_MAX, a);
          if (b < ((hi + (1 << (q - 1))) >> q)) alu(RES_ALU_MIN, b);
        };
        if (res->kind1 == 1)
          shlClip(res->q1, res->a1, res->b1, lo0, hi0);
        if (res->kind1 == 3)
          shrClip(res->q1, res->a1, res->b1, lo0, hi0);
        if (res->kind1 == 2) {
          if (res->accConv) lutInAcc();
          else lutCpy();   // no add: the conv's rq (rqConv) still set
        }
        if (res->add && res->madd) {
          //#### JO added (2026-11-15, docs/evta_isa_ext.md 8.18): Y = residual * mulT beside the tile, then
          //#### tile = tile * mulV + Y with the sum's rq (kind2 0: its clip is lo / hi)
          const uint32_t Y = yHigh ? base + ACC_MEM_ENTRY : base + afterBias;   //#### JO: afterBias (2026-12-02)
          if (!resUp && half == 0) VTADepPop(vtaCmdH, 1, 2);   //#### JO: half 0 (2026-12-07)
          pushReset(vtaCmdH, idEVTA, Y, size);
          pushResGemm(vtaCmdH, idEVTA, Y, resSramBaseAddr, size);
          if (res->mulT != 1)
            pushAlu(vtaCmdH, idEVTA, Y, Y, size, VTA_ALUX_MUL, 1, res->mulT);
          if (VTAHasAluExt2()) {
            VTARequant(vtaCmdH, 1, res->rnd, res->shift, res->lo, res->hi);
            pushAlu2(vtaCmdH, idEVTA, VTA_ALUX_MADD, 1, size, base, 0, 1, Y, 0, 1, false, res->mulV);
          } else {
            if (res->mulV != 1)
              alu(VTA_ALUX_MUL, res->mulV);
            VTARequant(vtaCmdH, 1, res->rnd, res->shift, res->lo, res->hi);
            pushAlu(vtaCmdH, idEVTA, base, Y, size, RES_ALU_ADD, 0, 0);
          }
          VTARequant(vtaCmdH, 0, 0, 0, 0, 0);
        } else if (res->add) {
          if (res->shlV)
            alu(RES_ALU_SHR, -(int)res->shlV);
          if (!resUp && half == 0) VTADepPop(vtaCmdH, 1, 2);   //#### JO: half 0 (2026-12-07)   //#### JO: resPre / resUp: no token (2026-11-15)
          if (res->rqSum && res->kind2 == 2) {
            pushResGemm(vtaCmdH, idEVTA, base, resSramBaseAddr, size, pairRes);   //#### JO: pairRes (2026-12-11)
            VTARequant(vtaCmdH, 1, res->rnd, res->shift, res->lo, res->hi);
            lutCpy();
            VTARequant(vtaCmdH, 0, 0, 0, 0, 0);
          } else if (res->rqSum) {
            //#### JO added (2026-11-04, requantize): the residual GEMM writes round / shift / clip of the sum to out
            if (!(noResGemm && gRqa)) {   //#### JO: EVTA_TIME_NO_RES_GEMM (2026-12-11, timing only)
            VTARequant(vtaCmdH, 1, res->rnd, res->shift, res->lo, res->hi);
            pushResGemm(vtaCmdH, idEVTA, base, resSramBaseAddr, size, pairRes);   //#### JO: pairRes (2026-12-11)
            VTARequant(vtaCmdH, 0, 0, 0, 0, 0);
            }
          } else {
            // in acc (round 0 / 1; lowerEpilogue made round 2 into 1 where it can)
            pushResGemm(vtaCmdH, idEVTA, base, resSramBaseAddr, size, pairRes);   //#### JO: pairRes (2026-12-11)
            if (res->shift) {
              if (res->rnd) alu(RES_ALU_ADD, 1 << (res->shift - 1));
              alu(RES_ALU_SHR, res->shift);
            }
            if (res->kind2 == 1) {
              // clip(clip(v, lo, hi) << q, a, b): MAX a as MAX (a >> q) before the shift when a is a multiple of 2^q; no
              // MIN hi when hi << q >= b (Resnet50 res2_0, the relu to half the scale: MAX 0, SHR -1, MIN 127 as before)
              const int q = res->q2;
              int lo = res->lo;
              bool postMax = true;
              if (res->a2 % (1 << q) == 0 && (res->a2 >> q) >= lo)
                lo = res->a2 >> q, postMax = false;
              alu(RES_ALU_MAX, lo);
              const bool preMin = res->hi * (1 << q) < res->b2;
              if (preMin) alu(RES_ALU_MIN, res->hi);
              alu(RES_ALU_SHR, -q);
              if (postMax && res->a2 > lo * (1 << q)) alu(RES_ALU_MAX, res->a2);
              if (!preMin || res->b2 < res->hi * (1 << q)) alu(RES_ALU_MIN, res->b2);
            } else if (res->kind2 == 3) {
              //#### JO added (2026-11-24): clip(clip(v, lo, hi) + 2^(q-1)) >> q, a, b)
              alu(RES_ALU_MAX, res->lo);
              alu(RES_ALU_MIN, res->hi);
              shrClip(res->q2, res->a2, res->b2, res->lo, res->hi);
            } else {
              alu(RES_ALU_MAX, res->lo);
              alu(RES_ALU_MIN, res->hi);
              if (res->kind2 == 2) lutInAcc();
            }
          }
        }
      }
      //#### JO added (2026-11-02): fused max pool (ConvPool): pooled area after the bias entries
      //#### JO added (2026-12-12, timing only, results wrong): EVTA_TIME_NO_POOL=1 leaves out the pool's reset and ALU passes
      static const bool noPoolT = getenv("EVTA_TIME_NO_POOL") && atoi(getenv("EVTA_TIME_NO_POOL"));
      if (pool && !noPoolT && !sPool) {   //#### JO: sPool (2026-12-13): the pool is in the STORE
        const uint32_t T = KS, P = pool->pth * pool->ptw;   //#### JO: KS (2026-11-29)
        const uint32_t pooled = outputSramBaseAddr + afterBias;   //#### JO: afterBias (2026-12-02)
        //#### JO changed (2026-12-11, O2): the half's kernels (nFh; o2m: both halves by gHalf)
        const uint32_t TW = resizedOutTileW, nF = nFh;
        pushReset(vtaCmdH, idEVTA, pooled, P * nF);
        //#### JO added (2026-11-17): 2 x 2 / 2 / pad 0: column 2j takes column 2j + 1, pooled (i, j) the max of column 2j of
        //#### rows 2i and 2i + 1 (no halo; the pooled area starts at 0, the conv output >= 0 after the relu)
        if (pool->k == 2) {
          const uint32_t base = outputSramBaseAddr;
          pushPoolMax2(vtaCmdH, idEVTA, {base, base + 1, resizedOutTileH, pool->ptw, TW, 2, TW, 2, nF, T, T});
          if (rqPool) VTARequant(vtaCmdH, 1, 0, shift, 0, 127);
          for (uint32_t dy = 0; dy < 2; dy++)
            pushPoolMax2(vtaCmdH, idEVTA, {pooled, base + dy * TW, pool->pth, pool->ptw, pool->ptw, 1, 2 * TW, 2, nF, P, T});
          if (rqPool) VTARequant(vtaCmdH, 0, 0, 0, 0, 0);
        } else {
        // rows: centre column 2j + haloW takes the column left (j >= 1 without the halo) and right of it
        const uint32_t j0 = pool->haloW ? 0 : 1, centre = outputSramBaseAddr + pool->haloW;
        pushPoolMax2(vtaCmdH, idEVTA, {centre + 2 * j0, centre + 2 * j0 - 1, resizedOutTileH, pool->ptw - j0, TW, 2, TW,
                                       2, nF, T, T});
        pushPoolMax2(vtaCmdH, idEVTA, {centre, centre + 1, resizedOutTileH, pool->ptw, TW, 2, TW, 2, nF, T, T});
        // cols: pooled (i, j) takes centre column j of rows 2i + haloH + dy - 1 (i >= 1 for dy = 0 without the halo)
        //#### JO added (2026-11-04, requantize): rqPool: these passes write the requantized max to out
        if (rqPool) VTARequant(vtaCmdH, 1, 0, shift, 0, 127);
        for (uint32_t dy = 0; dy < 3; dy++) {
          uint32_t i0 = (!pool->haloH && dy == 0) ? 1 : 0, r = 2 * i0 + pool->haloH + dy - 1;
          pushPoolMax2(vtaCmdH, idEVTA, {pooled + i0 * pool->ptw, centre + r * TW, pool->pth - i0, pool->ptw,
                                         pool->ptw, 1, 2 * TW, 2, nF, P, T});
        }
        if (rqPool) VTARequant(vtaCmdH, 0, 0, 0, 0, 0);
        }   //#### JO: pool->k
      }
      }   //#### JO: half (2026-12-07, O2)
      gHalf = HalfSpec();
      //#### JO changed (2026-11-14): the output LUT pass is in the epilogue above (kind1 2)
      //#### JO added (2026-11-16, EVTA_LOAD_AHEAD): this thread's residual entries are free for the next group's LOAD
      if (resAhead && !closeOut) VTADepPush(vtaCmdH, 2, 1);
      VTADepPush(vtaCmdH, 2, 3);
    }
    if (rqConv) VTARequant(vtaCmdH, 0, 0, 0, 0, 0);   //#### JO added (2026-11-04)
    if (outOff) VTASetOutPage(vtaCmdH, 0);   //#### JO added (2026-12-12, opgOn)

    // Push operations for storing the results
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

      //uint32_t outputSramBaseAddr = accBase(threadIdx);   //#### JO: accBase (EVTA_ST_PP, 2026-12-12)
      uint32_t outputSramBaseAddr = accBase(threadIdx) + outOff;   //#### JO: + outOff (the out page, 2026-12-12)
      VTADepPop(vtaCmdH, 2, 3);

      //#### JO added (2026-12-13, sPool): each kernel's conv tile (with the halo) read by the STORE, which writes its pool
      if (pool && sPool) {
        VTASetStorePool(vtaCmdH, resizedOutTileW | resizedOutTileH << 8 | (pool->k == 3 ? 1u << 16 : 0u) |
                                     (pool->k == 3 && pool->haloW ? 1u << 17 : 0u) | (pool->k == 3 && pool->haloH ? 1u << 18 : 0u) |
                                     1u << 31);
        for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++)
          VTAStoreBuffer2D(vtaCmdH, outputSramBaseAddr + kOff(fIdx), 4, pool->out,
                           ((filterIdx * nVirtualThread + threadIdx) * nFilterinLoop + fIdx) * pool->PH * pool->PW +
                               pool->py0 * pool->PW + pool->px0,
                           pool->ptw, pool->pth, pool->PW);
        VTASetStorePool(vtaCmdH, 0);
      } else
      //#### JO added (2026-11-02): fused max pool: the pooled area, not the conv tile
      if (pool) {
        const uint32_t T = KS, P = pool->pth * pool->ptw;   //#### JO: KS (2026-11-29)
        const uint32_t pooled = outputSramBaseAddr + afterBias;   //#### JO: afterBias (2026-12-02)
        for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++)
          //#### JO changed (2026-12-11, O2): kernel f's pooled area in half f / nP, slot f % nP
          VTAStoreBuffer2D(vtaCmdH, o2 ? pooled + (fIdx / nP) * ACC_MEM_ENTRY + (fIdx % nP) * P : pooled + fIdx * P, 4, pool->out,
                           ((filterIdx * nVirtualThread + threadIdx) * nFilterinLoop + fIdx) * pool->PH * pool->PW +
                               pool->py0 * pool->PW + pool->px0,
                           pool->ptw, pool->pth, pool->PW);
      } else if (evtaConvBurst() && KS == resizedOutTileH * resizedOutTileW && outDummyW == 0 && outDummyH == 0 && sizeOutTileW == out_w &&
                 sizeOutTileW == resizedOutTileW && sizeOutTileH == resizedOutTileH) {
        //#### JO added (2026-11-10, EVTA_CONV_BURST): full-width tile, no dummy rows: each kernel's tile is one contiguous
        //#### run in DRAM and in acc, so all nFilterinLoop kernels are one STORE (a row per kernel, DRAM stride out_h x out_w)
        const uint32_t T = sizeOutTileH * out_w;
        //#### JO changed (2026-12-07, O2): one STORE per half (every other kernel)
        for (uint32_t h = 0; h < (o2 ? 2u : 1u); h++)
        VTAStoreBuffer2D(vtaCmdH, outputSramBaseAddr + h * ACC_MEM_ENTRY, 4, vta_output_buf,
                         ((filterIdx * nVirtualThread + threadIdx) * nFilterinLoop + h * nP) * out_w * out_h + outputHOffset * out_w,   //#### JO: h nP (2026-12-08)
                         T, nInHalf(h), out_w * out_h);
      } else if (outDummyW == 0) {
        for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++) {
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
          f17 ++;
#endif
          //#### JO changed (2026-11-10): storeBuffer2D (one row when contiguous, EVTA_CONV_BURST)
          storeBuffer2D(
              vtaCmdH,
              outputSramBaseAddr + kOff(fIdx), 4,   //#### JO: kOff (2026-12-07; was fIdx * KS)
              vta_output_buf,
              (filterIdx * nVirtualThread + threadIdx) * nFilterinLoop * out_w *
              out_h +
              outputHOffset * out_w + outputWOffset + fIdx * out_w * out_h,
              sizeOutTileW, sizeOutTileH, out_w);
        }
      } else {
        for (int fIdx = 0; fIdx < nFilterinLoop; fIdx++) {
          for (int hIdx = 0; hIdx < sizeOutTileH; hIdx++) {
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
          f17 ++;
#endif
            //#### JO changed (2026-11-29): + the KS gap
            //#### JO changed (2026-12-07, O2): base + kOff(fIdx) + hIdx * tile_w
            VTAStoreBuffer2D(vtaCmdH, o2 ? outputSramBaseAddr + kOff(fIdx) + hIdx * resizedOutTileW :
                                 outputSramBaseAddr + (hIdx+fIdx*sizeOutTileH) * resizedOutTileW + fIdx * outDummyH * resizedOutTileW +
                                 fIdx * (KS - resizedOutTileH * resizedOutTileW),
                             4, vta_output_buf,
                             ((filterIdx * nVirtualThread + threadIdx) * nFilterinLoop + fIdx) *
                                 out_w * out_h +
                                 (outputHOffset + hIdx) * out_w + outputWOffset,
                             sizeOutTileW, 1, out_w);
          }
        }
      }
      //#### JO added (2026-12-12, timing only, results wrong): EVTA_TIME_STORE_NOWAIT=1: the next compute does not wait for this STORE
      //#### (but the run's last one; the bound of STOREs overlapped with the next group's GEMMs)
      //#### JO changed (2026-12-14): 2: also the run's last STOREs (no token at all: the bound of hiding the STORE tail of a run
      //#### behind the next run; the next run's input LOAD may then read DRAM before the STORE wrote it)
      static const int stNoWait = getenv("EVTA_TIME_STORE_NOWAIT") ? atoi(getenv("EVTA_TIME_STORE_NOWAIT")) : 0;
      if (!(stNoWait >= 2 || (stNoWait && !closeOut))) {
      VTADepPush(vtaCmdH, 3, 2);
      //#### JO changed (2026-12-12, EVTA_ST_PP): the pop at the start of the next group that writes these entries (gAhead.st),
      //#### or below when closeOut (was: here, so the next group's first compute instruction took it)
      // VTADepPop(vtaCmdH, 3, 2);
      if (threadIdx > 0) gAhead.st[gAhead.nSt - 1].n++;
      else gAhead.st[gAhead.nSt++] = {1, par, pp, opgOn};
      }
    }
    //#### JO added (2026-12-12, EVTA_ST_PP): the run's end (or a closed group): every store token back as before
    //#### JO changed (2026-12-15, EVTA_RUN_TAIL): a run's last out page group leaves them to the next run (VTATailSet: counts,
    //#### pages and the next page; taken at the next group's start above, also if that group is still in this run)
    static const int stNoWaitT = getenv("EVTA_TIME_STORE_NOWAIT") ? atoi(getenv("EVTA_TIME_STORE_NOWAIT")) : 0;
    //bool tailKeep = closeOut && ahead && pp && opgOn && !stNoWaitT && gAhead.nSt > 0 && VTATailOn(vtaCmdH);
    //for (uint32_t i = 0; tailKeep && i < gAhead.nSt; i++)
    //  tailKeep = gAhead.st[i].pp && gAhead.st[i].opg && gAhead.st[i].n < 16;
    //#### JO changed (2026-12-16, docs/resnet50_optimization.md 5.31): also a group that does not use the out pages (depthwise, an
    //#### ALU epilogue; EVTA_RUN_TAIL_ANY=0: as before). Its STOREs read out page 0 only (outOff 0), so they are left as page 0
    //#### STOREs and the next page is 1: a next run on the out pages writes page 1 and overlaps them as it does a page run's
    //#### (its input LOAD after them, tailInp); any other next run pops them before its first instruction as before
    static const bool tailAny = !getenv("EVTA_RUN_TAIL_ANY") || atoi(getenv("EVTA_RUN_TAIL_ANY")) != 0;
    const bool tailPg = pp && opgOn;
    bool tailKeep = closeOut && ahead && (tailPg || tailAny) && !stNoWaitT && gAhead.nSt > 0 && VTATailOn(vtaCmdH);
    for (uint32_t i = 0; tailKeep && i < gAhead.nSt; i++)
      tailKeep = (!tailPg || (gAhead.st[i].pp && gAhead.st[i].opg)) && gAhead.st[i].n < 16;
    if (tailKeep) {
      uint64_t info = gAhead.nSt | (uint64_t)(tailPg ? (gAhead.par ^ 1) & 1 : 1) << 2;
      uint32_t tn = 0;
      for (uint32_t i = 0; i < gAhead.nSt; i++) {
        info |= (uint64_t)(gAhead.st[i].n | (tailPg ? gAhead.st[i].par & 1 : 0) << 4) << (3 + 5 * i);
        tn += gAhead.st[i].n;
      }
      VTATailSet(vtaCmdH, tn, info);
      gAhead.nSt = 0;
    } else
    if (closeOut) {
      for (uint32_t i = 0; i < gAhead.nSt; i++)
        for (uint32_t k = 0; k < gAhead.st[i].n; k++) VTADepPop(vtaCmdH, 3, 2);
      gAhead.nSt = 0;
    }
    if (pp) gAhead.par ^= 1;
    //#### JO added (2026-11-16, EVTA_LOAD_AHEAD): the next group's first LOADs take this group's last tokens
    gAhead.open = ahead && !closeOut;
    gAhead.inpPtr = inputSramPtr;
    if (gAhead.open && wgtAll && nGroups == 1)
      gAhead.wgt = vta_filter_buf, gAhead.wgtKey = wgtKey;
    else
      gAhead.wgt = nullptr;
  }
}


void conv_kernel_scale(uint32_t sizeOutTileH,
                 uint32_t sizeOutTileW,
                 uint32_t pad_size,
                 uint32_t stride_size,
                 uint32_t x_pad_before,
                 uint32_t x_pad_after,
                 uint32_t y_pad_before,
                 uint32_t y_pad_after,
                 uint32_t outputWOffset,
                 uint32_t outputHOffset,
                 uint32_t sizeInTileH,
                 uint32_t sizeInTileW,
                 uint32_t numInputChannel,
                 uint32_t inputHStride,
                 uint32_t inputWStride,
                 void *vta_input_buf,
                 uint32_t KN,
                 uint32_t KH,
                 uint32_t KW,
                 void *vta_filter_buf,
                 uint32_t out_h,
                 uint32_t out_w,
                 void *vta_output_buf,
                 bool relu,
                 uint8_t shift,
                 bool bias,
                 void *vta_bias_buf,
                 void *vta_mul_buf,
                 VTACommandHandle& vtaCmdH,
                 uint32_t idEVTA = 0,
                 uint32_t nVirtualThread = 1) {

  uint32_t resizedOutTileH = (sizeInTileH-KH) / stride_size + 1;
  uint32_t resizedOutTileW = (sizeInTileW-KW) / stride_size + 1;
  uint32_t resizedInTileH =  (resizedOutTileH - 1) * stride_size + KH;
  uint32_t resizedInTileW =  (resizedOutTileW - 1) * stride_size + KW;


  uint32_t ACC_MEM_ENTRY = 2048;
  uint32_t INP_MEM_ENTRY = 2048;
  uint32_t WGT_MEM_ENTRY = evtaWgtCap();   //#### JO: was 1024 (2026-12-18, "_wc512")

  uint32_t nFilterinLoop = KN / nVirtualThread / 16 ;
  nFilterinLoop = min(nFilterinLoop, ACC_MEM_ENTRY/ nVirtualThread / resizedOutTileH / resizedOutTileW);
  for(;nFilterinLoop>0;nFilterinLoop--){
    if((KN/16) % (nFilterinLoop*nVirtualThread) ==0) break;
  }
    uint32_t outDummyH = 0;
    uint32_t inDummyH = 0;
    uint32_t outDummyW = 0;
    uint32_t inDummyW = 0;

  for (uint32_t filterIdx = 0; filterIdx < KN / nFilterinLoop / nVirtualThread / 16; filterIdx++) {

    uint32_t inputSramPtr = 0;
    if (resizedOutTileH < 4) {
      outDummyH = 4 - resizedOutTileH;
      resizedOutTileH = 4;
      resizedInTileH = (resizedOutTileH - 1) * stride_size + KH;
      inDummyH = resizedInTileH - sizeInTileH;
    }

    if (resizedOutTileW < 4) {
      outDummyW = 4 - resizedOutTileW;
      resizedOutTileW = 4;
      resizedInTileW = (resizedOutTileW - 1) * stride_size + KW;
      inDummyW = resizedInTileW - sizeInTileW;
    }
    // Push operations for resetting Acc memory
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
      // acc buffer reset
      uint32_t outputSramBaseAddr = threadIdx * ACC_MEM_ENTRY / nVirtualThread;
      ResetAcc reset;
      reset.base_ = outputSramBaseAddr;
      reset.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;

      void **uopHandle_reset;

      bool isFound = false;
      for(auto resetUOpHandle : vResetUopHandle[idEVTA]){
        if(resetUOpHandle->strReset==reset){
          uopHandle_reset = resetUOpHandle->uopHandle_reset;
          isFound = true;
          break;
        }
      }
      if(!isFound){
        auto newHandle = new ResetUopHandle();
        newHandle->strReset = reset;
        uopHandle_reset = newHandle->uopHandle_reset;
        vResetUopHandle[idEVTA].push_back(newHandle);
      }

      VTAPushGEMMOp(vtaCmdH, uopHandle_reset, &reset_acc, &reset, 0);
      VTADepPush(vtaCmdH, 2, 1);
    }

    uint32_t inputWOffset = (int)(outputWOffset * stride_size - pad_size) < 0
                            ? 0
                            : outputWOffset * stride_size - pad_size;
    uint32_t inputHOffset = (int)(outputHOffset * stride_size - pad_size) < 0
                            ? 0
                            : outputHOffset * stride_size - pad_size;

    // Push operations for loading input and weight then gemming
    for (uint32_t channelIdx = 0; channelIdx < numInputChannel / 16;
         channelIdx++) {
      uint32_t src_offset = channelIdx * inputHStride * inputWStride +
                            inputHOffset * inputWStride + inputWOffset;
      uint32_t y_size =
          (inputHStride - inputHOffset + y_pad_before) < resizedInTileH
          ? inputHStride - inputHOffset
          : resizedInTileH - y_pad_before;
      uint32_t x_size =
          (inputWStride - inputWOffset + x_pad_before) < resizedInTileW
          ? inputWStride - inputWOffset
          : resizedInTileW - x_pad_before;

      uint32_t inputSramBaseAddr = 0;
      if(inputSramPtr==0){
        inputSramPtr = INP_MEM_ENTRY / 2;
        inputSramBaseAddr = inputSramPtr;
      }
      else
        inputSramPtr = 0;

      for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
        uint32_t filter_offset =
            filterIdx * nVirtualThread * nFilterinLoop * (numInputChannel / 16) * KH * KW +
            threadIdx * nFilterinLoop * (numInputChannel / 16) * KH * KW +
            channelIdx * KH * KW;

        uint32_t weightSramBaseAddr =
            threadIdx * (WGT_MEM_ENTRY / nVirtualThread);
        VTADepPop(vtaCmdH, 2, 1);
        if(threadIdx==0) {
          VTALoadBuffer2D(vtaCmdH, vta_input_buf, src_offset, x_size, y_size,
                          inputWStride, x_pad_before, y_pad_before,
                          resizedInTileW - x_pad_before - x_size,
                          resizedInTileH - y_pad_before - y_size,
                          inputSramBaseAddr, // index
                          2);                // type
        }
        VTALoadBuffer2D(vtaCmdH, vta_filter_buf, filter_offset, KH * KW,
                        nFilterinLoop, KH * KW * numInputChannel / 16, 0, 0, 0,
                        0, weightSramBaseAddr, 1);
        VTADepPush(vtaCmdH, 1, 2);
      }
      for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

        uint32_t outputSramBaseAddr =
            threadIdx * ACC_MEM_ENTRY / nVirtualThread;
        uint32_t weightSramBaseAddr =
            threadIdx * (WGT_MEM_ENTRY / nVirtualThread);
        VTADepPop(vtaCmdH, 1, 2);
        struct gemmop_mxn gemm_ctx;
        gemm_ctx.tile_size_h_ = resizedOutTileH;
        gemm_ctx.tile_size_w_ = resizedOutTileW;
        gemm_ctx.src_factor_ = resizedInTileW;
        gemm_ctx.in_tile_size_h_ = resizedInTileH;
        gemm_ctx.in_tile_size_w_ = resizedInTileW;
        gemm_ctx.kernel_h_ = KH;
        gemm_ctx.kernel_w_ = KW;
        gemm_ctx.stride_h_ = stride_size;
        gemm_ctx.stride_w_ = stride_size;
        gemm_ctx.n_kernel_ = nFilterinLoop;
        gemm_ctx.input_base_addr_ = inputSramBaseAddr;
        gemm_ctx.output_base_addr_ = outputSramBaseAddr;
        gemm_ctx.weight_base_addr_ = weightSramBaseAddr;

        void **uopHandle_gemm;

        bool isFound = false;
        for(auto gemmUOpHandle : vGemmUOpHandle[idEVTA]){
          if(gemmUOpHandle->strGemm==gemm_ctx){
            uopHandle_gemm = gemmUOpHandle->uopHandle_gemm;
            isFound = true;
            break;
          }
        }
        if(!isFound){
          auto newHandle = new GemmUOpHandle();
          newHandle->strGemm = gemm_ctx;
          uopHandle_gemm = newHandle->uopHandle_gemm;
          vGemmUOpHandle[idEVTA].push_back(newHandle);
        }

        if(KH>1)
          VTAPushGEMMOp(vtaCmdH, uopHandle_gemm, &gemmop_mxn, &gemm_ctx, 0);
        else
          VTAPushGEMMOp(vtaCmdH, uopHandle_gemm, &gemmop_1x1, &gemm_ctx, 0);
        VTADepPush(vtaCmdH, 2, 1);
      }
    }

    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
      VTADepPop(vtaCmdH, 2, 1);
    }

    // Push operations for adding bias, shifting and relu
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

      uint32_t outputSramBaseAddr = threadIdx * ACC_MEM_ENTRY / nVirtualThread;
      uint32_t inputSramBaseAddr = threadIdx * (INP_MEM_ENTRY / nVirtualThread);
      uint32_t weightSramBaseAddr =
          threadIdx * (WGT_MEM_ENTRY / nVirtualThread);
      if(bias) {
        uint32_t sram_offset = outputSramBaseAddr + resizedOutTileH *
                                                    resizedOutTileW *
                                                    nFilterinLoop;
        VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_bias_buf,
                        filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop,
                        nFilterinLoop, 1, 16 * nFilterinLoop, 0, 0, 0, 0,
                        sram_offset, // index
                        3);          // type

        AddContext add_ctx;
        add_ctx.dst_ = outputSramBaseAddr;
        add_ctx.size_ = resizedOutTileH * resizedOutTileW;
        add_ctx.src_ = sram_offset;
        add_ctx.iter_ = nFilterinLoop;


        void **uopHandle_add;

        bool isFound = false;
        for(auto addUOpHandle : vAddUOpHandle[idEVTA]){
          if(addUOpHandle->strAdd==add_ctx){
            uopHandle_add = addUOpHandle->uopHandle_add;
            isFound = true;
            break;
          }
        }
        if(!isFound){
          auto newHandle = new AddUopHandle();
          newHandle->strAdd = add_ctx;
          uopHandle_add = newHandle->uopHandle_add;
          vAddUOpHandle[idEVTA].push_back(newHandle);
        }

        VTAPushALUOp(vtaCmdH, uopHandle_add, &alu_add, &add_ctx, 0);
      }

      uint32_t sram_offset = outputSramBaseAddr + resizedOutTileH *
                                                  resizedOutTileW *
                                                  nFilterinLoop;
      VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_mul_buf,
                      filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop,
                      nFilterinLoop, 1, 16 * nFilterinLoop, 0, 0, 0, 0,
                      sram_offset, // index
                      3);          // type

      MulContext mul_ctx;
      mul_ctx.dst_ = outputSramBaseAddr;
      mul_ctx.size_ = resizedOutTileH * resizedOutTileW;
      mul_ctx.src_ = sram_offset;
      mul_ctx.iter_ = nFilterinLoop;

      void **uopHandle_mul;
      bool isFound = false;
      for(auto mulUOpHandle : vMulUopHandle[idEVTA]){
        if(mulUOpHandle->strMul==mul_ctx){
          uopHandle_mul = mulUOpHandle->uopHandle_mul;
          isFound = true;
          break;
        }
      }
      if(!isFound){
        auto newMulHandle = new MulUopHandle();
        newMulHandle->strMul = mul_ctx;
        uopHandle_mul = newMulHandle->uopHandle_mul;
        vMulUopHandle[idEVTA].push_back(newMulHandle);
      }
      VTAPushALUOp(vtaCmdH, uopHandle_mul, &alu_mul, &mul_ctx, 0);


      ShiftContext shift_ctx;
      shift_ctx.base_ = outputSramBaseAddr;
      shift_ctx.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;
      shift_ctx.shift_ = shift;

      {
        void **uopHandle_shift;

        bool isFound = false;
        for (auto shiftUOpHandle : vShiftUopHandle[idEVTA]) {
          if (shiftUOpHandle->strShift == shift_ctx) {
            uopHandle_shift = shiftUOpHandle->uopHandle_shift;
            isFound = true;
            break;
          }
        }
        if (!isFound) {
          auto newHandle = new ShiftUopHandle();
          newHandle->strShift = shift_ctx;
          uopHandle_shift = newHandle->uopHandle_shift;
          vShiftUopHandle[idEVTA].push_back(newHandle);
        }

        VTAPushALUOp(vtaCmdH, uopHandle_shift, &alu_shr, &shift_ctx, 0);
      }

      {
        if (!relu) {
          ResetAcc alu_ctx;
          alu_ctx.base_ = outputSramBaseAddr;
          alu_ctx.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;
          void **uopHandle_reset;

          bool isFound = false;
          for (auto resetUOpHandle : vMaxUopHandle[idEVTA]) {
            if (resetUOpHandle->strReset == alu_ctx) {
              uopHandle_reset = resetUOpHandle->uopHandle_reset;
              isFound = true;
              break;
            }
          }
          if (!isFound) {
            auto newHandle = new ResetUopHandle();
            newHandle->strReset = alu_ctx;
            uopHandle_reset = newHandle->uopHandle_reset;
            vMaxUopHandle[idEVTA].push_back(newHandle);
          }
          VTAPushALUOp(vtaCmdH, uopHandle_reset, &alu_max, &alu_ctx, 0);
        } else {
          ResetAcc alu_ctx;
          alu_ctx.base_ = outputSramBaseAddr;
          alu_ctx.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;
          void **uopHandle_reset;

          bool isFound = false;
          for (auto resetUOpHandle : vReluUopHandle[idEVTA]) {
            if (resetUOpHandle->strReset == alu_ctx) {
              uopHandle_reset = resetUOpHandle->uopHandle_reset;
              isFound = true;
              break;
            }
          }
          if (!isFound) {
            auto newHandle = new ResetUopHandle();
            newHandle->strReset = alu_ctx;
            uopHandle_reset = newHandle->uopHandle_reset;
            vReluUopHandle[idEVTA].push_back(newHandle);
          }
          VTAPushALUOp(vtaCmdH, uopHandle_reset, &alu_relu, &alu_ctx, 0);
        }
      }
      {
        ResetAcc alu_ctx;
        alu_ctx.base_ = outputSramBaseAddr;
        alu_ctx.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;
        void **uopHandle_reset;

        bool isFound = false;
        for (auto resetUOpHandle : vMinUopHandle[idEVTA]) {
          if (resetUOpHandle->strReset == alu_ctx) {
            uopHandle_reset = resetUOpHandle->uopHandle_reset;
            isFound = true;
            break;
          }
        }
        if (!isFound) {
          auto newHandle = new ResetUopHandle();
          newHandle->strReset = alu_ctx;
          uopHandle_reset = newHandle->uopHandle_reset;
          vMinUopHandle[idEVTA].push_back(newHandle);
        }
        VTAPushALUOp(vtaCmdH, uopHandle_reset, &alu_min, &alu_ctx, 0);
      }
      VTADepPush(vtaCmdH, 2, 3);
    }

    // Push operations for storing the results
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

      uint32_t outputSramBaseAddr = threadIdx * ACC_MEM_ENTRY / nVirtualThread;
      VTADepPop(vtaCmdH, 2, 3);

      if (outDummyW == 0) {
        for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++) {
          VTAStoreBuffer2D(
              vtaCmdH,
              outputSramBaseAddr + fIdx * resizedOutTileH * resizedOutTileW, 4,
              vta_output_buf,
              (filterIdx * nVirtualThread + threadIdx) * nFilterinLoop * out_w *
              out_h +
              outputHOffset * out_w + outputWOffset + fIdx * out_w * out_h,
              sizeOutTileW, sizeOutTileH, out_w);
        }
      } else {
        for (int fIdx = 0; fIdx < nFilterinLoop; fIdx++) {
          for (int hIdx = 0; hIdx < sizeOutTileH; hIdx++) {
            VTAStoreBuffer2D(vtaCmdH, outputSramBaseAddr + (hIdx+fIdx*sizeOutTileH) * resizedOutTileW + fIdx * outDummyH * resizedOutTileW,
                             4, vta_output_buf,
                             ((filterIdx * nVirtualThread + threadIdx) * nFilterinLoop + fIdx) *
                                 out_w * out_h +
                                 (outputHOffset + hIdx) * out_w + outputWOffset,
                             sizeOutTileW, 1, out_w);
          }
        }
      }
      VTADepPush(vtaCmdH, 3, 2);
      VTADepPop(vtaCmdH, 3, 2);
    }
  }
}


void xp_conv_kernel(uint32_t sizeOutTileH,
                 uint32_t sizeOutTileW,
                 uint32_t pad_size,
                 uint32_t stride_size,
                 uint32_t x_pad_before,
                 uint32_t x_pad_after,
                 uint32_t y_pad_before,
                 uint32_t y_pad_after,
                 uint32_t outputWOffset,
                 uint32_t outputHOffset,
                 uint32_t sizeInTileH,
                 uint32_t sizeInTileW,
                 uint32_t numInputChannel,
                 uint32_t inputHStride,
                 uint32_t inputWStride,
                 void *vta_input_buf,
                 uint32_t KN,
                 uint32_t KH,
                 uint32_t KW,
                 void *vta_filter_buf,
                 uint32_t out_h,
                 uint32_t out_w,
                 void *vta_output_buf,
                 bool relu,
                 uint8_t shift,
                 bool bias,
                 void *vta_bias_buf,
                 void *vta_mul_buf,
                 VTACommandHandle& vtaCmdH,
                 uint32_t idEVTA = 0,
                 uint32_t nVirtualThread = 1,
                 bool domul=false) {

  // Test
  uint32_t resizedOutTileH = (sizeInTileH-KH) / stride_size + 1;
  uint32_t resizedOutTileW = (sizeInTileW-KW) / stride_size + 1;
  uint32_t resizedInTileH =  (resizedOutTileH - 1) * stride_size + KH;
  uint32_t resizedInTileW =  (resizedOutTileW - 1) * stride_size + KW;


  uint32_t ACC_MEM_ENTRY = 2048;
  uint32_t INP_MEM_ENTRY = 2048;
  uint32_t WGT_MEM_ENTRY = evtaWgtCap();   //#### JO: was 1024 (2026-12-18, "_wc512")

  uint32_t nFilterinLoop = KN / nVirtualThread / 16 ;
  nFilterinLoop = min(nFilterinLoop, ACC_MEM_ENTRY/ nVirtualThread / resizedOutTileH / resizedOutTileW);
  for(;nFilterinLoop>0;nFilterinLoop--){
    if((KN/16) % (nFilterinLoop*nVirtualThread) ==0) break;
  }
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
  f7 = nFilterinLoop;
  f8 = KN / nFilterinLoop / nVirtualThread / 16;
#endif

  for (uint32_t filterIdx = 0; filterIdx < KN / nFilterinLoop / nVirtualThread / 16; filterIdx++) {
    uint32_t outDummyH = 0;
    uint32_t inDummyH = 0;
    uint32_t outDummyW = 0;
    uint32_t inDummyW = 0;

    uint32_t inputSramPtr = 0;
    if (resizedOutTileH < 4) {
      outDummyH = 4 - resizedOutTileH;
      resizedOutTileH = 4;
      resizedInTileH = (resizedOutTileH - 1) * stride_size + KH;
      inDummyH = resizedInTileH - sizeInTileH;
    }

    if (resizedOutTileW < 4) {
      outDummyW = 4 - resizedOutTileW;
      resizedOutTileW = 4;
      resizedInTileW = (resizedOutTileW - 1) * stride_size + KW;
      inDummyW = resizedInTileW - sizeInTileW;
    }
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
    if(b0==0){
      f9 = outDummyH;
      f11 = resizedOutTileH;
      f12 = resizedInTileH;
    }
    else{
      f10 = outDummyH;
      f13 = resizedOutTileH;
      f14 = resizedInTileH;
    }
#endif
    // Push operations for resetting Acc memory
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
      // acc buffer reset
      uint32_t outputSramBaseAddr = threadIdx * ACC_MEM_ENTRY / nVirtualThread;
      ResetAcc reset;
      reset.base_ = outputSramBaseAddr;
      reset.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;

      void **uopHandle_reset;

      bool isFound = false;
      for(auto resetUOpHandle : vResetUopHandle[idEVTA]){
        if(resetUOpHandle->strReset==reset){
          uopHandle_reset = resetUOpHandle->uopHandle_reset;
          isFound = true;
          break;
        }
      }
      if(!isFound){
        auto newHandle = new ResetUopHandle();
        newHandle->strReset = reset;
        uopHandle_reset = newHandle->uopHandle_reset;
        vResetUopHandle[idEVTA].push_back(newHandle);
      }

      VTAPushXPGEMMOp(vtaCmdH, uopHandle_reset, &reset_acc, &reset, 0);
      VTADepPush(vtaCmdH, 2, 1);
    }

    uint32_t inputWOffset = (int)(outputWOffset * stride_size - pad_size) < 0
                            ? 0
                            : outputWOffset * stride_size - pad_size;
    uint32_t inputHOffset = (int)(outputHOffset * stride_size - pad_size) < 0
                            ? 0
                            : outputHOffset * stride_size - pad_size;

    // Push operations for loading input and weight then gemming
    for (uint32_t channelIdx = 0; channelIdx < numInputChannel / 16;
         channelIdx++) {
      uint32_t src_offset = channelIdx * inputHStride * inputWStride +
                            inputHOffset * inputWStride + inputWOffset;
      uint32_t y_size =
          (inputHStride - inputHOffset + y_pad_before) < resizedInTileH
          ? inputHStride - inputHOffset
          : resizedInTileH - y_pad_before;
      uint32_t x_size =
          (inputWStride - inputWOffset + x_pad_before) < resizedInTileW
          ? inputWStride - inputWOffset
          : resizedInTileW - x_pad_before;

      uint32_t inputSramBaseAddr = 0;
      if(inputSramPtr==0){
        inputSramPtr = INP_MEM_ENTRY / 2;
        inputSramBaseAddr = inputSramPtr;
      }
      else
        inputSramPtr = 0;

      for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
        uint32_t filter_offset =
            filterIdx * nVirtualThread * nFilterinLoop * (numInputChannel / 16) * KH * KW +
            threadIdx * nFilterinLoop * (numInputChannel / 16) * KH * KW +
            channelIdx * KH * KW;

        uint32_t weightSramBaseAddr =
            threadIdx * (WGT_MEM_ENTRY / nVirtualThread);
        VTADepPop(vtaCmdH, 2, 1);
        if(threadIdx==0) {
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
          f15 ++;
#endif
          VTALoadBuffer2D(vtaCmdH, vta_input_buf, src_offset, x_size, y_size,
                          inputWStride, x_pad_before, y_pad_before,
                          resizedInTileW - x_pad_before - x_size,
                          resizedInTileH - y_pad_before - y_size,
                          inputSramBaseAddr, // index
                          2);                // type
        }
        VTALoadBuffer2D(vtaCmdH, vta_filter_buf, filter_offset, KH * KW,
                        nFilterinLoop, KH * KW * numInputChannel / 16, 0, 0, 0,
                        0, weightSramBaseAddr, 1);
        VTADepPush(vtaCmdH, 1, 2);
      }
      for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

        uint32_t outputSramBaseAddr =
            threadIdx * ACC_MEM_ENTRY / nVirtualThread;
        uint32_t weightSramBaseAddr =
            threadIdx * (WGT_MEM_ENTRY / nVirtualThread);
        VTADepPop(vtaCmdH, 1, 2);
        struct gemmop_mxn xp_gemm_ctx;
        xp_gemm_ctx.tile_size_h_ = resizedOutTileH;
        xp_gemm_ctx.tile_size_w_ = resizedOutTileW;
        xp_gemm_ctx.src_factor_ = resizedInTileW;
        xp_gemm_ctx.in_tile_size_h_ = resizedInTileH;
        xp_gemm_ctx.in_tile_size_w_ = resizedInTileW;
        xp_gemm_ctx.kernel_h_ = KH;
        xp_gemm_ctx.kernel_w_ = KW;
        xp_gemm_ctx.stride_h_ = stride_size;
        xp_gemm_ctx.stride_w_ = stride_size;
        xp_gemm_ctx.n_kernel_ = nFilterinLoop;
        xp_gemm_ctx.input_base_addr_ = inputSramBaseAddr;
        xp_gemm_ctx.output_base_addr_ = outputSramBaseAddr;
        xp_gemm_ctx.weight_base_addr_ = weightSramBaseAddr;

        void **uopHandle_xp_gemm;

        bool isFound = false;
        for(auto xp_gemmUOpHandle : vXPGemmUOpHandle[idEVTA]){
          if(xp_gemmUOpHandle->strGemm==xp_gemm_ctx){
            uopHandle_xp_gemm = xp_gemmUOpHandle->uopHandle_xp_gemm;
            isFound = true;
            break;
          }
        }
        if(!isFound){
          auto newHandle = new XPGemmUOpHandle();
          newHandle->strGemm = xp_gemm_ctx;
          uopHandle_xp_gemm = newHandle->uopHandle_xp_gemm;
          vXPGemmUOpHandle[idEVTA].push_back(newHandle);
        }

        if(KH>1)
          VTAPushXPGEMMOp(vtaCmdH, uopHandle_xp_gemm, &gemmop_mxn, &xp_gemm_ctx, 0);
        else
          VTAPushXPGEMMOp(vtaCmdH, uopHandle_xp_gemm, &gemmop_1x1, &xp_gemm_ctx, 0);
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
        f16 ++;
#endif

        VTADepPush(vtaCmdH, 2, 1);
      }
    }

    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
      VTADepPop(vtaCmdH, 2, 1);
    }

    // Push operations for adding bias, shifting and relu
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

      uint32_t outputSramBaseAddr = threadIdx * ACC_MEM_ENTRY / nVirtualThread;
      uint32_t inputSramBaseAddr = threadIdx * (INP_MEM_ENTRY / nVirtualThread);
      uint32_t weightSramBaseAddr =
          threadIdx * (WGT_MEM_ENTRY / nVirtualThread);

      if(domul) {
        uint32_t sram_offset = outputSramBaseAddr + resizedOutTileH *
                                                    resizedOutTileW *
                                                    nFilterinLoop;
        VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_mul_buf,
                        filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop,
                        nFilterinLoop, 1, 16 * nFilterinLoop, 0, 0, 0, 0,
                        sram_offset, // index
                        3);          // type

        MulContext mul_ctx;
        mul_ctx.dst_ = outputSramBaseAddr;
        mul_ctx.size_ = resizedOutTileH * resizedOutTileW;
        mul_ctx.src_ = sram_offset;
        mul_ctx.iter_ = nFilterinLoop;


        void **uopHandle_mul;

        bool isFound = false;
        for(auto mulUOpHandle : vMulUopHandle[idEVTA]){
          if(mulUOpHandle->strMul==mul_ctx){
            uopHandle_mul = mulUOpHandle->uopHandle_mul;
            isFound = true;
            break;
          }
        }
        if(!isFound){
          auto newMulHandle = new MulUopHandle();
          newMulHandle->strMul = mul_ctx;
          uopHandle_mul = newMulHandle->uopHandle_mul;
          vMulUopHandle[idEVTA].push_back(newMulHandle);
        }

        VTAPushALUOp(vtaCmdH, uopHandle_mul, &alu_mul, &mul_ctx, 0);
        ///////////////////////////////////////////////////////////////////////////
      }

      if(bias) {
        uint32_t sram_offset = outputSramBaseAddr + resizedOutTileH *
                                                    resizedOutTileW *
                                                    nFilterinLoop;
        VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_bias_buf,
                        filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop,
                        nFilterinLoop, 1, 16 * nFilterinLoop, 0, 0, 0, 0,
                        sram_offset, // index
                        3);          // type

        AddContext add_ctx;
        add_ctx.dst_ = outputSramBaseAddr;
        add_ctx.size_ = resizedOutTileH * resizedOutTileW;
        add_ctx.src_ = sram_offset;
        add_ctx.iter_ = nFilterinLoop;


        void **uopHandle_add;

        bool isFound = false;
        for(auto addUOpHandle : vAddUOpHandle[idEVTA]){
          if(addUOpHandle->strAdd==add_ctx){
            uopHandle_add = addUOpHandle->uopHandle_add;
            isFound = true;
            break;
          }
        }
        if(!isFound){
          auto newHandle = new AddUopHandle();
          newHandle->strAdd = add_ctx;
          uopHandle_add = newHandle->uopHandle_add;
          vAddUOpHandle[idEVTA].push_back(newHandle);
        }

        VTAPushALUOp(vtaCmdH, uopHandle_add, &alu_add, &add_ctx, 0);
      }

      ShiftContext shift_ctx;
      shift_ctx.base_ = outputSramBaseAddr;
      shift_ctx.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;
      shift_ctx.shift_ = shift;

      {
        void **uopHandle_shift;

        bool isFound = false;
        for (auto shiftUOpHandle : vShiftUopHandle[idEVTA]) {
          if (shiftUOpHandle->strShift == shift_ctx) {
            uopHandle_shift = shiftUOpHandle->uopHandle_shift;
            isFound = true;
            break;
          }
        }
        if (!isFound) {
          auto newHandle = new ShiftUopHandle();
          newHandle->strShift = shift_ctx;
          uopHandle_shift = newHandle->uopHandle_shift;
          vShiftUopHandle[idEVTA].push_back(newHandle);
        }

        VTAPushALUOp(vtaCmdH, uopHandle_shift, &alu_shr, &shift_ctx, 0);
      }
      {
        ResetAcc alu_ctx;
        alu_ctx.base_ = outputSramBaseAddr;
        alu_ctx.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;
        void **uopHandle_reset;

        bool isFound = false;
        for (auto resetUOpHandle : vMinUopHandle[idEVTA]) {
          if (resetUOpHandle->strReset == alu_ctx) {
            uopHandle_reset = resetUOpHandle->uopHandle_reset;
            isFound = true;
            break;
          }
        }
        if (!isFound) {
          auto newHandle = new ResetUopHandle();
          newHandle->strReset = alu_ctx;
          uopHandle_reset = newHandle->uopHandle_reset;
          vMinUopHandle[idEVTA].push_back(newHandle);
        }
        VTAPushALUOp(vtaCmdH, uopHandle_reset, &alu_min, &alu_ctx, 0);
      }
      VTADepPush(vtaCmdH, 2, 3);
    }

    // Push operations for storing the results
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

      uint32_t outputSramBaseAddr = threadIdx * ACC_MEM_ENTRY / nVirtualThread;
      VTADepPop(vtaCmdH, 2, 3);

      if (outDummyW == 0) {
        for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++) {
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
          f17 ++;
#endif
          VTAStoreBuffer2D(
              vtaCmdH,
              outputSramBaseAddr + fIdx * resizedOutTileH * resizedOutTileW, 4,
              vta_output_buf,
              (filterIdx * nVirtualThread + threadIdx) * nFilterinLoop * out_w *
              out_h +
              outputHOffset * out_w + outputWOffset + fIdx * out_w * out_h,
              sizeOutTileW, sizeOutTileH, out_w);
        }
      } else {
        for (int hIdx = 0; hIdx < sizeOutTileH * nFilterinLoop; hIdx++) {
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
          f17 ++;
#endif
          VTAStoreBuffer2D(vtaCmdH, outputSramBaseAddr + hIdx * resizedOutTileW,
                           4, vta_output_buf,
                           (filterIdx * nVirtualThread + threadIdx) *
                           nFilterinLoop * out_w * out_h +
                           (outputHOffset + hIdx) * out_w + outputWOffset,
                           sizeOutTileW, 1, out_w);
        }
      }
      VTADepPush(vtaCmdH, 3, 2);
      VTADepPop(vtaCmdH, 3, 2);
    }
  }
}

void xp_conv_kernel_scale(uint32_t sizeOutTileH,
                 uint32_t sizeOutTileW,
                 uint32_t pad_size,
                 uint32_t stride_size,
                 uint32_t x_pad_before,
                 uint32_t x_pad_after,
                 uint32_t y_pad_before,
                 uint32_t y_pad_after,
                 uint32_t outputWOffset,
                 uint32_t outputHOffset,
                 uint32_t sizeInTileH,
                 uint32_t sizeInTileW,
                 uint32_t numInputChannel,
                 uint32_t inputHStride,
                 uint32_t inputWStride,
                 void *vta_input_buf,
                 uint32_t KN,
                 uint32_t KH,
                 uint32_t KW,
                 void *vta_filter_buf,
                 uint32_t out_h,
                 uint32_t out_w,
                 void *vta_output_buf,
                 bool relu,
                 uint8_t shift,
                 bool bias,
                 void *vta_bias_buf,
                 void *vta_mul_buf,
                 VTACommandHandle& vtaCmdH,
                 uint32_t idEVTA = 0,
                 uint32_t nVirtualThread = 1,
                 bool domul=true) {

  // Test
  uint32_t resizedOutTileH = (sizeInTileH-KH) / stride_size + 1;
  uint32_t resizedOutTileW = (sizeInTileW-KW) / stride_size + 1;
  uint32_t resizedInTileH =  (resizedOutTileH - 1) * stride_size + KH;
  uint32_t resizedInTileW =  (resizedOutTileW - 1) * stride_size + KW;


  uint32_t ACC_MEM_ENTRY = 2048;
  uint32_t INP_MEM_ENTRY = 2048;
  uint32_t WGT_MEM_ENTRY = evtaWgtCap();   //#### JO: was 1024 (2026-12-18, "_wc512")

  uint32_t nFilterinLoop = KN / nVirtualThread / 16 ;
  nFilterinLoop = min(nFilterinLoop, ACC_MEM_ENTRY/ nVirtualThread / resizedOutTileH / resizedOutTileW);
  for(;nFilterinLoop>0;nFilterinLoop--){
    if((KN/16) % (nFilterinLoop*nVirtualThread) ==0) break;
  }
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
  f7 = nFilterinLoop;
  f8 = KN / nFilterinLoop / nVirtualThread / 16;
#endif

  for (uint32_t filterIdx = 0; filterIdx < KN / nFilterinLoop / nVirtualThread / 16; filterIdx++) {
    uint32_t outDummyH = 0;
    uint32_t inDummyH = 0;
    uint32_t outDummyW = 0;
    uint32_t inDummyW = 0;

    uint32_t inputSramPtr = 0;
    if (resizedOutTileH < 4) {
      outDummyH = 4 - resizedOutTileH;
      resizedOutTileH = 4;
      resizedInTileH = (resizedOutTileH - 1) * stride_size + KH;
      inDummyH = resizedInTileH - sizeInTileH;
    }

    if (resizedOutTileW < 4) {
      outDummyW = 4 - resizedOutTileW;
      resizedOutTileW = 4;
      resizedInTileW = (resizedOutTileW - 1) * stride_size + KW;
      inDummyW = resizedInTileW - sizeInTileW;
    }
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
    if(b0==0){
      f9 = outDummyH;
      f11 = resizedOutTileH;
      f12 = resizedInTileH;
    }
    else{
      f10 = outDummyH;
      f13 = resizedOutTileH;
      f14 = resizedInTileH;
    }
#endif
    // Push operations for resetting Acc memory
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
      // acc buffer reset
      uint32_t outputSramBaseAddr = threadIdx * ACC_MEM_ENTRY / nVirtualThread;
      ResetAcc reset;
      reset.base_ = outputSramBaseAddr;
      reset.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;

      void **uopHandle_reset;

      bool isFound = false;
      for(auto resetUOpHandle : vResetUopHandle[idEVTA]){
        if(resetUOpHandle->strReset==reset){
          uopHandle_reset = resetUOpHandle->uopHandle_reset;
          isFound = true;
          break;
        }
      }
      if(!isFound){
        auto newHandle = new ResetUopHandle();
        newHandle->strReset = reset;
        uopHandle_reset = newHandle->uopHandle_reset;
        vResetUopHandle[idEVTA].push_back(newHandle);
      }

      VTAPushXPGEMMOp(vtaCmdH, uopHandle_reset, &reset_acc, &reset, 0);
      VTADepPush(vtaCmdH, 2, 1);
    }

    uint32_t inputWOffset = (int)(outputWOffset * stride_size - pad_size) < 0
                            ? 0
                            : outputWOffset * stride_size - pad_size;
    uint32_t inputHOffset = (int)(outputHOffset * stride_size - pad_size) < 0
                            ? 0
                            : outputHOffset * stride_size - pad_size;

    // Push operations for loading input and weight then gemming
    for (uint32_t channelIdx = 0; channelIdx < numInputChannel / 16;
         channelIdx++) {
      uint32_t src_offset = channelIdx * inputHStride * inputWStride +
                            inputHOffset * inputWStride + inputWOffset;
      uint32_t y_size =
          (inputHStride - inputHOffset + y_pad_before) < resizedInTileH
          ? inputHStride - inputHOffset
          : resizedInTileH - y_pad_before;
      uint32_t x_size =
          (inputWStride - inputWOffset + x_pad_before) < resizedInTileW
          ? inputWStride - inputWOffset
          : resizedInTileW - x_pad_before;

      uint32_t inputSramBaseAddr = 0;
      if(inputSramPtr==0){
        inputSramPtr = INP_MEM_ENTRY / 2;
        inputSramBaseAddr = inputSramPtr;
      }
      else
        inputSramPtr = 0;

      for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
        uint32_t filter_offset =
            filterIdx * nVirtualThread * nFilterinLoop * (numInputChannel / 16) * KH * KW +
            threadIdx * nFilterinLoop * (numInputChannel / 16) * KH * KW +
            channelIdx * KH * KW;

        uint32_t weightSramBaseAddr =
            threadIdx * (WGT_MEM_ENTRY / nVirtualThread);
        VTADepPop(vtaCmdH, 2, 1);
        if(threadIdx==0) {
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
          f15 ++;
#endif
          VTALoadBuffer2D(vtaCmdH, vta_input_buf, src_offset, x_size, y_size,
                          inputWStride, x_pad_before, y_pad_before,
                          resizedInTileW - x_pad_before - x_size,
                          resizedInTileH - y_pad_before - y_size,
                          inputSramBaseAddr, // index
                          2);                // type
        }
        VTALoadBuffer2D(vtaCmdH, vta_filter_buf, filter_offset, KH * KW,
                        nFilterinLoop, KH * KW * numInputChannel / 16, 0, 0, 0,
                        0, weightSramBaseAddr, 1);
        VTADepPush(vtaCmdH, 1, 2);
      }
      for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

        uint32_t outputSramBaseAddr =
            threadIdx * ACC_MEM_ENTRY / nVirtualThread;
        uint32_t weightSramBaseAddr =
            threadIdx * (WGT_MEM_ENTRY / nVirtualThread);
        VTADepPop(vtaCmdH, 1, 2);
        struct gemmop_mxn xp_gemm_ctx;
        xp_gemm_ctx.tile_size_h_ = resizedOutTileH;
        xp_gemm_ctx.tile_size_w_ = resizedOutTileW;
        xp_gemm_ctx.src_factor_ = resizedInTileW;
        xp_gemm_ctx.in_tile_size_h_ = resizedInTileH;
        xp_gemm_ctx.in_tile_size_w_ = resizedInTileW;
        xp_gemm_ctx.kernel_h_ = KH;
        xp_gemm_ctx.kernel_w_ = KW;
        xp_gemm_ctx.stride_h_ = stride_size;
        xp_gemm_ctx.stride_w_ = stride_size;
        xp_gemm_ctx.n_kernel_ = nFilterinLoop;
        xp_gemm_ctx.input_base_addr_ = inputSramBaseAddr;
        xp_gemm_ctx.output_base_addr_ = outputSramBaseAddr;
        xp_gemm_ctx.weight_base_addr_ = weightSramBaseAddr;

        void **uopHandle_xp_gemm;

        bool isFound = false;
        for(auto xp_gemmUOpHandle : vXPGemmUOpHandle[idEVTA]){
          if(xp_gemmUOpHandle->strGemm==xp_gemm_ctx){
            uopHandle_xp_gemm = xp_gemmUOpHandle->uopHandle_xp_gemm;
            isFound = true;
            break;
          }
        }
        if(!isFound){
          auto newHandle = new XPGemmUOpHandle();
          newHandle->strGemm = xp_gemm_ctx;
          uopHandle_xp_gemm = newHandle->uopHandle_xp_gemm;
          vXPGemmUOpHandle[idEVTA].push_back(newHandle);
        }

        if(KH>1)
          VTAPushXPGEMMOp(vtaCmdH, uopHandle_xp_gemm, &gemmop_mxn, &xp_gemm_ctx, 0);
        else
          VTAPushXPGEMMOp(vtaCmdH, uopHandle_xp_gemm, &gemmop_1x1, &xp_gemm_ctx, 0);
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
        f16 ++;
#endif

        VTADepPush(vtaCmdH, 2, 1);
      }
    }

    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {
      VTADepPop(vtaCmdH, 2, 1);
    }

    // Push operations for adding bias, shifting and relu
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

      uint32_t outputSramBaseAddr = threadIdx * ACC_MEM_ENTRY / nVirtualThread;
      uint32_t inputSramBaseAddr = threadIdx * (INP_MEM_ENTRY / nVirtualThread);
      uint32_t weightSramBaseAddr =
          threadIdx * (WGT_MEM_ENTRY / nVirtualThread);

      if(bias) {
        uint32_t sram_offset = outputSramBaseAddr + resizedOutTileH *
                                                    resizedOutTileW *
                                                    nFilterinLoop;
        VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_bias_buf,
                        filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop,
                        nFilterinLoop, 1, 16 * nFilterinLoop, 0, 0, 0, 0,
                        sram_offset, // index
                        3);          // type

        AddContext add_ctx;
        add_ctx.dst_ = outputSramBaseAddr;
        add_ctx.size_ = resizedOutTileH * resizedOutTileW;
        add_ctx.src_ = sram_offset;
        add_ctx.iter_ = nFilterinLoop;


        void **uopHandle_add;

        bool isFound = false;
        for(auto addUOpHandle : vAddUOpHandle[idEVTA]){
          if(addUOpHandle->strAdd==add_ctx){
            uopHandle_add = addUOpHandle->uopHandle_add;
            isFound = true;
            break;
          }
        }
        if(!isFound){
          auto newHandle = new AddUopHandle();
          newHandle->strAdd = add_ctx;
          uopHandle_add = newHandle->uopHandle_add;
          vAddUOpHandle[idEVTA].push_back(newHandle);
        }

        VTAPushALUOp(vtaCmdH, uopHandle_add, &alu_add, &add_ctx, 0);
      }

      if(domul) {
        uint32_t sram_offset = outputSramBaseAddr + resizedOutTileH *
                                                    resizedOutTileW *
                                                    nFilterinLoop;
        VTALoadBuffer2D(vtaCmdH, (int32_t *)vta_mul_buf,
                        filterIdx * nVirtualThread * nFilterinLoop + threadIdx * nFilterinLoop,
                        nFilterinLoop, 1, 16 * nFilterinLoop, 0, 0, 0, 0,
                        sram_offset, // index
                        3);          // type

        MulContext mul_ctx;
        mul_ctx.dst_ = outputSramBaseAddr;
        mul_ctx.size_ = resizedOutTileH * resizedOutTileW;
        mul_ctx.src_ = sram_offset;
        mul_ctx.iter_ = nFilterinLoop;


        void **uopHandle_mul;

        bool isFound = false;
        for(auto mulUOpHandle : vMulUopHandle[idEVTA]){
          if(mulUOpHandle->strMul==mul_ctx){
            uopHandle_mul = mulUOpHandle->uopHandle_mul;
            isFound = true;
            break;
          }
        }
        if(!isFound){
          auto newMulHandle = new MulUopHandle();
          newMulHandle->strMul = mul_ctx;
          uopHandle_mul = newMulHandle->uopHandle_mul;
          vMulUopHandle[idEVTA].push_back(newMulHandle);
        }

        VTAPushALUOp(vtaCmdH, uopHandle_mul, &alu_mul, &mul_ctx, 0);
        ///////////////////////////////////////////////////////////////////////////
      }



      ShiftContext shift_ctx;
      shift_ctx.base_ = outputSramBaseAddr;
      shift_ctx.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;
      shift_ctx.shift_ = shift;

      {
        void **uopHandle_shift;

        bool isFound = false;
        for (auto shiftUOpHandle : vShiftUopHandle[idEVTA]) {
          if (shiftUOpHandle->strShift == shift_ctx) {
            uopHandle_shift = shiftUOpHandle->uopHandle_shift;
            isFound = true;
            break;
          }
        }
        if (!isFound) {
          auto newHandle = new ShiftUopHandle();
          newHandle->strShift = shift_ctx;
          uopHandle_shift = newHandle->uopHandle_shift;
          vShiftUopHandle[idEVTA].push_back(newHandle);
        }

        VTAPushALUOp(vtaCmdH, uopHandle_shift, &alu_shr, &shift_ctx, 0);
      }
      {
        ResetAcc alu_ctx;
        alu_ctx.base_ = outputSramBaseAddr;
        alu_ctx.size_ = resizedOutTileH * resizedOutTileW * nFilterinLoop;
        void **uopHandle_reset;

        bool isFound = false;
        for (auto resetUOpHandle : vMinUopHandle[idEVTA]) {
          if (resetUOpHandle->strReset == alu_ctx) {
            uopHandle_reset = resetUOpHandle->uopHandle_reset;
            isFound = true;
            break;
          }
        }
        if (!isFound) {
          auto newHandle = new ResetUopHandle();
          newHandle->strReset = alu_ctx;
          uopHandle_reset = newHandle->uopHandle_reset;
          vMinUopHandle[idEVTA].push_back(newHandle);
        }
        VTAPushALUOp(vtaCmdH, uopHandle_reset, &alu_min, &alu_ctx, 0);
      }
      VTADepPush(vtaCmdH, 2, 3);
    }

    // Push operations for storing the results
    for (uint32_t threadIdx = 0; threadIdx < nVirtualThread; threadIdx++) {

      uint32_t outputSramBaseAddr = threadIdx * ACC_MEM_ENTRY / nVirtualThread;
      VTADepPop(vtaCmdH, 2, 3);

      if (outDummyW == 0) {
        for (uint32_t fIdx = 0; fIdx < nFilterinLoop; fIdx++) {
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
          f17 ++;
#endif
          VTAStoreBuffer2D(
              vtaCmdH,
              outputSramBaseAddr + fIdx * resizedOutTileH * resizedOutTileW, 4,
              vta_output_buf,
              (filterIdx * nVirtualThread + threadIdx) * nFilterinLoop * out_w *
              out_h +
              outputHOffset * out_w + outputWOffset + fIdx * out_w * out_h,
              sizeOutTileW, sizeOutTileH, out_w);
        }
      } else {
        for (int hIdx = 0; hIdx < sizeOutTileH * nFilterinLoop; hIdx++) {
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
          f17 ++;
#endif
          VTAStoreBuffer2D(vtaCmdH, outputSramBaseAddr + hIdx * resizedOutTileW,
                           4, vta_output_buf,
                           (filterIdx * nVirtualThread + threadIdx) *
                           nFilterinLoop * out_w * out_h +
                           (outputHOffset + hIdx) * out_w + outputWOffset,
                           sizeOutTileW, 1, out_w);
        }
      }
      VTADepPush(vtaCmdH, 3, 2);
      VTADepPop(vtaCmdH, 3, 2);
    }
  }
}

int convolution(int8_t* input, int8_t *kernel, int8_t *output, int N, int H, int W, int C, int KN, int KH, int KW, int pad_size,
                int stride_size, bool doRelu, bool doBias, uint8_t shift, int out_h, int out_w, int tile_h, int tile_w, uint32_t idEVTA) {
  uint32_t nVirtualThread = 1;


  int8_t *IN_NHWC = input;


  //transpose input NHWC -> NCHW
  int8_t *IN_NCHW = (int8_t *)malloc(N*C*H*W);
  for (int n = 0; n < N; n++) {
    for (int h = 0; h < H; h++) {
      for (int w = 0; w < W; w++) {
        for (int c = 0; c < C; c++) {
          *(IN_NCHW + n*C*H*W + c*H*W + h*W + w)=*(IN_NHWC + n*H*W*C + h*W*C + w*C + c);
        }
      }
    }
  }

  // reshape input NCHW -> N{C//16}16HW
  int8_t *in_NC_16HW = IN_NCHW;

  //transpose input N{C//16}16HW -> N{C//16}HW16
  int8_t *in_NC_HW16 = (int8_t *)malloc(N * (C / 16) * H * W * 16);
  for (int n = 0; n < N; n++) {
    for (int c_ = 0; c_ < C / 16; c_++) {
      for (int h = 0; h < H; h++) {
        for (int w = 0; w < W; w++) {
          for (int c = 0; c < 16; c++) {
            *(in_NC_HW16 + n*(C/16)*H*W*16 + c_*H*W*16 + h*W*16 + w*16 + c) =
                *(in_NC_16HW + n*(C/16)*16*H*W + c_*16*H*W + c*H*W + h*W + w);
          }
        }
      }
    }
  }

  // filter NHWC
  int8_t *filter_NHWC = kernel;

  // reshape filter NHWC -> {N//16}16HW{C//16}16
  assert(KN % 16 == 0);

  int8_t* filter_N_16HWC_16 = filter_NHWC;

  // transpose filter {N//16}16HW{C//16}16 =>  {N//16}{C//16}HW1616
  int8_t* filter_N_C_HW1616 = (int8_t*) malloc ((KN / 16) *(C / 16)*KH*KW*16*16);
  for (int n_ = 0; n_ < KN / 16; n_++) {
    for (int c_ = 0; c_ < C / 16; c_++) {
      for (int h = 0; h < KH; h++) {
        for (int w = 0; w < KW; w++) {
          for (int n = 0; n < 16; n++) {
            for (int c = 0; c < 16; c++) {
              *(filter_N_C_HW1616 + n_*(C/16)*KH*KW*16*16 + c_ *KH*KW*16*16 + h*KW*16*16 + w*16*16 + n*16 + c) =
                  *(filter_N_16HWC_16 + n_*16*KH*KW*C + n*KH*KW*C + h*KW*C + w*C + c_*16 + c);
            }
          }
        }
      }
    }
  }
  int32_t *bias;
  if(doBias) {
    auto locBias = KN * KW * KH * C;
    assert(locBias % 4 == 0);
    locBias /= 4;

    bias = (int32_t *) kernel + locBias;
  }
  int8_t *out_VTA = (int8_t *) malloc(out_h * out_w * KN);



  // VTA DRAM alloc
  // vta's input buffer, as the same size of in_NC_HW16[N][C/16][H][W][16];
  void *vta_input_buf = VTABufferAlloc(N * C * H * W);
  // vta's filter buffer, as the same size of filter_N_C_HW1616[KN/16][C/16][KH][KW][16][16];
  void *vta_filter_buf = VTABufferAlloc(KN * KH * KW * C);
  void *vta_output_buf = VTABufferAlloc(out_h * out_w * KN);
  void *vta_bias_buf;
  if(doBias) {
    vta_bias_buf = VTABufferAlloc(KN * 4);
  }
  // VTA Buffer copy
  VTABufferCopy(in_NC_HW16, 0, vta_input_buf, 0, N * C * H * W, 1);
  VTABufferCopy(filter_N_C_HW1616, 0, vta_filter_buf, 0, KN * KH * KW * C, 1);

  if(doBias) {
    VTABufferCopy(bias, 0, vta_bias_buf, 0, KN * 4, 1);
  }

  uint32_t nTileW, nTileH;
  uint32_t sizeOutTileW = tile_w;
  uint32_t sizeOutTileH = tile_h;

  uint32_t sizeInTileW = (sizeOutTileW - 1) * stride_size + KW;
  uint32_t sizeInTileH = (sizeOutTileH - 1) * stride_size + KH;

  int isRemainTileW = (out_w % sizeOutTileW) ? 1 : 0;
  int isRemainTileH = (out_h % sizeOutTileH) ? 1 : 0;
  nTileW = out_w / sizeOutTileW + isRemainTileW;
  nTileH = out_h / sizeOutTileH + isRemainTileH;


  VTACommandHandle vtaCmdH{nullptr};
  vtaCmdH = VTATLSCommandHandle(idEVTA);
  //VTASetDebugMode(vtaCmdH, VTA_DEBUG_DUMP_INSN | VTA_DEBUG_DUMP_UOP);
  VTASetDebugMode(vtaCmdH, 0);

  for (int tileH = 0; tileH < nTileH; tileH++) {
    for (int tileW = 0; tileW < nTileW; tileW++) {
      uint32_t x_pad_before = tileW == 0 ? pad_size : 0;
      uint32_t x_pad_after = tileW == (nTileW - 1) ? pad_size : 0;
      uint32_t y_pad_before = tileH == 0 ? pad_size : 0;
      uint32_t y_pad_after = tileH == (nTileH - 1) ? pad_size : 0;
      uint32_t outputWOffset = tileW * sizeOutTileW;
      uint32_t outputHOffset = tileH * sizeOutTileH;

      uint32_t resizedOutTileH = sizeOutTileH;
      uint32_t resizedInTileH = sizeInTileH;
      if (tileH == nTileH-1) {
        resizedOutTileH = out_h - tileH * sizeOutTileH;
        resizedInTileH = (resizedOutTileH -1) * stride_size + KH;
      }

      if ((tileW != nTileW - 1)) {
        conv_kernel(resizedOutTileH,
                    sizeOutTileW,
                    pad_size,
                    stride_size,
                    x_pad_before,
                    x_pad_after,
                    y_pad_before,
                    y_pad_after,
                    outputWOffset,
                    outputHOffset,
                    resizedInTileH,
                    sizeInTileW,
                    C,
                    H,
                    W,
                    vta_input_buf,
                    KN,
                    KH,
                    KW,
                    vta_filter_buf,
                    out_h,
                    out_w,
                    vta_output_buf,
                    doRelu,
                    shift,
                    doBias,
                    doBias ? biasRep4(vta_bias_buf, KN) : vta_bias_buf,   //#### JO: biasRep4 (2026-12-02)
                    vtaCmdH,
                    idEVTA,
                    nVirtualThread
        );
      } else {
        uint32_t sizeOutTileBoundaryW = out_w - tileW * sizeOutTileW;
        uint32_t sizeInTileBoundaryW = (sizeOutTileBoundaryW - 1) * stride_size + KW ;

        conv_kernel(resizedOutTileH,
                    sizeOutTileBoundaryW,
                    pad_size,
                    stride_size,
                    x_pad_before,
                    x_pad_after,
                    y_pad_before,
                    y_pad_after,
                    outputWOffset,
                    outputHOffset,
                    resizedInTileH,
                    sizeInTileBoundaryW,
                    C,
                    H,
                    W,
                    vta_input_buf,
                    KN,
                    KH,
                    KW,
                    vta_filter_buf,
                    out_h,
                    out_w,
                    vta_output_buf,
                    doRelu,
                    shift,
                    doBias,
                    doBias ? biasRep4(vta_bias_buf, KN) : vta_bias_buf,   //#### JO: biasRep4 (2026-12-02)
                    vtaCmdH,
                    idEVTA,
                    nVirtualThread
        );

      }
    }
  }
  VTASynchronize(vtaCmdH, 1 << 31);


  VTABufferCopy(vta_output_buf, 0, out_VTA, 0, out_h * out_w * KN, 2);


#ifdef VTA_DEBUG_MODE

  int8_t* dbg_input = (int8_t* )VTABufferGetVirtAddr(vta_input_buf);
  int8_t* dbg_kernel = (int8_t* )VTABufferGetVirtAddr(vta_filter_buf);
  int8_t* dbg_bias = (int8_t* )VTABufferGetVirtAddr(vta_bias_buf);

  {
    std::ofstream fos("input.bin", std::ios::binary);
    int16_t data16 = 0;
    for (size_t i = 0, e = N * C * H * W; i < e; i++) {
      auto data = dbg_input[i];
      if (i % 2 == 0) {
        data16 = 0xff & data;
      } else {
        data16 = data16 | data << 8;
        fos.write((const char *)&data16, 2);
      }
    }
    fos.close();
  }

  {
    std::ofstream fos("kernel.bin", std::ios::binary);
    int16_t data16 = 0;
    for (size_t i = 0, e = KN * KH * KW * C; i < e; i++) {
      auto data = dbg_kernel[i];
      if (i % 2 == 0) {
        data16 = 0xff & data;
      } else {
        data16 = data16 | data << 8;
        fos.write((const char *)&data16, 2);
      }
    }
    fos.close();
  }


  {
    if(doBias) {
      std::ofstream fos("bias.bin", std::ios::binary);
      int16_t data16 = 0;
      for (size_t i = 0, e = KN * 4; i < e; i++) {
        auto data = dbg_bias[i];
        if (i % 2 == 0) {
          data16 = 0xff & data;
        } else {
          data16 = data16 | data << 8;
          fos.write((const char *)&data16, 2);
        }
      }
      fos.close();
    }
  }

  int8_t *transposed_output = (int8_t *)malloc(KN * out_h * out_w);
  transpose_vtaio2nhwc((int8_t *)VTABufferGetVirtAddr(vta_output_buf),
                       transposed_output, N, out_h, out_w, KN);

  {
    std::ofstream fos("output.bin", std::ios::binary);
    int16_t data16 = 0;
    for (size_t i = 0, e = out_h * out_w * KN; i < e; i++) {
      auto data = transposed_output[i];
      if (i % 2 == 0) {
        data16 = 0xff & data;
      } else {
        data16 = data16 | data << 8;
        fos.write((const char *)&data16, 2);
      }
    }
    fos.close();
  }

#ifndef VTA_RUN_ON_AARCH64
  float nonvtascale = 1.0;
  for (int i = 0; i < shift; i++) {
    nonvtascale *= 2;
  }
  int8_t *temp_output = (int8_t *)malloc(out_h * out_w * KN);
  int8_t *nhwc_input = (int8_t *)malloc( N * C * H * W);
  int8_t *nhwc_weight = (int8_t *)malloc(  KN * KH * KW * C);
  transpose_vtaio2nhwc(dbg_input, nhwc_input, N, H, W, C);
  transpose_vtak2nhwc(dbg_kernel, nhwc_weight, KN, KH, KW, C);

  cpuvtaconvolution(nhwc_input, 1.0, 0,
                    nhwc_weight, 1.0, 0,
                    dbg_bias, 1.0, 0,
                    temp_output, nonvtascale, 0, N, H, W, C, KN, KH, KW,
                    pad_size, stride_size, 1, 1, doRelu, doBias, out_h, out_w);
  {
    {
      std::ofstream fos("output2.bin", std::ios::binary);
      int16_t data16 = 0;
      for (size_t i = 0, e = out_h * out_w * KN; i < e; i++) {
        auto data = temp_output[i];
        if (i % 2 == 0) {
          data16 = 0xff & data;
        } else {
          data16 = data16 | data << 8;
          fos.write((const char *)&data16, 2);
        }
      }
      fos.close();
    }
  }
  for(int h=0; h<out_h; h++){
    for(int w=0; w<out_w; w++){
      for(int c=0; c<KN; c++){
        uint32_t pos = h*out_w*KN + w*KN + c;
        assert(temp_output[pos]==transposed_output[pos]);
      }
    }
  }

  free(temp_output);
  free(nhwc_input);
  free(nhwc_weight);
#endif
  free(transposed_output);
#endif

  // end case
  VTABufferFree(vta_input_buf);
  VTABufferFree(vta_output_buf);
  VTABufferFree(vta_filter_buf);
  if(doBias) {
    VTABufferFree(vta_bias_buf);
  }








  for (int b = 0; b < N; b++) {
    for (int f = 0; f < KN; f++) {
      for (int i = 0; i < out_h; i++) {    //h
        for (int j = 0; j < out_w; j++) {    //w

          int out_ch = f / 16;
          int oo = f % 16;
          auto value =*(out_VTA + (out_ch * out_h * out_w * 16 + i * out_w * 16 + j * 16 + oo));
          *(output + b * out_h * out_w * KN + i * out_w * KN + j * KN + f) = value;
        }
      }
    }
  }

  free(out_VTA);

  free(IN_NCHW);
  free(in_NC_HW16);
  free(filter_N_C_HW1616);

  VTARuntimeShutdown(idEVTA);

  vGemmUOpHandle[idEVTA].clear();
  vAddUOpHandle[idEVTA].clear();
  vResetUopHandle[idEVTA].clear();
  vReluUopHandle[idEVTA].clear();
  vMaxUopHandle[idEVTA].clear();
  vMinUopHandle[idEVTA].clear();
  vShiftUopHandle[idEVTA].clear();
  vBiasResetUopHandle[idEVTA].clear();   //#### JO added (2026-11-04)
  return 0;
}

int convolution_wo_tr_wo_ch(int8_t* input, int8_t *kernel, int32_t *bias, int8_t *output, int N, int H, int W, int C, int KN, int KH, int KW, int pad_size,
                            int stride_size, bool doRelu, bool doBias, uint8_t shift, int out_h, int out_w, uint32_t idEVTA) {

  int tileWSize = 14;
  int tileHSize = 14;
  int nVirtualThread = 1;
  int8_t *in_NC_HW16 = input;
  int8_t *filter_N_C_HW1616 = kernel;
#ifdef VTA_DEBUG_MODE
  clock_t conv_stage0_start = clock();
#endif


  void *vta_input_buf = VTABufferAlloc(N * C * H * W);
  // vta's filter buffer, as the same size of filter_N_C_HW1616[KN/16][C/16][KH][KW][16][16];
  void *vta_filter_buf = VTABufferAlloc(KN * KH * KW * C);
  void *vta_output_buf = VTABufferAlloc(out_h * out_w * KN);
  void *vta_bias_buf;
  if(doBias) {
    vta_bias_buf = VTABufferAlloc(KN * 4);
  }
  VTABufferCopy(input, 0, vta_input_buf, 0, N * C * H * W, 1);
  VTABufferCopy(kernel, 0, vta_filter_buf, 0, KN * KH * KW * C, 1);

  if(doBias) {
    VTABufferCopy(bias, 0, vta_bias_buf, 0, KN * 4, 1);
  }


#ifdef VTA_DEBUG_MODE
  int8_t *dbg_input = (int8_t *)VTABufferGetVirtAddr(vta_input_buf);
  int8_t *dbg_kernel = (int8_t *)VTABufferGetVirtAddr(vta_filter_buf);
  int8_t *dbg_bias = (int8_t *)VTABufferGetVirtAddr(vta_bias_buf);

  {
    std::ofstream fos("input.bin", std::ios::binary);
    int16_t data16 = 0;
    for (size_t i = 0, e = N * C * H * W; i < e; i++) {
      auto data = dbg_input[i];
      if (i % 2 == 0) {
        data16 = 0xff & data;
      } else {
        data16 = data16 | data << 8;
        fos.write((const char *)&data16, 2);
      }
    }
    fos.close();
  }

  {
    std::ofstream fos("kernel.bin", std::ios::binary);
    int16_t data16 = 0;
    for (size_t i = 0, e = KN * KH * KW * C; i < e; i++) {
      auto data = dbg_kernel[i];
      if (i % 2 == 0) {
        data16 = 0xff & data;
      } else {
        data16 = data16 | data << 8;
        fos.write((const char *)&data16, 2);
      }
    }
    fos.close();
  }

  {
    if (doBias) {
      std::ofstream fos("bias.bin", std::ios::binary);
      int16_t data16 = 0;
      for (size_t i = 0, e = KN * 4; i < e; i++) {
        auto data = dbg_bias[i];
        if (i % 2 == 0) {
          data16 = 0xff & data;
        } else {
          data16 = data16 | data << 8;
          fos.write((const char *)&data16, 2);
        }
      }
      fos.close();
    }
  }

  clock_t conv_stage0_end = clock();
#endif
  uint32_t nTileW, nTileH;
  uint32_t sizeOutTileW = tileWSize;
  uint32_t sizeOutTileH = tileHSize;

  uint32_t sizeInTileW = (sizeOutTileW - 1) * stride_size + KW;
  uint32_t sizeInTileH = (sizeOutTileH - 1) * stride_size + KH;

  int isRemainTileW = (out_w % sizeOutTileW) ? 1 : 0;
  int isRemainTileH = (out_h % sizeOutTileH) ? 1 : 0;
  nTileW = out_w / sizeOutTileW + isRemainTileW;
  nTileH = out_h / sizeOutTileH + isRemainTileH;

  VTACommandHandle vtaCmdH{nullptr};
  vtaCmdH = VTATLSCommandHandle(idEVTA);
  //VTASetDebugMode(vtaCmdH, VTA_DEBUG_DUMP_INSN | VTA_DEBUG_DUMP_UOP);
  VTASetDebugMode(vtaCmdH, 0);
#ifdef VTA_DEBUG_MODE
  clock_t conv_stage1_end = clock();
#endif
  for (int tileHIdx = 0; tileHIdx < nTileH; tileHIdx++) {
    for (int tileWIdx = 0; tileWIdx < nTileW; tileWIdx++) {
      uint32_t x_pad_before = tileWIdx == 0 ? pad_size : 0;
      uint32_t x_pad_after = tileWIdx == (nTileW - 1) ? pad_size : 0;
      uint32_t y_pad_before = tileHIdx == 0 ? pad_size : 0;
      uint32_t y_pad_after = tileHIdx == (nTileH - 1) ? pad_size : 0;
      uint32_t outputWOffset = tileWIdx * sizeOutTileW;
      uint32_t outputHOffset = tileHIdx * sizeOutTileH;

      uint32_t resizedOutTileH = sizeOutTileH;
      uint32_t resizedInTileH = sizeInTileH;
      if (tileHIdx == nTileH - 1) {
        resizedOutTileH = out_h - tileHIdx * sizeOutTileH;
        resizedInTileH = (resizedOutTileH - 1) * stride_size + KH;
      }

      if ((tileWIdx != nTileW - 1)) {
        conv_kernel(resizedOutTileH, sizeOutTileW, pad_size, stride_size,
                    x_pad_before, x_pad_after, y_pad_before, y_pad_after,
                    outputWOffset, outputHOffset, resizedInTileH, sizeInTileW,
                    C, H, W, vta_input_buf, KN, KH, KW, vta_filter_buf, out_h,
                    out_w, vta_output_buf, doRelu, shift, doBias, doBias ? biasRep4(vta_bias_buf, KN) : vta_bias_buf,
                    vtaCmdH, idEVTA, nVirtualThread);
      } else {
        uint32_t sizeOutTileBoundaryW = out_w - tileWIdx * sizeOutTileW;
        uint32_t sizeInTileBoundaryW =
            (sizeOutTileBoundaryW - 1) * stride_size + KW;
        conv_kernel(resizedOutTileH, sizeOutTileBoundaryW, pad_size,
                    stride_size, x_pad_before, x_pad_after, y_pad_before,
                    y_pad_after, outputWOffset, outputHOffset, resizedInTileH,
                    sizeInTileBoundaryW, C, H, W, vta_input_buf, KN, KH, KW,
                    vta_filter_buf, out_h, out_w, vta_output_buf, doRelu, shift,
                    doBias, doBias ? biasRep4(vta_bias_buf, KN) : vta_bias_buf, vtaCmdH, idEVTA, nVirtualThread);
      }
    }
  }

#ifdef VTA_DEBUG_MODE
  clock_t conv_stage2_end = clock();
#endif
  VTASynchronize(vtaCmdH, 1 << 31);

  VTABufferCopy(vta_output_buf, 0, output, 0, out_h * out_w * KN, 2);




#ifdef VTA_DEBUG_MODE
  {
    clock_t conv_stage3_end = clock();
    std::cout<< "conv_stage0 : "<<((double)(conv_stage0_end - conv_stage0_start)/CLOCKS_PER_SEC*1000)<<std::endl;
    std::cout<< "conv_stage1    : "<<((double)(conv_stage1_end - conv_stage0_end)/CLOCKS_PER_SEC*1000)<<std::endl;
    std::cout<< "conv_stage2 :    "<<((double)(conv_stage2_end - conv_stage1_end)/CLOCKS_PER_SEC*1000)<<std::endl;
    std::cout<<"conv_stage3(sync) : "<<((double)(conv_stage3_end - conv_stage2_end)/CLOCKS_PER_SEC*1000)<<std::endl;


    int8_t *transposed_output = (int8_t *)malloc(KN * out_h * out_w);
    transpose_vtaio2nhwc((int8_t *)VTABufferGetVirtAddr(vta_output_buf),
                         transposed_output, N, out_h, out_w, KN);

    {
      std::ofstream fos("output.bin", std::ios::binary);
      int16_t data16 = 0;
      for (size_t i = 0, e = out_h * out_w * KN; i < e; i++) {
        auto data = transposed_output[i];
        if (i % 2 == 0) {
          data16 = 0xff & data;
        } else {
          data16 = data16 | data << 8;
          fos.write((const char *)&data16, 2);
        }
      }
      fos.close();
    }

#ifndef VTA_RUN_ON_AARCH64
    float nonvtascale = 1.0;
    for (int i = 0; i < shift; i++) {
      nonvtascale *= 2;
    }
    int8_t *temp_output = (int8_t *)malloc(out_h * out_w * KN);
    int8_t *nhwc_input = (int8_t *)malloc( N * C * H * W);
    int8_t *nhwc_weight = (int8_t *)malloc(  KN * KH * KW * C);
    transpose_vtaio2nhwc(dbg_input, nhwc_input, N, H, W, C);
    transpose_vtak2nhwc(dbg_kernel, nhwc_weight, KN, KH, KW, C);

    cpuvtaconvolution(nhwc_input, 1.0, 0,
                      nhwc_weight, 1.0, 0,
                      dbg_bias, 1.0, 0,
                      temp_output, nonvtascale, 0, N, H, W, C, KN, KH, KW,
                      pad_size, stride_size, 1, 1, doRelu, doBias, out_h, out_w);
    {
      {
        std::ofstream fos("output2.bin", std::ios::binary);
        int16_t data16 = 0;
        for (size_t i = 0, e = out_h * out_w * KN; i < e; i++) {
          auto data = temp_output[i];
          if (i % 2 == 0) {
            data16 = 0xff & data;
          } else {
            data16 = data16 | data << 8;
            fos.write((const char *)&data16, 2);
          }
        }
        fos.close();
      }
    }

    for(int h=0; h<out_h; h++){
      for(int w=0; w<out_w; w++){
        for(int c=0; c<KN; c++){
          uint32_t pos = h*out_w*KN + w*KN + c;
          assert(temp_output[pos]==transposed_output[pos]);
        }
      }
    }

    free(temp_output);
    free(nhwc_input);
    free(nhwc_weight);
#endif
    free(transposed_output);
  }
#endif
  return 0;
}

//#### JO added (2026-11-05): the input of an EVTA conv written while the conv runs (preprocess_conv0pack_stream, the
//#### packed conv0 input: 1.3 ms on one A53 core for Resnet18 / 50, mostly NEON quantize and byte shuffles, not DRAM).
//#### The conv that reads buf (convolution_wo_tr_impl) makes one EVTA run per tile row, tagged with the input rows the
//#### row reads (VTASetSegmentTag); its replay calls inputStreamHook with the next run's rows while a run is running
//#### (cmd_queue.h SetSegmentHook), so the CPU packs and flushes those rows meanwhile. The recording call (the first)
//#### writes all rows first. One stream pending per thread (multi-EVTA copies). EVTA_INPUT_STREAM=0 writes the rows at once.
struct InputStream {
  void *buf;
  int rows, done, W2, CB;
  // the preprocess_conv0pack_rows arguments
  const float *input;
  int N, H, W, C, nchw;
  float scale;
  int32_t offset;
  const int8_t *lut;
  int KH, KW, stride, pad, CO, padEnd;
  bool i8;   //#### JO added (2026-11-25): input holds int8 bytes (VTASetInputInt8)
  //#### JO added (2026-12-15, EVTA_INPUT_PRE): the buffer the rows are written to and the conv LOADs from (buf, or vtalib's
  //#### second buffer when its first rows were packed ahead), the rows the conv's first run reads
  void *wr;
  int first;
  int rowsPer;   //#### JO added (2026-12-15, -vta-conv0-rows): image rows per packed row (0 = stride)
  const int8_t *u8tab;   //#### JO added (2026-12-16): input holds uint8 pixels, mapped through this C x 256 table (VTASetInputU8)
};
static thread_local InputStream gInputStream = {nullptr};

//#### JO added (2026-12-15, EVTA_INPUT_PRE, docs/resnet50_optimization.md §5.28): the first conv0 tile row of the next image packed
//#### while this image's last runs run. A replayed conv0's first run could only start after the CPU had packed its rows (135 us
//#### for Resnet50Tv), with the EVTA idle. A main that has the next image ready says so (VTAInputNextReady, per inference);
//#### the wait for this image's chained runs (cmd_queue.h pre-wait hook, the first WaitPending after the conv0 call) then packs
//#### those rows first. They go into the buffer this image's conv0 does not read: the bundle's buffer and one of vtalib's
//#### alternate between images (a replay variant per buffer), since the EVTA may still read this image's rows. The buffer
//#### written is free: the image before read it, and a wait (the hook's) came after that conv0 call. The next
//#### preprocess_conv0pack_stream takes the rows when its source, arguments and buffer are the ones packed for, else it packs
//#### from row 0 into the bundle's buffer as before. EVTA_INPUT_PRE=0 off, 1 = only the first run's rows, 2 (default) = all rows
//#### (MobileNetV2Tf: the pack between conv0 runs is slower than the runs, 4.88 -> 4.71 ms; Resnet50Tv 9.97 -> 9.98 ms).
struct InputPre {
  InputStream last;        // the last streamed conv0 (last.buf: the bundle's buffer, last.wr: the one it read)
  void *alt;               // vtalib's buffer
  size_t altBytes;
  bool waited;             // a wait for the chained runs came after that conv0 call (last.wr is free after it)
  bool otherFree;          // the buffer other than last.wr is free (never used, or waited when it was replaced)
  bool nextReady;          // VTAInputNextReady
  const void *nextSrc;
  InputStream pre;         // rows 0 .. pre.done - 1 of nextSrc are in pre.wr
  void *cmd;
};
static thread_local InputPre gInputPre = {};
static int inputPreMode() {
  static const int m = getenv("EVTA_INPUT_PRE") ? atoi(getenv("EVTA_INPUT_PRE")) : 2;
  return m;
}
static bool inputPreLog() {
  static const bool on = getenv("EVTA_INPUT_PRE_LOG") && atoi(getenv("EVTA_INPUT_PRE_LOG")) > 0;
  return on;
}
static void inputStreamTo(InputStream *s, int rows);
static void inputPreHook(void *) {
  InputPre &p = gInputPre;
  p.waited = true;
  p.cmd = nullptr;
  if (!p.nextReady || !p.otherFree || !p.last.buf || p.last.first <= 0)
    return;
  p.nextReady = false;
  //#### vtalib's buffer is made by the conv0 call (this hook may run inside VTABufferAlloc, which holds the pool's mutex)
  const size_t bytes = (size_t)p.last.N * p.last.CB * p.last.rows * p.last.W2 * 16;
  if (!p.alt || p.altBytes != bytes)
    return;   // none, or another streamed conv0 shape in this thread: not handled
  p.pre = p.last;
  p.pre.wr = p.last.wr == p.last.buf ? p.alt : p.last.buf;
  p.pre.done = 0;
  p.pre.input = (const float *)(p.nextSrc ? p.nextSrc : p.last.input);
  inputStreamTo(&p.pre, inputPreMode() >= 2 ? -1 : p.last.first);
  if (inputPreLog())
    fprintf(stderr, "EVTA_INPUT_PRE packed rows %d of %d into %s\n", p.pre.done, p.pre.rows, p.pre.wr == p.alt ? "alt" : "buf");
}
void VTAInputNextReady(int ready, const void *src) {
  gInputPre.nextReady = ready && inputPreMode() > 0;
  gInputPre.nextSrc = src;
}

//#### JO added (2026-11-25): int8 input (VTABundle.h). gInputQ: the first call's quantize (the copies of a model are the
//#### same); gInputI8: this thread's int8 input description (nullptr = float)
static std::mutex gInputQMutex;
static bool gInputQSet = false;
static VTAInputInt8 gInputQ;
static const int8_t *gInputQLut = nullptr;
static thread_local VTAInputInt8 gInputI8Desc;
static thread_local bool gInputI8 = false, gInputI8HasFloat = false;
static thread_local const int8_t *gInputI8Data = nullptr;
static thread_local const int8_t *gInputU8Tab = nullptr;   //#### JO added (2026-12-16): VTASetInputU8
static uint32_t inputLutHash(const int8_t *lut, int C) {
  if (!lut)
    return 0;
  uint32_t h = 2166136261u;
  for (int i = 0; i < C * 256; i++)
    h = (h ^ (uint8_t)lut[i]) * 16777619u;
  return h ? h : 1;
}
int VTAInputInt8Info(VTAInputInt8 *d) {
  std::lock_guard<std::mutex> g(gInputQMutex);
  if (gInputQSet && d)
    *d = gInputQ;
  return gInputQSet;
}
int VTAInputQuantize(const float *in, int8_t *out) {
  VTAInputInt8 q;
  const int8_t *lut;
  {
    std::lock_guard<std::mutex> g(gInputQMutex);
    if (!gInputQSet)
      return 0;
    q = gInputQ, lut = gInputQLut;   // the bundle's constant table: valid while the bundle is loaded
  }
  preprocess_quantize_input(in, out, q.N, q.H, q.W, q.C, q.nchw, q.scale, q.offset, lut);
  return 1;
}
//#### JO added (2026-11-27): rows r0 .. r1 - 1 of the N x H input rows; returns N x H (0 = no quantize recorded yet)
int VTAInputQuantizeRows(const float *in, int8_t *out, int r0, int r1) {
  VTAInputInt8 q;
  const int8_t *lut;
  {
    std::lock_guard<std::mutex> g(gInputQMutex);
    if (!gInputQSet)
      return 0;
    q = gInputQ, lut = gInputQLut;
  }
  preprocess_quantize_input_rows(in, out, q.N, q.H, q.W, q.C, q.nchw, q.scale, q.offset, lut, r0, r1);
  return q.N * q.H;
}
void VTASetInputInt8(const VTAInputInt8 *d, const int8_t *data, int hasFloat) {
  gInputI8 = d != nullptr;
  if (d)
    gInputI8Desc = *d;
  gInputI8Data = d ? data : nullptr;
  gInputI8HasFloat = d && hasFloat;
  gInputU8Tab = nullptr;   //#### JO added (2026-12-16)
}
//#### JO added (2026-12-16): uint8 input (VTAInputInt8.h). The table = the float pack's own quantize of the 256 byte values per
//#### channel (an N 1, H 1, W 256 NCHW image: the NEON path the real rows take).
int VTAInputU8Table(const float *f, int8_t *tab) {
  VTAInputInt8 q;
  const int8_t *lut;
  {
    std::lock_guard<std::mutex> g(gInputQMutex);
    if (!gInputQSet)
      return 0;
    q = gInputQ, lut = gInputQLut;
  }
  preprocess_quantize_input(f, tab, 1, 1, 256, q.C, 1, q.scale, q.offset, lut);
  return q.C;
}
void VTASetInputU8(const VTAInputInt8 *d, const uint8_t *data, const int8_t *tab, int hasFloat) {
  VTASetInputInt8(d, reinterpret_cast<const int8_t *>(data), hasFloat);
  gInputU8Tab = d ? tab : nullptr;
}

//#### JO added (2026-11-25): EVTA_INPUT_STREAM_TIME=1 prints per stream the CPU time of the pack and of the flushes
static bool inputStreamTimeOn() {
  static const bool on = getenv("EVTA_INPUT_STREAM_TIME") && atoi(getenv("EVTA_INPUT_STREAM_TIME")) > 0;
  return on;
}
static double inputStreamNow() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1e3 + t.tv_nsec * 1e-6;
}
static thread_local double gInputStreamPackMs = 0, gInputStreamFlushMs = 0;
static thread_local int gInputStreamCalls = 0;

// rows 0 .. rows - 1 (-1 = all) written and flushed
static void inputStreamTo(InputStream *s, int rows) {
  rows = rows < 0 ? s->rows : std::min(rows, s->rows);
  if (rows <= s->done)
    return;
  const bool tm = inputStreamTimeOn();
  const double t0 = tm ? inputStreamNow() : 0;
  //#### JO added (2026-12-16): uint8 pixels through the table
  if (s->i8 && s->u8tab)
    preprocess_conv0pack_rows_u8((const uint8_t *)s->input, (int8_t *)VTABufferGetVirtAddr(s->wr), s->N, s->H, s->W,
                                 s->C, s->nchw, s->KH, s->KW, s->stride, s->pad, s->CO, s->done, rows, s->u8tab, s->padEnd,
                                 s->rowsPer);
  else if (s->i8)
    preprocess_conv0pack_rows_i8((const int8_t *)s->input, (int8_t *)VTABufferGetVirtAddr(s->wr), s->N, s->H, s->W,
                                 s->C, s->nchw, s->KH, s->KW, s->stride, s->pad, s->CO, s->done, rows, s->padEnd, s->rowsPer);
  else
    preprocess_conv0pack_rows(s->input, (int8_t *)VTABufferGetVirtAddr(s->wr), s->N, s->H, s->W, s->C, s->nchw,
                              s->scale, s->offset, s->lut, s->KH, s->KW, s->stride, s->pad, s->CO, s->done, rows,
                              s->padEnd, s->rowsPer);
  const double t1 = tm ? inputStreamNow() : 0;
  const size_t rowBytes = (size_t)s->W2 * 16;
  for (int b = 0; b < s->N * s->CB; b++)
    VTABufferFlush(s->wr, ((size_t)b * s->rows + s->done) * rowBytes, (size_t)(rows - s->done) * rowBytes);
  if (tm) {
    gInputStreamPackMs += t1 - t0;
    gInputStreamFlushMs += inputStreamNow() - t1;
    gInputStreamCalls++;
  }
  s->done = rows;
}
static void inputStreamHook(void *ctx, int tag) {
  InputStream *s = static_cast<InputStream *>(ctx);
  if (!s->first)
    s->first = tag;   //#### JO added (2026-12-15, EVTA_INPUT_PRE): the first run's rows
  inputStreamTo(s, tag);
}
static void inputStreamEnd(InputStream *s) {
  inputStreamTo(s, -1);
  if (inputStreamTimeOn()) {
    fprintf(stderr, "EVTA_INPUT_STREAM_TIME rows %d parts %d pack %.3f ms flush %.3f ms\n", s->rows, gInputStreamCalls,
            gInputStreamPackMs, gInputStreamFlushMs);
    gInputStreamPackMs = gInputStreamFlushMs = 0;
    gInputStreamCalls = 0;
  }
  s->buf = nullptr;
}

//#### JO changed (2026-11-07): + padEnd (VTABundle.h)
void preprocess_conv0pack_stream(const float *input, void *buf, int N, int H, int W, int C, int nchw, float scale,
                                 int32_t offset, const int8_t *lut, int KH, int KW, int stride, int pad, int CO,
                                 int padEnd, int rowsPer) {
  if (gInputStream.buf)
    inputStreamEnd(&gInputStream);  // one that no conv read
  static int on = -1;
  if (on < 0) {
    const char *e = getenv("EVTA_INPUT_STREAM");
    on = !e || atoi(e) != 0;
  }
  //#### JO changed (2026-12-15, -vta-conv0-rows): the packed conv's kernel height with rowsPer image rows per packed row
  // const int KH2 = (KH + stride - 1) / stride, pe = padEnd < 0 ? pad : padEnd;
  const int RP = rowsPer > 0 ? rowsPer : stride, pe = padEnd < 0 ? pad : padEnd;
  const int KH2 = ((KH + RP - 1) / RP - 1) * (RP >= KH ? 1 : RP / stride) + 1;
  //#### JO added (2026-11-25): record the quantize (VTAInputQuantize), check an int8 input against it
  const VTAInputInt8 q = {N, H, W, C, nchw, scale, offset, inputLutHash(lut, C)};
  {
    std::lock_guard<std::mutex> g(gInputQMutex);
    if (!gInputQSet)
      gInputQ = q, gInputQLut = lut, gInputQSet = true;
  }
  bool i8 = gInputI8;
  if (i8 && memcmp(&q, &gInputI8Desc, sizeof(q))) {
    static std::atomic<bool> told{false};
    const VTAInputInt8 &e = gInputI8Desc;
    if (!gInputI8HasFloat || !told.exchange(true))
      fprintf(stderr,
              "VTASetInputInt8: the int8 input was made for N %d H %d W %d C %d nchw %d scale %g offset %d lut %08x, "
              "this bundle quantizes N %d H %d W %d C %d nchw %d scale %g offset %d lut %08x%s\n",
              e.N, e.H, e.W, e.C, e.nchw, e.scale, e.offset, e.lutHash, q.N, q.H, q.W, q.C, q.nchw, q.scale, q.offset,
              q.lutHash, gInputI8HasFloat ? ": the float input is used" : "");
    if (!gInputI8HasFloat)
      exit(6);
    i8 = false;
  }
  //#### JO changed (2026-11-25): the int8 bytes from VTASetInputInt8's data when given
  const float *src = i8 && gInputI8Data ? reinterpret_cast<const float *>(gInputI8Data) : input;
  gInputStream = {buf, (H + pad + pe - KH) / stride + KH2, 0, (W + pad + pe - KW) / stride + 1, CO / 16,
                  src, N, H, W, C, nchw, scale, offset, lut, KH, KW, stride, pad, CO, padEnd, i8, buf, 0, rowsPer,
                  i8 && gInputI8Data ? gInputU8Tab : nullptr};
  //#### JO added (2026-12-15, EVTA_INPUT_PRE): the rows packed ahead for this call (same source, arguments and buffer)
  {
    InputPre &p = gInputPre;
    const InputStream &a = p.pre, &b = gInputStream;
    if (on && N == 1 && a.done > 0 && a.buf == b.buf && a.input == b.input && a.rows == b.rows && a.W2 == b.W2 && a.CB == b.CB &&
        a.N == b.N && a.H == b.H && a.W == b.W && a.C == b.C && a.nchw == b.nchw && a.scale == b.scale && a.offset == b.offset &&
        a.lut == b.lut && a.KH == b.KH && a.KW == b.KW && a.stride == b.stride && a.pad == b.pad && a.CO == b.CO &&
        a.padEnd == b.padEnd && a.i8 == b.i8 && a.rowsPer == b.rowsPer && a.u8tab == b.u8tab) {
      gInputStream.wr = a.wr;
      gInputStream.done = a.done;
    }
    p.pre.done = 0;
  }
  if (!on || N != 1)
    inputStreamEnd(&gInputStream);
}

//#### JO changed (2026-10-31): body of convolution_wo_tr and convolution_wo_tr_res (res = nullptr: plain conv)
//#### JO added (2026-11-02): EVTA_DUMP_CONV=<dir> writes the output of every EVTA conv call (the EVTA layout as the
//#### buffer holds it) to <dir>/conv_<n>.bin, n counting the calls of the process from 0: compares two bundles' layers
static void dumpConvOutput(void *output, size_t bytes) {
  static const char *dir = getenv("EVTA_DUMP_CONV");
  static std::atomic<int> n{0};
  if (!dir)
    return;
  VTABufferInvalidate(output, 0, bytes);
  char name[512];
  snprintf(name, sizeof(name), "%s/conv_%d.bin", dir, n++);
  FILE *fp = fopen(name, "wb");
  if (fp) {
    fwrite(VTABufferGetVirtAddr(output), 1, bytes, fp);
    fclose(fp);
  }
}

//#### JO added (2026-11-05): schedule override at run time, to try schedules on the board without a new bundle.
//#### EVTA_SCHED=<H>,<W>,<C>,<KN>,<K>,<stride>:<nVirtualThread>,<tileH>,<tileW>[;...] replaces the bundle's schedule of the convs
//#### of that shape (input H x W x C, KN filters K x K); EVTA_SCHED_LOG=1 prints each conv's shape and schedule once.
//#### A schedule whose tiles do not divide the output can change the result: compare EVTA_DUMP_CONV dumps.
static void schedOverride(int H, int W, int C, int KN, int KH, int stride, int &vt, int &th, int &tw) {
  struct Sched { int key[6], vt, th, tw; };
  static std::vector<Sched> table;
  static int log = -1;
  static std::mutex mu;
  std::lock_guard<std::mutex> lock(mu);
  if (log < 0) {
    const char *l = getenv("EVTA_SCHED_LOG");
    log = l && atoi(l) > 0;
    if (const char *e = getenv("EVTA_SCHED")) {
      std::string all(e);
      size_t b = 0;
      while (b < all.size()) {
        size_t n = all.find(';', b);
        std::string one = all.substr(b, n == std::string::npos ? std::string::npos : n - b);
        Sched t;
        if (sscanf(one.c_str(), "%d,%d,%d,%d,%d,%d:%d,%d,%d", &t.key[0], &t.key[1], &t.key[2], &t.key[3], &t.key[4],
                   &t.key[5], &t.vt, &t.th, &t.tw) == 9)
          table.push_back(t);
        else if (!one.empty())
          printf("EVTA_SCHED: cannot parse '%s'\n", one.c_str());
        if (n == std::string::npos) break;
        b = n + 1;
      }
    }
  }
  const int key[6] = {H, W, C, KN, KH, stride};
  int vt0 = vt, th0 = th, tw0 = tw;
  for (auto &t : table)
    if (!memcmp(t.key, key, sizeof(key))) { vt = t.vt; th = t.th; tw = t.tw; break; }
  //#### JO added (2026-12-06): EVTA_SCHED_LOG=2 prints every call on stderr, in order with the replay records'
  //#### "EVTA <i> replay <n>" lines (stderr too), so a record of EVTA_REPLAY_DUMP can be matched to its conv shape
  if (log && atoi(getenv("EVTA_SCHED_LOG")) >= 2) {
    fprintf(stderr, "EVTA_SCHED_CALL %d,%d,%d,%d,%d,%d:%d,%d,%d\n", H, W, C, KN, KH, stride, vt, th, tw);
  } else if (log) {
    static std::vector<std::vector<int>> seen;
    std::vector<int> k = {H, W, C, KN, KH, stride, vt, th, tw};
    bool first = true;
    for (auto &x : seen)
      if (x == k) { first = false; break; }
    if (first) {
      seen.push_back(k);
      printf("EVTA_SCHED %d,%d,%d,%d,%d,%d:%d,%d,%d%s\n", H, W, C, KN, KH, stride, vt, th, tw,
             (vt != vt0 || th != th0 || tw != tw0) ? " (override)" : "");
    }
  }
}

//#### JO added (2026-11-10): several convs with the same shape and schedule in one EVTA call (matmul_evta_n / _qk,
//#### the DeiT attention heads): with gConvBatch set, convolution_wo_tr_impl makes the tiles of every member into the same
//#### queue (one Synchronize, one replay key with all the buffers) instead of those of its arguments
struct ConvBatch {
  int n = 0;
  void *in[8], *wgt[8], *bias[8], *out[8];
};
thread_local const ConvBatch *gConvBatch = nullptr;

//#### JO added (2026-11-25): EVTA_CALL_TIME (zcu102/api.cc; not in vta/vtalib's runtime.h, which this file is built with)
void VTACallTimeMark();
static int convolution_wo_tr_impl(int8_t* input, int8_t *kernel, int32_t *bias, int8_t *output, int N, int H, int W, int C, int KN, int KH, int KW, int pad_size,
                      int stride_size, bool doRelu, bool doBias, uint8_t shift, int out_h, int out_w, void* vtaCmdH, int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA,
                      const ConvEpi *res, const ConvPool *pool = nullptr, const ConvDw *dw = nullptr) {
  VTACallTimeMark();
  //#### JO changed (2026-11-08): a depthwise conv's schedule under KN 0 (dw_convolution_evta checks it after the override)
  if (!dw)
  schedOverride(H, W, C, KN, KH, stride_size, nVirtualThread, tileHSize, tileWSize);  //#### JO added (2026-11-05)
  //#### JO added (2026-11-10): nVirtualThread must divide the output channel blocks (conv_kernel's nFilterinLoop was 0 for
  //#### 13 blocks with 2 threads: no filter loop, garbage output, no error); else one thread
  if (!dw && nVirtualThread > 1 && (KN / 16) % nVirtualThread)
    nVirtualThread = 1;
  //#### JO added (2026-12-12, timing only, results wrong, docs/resnet50_optimization.md §5.20): EVTA_TIME_BATCH2=1 runs each plain conv
  //#### on an input twice as high (two images one above the other: H x 2, the tile height x 2, so the weights are LOADed once for
  //#### both) from / into scratch buffers (the real output is not written): half its run time is the time per image of a conv
  //#### that takes two images per weight LOAD. Not the streamed conv0, pools, depthwise, a residual in inp
  static const bool timeB2 = getenv("EVTA_TIME_BATCH2") && atoi(getenv("EVTA_TIME_BATCH2"));
  static thread_local bool inB2 = false;
  if (timeB2 && !inB2 && N == 1 && !dw && !pool && !(res && res->add && !res->storeRes) &&
      !(gInputStream.buf && gInputStream.buf == (void *)input)) {
    static std::map<size_t, void *> scratch;
    auto sbuf = [&](size_t n) {
      auto it = scratch.find(n);
      if (it != scratch.end()) return it->second;
      void *b = VTABufferAlloc(n);
      memset(VTABufferGetVirtAddr(b), 0, n);
      VTABufferFlush(b, 0, n);
      return scratch[n] = b;
    };
    const int H2 = 2 * H, oh2 = (H2 + 2 * pad_size - KH) / stride_size + 1;
    //#### one tile whose double still fits a thread's acc part easily: both images in it; else the tiles as they were (a 2 x 28 x 28
    //#### tile computed nothing: no kernel fit)
    const int th2 = tileHSize >= out_h && oh2 * out_w <= 512 ? oh2 : tileHSize;
    ConvEpi r2;
    const ConvEpi *rp = res;
    if (res) { r2 = *res; if (r2.buf) r2.buf = sbuf((size_t)KN * oh2 * out_w); rp = &r2; }
    inB2 = true;
    const int rc = convolution_wo_tr_impl((int8_t *)sbuf((size_t)C * H2 * W), kernel, bias, (int8_t *)sbuf((size_t)KN * oh2 * out_w), N,
                                          H2, W, C, KN, KH, KW, pad_size, stride_size, doRelu, doBias, shift, oh2, out_w, vtaCmdH,
                                          nVirtualThread, th2, tileWSize, idEVTA, rp, pool, dw);
    inB2 = false;
    return rc;
  }
  ConvAheadScope aheadScope;   //#### JO added (2026-11-16): EVTA_LOAD_AHEAD inside this call's runs
  //#### JO added (2026-11-05): input written while this call runs (InputStream): one run per tile row
  InputStream *ins = gInputStream.buf && gInputStream.buf == (void *)input && N == 1 ? &gInputStream : nullptr;
  const bool stream = ins != nullptr;
  //#### JO added (2026-12-15, EVTA_INPUT_PRE): the rows are in vtalib's second buffer when they were packed ahead
  if (ins && ins->wr != (void *)input)
    input = (int8_t *)ins->wr;
  auto streamRows = [&](uint32_t tileHIdx, uint32_t tileH) {
    int o1 = std::min<int>(out_h, (tileHIdx + 1) * tileH);
    return std::min(H, (o1 - 1) * stride_size + KH - pad_size);
  };

  int8_t *in_NC_HW16 = input;
  int8_t *filter_N_C_HW1616 = kernel;
#ifdef VTA_DEBUG_MODE
  clock_t conv_stage0_start = clock();
#endif

  void *vta_input_buf = input;
  void *vta_filter_buf = kernel;
  void *vta_output_buf = output;
  //#### JO changed (2026-12-02): biasRep4 (GEMM=p2c2 bias reset: the bias 4 times per block; else bias itself)
  void *vta_bias_buf = doBias ? biasRep4(bias, KN) : (void *)bias;

  //#### JO added (2026-11-02): a call with the same arguments as an earlier one runs that one's recorded instructions
  //#### (cmd_queue.h ReplayBegin); the buffers are relocated
  int32_t replayKey[] = {1, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu, doBias, shift, out_h, out_w,
                         nVirtualThread, tileHSize, tileWSize, (int32_t)idEVTA, res != nullptr,
                         //#### JO changed (2026-11-14): the epilogue (ConvEpi; was the ConvResidual fields and the output LUT)
                         res ? res->accConv + 2 * res->add + 4 * res->rqSum + 8 * (res->T != nullptr) : 0,
                         res ? res->lo0 : 0, res ? res->hi0 : 0, res ? res->kind1 : 0, res ? res->q1 : 0, res ? res->a1 : 0,
                         res ? res->b1 : 0, res ? (int32_t)res->shlV : 0, res ? (int32_t)res->shlT : 0, res ? res->rnd : 0,
                         res ? res->shift : 0, res ? res->lo : 0, res ? res->hi : 0, res ? res->kind2 : 0, res ? res->q2 : 0,
                         res ? res->a2 : 0, res ? res->b2 : 0, res && res->add ? res->buf == output : 0,
                         res ? res->madd : 0, res ? res->mulV : 0, res ? res->mulT : 0,   //#### JO (2026-11-15)
                         res ? res->storeRes : 0,   //#### JO (2026-12-11, "_sr")
                         pool != nullptr, stream, gEvtaClipHi,   //#### JO: + gEvtaClipHi (2026-11-06)
                         dw != nullptr, dw ? dw->lo : 0, dw ? dw->hi : 0,   //#### JO: + depthwise (2026-11-08)
                         dw && dw->winW};   //#### JO: + window mode (2026-11-24)
  //#### JO changed (2026-11-02): a fused max pool writes its output, not the conv's
  //#### JO changed (2026-11-24): the window-mode weights instead of the kernel (docs/evta_dw_unit.md)
  void *replayBufs[] = {input, dw && dw->winW ? dw->winW : (void *)kernel, doBias ? vta_bias_buf : nullptr, pool ? pool->out : (void *)output,
                        res && res->add ? res->buf : nullptr, dw ? dw->shift : nullptr,
                        res && res->T ? outLutBuffer(res->T) : nullptr};
  void *dumpBuf = pool ? pool->out : (void *)output;
  const size_t dumpBytes = pool ? (size_t)KN * pool->PH * pool->PW : (size_t)N * KN * out_h * out_w;
  if (stream)
    VTASetSegmentHook(vtaCmdH, inputStreamHook, ins);
  //#### JO changed (2026-11-16): also with an epilogue without a tensor (the output LUT of matmul_evta_qk; was !res: the
  //#### heads after the first were not computed at all)
  const ConvBatch *batch = gConvBatch && !pool && !(res && res->add) && !dw && !stream ? gConvBatch : nullptr;
  std::vector<int32_t> batchKey;
  std::vector<void *> batchBufs;
  if (batch) {
    batchKey.assign(replayKey, replayKey + sizeof(replayKey) / sizeof(int32_t));
    batchKey.push_back(-7);
    batchKey.push_back(batch->n);
    for (int b = 0; b < batch->n; b++) {
      batchBufs.push_back(batch->in[b]);
      batchBufs.push_back(batch->wgt[b]);
      batchBufs.push_back(doBias ? biasRep4(batch->bias[b], KN) : nullptr);   //#### JO: biasRep4 (2026-12-02)
      batchBufs.push_back(batch->out[b]);
    }
    batchBufs.push_back(res && res->T ? outLutBuffer(res->T) : nullptr);   //#### JO (2026-11-16): the table, per layer
  }
  const int replayed = batch ? VTAReplayBegin(vtaCmdH, batchKey.data(), (int)(batchKey.size() * sizeof(int32_t)),
                                              batchBufs.data(), (int)batchBufs.size())
                             : VTAReplayBegin(vtaCmdH, replayKey, sizeof(replayKey), replayBufs, 7);
  if (stream) {
    VTASetSegmentHook(vtaCmdH, nullptr, nullptr);
    //#### JO added (2026-12-15, EVTA_INPUT_PRE): this call's stream for the next image's rows ahead (inputPreHook)
    if (replayed && inputPreMode() > 0) {
      InputPre &p = gInputPre;
      // the buffer this call did not read: free after a wait since the last call, or if it was the free one then too
      p.otherFree = !p.last.buf || p.waited || (ins->wr == p.last.wr && p.otherFree);
      p.last = *ins;
      p.waited = false;
      p.cmd = VTASetPreWaitHook(vtaCmdH, inputPreHook, nullptr) ? vtaCmdH : nullptr;
      if (p.cmd && p.nextReady && !p.alt) {   // vtalib's second buffer (not in the hook: see there)
        p.altBytes = (size_t)ins->N * ins->CB * ins->rows * ins->W2 * 16;
        p.alt = VTABufferAlloc(p.altBytes);
        memset(VTABufferGetVirtAddr(p.alt), 0, p.altBytes);
      }
    }
    inputStreamEnd(ins);  // the rows a replay wrote; all of them before a recording
  }
  if (replayed) {
    if (!batch)
      dumpConvOutput(dumpBuf, dumpBytes);
    return 0;
  }
  //#### JO added (2026-12-15, EVTA_TAP_SKIP): the streamed conv0's all-zero kernel rows, for this recording's conv_kernel calls
  struct TapSkipScope {
    ~TapSkipScope() { gConvTapSkip.clear(); }
  } tapSkipScope;
  if (stream && !dw)
    convTapSkipScan(kernel, KN, C, KH, KW);
  //#### JO added (2026-12-11, docs/resnet50_optimization.md §5.13, "_sr"): storeRes: the conv's STOREs into output add the residual in
  //#### the store module (VTASetStoreResidual, until this call returns); the conv itself is the plain one (res nullptr from here)
  struct StoreResScope {
    void *cmd = nullptr;
    ~StoreResScope() { if (cmd) VTASetStoreResidual(cmd, nullptr, nullptr, 0); }
  } storeResScope;
  if (res && res->storeRes) {
    const int m2 = res->kind2 == 3, q2 = res->kind2 ? res->q2 : 0, a2 = res->kind2 ? res->a2 : -128,
              b2 = res->kind2 ? res->b2 : 127;
    const uint64_t cfg = 1ull | (uint64_t)res->shlV << 1 | (uint64_t)res->shlT << 4 | (uint64_t)res->rnd << 7 |
                         (uint64_t)res->shift << 9 | (uint64_t)(res->lo & 255) << 13 | (uint64_t)(res->hi & 255) << 21 |
                         (uint64_t)m2 << 29 | (uint64_t)q2 << 30 | (uint64_t)(a2 & 255) << 33 | (uint64_t)(b2 & 255) << 41;
    VTASetStoreResidual(vtaCmdH, output, res->buf, cfg);
    storeResScope.cmd = vtaCmdH;
    res = nullptr;
  }

#ifdef VTA_DEBUG_MODE
  int8_t *dbg_input = (int8_t *)VTABufferGetVirtAddr(vta_input_buf);
  int8_t *dbg_kernel = (int8_t *)VTABufferGetVirtAddr(vta_filter_buf);
  int8_t *dbg_bias = (int8_t *)VTABufferGetVirtAddr(vta_bias_buf);

  {
    std::ofstream fos("input.bin", std::ios::binary);
    int16_t data16 = 0;
    for (size_t i = 0, e = N * C * H * W; i < e; i++) {
      auto data = dbg_input[i];
      if (i % 2 == 0) {
        data16 = 0xff & data;
      } else {
        data16 = data16 | data << 8;
        fos.write((const char *)&data16, 2);
      }
    }
    fos.close();
  }

  {
    std::ofstream fos("kernel.bin", std::ios::binary);
    int16_t data16 = 0;
    for (size_t i = 0, e = KN * KH * KW * C; i < e; i++) {
      auto data = dbg_kernel[i];
      if (i % 2 == 0) {
        data16 = 0xff & data;
      } else {
        data16 = data16 | data << 8;
        fos.write((const char *)&data16, 2);
      }
    }
    fos.close();
  }

  {
    if (doBias) {
      std::ofstream fos("bias.bin", std::ios::binary);
      int16_t data16 = 0;
      for (size_t i = 0, e = KN * 4; i < e; i++) {
        auto data = dbg_bias[i];
        if (i % 2 == 0) {
          data16 = 0xff & data;
        } else {
          data16 = data16 | data << 8;
          fos.write((const char *)&data16, 2);
        }
      }
      fos.close();
    }
  }

  clock_t conv_stage0_end = clock();
#endif
  uint32_t nTileW, nTileH;
  uint32_t sizeOutTileW = tileWSize;
  uint32_t sizeOutTileH = tileHSize;

  uint32_t sizeInTileW = (sizeOutTileW - 1) * stride_size + KW;
  uint32_t sizeInTileH = (sizeOutTileH - 1) * stride_size + KH;

  int isRemainTileW = (out_w % sizeOutTileW) ? 1 : 0;
  int isRemainTileH = (out_h % sizeOutTileH) ? 1 : 0;
  nTileW = out_w / sizeOutTileW + isRemainTileW;
  nTileH = out_h / sizeOutTileH + isRemainTileH;

#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
  f0 = sizeOutTileW;
  f1 = sizeOutTileH;
  f2 = sizeInTileW;
  f3 = sizeInTileH;
  f4 = nTileW;
  f5 = nTileH;

  f6 = 0;
  f7 = 0;
  f8 = 0;
  f9 = 0;
  f10 = 0;
  f11 = 0;
  f12 = 0;
  f13 = 0;
  f14 = 0;
  f15 = 0;
  f16 = 0;
  f17 = 0;
  b0 = 0;

#endif

  //VTASetDebugMode(vtaCmdH, VTA_DEBUG_DUMP_INSN | VTA_DEBUG_DUMP_UOP);
  VTASetDebugMode(vtaCmdH, 0);
#ifdef VTA_DEBUG_MODE
  clock_t conv_stage1_end = clock();
#endif
  //#### JO added (2026-11-02): fused max pool (ConvPool): tiles with the extra row / column of the pool window
  //#### (convolution_wo_tr_pool checked the shapes: tiles even, dividing the output, no remainder tiles)
  for (uint32_t tileHIdx = 0; pool && tileHIdx < nTileH; tileHIdx++) {
    if (stream)
      VTASetSegmentTag(vtaCmdH, streamRows(tileHIdx, sizeOutTileH));
    for (uint32_t tileWIdx = 0; tileWIdx < nTileW; tileWIdx++) {
      ConvPool tp = *pool;
      tp.haloH = pool->k == 3 && tileHIdx > 0;   //#### JO changed (2026-11-17): no halo for the 2 x 2 pool
      tp.haloW = pool->k == 3 && tileWIdx > 0;
      tp.pth = sizeOutTileH / 2;
      tp.ptw = sizeOutTileW / 2;
      tp.py0 = tileHIdx * tp.pth;
      tp.px0 = tileWIdx * tp.ptw;
      uint32_t outH0 = tileHIdx * sizeOutTileH - tp.haloH, outW0 = tileWIdx * sizeOutTileW - tp.haloW;
      uint32_t tileH = sizeOutTileH + tp.haloH, tileW = sizeOutTileW + tp.haloW;
      gAhead.last = tileWIdx == nTileW - 1 && (stream || tileHIdx == nTileH - 1);   //#### JO: the run's last tile
      conv_kernel(tileH, tileW, pad_size, stride_size,
                  tileWIdx == 0 ? pad_size : 0, tileWIdx == nTileW - 1 ? pad_size : 0,
                  tileHIdx == 0 ? pad_size : 0, tileHIdx == nTileH - 1 ? pad_size : 0,
                  outW0, outH0, (tileH - 1) * stride_size + KH, (tileW - 1) * stride_size + KW,
                  C, H, W, vta_input_buf, KN, KH, KW, vta_filter_buf, out_h, out_w, vta_output_buf, doRelu, shift,
                  doBias, vta_bias_buf, vtaCmdH, idEVTA, nVirtualThread, nullptr, &tp);
    }
    if (stream)
      VTASynchronize(vtaCmdH, 1 << 31);
  }
  for (int bi = 0; bi < (batch ? batch->n : 1); bi++) {
  if (batch) {
    vta_input_buf = batch->in[bi];
    vta_filter_buf = batch->wgt[bi];
    vta_bias_buf = doBias ? biasRep4(batch->bias[bi], KN) : batch->bias[bi];   //#### JO: biasRep4 (2026-12-02)
    vta_output_buf = batch->out[bi];
  }
  for (int tileHIdx = 0; !pool && tileHIdx < nTileH; tileHIdx++) {
    if (stream)
      VTASetSegmentTag(vtaCmdH, streamRows(tileHIdx, sizeOutTileH));
    for (int tileWIdx = 0; tileWIdx < nTileW; tileWIdx++) {
      uint32_t x_pad_before = tileWIdx == 0 ? pad_size : 0;
      uint32_t x_pad_after = tileWIdx == (nTileW - 1) ? pad_size : 0;
      uint32_t y_pad_before = tileHIdx == 0 ? pad_size : 0;
      uint32_t y_pad_after = tileHIdx == (nTileH - 1) ? pad_size : 0;
      uint32_t outputWOffset = tileWIdx * sizeOutTileW;
      uint32_t outputHOffset = tileHIdx * sizeOutTileH;

      uint32_t resizedOutTileH = sizeOutTileH;
      uint32_t resizedInTileH = sizeInTileH;
      if (tileHIdx == nTileH - 1) {
        resizedOutTileH = out_h - tileHIdx * sizeOutTileH;
        resizedInTileH = (resizedOutTileH - 1) * stride_size + KH;
      }

      //#### JO added (2026-11-16, EVTA_LOAD_AHEAD): the last tile before a VTASynchronize
      gAhead.last = tileWIdx == nTileW - 1 &&
                    (stream || (tileHIdx == (int)nTileH - 1 && bi == (batch ? batch->n : 1) - 1));
      if ((tileWIdx != nTileW - 1)) {
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
        b0 = 0;
#endif
        conv_kernel(resizedOutTileH, sizeOutTileW, pad_size, stride_size,
                    x_pad_before, x_pad_after, y_pad_before, y_pad_after,
                    outputWOffset, outputHOffset, resizedInTileH, sizeInTileW,
                    C, H, W, vta_input_buf, KN, KH, KW, vta_filter_buf, out_h,
                    out_w, vta_output_buf, doRelu, shift, doBias, vta_bias_buf,
                    vtaCmdH, idEVTA, nVirtualThread, res, nullptr, dw);
      } else {
        uint32_t sizeOutTileBoundaryW = out_w - tileWIdx * sizeOutTileW;
#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
        b0 = 1;
        f6 = sizeOutTileBoundaryW;
#endif
        uint32_t sizeInTileBoundaryW =
            (sizeOutTileBoundaryW - 1) * stride_size + KW;
        conv_kernel(resizedOutTileH, sizeOutTileBoundaryW, pad_size,
                    stride_size, x_pad_before, x_pad_after, y_pad_before,
                    y_pad_after, outputWOffset, outputHOffset, resizedInTileH,
                    sizeInTileBoundaryW, C, H, W, vta_input_buf, KN, KH, KW,
                    vta_filter_buf, out_h, out_w, vta_output_buf, doRelu, shift,
                    doBias, vta_bias_buf, vtaCmdH, idEVTA, nVirtualThread, res, nullptr, dw);
      }
    }
    if (stream)
      VTASynchronize(vtaCmdH, 1 << 31);
  }
  }  // bi (gConvBatch)

#ifdef VTA_DEBUG_MODE
  clock_t conv_stage2_end = clock();
#endif
  if (stream)
    VTASetSegmentTag(vtaCmdH, -1);
  else
    VTASynchronize(vtaCmdH, 1 << 31);
  VTAReplayEnd(vtaCmdH, 1);






#ifdef VTA_DEBUG_MODE
  {
    clock_t conv_stage3_end = clock();
    std::cout<< "conv_stage0 : "<<((double)(conv_stage0_end - conv_stage0_start)/CLOCKS_PER_SEC*1000)<<std::endl;
    std::cout<< "conv_stage1    : "<<((double)(conv_stage1_end - conv_stage0_end)/CLOCKS_PER_SEC*1000)<<std::endl;
    std::cout<< "conv_stage2 :    "<<((double)(conv_stage2_end - conv_stage1_end)/CLOCKS_PER_SEC*1000)<<std::endl;
    std::cout<<"conv_stage3(sync) : "<<((double)(conv_stage3_end - conv_stage2_end)/CLOCKS_PER_SEC*1000)<<std::endl;


    int8_t *transposed_output = (int8_t *)malloc(KN * out_h * out_w);
    transpose_vtaio2nhwc((int8_t *)VTABufferGetVirtAddr(vta_output_buf),
                         transposed_output, N, out_h, out_w, KN);

    {
      std::ofstream fos("output.bin", std::ios::binary);
      int16_t data16 = 0;
      for (size_t i = 0, e = out_h * out_w * KN; i < e; i++) {
        auto data = transposed_output[i];
        if (i % 2 == 0) {
          data16 = 0xff & data;
        } else {
          data16 = data16 | data << 8;
          fos.write((const char *)&data16, 2);
        }
      }
      fos.close();
    }

#ifdef VTA_VALIDATION
    float nonvtascale = 1.0;
    for (int i = 0; i < shift; i++) {
      nonvtascale *= 2;
    }
    int8_t *temp_output = (int8_t *)malloc(out_h * out_w * KN);
    int8_t *nhwc_input = (int8_t *)malloc( N * C * H * W);
    int8_t *nhwc_weight = (int8_t *)malloc(  KN * KH * KW * C);
    transpose_vtaio2nhwc(dbg_input, nhwc_input, N, H, W, C);
    transpose_vtak2nhwc(dbg_kernel, nhwc_weight, KN, KH, KW, C);

    cpuvtaconvolution(nhwc_input, 1.0, 0,
                      nhwc_weight, 1.0, 0,
                      dbg_bias, 1.0, 0,
                      temp_output, nonvtascale, 0, N, H, W, C, KN, KH, KW,
                      pad_size, stride_size, 1, 1, doRelu, doBias, out_h, out_w);
    {
      {
        std::ofstream fos("output2.bin", std::ios::binary);
        int16_t data16 = 0;
        for (size_t i = 0, e = out_h * out_w * KN; i < e; i++) {
          auto data = temp_output[i];
          if (i % 2 == 0) {
            data16 = 0xff & data;
          } else {
            data16 = data16 | data << 8;
            fos.write((const char *)&data16, 2);
          }
        }
        fos.close();
      }
    }

    for(int h=0; h<out_h; h++){
      for(int w=0; w<out_w; w++){
        for(int c=0; c<KN; c++){
          uint32_t pos = h*out_w*KN + w*KN + c;
          assert(temp_output[pos]==transposed_output[pos]);
        }
      }
    }


    free(temp_output);
    free(nhwc_input);
    free(nhwc_weight);
#endif
    free(transposed_output);
  }
#endif


#ifdef NESTC_EVTA_PROFILE_AUTOTUNE
    std::cout<<f0<<","<<f1<<","<<f2<<","<<f3<<","<<f4<<","<<f5<<","<<f6<<","<<f7<<","<<f8<<","<<f9<<","<<f10<<","<<f11<<","<<f12<<","<<f13<<","<<f14<<","<<f15<<","<<f16<<","<<f17<<endl;
#endif
  dumpConvOutput(dumpBuf, dumpBytes);
  return 0;
}



//#### JO added (2026-11-14): a conv with an epilogue program (VTASetConvEpilogue, or made by convolution_wo_tr_res /
//#### VTASetOutputLut): on the EVTA when lowerEpilogue can on this bitstream, else the plain conv and VTAEpilogueRef on the
//#### CPU (into a scratch buffer when a tensor is the output). EVTA_EPI_CHECK=1 also runs the plain conv and the CPU program
//#### and prints how many outputs differ.
static int convEpilogue(int8_t *input, int8_t *kernel, int32_t *bias, int8_t *output, int N, int H, int W, int C, int KN,
                        int KH, int KW, int pad_size, int stride_size, bool doRelu, bool doBias, uint8_t shift, int out_h,
                        int out_w, void *vtaCmdH, int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA,
                        const VTAEpilogue &E, bool check) {
  static int envCheck = -1;
  if (envCheck < 0) {
    const char *e = getenv("EVTA_EPI_CHECK");
    envCheck = e && atoi(e) > 0;
  }
  ConvEpi p;
  const bool onEvta = N == 1 && lowerEpilogue(E, doRelu, idEVTA, &p);
  //#### JO added (2026-12-11, "_sr"): the add in the store: one add without MUL after a plain conv (kind1 0, its clip the plain conv's),
  //#### the sum's requantize and a clip, a shift + clip (kind2 1) or a rounding shift + clip (kind2 3) after it, in the store's ranges
  if (onEvta && p.add && evtaStoreRes() && evtaRequant() && !gConvBatch && !p.madd && p.kind1 == 0 &&
      (p.kind2 == 0 || p.kind2 == 1 || p.kind2 == 3) && p.lo0 == (doRelu ? 0 : -128) && p.hi0 == (doRelu ? gEvtaClipHi : 127) &&
      p.shlV <= 7 && p.shlT <= 7 && p.shift >= 0 && p.shift <= 15 && p.rnd >= 0 && p.rnd <= 2 && (p.kind2 == 0 || (p.q2 >= 0 && p.q2 <= 7)))
    p.storeRes = true;
  const size_t n = (size_t)N * KN * out_h * out_w;
  int nt = 0;
  for (int i = 0; i < E.n; i++)
    if (E.s[i].op == VTA_EPI_ADD) nt = std::max(nt, E.s[i].a + 1);
  // the CPU program over the plain conv's output c into o
  auto cpu = [&](const int8_t *c, int8_t *o) {
    const int8_t *t[2] = {nullptr, nullptr};
    for (int k = 0; k < nt; k++) {
      VTABufferInvalidate(E.t[k], 0, n);
      t[k] = (const int8_t *)VTABufferGetVirtAddr(E.t[k]);
    }
    int8_t tv[2] = {0, 0};
    for (size_t i = 0; i < n; i++) {
      for (int k = 0; k < nt; k++) tv[k] = t[k][i];
      o[i] = VTAEpilogueRef(&E, c[i], tv);
    }
  };
  auto plain = [&](int8_t *out) {
    return convolution_wo_tr_impl(input, kernel, bias, out, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu,
                                  doBias, shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA,
                                  nullptr);
  };
  //#### JO added (2026-12-11, measurement only, results wrong): EVTA_RES_SKIP=1 runs a conv with a residual add as the plain conv
  //#### (its rq to out, no residual LOAD / identity GEMM / ALU): the time the residual costs (docs/resnet50_optimization.md §5.13)
  static const int resSkip = getenv("EVTA_RES_SKIP") ? atoi(getenv("EVTA_RES_SKIP")) : 0;
  if (resSkip && onEvta && p.add && !gConvBatch) return plain(output);
  //#### JO added (2026-11-16): the heads of one call (gConvBatch, matmul_evta_qk / _n with an output LUT): the CPU path and
  //#### the check per head output (a program without tensors only: the tensors would be per head)
  if (gConvBatch) {
    const ConvBatch *B = gConvBatch;
    if (nt) {
      fprintf(stderr, "convEpilogue: an epilogue with tensors over a batch of %d convs\n", B->n);
      std::exit(1);
    }
    if (!onEvta) {
      int rc = plain(output);   // every head into its out
      for (int bi = 0; bi < B->n; bi++) {
        VTABufferInvalidate(B->out[bi], 0, n);
        int8_t *o = (int8_t *)VTABufferGetVirtAddr(B->out[bi]);
        cpu(o, o);
        VTABufferFlush(B->out[bi], 0, n);
      }
      return rc;
    }
    if (!check && !envCheck)
      return convolution_wo_tr_impl(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu,
                                    doBias, shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA,
                                    &p);
    plain(output);
    std::vector<std::vector<int8_t>> ref(B->n);
    for (int bi = 0; bi < B->n; bi++) {
      VTABufferInvalidate(B->out[bi], 0, n);
      const int8_t *c = (const int8_t *)VTABufferGetVirtAddr(B->out[bi]);
      ref[bi].resize(n);
      cpu(c, ref[bi].data());
    }
    int rc = convolution_wo_tr_impl(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu,
                                    doBias, shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA, &p);
    size_t bad = 0;
    for (int bi = 0; bi < B->n; bi++) {
      VTABufferInvalidate(B->out[bi], 0, n);
      const int8_t *o = (const int8_t *)VTABufferGetVirtAddr(B->out[bi]);
      for (size_t i = 0; i < n; i++) bad += o[i] != ref[bi][i];
    }
    if (envCheck)
      printf("EVTA_EPI_CHECK %dx%dx%d -> %d x %d convs, %d steps (kinds %d/%d): %zu of %zu differ\n", H, W, C, KN, B->n,
             E.n, p.kind1, p.kind2, bad, n * B->n);
    return rc;
  }
  if (!onEvta) {
    void *tmp = nt ? VTABufferAlloc(n) : (void *)output;
    int rc = plain((int8_t *)tmp);
    VTABufferInvalidate(tmp, 0, n);
    cpu((const int8_t *)VTABufferGetVirtAddr(tmp), (int8_t *)VTABufferGetVirtAddr(output));
    VTABufferFlush(output, 0, n);
    if (tmp != output) VTABufferFree(tmp);
    return rc;
  }
  if (!check && !envCheck)
    return convolution_wo_tr_impl(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu,
                                  doBias, shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA,
                                  &p);
  // check: the tensors before the fused call (one of them may be the output)
  std::vector<int8_t> tcopy[2];
  for (int k = 0; k < nt; k++) {
    VTABufferInvalidate(E.t[k], 0, n);
    tcopy[k].assign((int8_t *)VTABufferGetVirtAddr(E.t[k]), (int8_t *)VTABufferGetVirtAddr(E.t[k]) + n);
  }
  void *tmp = VTABufferAlloc(n);
  plain((int8_t *)tmp);
  int rc = convolution_wo_tr_impl(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu,
                                  doBias, shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA, &p);
  VTABufferInvalidate(tmp, 0, n);
  VTABufferInvalidate(output, 0, n);
  const int8_t *c = (const int8_t *)VTABufferGetVirtAddr(tmp), *o = (const int8_t *)VTABufferGetVirtAddr(output);
  size_t bad = 0, first = 0;
  int firstRef = 0;
  int8_t tv[2] = {0, 0};
  for (size_t i = 0; i < n; i++) {
    for (int k = 0; k < nt; k++) tv[k] = tcopy[k][i];
    const int8_t r = VTAEpilogueRef(&E, c[i], tv);
    if (r != o[i]) {
      if (!bad) first = i, firstRef = r;
      bad++;
    }
  }
  if (envCheck) {
    printf("EVTA_EPI_CHECK %dx%dx%d -> %d, %d steps (kinds %d/%d, add %d, rq %d): %zu of %zu differ", H, W, C, KN, E.n,
           p.kind1, p.kind2, (int)p.add, (int)p.rqSum, bad, n);
    if (bad)
      printf(" (first at %zu: evta %d, conv %d, cpu %d)", first, o[first], c[first], firstRef);
    printf("\n");
  }
  VTABufferFree(tmp);
  return rc;
}

int convolution_wo_tr(int8_t* input, int8_t *kernel, int32_t *bias, int8_t *output, int N, int H, int W, int C, int KN, int KH, int KW, int pad_size,
                      int stride_size, bool doRelu, bool doBias, uint8_t shift, int out_h, int out_w, void* vtaCmdH, int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA) {
  //#### JO changed (2026-11-14): the epilogue (VTASetConvEpilogue), and the output LUT as one (was: the table on the CPU
  //#### after the conv without the extended ALU, else conv_kernel's ALU CPY pass with lut_en)
  if (gConvEpi)
    return convEpilogue(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu, doBias,
                        shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA, *gConvEpi, false);
  if (gOutLut) {
    VTAEpilogue E = {};
    E.n = 1;
    E.s[0] = {VTA_EPI_LUT, 0, 0, 0, 0};
    E.lut[0] = gOutLut;
    return convEpilogue(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu, doBias,
                        shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA, E, false);
  }
  return convolution_wo_tr_impl(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu,
                                doBias, shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA,
                                nullptr);
}

//#### JO added (2026-11-09): int8 C[M][N] = clip(floor((A[M][K] B[K][N] + 2^(shift-1)) / 2^shift)), both operands
//#### written at run time (the DeiT attention products Q K^T and A V; VTASave.cpp -vta-evta-matmul): a 1x1 conv over the
//#### M rows as an H x W image (W the largest divisor of M <= sqrt(M), as VTA.cpp matMulToConv), A as the input and B^T as
//#### the filter, K and N zero-padded to multiples of 16, bias 2^(shift-1) (round half up, as -vta-round-shift).
//#### JO changed (2026-11-09): B^T by NEON 16 x 16 byte transposes, 16-byte copies for A and C, the VTA buffers kept per
//#### thread (and the bias while N and shift stay); EVTA_MATMUL_TIME=1 prints the time of each step at exit,
//#### EVTA_MATMUL_CHECK=1 compares every output with the CPU integer result.
//#### JO changed (2026-11-10): matmul_evta_n runs the products of several heads in one EVTA call (gConvBatch: one queue,
//#### one replay); matmul_evta_qk takes Q and K as the EVTA outputs of their convs (N{C/16}HW16): the query heads are
//#### views of that buffer (no copy), the key heads are its 256-byte blocks in the filter's order (no transpose).
namespace {
const int kMaxHeads = 8;
struct MatMulEvtaBufs {
  void *in[kMaxHeads] = {}, *wgt[kMaxHeads] = {}, *out[kMaxHeads] = {}, *bias = nullptr;
  size_t inCap[kMaxHeads] = {}, wgtCap[kMaxHeads] = {}, outCap[kMaxHeads] = {}, biasCap = 0;
  int biasN = -1, biasShift = -1;
};
void *matmulBuf(void *&b, size_t &cap, size_t size) {
  if (size > cap) {
    if (b)
      VTABufferFree(b);
    b = VTABufferAlloc(size);
    cap = size;
  }
  return b;
}
double matmulNowUs() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1e6 + ts.tv_nsec * 1e-3;
}
double gMatMulT[7];
long gMatMulCalls, gMatMulHeads;
void matmulTimeReport() {
  const char *names[] = {"pack A", "pack B", "bias", "flush", "conv", "invalidate", "unpack C"};
  double s = 0;
  for (double t : gMatMulT)
    s += t;
  fprintf(stderr, "matmul_evta: %ld calls (%ld heads), %.2f ms:", gMatMulCalls, gMatMulHeads, s / 1000);
  for (int i = 0; i < 7; i++)
    fprintf(stderr, " %s %.2f", names[i], gMatMulT[i] / 1000);
  fprintf(stderr, " ms\n");
}
bool matmulTiming() {
  static const bool on = [] {
    const char *e = getenv("EVTA_MATMUL_TIME");
    const bool o = e && atoi(e) != 0;
    if (o)
      atexit(matmulTimeReport);
    return o;
  }();
  return on;
}
bool matmulCheck() {
  static const bool on = [] {
    const char *e = getenv("EVTA_MATMUL_CHECK");
    return e && atoi(e) != 0;
  }();
  return on;
}
struct MatMulLap {
  bool on = matmulTiming();
  double t0 = on ? matmulNowUs() : 0;
  void operator()(int k) {
    if (on) {
      const double t1 = matmulNowUs();
      gMatMulT[k] += t1 - t0;
      t0 = t1;
    }
  }
};
#if defined(__aarch64__)
// dst[c * 16 + r] = row r [c], r, c < 16
inline void transpose16x16(const uint8x16_t *R, int8_t *dst) {
  uint8x16_t P[16], Q[16], S[16];
  for (int i = 0; i < 16; i += 2) {
    const uint8x16x2_t t = vtrnq_u8(R[i], R[i + 1]);
    P[i] = t.val[0];
    P[i + 1] = t.val[1];
  }
  for (int i = 0; i < 16; i += 4)
    for (int j = 0; j < 2; j++) {
      const uint16x8x2_t t = vtrnq_u16(vreinterpretq_u16_u8(P[i + j]), vreinterpretq_u16_u8(P[i + j + 2]));
      Q[i + j] = vreinterpretq_u8_u16(t.val[0]);
      Q[i + j + 2] = vreinterpretq_u8_u16(t.val[1]);
    }
  for (int i = 0; i < 16; i += 8)
    for (int j = 0; j < 4; j++) {
      const uint32x4x2_t t = vtrnq_u32(vreinterpretq_u32_u8(Q[i + j]), vreinterpretq_u32_u8(Q[i + j + 4]));
      S[i + j] = vreinterpretq_u8_u32(t.val[0]);
      S[i + j + 4] = vreinterpretq_u8_u32(t.val[1]);
    }
  for (int j = 0; j < 8; j++) {
    vst1q_u8((uint8_t *)dst + 16 * j, vcombine_u8(vget_low_u8(S[j]), vget_low_u8(S[j + 8])));
    vst1q_u8((uint8_t *)dst + 16 * (j + 8), vcombine_u8(vget_high_u8(S[j]), vget_high_u8(S[j + 8])));
  }
}
#endif
int matmulW(int M) {
  int w = 1;
  for (int d = 1; d * d <= M; d++)
    if (M % d == 0)
      w = d;
  return w;
}
// input N{C/16}HW16 with HW = the M rows: in[kb][m][16]
void matmulPackA(const int8_t *A, int8_t *in, int M, int K) {
  const int KB = (K + 15) / 16;
  for (int kb = 0; kb < KB; kb++) {
    const int nk = std::min(16, K - kb * 16);
    int8_t *o = in + (size_t)kb * M * 16;
    const int8_t *a = A + kb * 16;
    if (nk == 16) {
#if defined(__aarch64__)
      for (int m = 0; m < M; m++)
        vst1q_s8(o + m * 16, vld1q_s8(a + (size_t)m * K));
#else
      for (int m = 0; m < M; m++)
        memcpy(o + m * 16, a + (size_t)m * K, 16);
#endif
    } else {
      for (int m = 0; m < M; m++) {
        memset(o + m * 16, 0, 16);
        memcpy(o + m * 16, a + (size_t)m * K, nk);
      }
    }
  }
}
// filter {N/16}{C/16}HW1616 with filter[n][k] = B[k][n]: block (nb, kb) = the transposed 16 x 16 block of B
void matmulPackB(const int8_t *B, int8_t *wgt, int K, int N) {
  const int KB = (K + 15) / 16, NB = (N + 15) / 16;
  for (int nb = 0; nb < NB; nb++) {
    const int nn = std::min(16, N - nb * 16);
    for (int kb = 0; kb < KB; kb++) {
      const int nk = std::min(16, K - kb * 16);
      int8_t *o = wgt + ((size_t)nb * KB + kb) * 256;
#if defined(__aarch64__)
      uint8x16_t R[16];
      for (int k = 0; k < 16; k++) {
        const int8_t *b = B + (size_t)(kb * 16 + k) * N + nb * 16;
        if (k >= nk) {
          R[k] = vdupq_n_u8(0);
        } else if (nn == 16) {
          R[k] = vld1q_u8((const uint8_t *)b);
        } else {
          uint8_t tmp[16] = {0};
          memcpy(tmp, b, nn);
          R[k] = vld1q_u8(tmp);
        }
      }
      transpose16x16(R, o);
#else
      memset(o, 0, 256);
      for (int k = 0; k < nk; k++)
        for (int n = 0; n < nn; n++)
          o[n * 16 + k] = B[(size_t)(kb * 16 + k) * N + nb * 16 + n];
#endif
    }
  }
}
// output N{C/16}HW16 -> C[M][N], the EVTA output read in order (just invalidated: from DRAM, prefetched)
void matmulUnpackC(const int8_t *out, int8_t *C, int M, int N) {
  const int NB = (N + 15) / 16;
  for (int nb = 0; nb < NB; nb++) {
    const int nn = std::min(16, N - nb * 16);
    const int8_t *o = out + (size_t)nb * M * 16;
    int8_t *c = C + nb * 16;
    if (nn == 16) {
#if defined(__aarch64__)
      for (int m = 0; m < M; m++)
        vst1q_s8(c + (size_t)m * N, vld1q_s8(o + m * 16));
#else
      for (int m = 0; m < M; m++)
        memcpy(c + (size_t)m * N, o + m * 16, 16);
#endif
    } else {
      for (int m = 0; m < M; m++)
        memcpy(c + (size_t)m * N, o + m * 16, nn);
    }
  }
}
void *matmulBias(MatMulEvtaBufs &bufs, int Np, int shift) {
  void *biasBuf = matmulBuf(bufs.bias, bufs.biasCap, (size_t)Np * 4);
  if (bufs.biasN != Np || bufs.biasShift != shift) {
    int32_t *bias = (int32_t *)VTABufferGetVirtAddr(biasBuf);
    for (int n = 0; n < Np; n++)
      bias[n] = shift > 0 ? 1 << (shift - 1) : 0;
    VTABufferFlush(biasBuf, 0, (size_t)Np * 4);
    bufs.biasN = Np;
    bufs.biasShift = shift;
  }
  return biasBuf;
}
//#### JO added (2026-11-10): the schedule of the matmul conv (h x w over Kp channels -> Np filters), EVTA_SCHED applied here
//#### (key with the unpadded Np), and Np padded with zero filters to a multiple of nVirtualThread blocks (Q K^T: 198 -> 13
//#### blocks; 2 threads need 14)
int matmulSched(int M, int Kp, int Np, int &vt, int &th, int &tw) {
  const int w = matmulW(M), h = M / w;
  schedOverride(h, w, Kp, Np, 1, 1, vt, th, tw);
  if (vt < 1)
    vt = 1;
  const int NB = Np / 16;
  return (NB + vt - 1) / vt * vt * 16;
}
// the H convs as one EVTA call (gConvBatch)
int matmulConvs(int H, void *const *in, void *const *wgt, void *bias, void *const *out, int M, int Kp, int Np, int shift,
                void *vtaCmdH, int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA) {
  const int w = matmulW(M), h = M / w;
  ConvBatch b;
  b.n = H;
  for (int i = 0; i < H; i++) {
    b.in[i] = in[i];
    b.wgt[i] = wgt[i];
    b.bias[i] = bias;
    b.out[i] = out[i];
  }
  gConvBatch = H > 1 ? &b : nullptr;
  const int rc = convolution_wo_tr((int8_t *)in[0], (int8_t *)wgt[0], (int32_t *)bias, (int8_t *)out[0], 1, h, w, Kp, Np,
                                   1, 1, 0, 1, false, shift > 0, (uint8_t)shift, h, w, vtaCmdH, nVirtualThread,
                                   tileHSize, tileWSize, idEVTA);
  gConvBatch = nullptr;
  return rc;
}
// EVTA_MATMUL_CHECK: C against the integer product; a(m, k) and b(k, n) read the operands
template <typename FA, typename FB>
void matmulCheckOne(const char *what, FA a, FB b, const int8_t *C, int M, int K, int N, int shift) {
  size_t bad = 0;
  for (int m = 0; m < M; m++)
    for (int n = 0; n < N; n++) {
      int64_t acc = shift > 0 ? 1 << (shift - 1) : 0;
      for (int k = 0; k < K; k++)
        acc += (int32_t)a(m, k) * b(k, n);
      acc >>= shift;
      int want = (int)std::max<int64_t>(-128, std::min<int64_t>(127, acc));
      if (gOutLut)   //#### JO added (2026-11-16): the output LUT applied by the EVTA (matmul_evta_qk, the attention Div)
        want = gOutLut[(uint8_t)want];
      if (C[(size_t)m * N + n] != want && bad++ < 5)
        fprintf(stderr, "%s %dx%dx%d [%d][%d]: %d, want %d\n", what, M, K, N, m, n, C[(size_t)m * N + n], want);
    }
  fprintf(stderr, "%s %dx%dx%d shift %d: %zu differ\n", what, M, K, N, shift, bad);
}
} // namespace

int matmul_evta_n(int H, const int8_t *const *A, const int8_t *const *B, int8_t *const *C, int M, int K, int N, int shift,
                  void *vtaCmdH, int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA) {
  if (H < 1 || H > kMaxHeads)
    return -1;
  MatMulLap lap;
  // const int Kp = (K + 15) / 16 * 16, Np = (N + 15) / 16 * 16;
  const int Kp = (K + 15) / 16 * 16, Np = matmulSched(M, Kp, (N + 15) / 16 * 16, nVirtualThread, tileHSize, tileWSize);
  thread_local MatMulEvtaBufs bufs;
  void *in[kMaxHeads], *wgt[kMaxHeads], *out[kMaxHeads];
  for (int i = 0; i < H; i++) {
    in[i] = matmulBuf(bufs.in[i], bufs.inCap[i], (size_t)M * Kp);
    wgt[i] = matmulBuf(bufs.wgt[i], bufs.wgtCap[i], (size_t)Np * Kp);
    out[i] = matmulBuf(bufs.out[i], bufs.outCap[i], (size_t)M * Np);
  }
  for (int i = 0; i < H; i++)
    matmulPackA(A[i], (int8_t *)VTABufferGetVirtAddr(in[i]), M, K);
  lap(0);
  for (int i = 0; i < H; i++) {
    matmulPackB(B[i], (int8_t *)VTABufferGetVirtAddr(wgt[i]), K, N);
    //#### JO added (2026-11-10): the zero filter blocks of matmulSched's padding (reused buffers keep old contents)
    const size_t used = (size_t)(N + 15) / 16 * 16 * Kp;
    if ((size_t)Np * Kp > used)
      memset((int8_t *)VTABufferGetVirtAddr(wgt[i]) + used, 0, (size_t)Np * Kp - used);
  }
  lap(1);
  void *bias = matmulBias(bufs, Np, shift);
  lap(2);
  for (int i = 0; i < H; i++) {
    VTABufferFlush(in[i], 0, (size_t)M * Kp);
    wclipBuf(wgt[i], (size_t)Np * Kp);   //#### JO: wclip (2026-12-07)
    VTABufferFlush(wgt[i], 0, (size_t)Np * Kp);
  }
  lap(3);
  const int rc = matmulConvs(H, in, wgt, bias, out, M, Kp, Np, shift, vtaCmdH, nVirtualThread, tileHSize, tileWSize,
                             idEVTA);
  lap(4);
  for (int i = 0; i < H; i++)
    VTABufferInvalidate(out[i], 0, (size_t)M * Np);
  lap(5);
  for (int i = 0; i < H; i++)
    matmulUnpackC((const int8_t *)VTABufferGetVirtAddr(out[i]), C[i], M, N);
  lap(6);
  if (lap.on) {
    gMatMulCalls++;
    gMatMulHeads += H;
  }
  if (matmulCheck())
    for (int i = 0; i < H; i++) {
      const int8_t *a = A[i], *b = B[i];
      matmulCheckOne("matmul_evta", [&](int m, int k) { return a[(size_t)m * K + k]; },
                     [&](int k, int n) { return b[(size_t)k * N + n]; }, C[i], M, K, N, shift);
    }
  return rc;
}

int matmul_evta(const int8_t *A, const int8_t *B, int8_t *C, int M, int K, int N, int shift, void *vtaCmdH,
                int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA) {
  return matmul_evta_n(1, &A, &B, &C, M, K, N, shift, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA);
}

//#### JO added (2026-11-16, docs/deit_optimization.md 6.8): A x V of H heads with V and the output in the EVTA layout
//#### (VTASave -vta-attn-keep-layout): V is the value conv's output [H dh / 16][K][16] (K key rows); the filter block (nb, kb)
//#### of head i is the 16 x 16 transpose of rows kb * 16 .. of its channel block i dh / 16 + nb (no NHWC copy, no head
//#### transpose, no slice copies); head i's output [dh / 16][M][16] is written into outbuf at i dh M bytes, the input of the
//#### out-proj conv in its layout [H dh / 16][M][16] (no transposes). A as matmul_evta_n (row-major [M][K] per head).
int matmul_evta_av(const int8_t *const *A, void *vbuf, void *outbuf, int H, int M, int K, int dh, int shift,
                   void *vtaCmdH, int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA) {
  if (H < 1 || H > kMaxHeads || dh % 16)
    return -1;
  MatMulLap lap;
  const int Kp = (K + 15) / 16 * 16, KB = Kp / 16, DB = dh / 16;
  const int Np = matmulSched(M, Kp, dh, nVirtualThread, tileHSize, tileWSize);
  thread_local MatMulEvtaBufs bufs;
  void *in[kMaxHeads], *wgt[kMaxHeads], *out[kMaxHeads];
  const bool direct = Np == dh;   // else each head into its own buffer, the first dh channels copied
  for (int i = 0; i < H; i++) {
    in[i] = matmulBuf(bufs.in[i], bufs.inCap[i], (size_t)M * Kp);
    wgt[i] = matmulBuf(bufs.wgt[i], bufs.wgtCap[i], (size_t)Np * Kp);
    out[i] = direct ? VTABufferView(outbuf, (size_t)i * dh * M) : matmulBuf(bufs.out[i], bufs.outCap[i], (size_t)M * Np);
  }
  for (int i = 0; i < H; i++)
    matmulPackA(A[i], (int8_t *)VTABufferGetVirtAddr(in[i]), M, K);
  lap(0);
  VTABufferInvalidate(vbuf, 0, (size_t)H * dh * K);
  const int8_t *vv = (const int8_t *)VTABufferGetVirtAddr(vbuf);
  for (int i = 0; i < H; i++) {
    int8_t *w = (int8_t *)VTABufferGetVirtAddr(wgt[i]);
    for (int nb = 0; nb < DB; nb++) {
      const int8_t *blk = vv + (size_t)(i * DB + nb) * K * 16;   // rows k of 16 channels
      for (int kb = 0; kb < KB; kb++) {
        const int nk = std::min(16, K - kb * 16);
        int8_t *o = w + ((size_t)nb * KB + kb) * 256;
#if defined(__aarch64__)
        uint8x16_t R[16];
        for (int k = 0; k < 16; k++)
          R[k] = k < nk ? vld1q_u8((const uint8_t *)blk + (size_t)(kb * 16 + k) * 16) : vdupq_n_u8(0);
        transpose16x16(R, o);
#else
        memset(o, 0, 256);
        for (int k = 0; k < nk; k++)
          for (int n = 0; n < 16; n++)
            o[n * 16 + k] = blk[(size_t)(kb * 16 + k) * 16 + n];
#endif
      }
    }
    if ((size_t)Np * Kp > (size_t)dh * Kp)   // matmulSched's padding
      memset(w + (size_t)dh * Kp, 0, (size_t)(Np - dh) * Kp);
  }
  lap(1);
  void *bias = matmulBias(bufs, Np, shift);
  lap(2);
  for (int i = 0; i < H; i++) {
    VTABufferFlush(in[i], 0, (size_t)M * Kp);
    wclipBuf(wgt[i], (size_t)Np * Kp);   //#### JO: wclip (2026-12-07)
    VTABufferFlush(wgt[i], 0, (size_t)Np * Kp);
  }
  lap(3);
  const int rc = matmulConvs(H, in, wgt, bias, out, M, Kp, Np, shift, vtaCmdH, nVirtualThread, tileHSize, tileWSize,
                             idEVTA);
  lap(4);
  int8_t *ob = (int8_t *)VTABufferGetVirtAddr(outbuf);
  if (!direct) {
    for (int i = 0; i < H; i++) {
      VTABufferInvalidate(out[i], 0, (size_t)M * Np);
      memcpy(ob + (size_t)i * dh * M, VTABufferGetVirtAddr(out[i]), (size_t)dh * M);
    }
    VTABufferFlush(outbuf, 0, (size_t)H * dh * M);
  }
  lap(5);
  if (direct)
    for (int i = 0; i < H; i++)
      VTABufferViewFree(out[i]);
  lap(6);
  if (lap.on) {
    gMatMulCalls++;
    gMatMulHeads += H;
  }
  if (matmulCheck()) {
    VTABufferInvalidate(outbuf, 0, (size_t)H * dh * M);
    std::vector<int8_t> c((size_t)M * dh);
    for (int i = 0; i < H; i++) {
      for (int m = 0; m < M; m++)
        for (int n = 0; n < dh; n++)
          c[(size_t)m * dh + n] = ob[(size_t)i * dh * M + ((size_t)(n / 16) * M + m) * 16 + n % 16];
      const int8_t *a = A[i];
      matmulCheckOne("matmul_evta_av", [&](int m, int k) { return a[(size_t)m * K + k]; },
                     [&](int k, int n) { return vv[((size_t)(i * DB + n / 16) * K + k) * 16 + n % 16]; }, c.data(), M,
                     K, dh, shift);
    }
  }
  return rc;
}
int matmul_evta_qk(void *qbuf, void *kbuf, int8_t *const *C, int H, int M, int dh, int shift, void *vtaCmdH,
                   int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA) {
  if (H < 1 || H > kMaxHeads || dh % 16)
    return -1;
  MatMulLap lap;
  // const int KB = dh / 16, Np = (M + 15) / 16 * 16, NB = Np / 16;
  const int KB = dh / 16, Np = matmulSched(M, dh, (M + 15) / 16 * 16, nVirtualThread, tileHSize, tileWSize), NB = Np / 16;
  thread_local MatMulEvtaBufs bufs;
  void *in[kMaxHeads], *wgt[kMaxHeads], *out[kMaxHeads];
  for (int i = 0; i < H; i++) {
    in[i] = VTABufferView(qbuf, (size_t)i * KB * M * 16);
    wgt[i] = matmulBuf(bufs.wgt[i], bufs.wgtCap[i], (size_t)Np * dh);
    out[i] = matmulBuf(bufs.out[i], bufs.outCap[i], (size_t)M * Np);
  }
  lap(0);
  // key head i, filter block (nb, kb) = rows nb * 16 .. of channel block i * KB + kb of the key conv's output
  const int8_t *kv = (const int8_t *)VTABufferGetVirtAddr(kbuf);
  for (int i = 0; i < H; i++) {
    int8_t *w = (int8_t *)VTABufferGetVirtAddr(wgt[i]);
    for (int nb = 0; nb < NB; nb++) {
      // const int rows = std::min(16, M - nb * 16);
      const int rows = std::max(0, std::min(16, M - nb * 16));  //#### JO changed (2026-11-10): 0 in matmulSched's padding
      for (int kb = 0; kb < KB; kb++) {
        int8_t *o = w + ((size_t)nb * KB + kb) * 256;
        memcpy(o, kv + (((size_t)(i * KB + kb)) * M + nb * 16) * 16, (size_t)rows * 16);
        if (rows < 16)
          memset(o + rows * 16, 0, (size_t)(16 - rows) * 16);
      }
    }
  }
  lap(1);
  void *bias = matmulBias(bufs, Np, shift);
  lap(2);
  for (int i = 0; i < H; i++) {   //#### JO: { } (2026-12-07, wclip)
    wclipBuf(wgt[i], (size_t)Np * dh);   //#### JO: wclip (2026-12-07)
    VTABufferFlush(wgt[i], 0, (size_t)Np * dh);
  }
  lap(3);
  const int rc = matmulConvs(H, in, wgt, bias, out, M, dh, Np, shift, vtaCmdH, nVirtualThread, tileHSize, tileWSize,
                             idEVTA);
  lap(4);
  for (int i = 0; i < H; i++)
    VTABufferInvalidate(out[i], 0, (size_t)M * Np);
  lap(5);
  for (int i = 0; i < H; i++)
    matmulUnpackC((const int8_t *)VTABufferGetVirtAddr(out[i]), C[i], M, M);
  lap(6);
  for (int i = 0; i < H; i++)
    VTABufferViewFree(in[i]);
  if (lap.on) {
    gMatMulCalls++;
    gMatMulHeads += H;
  }
  if (matmulCheck()) {
    const int8_t *qv = (const int8_t *)VTABufferGetVirtAddr(qbuf);
    for (int i = 0; i < H; i++)
      matmulCheckOne("matmul_evta_qk",
                     [&](int m, int k) { return qv[(((size_t)(i * KB + k / 16)) * M + m) * 16 + k % 16]; },
                     [&](int k, int n) { return kv[(((size_t)(i * KB + k / 16)) * M + n) * 16 + k % 16]; }, C[i],
                     M, dh, M, shift);
  }
  return rc;
}

//#### JO added (2026-10-31): conv + elementadd (+ relu) in one EVTA call, see ConvResidual. output may be residual
//#### (in place: each tile reads its residual before it stores), not input.
//#### JO added (2026-11-02): conv (with relu) + max pool 3x3 / stride 2 / pad 1 in one EVTA call (ConvPool). output: the
//#### conv's output buffer, written only when the shapes do not fit the fusion (then the conv, then maxpool_evta on it).
//#### EVTA_RES_CHECK=1: also runs the conv into output and the CPU maxpool on it, and compares with the fused output.
int convolution_wo_tr_pool(int8_t* input, int8_t *kernel, int32_t *bias, int8_t *output, int N, int H, int W, int C, int KN, int KH, int KW, int pad_size,
                           int stride_size, bool doRelu, bool doBias, uint8_t shift, int out_h, int out_w, void* vtaCmdH,
                           int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA,
                           int8_t *pool_out, int poolK, int poolStride, int poolPad) {
  const int PH = (out_h + 2 * poolPad - poolK) / poolStride + 1, PW = (out_w + 2 * poolPad - poolK) / poolStride + 1;
  // acc per thread: the tile with its halo, the bias entries and the pooled area, nFilterinLoop blocks as conv_kernel
  //#### JO changed (2026-12-11, docs/resnet50_optimization.md §5.10): the largest nF whose tiles with halo, bias entries and pooled
  //#### areas fit (was: nF from the tile alone, then the check below with the bias / pooled entries failed for a large tile
  //#### whose smaller nF fits, e.g. conv0 28 x 28: 2 x 1,038 > 2,048, 1 x 1,038 fits; conv_kernel picks its own nF)
  uint32_t nF = 0;
  //#### JO added (2026-12-26, docs/savta_performance_analysis.md §6.7): the EVTA_SCHED override before the check below (it was
  //#### applied only in convolution_wo_tr_impl, so the check saw the bundle's schedule: an override could not bring back a fusion
  //#### the bundle's schedule lost, and an override the check would refuse still ran fused)
  schedOverride(H, W, C, KN, KH, stride_size, nVirtualThread, tileHSize, tileWSize);
  //#### JO added (2026-12-26): spool: the pool in the STORE (conv_kernel's sPool, the same conditions): no pooled area in acc.
  //#### Without it conv0 2 threads / 28 x 28 (841 + 1 entries per thread, 1,024 there) counted 1,038 and did not fuse: the conv
  //#### and maxpool_evta apart, Resnet50Tv 11.12 instead of 9.69 ms
  const bool spool = evtaStorePool() && evtaRequant() && tileWSize / 2 <= 64 && tileHSize + 1 <= 255 && tileWSize + 1 <= 255;
  const uint32_t poolArea = spool ? 0 : tileHSize * tileWSize / 4;
  if (nVirtualThread > 0 && tileHSize > 0 && tileWSize > 0) {
    // const uint32_t per = (tileHSize + 1) * (tileWSize + 1) + 1 + tileHSize * tileWSize / 4;
    const uint32_t per = (tileHSize + 1) * (tileWSize + 1) + 1 + poolArea;
    nF = std::min<uint32_t>(KN / nVirtualThread / 16, 2048 / nVirtualThread / per);
    for (; nF > 0; nF--)
      if ((KN / 16) % (nF * nVirtualThread) == 0)
        break;
  }
  //#### JO changed (2026-11-17): also 2 x 2 / 2 / pad 0 (VGG16; VTASave findPoolFusions after any EVTA conv)
  const bool k3 = poolK == 3 && poolStride == 2 && poolPad == 1, k2 = poolK == 2 && poolStride == 2 && poolPad == 0;
  const bool fits = N == 1 && doRelu && (k3 || k2) && KN % 16 == 0 && nF > 0 &&
                    tileHSize % 2 == 0 && tileWSize % 2 == 0 && out_h % tileHSize == 0 && out_w % tileWSize == 0 &&
                    //#### JO changed (2026-11-17): evtaMinTile (1 on the systolic GEMM), the halo only for the 3 x 3 pool
                    tileHSize + (k3 ? 1 : 0) >= (int)evtaMinTile(MIN_H_SIZE) &&
                    tileWSize + (k3 ? 1 : 0) >= (int)evtaMinTile(MIN_W_SIZE) &&
                    // (tileHSize + 1) * (tileWSize + 1) * nF + nF + tileHSize * tileWSize / 4 * nF <= 2048 / (uint32_t)nVirtualThread;
                    (tileHSize + 1) * (tileWSize + 1) * nF + nF + poolArea * nF <= 2048 / (uint32_t)nVirtualThread;   //#### JO: poolArea (2026-12-26)
  static int check = -1;
  if (check < 0) {
    const char *e = getenv("EVTA_RES_CHECK");
    check = e && atoi(e) > 0;
  }
  int rc = 0;
  if (fits) {
    ConvPool pool = {pool_out, (uint32_t)PH, (uint32_t)PW, 0, 0, 0, 0, false, false, (uint32_t)poolK};
    rc = convolution_wo_tr_impl(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu,
                                doBias, shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA,
                                nullptr, &pool);
  }
  if (!fits || check) {
    rc |= convolution_wo_tr(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu, doBias,
                            shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA);
    if (!fits)
      return rc | maxpool_evta(output, pool_out, N, out_h, out_w, KN, poolK, poolK, poolPad, poolStride, vtaCmdH, idEVTA);
    size_t no = (size_t)KN * PH * PW, ni = (size_t)KN * out_h * out_w;
    VTABufferInvalidate(output, 0, ni);
    VTABufferInvalidate(pool_out, 0, no);
    std::vector<int8_t> ref(no);
    maxpool((int8_t *)VTABufferGetVirtAddr(output), ref.data(), KN / 16, out_h, out_w, 16, poolK, poolK, poolPad,
            poolStride);
    const int8_t *o = (const int8_t *)VTABufferGetVirtAddr(pool_out);
    size_t bad = 0, first = no;
    for (size_t i = 0; i < no; i++)
      if (o[i] != ref[i]) {
        if (!bad)
          first = i;
        bad++;
      }
    printf("EVTA_RES_CHECK conv %dx%dx%d -> %d + maxpool k%d s%d p%d: %zu of %zu differ", out_h, out_w, C, KN, poolK,
           poolStride, poolPad, bad, no);
    if (bad)
      printf(" (first at %zu: fused %d, conv + cpu maxpool %d)", first, o[first], ref[first]);
    printf("\n");
  }
  return rc;
}

//#### JO changed (2026-11-14): convResidualCpuAdd (the conv + CPU add without relu or requantize) is convEpilogue's CPU path now
int convolution_wo_tr_res(int8_t* input, int8_t *kernel, int32_t *bias, int8_t *output, int N, int H, int W, int C, int KN, int KH, int KW, int pad_size,
                          int stride_size, bool doRelu, bool doBias, uint8_t shift, int out_h, int out_w,
                          int8_t *residual, int convShl, int resShl, int sumShr, int sumRelu,
                          void* vtaCmdH, int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA) {
  //#### JO changed (2026-11-05): sumRelu 0 = no relu, 1 = relu, 1 + q = relu, then << q and clip to 127 (the relu's output
  //#### scale is the sum's / 2^q; was bool, the bundles generated before pass 0 / 1)
  if (convShl < 0 || convShl > 8 || resShl < 0 || resShl > RES_MAX_SHL || sumShr < 0 || sumShr > 15 || N != 1 ||
      sumRelu < 0 || sumRelu > 8) {
    printf("convolution_wo_tr_res: unsupported shifts conv %d residual %d sum %d (N %d)\n", convShl, resShl, sumShr, N);
    return -1;
  }
  //#### JO changed (2026-11-14): as an epilogue program (convEpilogue): ADD, RQ round 2 (half away from zero as the CPU
  //#### elemadd's std::round; lowerEpilogue makes it round 1 under a relu, the same result), relu: CLIP 0..127, relu to a
  //#### 2^q smaller scale: SHL q, CLIP. Without a relu on a bitstream without the requantize the CPU adds (as before).
  // ConvResidual res = {residual, getIdentityWeights(idEVTA), (uint32_t)resShl, (uint32_t)convShl, (uint32_t)sumShr,
  //                     sumRelu > 0, sumRelu > 1 ? (uint32_t)sumRelu - 1 : 0};
  VTAEpilogue E = {};
  E.t[0] = residual;
  E.s[E.n++] = {VTA_EPI_ADD, 0, convShl, resShl, 0};
  E.s[E.n++] = {VTA_EPI_RQ, sumShr ? 2 : 0, sumShr, -128, 127};
  if (sumRelu)
    E.s[E.n++] = {VTA_EPI_CLIP, 0, 127, 0, 0};
  if (sumRelu > 1) {
    E.s[E.n++] = {VTA_EPI_SHL, sumRelu - 1, 0, 0, 0};
    E.s[E.n++] = {VTA_EPI_CLIP, -128, 127, 0, 0};
  }
  //#### EVTA_RES_CHECK=1: also run the plain conv into a scratch buffer and the CPU elemadd + relu on it
  //#### (std::round as CPUBundle elemadd), compare with the fused output and print the mismatches
  static int check = -1;
  if (check < 0) {
    const char *e = getenv("EVTA_RES_CHECK");
    check = e && atoi(e) > 0;
  }
  if (!check)
    return convEpilogue(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu, doBias,
                      shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA, E, false);
  size_t n = (size_t)out_h * out_w * KN;
  VTABufferInvalidate(residual, 0, n);
  std::vector<int8_t> r((int8_t *)VTABufferGetVirtAddr(residual), (int8_t *)VTABufferGetVirtAddr(residual) + n);
  int rc = convEpilogue(input, kernel, bias, output, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu, doBias,
                      shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA, E, false);
  void *tmp = VTABufferAlloc(n);
  convolution_wo_tr_impl(input, kernel, bias, (int8_t *)tmp, N, H, W, C, KN, KH, KW, pad_size, stride_size, doRelu,
                         doBias, shift, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA, nullptr);
  VTABufferInvalidate(output, 0, n);
  VTABufferInvalidate(tmp, 0, n);
  const int8_t *o = (const int8_t *)VTABufferGetVirtAddr(output), *c = (const int8_t *)VTABufferGetVirtAddr(tmp);
  size_t bad = 0, first = n;
  for (size_t i = 0; i < n; i++) {
    float v = std::round(std::ldexp((float)c[i], convShl - sumShr) + std::ldexp((float)r[i], resShl - sumShr));
    v = v > 127 ? 127 : (v < -128 ? -128 : v);
    if (sumRelu && v < 0)
      v = 0;
    if (sumRelu > 1)
      v = std::min(v * (float)(1 << (sumRelu - 1)), 127.f);
    if ((int8_t)v != o[i]) {
      if (!bad)
        first = i;
      bad++;
    }
  }
  printf("EVTA_RES_CHECK %dx%dx%d -> %d, shl %d/%d shr %d: %zu of %zu differ", H, W, C, KN, convShl, resShl, sumShr,
         bad, n);
  if (bad)
    printf(" (first at %zu: fused %d, conv %d residual %d)", first, o[first], c[first], r[first]);
  printf("\n");
  VTABufferFree(tmp);
  return rc;
}


//#### JO added (2026-11-08, docs/evta_runtime_compare.md 7.21): depthwise conv (group = C = KN) on the EVTA, see ConvDw.
//#### input / output VTA buffers in the EVTA layout (C % 16 == 0), N = 1, square pads: pad = top = left, the bottom / right
//#### pad follows from out_h / out_w (TF SAME stride 2: pad 0, one row / column at the end), dilation 1. kernel: per
//#### 16-channel block KH x KW wgt entries diag(w[c][ky][kx]); bias int32 per channel with the rounding 2^(shift - 1);
//#### shift int32 per channel (0..31); out = clip((bias + sum) >> shift, lo, hi). The schedule (nVirtualThread, tiles)
//#### is shrunk until a block fits (an odd number of blocks: nVirtualThread 1); EVTA_SCHED takes it with KN 0.
//#### EVTA_RES_CHECK=1 compares with a CPU loop of the same arithmetic.
//#### JO added (2026-11-24, docs/evta_dw_unit.md 3): the window-mode weights of a depthwise kernel buffer (bundle layout:
//#### block b, tap ky * KW + kx at entry b * KH * KW + tap, diagonal byte (c % 16) * 17) -> entry b * KH + ky, byte j * 16 + kx.
//#### Made once per kernel buffer. 2026-11-25: the entry is dropped when VTABufferFree gets the kernel's address
//#### (VTABufferFreeHook; a freed buffer's address can come back from the pool with other taps). Before, every call
//#### invalidated and re-read the whole kernel to compare the taps: +0.05 ms per call at 576 / 960 channels (board, 375 MHz).
extern "C" void (*VTABufferFreeHook)(void *);
static std::mutex dwWinMutex;
static std::map<void *, void *> dwWinBufs;   // kernel -> window-mode weights
static void dwWindowFreed(void *buf) {
  void *w = nullptr;
  {
    std::lock_guard<std::mutex> g(dwWinMutex);
    auto it = dwWinBufs.find(buf);
    if (it == dwWinBufs.end()) return;
    w = it->second;
    dwWinBufs.erase(it);
  }
  VTABufferFree(w);
}
static void *dwWindowWeights(void *kernel, int C, int KH, int KW) {
  std::lock_guard<std::mutex> g(dwWinMutex);
  VTABufferFreeHook = dwWindowFreed;
  void *&e = dwWinBufs[kernel];
  if (e) return e;
  VTABufferInvalidate(kernel, 0, (size_t)(C / 16) * KH * KW * 256);
  const int8_t *k = (const int8_t *)VTABufferGetVirtAddr(kernel);
  const size_t nb = (size_t)(C / 16) * KH * 256;
  e = VTABufferAlloc(nb);
  int8_t *w = (int8_t *)VTABufferGetVirtAddr(e);
  memset(w, 0, nb);
  for (int blk = 0; blk < C / 16; blk++)
    for (int ky = 0; ky < KH; ky++)
      for (int j = 0; j < 16; j++)
        for (int kx = 0; kx < KW; kx++)
          w[((size_t)blk * KH + ky) * 256 + j * 16 + kx] = k[((size_t)blk * KH * KW + ky * KW + kx) * 256 + j * 17];
  VTABufferFlush(e, 0, nb);
  return e;
}

int dw_convolution_evta(int8_t *input, void *kernel, void *bias, void *shift, int8_t *output, int N, int H, int W, int C,
                        int KH, int KW, int pad, int stride, int out_h, int out_w, int lo, int hi, void *vtaCmdH,
                        int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA) {
  if (N != 1 || C % 16 || pad < 0 || pad >= KH || pad >= KW || (out_h - 1) * stride + KH > H + pad + KH - 1 ||
      (out_w - 1) * stride + KW > W + pad + KW - 1) {
    printf("dw_convolution_evta: unsupported shape N %d C %d pad %d out %dx%d\n", N, C, pad, out_h, out_w);
    return -1;
  }
  schedOverride(H, W, C, 0, KH, stride, nVirtualThread, tileHSize, tileWSize);
  if (nVirtualThread < 1 || (C / 16) % nVirtualThread) nVirtualThread = 1;
  tileHSize = std::max(1, std::min(tileHSize, out_h));
  tileWSize = std::max(1, std::min(tileWSize, out_w));
  // one block per thread: acc tile + 2 entries, inp input tile (minimum tile as conv_kernel pads to it)
  for (;;) {
    uint32_t th = std::max<uint32_t>(tileHSize, evtaMinTile(MIN_H_SIZE)), tw = std::max<uint32_t>(tileWSize, evtaMinTile(MIN_W_SIZE));
    uint32_t inT = ((th - 1) * stride + KH) * ((tw - 1) * stride + KW);
    if (th * tw + 2 <= 2048u / nVirtualThread && inT <= 2048u / nVirtualThread) break;
    if (tileWSize >= tileHSize && tileWSize > 1) tileWSize = (tileWSize + 1) / 2;
    else if (tileHSize > 1) tileHSize = (tileHSize + 1) / 2;
    else if (nVirtualThread > 1) nVirtualThread = 1;
    else { printf("dw_convolution_evta: no schedule\n"); return -1; }
  }
  ConvDw d = {shift, lo, hi};
  //#### JO added (2026-11-24, docs/evta_dw_unit.md): 3 x 3 in window mode on a "_dw" bitstream when a tile's uops (rows x
  //#### input pixels of a row) fit a quarter of the uop buffer; the weights rearranged once per kernel buffer
  {
    const uint32_t th = std::max<uint32_t>(tileHSize, evtaMinTile(MIN_H_SIZE)), tw = std::max<uint32_t>(tileWSize, evtaMinTile(MIN_W_SIZE));
    if (KH == 3 && KW == 3 && VTAHasDwUnit() && th * ((tw - 1) * stride + KW) <= GEMM_UOP_BUFF_DEPTH / 4)
      d.winW = dwWindowWeights(kernel, C, KH, KW);
  }
  int rc = convolution_wo_tr_impl(input, (int8_t *)kernel, (int32_t *)bias, output, N, H, W, C, C, KH, KW, pad, stride,
                                  false, true, 0, out_h, out_w, vtaCmdH, nVirtualThread, tileHSize, tileWSize, idEVTA,
                                  nullptr, nullptr, &d);
  static int check = -1;
  if (check < 0) {
    const char *e = getenv("EVTA_RES_CHECK");
    check = e && atoi(e) > 0;
  }
  if (!check)
    return rc;
  const size_t ni = (size_t)C * H * W, no = (size_t)C * out_h * out_w, KK = KH * KW;
  VTABufferInvalidate(input, 0, ni);
  VTABufferInvalidate(output, 0, no);
  const int8_t *in = (const int8_t *)VTABufferGetVirtAddr(input), *o = (const int8_t *)VTABufferGetVirtAddr(output);
  const int8_t *k = (const int8_t *)VTABufferGetVirtAddr(kernel);
  const int32_t *b = (const int32_t *)VTABufferGetVirtAddr(bias), *sh = (const int32_t *)VTABufferGetVirtAddr(shift);
  size_t bad = 0, first = no;
  int got = 0, want = 0;
  for (int c = 0; c < C; c++)
    for (int y = 0; y < out_h; y++)
      for (int x = 0; x < out_w; x++) {
        int32_t acc = b[c];
        for (int ky = 0; ky < KH; ky++)
          for (int kx = 0; kx < KW; kx++) {
            int iy = y * stride - pad + ky, ix = x * stride - pad + kx;
            if (iy < 0 || iy >= H || ix < 0 || ix >= W) continue;
            int8_t w = k[((size_t)(c / 16) * KK + ky * KW + kx) * 256 + (c % 16) * 17];
            acc += (int32_t)w * in[(((size_t)(c / 16) * H + iy) * W + ix) * 16 + c % 16];
          }
        int32_t v = acc >> sh[c];
        v = v < lo ? lo : v > hi ? hi : v;
        size_t i = (((size_t)(c / 16) * out_h + y) * out_w + x) * 16 + c % 16;
        if (o[i] != (int8_t)v) {
          if (!bad) { first = i; got = o[i]; want = v; }
          bad++;
        }
      }
  printf("EVTA_RES_CHECK depthwise %dx%dx%d k%d s%d p%d: %zu of %zu differ", H, W, C, KH, stride, pad, bad, no);
  if (bad) printf(" (first at %zu: evta %d, cpu %d)", first, got, want);
  printf("\n");
  return rc;
}

//#### JO added (2026-10-31): max pool on the EVTA (maxpool_evta), for an input >= 0 (the output of a conv with relu).
//#### Input and output in the EVTA layout N{C/16}HW16 (VTA buffers). The output is cut into tiles of oh x ow pixels of
//#### one 16-channel block; a tile LOADs its input window ((oh-1)*s+K) x ((ow-1)*s+K) with the halo (neighbouring
//#### tiles read the overlapping rows/columns again, the outputs do not overlap) and the zero padding of the image
//#### border (LOAD pad = 0: the same max as the CPU's in-bounds max because the input is >= 0), moves it into the acc
//#### buffer with the identity-weight GEMM, sets the output to 0 and takes ALU MAX (acc, acc) over the K x K window
//#### positions, then STOREs the output. One ALU instruction per window position (a 2-level loop over the output
//#### pixels, one uop): consecutive uops then write different acc entries, as in the conv's ALU instructions
//#### (K x K uops in one loop iteration would write the same entry back to back through the ALU pipeline).
//#### Two tiles at a time in the two halves of inp / acc (load, compute and store of the two overlap).
struct PoolMaxContext {
  uint32_t out_, in_, oh_, ow_, iw_, stride_;  // in_ = input entry of window position (dy, dx) of output pixel 0
  bool operator==(PoolMaxContext &op) {
    return out_ == op.out_ && in_ == op.in_ && oh_ == op.oh_ && ow_ == op.ow_ && iw_ == op.iw_ &&
           stride_ == op.stride_;
  }
};
int alu_poolmax(void *param, VTACommandHandle cmdh) {
  PoolMaxContext *p = (PoolMaxContext *)(param);
  VTAUopLoopBegin(cmdh, p->oh_, p->ow_, p->stride_ * p->iw_, 0);
  VTAUopLoopBegin(cmdh, p->ow_, 1, p->stride_, 0);
  VTAUopPush(cmdh, 1, 0, p->out_, p->in_, 0, RES_ALU_MAX, 0, 0);
  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);
  return 0;
}
struct PoolMaxUopHandle {
  PoolMaxContext ctx;
  void *uopHandle[2];
  PoolMaxUopHandle() { uopHandle[0] = nullptr; }
};
std::vector<PoolMaxUopHandle *> vPoolMaxUopHandle[4];

static void pushReset(VTACommandHandle &cmdh, uint32_t idEVTA, uint32_t base, uint32_t size) {
  ResetAcc reset;
  reset.base_ = base;
  reset.size_ = size;
  void **h = nullptr;
  for (auto u : vResetUopHandle[idEVTA])
    if (u->strReset == reset) { h = u->uopHandle_reset; break; }
  if (!h) {
    auto u = new ResetUopHandle();
    u->strReset = reset;
    h = u->uopHandle_reset;
    vResetUopHandle[idEVTA].push_back(u);
  }
  VTAPushGEMMOp(cmdh, h, &reset_acc, &reset, 0);
}

static void pushPoolMax(VTACommandHandle &cmdh, uint32_t idEVTA, const PoolMaxContext &c) {
  PoolMaxContext ctx = c;
  void **h = nullptr;
  for (auto u : vPoolMaxUopHandle[idEVTA])
    if (u->ctx == ctx) { h = u->uopHandle; break; }
  if (!h) {
    auto u = new PoolMaxUopHandle();
    u->ctx = ctx;
    h = u->uopHandle;
    vPoolMaxUopHandle[idEVTA].push_back(u);
  }
  VTAPushALUOp(cmdh, h, &alu_poolmax, &ctx, 0);
}

//#### JO changed (2026-12-17, docs/evta_model_zoo.md, maxpool_evta2): the four pads on their own (padT / padL before,
//#### padB / padR after: TF SAME pools pad only after, ceil-mode pools more after than before); was one pad for all
//static int maxpool_evta_run(int8_t *input, int8_t *output, int H, int W, int C, int K, int pad, int stride,
//                            VTACommandHandle vtaCmdH, uint32_t idEVTA) {
static int maxpool_evta_run(int8_t *input, int8_t *output, int H, int W, int C, int K, int padT, int padL, int padB,
                            int padR, int stride, VTACommandHandle vtaCmdH, uint32_t idEVTA) {
  const uint32_t ACC_HALF = 2048 / 2, INP_HALF = 2048 / 2;  // as conv_kernel (ACC_MEM_ENTRY, INP_MEM_ENTRY)
  //const int OH = (H + 2 * pad - K) / stride + 1, OW = (W + 2 * pad - K) / stride + 1;
  const int OH = (H + padT + padB - K) / stride + 1, OW = (W + padL + padR - K) / stride + 1;
  // the largest tile (full rows first) whose input window and output fit one half of acc (and of inp)
  int ow = OW, oh = 0;
  for (; ow > 0; ow--) {
    uint32_t iw = (ow - 1) * stride + K;
    for (oh = OH; oh > 0; oh--) {
      uint32_t ih = (oh - 1) * stride + K;
      if (ih * iw <= INP_HALF && ih * iw + oh * ow <= ACC_HALF)
        break;
    }
    if (oh > 0)
      break;
  }
  if (ow == 0)
    return -1;
  struct Tile { int cb, oy, ox, oh, ow; };
  std::vector<Tile> tiles;
  for (int cb = 0; cb < C / 16; cb++)
    for (int oy = 0; oy < OH; oy += oh)
      for (int ox = 0; ox < OW; ox += ow)
        tiles.push_back({cb, oy, ox, std::min(oh, OH - oy), std::min(ow, OW - ox)});

  VTASetDebugMode(vtaCmdH, 0);
  VTALoadBuffer2D(vtaCmdH, getIdentityWeights(idEVTA), 0, 1, 1, 1, 0, 0, 0, 0, RES_WGT_ENTRY, 1);
  for (size_t g = 0; g < tiles.size(); g += 2) {
    size_t n = std::min<size_t>(2, tiles.size() - g);
    for (size_t t = 0; t < n; t++)
      VTADepPush(vtaCmdH, 2, 1);
    for (size_t t = 0; t < n; t++) {
      const Tile &T = tiles[g + t];
      int iw = (T.ow - 1) * stride + K, ih = (T.oh - 1) * stride + K;
      //int y0 = T.oy * stride - pad, x0 = T.ox * stride - pad;
      int y0 = T.oy * stride - padT, x0 = T.ox * stride - padL;
      int yb = std::max(0, -y0), xb = std::max(0, -x0);
      int ys = std::min(H, y0 + ih) - std::max(0, y0), xs = std::min(W, x0 + iw) - std::max(0, x0);
      VTADepPop(vtaCmdH, 2, 1);
      VTALoadBuffer2D(vtaCmdH, input, (uint32_t)(T.cb * H * W + std::max(0, y0) * W + std::max(0, x0)), xs, ys, W,
                      xb, yb, iw - xb - xs, ih - yb - ys, t * INP_HALF, 2);
      VTADepPush(vtaCmdH, 1, 2);
    }
    for (size_t t = 0; t < n; t++) {
      const Tile &T = tiles[g + t];
      uint32_t iw = (T.ow - 1) * stride + K, ih = (T.oh - 1) * stride + K;
      uint32_t aIn = t * ACC_HALF, aOut = aIn + ih * iw;
      VTADepPop(vtaCmdH, 1, 2);
      pushReset(vtaCmdH, idEVTA, aIn, ih * iw + T.oh * T.ow);
      pushResGemm(vtaCmdH, idEVTA, aIn, t * INP_HALF, ih * iw);
      for (int dy = 0; dy < K; dy++)
        for (int dx = 0; dx < K; dx++)
          pushPoolMax(vtaCmdH, idEVTA, {aOut, aIn + dy * iw + dx, (uint32_t)T.oh, (uint32_t)T.ow, iw, (uint32_t)stride});
      VTADepPush(vtaCmdH, 2, 3);
    }
    for (size_t t = 0; t < n; t++) {
      const Tile &T = tiles[g + t];
      uint32_t iw = (T.ow - 1) * stride + K, ih = (T.oh - 1) * stride + K;
      VTADepPop(vtaCmdH, 2, 3);
      VTAStoreBuffer2D(vtaCmdH, t * ACC_HALF + ih * iw, 4, output, (uint32_t)(T.cb * OH * OW + T.oy * OW + T.ox),
                       T.ow, T.oh, OW);
      VTADepPush(vtaCmdH, 3, 2);
    }
    for (size_t t = 0; t < n; t++)
      VTADepPop(vtaCmdH, 3, 2);
  }
  VTASynchronize(vtaCmdH, 1 << 31);
  return 0;
}

//#### JO changed (2026-12-17): maxpool_evta = maxpool_evta2 with the four pads equal (the code below was maxpool_evta's)
int maxpool_evta(int8_t *input, int8_t *output, int N, int H, int W, int C, int KH, int KW, int pad_size,
                 int stride_size, void *vtaCmdH, uint32_t idEVTA) {
  return maxpool_evta2(input, output, N, H, W, C, KH, KW, pad_size, pad_size, pad_size, pad_size, stride_size, vtaCmdH,
                       idEVTA);
}

int maxpool_evta2(int8_t *input, int8_t *output, int N, int H, int W, int C, int KH, int KW, int padT, int padL,
                  int padB, int padR, int stride_size, void *vtaCmdH, uint32_t idEVTA) {
  if (N != 1 || C % 16 || KH != KW) {
    printf("maxpool_evta: unsupported N %d C %d kernel %dx%d\n", N, C, KH, KW);
    return -1;
  }
  //#### JO added (2026-11-02): replay (cmd_queue.h ReplayBegin)
  //int32_t replayKey[] = {2, H, W, C, KH, pad_size, stride_size, (int32_t)idEVTA};
  int32_t replayKey[] = {2, H, W, C, KH, padT, stride_size, (int32_t)idEVTA, padL, padB, padR};
  const int OHp = (H + padT + padB - KH) / stride_size + 1, OWp = (W + padL + padR - KW) / stride_size + 1;
  void *replayBufs[] = {input, output};
  int rc = 0;
  if (!VTAReplayBegin(vtaCmdH, replayKey, sizeof(replayKey), replayBufs, 2)) {
    rc = maxpool_evta_run(input, output, H, W, C, KH, padT, padL, padB, padR, stride_size, (VTACommandHandle)vtaCmdH, idEVTA);
    VTAReplayEnd(vtaCmdH, rc == 0);
  }
  //#### JO added (2026-11-02): EVTA_DUMP_CONV also writes the max pool outputs (compare with a fused conv + pool)
  dumpConvOutput(output, (size_t)C * OHp * OWp);
  if (rc)
    printf("maxpool_evta: window does not fit the buffers (%dx%d, kernel %d, stride %d)\n", H, W, KH, stride_size);
  //#### EVTA_RES_CHECK=1: compare with the CPU maxpool (16-channel blocks as the batch)
  const char *e = getenv("EVTA_RES_CHECK");
  if (!rc && e && atoi(e) > 0) {
    int OH = OHp, OW = OWp;
    size_t ni = (size_t)H * W * C, no = (size_t)OH * OW * C;
    VTABufferInvalidate(input, 0, ni);
    VTABufferInvalidate(output, 0, no);
    std::vector<int8_t> ref(no);
    //maxpool((int8_t *)VTABufferGetVirtAddr(input), ref.data(), C / 16, H, W, 16, KH, KW, pad_size, stride_size);
    {   // reference with the four pads (pad value 0, as the EVTA LOAD: the input is >= 0 wherever a pad is)
      const int8_t *in = (const int8_t *)VTABufferGetVirtAddr(input);
      for (int cb = 0; cb < C / 16; cb++)
        for (int oy = 0; oy < OH; oy++)
          for (int ox = 0; ox < OW; ox++)
            for (int c = 0; c < 16; c++) {
              int m = -128;
              for (int dy = 0; dy < KH; dy++)
                for (int dx = 0; dx < KW; dx++) {
                  const int y = oy * stride_size - padT + dy, x = ox * stride_size - padL + dx;
                  const int v = y < 0 || y >= H || x < 0 || x >= W ? 0 : in[(((size_t)cb * H + y) * W + x) * 16 + c];
                  m = std::max(m, v);
                }
              ref[(((size_t)cb * OH + oy) * OW + ox) * 16 + c] = (int8_t)m;
            }
    }
    const int8_t *o = (const int8_t *)VTABufferGetVirtAddr(output);
    size_t bad = 0, first = no;
    for (size_t i = 0; i < no; i++)
      if (o[i] != ref[i]) {
        if (!bad)
          first = i;
        bad++;
      }
    printf("EVTA_RES_CHECK maxpool %dx%dx%d k%d s%d p%d: %zu of %zu differ", H, W, C, KH, stride_size, padT, bad,
           no);
    if (bad)
      printf(" (first at %zu: evta %d, cpu %d)", first, o[first], ref[first]);
    printf("\n");
  }
  return rc;
}


//#### JO added (2026-11-02): fully connected layer on the EVTA (fullyconnected_evta), batch 1, the arguments of the CPU
//#### fullyconnected plus the command handle. out[j] = clip(round((sum_k in[k] * W[k][j] + B[j]) * 2^-shift)), W[k][j] =
//#### kernel[k * OUT + j] (Glow's FC weights), bit-exact with cpuFullyConnected (std::round, half away from zero).
//#### On the first call of a kernel the weights go to a VTA buffer in the EVTA layout, one 16x16 wgt entry per
//#### (output block o, input block c), o-major (the IN/16 entries of an output block are contiguous), the output padded
//#### to a multiple of 16; the bias (rounded as the CPU does) to an int32 VTA buffer. Each call copies the input to a VTA
//#### buffer, then: bias -> acc[o]; per chunk of g output blocks (one half of the wgt buffer) LOAD the weights in one
//#### contiguous transfer (the other half is loaded while this one is in the GEMM) and GEMM acc[o] += inp[c] x wgt[o][c]
//#### (loop over c, one uop per o: the same acc entry comes back every g uops); then round half away from zero with the
//#### ALU only (MIN / MAX / ADD / SHR): s = max(min(acc, 0), -1) (-1 if negative), acc = (acc + s + 2^(shift-1)) >> shift,
//#### clip;
//#### STORE, copy the OUT bytes out. Not on the EVTA (falls back to the CPU fullyconnected): offsets, a scale ratio that
//#### is not 2^-shift (0..15), batch > 1, IN not a multiple of 16, chunks under 8 output blocks.
struct FcGemmContext {
  uint32_t acc_, wgt_, g_, cin_;
  bool operator==(FcGemmContext &op) { return acc_ == op.acc_ && wgt_ == op.wgt_ && g_ == op.g_ && cin_ == op.cin_; }
};
int gemm_fc(void *param, VTACommandHandle cmdh) {
  FcGemmContext *p = (FcGemmContext *)(param);
  VTAUopLoopBegin(cmdh, p->cin_, 0, 1, 1);
  for (uint32_t o = 0; o < p->g_; o++)
    VTAUopPush(cmdh, 0, 0, p->acc_ + o, 0, p->wgt_ + o * p->cin_, 0, 0, 0);
  VTAUopLoopEnd(cmdh);
  return 0;
}
struct FcGemmUopHandle {
  FcGemmContext ctx;
  void *uopHandle[2];
  FcGemmUopHandle() { uopHandle[0] = nullptr; }
};
std::vector<FcGemmUopHandle *> vFcGemmUopHandle[4];

static void pushFcGemm(VTACommandHandle &cmdh, uint32_t idEVTA, const FcGemmContext &c) {
  FcGemmContext ctx = c;
  void **h = nullptr;
  for (auto u : vFcGemmUopHandle[idEVTA])
    if (u->ctx == ctx) { h = u->uopHandle; break; }
  if (!h) {
    auto u = new FcGemmUopHandle();
    u->ctx = ctx;
    h = u->uopHandle;
    vFcGemmUopHandle[idEVTA].push_back(u);
  }
  VTAPushGEMMOp(cmdh, h, &gemm_fc, &ctx, 0);
}

// chunks of the output blocks (one half of the wgt buffer each, sizes as even as possible); false: not on the EVTA
// (the same acc entry must come back no closer than minG uops, both acc halves must hold the output)
//#### JO added (2026-12-18): the fc's chunk = half of a wgt half (512 entries; 256 on a "_wc512" bitstream / EVTA_WGT_CAP=512):
//#### the chunks alternate between the two halves of a half, which must not share words
#define FC_WHALF (evtaWgtCap() / 2)
static bool fc_evta_plan(uint32_t IN, uint32_t OUT, uint32_t *gEven, uint32_t *nChunks) {
  //const uint32_t WGT_HALF = 1024 / 2, ACC_ENTRY = 2048;  // as conv_kernel (WGT_MEM_ENTRY, ACC_MEM_ENTRY)
  const uint32_t WGT_HALF = evtaWgtCap() / 2, ACC_ENTRY = 2048;   //#### JO changed (2026-12-17): EVTA_WGT_CAP
  //#### JO changed (2026-11-05): the 8 uops only for the HLS GEMM (no acc hazard check); the systolic GEMM forwards
  //#### (sa_rmw.v), there any chunk size (evtaSystolic)
  const uint32_t minG = evtaSystolic() ? 1 : 8;
  const uint32_t CIN = IN / 16, NB = (OUT + 15) / 16;
  const uint32_t g = CIN ? std::min<uint32_t>(NB, WGT_HALF / CIN) : 0;
  *nChunks = g ? (NB + g - 1) / g : 0;
  *gEven = *nChunks ? (NB + *nChunks - 1) / *nChunks : 0;
  return IN % 16 == 0 && g > 0 && *gEven >= minG && 2 * NB <= ACC_ENTRY;
}

//#### JO added (2026-11-05): fullyconnected_evta_packed on the CPU over the packed weights / bias, the same result as the
//#### EVTA (round half away from zero, clip), when the plan does not fit this vtalib / bitstream (the bundle checks only
//#### what fits some EVTA)
static void fc_packed_cpu(const int8_t *input, const int8_t *w, const int32_t *bb, int8_t *output, uint32_t IN,
                          uint32_t OUT, int shift) {
  const uint32_t CIN = IN / 16;
  for (uint32_t ob = 0; ob * 16 < OUT; ob++) {
    int32_t acc[16];
    for (int r = 0; r < 16; r++)
      acc[r] = bb[ob * 16 + r];
    for (uint32_t ib = 0; ib < CIN; ib++) {
      const int8_t *blk = w + ((size_t)ob * CIN + ib) * 256, *x = input + ib * 16;
      for (int r = 0; r < 16; r++) {
        int32_t s = 0;
        for (int c = 0; c < 16; c++)
          s += (int16_t)blk[r * 16 + c] * (int16_t)x[c];
        acc[r] += s;
      }
    }
    for (uint32_t r = 0; r < 16 && ob * 16 + r < OUT; r++) {
      int64_t v = acc[r];
      if (shift > 0) {
        const int64_t h = (int64_t)1 << (shift - 1);
        v = v >= 0 ? (v + h) >> shift : -((-v + h) >> shift);
      }
      output[ob * 16 + r] = (int8_t)std::max<int64_t>(-128, std::min<int64_t>(127, v));
    }
  }
}

struct FcEvtaBuffers {
  void *wgt, *bias, *in, *out;
  uint32_t nb;  // output blocks
};

// the EVTA part: b.in (IN bytes), b.wgt, b.bias ready (flushed); b.out is written (not invalidated)
static void fc_evta_core(const FcEvtaBuffers &b, uint32_t CIN, uint32_t NB, uint32_t gEven, uint32_t nChunks, int shift,
                         VTACommandHandle cmdh, uint32_t idEVTA) {
  const uint32_t WGT_HALF = FC_WHALF;   //#### JO: was 1024 / 2 (2026-12-18)
  VTASetDebugMode(cmdh, 0);
  VTALoadBuffer2D(cmdh, b.bias, 0, NB, 1, NB, 0, 0, 0, 0, 0, 3);  // compute stage, before the GEMMs
  VTADepPush(cmdh, 2, 1);
  VTADepPush(cmdh, 2, 1);
  //#### JO added (2026-11-04, requantize, evtaRequant): the GEMMs write round half away from zero / shift / clip to out
  //#### (the ALU part below goes away); each output block's last write is in its chunk's GEMM
  const bool rq = evtaRequant();
  if (rq) VTARequant(cmdh, 1, shift > 0 ? 2 : 0, shift > 0 ? shift : 0, -128, 127);
  for (uint32_t ch = 0; ch < nChunks; ch++) {
    uint32_t o0 = ch * gEven, gc = std::min(gEven, NB - o0), wb = (ch % 2) * WGT_HALF;
    VTADepPop(cmdh, 2, 1);
    if (ch == 0)
      VTALoadBuffer2D(cmdh, b.in, 0, CIN, 1, CIN, 0, 0, 0, 0, 0, 2);
    VTALoadBuffer2D(cmdh, b.wgt, o0 * CIN, gc * CIN, 1, gc * CIN, 0, 0, 0, 0, wb, 1);
    VTADepPush(cmdh, 1, 2);
    VTADepPop(cmdh, 1, 2);
    pushFcGemm(cmdh, idEVTA, {o0, wb, gc, CIN});
    VTADepPush(cmdh, 2, 1);
  }
  VTADepPop(cmdh, 2, 1);
  VTADepPop(cmdh, 2, 1);
  if (rq) VTARequant(cmdh, 0, 0, 0, 0, 0);
  if (!rq) {   //#### JO added (2026-11-04)
  if (shift > 0) {
    pushReset(cmdh, idEVTA, NB, NB);
    pushAlu(cmdh, idEVTA, NB, 0, NB, RES_ALU_ADD, 0, 0);
    //#### not SHR 31: the ALU shift is a 5-bit signed field (-16..15), 31 is a shift left by 1
    pushAlu(cmdh, idEVTA, NB, NB, NB, RES_ALU_MIN, 1, 0);
    pushAlu(cmdh, idEVTA, NB, NB, NB, RES_ALU_MAX, 1, -1);
    pushAlu(cmdh, idEVTA, 0, NB, NB, RES_ALU_ADD, 0, 0);
    pushAlu(cmdh, idEVTA, 0, 0, NB, RES_ALU_ADD, 1, 1 << (shift - 1));
    pushAlu(cmdh, idEVTA, 0, 0, NB, RES_ALU_SHR, 1, shift);
  }
  pushAlu(cmdh, idEVTA, 0, 0, NB, RES_ALU_MAX, 1, -128);
  pushAlu(cmdh, idEVTA, 0, 0, NB, RES_ALU_MIN, 1, 127);
  }   //#### JO: !rq
  VTADepPush(cmdh, 2, 3);
  VTADepPop(cmdh, 2, 3);
  VTAStoreBuffer2D(cmdh, 0, 4, b.out, 0, NB, 1, NB);
  VTADepPush(cmdh, 3, 2);
  VTADepPop(cmdh, 3, 2);
  VTASynchronize(cmdh, 1 << 31);
}

//#### JO added (2026-12-15, EVTA_FC_PAIR, docs/resnet50_optimization.md §5.30): the fc with the 32 x 32 GEMM's paired steps. A
//#### plain fc step uses one 16 x 16 weight block, and every step has another one, which the weight-stationary array has to
//#### fill first: Resnet50's 8,064 steps made the run 0.31 ms although the multiplies are 14 us (measured: 15 ns a step). One
//#### paired step (VTAUopPushO2 with the input pair) takes two input blocks (the lower / upper half of an inp entry) and two
//#### output blocks (the same entry of the lower / upper acc half): 4 blocks per fill, a quarter of the steps.
//####   input: b.in holds the even blocks, then the odd ones (the CPU copy): inp entry e = blocks 2e (lower), 2e + 1 (upper)
//####   chunk (n output blocks from o0, lo = ceil(n / 2), hi = n - lo): blocks o0 .. o0 + lo - 1 in the lower acc / wgt half,
//####     o0 + lo .. in the upper half at the same entries; weights [block][CIN] as in DRAM, so the pair's second input block
//####     is the next entry. hi output-pair steps per input pair, then a plain input-pair step when n is odd
//####   acc / out entry of a block: its position among the lower (upper) blocks of all chunks; the STOREs write the lower
//####     positions, then the upper ones, into b.out (fcPairPos: where block o is; the CPU copy puts them back)
//#### Needs "_k2" + "_o2", the requantize on the GEMM write, an even CIN <= 512. EVTA_FC_PAIR=0: the plain steps
static bool fcPairOn(uint32_t CIN) {
  static const bool env = !getenv("EVTA_FC_PAIR") || atoi(getenv("EVTA_FC_PAIR")) != 0;
  return env && evtaK2() && evtaO2() && evtaRequant() && CIN >= 2 && CIN % 2 == 0 && CIN <= FC_WHALF && ACC_BUFF_DEPTH >= 4096;   //#### JO: FC_WHALF was 512 (2026-12-18)
}
// chunks of up to 2 * (FC_WHALF / CIN) output blocks (FC_WHALF 512, 256 on a _wc512 bitstream); pos[o] = b.out entry of block o; returns the lower blocks in all
static uint32_t fcPairPos(uint32_t CIN, uint32_t NB, std::vector<uint32_t> *pos) {
  const uint32_t g = 2 * (FC_WHALF / CIN);   //#### JO: FC_WHALF was 512 (2026-12-18)
  uint32_t nLo = 0;
  for (uint32_t o0 = 0; o0 < NB; o0 += g)
    nLo += (std::min(g, NB - o0) + 1) / 2;
  if (pos) {
    pos->assign(NB, 0);
    uint32_t pl = 0, ph = nLo;
    for (uint32_t o0 = 0; o0 < NB; o0 += g) {
      const uint32_t n = std::min(g, NB - o0), lo = (n + 1) / 2;
      for (uint32_t i = 0; i < n; i++)
        (*pos)[o0 + i] = i < lo ? pl++ : ph++;
    }
  }
  return nLo;
}
struct FcPairGemmContext {
  uint32_t acc_, wgt_, hi_, lo_, cin_;
  bool operator==(FcPairGemmContext &op) {
    return acc_ == op.acc_ && wgt_ == op.wgt_ && hi_ == op.hi_ && lo_ == op.lo_ && cin_ == op.cin_;
  }
};
static int gemm_fc_pair(void *param, VTACommandHandle cmdh) {
  FcPairGemmContext *p = (FcPairGemmContext *)(param);
  VTAUopLoopBegin(cmdh, p->cin_ / 2, 0, 1, 2);
  for (uint32_t i = 0; i < p->hi_; i++)
    VTAUopPushO2(cmdh, p->acc_ + i, 0, p->wgt_ + i * p->cin_, p->wgt_ + i * p->cin_ + 1, 1);
  if (p->lo_ > p->hi_)
    VTAUopPushK2(cmdh, p->acc_ + p->hi_, 0, p->wgt_ + p->hi_ * p->cin_, p->wgt_ + p->hi_ * p->cin_ + 1);
  VTAUopLoopEnd(cmdh);
  return 0;
}
struct FcPairUopHandle {
  FcPairGemmContext ctx;
  void *uopHandle[2];
  FcPairUopHandle() { uopHandle[0] = nullptr; }
};
static std::vector<FcPairUopHandle *> vFcPairUopHandle[4];
static void fc_evta_core_pair(const FcEvtaBuffers &b, uint32_t CIN, uint32_t NB, int shift, VTACommandHandle cmdh,
                              uint32_t idEVTA) {
  const uint32_t WGT_HALF = FC_WHALF, ACC_HI = 2048, WGT_HI = 1024;   //#### JO: FC_WHALF was 1024 / 2 and 512 (2026-12-18)
  const uint32_t g = 2 * (WGT_HALF / CIN), nLo = fcPairPos(CIN, NB, nullptr), nHi = NB - nLo;
  VTASetDebugMode(cmdh, 0);
  // the bias of the lower / upper blocks of each chunk (compute stage, before the GEMMs)
  for (uint32_t o0 = 0, pl = 0; o0 < NB; o0 += g) {
    const uint32_t n = std::min(g, NB - o0), lo = (n + 1) / 2, hi = n - lo;
    VTALoadBuffer2D(cmdh, b.bias, o0, lo, 1, lo, 0, 0, 0, 0, pl, 3);
    if (hi) VTALoadBuffer2D(cmdh, b.bias, o0 + lo, hi, 1, hi, 0, 0, 0, 0, ACC_HI + pl, 3);
    pl += lo;
  }
  VTADepPush(cmdh, 2, 1);
  VTADepPush(cmdh, 2, 1);
  VTARequant(cmdh, 1, shift > 0 ? 2 : 0, shift > 0 ? shift : 0, -128, 127);
  uint32_t ch = 0, pl = 0;
  for (uint32_t o0 = 0; o0 < NB; o0 += g, ch++) {
    const uint32_t n = std::min(g, NB - o0), lo = (n + 1) / 2, hi = n - lo, wb = (ch % 2) * WGT_HALF;
    VTADepPop(cmdh, 2, 1);
    if (ch == 0) {
      VTALoadBuffer2D(cmdh, b.in, 0, CIN / 2, 1, CIN / 2, 0, 0, 0, 0, 0, 2);
      VTALoadBuffer2D(cmdh, b.in, CIN / 2, CIN / 2, 1, CIN / 2, 0, 0, 0, 0, 1u << VTA_INP_HI_BIT, 2);
    }
    VTALoadBuffer2D(cmdh, b.wgt, o0 * CIN, lo * CIN, 1, lo * CIN, 0, 0, 0, 0, wb, 1);
    if (hi) VTALoadBuffer2D(cmdh, b.wgt, (o0 + lo) * CIN, hi * CIN, 1, hi * CIN, 0, 0, 0, 0, WGT_HI + wb, 1);
    VTADepPush(cmdh, 1, 2);
    VTADepPop(cmdh, 1, 2);
    FcPairGemmContext ctx = {pl, wb, hi, lo, CIN};
    void **h = nullptr;
    for (auto u : vFcPairUopHandle[idEVTA])
      if (u->ctx == ctx) { h = u->uopHandle; break; }
    if (!h) {
      auto u = new FcPairUopHandle();
      u->ctx = ctx;
      h = u->uopHandle;
      vFcPairUopHandle[idEVTA].push_back(u);
    }
    VTAPushGEMMOp(cmdh, h, &gemm_fc_pair, &ctx, 0);
    VTADepPush(cmdh, 2, 1);
    pl += lo;
  }
  VTADepPop(cmdh, 2, 1);
  VTADepPop(cmdh, 2, 1);
  VTARequant(cmdh, 0, 0, 0, 0, 0);
  VTADepPush(cmdh, 2, 3);
  VTADepPop(cmdh, 2, 3);
  VTAStoreBuffer2D(cmdh, 0, 4, b.out, 0, nLo, 1, nLo);
  if (nHi) VTAStoreBuffer2D(cmdh, ACC_HI, 4, b.out, nLo, nHi, 1, nHi);
  VTADepPush(cmdh, 3, 2);
  VTADepPop(cmdh, 3, 2);
  VTASynchronize(cmdh, 1 << 31);
}

//#### EVTA_FC_PROBE=1 (bring-up): a permutation weight (output j = input j % IN) and distinct inputs, shift 0, no bias:
//#### the output tells which input the EVTA added for each output
static void fc_evta_probe(uint32_t IN, uint32_t OUT, VTACommandHandle cmdh, uint32_t idEVTA) {
  const uint32_t CIN = IN / 16, NB = (OUT + 15) / 16, g = std::min<uint32_t>(NB, FC_WHALF / CIN);
  const uint32_t nChunks = (NB + g - 1) / g, gEven = (NB + nChunks - 1) / nChunks;
  FcEvtaBuffers b;
  b.nb = NB;
  b.wgt = VTABufferAlloc((size_t)NB * CIN * 256);
  b.bias = VTABufferAlloc((size_t)NB * 64);
  b.in = VTABufferAlloc(IN);
  b.out = VTABufferAlloc((size_t)NB * 16);
  int8_t *w = (int8_t *)VTABufferGetVirtAddr(b.wgt), *x = (int8_t *)VTABufferGetVirtAddr(b.in);
  memset(w, 0, (size_t)NB * CIN * 256);
  memset(VTABufferGetVirtAddr(b.bias), 0, (size_t)NB * 64);
  for (uint32_t k = 0; k < IN; k++)
    x[k] = (int8_t)((k * 7) % 255 - 127);
  for (uint32_t j = 0; j < OUT; j++) {
    uint32_t k = j % IN;
    w[((size_t)(j / 16) * CIN + k / 16) * 256 + (j % 16) * 16 + k % 16] = 1;
  }
  VTABufferFlush(b.wgt, 0, (size_t)NB * CIN * 256);
  VTABufferFlush(b.bias, 0, (size_t)NB * 64);
  VTABufferFlush(b.in, 0, IN);
  memset(VTABufferGetVirtAddr(b.out), 0x5a, (size_t)NB * 16);
  VTABufferFlush(b.out, 0, (size_t)NB * 16);
  fc_evta_core(b, CIN, NB, gEven, nChunks, 0, cmdh, idEVTA);
  VTABufferInvalidate(b.out, 0, (size_t)NB * 16);
  const int8_t *o = (const int8_t *)VTABufferGetVirtAddr(b.out);
  uint32_t ok = 0;
  for (uint32_t j = 0; j < OUT; j++)
    ok += o[j] == x[j % IN];
  printf("EVTA_FC_PROBE %u -> %u (%u chunks of %u blocks): %u of %u right\n", IN, OUT, nChunks, gEven, ok, OUT);
  for (uint32_t j = 0; j < std::min<uint32_t>(OUT, 40); j++) {
    int found = -1, n = 0;
    for (uint32_t k = 0; k < IN; k++)
      if (x[k] == o[j]) { if (found < 0) found = k; n++; }
    printf("  out %u = %d: input %d%s (want %u)\n", j, o[j], found, n > 1 ? "+" : "", j % IN);
  }
  VTABufferFree(b.wgt);
  VTABufferFree(b.bias);
  VTABufferFree(b.in);
  VTABufferFree(b.out);
}

// random weights (nz nonzeros per output in -4..4, or dense in -128..127 with nz = 0), inputs in -128..127, bias in
// -bmax..bmax, shift: EVTA vs the exact model (round half away from zero, clip)
static void fc_evta_probe2(uint32_t IN, uint32_t OUT, int nz, int bmax, int shift, VTACommandHandle cmdh,
                           uint32_t idEVTA) {
  const uint32_t CIN = IN / 16, NB = (OUT + 15) / 16, g = std::min<uint32_t>(NB, FC_WHALF / CIN);
  const uint32_t nChunks = (NB + g - 1) / g, gEven = (NB + nChunks - 1) / nChunks;
  FcEvtaBuffers b;
  b.wgt = VTABufferAlloc((size_t)NB * CIN * 256);
  b.bias = VTABufferAlloc((size_t)NB * 64);
  b.in = VTABufferAlloc(IN);
  b.out = VTABufferAlloc((size_t)NB * 16);
  int8_t *w = (int8_t *)VTABufferGetVirtAddr(b.wgt), *x = (int8_t *)VTABufferGetVirtAddr(b.in);
  int32_t *bb = (int32_t *)VTABufferGetVirtAddr(b.bias);
  memset(w, 0, (size_t)NB * CIN * 256);
  memset(bb, 0, (size_t)NB * 64);
  uint32_t r = 12345;
  auto rnd = [&]() { r = r * 1103515245u + 12345u; return (r >> 8) & 0xffff; };
  std::vector<int8_t> W((size_t)IN * OUT, 0);
  for (uint32_t k = 0; k < IN; k++)
    x[k] = (int8_t)(rnd() % 256 - 128);
  for (uint32_t j = 0; j < OUT; j++) {
    if (nz)
      for (int t = 0; t < nz; t++)
        W[(size_t)(rnd() % IN) * OUT + j] = (int8_t)(rnd() % 9 - 4);
    else
      for (uint32_t k = 0; k < IN; k++)
        W[(size_t)k * OUT + j] = (int8_t)(rnd() % 256 - 128);
    if (bmax)
      bb[j] = (int32_t)(rnd() % (2 * bmax + 1)) - bmax;
  }
  for (uint32_t k = 0; k < IN; k++)
    for (uint32_t j = 0; j < OUT; j++)
      w[((size_t)(j / 16) * CIN + k / 16) * 256 + (j % 16) * 16 + k % 16] = W[(size_t)k * OUT + j];
  VTABufferFlush(b.wgt, 0, (size_t)NB * CIN * 256);
  VTABufferFlush(b.bias, 0, (size_t)NB * 64);
  VTABufferFlush(b.in, 0, IN);
  fc_evta_core(b, CIN, NB, gEven, nChunks, shift, cmdh, idEVTA);
  VTABufferInvalidate(b.out, 0, (size_t)NB * 16);
  const int8_t *o = (const int8_t *)VTABufferGetVirtAddr(b.out);
  uint32_t ok = 0, okFloor = 0, okNoRnd = 0;
  int shown = 0;
  for (uint32_t j = 0; j < OUT; j++) {
    int64_t acc = bb[j];
    for (uint32_t k = 0; k < IN; k++)
      acc += (int64_t)x[k] * W[(size_t)k * OUT + j];
    auto clip = [](int64_t v) { return (int)std::max<int64_t>(-128, std::min<int64_t>(127, v)); };
    int want = clip((int64_t)std::round(double(acc) / (1 << shift)));
    ok += o[j] == want;
    okFloor += o[j] == clip(acc >> shift);
    okNoRnd += o[j] == clip(acc);
    if (o[j] != want && shown++ < 6)
      printf("  out %u: evta %d, want %d (acc %lld)\n", j, o[j], want, (long long)acc);
  }
  printf("EVTA_FC_PROBE2 %u -> %u nz %d bias %d shift %d: %u of %u right (floor %u, no shift %u)\n", IN, OUT, nz, bmax,
         shift, ok, OUT, okFloor, okNoRnd);
  VTABufferFree(b.wgt);
  VTABufferFree(b.bias);
  VTABufferFree(b.in);
  VTABufferFree(b.out);
}

int fullyconnected_evta(int8_t *input, float inputScale, int32_t inputOffset, int8_t *kernel, float kernelScale,
                        int32_t kernelOffset, int8_t *bias, float biasScale, int32_t biasOffset, int8_t *output,
                        float outputScale, int32_t outputOffset, dim_t inputDim0, dim_t inputDim1, dim_t kernelDim0,
                        dim_t kernelDim1, dim_t outputDim0, dim_t outputDim1, bool doBias, void *vtaCmdH,
                        uint32_t idEVTA) {
  const uint32_t IN = inputDim1, OUT = outputDim1, CIN = IN / 16, NB = (OUT + 15) / 16;
  const float matMulScale = inputScale * kernelScale, ratio = matMulScale / outputScale;
  int shift = -1;
  for (int k = 0; k <= 15; k++)  // ALU SHR: -16..15
    if (ratio == std::ldexp(1.0f, -k)) shift = k;
  uint32_t gEven, nChunks;
  bool fits = fc_evta_plan(IN, OUT, &gEven, &nChunks);
  if (inputDim0 != 1 || outputDim0 != 1 || !fits || kernelDim0 != IN || kernelDim1 != OUT || inputOffset ||
      kernelOffset || outputOffset || (doBias && biasOffset) || shift < 0) {
    static bool said = false;
    if (!said) {
      said = true;
      printf("fullyconnected_evta: %dx%d -> %d not on the EVTA (offsets %d %d %d, scale ratio %g), on the CPU\n",
             (int)inputDim0, (int)IN, (int)OUT, (int)inputOffset, (int)kernelOffset, (int)outputOffset, ratio);
    }
    return fullyconnected(input, inputScale, inputOffset, kernel, kernelScale, kernelOffset, bias, biasScale,
                          biasOffset, output, outputScale, outputOffset, inputDim0, inputDim1, kernelDim0, kernelDim1,
                          outputDim0, outputDim1, doBias);
  }

  {
    static bool probed = false;
    const char *pe = getenv("EVTA_FC_PROBE");
    if (pe && atoi(pe) > 0 && !probed) {
      probed = true;
      fc_evta_probe(128, 256, (VTACommandHandle)vtaCmdH, idEVTA);
      fc_evta_probe(IN, OUT, (VTACommandHandle)vtaCmdH, idEVTA);
      for (int nz : {1, 4})
        for (int bmax : {0, 50})
          fc_evta_probe2(IN, OUT, nz, bmax, 0, (VTACommandHandle)vtaCmdH, idEVTA);
      for (int bmax : {0, 3000})
        for (int sh : {0, 8})
          fc_evta_probe2(IN, OUT, 0, bmax, sh, (VTACommandHandle)vtaCmdH, idEVTA);
      fc_evta_probe2(IN, OUT, 4, 0, 1, (VTACommandHandle)vtaCmdH, idEVTA);
    }
  }
  // the buffers of this kernel (one set per call site and EVTA copy), made on the first call
  static std::mutex mtx;
  static std::map<const int8_t *, FcEvtaBuffers> bufs;
  FcEvtaBuffers b;
  {
    std::lock_guard<std::mutex> lock(mtx);
    auto it = bufs.find(kernel);
    if (it == bufs.end()) {
      b.nb = NB;
      b.wgt = VTABufferAlloc((size_t)NB * CIN * 256);
      int8_t *w = (int8_t *)VTABufferGetVirtAddr(b.wgt);
      memset(w, 0, (size_t)NB * CIN * 256);
      for (uint32_t k = 0; k < IN; k++)
        for (uint32_t j = 0; j < OUT; j++)
          w[((size_t)(j / 16) * CIN + k / 16) * 256 + (j % 16) * 16 + k % 16] = kernel[(size_t)k * OUT + j];
      VTABufferFlush(b.wgt, 0, (size_t)NB * CIN * 256);
      b.bias = VTABufferAlloc((size_t)NB * 16 * 4);
      int32_t *bb = (int32_t *)VTABufferGetVirtAddr(b.bias);
      memset(bb, 0, (size_t)NB * 16 * 4);
      for (uint32_t j = 0; doBias && j < OUT; j++)
        bb[j] = std::round(float(((int32_t *)bias)[j] - biasOffset) * (biasScale / matMulScale));
      VTABufferFlush(b.bias, 0, (size_t)NB * 16 * 4);
      b.in = VTABufferAlloc(IN);
      b.out = VTABufferAlloc((size_t)NB * 16);
      bufs[kernel] = b;
    } else {
      b = it->second;
    }
  }
  memcpy(VTABufferGetVirtAddr(b.in), input, IN);
  VTABufferFlush(b.in, 0, IN);

  //#### JO added (2026-11-02): replay (cmd_queue.h ReplayBegin)
  int32_t replayKey[] = {3, (int32_t)CIN, (int32_t)NB, (int32_t)gEven, (int32_t)nChunks, shift, (int32_t)idEVTA};
  void *replayBufs[] = {b.wgt, b.bias, b.in, b.out};
  if (!VTAReplayBegin(vtaCmdH, replayKey, sizeof(replayKey), replayBufs, 4)) {
    fc_evta_core(b, CIN, NB, gEven, nChunks, shift, (VTACommandHandle)vtaCmdH, idEVTA);
    VTAReplayEnd(vtaCmdH, 1);
  }
  VTABufferInvalidate(b.out, 0, (size_t)NB * 16);
  memcpy(output, VTABufferGetVirtAddr(b.out), OUT);

  //#### EVTA_RES_CHECK=1: compare with the CPU fullyconnected
  const char *e = getenv("EVTA_RES_CHECK");
  if (e && atoi(e) > 0) {
    std::vector<int8_t> ref(OUT);
    fullyconnected(input, inputScale, inputOffset, kernel, kernelScale, kernelOffset, bias, biasScale, biasOffset,
                   ref.data(), outputScale, outputOffset, inputDim0, inputDim1, kernelDim0, kernelDim1, outputDim0,
                   outputDim1, doBias);
    size_t bad = 0, first = OUT;
    for (size_t i = 0; i < OUT; i++)
      if (output[i] != ref[i]) {
        if (!bad)
          first = i;
        bad++;
      }
    printf("EVTA_RES_CHECK fullyconnected %u -> %u (shift %d): %zu of %u differ", IN, OUT, shift, bad, OUT);
    if (bad)
      printf(" (first at %zu: evta %d, cpu %d)", first, output[first], ref[first]);
    printf("\n");
  }
  return 0;
}

//#### JO added (2026-11-02): fullyconnected_evta with the weights and the bias already in the EVTA layout, as VTASave.cpp
//#### writes them into the weights file (-vta-evta-fc): wgt = NB x IN/16 entries of 16x16 ([o][c], [16 out][16 in]),
//#### bias = NB x 16 int32 rounded to the GEMM scale (VTA buffer handles), NB = ceil(OUT / 16). The CPU only copies the
//#### input and the output (and builds the instructions); EVTA_RES_CHECK=1 compares with a model computed from them.
int fullyconnected_evta_packed(int8_t *input, void *wgt, void *bias, int8_t *output, int IN, int OUT, int shift,
                               void *vtaCmdH, uint32_t idEVTA) {
  uint32_t gEven, nChunks;
  if (IN % 16 || shift < 0 || shift > 15) {
    printf("fullyconnected_evta_packed: %d -> %d shift %d does not fit the EVTA\n", IN, OUT, shift);
    return -1;
  }
  if (!fc_evta_plan(IN, OUT, &gEven, &nChunks)) {   //#### JO added (2026-11-05)
    fc_packed_cpu(input, (const int8_t *)VTABufferGetVirtAddr(wgt), (const int32_t *)VTABufferGetVirtAddr(bias), output,
                  IN, OUT, shift);
    return 0;
  }
  const uint32_t CIN = IN / 16, NB = (OUT + 15) / 16;
  // the input / output buffers of this call site (EVTA copy), made on the first call
  static std::mutex mtx;
  static std::map<const void *, FcEvtaBuffers> bufs;
  FcEvtaBuffers b;
  {
    std::lock_guard<std::mutex> lock(mtx);
    auto it = bufs.find(wgt);
    if (it == bufs.end()) {
      b.wgt = wgt;
      b.bias = bias;
      b.nb = NB;
      b.in = VTABufferAlloc(IN);
      b.out = VTABufferAlloc((size_t)NB * 16);
      bufs[wgt] = b;
    } else {
      b = it->second;
    }
  }
  //#### JO changed (2026-12-15, EVTA_FC_PAIR): paired steps: the even input blocks first, the output blocks put back (fcPairPos)
  const bool pair = fcPairOn(CIN);
  // memcpy(VTABufferGetVirtAddr(b.in), input, IN);
  if (pair) {
    int8_t *d = (int8_t *)VTABufferGetVirtAddr(b.in);
    for (uint32_t e = 0; e < CIN / 2; e++) {
      memcpy(d + (size_t)e * 16, input + (size_t)e * 32, 16);
      memcpy(d + (size_t)(CIN / 2 + e) * 16, input + (size_t)e * 32 + 16, 16);
    }
  } else
    memcpy(VTABufferGetVirtAddr(b.in), input, IN);
  VTABufferFlush(b.in, 0, IN);
  //#### JO added (2026-11-02): replay (cmd_queue.h ReplayBegin)
  int32_t replayKey[] = {4, (int32_t)CIN, (int32_t)NB, (int32_t)gEven, (int32_t)nChunks, shift, (int32_t)idEVTA, (int32_t)pair};
  void *replayBufs[] = {b.wgt, b.bias, b.in, b.out};
  if (!VTAReplayBegin(vtaCmdH, replayKey, sizeof(replayKey), replayBufs, 4)) {
    if (pair)
      fc_evta_core_pair(b, CIN, NB, shift, (VTACommandHandle)vtaCmdH, idEVTA);
    else
    fc_evta_core(b, CIN, NB, gEven, nChunks, shift, (VTACommandHandle)vtaCmdH, idEVTA);
    VTAReplayEnd(vtaCmdH, 1);
  }
  VTABufferInvalidate(b.out, 0, (size_t)NB * 16);
  // memcpy(output, VTABufferGetVirtAddr(b.out), OUT);
  if (pair) {
    static thread_local std::map<uint64_t, std::vector<uint32_t>> posOf;
    std::vector<uint32_t> &pos = posOf[(uint64_t)CIN << 32 | NB];
    if (pos.empty())
      fcPairPos(CIN, NB, &pos);
    const int8_t *o = (const int8_t *)VTABufferGetVirtAddr(b.out);
    for (uint32_t k = 0; k < NB; k++)
      memcpy(output + (size_t)k * 16, o + (size_t)pos[k] * 16, std::min<size_t>(16, OUT - (size_t)k * 16));
  } else
    memcpy(output, VTABufferGetVirtAddr(b.out), OUT);

  const char *e = getenv("EVTA_RES_CHECK");
  if (e && atoi(e) > 0) {
    const int8_t *w = (const int8_t *)VTABufferGetVirtAddr(wgt);
    const int32_t *bb = (const int32_t *)VTABufferGetVirtAddr(bias);
    size_t bad = 0, first = OUT;
    int want0 = 0;
    for (int j = 0; j < OUT; j++) {
      int64_t acc = bb[j];
      for (int k = 0; k < IN; k++)
        acc += (int64_t)input[k] * w[((size_t)(j / 16) * CIN + k / 16) * 256 + (j % 16) * 16 + k % 16];
      int want = (int)std::max<int64_t>(-128, std::min<int64_t>(127, (int64_t)std::round(double(acc) / (1 << shift))));
      if (output[j] != want) {
        if (!bad) { first = j; want0 = want; }
        bad++;
      }
    }
    printf("EVTA_RES_CHECK fullyconnected_evta_packed %d -> %d (shift %d): %zu of %d differ", IN, OUT, shift, bad, OUT);
    if (bad)
      printf(" (first at %zu: evta %d, want %d)", first, output[first], want0);
    printf("\n");
  }
  return 0;
}


int convolution_wo_tr_scale(int8_t* input, int8_t *kernel, int32_t *bias, int32_t *scalingfactor, int8_t *output, int N, int H, int W, int C, int KN, int KH, int KW, int pad_size,
                      int stride_size, bool doRelu, bool doBias, uint8_t shift, int out_h, int out_w, void* vtaCmdH, int nVirtualThread, int tileHSize, int tileWSize, uint32_t idEVTA) {

  int8_t *in_NC_HW16 = input;
  int8_t *filter_N_C_HW1616 = kernel;
  void *vta_input_buf = input;
  void *vta_filter_buf = kernel;
  void *vta_output_buf = output;
  void *vta_bias_buf = bias;
  void *vta_scale_buf = scalingfactor;

  uint32_t nTileW, nTileH;
  uint32_t sizeOutTileW = tileWSize;
  uint32_t sizeOutTileH = tileHSize;

  uint32_t sizeInTileW = (sizeOutTileW - 1) * stride_size + KW;
  uint32_t sizeInTileH = (sizeOutTileH - 1) * stride_size + KH;

  int isRemainTileW = (out_w % sizeOutTileW) ? 1 : 0;
  int isRemainTileH = (out_h % sizeOutTileH) ? 1 : 0;
  nTileW = out_w / sizeOutTileW + isRemainTileW;
  nTileH = out_h / sizeOutTileH + isRemainTileH;



  //VTASetDebugMode(vtaCmdH, VTA_DEBUG_DUMP_INSN | VTA_DEBUG_DUMP_UOP);
  VTASetDebugMode(vtaCmdH, 0);
  for (int tileHIdx = 0; tileHIdx < nTileH; tileHIdx++) {
    for (int tileWIdx = 0; tileWIdx < nTileW; tileWIdx++) {
      uint32_t x_pad_before = tileWIdx == 0 ? pad_size : 0;
      uint32_t x_pad_after = tileWIdx == (nTileW - 1) ? pad_size : 0;
      uint32_t y_pad_before = tileHIdx == 0 ? pad_size : 0;
      uint32_t y_pad_after = tileHIdx == (nTileH - 1) ? pad_size : 0;
      uint32_t outputWOffset = tileWIdx * sizeOutTileW;
      uint32_t outputHOffset = tileHIdx * sizeOutTileH;

      uint32_t resizedOutTileH = sizeOutTileH;
      uint32_t resizedInTileH = sizeInTileH;
      if (tileHIdx == nTileH - 1) {
        resizedOutTileH = out_h - tileHIdx * sizeOutTileH;
        resizedInTileH = (resizedOutTileH - 1) * stride_size + KH;
      }

      if ((tileWIdx != nTileW - 1)) {
        conv_kernel_scale(resizedOutTileH, sizeOutTileW, pad_size, stride_size,
                    x_pad_before, x_pad_after, y_pad_before, y_pad_after,
                    outputWOffset, outputHOffset, resizedInTileH, sizeInTileW,
                    C, H, W, vta_input_buf, KN, KH, KW, vta_filter_buf, out_h,
                    out_w, vta_output_buf, doRelu, shift, doBias, vta_bias_buf, vta_scale_buf,
                    vtaCmdH, idEVTA, nVirtualThread);
      } else {
        uint32_t sizeOutTileBoundaryW = out_w - tileWIdx * sizeOutTileW;
        uint32_t sizeInTileBoundaryW =
            (sizeOutTileBoundaryW - 1) * stride_size + KW;
        conv_kernel_scale(resizedOutTileH, sizeOutTileBoundaryW, pad_size,
                    stride_size, x_pad_before, x_pad_after, y_pad_before,
                    y_pad_after, outputWOffset, outputHOffset, resizedInTileH,
                    sizeInTileBoundaryW, C, H, W, vta_input_buf, KN, KH, KW,
                    vta_filter_buf, out_h, out_w, vta_output_buf, doRelu, shift,
                    doBias, vta_bias_buf, vta_scale_buf, vtaCmdH, idEVTA, nVirtualThread);
      }
    }
  }

  VTASynchronize(vtaCmdH, 1 << 31);

  return 0;
}



int xp_convolution_wo_tr(int8_t* input, int8_t *kernel, int32_t *bias, int32_t *scalingfactor, int8_t *output, int N, int H, int W, int C, int KN, int KH, int KW, int pad_size,
                      int stride_size, bool doRelu, bool doBias, uint8_t shift, int out_h, int out_w, void* vtaCmdH, int nVirtualThread, int tileHSize,
                      int tileWSize, uint32_t idEVTA, bool domul) {

  int8_t *in_NC_HW16 = input;
  int8_t *filter_N_C_HW1616 = kernel;
  void *vta_input_buf = input;
  void *vta_filter_buf = kernel;
  void *vta_output_buf = output;
  void *vta_bias_buf = bias;

  int8_t *temp_mul_buf = (int8_t *)VTABufferAlloc(KN * 4);
  if(!domul) {
    int32_t *mul_buf = (int32_t *)VTABufferGetVirtAddr(temp_mul_buf);
    for (int kn = 0; kn < KN; kn++) {
      *(mul_buf + kn) = 64;
    }
    scalingfactor = (int32_t *)temp_mul_buf;
  }

	void *vta_scale_buf = scalingfactor;

  int32_t* scale_buf = (int32_t *)VTABufferGetVirtAddr(vta_scale_buf);

	uint32_t nTileW, nTileH;
  uint32_t sizeOutTileW = tileWSize;
  uint32_t sizeOutTileH = tileHSize;

  uint32_t sizeInTileW = (sizeOutTileW - 1) * stride_size + KW;
  uint32_t sizeInTileH = (sizeOutTileH - 1) * stride_size + KH;

  int isRemainTileW = (out_w % sizeOutTileW) ? 1 : 0;
  int isRemainTileH = (out_h % sizeOutTileH) ? 1 : 0;
  nTileW = out_w / sizeOutTileW + isRemainTileW;
  nTileH = out_h / sizeOutTileH + isRemainTileH;


  //VTASetDebugMode(vtaCmdH, VTA_DEBUG_DUMP_INSN | VTA_DEBUG_DUMP_UOP);
  VTASetDebugMode(vtaCmdH, 0);
  for (int tileHIdx = 0; tileHIdx < nTileH; tileHIdx++) {
    for (int tileWIdx = 0; tileWIdx < nTileW; tileWIdx++) {
      uint32_t x_pad_before = tileWIdx == 0 ? pad_size : 0;
      uint32_t x_pad_after = tileWIdx == (nTileW - 1) ? pad_size : 0;
      uint32_t y_pad_before = tileHIdx == 0 ? pad_size : 0;
      uint32_t y_pad_after = tileHIdx == (nTileH - 1) ? pad_size : 0;
      uint32_t outputWOffset = tileWIdx * sizeOutTileW;
      uint32_t outputHOffset = tileHIdx * sizeOutTileH;

      uint32_t resizedOutTileH = sizeOutTileH;
      uint32_t resizedInTileH = sizeInTileH;
      if (tileHIdx == nTileH - 1) {
        resizedOutTileH = out_h - tileHIdx * sizeOutTileH;
        resizedInTileH = (resizedOutTileH - 1) * stride_size + KH;
      }

      if ((tileWIdx != nTileW - 1)) {
        xp_conv_kernel(resizedOutTileH, sizeOutTileW, pad_size, stride_size,
                  x_pad_before, x_pad_after, y_pad_before, y_pad_after,
                  outputWOffset, outputHOffset, resizedInTileH, sizeInTileW,
                  C, H, W, vta_input_buf, KN, KH, KW, vta_filter_buf, out_h,
                  out_w, vta_output_buf, doRelu, shift, doBias, vta_bias_buf,
                  (int32_t *)vta_scale_buf, vtaCmdH, idEVTA, nVirtualThread, true);
      }
      else {
        uint32_t sizeOutTileBoundaryW = out_w - tileWIdx * sizeOutTileW;
        uint32_t sizeInTileBoundaryW =
            (sizeOutTileBoundaryW - 1) * stride_size + KW;
        xp_conv_kernel(resizedOutTileH, sizeOutTileW, pad_size, stride_size,
                  x_pad_before, x_pad_after, y_pad_before, y_pad_after,
                  outputWOffset, outputHOffset, resizedInTileH, sizeInTileW,
                  C, H, W, vta_input_buf, KN, KH, KW, vta_filter_buf, out_h,
                  out_w, vta_output_buf, doRelu, shift, doBias, vta_bias_buf,
                  (int32_t *)vta_scale_buf, vtaCmdH, idEVTA, nVirtualThread, true);
      }
    }
  }
  VTABufferFree(temp_mul_buf);
  VTASynchronize(vtaCmdH, 1 << 31);

  return 0;
}


int xp_convolution_wo_tr_scale(int8_t* input, int8_t *kernel, int32_t *bias, int32_t *scalingfactor, int8_t *output, int N, int H, int W, int C, int KN, int KH, int KW, int pad_size,
                      int stride_size, bool doRelu, bool doBias, uint8_t shift, int out_h, int out_w, void* vtaCmdH, int nVirtualThread, int tileHSize,
                      int tileWSize, uint32_t idEVTA, bool domul) {

  int8_t *in_NC_HW16 = input;
  int8_t *filter_N_C_HW1616 = kernel;
  void *vta_input_buf = input;
  void *vta_filter_buf = kernel;
  void *vta_output_buf = output;
  void *vta_bias_buf = bias;
	void *vta_scale_buf = scalingfactor;

	uint32_t nTileW, nTileH;
  uint32_t sizeOutTileW = tileWSize;
  uint32_t sizeOutTileH = tileHSize;

  uint32_t sizeInTileW = (sizeOutTileW - 1) * stride_size + KW;
  uint32_t sizeInTileH = (sizeOutTileH - 1) * stride_size + KH;

  int isRemainTileW = (out_w % sizeOutTileW) ? 1 : 0;
  int isRemainTileH = (out_h % sizeOutTileH) ? 1 : 0;
  nTileW = out_w / sizeOutTileW + isRemainTileW;
  nTileH = out_h / sizeOutTileH + isRemainTileH;


  //VTASetDebugMode(vtaCmdH, VTA_DEBUG_DUMP_INSN | VTA_DEBUG_DUMP_UOP);
  VTASetDebugMode(vtaCmdH, 0);
  for (int tileHIdx = 0; tileHIdx < nTileH; tileHIdx++) {
    for (int tileWIdx = 0; tileWIdx < nTileW; tileWIdx++) {
      uint32_t x_pad_before = tileWIdx == 0 ? pad_size : 0;
      uint32_t x_pad_after = tileWIdx == (nTileW - 1) ? pad_size : 0;
      uint32_t y_pad_before = tileHIdx == 0 ? pad_size : 0;
      uint32_t y_pad_after = tileHIdx == (nTileH - 1) ? pad_size : 0;
      uint32_t outputWOffset = tileWIdx * sizeOutTileW;
      uint32_t outputHOffset = tileHIdx * sizeOutTileH;

      uint32_t resizedOutTileH = sizeOutTileH;
      uint32_t resizedInTileH = sizeInTileH;
      if (tileHIdx == nTileH - 1) {
        resizedOutTileH = out_h - tileHIdx * sizeOutTileH;
        resizedInTileH = (resizedOutTileH - 1) * stride_size + KH;
      }

      if ((tileWIdx != nTileW - 1)) {
        xp_conv_kernel_scale(resizedOutTileH, sizeOutTileW, pad_size, stride_size,
                  x_pad_before, x_pad_after, y_pad_before, y_pad_after,
                  outputWOffset, outputHOffset, resizedInTileH, sizeInTileW,
                  C, H, W, vta_input_buf, KN, KH, KW, vta_filter_buf, out_h,
                  out_w, vta_output_buf, doRelu, shift, doBias, vta_bias_buf,
                  vta_scale_buf, vtaCmdH, idEVTA, nVirtualThread, true);
      }
      else {
        uint32_t sizeOutTileBoundaryW = out_w - tileWIdx * sizeOutTileW;
        uint32_t sizeInTileBoundaryW =
            (sizeOutTileBoundaryW - 1) * stride_size + KW;
        xp_conv_kernel_scale(resizedOutTileH, sizeOutTileW, pad_size, stride_size,
                  x_pad_before, x_pad_after, y_pad_before, y_pad_after,
                  outputWOffset, outputHOffset, resizedInTileH, sizeInTileW,
                  C, H, W, vta_input_buf, KN, KH, KW, vta_filter_buf, out_h,
                  out_w, vta_output_buf, doRelu, shift, doBias, vta_bias_buf,
                  vta_scale_buf, vtaCmdH, idEVTA, nVirtualThread, true);
      }
    }
  }
  VTASynchronize(vtaCmdH, 1 << 31);

  return 0;
}

//#### JO added (2026-11-12, ALU extension step 7, docs/evta_isa_ext.md 8.10): the integer layer norm (nestc_cpu::layerNormI8
//#### with NESTC_LN_INT=1, the default; docs/evta_isa_ext.md 8.6) as a program of ALU instructions on the EVTA, the program
//#### of tests/alu_ext_test.cc (checked there against the CPU function on the reference model and on the HLS ALU).
//#### x: int8 [rows][cols] (CPU memory), w: float gamma [rows][cols], b: int8 beta [rows][cols] (DeiT: every row the same,
//#### required), a2b / a2d: the beta and output scales as layerNormI8 takes them. Per run of n tokens: LOAD the tokens as
//#### int32 into acc, the program, STORE the int8 rows from out. The constants (gamma / out scale G, beta B at 2^16 per
//#### output step, the 8-bit rsqrt table) are made once per gamma pointer, LOADed and the table LUTSET once per call.
//#### Returns 0 (not run; the caller runs the CPU function) without the extended ALU (VTAHasAluExt), with NESTC_LN_INT other
//#### than 1, cols not a multiple of 16 or too wide for 17 tokens per run, or rows with different gamma / beta.
//#### EVTA_LN_CHECK=1 compares every call with the CPU arithmetic (layerNormIntRef below) and prints the differences.
#ifndef VTA_ALUX_SUB
#define VTA_ALUX_SUB 5
#define VTA_ALUX_LUT 7
#define VTA_ALUX_RSUM 9
#define VTA_ALUX_RMAX 10
#define VTA_ALUX_CLZ 11
#endif
#ifndef VTA_ALUX_MULSHR
#define VTA_ALUX_MULSHR 13
#define VTA_ALUX_SHRV 14
#define VTA_ALUX_SHRR 15
#endif
#ifndef VTA_ALUX_SQACC
#define VTA_ALUX_SQACC 16
#define VTA_ALUX_LUTC 17
#endif
struct Alu2Context {
  int32_t op, io, ii, d, dfo, dfi, s, sfo, sfi, useImm, imm;
  bool operator==(const Alu2Context &o) const { return !memcmp(this, &o, sizeof(o)); }
};
static int alu2_generic(void *param, VTACommandHandle cmdh) {
  const Alu2Context *p = (const Alu2Context *)param;
  VTAUopLoopBegin(cmdh, p->io, p->dfo, p->sfo, 0);
  VTAUopLoopBegin(cmdh, p->ii, p->dfi, p->sfi, 0);
  VTAUopPush(cmdh, 1, 0, p->d, p->s, 0, p->op, p->useImm, p->imm);
  VTAUopLoopEnd(cmdh);
  VTAUopLoopEnd(cmdh);
  return 0;
}
static std::vector<std::pair<Alu2Context, void **>> vAlu2Uops[4];
// iter_out x iter_in steps of one uop: dst = d + io * dfo + ii * dfi, src = s + io * sfo + ii * sfi (as alu_ext_test.cc I())
static void pushAlu2(VTACommandHandle cmdh, uint32_t idEVTA, int op, int io, int ii, int d, int dfo, int dfi, int s, int sfo,
                     int sfi, bool useImm = false, int imm = 0) {
  Alu2Context c = {op, io, ii, d, dfo, dfi, s, sfo, sfi, useImm, imm};
  void **h = nullptr;
  for (auto &u : vAlu2Uops[idEVTA])
    if (u.first == c) {
      h = u.second;
      break;
    }
  if (!h) {
    h = new void *[2]();
    vAlu2Uops[idEVTA].push_back({c, h});
  }
  VTAPushALUOp(cmdh, h, &alu2_generic, &c, 0);
}

//#### JO added (2026-11-15, docs/evta_isa_ext.md 8.15): the input of an ALU program (layernorm_evta, softmax_evta) as int8:
//#### run i (e entries) is LOADed into inp half i % 2 by the load module and moved into acc by a reset + identity GEMM.
//#### Tokens: load -> compute one per run; compute -> load one per run i + 2 (its half is free once run i's GEMM ran).
//#### Without it (on = false): the int32 entries LOADed into acc by the compute module, as before.
static bool aluInpPath(int entries) {
  static const int on = getenv("EVTA_ALU_INP") ? atoi(getenv("EVTA_ALU_INP")) : 1;
  return on > 0 && entries <= 1024;   // one half of inp (2048 entries, conv_kernel's INP_MEM_ENTRY)
}
struct AluInp {
  VTACommandHandle cmd;
  uint32_t id;
  void *buf;
  int e, runs;
  bool on;
  int nb, n, rows;   //#### JO added (2026-11-15, 8.16): nb > 0: buf packed ([nb][rows] entries), run r = rows r n .. + n
  AluInp(VTACommandHandle c, uint32_t i, void *b, int entries, int nr, bool o, int nb_ = 0, int n_ = 0, int rows_ = 0)
      : cmd(c), id(i), buf(b), e(entries), runs(nr), on(o), nb(nb_), n(n_), rows(rows_) {
    if (!on)
      return;
    VTALoadBuffer2D(cmd, getIdentityWeights(id), 0, 1, 1, 1, 0, 0, 0, 0, RES_WGT_ENTRY, 1);
    load(0);
    if (runs > 1)
      load(1);
  }
  void load(int r) {
    if (nb > 0) {   // block b's rows of the run to inp half + b n (the rest of a short last run: stale, not stored)
      const int nr = std::min(n, rows - r * n);
      for (int b = 0; b < nb; b++)
        VTALoadBuffer2D(cmd, buf, (uint32_t)(b * rows + r * n), nr, 1, nr, 0, 0, 0, 0, (r % 2) * 1024 + b * n, 2);
    } else {
    VTALoadBuffer2D(cmd, buf, (uint32_t)(r * e), e, 1, e, 0, 0, 0, 0, (r % 2) * 1024, 2);
    }
    VTADepPush(cmd, 1, 2);
  }
  void waitLoad(int r) {
    if (on)
      VTADepPop(cmd, 1, 2);
  }
  // acc[a .. a + e) = run r's entries
  void toAcc(int r, int a) {
    if (!on) {
      VTALoadBuffer2D(cmd, buf, (uint32_t)(r * e), e, 1, e, 0, 0, 0, 0, a, 3);
      return;
    }
    pushReset(cmd, id, a, e);
    pushResGemm(cmd, id, a, (r % 2) * 1024, e);
    if (r + 2 < runs)
      VTADepPush(cmd, 2, 1);
  }
  // after run r's program: the LOAD of run r + 2
  void next(int r) {
    if (on && r + 2 < runs) {
      VTADepPop(cmd, 2, 1);
      load(r + 2);
    }
  }
};

namespace {
struct LnConsts {
  std::vector<float> w0;     // what they were made from: the first gamma row, the beta row, the scales, the rows
  std::vector<int8_t> b0;
  float a2b = 0, a2d = 0;
  int rows = 0;
  bool sameRows = false;
  int gs = 0;
  std::vector<int32_t> G, B;
  void *buf = nullptr; // int32 [G: NB entries][B: NB entries][T: 16 entries] (16 lanes each)
};
// G, B, gs and the table exactly as nestc_cpu::layerNormI8 (NESTC_LN_INT=1) makes them
void lnCoeffs(const float *w, const int8_t *b, size_t cols, float a2b, float a2d, LnConsts *k) {
  const double gk = 256.0 / ((double)a2d * 255.0 * 128.0);
  double gmax = 0;
  for (size_t l = 0; l < cols; l++) gmax = std::max(gmax, std::fabs((double)w[l]));
  k->gs = 0;
  while (gmax * gk * std::ldexp(1.0, k->gs + 1) < 16383.0 && k->gs < 40) k->gs++;
  k->G.resize(cols), k->B.resize(cols);
  for (size_t l = 0; l < cols; l++) {
    k->G[l] = (int32_t)std::lround(w[l] * gk * std::ldexp(1.0, k->gs));
    k->B[l] = (int32_t)std::lround(b[l] * (double)a2b / a2d * 65536.0);
  }
}
uint8_t lnTable(int k) {
  return (uint8_t)(k < 64 ? 0 : std::min(255L, std::lround(255.0 / std::sqrt((k + 0.5) / 64.0))));
}
// the CPU arithmetic of layerNormI8 (NESTC_LN_INT=1, scalar) for EVTA_LN_CHECK
void layerNormIntRef(int8_t *o, const int8_t *xr, size_t cols, const LnConsts &k) {
  const int32_t C = (int32_t)cols;
  int32_t S = 0, Q = 0;
  for (size_t l = 0; l < cols; l++) S += xr[l], Q += xr[l] * xr[l];
  int32_t W = C * Q - S * S;
  if (W < 1) W = 1;
  int sh = (32 - __builtin_clz((uint32_t)W)) - 16;
  if (sh & 1) sh++;
  const uint32_t Wn = sh >= 0 ? (uint32_t)W >> sh : (uint32_t)W << -sh;
  const int32_t Tm = lnTable((int)(Wn >> 8));
  const int t = k.gs + sh / 2, bsh = t - 16;
  for (size_t l = 0; l < cols; l++) {
    const int32_t pp = ((C * xr[l] - S) * Tm) >> 8;
    int64_t Bt = bsh >= 0 ? (int64_t)k.B[l] << bsh : (int64_t)(k.B[l] >> -bsh);
    Bt = Bt > INT32_MAX ? INT32_MAX : Bt < INT32_MIN ? INT32_MIN : Bt;
    int64_t v = (int64_t)pp * k.G[l] + Bt;
    v = v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : v;
    const int64_t y = t > 0 ? (v + ((int64_t)1 << (t - 1))) >> t : v << -t;
    o[l] = (int8_t)(y > 127 ? 127 : y < -128 ? -128 : y);
  }
}
} // namespace

//#### JO changed (2026-11-15, docs/evta_isa_ext.md 8.16): x and out each in the row layout (CPU memory, x / out) or packed in
//#### the EVTA layout [cols / 16][rows][16] in a VTA buffer (xBuf / outBuf non-null; x / out are then their virtual
//#### addresses). A packed x is LOADed block by block straight from xBuf, a packed out STOREd block by block into outBuf (no
//#### CPU copies); acc holds the rows of a run in the input's layout, and an output in the other layout gets one ALU CPY into
//#### E in its layout before the last step. Packed needs the fused program (_alux2) and the int8 input path.
static int layernormEvtaImpl(int8_t *out, void *outBuf, const int8_t *x, void *xBuf, int rows, int cols, const float *w,
                             const int8_t *b, float a2b, float a2d, void *vtaCmdH, uint32_t idEVTA) {
  static const int lnInt = getenv("NESTC_LN_INT") ? atoi(getenv("NESTC_LN_INT")) : 1;
  const int NB = cols / 16, kAcc = 2048;   // the acc entries of the multi-EVTA buffers (the single ones have more)
  const int n = std::min(64, (kAcc - 2 * NB - 16) / std::max(1, 3 * NB + 13));
  if (!VTAHasAluExt() || lnInt != 1 || cols % 16 || n < 17 || rows < 1)
    return 0;
  const bool xP = xBuf != nullptr, oP = outBuf != nullptr;
  if ((xP || oP) && (!VTAHasAluExt2() || !aluInpPath(n * NB)))
    return 0;
  // the constants of this gamma / beta (once per pointer; remade if the first row, the scales or the rows changed: a
  // freed buffer's address can come back for other parameters)
  static std::mutex m;
  static std::map<std::pair<const float *, const int8_t *>, LnConsts *> known;
  LnConsts *k;
  {
    std::lock_guard<std::mutex> g(m);
    LnConsts *&kk = known[{w, b}];
    if (kk && (kk->rows != rows || kk->a2b != a2b || kk->a2d != a2d || (int)kk->w0.size() != cols ||
               memcmp(kk->w0.data(), w, cols * sizeof(float)) || memcmp(kk->b0.data(), b, cols))) {
      if (kk->buf)
        VTABufferFree(kk->buf);
      delete kk;
      kk = nullptr;
    }
    if (!kk) {
      kk = new LnConsts;
      kk->w0.assign(w, w + cols), kk->b0.assign(b, b + cols);
      kk->a2b = a2b, kk->a2d = a2d, kk->rows = rows;
      kk->sameRows = true;
      for (int r = 1; r < rows && kk->sameRows; r++)
        kk->sameRows = !memcmp(w + (size_t)r * cols, w, cols * sizeof(float)) && !memcmp(b + (size_t)r * cols, b, cols);
      if (kk->sameRows) {
        lnCoeffs(w, b, cols, a2b, a2d, kk);
        kk->buf = VTABufferAlloc((2 * NB + 16) * 16 * sizeof(int32_t));
        int32_t *p = (int32_t *)VTABufferGetVirtAddr(kk->buf);
        for (int l = 0; l < cols; l++) p[l] = kk->G[l], p[cols + l] = kk->B[l];
        for (int q = 0; q < 256; q++) p[2 * cols + q] = lnTable(q);
        VTABufferFlush(kk->buf, 0, (2 * NB + 16) * 16 * sizeof(int32_t));
      }
    }
    k = kk;
  }
  if (!k->sameRows)
    return 0;
  //#### JO added (2026-11-14): EVTA_LN_TIME=1 prints per call the time of the input copy, the instruction emission, the
  //#### EVTA run (VTASynchronize) and the output copy (us)
  static const bool lnTime = getenv("EVTA_LN_TIME") && atoi(getenv("EVTA_LN_TIME")) > 0;
  struct timespec lt[5];
  if (lnTime) clock_gettime(CLOCK_MONOTONIC, &lt[0]);
  VTACommandHandle cmd = (VTACommandHandle)vtaCmdH;
  const int R = (rows + n - 1) / n * n;
  //#### JO changed (2026-11-14): the input / output buffers are kept per (EVTA, rows, cols) (the pad rows stay 0), the
  //#### int8 -> int32 copy is NEON, and the program is recorded once and replayed (VTAReplayBegin; key: the shape and gs,
  //#### the constants / input / output buffers relocated). Before: 108 us copy + 311 us emission per DeiT call.
  // void *xin = VTABufferAlloc((size_t)R * cols * sizeof(int32_t)), *xo = VTABufferAlloc((size_t)rows * cols);
  //#### JO added (2026-11-15, docs/evta_isa_ext.md 8.15): the int8 rows LOADed into inp (load module) and moved to acc by an
  //#### identity GEMM (no int8 -> int32 copy on the CPU, a quarter of the DMA), the two halves of inp in turn, so that the
  //#### LOAD of a run overlaps the ALU program of the run before. EVTA_ALU_INP=0: the int32 copy LOADed into acc as before.
  const bool inp = aluInpPath(n * NB);
  void *xin, *xo;
  {
    // static std::map<std::tuple<uint32_t, int, int>, std::pair<void *, void *>> lnBufs;
    static std::map<std::tuple<uint32_t, int, int, bool>, std::pair<void *, void *>> lnBufs;
    std::lock_guard<std::mutex> g(m);
    auto &bb = lnBufs[std::make_tuple(idEVTA, rows, cols, inp)];
    if (!bb.first) {
      const size_t eb = inp ? 1 : sizeof(int32_t);
      bb.first = VTABufferAlloc((size_t)R * cols * eb);
      bb.second = VTABufferAlloc((size_t)rows * cols);
      memset(VTABufferGetVirtAddr(bb.first), 0, (size_t)R * cols * eb);
      VTABufferFlush(bb.first, 0, (size_t)R * cols * eb);
    }
    xin = bb.first, xo = bb.second;
  }
  if (xP)
    xin = xBuf;
  if (oP)
    xo = outBuf;
  int32_t *xi = (int32_t *)VTABufferGetVirtAddr(xin);
  if (xP) {
  } else if (inp) {
    memcpy(xi, x, (size_t)rows * cols);
    VTABufferFlush(xin, 0, (size_t)rows * cols);
  } else {
    const size_t e = (size_t)rows * cols;   // cols % 16 == 0
#if !defined(__ARM_NEON)
    for (size_t i = 0; i < e; i++) xi[i] = x[i];
#else
    for (size_t i = 0; i < e; i += 16) {
      const int8x16_t v = vld1q_s8(x + i);
      const int16x8_t lo = vmovl_s8(vget_low_s8(v)), hi = vmovl_s8(vget_high_s8(v));
      vst1q_s32(xi + i, vmovl_s16(vget_low_s16(lo)));
      vst1q_s32(xi + i + 4, vmovl_s16(vget_high_s16(lo)));
      vst1q_s32(xi + i + 8, vmovl_s16(vget_low_s16(hi)));
      vst1q_s32(xi + i + 12, vmovl_s16(vget_high_s16(hi)));
    }
#endif
  // VTABufferFlush(xin, 0, (size_t)R * cols * sizeof(int32_t));
  VTABufferFlush(xin, 0, (size_t)rows * cols * sizeof(int32_t));
  }
  if (lnTime) clock_gettime(CLOCK_MONOTONIC, &lt[1]);
  // acc layout (alu_ext_test.cc main)
  const int X = 0, D = X + n * NB, E = D + n * NB, S = E + n * NB, Q = S + n, Wv = Q + n, A = Wv + n, SH = A + n,
            TV = SH + n, TT = TV + n, A2 = TT + n, H = A2 + n, K = H + n, K1 = K + n, GB = K1 + n, TB = GB + 2 * NB;
  const int C = cols, gs = k->gs;
  auto I = [&](int op, int io, int ii, int d, int dfo, int dfi, int s, int sfo, int sfi, bool useImm = false, int imm = 0) {
    pushAlu2(cmd, idEVTA, op, io, ii, d, dfo, dfi, s, sfo, sfi, useImm, imm);
  };
  auto vshr = [&](int dst, int dfo, int dfi, int io, int ii, int amt, bool last) {
    I(VTA_ALUX_CPY, n, 1, K1, 1, 0, amt, 1, 0);
    I(RES_ALU_SHR, n, 1, K1, 1, 0, 0, 0, 0, true, 1);
    I(VTA_ALUX_CPY, n, 1, K, 1, 0, amt, 1, 0);
    I(VTA_ALUX_SUB, n, 1, K, 1, 0, K1, 1, 0);
    I(RES_ALU_SHR, io, ii, dst, dfo, dfi, K1, 1, 0);
    if (last) VTARequant(cmd, 1, 0, 0, -128, 127);
    I(RES_ALU_SHR, io, ii, dst, dfo, dfi, K, 1, 0);
    if (last) VTARequant(cmd, 0, 0, 0, 0, 0);
  };
  const bool fused = VTAHasAluExt2();
  //#### JO added (2026-11-15, docs/evta_isa_ext.md 8.15): Q = sum x^2 by one SQACC (_alux3) instead of CPY + MUL + CPY + ADD
  const bool sqacc = fused && VTAHasAluExt3();
  // int32_t replayKey[] = {5, rows, cols, n, k->gs, (int32_t)idEVTA, fused};
  // int32_t replayKey[] = {5, rows, cols, n, k->gs, (int32_t)idEVTA, fused, sqacc};
  // int32_t replayKey[] = {5, rows, cols, n, k->gs, (int32_t)idEVTA, fused, sqacc, inp};
  int32_t replayKey[] = {5, rows, cols, n, k->gs, (int32_t)idEVTA, fused, sqacc, inp, xP, oP};
  // the acc layout of X / E: entry of (row r, block b) = r * rs + b * bs (the input's layout); oP != xP: E in the other
  const int rs = xP ? 1 : NB, bs = xP ? n : 1, ors = oP ? 1 : NB, obs = oP ? n : 1;
  void *replayBufs[] = {k->buf, xin, xo, getIdentityWeights(idEVTA)};
  const int replayed = VTAReplayBegin(cmd, replayKey, sizeof(replayKey), replayBufs, 4);
  if (!replayed) {
  // the constants and the table (acc GB .. TB + 16)
  VTALoadBuffer2D(cmd, k->buf, 0, 2 * NB + 16, 1, 2 * NB + 16, 0, 0, 0, 0, GB, 3);
  I(VTA_ALUX_LUTSET, 1, 16, 0, 0, 0, TB, 0, 1, true, 0);
  const int runs = (rows + n - 1) / n;
  AluInp in8(cmd, idEVTA, xin, n * NB, runs, inp, xP ? NB : 0, n, rows);
  for (int r0 = 0; r0 < rows; r0 += n) {
    in8.waitLoad(r0 / n);
    if (r0)
      VTADepPop(cmd, 3, 2);   // the STORE of the run before has read out
    // VTALoadBuffer2D(cmd, xin, r0 * NB, n * NB, 1, n * NB, 0, 0, 0, 0, X, 3);
    in8.toAcc(r0 / n, X);
    // 1. S = sum x; 2. Q = sum x^2
    // I(VTA_ALUX_CPY, n, 1, S, 1, 0, X, NB, 0);
    // I(RES_ALU_ADD, NB - 1, n, S, 0, 1, X + 1, 1, NB);
    I(VTA_ALUX_CPY, n, 1, S, 1, 0, X, rs, 0);
    I(RES_ALU_ADD, NB - 1, n, S, 0, 1, X + bs, bs, rs);
    I(VTA_ALUX_RSUM, n, 1, S, 1, 0, S, 1, 0);
    if (sqacc) {
      // Q[r] = 0, then Q[r] += x[r][b]^2 with the blocks outside (the same Q entry every n >= 17 steps, 2n slots)
      I(VTA_ALUX_CPY, n, 1, Q, 1, 0, 0, 0, 0, true, 0);
      // I(VTA_ALUX_SQACC, NB, n, Q, 0, 1, X, 1, NB);
      I(VTA_ALUX_SQACC, NB, n, Q, 0, 1, X, bs, rs);
    } else {
    // I(VTA_ALUX_CPY, n, NB, D, NB, 1, X, NB, 1);
    // I(VTA_ALUX_MUL, n, NB, D, NB, 1, X, NB, 1);
    I(VTA_ALUX_CPY, n, NB, D, NB, 1, X, rs, bs);
    I(VTA_ALUX_MUL, n, NB, D, NB, 1, X, rs, bs);
    I(VTA_ALUX_CPY, n, 1, Q, 1, 0, D, NB, 0);
    I(RES_ALU_ADD, NB - 1, n, Q, 0, 1, D + 1, 1, NB);
    }
    I(VTA_ALUX_RSUM, n, 1, Q, 1, 0, Q, 1, 0);
    // 3. W = max(C Q - S^2, 1)
    I(VTA_ALUX_CPY, n, 1, Wv, 1, 0, Q, 1, 0);
    I(VTA_ALUX_MUL, n, 1, Wv, 1, 0, 0, 0, 0, true, C);
    I(VTA_ALUX_CPY, n, 1, A, 1, 0, S, 1, 0);
    I(VTA_ALUX_MUL, n, 1, A, 1, 0, S, 1, 0);
    I(VTA_ALUX_SUB, n, 1, Wv, 1, 0, A, 1, 0);
    I(RES_ALU_MAX, n, 1, Wv, 1, 0, 0, 0, 0, true, 1);
    // 4. sh = 16 - clz(W), made even
    I(VTA_ALUX_CPY, n, 1, A, 1, 0, Wv, 1, 0);
    I(VTA_ALUX_CLZ, n, 1, A, 1, 0, 0, 0, 0);
    I(VTA_ALUX_CPY, n, 1, SH, 1, 0, 0, 0, 0, true, 16);
    I(VTA_ALUX_SUB, n, 1, SH, 1, 0, A, 1, 0);
    I(RES_ALU_ADD, n, 1, SH, 1, 0, 0, 0, 0, true, 1);
    I(RES_ALU_SHR, n, 1, SH, 1, 0, 0, 0, 0, true, 1);
    I(RES_ALU_SHR, n, 1, SH, 1, 0, 0, 0, 0, true, -1);
    // 5. TV = T[(W >> sh) >> 8]
    I(VTA_ALUX_CPY, n, 1, TV, 1, 0, Wv, 1, 0);
    I(RES_ALU_SHR, n, 1, TV, 1, 0, SH, 1, 0);
    I(RES_ALU_SHR, n, 1, TV, 1, 0, 0, 0, 0, true, 8);
    I(VTA_ALUX_LUT, n, 1, TV, 1, 0, 0, 0, 0, true, 0);
    // 6. t = gs + sh / 2; A2 = 16 - t; H = 1 << (t - 1)
    I(VTA_ALUX_CPY, n, 1, TT, 1, 0, SH, 1, 0);
    I(RES_ALU_SHR, n, 1, TT, 1, 0, 0, 0, 0, true, 1);
    I(RES_ALU_ADD, n, 1, TT, 1, 0, 0, 0, 0, true, gs);
    I(VTA_ALUX_CPY, n, 1, A2, 1, 0, 0, 0, 0, true, 16);
    I(VTA_ALUX_SUB, n, 1, A2, 1, 0, TT, 1, 0);
    if (fused) {
      //#### JO added (2026-11-15): the fused program (bitstream _alux2, docs/evta_isa_ext.md 8.14): H is SHRR's rounding;
      //#### x * C - S as one MADD (src -S per row), * TV >> 8 one MULSHR, E = B >> (16 - t) one SHRV, the rounding shift
      //#### one SHRR. The per-row operands (-S, TV, A2, TT) are broadcast srcs: one slot per step on the II 1 loop.
      //#### JO changed (2026-11-15, 8.16): X / E entries r * rs + b * bs (the layout of the input)
      I(VTA_ALUX_MUL, n, 1, S, 1, 0, 0, 0, 0, true, -1);
      I(VTA_ALUX_MADD, n, NB, X, rs, bs, S, 1, 0, false, C);
      I(VTA_ALUX_MULSHR, n, NB, X, rs, bs, TV, 1, 0, false, 8);
      //#### JO changed (2026-11-15): * G[b] with the blocks outside: G[b] is then a broadcast src (n + 1 slots per block, not 2n)
      // I(VTA_ALUX_MUL, n, NB, X, NB, 1, GB, 0, 1);
      I(VTA_ALUX_MUL, NB, n, X, bs, rs, GB, 1, 0);
      I(VTA_ALUX_CPY, n, NB, E, rs, bs, GB + NB, 0, 1);
      I(VTA_ALUX_SHRV, n, NB, E, rs, bs, A2, 1, 0);
      I(RES_ALU_ADD, n, NB, X, rs, bs, E, rs, bs);
      if (oP != xP)
        I(VTA_ALUX_CPY, n, NB, E, ors, obs, X, rs, bs);   // into the output's layout
      VTARequant(cmd, 1, 0, 0, -128, 127);
      I(VTA_ALUX_SHRR, n, NB, oP != xP ? E : X, ors, obs, TT, 1, 0);
      VTARequant(cmd, 0, 0, 0, 0, 0);
    } else {
    I(VTA_ALUX_CPY, n, 1, H, 1, 0, 0, 0, 0, true, 1);
    I(VTA_ALUX_CPY, n, 1, A, 1, 0, 0, 0, 0, true, 1);
    I(VTA_ALUX_SUB, n, 1, A, 1, 0, TT, 1, 0);
    vshr(H, 1, 0, n, 1, A, false);
    // 7. D = ((C x - S) * TV >> 8) * G[b]; E = B[b] >> (16 - t); D = (D + E + H) >> t, clipped to int8 (rq)
    I(VTA_ALUX_CPY, n, NB, D, NB, 1, X, NB, 1);
    I(VTA_ALUX_MUL, n, NB, D, NB, 1, 0, 0, 0, true, C);
    I(VTA_ALUX_SUB, n, NB, D, NB, 1, S, 1, 0);
    I(VTA_ALUX_MUL, n, NB, D, NB, 1, TV, 1, 0);
    I(RES_ALU_SHR, n, NB, D, NB, 1, 0, 0, 0, true, 8);
    I(VTA_ALUX_MUL, n, NB, D, NB, 1, GB, 0, 1);
    I(VTA_ALUX_CPY, n, NB, E, NB, 1, GB + NB, 0, 1);
    vshr(E, NB, 1, n, NB, A2, false);
    I(RES_ALU_ADD, n, NB, D, NB, 1, E, NB, 1);
    I(RES_ALU_ADD, n, NB, D, NB, 1, H, 1, 0);
    vshr(D, NB, 1, n, NB, TT, true);
    }
    VTADepPush(cmd, 2, 3);
    VTADepPop(cmd, 2, 3);
    const int nr = std::min(n, rows - r0);
    if (oP) {
      const int P = xP ? X : E;   // packed: block b's rows at P + b * n
      for (int bb = 0; bb < NB; bb++)
        VTAStoreBuffer2D(cmd, P + bb * n, 4, xo, bb * rows + r0, nr, 1, nr);
    } else {
    // VTAStoreBuffer2D(cmd, fused ? X : D, 4, xo, r0 * NB, nr * NB, 1, nr * NB);
    VTAStoreBuffer2D(cmd, !fused ? D : xP ? E : X, 4, xo, r0 * NB, nr * NB, 1, nr * NB);
    }
    VTADepPush(cmd, 3, 2);
    in8.next(r0 / n);
  }
  VTADepPop(cmd, 3, 2);
  if (lnTime) clock_gettime(CLOCK_MONOTONIC, &lt[2]);
  VTASynchronize(cmd, 1 << 31);
  VTAReplayEnd(cmd, 1);
  } else if (lnTime)
    lt[2] = lt[1];
  if (lnTime) clock_gettime(CLOCK_MONOTONIC, &lt[3]);
  VTABufferInvalidate(xo, 0, (size_t)rows * cols);
  if (!oP)
    memcpy(out, VTABufferGetVirtAddr(xo), (size_t)rows * cols);
  // VTABufferFree(xin);
  // VTABufferFree(xo);
  if (lnTime) {
    clock_gettime(CLOCK_MONOTONIC, &lt[4]);
    auto us = [&](int i) { return (lt[i + 1].tv_sec - lt[i].tv_sec) * 1e6 + (lt[i + 1].tv_nsec - lt[i].tv_nsec) / 1e3; };
    fprintf(stderr, "EVTA_LN_TIME %d x %d n %d%s: in %.1f emit %.1f run %.1f out %.1f us\n", rows, cols, n, replayed ? " replay" : "", us(0), us(1), us(2),
            us(3));
  }
  static const bool check = getenv("EVTA_LN_CHECK") && atoi(getenv("EVTA_LN_CHECK")) > 0;
  if (check) {
    std::vector<int8_t> ref(cols), xr(cols);
    long bad = 0, first = -1;
    // element (r, c) in the row or the packed layout
    auto at = [&](bool p, size_t r, size_t c) { return p ? (c / 16) * (size_t)rows * 16 + r * 16 + c % 16 : r * cols + c; };
    int fe = 0, fc = 0;
    for (int r = 0; r < rows; r++) {
      for (int l = 0; l < cols; l++) xr[l] = x[at(xP, r, l)];
      layerNormIntRef(ref.data(), xr.data(), cols, *k);
      for (int l = 0; l < cols; l++)
        if (ref[l] != out[at(oP, r, l)] && bad++ == 0)
          first = (long)r * cols + l, fe = out[at(oP, r, l)], fc = ref[l];
    }
    printf("EVTA_LN_CHECK layer norm %d x %d%s%s: %ld differ", rows, cols, xP ? " x packed" : "", oP ? " out packed" : "", bad);
    if (bad)
      printf(" (first at %ld: evta %d, cpu %d)", first, fe, fc);
    printf("\n");
  }
  return 1;
}
int layernorm_evta(int8_t *out, const int8_t *x, int rows, int cols, const float *w, const int8_t *b, float a2b, float a2d,
                   void *vtaCmdH, uint32_t idEVTA) {
  return layernormEvtaImpl(out, nullptr, x, nullptr, rows, cols, w, b, a2b, a2d, vtaCmdH, idEVTA);
}
int layernorm_evta2(int8_t *out, void *outBuf, const int8_t *x, void *xBuf, int rows, int cols, const float *w,
                    const int8_t *b, float a2b, float a2d, void *vtaCmdH, uint32_t idEVTA) {
  return layernormEvtaImpl(out, outBuf, x, xBuf, rows, cols, w, b, a2b, a2d, vtaCmdH, idEVTA);
}

//#### JO added (2026-11-15, docs/evta_isa_ext.md 8.17): the residual add of DeiT on the EVTA. out = clip(round half away
//#### ((a A + b B) / 2^N), -128, 127) over n int8 (nestc_cpu::elemaddInt, the integer elemadd VTASave -vta-evta-elemadd
//#### emits with A / B / N from the scales; A, B up to 22 bits). Per run of up to 256 entries (16 bytes; 512 if Al = Bl = 0): a and b LOADed
//#### into one half of inp (load module), one reset + identity GEMM of both into acc X / Y of the same half. The ALU has
//#### 16-bit multipliers, so A = Ah 2^7 + Al (Al = the low 7 bits): X2 = X, Y2 = Y; Y = b Bh + a Ah (MUL, MADD);
//#### Y2 = b Bl + a Al (MUL, MADD); out = Y 2^7 + Y2 (MADD) with the requantize (round 2, shift N, clip); STOREd. Al = Bl = 0:
//#### only MUL + MADD (Ah, Bh, N - 7). The two halves of inp / acc in turn: the LOADs of run r + 2 and the STORE of run r
//#### overlap the GEMM / ALU of run r + 1. Without MADD (_alux): MUL / MUL / ADD, the shift by an ALU SHR -7.
//#### Recorded once per (n, A, B, N) and replayed (the buffers relocated). Every ALU instruction has >= 40 steps (a short
//#### run computes stale entries, not stored): an entry is read >= 40 slots after its write (slot rule 34 / step rule 17).
//#### EVTA_EA_CHECK=1 compares with the CPU arithmetic.
int elemadd_evta(void *outBuf, void *aBuf, void *bBuf, int n, int A, int B, int N, void *vtaCmdH, uint32_t idEVTA) {
  const int Ah = A >> 7, Al = A & 127, Bh = B >> 7, Bl = B & 127;
  if (!VTAHasAluExt() || !aluInpPath(1024) || n <= 0 || n % 16 || Ah < -32768 || Ah > 32767 || Bh < -32768 ||
      Bh > 32767 || std::abs((int64_t)A) + std::abs((int64_t)B) >= (1 << 23) || N < 8 || N > 31 || !outBuf || !aBuf ||
      !bBuf)
    return 0;
  static const bool check = getenv("EVTA_EA_CHECK") && atoi(getenv("EVTA_EA_CHECK")) > 0;
  std::vector<int8_t> ref;
  if (check) {   // before the run (out may be a or b)
    const int8_t *a = (const int8_t *)VTABufferGetVirtAddr(aBuf), *b = (const int8_t *)VTABufferGetVirtAddr(bBuf);
    ref.resize(n);
    for (int i = 0; i < n; i++) {
      const int32_t v = a[i] * A + b[i] * B, h = (1 << (N - 1)) - (v < 0 ? 1 : 0), q = (v + h) >> N;
      ref[i] = (int8_t)(q > 127 ? 127 : q < -128 ? -128 : q);
    }
  }
  VTACommandHandle cmd = (VTACommandHandle)vtaCmdH;
  const bool fused = VTAHasAluExt2(), lo = Al || Bl;
  const int E = n / 16, e = lo ? 256 : 512, runs = (E + e - 1) / e;   // acc X, Y (, X2, Y2) of e entries in each half
  int32_t replayKey[] = {7, n, A, B, N, (int32_t)idEVTA, fused};
  void *replayBufs[] = {aBuf, bBuf, outBuf, getIdentityWeights(idEVTA)};
  const int replayed = VTAReplayBegin(cmd, replayKey, sizeof(replayKey), replayBufs, 4);
  if (!replayed) {
    auto I = [&](int op, int ii, int d, int s, bool useImm = false, int imm = 0) {
      pushAlu2(cmd, idEVTA, op, 1, ii, d, 0, 1, s, 0, useImm ? 0 : 1, useImm, imm);
    };
    VTALoadBuffer2D(cmd, getIdentityWeights(idEVTA), 0, 1, 1, 1, 0, 0, 0, 0, RES_WGT_ENTRY, 1);
    auto load = [&](int r) {
      const int h = (r % 2) * 1024, m = std::min(e, E - r * e);
      VTALoadBuffer2D(cmd, aBuf, (uint32_t)(r * e), m, 1, m, 0, 0, 0, 0, h, 2);
      VTALoadBuffer2D(cmd, bBuf, (uint32_t)(r * e), m, 1, m, 0, 0, 0, 0, h + e, 2);
      VTADepPush(cmd, 1, 2);
    };
    load(0);
    if (runs > 1)
      load(1);
    for (int r = 0; r < runs; r++) {
      const int h = (r % 2) * 1024, m = std::min(e, E - r * e), st = std::min(e, std::max(m, 40));
      const int X = h, Y = h + e, X2 = h + 2 * e, Y2 = h + 3 * e;
      VTADepPop(cmd, 1, 2);
      if (r >= 2)
        VTADepPop(cmd, 3, 2);   // the STORE of run r - 2 has read this half's out entries
      pushReset(cmd, idEVTA, X, st);
      pushReset(cmd, idEVTA, Y, st);
      pushResGemm(cmd, idEVTA, X, X, st);
      pushResGemm(cmd, idEVTA, Y, Y, st);
      if (r + 2 < runs)
        VTADepPush(cmd, 2, 1);   // inp half free for run r + 2
      // sum(x, y, ka, kb, last): y = y kb + x ka (x, y acc ranges), the requantize on the last instruction
      auto sum = [&](int x, int y, int ka, int kb, bool last) {
        I(VTA_ALUX_MUL, st, x, 0, true, ka);
        if (fused) {
          if (last) VTARequant(cmd, 1, 2, lo ? N : N - 7, -128, 127);
          I(VTA_ALUX_MADD, st, y, x, false, kb);
        } else {
          I(VTA_ALUX_MUL, st, y, 0, true, kb);
          if (last) VTARequant(cmd, 1, 2, lo ? N : N - 7, -128, 127);
          I(RES_ALU_ADD, st, y, x);
        }
        if (last) VTARequant(cmd, 0, 0, 0, 0, 0);
      };
      if (lo) {
        I(VTA_ALUX_CPY, st, X2, X);
        I(VTA_ALUX_CPY, st, Y2, Y);
        sum(X, Y, Ah, Bh, false);
        sum(X2, Y2, Al, Bl, false);
        if (fused) {
          VTARequant(cmd, 1, 2, N, -128, 127);
          I(VTA_ALUX_MADD, st, Y, Y2, false, 128);
        } else {
          I(RES_ALU_SHR, st, Y, 0, true, -7);
          VTARequant(cmd, 1, 2, N, -128, 127);
          I(RES_ALU_ADD, st, Y, Y2);
        }
        VTARequant(cmd, 0, 0, 0, 0, 0);
      } else {
        sum(X, Y, Ah, Bh, true);
      }
      VTADepPush(cmd, 2, 3);
      VTADepPop(cmd, 2, 3);
      VTAStoreBuffer2D(cmd, Y, 4, outBuf, (uint32_t)(r * e), m, 1, m);
      VTADepPush(cmd, 3, 2);
      if (r + 2 < runs) {
        VTADepPop(cmd, 2, 1);
        load(r + 2);
      }
    }
    for (int r = std::max(0, runs - 2); r < runs; r++)
      VTADepPop(cmd, 3, 2);
    VTASynchronize(cmd, 1 << 31);
    VTAReplayEnd(cmd, 1);
  }
  VTABufferInvalidate(outBuf, 0, n);
  if (check) {
    const int8_t *o = (const int8_t *)VTABufferGetVirtAddr(outBuf);
    long bad = 0, first = -1;
    for (int i = 0; i < n; i++)
      if (o[i] != ref[i] && bad++ == 0)
        first = i;
    printf("EVTA_EA_CHECK elemadd %d (A %d B %d N %d): %ld differ", n, A, B, N, bad);
    if (bad)
      printf(" (first at %ld: evta %d, cpu %d)", first, o[first], ref[first]);
    printf("\n");
  }
  return 1;
}

//#### JO added (2026-11-12, ALU extension step 7, docs/evta_isa_ext.md 8.10): the integer softmax over rows of int8 scores
//#### (scale s) and the quantize to the output scale 1 / outInv, as nestc_cpu::softmaxIntQ (VTASave -vta-alu-softmax), on the
//#### EVTA ALU: the program of tests/alu_ext_test.cc softmaxTest (8-bit exp table, CLZ + 8-bit reciprocal table, the
//#### probability at 2^16), then one MUL by M with the requantize (round, shift k, clip). Rows padded to blocks of 16 with a
//#### very negative score (its exp is E[255], which must be 0 unless cols is a multiple of 16). Per run of n rows: LOAD the
//#### rows as int32, the program, STORE the int8 rows. Returns 0 (not run) without the extended ALU or for other shapes.
//#### EVTA_SM_CHECK=1 compares every call with the CPU arithmetic.
namespace {
void smParams(float outInv, int32_t *M, int *k) {   // = nestc_cpu softmaxQParams
  int kk = 0;
  while (kk < 14 && std::lround(outInv * std::ldexp(1.0, kk + 1)) <= 16383)
    kk++;
  *M = (int32_t)std::lround(outInv * std::ldexp(1.0, kk));
  *k = 16 + kk;
}
void smTables(float s, int32_t *E, int32_t *RT) {
  for (int j = 0; j < 256; j++) {
    E[j] = (int32_t)std::lround(255.0 * std::exp(-(double)j * s));
    RT[j] = j < 128 ? 0 : (int32_t)std::lround(32768.0 / (j + 0.5));
  }
}
void softmaxIntQRef(int8_t *o, const int8_t *x, size_t cols, const int32_t *E, const int32_t *RT, int32_t M, int k) {
  int m = -128;
  for (size_t i = 0; i < cols; i++) m = x[i] > m ? x[i] : m;
  int32_t S = 0;
  for (size_t i = 0; i < cols; i++) S += E[m - x[i]];
  const int sh = (32 - __builtin_clz((uint32_t)S)) - 16;
  const uint32_t Sn = sh >= 0 ? (uint32_t)S >> sh : (uint32_t)S << -sh;
  const int32_t R = RT[Sn >> 8], t = 7 + sh;
  for (size_t i = 0; i < cols; i++) {
    const int32_t v = E[m - x[i]] * R;
    const int32_t p = t > 0 ? (v + (1 << (t - 1))) >> t : v << -t;
    const int32_t q = (int32_t)(((int64_t)p * M + ((int64_t)1 << (k - 1))) >> k);
    o[i] = (int8_t)(q > 127 ? 127 : q < -128 ? -128 : q);
  }
}
} // namespace

int softmax_evta(int8_t *out, const int8_t *x, int rows, int cols, float s, float outInv, void *vtaCmdH, uint32_t idEVTA) {
  const int NB = (cols + 15) / 16, kAcc = 2048;
  // const int n = std::min(64, (kAcc - 32) / std::max(1, 2 * NB + 8));
  const int n = std::min(64, (kAcc - 48) / std::max(1, 2 * NB + 8));   // + the pad entry PV (2026-11-15)
  int32_t M;
  int k;
  smParams(outInv, &M, &k);
  struct Tabs {
    float s = 0;
    void *buf = nullptr;
    int32_t E[256], RT[256];
  };
  static std::mutex mu;
  static std::vector<Tabs *> tabs;
  Tabs *T = nullptr;
  {
    std::lock_guard<std::mutex> g(mu);
    for (Tabs *t : tabs)
      if (t->s == s)
        T = t;
    if (!T) {
      T = new Tabs;
      T->s = s;
      smTables(s, T->E, T->RT);
      T->buf = VTABufferAlloc(512 * sizeof(int32_t));
      int32_t *p = (int32_t *)VTABufferGetVirtAddr(T->buf);
      memcpy(p, T->E, 256 * sizeof(int32_t));
      memcpy(p + 256, T->RT, 256 * sizeof(int32_t));
      VTABufferFlush(T->buf, 0, 512 * sizeof(int32_t));
      tabs.push_back(T);
    }
  }
  if (!VTAHasAluExt() || n < 17 || rows < 1 || cols < 1 || M < 1 || (cols % 16 && T->E[255] != 0))
    return 0;
  //#### JO changed (2026-11-15, docs/evta_isa_ext.md 8.15): the input / output buffers are kept per (EVTA, rows, cols) (the pad
  //#### columns and rows written once), the int8 -> int32 copy is NEON, the program is recorded once and replayed (key: the
  //#### shape, M, k and the program; the tables / input / output buffers relocated), and with the fused operations (_alux2)
  //#### d = m - x is one MADD (src m per row), (e * R + 2^(t-1)) >> t one broadcast MUL and one SHRR, R's index one SHRV,
  //#### and with _alux3 the clamp to 255 and the exp table one LUTC. EVTA_SM_TIME=1 prints the times per call (us).
  static const bool smTime = getenv("EVTA_SM_TIME") && atoi(getenv("EVTA_SM_TIME")) > 0;
  struct timespec lt[5];
  if (smTime) clock_gettime(CLOCK_MONOTONIC, &lt[0]);
  VTACommandHandle cmd = (VTACommandHandle)vtaCmdH;
  const int R = (rows + n - 1) / n * n, W = NB * 16;
  const int32_t kPad = -(1 << 20);
  // void *xin = VTABufferAlloc((size_t)R * W * sizeof(int32_t)), *xo = VTABufferAlloc((size_t)R * W);
  // int32_t *xi = (int32_t *)VTABufferGetVirtAddr(xin);
  // for (int r = 0; r < R; r++)
  //   for (int c = 0; c < W; c++)
  //     xi[(size_t)r * W + c] = r < rows && c < cols ? x[(size_t)r * cols + c] : -(1 << 20);
  // VTABufferFlush(xin, 0, (size_t)R * W * sizeof(int32_t));
  //#### JO added (2026-11-15): with the int8 input path (AluInp, as layernorm_evta) the rows are copied as int8 (pad bytes 0)
  //#### and one ALU ADD of PV (0 in the key lanes, kPad in the pad lanes) to the last block of every row makes the pads
  //#### very negative after the GEMM
  const bool inp = aluInpPath(n * NB);
  void *xin, *xo, *pv;
  {
    // static std::map<std::tuple<uint32_t, int, int>, std::pair<void *, void *>> smBufs;
    static std::map<std::tuple<uint32_t, int, int, bool>, std::tuple<void *, void *, void *>> smBufs;
    std::lock_guard<std::mutex> g(mu);
    auto &bb = smBufs[std::make_tuple(idEVTA, rows, cols, inp)];
    if (!std::get<0>(bb)) {
      const size_t eb = inp ? 1 : sizeof(int32_t);
      void *b0 = VTABufferAlloc((size_t)R * W * eb);
      if (inp) {
        memset(VTABufferGetVirtAddr(b0), 0, (size_t)R * W);
      } else {
        int32_t *p = (int32_t *)VTABufferGetVirtAddr(b0);
        for (size_t i = 0; i < (size_t)R * W; i++) p[i] = kPad;
      }
      VTABufferFlush(b0, 0, (size_t)R * W * eb);
      void *b2 = VTABufferAlloc(16 * sizeof(int32_t));
      int32_t *q = (int32_t *)VTABufferGetVirtAddr(b2);
      for (int l = 0; l < 16; l++) q[l] = cols % 16 && l >= cols % 16 ? kPad : 0;
      VTABufferFlush(b2, 0, 16 * sizeof(int32_t));
      bb = std::make_tuple(b0, VTABufferAlloc((size_t)R * W), b2);
    }
    xin = std::get<0>(bb), xo = std::get<1>(bb), pv = std::get<2>(bb);
  }
  int32_t *xi = (int32_t *)VTABufferGetVirtAddr(xin);
  if (inp) {
    int8_t *x8 = (int8_t *)xi;
    if (cols == W)
      memcpy(x8, x, (size_t)rows * cols);
    else
      for (int r = 0; r < rows; r++)
        memcpy(x8 + (size_t)r * W, x + (size_t)r * cols, cols);
    VTABufferFlush(xin, 0, (size_t)rows * W);
  } else {
  for (int r = 0; r < rows; r++) {
    const int8_t *xr = x + (size_t)r * cols;
    int32_t *yr = xi + (size_t)r * W;
    int c = 0;
#if defined(__ARM_NEON)
    for (; c + 16 <= cols; c += 16) {
      const int8x16_t v = vld1q_s8(xr + c);
      const int16x8_t lo = vmovl_s8(vget_low_s8(v)), hi = vmovl_s8(vget_high_s8(v));
      vst1q_s32(yr + c, vmovl_s16(vget_low_s16(lo)));
      vst1q_s32(yr + c + 4, vmovl_s16(vget_high_s16(lo)));
      vst1q_s32(yr + c + 8, vmovl_s16(vget_low_s16(hi)));
      vst1q_s32(yr + c + 12, vmovl_s16(vget_high_s16(hi)));
    }
#endif
    for (; c < cols; c++) yr[c] = xr[c];
  }
  VTABufferFlush(xin, 0, (size_t)rows * W * sizeof(int32_t));
  }
  if (smTime) clock_gettime(CLOCK_MONOTONIC, &lt[1]);
  // acc layout (alu_ext_test.cc softmaxTest)
  const int X = 0, D = X + n * NB, Mx = D + n * NB, S = Mx + n, A = S + n, SH = A + n, RV = SH + n, TT = RV + n, H = TT + n,
            K = H + n, TE = K + n, TR = TE + 16, PV = TR + 16;
  auto I = [&](int op, int io, int ii, int d, int dfo, int dfi, int s_, int sfo, int sfi, bool useImm = false, int imm = 0) {
    pushAlu2(cmd, idEVTA, op, io, ii, d, dfo, dfi, s_, sfo, sfi, useImm, imm);
  };
  const int fused = VTAHasAluExt2() ? (VTAHasAluExt3() ? 2 : 1) : 0;
  int32_t replayKey[] = {6, rows, cols, n, M, k, (int32_t)idEVTA, fused, inp};
  void *replayBufs[] = {T->buf, xin, xo, pv, getIdentityWeights(idEVTA)};
  const int replayed = VTAReplayBegin(cmd, replayKey, sizeof(replayKey), replayBufs, 5);
  if (!replayed) {
  VTALoadBuffer2D(cmd, T->buf, 0, 32, 1, 32, 0, 0, 0, 0, TE, 3);
  if (inp && cols % 16)
    VTALoadBuffer2D(cmd, pv, 0, 1, 1, 1, 0, 0, 0, 0, PV, 3);
  AluInp in8(cmd, idEVTA, xin, n * NB, (rows + n - 1) / n, inp);
  for (int r0 = 0; r0 < rows; r0 += n) {
    in8.waitLoad(r0 / n);
    if (r0)
      VTADepPop(cmd, 3, 2);
    // VTALoadBuffer2D(cmd, xin, r0 * NB, n * NB, 1, n * NB, 0, 0, 0, 0, X, 3);
    in8.toAcc(r0 / n, X);
    if (inp && cols % 16)
      I(RES_ALU_ADD, 1, n, X + NB - 1, 0, NB, PV, 0, 0);
    const int P = fused ? X : D;   // the entries of e and p
    // 1. m = max x, d = min(m - x, 255), e = E[d]
    I(VTA_ALUX_LUTSET, 1, 16, 0, 0, 0, TE, 0, 1, true, 0);
    I(VTA_ALUX_CPY, n, 1, Mx, 1, 0, X, NB, 0);
    if (NB > 1)
      I(RES_ALU_MAX, NB - 1, n, Mx, 0, 1, X + 1, 1, NB);
    I(VTA_ALUX_RMAX, n, 1, Mx, 1, 0, Mx, 1, 0);
    if (fused) {
      I(VTA_ALUX_MADD, n, NB, X, NB, 1, Mx, 1, 0, false, -1);   // x * -1 + m
      if (fused > 1) {
        I(VTA_ALUX_LUTC, n, NB, X, NB, 1, 0, 0, 0, true, 0);
      } else {
        I(RES_ALU_MIN, n, NB, X, NB, 1, 0, 0, 0, true, 255);
        I(VTA_ALUX_LUT, n, NB, X, NB, 1, 0, 0, 0, true, 0);
      }
    } else {
    I(VTA_ALUX_CPY, n, NB, D, NB, 1, Mx, 1, 0);
    I(VTA_ALUX_SUB, n, NB, D, NB, 1, X, NB, 1);
    I(RES_ALU_MIN, n, NB, D, NB, 1, 0, 0, 0, true, 255);
    I(VTA_ALUX_LUT, n, NB, D, NB, 1, 0, 0, 0, true, 0);
    }
    // 2. S = sum e; sh = 16 - clz(S); R = RT[(S >> sh) >> 8]
    I(VTA_ALUX_CPY, n, 1, S, 1, 0, P, NB, 0);
    if (NB > 1)
      I(RES_ALU_ADD, NB - 1, n, S, 0, 1, P + 1, 1, NB);
    I(VTA_ALUX_RSUM, n, 1, S, 1, 0, S, 1, 0);
    I(VTA_ALUX_CPY, n, 1, A, 1, 0, S, 1, 0);
    I(VTA_ALUX_CLZ, n, 1, A, 1, 0, 0, 0, 0);
    I(VTA_ALUX_LUTSET, 1, 16, 0, 0, 0, TR, 0, 1, true, 0);
    if (fused) {
      // sh + 8 = 24 - clz(S): R = RT[S >> (sh + 8)] (the same as (S >> sh) >> 8: S >= E[0] = 255, so sh + 8 >= 1);
      // t = 7 + sh = 23 - clz(S)
      I(VTA_ALUX_CPY, n, 1, SH, 1, 0, 0, 0, 0, true, 24);
      I(VTA_ALUX_SUB, n, 1, SH, 1, 0, A, 1, 0);
      I(VTA_ALUX_CPY, n, 1, RV, 1, 0, S, 1, 0);
      I(VTA_ALUX_SHRV, n, 1, RV, 1, 0, SH, 1, 0);
      I(VTA_ALUX_LUT, n, 1, RV, 1, 0, 0, 0, 0, true, 0);
      I(VTA_ALUX_CPY, n, 1, TT, 1, 0, 0, 0, 0, true, 23);
      I(VTA_ALUX_SUB, n, 1, TT, 1, 0, A, 1, 0);
      // 3. p = (e * R + 2^(t-1)) >> t
      I(VTA_ALUX_MUL, n, NB, X, NB, 1, RV, 1, 0);
      I(VTA_ALUX_SHRR, n, NB, X, NB, 1, TT, 1, 0);
    } else {
    I(VTA_ALUX_CPY, n, 1, SH, 1, 0, 0, 0, 0, true, 16);
    I(VTA_ALUX_SUB, n, 1, SH, 1, 0, A, 1, 0);
    I(VTA_ALUX_CPY, n, 1, RV, 1, 0, S, 1, 0);
    I(RES_ALU_SHR, n, 1, RV, 1, 0, SH, 1, 0);
    I(RES_ALU_SHR, n, 1, RV, 1, 0, 0, 0, 0, true, 8);
    I(VTA_ALUX_LUT, n, 1, RV, 1, 0, 0, 0, 0, true, 0);
    // 3. t = 7 + sh; H = 1 >> (1 - t); p = (e * R + H) >> t
    I(VTA_ALUX_CPY, n, 1, TT, 1, 0, SH, 1, 0);
    I(RES_ALU_ADD, n, 1, TT, 1, 0, 0, 0, 0, true, 7);
    I(VTA_ALUX_CPY, n, 1, K, 1, 0, 0, 0, 0, true, 1);
    I(VTA_ALUX_SUB, n, 1, K, 1, 0, TT, 1, 0);
    I(VTA_ALUX_CPY, n, 1, H, 1, 0, 0, 0, 0, true, 1);
    I(RES_ALU_SHR, n, 1, H, 1, 0, K, 1, 0);
    I(VTA_ALUX_MUL, n, NB, D, NB, 1, RV, 1, 0);
    I(RES_ALU_ADD, n, NB, D, NB, 1, H, 1, 0);
    I(RES_ALU_SHR, n, NB, D, NB, 1, TT, 1, 0);
    }
    // 4. q = clip((p * M + 2^(k-1)) >> k) into out
    VTARequant(cmd, 1, 1, k, -128, 127);
    I(VTA_ALUX_MUL, n, NB, P, NB, 1, 0, 0, 0, true, M);
    VTARequant(cmd, 0, 0, 0, 0, 0);
    VTADepPush(cmd, 2, 3);
    VTADepPop(cmd, 2, 3);
    const int nr = std::min(n, rows - r0);
    // VTAStoreBuffer2D(cmd, D, 4, xo, r0 * NB, n * NB, 1, n * NB);
    VTAStoreBuffer2D(cmd, P, 4, xo, r0 * NB, nr * NB, 1, nr * NB);
    VTADepPush(cmd, 3, 2);
    in8.next(r0 / n);
  }
  VTADepPop(cmd, 3, 2);
  if (smTime) clock_gettime(CLOCK_MONOTONIC, &lt[2]);
  VTASynchronize(cmd, 1 << 31);
  VTAReplayEnd(cmd, 1);
  } else if (smTime)
    lt[2] = lt[1];
  if (smTime) clock_gettime(CLOCK_MONOTONIC, &lt[3]);
  // VTABufferInvalidate(xo, 0, (size_t)R * W);
  VTABufferInvalidate(xo, 0, (size_t)rows * W);
  const int8_t *po = (const int8_t *)VTABufferGetVirtAddr(xo);
  if (cols == W)
    memcpy(out, po, (size_t)rows * cols);
  else
    for (int r = 0; r < rows; r++)
      memcpy(out + (size_t)r * cols, po + (size_t)r * W, cols);
  // VTABufferFree(xin);
  // VTABufferFree(xo);
  if (smTime) {
    clock_gettime(CLOCK_MONOTONIC, &lt[4]);
    auto us = [&](int i) { return (lt[i + 1].tv_sec - lt[i].tv_sec) * 1e6 + (lt[i + 1].tv_nsec - lt[i].tv_nsec) / 1e3; };
    fprintf(stderr, "EVTA_SM_TIME %d x %d n %d%s: in %.1f emit %.1f run %.1f out %.1f us\n", rows, cols, n, replayed ? " replay" : "",
            us(0), us(1), us(2), us(3));
  }
  static const bool check = getenv("EVTA_SM_CHECK") && atoi(getenv("EVTA_SM_CHECK")) > 0;
  if (check) {
    std::vector<int8_t> ref(cols);
    long bad = 0;
    for (int r = 0; r < rows; r++) {
      softmaxIntQRef(ref.data(), x + (size_t)r * cols, cols, T->E, T->RT, M, k);
      for (int c = 0; c < cols; c++)
        bad += ref[c] != out[(size_t)r * cols + c];
    }
    printf("EVTA_SM_CHECK softmax %d x %d: %ld differ\n", rows, cols, bad);
  }
  return 1;
}

//#### JO added (2026-11-14, ALU extension, docs/evta_isa_ext.md 8.12): global average pool on the EVTA (Resnet18 / 50,
//#### MobileNetV2: 7 x 7 -> 1 x 1), bit-exact with the CPU avgpool: out = clip(std::round(float(sum) * (inputScale /
//#### outputScale / area))). Input in the EVTA layout (NB blocks of H x W pixels x 16 channels, a VTA buffer), output NB x 16
//#### bytes to CPU memory (copied from a scratch VTA buffer). Per tile of nb blocks: one contiguous LOAD of nb * H * W inp
//#### entries, identity-weight GEMM into acc, one ALU ADD over (window position, block) (the same sum entry comes back
//#### every nb >= 18 steps: no ALU pipeline hazard, alu_ext_ref.h hazards(); else one ADD per window position), then
//#### sum * M (one or two ALU MULs, int16 immediates) with the requantize on the last one: (x + 2^(k-1) - (x < 0)) >> k
//#### (round 2), clip -128..127; STORE. M and k are searched once per (scales, area) over every possible sum so the result
//#### equals the CPU's float arithmetic for all of them (avgMulPlan). Two tiles at a time in the two halves of inp / acc.
//#### Returns 0 (not run; the caller runs the CPU avgpool) without the extended ALU / requantize, offsets, a window that
//#### is not the whole image, or no exact M. EVTA_AVGPOOL=0 turns it off; EVTA_RES_CHECK=1 compares with the CPU avgpool.
#ifndef VTA_ALUX_MUL
#define VTA_ALUX_MUL 4
#endif
namespace {
struct AvgMulPlan {
  bool ok = false;
  int k = 0, nm = 0, m[2] = {1, 1};
};
// M = m[0] (* m[1]), |m[i]| <= 32767, |sum * M| < 2^31, such that for every sum in [-128 area, 127 area]
// rq(sum * M, k) = clip(std::round(float(sum) * r)) with r = inputScale / outputScale / area as the CPU computes it
AvgMulPlan avgMulPlan(float inputScale, float outputScale, int area) {
  static std::mutex mu;
  static std::map<std::vector<float>, AvgMulPlan> plans;
  std::lock_guard<std::mutex> g(mu);
  auto key = std::vector<float>{inputScale, outputScale, (float)area};
  auto it = plans.find(key);
  if (it != plans.end())
    return it->second;
  const float filterArea = (float)area;
  const float r = inputScale / outputScale / filterArea;
  const int lo = -128 * area, hi = 127 * area;
  std::vector<int8_t> ref(hi - lo + 1);
  for (int s = lo; s <= hi; s++) {
    int32_t o = (int32_t)std::round(float(s) * r);
    ref[s - lo] = (int8_t)(o > 127 ? 127 : o < -128 ? -128 : o);
  }
  auto exact = [&](int64_t M, int k) {
    if (M <= 0 || M * (int64_t)128 * area >= ((int64_t)1 << 31))
      return false;
    for (int s = lo; s <= hi; s++) {
      int64_t v = s * M;
      v = k ? (v + ((int64_t)1 << (k - 1)) - (v < 0)) >> k : v;
      v = v > 127 ? 127 : v < -128 ? -128 : v;
      if ((int8_t)v != ref[s - lo])
        return false;
    }
    return true;
  };
  AvgMulPlan p;
  for (int nm = 1; nm <= 2 && !p.ok; nm++)
    for (int k = 0; k <= 31 && !p.ok; k++) {
      const int64_t c = (int64_t)std::floor((double)r * std::ldexp(1.0, k));
      for (int64_t M = c - 1; M <= c + 2 && !p.ok; M++) {
        if (M <= 0)
          continue;
        int f0 = 0, f1 = 1;
        if (nm == 1) {
          if (M > 32767)
            continue;
          f0 = (int)M;
        } else {
          if (M <= 32767)
            continue;
          for (int64_t d = (M + 32766) / 32767; d <= 32767 && d * d <= M * 32767; d++)
            if (M % d == 0 && M / d <= 32767) {
              f0 = (int)(M / d), f1 = (int)d;
              break;
            }
          if (!f0)
            continue;
        }
        if (exact(M, k)) {
          p.ok = true, p.k = k, p.nm = nm, p.m[0] = f0, p.m[1] = f1;
        }
      }
    }
  plans[key] = p;
  return p;
}

int avgpool_evta_run(void *input, void *output, int NB, int HW, const AvgMulPlan &mp, VTACommandHandle vtaCmdH,
                     uint32_t idEVTA) {
  const int INP_ALL = 2048, ACC_ALL = 2048, kHazard = 18;   // as maxpool_evta_run (conv_kernel's buffer sizes)
  const int maxHalf = std::min(INP_ALL / 2 / HW, ACC_ALL / 2 / (HW + 1));
  const int maxFull = std::min(INP_ALL / HW, ACC_ALL / (HW + 1));
  int nt = maxHalf > 0 ? (NB + maxHalf - 1) / maxHalf : 0;
  bool half = nt > 0;
  if (!half || (NB / nt < kHazard && NB <= maxFull)) {   // one tile over the whole buffers
    if (NB > maxFull)
      return -1;
    nt = 1, half = false;
  }
  struct Tile { int b0, nb; };
  std::vector<Tile> tiles;
  for (int t = 0, b0 = 0; t < nt; t++) {
    int nb = NB / nt + (t < NB % nt ? 1 : 0);
    tiles.push_back({b0, nb});
    b0 += nb;
  }
  const uint32_t INP_HALF = INP_ALL / 2, ACC_HALF = ACC_ALL / 2;
  VTASetDebugMode(vtaCmdH, 0);
  VTALoadBuffer2D(vtaCmdH, getIdentityWeights(idEVTA), 0, 1, 1, 1, 0, 0, 0, 0, RES_WGT_ENTRY, 1);
  for (size_t g = 0; g < tiles.size(); g += 2) {
    size_t n = std::min<size_t>(2, tiles.size() - g);
    for (size_t t = 0; t < n; t++)
      VTADepPush(vtaCmdH, 2, 1);
    for (size_t t = 0; t < n; t++) {
      const Tile &T = tiles[g + t];
      VTADepPop(vtaCmdH, 2, 1);
      VTALoadBuffer2D(vtaCmdH, input, (uint32_t)(T.b0 * HW), T.nb * HW, 1, T.nb * HW, 0, 0, 0, 0,
                      half ? t * INP_HALF : 0, 2);
      VTADepPush(vtaCmdH, 1, 2);
    }
    for (size_t t = 0; t < n; t++) {
      const Tile &T = tiles[g + t];
      const int aIn = half ? t * ACC_HALF : 0, aOut = aIn + T.nb * HW, inp = half ? t * INP_HALF : 0;
      VTADepPop(vtaCmdH, 1, 2);
      pushReset(vtaCmdH, idEVTA, aIn, T.nb * (HW + 1));
      pushResGemm(vtaCmdH, idEVTA, aIn, inp, T.nb * HW);
      if (T.nb >= kHazard)
        pushAlu2(vtaCmdH, idEVTA, RES_ALU_ADD, HW, T.nb, aOut, 0, 1, aIn, 1, HW);
      else
        for (int p = 0; p < HW; p++)
          pushAlu2(vtaCmdH, idEVTA, RES_ALU_ADD, 1, T.nb, aOut, 0, 1, aIn + p, 0, HW);
      for (int i = 0; i < mp.nm; i++) {
        if (i == mp.nm - 1)
          VTARequant(vtaCmdH, 1, mp.k ? 2 : 0, mp.k, -128, 127);
        pushAlu2(vtaCmdH, idEVTA, VTA_ALUX_MUL, 1, T.nb, aOut, 0, 1, aOut, 0, 1, true, mp.m[i]);
      }
      VTARequant(vtaCmdH, 0, 0, 0, 0, 0);
      VTADepPush(vtaCmdH, 2, 3);
    }
    for (size_t t = 0; t < n; t++) {
      const Tile &T = tiles[g + t];
      const int aOut = (half ? t * ACC_HALF : 0) + T.nb * HW;
      VTADepPop(vtaCmdH, 2, 3);
      VTAStoreBuffer2D(vtaCmdH, aOut, 4, output, (uint32_t)T.b0, T.nb, 1, T.nb);
      VTADepPush(vtaCmdH, 3, 2);
    }
    for (size_t t = 0; t < n; t++)
      VTADepPop(vtaCmdH, 3, 2);
  }
  VTASynchronize(vtaCmdH, 1 << 31);
  return 0;
}
} // namespace

int avgpool_evta(void *input, float inputScale, int8_t *output, float outputScale, int NB, int H, int W, int KH, int KW,
                 int pad_size, int stride_size, void *vtaCmdH, uint32_t idEVTA) {
  static const int on = getenv("EVTA_AVGPOOL") ? atoi(getenv("EVTA_AVGPOOL")) : 1;
  //#### JO changed (2026-11-23): VTAHasAluMul (was VTAHasAluExt): ADD vectors and MUL imm with rq, also on "_amul"
  if (!on || !VTAHasAluMul() || !evtaRequant() || KH != H || KW != W || pad_size || NB < 1)
    return 0;
  const int HW = H * W;
  const AvgMulPlan mp = avgMulPlan(inputScale, outputScale, HW);
  if (!mp.ok)
    return 0;
  static void *scratch[4] = {nullptr, nullptr, nullptr, nullptr};
  static size_t scratchSize[4] = {0, 0, 0, 0};
  const size_t no = (size_t)NB * 16;
  if (scratchSize[idEVTA] < no) {
    if (scratch[idEVTA])
      VTABufferFree(scratch[idEVTA]);
    scratch[idEVTA] = VTABufferAlloc(no);
    scratchSize[idEVTA] = no;
  }
  void *ob = scratch[idEVTA];
  int32_t replayKey[] = {5, NB, H, W, mp.k, mp.nm, mp.m[0], mp.m[1], (int32_t)idEVTA};
  void *replayBufs[] = {input, ob};
  int rc = 0;
  if (!VTAReplayBegin(vtaCmdH, replayKey, sizeof(replayKey), replayBufs, 2)) {
    rc = avgpool_evta_run(input, ob, NB, HW, mp, (VTACommandHandle)vtaCmdH, idEVTA);
    VTAReplayEnd(vtaCmdH, rc == 0);
  }
  if (rc)
    return 0;
  VTABufferInvalidate(ob, 0, no);
  memcpy(output, VTABufferGetVirtAddr(ob), no);
  static const bool check = getenv("EVTA_RES_CHECK") && atoi(getenv("EVTA_RES_CHECK")) > 0;
  if (check) {
    const size_t ni = (size_t)NB * HW * 16;
    VTABufferInvalidate(input, 0, ni);
    std::vector<int8_t> ref(no);
    avgpool((int8_t *)VTABufferGetVirtAddr(input), inputScale, 0, ref.data(), outputScale, 0, NB, H, W, 16, NB, 1, 1,
            16, KH, KW, 0, 1);
    size_t bad = 0, first = no;
    for (size_t i = 0; i < no; i++)
      if (output[i] != ref[i]) {
        if (!bad)
          first = i;
        bad++;
      }
    printf("EVTA_RES_CHECK avgpool %d x %dx%dx16 (k %d, M %d x %d): %zu of %zu differ", NB, H, W, mp.k, mp.m[0],
           mp.nm > 1 ? mp.m[1] : 1, bad, no);
    if (bad)
      printf(" (first at %zu: evta %d, cpu %d)", first, output[first], ref[first]);
    printf("\n");
  }
  return 1;
}

// #### add 260907, JO
// #### add __attribute__((weak)) to avoid the collision with the strong LLVMSupport when using VTASIM, 260908, JO  
//namespace llvm {
//    __attribute__((weak)) int DisableABIBreakingChecks = 0;
//}