#ifndef NPULIB_API_COMMAND_QUEUE_H_
#define NPULIB_API_COMMAND_QUEUE_H_


#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>   //#### JO added (2026-12-07): strstr (WgtClip)
#include <unordered_set>   //#### JO added (2026-12-07): ClippedWgt
#include <algorithm>
#include <sys/mman.h>
#include <fcntl.h>
#include <vta/driver.h>
#include "uop_kernel.h"

#include <memory>
#include <string>
#include <ctime>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace vta {

//#### JO added (2026-11-25, docs/mobilenetv2_multi4_sw.md 6): EVTA_CALL_TIME=1 splits the CPU time around every replayed
//#### EVTA call of a thread and prints it per replay id when the thread ends (stderr, "EVTA_CALL_TIME" lines):
//####   bundle: the end of the previous replayed call -> the vtalib conv entry (VTACallTimeMark; bundle code, wrappers)
//####   pre:    the conv entry (or the previous call's end, entries without a mark) -> ReplayBegin (key, epilogue, ...)
//####   find:   ReplayBegin -> the replay found (key string, hash lookup, relocation check)
//####   start:  VTADeviceRunStart (register writes), hook: the segment hook (input stream), wait: VTADeviceRunWait
//#### Gaps over 3 ms (between inferences) are left out.
struct CallTimeAcc {
  double bundle{0}, pre{0}, find{0}, start{0}, hook{0}, wait{0};
  long calls{0}, runs{0}, rewrites{0}, variants{0};   // instructions rewritten for new addresses, variants made
};
struct CallTimes {
  double last_end{0}, mark{0};
  std::unordered_map<uint32_t, CallTimeAcc> by_id;
  ~CallTimes() {
    if (by_id.empty()) return;
    std::vector<uint32_t> ids;
    for (auto &p : by_id) ids.push_back(p.first);
    std::sort(ids.begin(), ids.end());
    CallTimeAcc all;
    long inf = 0;
    for (uint32_t id : ids) {
      const CallTimeAcc &a = by_id[id];
      inf = std::max(inf, a.calls);
      fprintf(stderr, "EVTA_CALL_TIME id %u calls %ld runs %ld us/call bundle %.2f pre %.2f find %.2f start %.2f hook %.2f wait %.2f\n",
              id, a.calls, a.runs, a.bundle / a.calls, a.pre / a.calls, a.find / a.calls, a.start / a.calls, a.hook / a.calls,
              a.wait / a.calls);
      all.bundle += a.bundle, all.pre += a.pre, all.find += a.find, all.start += a.start, all.hook += a.hook;
      all.wait += a.wait, all.calls += a.calls, all.runs += a.runs, all.rewrites += a.rewrites, all.variants += a.variants;
    }
    // ids shared by several calls of one inference: the most frequent id's count is an upper bound of the inferences;
    // the totals are printed per call and in all
    fprintf(stderr, "EVTA_CALL_TIME all calls %ld runs %ld ms in all: bundle %.3f pre %.3f find %.3f start %.3f hook %.3f wait %.3f;"
            " rewrites %ld variants %ld\n",
            all.calls, all.runs, all.bundle / 1e3, all.pre / 1e3, all.find / 1e3, all.start / 1e3, all.hook / 1e3,
            all.wait / 1e3, all.rewrites, all.variants);
  }
};
inline bool CallTimeOn() {
  static const bool on = getenv("EVTA_CALL_TIME") && atoi(getenv("EVTA_CALL_TIME")) > 0;
  return on;
}
inline double CallTimeNow() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1e6 + t.tv_nsec * 1e-3;
}
inline CallTimes &CallTimesTL() {
  static thread_local CallTimes t;
  return t;
}

/*!
 * \brief The command queue object that handles the request.
 */
class CommandQueue {
 public:
  CommandQueue(int index=0) {
    this->InitSpace(index);
  }
  void InitSpace(int index) {
    uop_queue_.InitSpace();
    insn_queue_.InitSpace();
    device_ = VTADeviceAlloc(index);
    CHECK(device_ != nullptr);
    evta_index_ = index;
  }

  ~CommandQueue() {
    VTADeviceFree(device_);
  }

  uint32_t GetElemBytes(uint32_t memory_id) {
    uint32_t elem_bytes = 0;
    switch (memory_id) {
      case VTA_MEM_ID_UOP:
          elem_bytes = VTA_UOP_ELEM_BYTES;
          break;
      case VTA_MEM_ID_INP:
          elem_bytes = VTA_INP_ELEM_BYTES;
          break;
      case VTA_MEM_ID_WGT:
          elem_bytes = VTA_WGT_ELEM_BYTES;
          break;
      case VTA_MEM_ID_ACC:
          elem_bytes = VTA_ACC_ELEM_BYTES;
          break;
      case VTA_MEM_ID_OUT:
          elem_bytes = VTA_INP_ELEM_BYTES;
          break;
      case VTA_MEM_ID_MOVE:
          elem_bytes = VTA_INP_ELEM_BYTES;
      default:
          LOG(FATAL) << "Memory id not recognized:" << memory_id;
          break;
    }
    /*
     * elements size should not larger than VTA_PAGE_BYTES.
     *
     */
    CHECK_GE(VTA_PAGE_BYTES, elem_bytes);
    return elem_bytes;
  }

  //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.10): the packed 32 x 32 GEMM ("_o2pk" bitstreams, gemm_sa PK) holds two
  //#### weights per DSP 19 bits apart and needs them in -127..127: every wgt LOAD first turns -128 into -127 in its DRAM region
  //#### (and flushes what it changed). Constant weights change once; weights written at run time are clipped where they are made
  //#### (replays do not come here). EVTA_WCLIP=0|1 overrides (1 on another bitstream gives the same bytes as "_o2pk").
  static bool WgtClip() {
    static const bool on = [] {
      const char *e = getenv("EVTA_WCLIP");
      if (e && *e) return atoi(e) > 0;
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      //#### JO changed (2026-12-08): not on "_o2pkh" (the load clips the weights in hardware)
      bool r = f && fgets(name, sizeof(name), f) && strstr(name, "_o2pk") && !strstr(name, "_o2pkh") && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
      return r;
    }();
    return on;
  }
  static std::unordered_set<uint64_t>& ClippedWgt() { static std::unordered_set<uint64_t> s; return s; }
  //#### JO changed (2026-12-08): 8 bytes at a time (a row is whole 256-byte entries); a byte is touched only in a word that has -128
  static void ClipWgt(DataBuffer* b, uint32_t off, uint32_t xs, uint32_t ys, uint32_t st) {
    int8_t* base = static_cast<int8_t*>(b->virt_addr());
    for (uint32_t y = 0; y < ys; y++) {
      const size_t o = ((size_t)off + (size_t)y * st) * VTA_WGT_ELEM_BYTES, n = (size_t)xs * VTA_WGT_ELEM_BYTES;
      bool ch = false;
      uint64_t *w = reinterpret_cast<uint64_t *>(base + o);
      for (size_t i = 0; i < n / 8; i++) {
        const uint64_t x = w[i] ^ 0x8080808080808080ull;   // a byte 0x80 (-128) becomes 0
        if (!((x - 0x0101010101010101ull) & ~x & 0x8080808080808080ull)) continue;
        int8_t *c = reinterpret_cast<int8_t *>(w + i);
        for (int k = 0; k < 8; k++)
          if (c[k] == -128) { c[k] = -127; ch = true; }
      }
      if (ch) b->FlushCache(o, n);
    }
  }
  //#### JO added (2026-12-08): the wgt LOAD regions LoadBuffer2D has clipped (a recording LOADs the same weights for every tile:
  //#### scanning them each time cost about 130 ms in the first image of Resnet18 / VGG16)
  static std::unordered_set<uint64_t>& ClippedLoads() { static std::unordered_set<uint64_t> s; return s; }
  //#### JO added (2026-12-08): whole wgt buffers the bundle library clipped at their first use (VTAMarkWgtClipped)
  static std::unordered_set<const void *>& WgtClippedBufs() { static std::unordered_set<const void *> s; return s; }

  void LoadBuffer2D(void* src_dram_addr,
                    uint32_t src_elem_offset,
                    uint32_t x_size,
                    uint32_t y_size,
                    uint32_t x_stride,
                    uint32_t x_pad_before,
                    uint32_t y_pad_before,
                    uint32_t x_pad_after,
                    uint32_t y_pad_after,
                    uint32_t dst_sram_index,
                    uint32_t dst_memory_type) {
    VTAMemInsn* insn = insn_queue_.CreateMemInsn(dst_memory_type);
    insn->opcode = VTA_OPCODE_LOAD;
    insn->memory_type = dst_memory_type;
    insn->sram_base = dst_sram_index;
    DataBuffer* src = DataBuffer::FromHandle(src_dram_addr);
    //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.10): weights -128 -> -127 in DRAM before a wgt LOAD (WgtClip)
    if (dst_memory_type == VTA_MEM_ID_WGT && WgtClip() && !WgtClippedBufs().count(src_dram_addr)) {   //#### JO: + WgtClippedBufs (2026-12-08)
      //#### JO changed (2026-12-08): once per region (address, rows, row length, stride); weights written at run time are clipped
      //#### where they are made (wclipBuf), so a region seen before is not scanned again
      const uint64_t key = ((uint64_t)(src->phy_addr() / VTA_WGT_ELEM_BYTES + src_elem_offset) << 24) ^
                           ((uint64_t)x_size << 48) ^ ((uint64_t)y_size << 36) ^ (uint64_t)x_stride;
      if (ClippedLoads().insert(key).second) ClipWgt(src, src_elem_offset, x_size, y_size, x_stride);
    }
    if(dst_memory_type!=VTA_MEM_ID_MOVE) {
      insn->dram_base = src->phy_addr() / GetElemBytes(dst_memory_type) + src_elem_offset;
      if (rec_) RecordReloc(src, insn->dram_base, GetElemBytes(dst_memory_type));
    }
    else {
      insn->dram_base = *(uint32_t *) src_dram_addr;
    }
    insn->y_size = y_size;
    insn->x_size = x_size;
    insn->x_stride = x_stride;
    insn->y_pad_0 = y_pad_before;
    insn->y_pad_1 = y_pad_after;
    insn->x_pad_0 = x_pad_before;
    insn->x_pad_1 = x_pad_after;
    this->CheckInsnOverFlow();
  }

  void StoreBuffer2D(uint32_t src_sram_index,
                     uint32_t src_memory_type,
                     void* dst_dram_addr,
                     uint32_t dst_elem_offset,
                     uint32_t x_size,
                     uint32_t y_size,
                     uint32_t x_stride) {
    VTAMemInsn* insn = insn_queue_.CreateStoreInsn();
    insn->opcode = VTA_OPCODE_STORE;
    insn->memory_type = src_memory_type;
    insn->sram_base = src_sram_index;
    DataBuffer* dst = DataBuffer::FromHandle(dst_dram_addr);
    insn->dram_base = dst->phy_addr() / GetElemBytes(src_memory_type) + dst_elem_offset;
    if (rec_) RecordReloc(dst, insn->dram_base, GetElemBytes(src_memory_type));
    insn->y_size = y_size;
    insn->x_size = x_size;
    insn->x_stride = x_stride;
    insn->y_pad_0 = 0;
    insn->y_pad_1 = 0;
    insn->x_pad_0 = 0;
    insn->x_pad_1 = 0;
    //#### JO added (2026-12-11, VTASetStoreResidual, "_sr"): a STORE into the output buffer named there adds the residual at the
    //#### same element offset in the store (store_dma.v RES): r_dram in pad_0 (relocated as dram_base), the parameters in pad_1
    if (sres_out_ && dst == sres_out_) {
      insn->pad_0 = (uint32_t)(sres_buf_->phy_addr() / GetElemBytes(src_memory_type) + dst_elem_offset);
      insn->pad_1 = sres_cfg_;
      if (rec_) RecordReloc(sres_buf_, (uint32_t)insn->pad_0, GetElemBytes(src_memory_type), 1);
    }
    insn->spool = spool_;   //#### JO added (2026-12-13, VTASetStorePool, "_sp")
    //#### JO added (2026-12-15, docs/resnet50_optimization.md §5.26, "_s2", store_dma2.v): par (bit 241 = pad_1 bit 49): all the out
    //#### entries of this STORE lie in one half of the out buffer (entries of VTA_ACC_BUFF_DEPTH / 2, both pages), so the
    //#### store may run it in that half's lane beside a STORE of the other half. Not a pooling STORE (lane 1 has no pool reader).
    if (Store2() && !(spool_ >> 31 & 1) && src_memory_type == VTA_MEM_ID_OUT) {
      const uint32_t H = VTA_ACC_BUFF_DEPTH / 2, n = x_size * y_size;
      if (n == 0 || src_sram_index / H == (src_sram_index + n - 1) / H) insn->pad_1 |= 1ull << 49;
    }
    this->CheckInsnOverFlow();

    //printf("store2d dram_addr = %p, dst->phy_addr=%p (drambase=%p)\n",dst_dram_addr, (void*)dst->phy_addr(), (void*)insn->dram_base );

  }

  //#### JO added (2026-11-04, requantize): rq_* of the GEMM / ALU instructions pushed from now on (VTARequant)
  struct Requant { bool en = false; int round = 0, shift = 0, lo = -128, hi = 127; };
  Requant rq_;
  //#### JO added (2026-12-10, "_rqa"): rq_acc of the ALU instructions pushed from now on (VTARequantAcc)
  bool rq_acc_ = false;
  void SetRequantAcc(int en) { rq_acc_ = en != 0; }
  //#### JO added (2026-12-15, "_s2"): the bitstream's store has two lanes (store_dma2.v): "_s2_" in its name; EVTA_STORE2=0|1 overrides
  static bool Store2() {
    static int on = -1;
    if (on < 0) {
      const char *e = getenv("EVTA_STORE2");
      if (e && *e) on = atoi(e) > 0;
      else {
        char name[256] = {0};
        FILE *f = fopen("/tmp/evta_bitstream", "r");
        on = f && fgets(name, sizeof(name), f) && strstr(name, "_s2_") && strncmp(name, "FAILED", 6);
        if (f) fclose(f);
      }
    }
    return on > 0;
  }
  //#### JO added (2026-12-11, "_sr", store_dma.v RES): the STOREs into out from now on add res (VTASetStoreResidual; out null: off)
  DataBuffer *sres_out_{nullptr}, *sres_buf_{nullptr};
  uint64_t sres_cfg_{0};
  void SetStoreResidual(void *out, void *res, uint64_t cfg) {
    sres_out_ = out ? DataBuffer::FromHandle(out) : nullptr;
    sres_buf_ = res ? DataBuffer::FromHandle(res) : nullptr;
    sres_cfg_ = cfg;
    if (!sres_buf_) sres_out_ = nullptr;
  }
  //#### JO added (2026-12-13, "_sp", store_dma.v POOL): the STOREs pushed from now on read a conv tile and write its max pool
  //#### (VTASetStorePool; cfg as VTAMemInsn.spool, 0 = off)
  uint32_t spool_ = 0;
  void SetStorePool(uint32_t cfg) { spool_ = cfg; }
  //#### JO added (2026-12-12, "_opg"): out_page of the GEMM instructions pushed from now on (VTASetOutPage)
  int out_page_ = 0;
  void SetOutPage(int p) { out_page_ = p & 1; }
  //#### JO added (2026-12-12, "_bf"): bias_add / bias_base of the GEMM instructions pushed from now on (VTASetBiasAdd)
  int bias_add_ = 0; uint32_t bias_base_ = 0;
  void SetBiasAdd(int en, uint32_t base) { bias_add_ = en != 0; bias_base_ = en ? base : 0; }
  void SetRequant(int en, int round, int shift, int lo, int hi) {
    rq_.en = en != 0; rq_.round = round; rq_.shift = shift; rq_.lo = lo; rq_.hi = hi;
  }
  //#### JO added (2026-11-11, ALU extension, docs/evta_isa_ext.md 8.8): lut_en of the ALU instructions pushed from now on
  //#### (VTAAluLut); only an "_alux" bitstream reads it
  bool alu_lut_ = false;
  void SetAluLut(int en) { alu_lut_ = en != 0; }
  template <class T> void ApplyRequant(T *insn) const {
    insn->rq_en = rq_.en;
    insn->rq_round = rq_.en ? rq_.round : 0;
    insn->rq_shift = rq_.en ? rq_.shift : 0;
    insn->rq_lo = rq_.en ? rq_.lo : 0;
    insn->rq_hi = rq_.en ? rq_.hi : 0;
  }

  void DepPush(int from_qid, int to_qid) {
   // printf("dep_push(%d %d)\n",from_qid, to_qid);
    insn_queue_.DepPush(from_qid, to_qid);
  }

  void DepPop(int from_qid, int to_qid) {
  //  printf("dep_pop(%d %d)\n",from_qid, to_qid);    
    insn_queue_.DepPop(from_qid, to_qid);
  }

  void ReadBarrier(void* buffer, uint32_t elem_bits, uint32_t start, uint32_t extent) {
    if (!(debug_flag_ & VTA_DEBUG_SKIP_READ_BARRIER)) {
      //printf("CmdQ ReadBarrier\n");
      uint32_t elem_bytes = (elem_bits + 8 - 1) / 8;
      DataBuffer::FromHandle(buffer)->FlushCache(
          elem_bytes * start, elem_bytes * extent);
    }
  }

  void WriteBarrier(void* buffer, uint32_t elem_bits, uint32_t start, uint32_t extent) {
    if (!(debug_flag_ & VTA_DEBUG_SKIP_WRITE_BARRIER)) {
      //printf("CmdQ WriteBarrier\n");
      uint32_t elem_bytes = (elem_bits + 8 - 1) / 8;
      DataBuffer::FromHandle(buffer)->InvalidateCache(
          elem_bytes * start, elem_bytes * extent);
    }
  }

  //#### JO added (2026-12-14, docs/resnet50_optimization.md 5.23): EVTA_TIME_STORE_NOWAIT=3 (timing only, results wrong): no run
  //#### waits for a STORE, the Synchronize barrier before the FINISH included (with VTABundle.cpp conv_kernel's >= 2: no STORE
  //#### token at all in a conv). The bound of hiding a run's last STOREs behind the next run (which then reads DRAM too early).
  static bool StoreTailNoWait() {
    static const bool on = getenv("EVTA_TIME_STORE_NOWAIT") && atoi(getenv("EVTA_TIME_STORE_NOWAIT")) >= 3;
    return on;
  }
  //#### JO added (2026-12-15, EVTA_RUN_TAIL, docs/resnet50_optimization.md 5.27): the store tokens a run leaves to the next run.
  //#### A conv whose last group's STOREs read an out page (VTABundle.cpp conv_kernel, opgOn) does not pop their tokens and calls
  //#### TailSet(n, info): Synchronize then leaves out the store barrier, so the run (its FINISH, or the next chained run) does not
  //#### wait for those STOREs. The next run either takes them (TailTake, before its first instruction: conv_kernel pops them
  //#### where its out page and its input LOAD need it, so its weight / bias LOADs and resets overlap the STOREs) or Synchronize
  //#### puts the pops before the run's first instruction (any other entry: as before). The tail is part of every replay key
  //#### (ReplayBegin), a replay sets the tail its recording left (tout), and the CPU side waits for it (DrainTail from
  //#### WaitPendingFor: a run of the pops and a FINISH). Only with chained runs (ChainOn); EVTA_RUN_TAIL=0 off
  static bool TailOn() {
    static const bool on = !getenv("EVTA_RUN_TAIL") || atoi(getenv("EVTA_RUN_TAIL")) != 0;
    return on && ChainOn() && !StoreTailNoWait();
  }
  static bool TailLog() {
    static const bool on = getenv("EVTA_TAIL_LOG") && atoi(getenv("EVTA_TAIL_LOG"));
    return on;
  }
  //#### the tokens set aside in the run being built (from_prev 0), else the last run's if this run has no instruction yet (1)
  uint32_t TailTake(uint64_t *info, int *from_prev) {
    if (tail_set_) {
      tail_set_ = false;
      *info = tail_set_info_;
      *from_prev = 0;
      return tail_set_n_;
    }
    if (!tail_n_ || insn_queue_.count() != 0 || insn_queue_.PendingPop()) return 0;
    const uint32_t n = tail_n_;
    *info = tail_info_;
    *from_prev = 1;
    tail_n_ = 0;
    tail_info_ = 0;
    if (TailLog()) fprintf(stderr, "EVTA_TAIL take %u\n", n);
    return n;
  }
  void TailSet(uint32_t n, uint64_t info) {
    tail_set_ = n != 0;
    tail_set_n_ = n;
    tail_set_info_ = info;
  }
  void DrainTail() {
    if (!tail_n_) return;
    WaitPending();
    const uint32_t n = tail_n_;
    if (drain_cap_ < n + 1) {
      if (drain_insn_) VTAMemFree(drain_insn_);
      drain_cap_ = n + 1 < 16 ? 16 : n + 1;
      drain_insn_ = VTAMemAlloc(drain_cap_ * sizeof(VTAGenericInsn), 1);
      CHECK(drain_insn_ != nullptr);
      drain_phy_ = VTAMemGetPhyAddr(drain_insn_);
    }
    memset(drain_insn_, 0, (n + 1) * sizeof(VTAGenericInsn));
    for (uint32_t i = 0; i < n; i++) {
      VTAMemInsn *m = InsnAt(drain_insn_, i);
      m->opcode = VTA_OPCODE_LOAD;
      m->memory_type = VTA_MEM_ID_UOP;
      m->pop_next_dep = 1;
    }
    static_cast<VTAGenericInsn *>(drain_insn_)[n].opcode = VTA_OPCODE_FINISH;
    VTAFlushCache(drain_insn_, drain_phy_, (n + 1) * sizeof(VTAGenericInsn));
    if (TailLog()) fprintf(stderr, "EVTA_TAIL drain %u\n", n);
    if (VTADeviceRun(device_, drain_phy_, n + 1, 1u << 31)) {
      fprintf(stderr, "vtalib: the run that waits for the last run's %u STORE tokens timed out\n", n);
      fflush(stdout);
      fflush(stderr);
      _exit(5);
    }
    tail_n_ = 0;
    tail_info_ = 0;
    tail_bufs_.clear();
  }
  void Synchronize(uint32_t wait_cycles) {
    WaitPending();   //#### JO added (2026-12-11, EVTA_ASYNC)
    //#### JO added (2026-12-15, EVTA_RUN_TAIL): the last run's store tokens not taken by this run: popped before its first instruction
    if (tail_n_ && insn_queue_.count() != 0) {
      insn_queue_.PrependStorePops(tail_n_);
      if (rec_)
        for (auto &c : rec_->relocs)
          if (c.seg == (uint32_t)rec_->segs.size()) c.idx += tail_n_;
      if (TailLog()) fprintf(stderr, "EVTA_TAIL prepend %u\n", tail_n_);
      tail_n_ = 0;
      tail_info_ = 0;
    }
    sync_keep_ = tail_set_ && !(debug_flag_ & VTA_DEBUG_FORCE_SERIAL);
    //printf("sync\n");    
    // Insert dependences to force serialization         
    if (debug_flag_ & VTA_DEBUG_FORCE_SERIAL) {
      insn_queue_.RewriteForceSerial();
    } else {
      // This will issue finish after last store finishes
      //#### JO changed (2026-12-14, timing only): with StoreTailNoWait the STOREs left go on during the next run
      //insn_queue_.DepPush(kStoreStage, kComputeStage);
      //#### JO changed (2026-12-15, EVTA_RUN_TAIL): nor with a tail left to the next run (sync_keep_)
      //if (!StoreTailNoWait()) insn_queue_.DepPush(kStoreStage, kComputeStage);
      if (!StoreTailNoWait() && !sync_keep_) insn_queue_.DepPush(kStoreStage, kComputeStage);
      insn_queue_.DepPush(kLoadStage, kComputeStage);
      //insn_queue_.DepPop(kStoreStage, kComputeStage);
      //if (!StoreTailNoWait()) insn_queue_.DepPop(kStoreStage, kComputeStage);
      if (!StoreTailNoWait() && !sync_keep_) insn_queue_.DepPop(kStoreStage, kComputeStage);
      insn_queue_.DepPop(kLoadStage, kComputeStage);
      insn_queue_.CommitPendingPop(kComputeStage);
    }
    // NOTE: FINISH cannot contain pop
    VTAGemInsn* insn = insn_queue_.CreateGemInsn();
    insn->opcode = VTA_OPCODE_FINISH;
    CHECK(!insn_queue_.PendingPop());
    // Check if there are no instruction to execute at all
    if (insn_queue_.count() == 0) return;
    //#### JO added (2026-11-02): EVTA_PRE_RUN_AT=1: the pre-run wait before the copy and cache flush of the queues
    //#### instead of after them (hang hunt: time since the last run vs time since the flush)
    if (PreRunAt() == 1) PreRunWait();
    // Synchronization for the queues
    uop_queue_.AutoReadBarrier();
    insn_queue_.AutoReadBarrier();
    // Dump instructions if debug enabled

    if (debug_flag_ & VTA_DEBUG_DUMP_INSN) {
      insn_queue_.DumpInsn();
    }

    //printf("[Synchronize] check last instruction FINISH");
    // Make sure that the last instruction is a finish instruction
    CHECK(reinterpret_cast<VTAMemInsn*>(
    insn_queue_.data())[insn_queue_.count()-1].opcode == VTA_OPCODE_FINISH);
    //printf(" -- DONE\n");

    //printf("[Synchronize] check exceed physical memory limit");
    // Make sure that we don't exceed contiguous physical memory limits
    CHECK(insn_queue_.count() * sizeof(VTAGenericInsn) < VTA_MAX_XFER);
    //printf(" -- DONE\n");
    if (rec_) RecordSegment();

    //#### JO added (2026-11-01): EVTA_STORE_SENTINEL=1 fills the DRAM the STOREs of this run write with 0xA5 first
    StoreSentinelFill();
    XclipEmu(insn_queue_.data(), insn_queue_.count());   //#### JO added (2026-12-01)
    if (PreRunAt() == 0) PreRunWait();
    //printf("[Synchronize] device run. device=%p", device_);
    int timeout = VTADeviceRun(
        device_,
        insn_queue_.dram_phy_addr(),
        insn_queue_.count(),
        wait_cycles);
    //printf("[Synchronize] device run. -- DONE\n");

    //printf("[Synchronize] check timeout");
    //#### JO added (2026-11-01): a timed-out run (EVTA_RUN_TIMEOUT_MS, pynq_driver.cc) saves its instructions
    if (timeout) {
      char name[128];
      snprintf(name, sizeof(name), "/tmp/evta_hang_%d_%08x.insn", (int)getpid(), (unsigned)insn_queue_.dram_phy_addr());
      FILE *fp = fopen(name, "wb");
      if (fp) {
        fwrite(insn_queue_.data(), sizeof(VTAGenericInsn), insn_queue_.count(), fp);
        fclose(fp);
        fprintf(stderr, "instructions of the run saved in %s (%u x %zu bytes)\n", name, (unsigned)insn_queue_.count(),
                sizeof(VTAGenericInsn));
      }
      insn_queue_.CompareDram("insn");
      uop_queue_.CompareDram("uop");
      StoreSentinelReport();
      //#### exit at once (not the CHECK's abort: apport takes the core dump of the process for minutes, and the CMA
      //#### stays allocated until it is done, so the next bitstream load fails with ENOMEM)
      fflush(stdout);
      fflush(stderr);
      _exit(5);
    }
    CHECK_EQ(timeout, 0);
    //printf(" -- DONE\n");
    
    //printf("[Synchronize] reset uop queue");
    // Reset buffers
    uop_queue_.Reset();
    //printf(" -- DONE\n");

    //printf("[Synchronize] reset uop queue");
    insn_queue_.Reset();
    //printf(" -- DONE\n");    
    //#### JO added (2026-12-15, EVTA_RUN_TAIL): the store tokens this run left (their buffers unknown here: tail_bufs_ empty)
    tail_n_ = sync_keep_ ? tail_set_n_ : 0;
    tail_info_ = sync_keep_ ? tail_set_info_ : 0;
    tail_set_ = false;
    sync_keep_ = false;
    tail_bufs_.clear();
    if (tail_n_) {
      auto &pq = PendingQueues();
      if (std::find(pq.begin(), pq.end(), this) == pq.end()) pq.push_back(this);
    }
    //#### JO added (2026-11-02): EVTA_DOUBLE_QUEUE=1: the next run's uops and instructions in the other buffers
    //#### (the uop LOADs take the buffer's address when they are made, so swap before the next run is built)
    if (DoubleQueue()) {
      uop_queue_.SwapBuffer();
      insn_queue_.SwapBuffer();
    }
  }

  int Synchronize_CNU(uint32_t wait_cycles, char* rec_cache = NULL, int buf_size = 0, int num_cache = 0, int record = -1) {
    //printf("sync\n");    
    // Insert dependences to force serialization
    int counter = 0;
    if(record != 0){                
      if (debug_flag_ & VTA_DEBUG_FORCE_SERIAL) {
        insn_queue_.RewriteForceSerial();
      } else {
        // This will issue finish after last store finishes
        insn_queue_.DepPush(kStoreStage, kComputeStage);
        insn_queue_.DepPush(kLoadStage, kComputeStage);
        insn_queue_.DepPop(kStoreStage, kComputeStage);
        insn_queue_.DepPop(kLoadStage, kComputeStage);
        insn_queue_.CommitPendingPop(kComputeStage);
      }
      // NOTE: FINISH cannot contain pop
      VTAGemInsn* insn = insn_queue_.CreateGemInsn();
      insn->opcode = VTA_OPCODE_FINISH;
      CHECK(!insn_queue_.PendingPop());
    }
    // Check if there are no instruction to execute at all
    if (insn_queue_.count() == 0 && record != 0) return 0;
    if(record == 0){
      memcpy(insn_queue_.dram_point(), rec_cache, buf_size);
    }else if(record == 1){
      memcpy(rec_cache, insn_queue_.dram_point(), insn_queue_.count() * sizeof(VTAGenericInsn));
    }
    // Synchronization for the queues
    uop_queue_.AutoReadBarrier();
    if(record == 0){
      insn_queue_.ManualReadBarrier(buf_size);
    }else{                                                                
      insn_queue_.AutoReadBarrier();
    }
    // Dump instructions if debug enabled

    if (debug_flag_ & VTA_DEBUG_DUMP_INSN) {
        insn_queue_.DumpInsn();      
    }

    //printf("[Synchronize] check last instruction FINISH");
    // Make sure that the last instruction is a finish instruction
    if(record != 0){                                                             
      CHECK(reinterpret_cast<VTAMemInsn*>(
      insn_queue_.data())[insn_queue_.count()-1].opcode == VTA_OPCODE_FINISH);
    }                                                                              
    //printf(" -- DONE\n");

    //printf("[Synchronize] check exceed physical memory limit");
    // Make sure that we don't exceed contiguous physical memory limits
    if(record != 0){                                                                   
      CHECK(insn_queue_.count() * sizeof(VTAGenericInsn) < VTA_MAX_XFER);
    }
    //printf(" -- DONE\n");

    counter = insn_queue_.count() * sizeof(VTAGenericInsn);
    //printf("[Synchronize] device run. device=%p", device_);
    int timeout;
    if(record == 0){                                                         
        timeout = VTADeviceRun(
        device_,
        insn_queue_.dram_phy_addr(),
        buf_size/sizeof(VTAGenericInsn),
        wait_cycles);
    }else{                              
        timeout = VTADeviceRun(
        device_,
        insn_queue_.dram_phy_addr(),
        insn_queue_.count(),
        wait_cycles);
    }
    //printf("[Synchronize] device run. -- DONE\n");

    //printf("[Synchronize] check timeout");
    CHECK_EQ(timeout, 0);
    //printf(" -- DONE\n");
    
    //printf("[Synchronize] reset uop queue");
    // Reset buffers
    uop_queue_.Reset();
    //printf(" -- DONE\n");

    //printf("[Synchronize] reset uop queue");
    insn_queue_.Reset();
    //printf(" -- DONE\n");    
    return counter;                           
  }

  //#### JO added (2026-11-02): record / replay of an EVTA call (AOT stage 0, docs/evta_runtime_aot.md 5.2).
  //#### The bundle entry (conv, maxpool, fc) calls ReplayBegin with a key (its scalar arguments) and its VTA buffers.
  //#### The first call with a key records: the uop SRAM is marked empty (every uop of the call is LOADed inside it),
  //#### each run (Synchronize) of the call is copied after its queues are built (instructions, uops; the uop LOADs
  //#### point at the copy) and each LOAD / STORE of one of the buffers notes its offset from that buffer; ReplayEnd
  //#### keeps it. A later call with the key runs the copies (the buffers' addresses patched in if they moved) and
  //#### generates nothing. The relocation table is what a compile-time instruction blob needs as well (stage 1).
  //#### EVTA_REPLAY=0 turns it off; EVTA_REPLAY_MB (default 16) limits the copies per EVTA; EVTA_REPLAY_LOG=1 prints them.
  int ReplayBegin(const void *key, int key_bytes, void *const *bufs, int nbufs) {
    if (!ReplayOn()) return 0;
    const double tb = CallTimeOn() ? CallTimeNow() : 0;   //#### JO added (2026-11-25): EVTA_CALL_TIME
    if (rec_) DropRecording();
    if (insn_queue_.count() != 0) return 0;
    //#### JO added (2026-11-25, docs/mobilenetv2_multi4_sw.md 6): a bundle calls its EVTA entries in the same order every
    //#### inference: the replay after the last one is guessed first (one compare instead of a string and a hash lookup)
    //#### JO changed (2026-12-15, EVTA_RUN_TAIL): the key + the tail the last run left (the recording pops those tokens)
    char sfx[12];
    memcpy(sfx, &tail_n_, 4);
    memcpy(sfx + 4, &tail_info_, 8);
    Replay *guess = last_replay_ ? last_replay_->next : nullptr;
    //if (guess && guess->key.size() == (size_t)key_bytes && !memcmp(guess->key.data(), key, key_bytes)) {
    if (guess && guess->key.size() == (size_t)key_bytes + sizeof(sfx) && !memcmp(guess->key.data(), key, key_bytes) &&
        !memcmp(guess->key.data() + key_bytes, sfx, sizeof(sfx))) {
      last_replay_ = guess;
      RunReplay(*guess, bufs, nbufs, tb);
      return 1;
    }
    std::string k(static_cast<const char *>(key), key_bytes);
    k.append(sfx, sizeof(sfx));
    auto it = replays_.find(k);
    if (it != replays_.end()) {
      if (last_replay_) last_replay_->next = it->second;
      last_replay_ = it->second;
      RunReplay(*it->second, bufs, nbufs, tb);
      return 1;
    }
    last_replay_ = nullptr;
    if (replay_bytes_ >= ReplayLimit()) return 0;
    rec_ = new Replay;
    rec_key_ = k;
    seg_tag_ = -1;
    for (int i = 0; i < nbufs; i++) {
      rec_->bufs.push_back(bufs[i] ? DataBuffer::FromHandle(bufs[i])->phy_addr() : 0);
      rec_bufs_.push_back(bufs[i] ? DataBuffer::FromHandle(bufs[i]) : nullptr);
    }
    uop_queue_.UopReset();
    return 0;
  }
  void ReplayEnd(bool ok) {
    if (!rec_) return;
    if (!ok || !rec_ok_ || rec_->segs.empty() || insn_queue_.count() != 0) {
      DropRecording();
      return;
    }
    replay_bytes_ += rec_->bytes;
    rec_->id = (uint32_t)replays_.size();
    if (ReplayDumpDir())
      for (size_t i = 0; i < rec_->segs.size(); i++) DumpSegment(ReplayDumpDir(), rec_->id, i, rec_->segs[i]);
    MemExperiment(*rec_);
    TokenExperiment(*rec_);   //#### JO added (2026-12-16)
    if (ReplayLog())
      fprintf(stderr, "EVTA %d replay %zu: %zu runs, %u instructions, %zu relocations, %zu bytes (%zu in all)\n",
              evta_index_, replays_.size(), rec_->segs.size(), rec_->insns, rec_->relocs.size(), rec_->bytes,
              replay_bytes_);
    rec_->key = rec_key_;
    rec_->tout_n = tail_n_;   //#### JO added (2026-12-15, EVTA_RUN_TAIL)
    rec_->tout_info = tail_info_;
    for (auto &c : rec_->relocs)
      if (InsnAt(rec_->segs[c.seg].insn, c.idx)->opcode == VTA_OPCODE_STORE) rec_->store_bufs |= 1u << c.buf;
    if (tail_n_ && tail_bufs_.empty())
      for (size_t i = 0; i < rec_->bufs.size(); i++)
        if (rec_->store_bufs >> i & 1) tail_bufs_.push_back(rec_->bufs[i]);
    replays_[rec_key_] = rec_;
    rec_ = nullptr;
    rec_bufs_.clear();
  }

  //#### JO added (2026-11-05): CPU work overlapped with a replayed call (VTASetSegmentHook): each run recorded after
  //#### SetSegmentTag(t) keeps t; the replay calls hook(ctx, tag of run 0) before run 0 and, while run s is running,
  //#### hook(ctx, tag of run s + 1) (vtalib conv: tag = input rows the run reads, the hook writes them; VTABundle.cpp
  //#### InputStream). The hook is the caller's until SetSegmentHook(nullptr).
  void SetSegmentTag(int tag) { seg_tag_ = tag; }
  //#### JO added (2026-12-15, EVTA_INPUT_PRE): hook(ctx) once at the next WaitPending that waits for chained runs
  bool SetPreWaitHook(void (*hook)(void *), void *ctx) {
    if (!ChainOn()) return false;
    pre_wait_hook_ = hook;
    pre_wait_ctx_ = ctx;
    return true;
  }
  void SetSegmentHook(void (*hook)(void *, int), void *ctx) {
    seg_hook_ = hook;
    seg_hook_ctx_ = ctx;
  }

  // Get record kernel
  UopKernel* record_kernel() const {
    //printf("rk\n");
    CHECK(record_kernel_ != nullptr);
    return record_kernel_;
  }

  // Set debug flag
  void SetDebugFlag(int debug_flag) {
    debug_flag_ = debug_flag;
  }

  void PushGEMMOp(void** uop_handle,
                  int (*finit)(void*,VTACommandHandle),
                  void* signature,
                  int nbytes,
                  bool from_outmem=false) {
    UopKernelMap** uptr = reinterpret_cast<UopKernelMap**>(uop_handle);
    
    if (uptr[0] == nullptr) {
      uptr[0] = new UopKernelMap();
    }
    UopKernel** kptr = uptr[0]->Get(signature, nbytes);
    if (kptr[0] == nullptr) {
      record_kernel_ = new UopKernel(static_cast<char*>(signature), nbytes);
      CHECK_EQ((*finit)(signature,this), 0);
      kptr[0] = static_cast<UopKernel*>(record_kernel_);

      if (debug_flag_ & VTA_DEBUG_DUMP_UOP) {
          printf("dump kernel\n");
        record_kernel_->Dump();
      }
      record_kernel_ = nullptr;
    }
    this->PushGEMMOp(static_cast<UopKernel*>(kptr[0]), from_outmem);
    this->CheckInsnOverFlow();
  }

  void PushXPGEMMOp(void** uop_handle,
                  int (*finit)(void*,VTACommandHandle),
                  void* signature,
                  int nbytes,
                  bool from_outmem=false) {
    UopKernelMap** uptr = reinterpret_cast<UopKernelMap**>(uop_handle);
    
    if (uptr[0] == nullptr) {
      uptr[0] = new UopKernelMap();
    }
    UopKernel** kptr = uptr[0]->Get(signature, nbytes);
    if (kptr[0] == nullptr) {
      record_kernel_ = new UopKernel(static_cast<char*>(signature), nbytes);
      CHECK_EQ((*finit)(signature,this), 0);
      kptr[0] = static_cast<UopKernel*>(record_kernel_);

      if (debug_flag_ & VTA_DEBUG_DUMP_UOP) {
          printf("dump kernel\n");
        record_kernel_->Dump();
      }
      record_kernel_ = nullptr;
    }
    this->PushXPGEMMOp(static_cast<UopKernel*>(kptr[0]), from_outmem);
    this->CheckInsnOverFlow();
  }

  void PushALUUop(void** uop_handle,
                  int (*finit)(void*,VTACommandHandle),
                  void* signature,
                  int nbytes) {
    UopKernelMap** uptr = reinterpret_cast<UopKernelMap**>(uop_handle);
    //printf("UKM:%p\n",uptr[0]);
    if (uptr[0] == nullptr) {
      uptr[0] = new UopKernelMap();
    }
    UopKernel** kptr = uptr[0]->Get(signature, nbytes);
    if (kptr[0] == nullptr) {
      record_kernel_ = new UopKernel(static_cast<char*>(signature), nbytes);
      CHECK_EQ((*finit)(signature,this), 0);
      kptr[0] = static_cast<UopKernel*>(record_kernel_);
      if (debug_flag_ & VTA_DEBUG_DUMP_UOP) {
        record_kernel_->Dump();
      }
      record_kernel_ = nullptr;
    }
    this->PushALUUop(static_cast<UopKernel*>(kptr[0]));
    this->CheckInsnOverFlow();
  }

  static std::shared_ptr<CommandQueue>& ThreadLocal(uint32_t index=0) {
    
/*   
    static std::vector<std::shared_ptr<CommandQueue>> instPtr;

    // init
    if(instPtr.size()==0) {
     // printf("----------- vector <cmdqueue> inited -------------- \n");
      for(int i=0;i<VTA_DEVICE_NUM;i++) {
        auto k = std::make_shared<CommandQueue>(i);
        instPtr.push_back(k);
      }
    }

    if(index >= VTA_DEVICE_NUM) {
      index=0;
    }
    
    return instPtr[index];
    
*/

    static std::shared_ptr<CommandQueue> inst0;
    static std::shared_ptr<CommandQueue> inst1;
    static std::shared_ptr<CommandQueue> inst2;
    static std::shared_ptr<CommandQueue> inst3;


    if (inst0 == nullptr && index==0) {
      inst0 = std::make_shared<CommandQueue>(0);
    }
    if (inst1 == nullptr && index==1) {
      inst1 = std::make_shared<CommandQueue>(1);
    }
    if (inst2 == nullptr && index==2) {
      inst2 = std::make_shared<CommandQueue>(2);
    }
    if (inst3 == nullptr && index==3) {
      inst3 = std::make_shared<CommandQueue>(3);
    }

    if(index==0) return inst0;
    if(index==1) return inst1;
    if(index==2) return inst2;
    if(index==3) return inst3;
    return inst0;
  }

  static void Shutdown(int index=0) {
    if (ThreadLocal(index)) ThreadLocal(index)->WaitPending();   //#### JO added (2026-12-11, EVTA_ASYNC)
    ThreadLocal(index).reset();
  }

  void ResetUopQueue(){
    uop_queue_.UopReset();
  }

 private:
  //#### JO added (2026-11-02): record / replay, see ReplayBegin
  struct ReplaySeg {
    void *insn{nullptr}, *uop{nullptr};
    vta_phy_addr_t insn_phy{0}, uop_phy{0};
    uint32_t count{0}, uop_bytes{0};
    // what the run does (EVTA_REPLAY_LOG=2): GEMM / ALU inner iterations, DRAM bytes of the LOADs (uop, wgt, inp, acc)
    // and of the STOREs (out)
    uint64_t gemm{0}, alu{0}, bytes[5]{};
    int tag{-1};  // SetSegmentTag when it was recorded
    bool chain{false};  //#### JO added (2026-12-11, EVTA_CHAIN): recorded without its FINISH (ChainFormat)
  };
  struct ReplayReloc {
    uint32_t seg, idx, buf, elem_bytes, elem_offset;
    uint32_t field;   //#### JO added (2026-12-11): 0 dram_base, 1 pad_0 (a STORE's residual address, "_sr")
  };
  static void ApplyReloc(void *insns, const ReplayReloc &c, vta_phy_addr_t a) {
    const uint32_t v = (uint32_t)(a / c.elem_bytes) + c.elem_offset;
    if (c.field) InsnAt(insns, c.idx)->pad_0 = v;
    else InsnAt(insns, c.idx)->dram_base = v;
  }
  struct Replay {
    uint32_t tout_n{0};     //#### JO added (2026-12-15, EVTA_RUN_TAIL): the store tokens its last run leaves
    uint64_t tout_info{0};
    uint32_t store_bufs{0};   // bit i: a STORE writes / reads buffer i (the buffers the tail's STOREs may still use)
    std::vector<ReplaySeg> segs;
    std::vector<ReplayReloc> relocs;
    std::vector<vta_phy_addr_t> bufs;  // the buffers' addresses in the copies
    size_t bytes{0};
    uint32_t insns{0}, id{0};
    //#### JO added (2026-11-25): copies of the instructions for other buffer addresses (RunReplay; uops shared)
    std::vector<Replay *> variants;
    bool variant{false};   // a variant: its segs' uop is the owner's
    //#### JO added (2026-12-08, docs/evta_gemm_2clk.md §10.10): WgtClip done for the buffers this copy points at (the walk over the
    //#### relocations reads the instructions in CMA memory: every replay doing it cost Resnet18 +1.4 ms, VGG16 +1.5 ms per image)
    bool wclip_done{false};
    //#### JO added (2026-11-25): its key, and the replay that followed it last time (ReplayBegin's guess)
    std::string key;
    Replay *next{nullptr};
  };
  static int ReplayEnv(const char *name, int def) {
    const char *e = getenv(name);
    return e ? atoi(e) : def;
  }
  static bool ReplayOn() {
    static const bool on = ReplayEnv("EVTA_REPLAY", 1) > 0;
    return on;
  }
  static bool ReplayLog() {
    static const bool on = ReplayEnv("EVTA_REPLAY_LOG", 0) > 0;
    return on;
  }
  static int ReplayLogLevel() {
    static const int level = ReplayEnv("EVTA_REPLAY_LOG", 0);
    return level;
  }
  //#### JO added (2026-11-02): EVTA_REPLAY_DUMP=<dir> writes each recorded segment as text, rec_<id>_<seg>.txt: one line per
  //#### instruction (opcode, dependency flags, the fields) and the uops (dst src wgt)
  static const char *ReplayDumpDir() {
    static const char *d = getenv("EVTA_REPLAY_DUMP");
    return d;
  }
  static void DumpSegment(const char *dir, uint32_t id, size_t seg, const ReplaySeg &g) {
    char name[512];
    snprintf(name, sizeof(name), "%s/rec_%u_%zu.txt", dir, id, seg);
    FILE *fp = fopen(name, "w");
    if (!fp) return;
    static const char *op[] = {"LOAD", "STORE", "GEMM", "FINISH", "ALU", "XPGEMM", "?6", "?7"};
    for (uint32_t i = 0; i < g.count; i++) {
      VTAGenericInsn *p = static_cast<VTAGenericInsn *>(g.insn) + i;
      fprintf(fp, "%u %s %d%d%d%d", i, op[p->opcode & 7], (int)p->pop_prev_dep, (int)p->pop_next_dep, (int)p->push_prev_dep,
              (int)p->push_next_dep);
      if (p->opcode == VTA_OPCODE_LOAD || p->opcode == VTA_OPCODE_STORE) {
        VTAMemInsn *m = reinterpret_cast<VTAMemInsn *>(p);
        fprintf(fp, " mem %d sram %u dram %u y %u x %u stride %u pad %u %u %u %u", (int)m->memory_type, (unsigned)m->sram_base,
                (unsigned)m->dram_base, (unsigned)m->y_size, (unsigned)m->x_size, (unsigned)m->x_stride, (unsigned)m->y_pad_0,
                (unsigned)m->y_pad_1, (unsigned)m->x_pad_0, (unsigned)m->x_pad_1);
        if (m->spool) fprintf(fp, " spool %08x", (unsigned)m->spool);   //#### JO added (2026-12-14, "_sp")
      } else if (p->opcode == VTA_OPCODE_GEMM) {
        VTAGemInsn *x = reinterpret_cast<VTAGemInsn *>(p);
        //#### JO changed (2026-11-04): reset 2 = bias reset
        fprintf(fp, " reset %d uop %u %u iter %u %u dst %u %u src %u %u wgt %u %u", (int)x->reset_reg + (int)x->bias_reset, (unsigned)x->uop_bgn,
                (unsigned)x->uop_end, (unsigned)x->iter_out, (unsigned)x->iter_in, (unsigned)x->dst_factor_out,
                (unsigned)x->dst_factor_in, (unsigned)x->src_factor_out, (unsigned)x->src_factor_in,
                (unsigned)x->wgt_factor_out, (unsigned)x->wgt_factor_in);
        //#### JO added (2026-11-04): requantize
        if (x->rq_en) fprintf(fp, " rq %d %d %d %d", (int)x->rq_round, (int)x->rq_shift, (int)x->rq_lo, (int)x->rq_hi);
      } else if (p->opcode == VTA_OPCODE_ALU) {
        VTAAluInsn *x = reinterpret_cast<VTAAluInsn *>(p);
        fprintf(fp, " reset %d uop %u %u iter %u %u dst %u %u src %u %u alu %d imm %d %d", (int)x->reset_reg,
                (unsigned)x->uop_bgn, (unsigned)x->uop_end, (unsigned)x->iter_out, (unsigned)x->iter_in,
                (unsigned)x->dst_factor_out, (unsigned)x->dst_factor_in, (unsigned)x->src_factor_out,
                (unsigned)x->src_factor_in, VTA_ALU_FULL_OP(*x), (int)x->use_imm, (int)x->imm);   //#### JO changed (2026-11-11): full op
        if (x->rq_en) fprintf(fp, " rq %d %d %d %d", (int)x->rq_round, (int)x->rq_shift, (int)x->rq_lo, (int)x->rq_hi);
        if (x->lut_en) fprintf(fp, " lut");   //#### JO added (2026-11-11)
        if (x->rq_acc) fprintf(fp, " rqacc");   //#### JO added (2026-12-10)
      }
      fputc('\n', fp);
    }
    const VTAUop *u = static_cast<const VTAUop *>(g.uop);
    for (uint32_t i = 0; u && i < g.uop_bytes / sizeof(VTAUop); i++)
      fprintf(fp, "uop %u %u %u %u\n", i, (unsigned)u[i].dst_idx, (unsigned)u[i].src_idx, (unsigned)u[i].wgt_idx);
    fclose(fp);
  }
  //#### JO added (2026-11-02): DRAM traffic experiment (docs/evta_runtime_compare.md 7.11), results are garbage:
  //#### EVTA_MEMEXP bit 0 / 1 / 2 / 3 shrinks the inp / wgt / acc LOADs / the STOREs of the replayed copies to one element
  //#### (pads kept), so a replay times the run without that traffic
  static int MemExpMask() {
    static const int mask = ReplayEnv("EVTA_MEMEXP", 0);
    return mask;
  }
  //#### JO added (2026-12-16, docs/resnet50_optimization.md 5.32): token experiment, results are garbage: EVTA_TIME_NO_LG=1 takes
  //#### the load <-> compute tokens out of the replayed copies (the load module's inp / wgt LOADs and the compute module's
  //#### instructions no longer wait for each other; the store's tokens stay), except the run's last pair (the load's last
  //#### push and the compute's pop behind it), so the run still ends after both. The run time is then the longer of the
  //#### two modules' own work: what is left over in the normal run is the time they wait for each other.
  static void TokenExperiment(Replay &r) {
    static const int on = ReplayEnv("EVTA_TIME_NO_LG", 0);
    if (!on) return;
    //#### bit 1 (EVTA_TIME_NO_LG=2 / 3): every GEMM one step (one uop, loops 1 x 1): the compute module's work taken out
    if (on & 2) for (auto &g : r.segs) {
      for (uint32_t i = 0; i < g.count; i++) {
        VTAGemInsn *x = reinterpret_cast<VTAGemInsn *>(InsnAt(g.insn, i));
        if (x->opcode != VTA_OPCODE_GEMM) continue;
        x->iter_out = 1; x->iter_in = 1; x->uop_end = x->uop_bgn + 1;
      }
      VTAFlushCache(g.insn, g.insn_phy, g.count * sizeof(VTAGenericInsn));
    }
    if (on & 1) for (auto &g : r.segs) {
      int lastPush = -1, lastPop = -1;
      for (uint32_t i = 0; i < g.count; i++) {
        VTAMemInsn *m = InsnAt(g.insn, i);
        const bool ld = m->opcode == VTA_OPCODE_LOAD && (m->memory_type == VTA_MEM_ID_INP || m->memory_type == VTA_MEM_ID_WGT);
        if (ld && m->push_next_dep) lastPush = (int)i;
        if (!ld && m->opcode != VTA_OPCODE_STORE && m->pop_prev_dep) lastPop = (int)i;
      }
      if (lastPush < 0 || lastPop < lastPush) continue;   // no barrier at the end: left as it is
      for (uint32_t i = 0; i < g.count; i++) {
        VTAMemInsn *m = InsnAt(g.insn, i);
        if (m->opcode == VTA_OPCODE_STORE) continue;
        const bool ld = m->opcode == VTA_OPCODE_LOAD && (m->memory_type == VTA_MEM_ID_INP || m->memory_type == VTA_MEM_ID_WGT);
        if (ld) { m->pop_next_dep = 0; m->push_next_dep = (int)i == lastPush; }
        else { m->push_prev_dep = 0; m->pop_prev_dep = (int)i == lastPop; }
      }
      VTAFlushCache(g.insn, g.insn_phy, g.count * sizeof(VTAGenericInsn));
    }
  }
  static void MemExperiment(Replay &r) {
    const int mask = MemExpMask();
    if (!mask) return;
    for (auto &g : r.segs) {
      for (uint32_t i = 0; i < g.count; i++) {
        VTAMemInsn *m = InsnAt(g.insn, i);
        int bit = -1;
        if (m->opcode == VTA_OPCODE_STORE) bit = 3;
        else if (m->opcode == VTA_OPCODE_LOAD && m->memory_type == VTA_MEM_ID_INP) bit = 0;
        else if (m->opcode == VTA_OPCODE_LOAD && m->memory_type == VTA_MEM_ID_WGT) bit = 1;
        else if (m->opcode == VTA_OPCODE_LOAD && m->memory_type == VTA_MEM_ID_ACC) bit = 2;
        //#### JO changed (2026-12-14, "_sp"): a pooling STORE (spool) is left as it is: shrinking x / y without its tile left the
        //#### pool reader's entries in its FIFO, the run hung and left the PS HP port in a state only a reboot cleared
        if (bit == 3 && (m->spool >> 31 & 1)) continue;
        if (bit >= 0 && (mask >> bit & 1) && m->x_size) {
          m->x_size = 1;
          m->y_size = 1;
        }
      }
      VTAFlushCache(g.insn, g.insn_phy, g.count * sizeof(VTAGenericInsn));
    }
  }
  static void CountSegment(ReplaySeg &g) {
    for (uint32_t i = 0; i < g.count; i++) {
      VTAGenericInsn *p = static_cast<VTAGenericInsn *>(g.insn) + i;
      if (p->opcode == VTA_OPCODE_GEMM) {
        VTAGemInsn *x = reinterpret_cast<VTAGemInsn *>(p);
        g.gemm += (uint64_t)x->iter_out * x->iter_in * (x->uop_end - x->uop_bgn);
      } else if (p->opcode == VTA_OPCODE_ALU) {
        VTAAluInsn *x = reinterpret_cast<VTAAluInsn *>(p);
        g.alu += (uint64_t)x->iter_out * x->iter_in * (x->uop_end - x->uop_bgn);
      } else if (p->opcode == VTA_OPCODE_LOAD || p->opcode == VTA_OPCODE_STORE) {
        VTAMemInsn *m = reinterpret_cast<VTAMemInsn *>(p);
        static const uint32_t eb[4] = {VTA_UOP_ELEM_BYTES, VTA_WGT_ELEM_BYTES, VTA_INP_ELEM_BYTES, VTA_ACC_ELEM_BYTES};
        uint64_t n = (uint64_t)m->x_size * m->y_size;
        if (p->opcode == VTA_OPCODE_STORE) g.bytes[4] += n * VTA_OUT_ELEM_BYTES;
        else g.bytes[m->memory_type] += n * eb[m->memory_type];
      }
    }
  }
  static size_t ReplayLimit() {
    static const size_t mb = ReplayEnv("EVTA_REPLAY_MB", 16);
    return mb << 20;
  }
  static void FreeReplay(Replay *r) {
    if (!r) return;
    for (Replay *v : r->variants) FreeReplay(v);
    for (auto &g : r->segs) {
      if (g.insn) VTAMemFree(g.insn);
      if (g.uop && !r->variant) VTAMemFree(g.uop);
    }
    delete r;
  }
  //#### JO added (2026-11-25, docs/mobilenetv2_multi4_sw.md 6): several calls of one shape (one replay) with different
  //#### buffers had their instructions' addresses rewritten and flushed at every call (5-10 us, more with 4 EVTAs at
  //#### once). EVTA_REPLAY_VARIANTS (default 8, 0 = as before) copies of the instructions per replay, one per buffer
  //#### address set, made at the first call with that set; past the limit the owner is rewritten as before.
  static int ReplayVariants() {
    static const int n = ReplayEnv("EVTA_REPLAY_VARIANTS", 8);
    return n;
  }
  // a copy of r's instructions for the addresses a (nullptr: no memory / over the limit)
  Replay *MakeVariant(Replay &r, const std::vector<vta_phy_addr_t> &a) {
    if ((int)r.variants.size() >= ReplayVariants() || replay_bytes_ >= ReplayLimit()) return nullptr;
    Replay *v = new Replay;
    v->variant = true;
    v->id = r.id;
    v->insns = r.insns;
    v->bufs = a;
    for (const ReplaySeg &g : r.segs) {
      ReplaySeg c = g;
      const size_t ib = g.count * sizeof(VTAGenericInsn);
      c.insn = VTAMemAlloc(ib, 1);
      if (!c.insn) {
        FreeReplay(v);
        return nullptr;
      }
      c.insn_phy = VTAMemGetPhyAddr(c.insn);
      memcpy(c.insn, g.insn, ib);
      v->segs.push_back(c);
      v->bytes += ib;
    }
    for (auto &c : r.relocs)
      ApplyReloc(v->segs[c.seg].insn, c, a[c.buf]);   //#### JO: ApplyReloc (2026-12-11)
    for (auto &g : v->segs) VTAFlushCache(g.insn, g.insn_phy, g.count * sizeof(VTAGenericInsn));
    replay_bytes_ += v->bytes;
    r.variants.push_back(v);
    return v;
  }
  static VTAMemInsn *InsnAt(void *insns, uint32_t i) {
    return reinterpret_cast<VTAMemInsn *>(static_cast<VTAGenericInsn *>(insns) + i);
  }
  void DropRecording() {
    FreeReplay(rec_);
    rec_ = nullptr;
    rec_bufs_.clear();
    rec_ok_ = true;
  }
  // LOAD / STORE just made (the last instruction) addresses buffer b: note which argument and the offset
  void RecordReloc(DataBuffer *b, uint32_t dram_base, uint32_t elem_bytes, uint32_t field = 0) {   //#### JO: field (2026-12-11)
    for (size_t i = 0; i < rec_bufs_.size(); i++)
      if (rec_bufs_[i] == b) {
        rec_->relocs.push_back({(uint32_t)rec_->segs.size(), insn_queue_.count() - 1, (uint32_t)i, elem_bytes,
                                dram_base - (uint32_t)(b->phy_addr() / elem_bytes), field});
        return;
      }
    // another buffer (identity weights, fc staging): kept for the program's life, its address stays
  }
  // a run of the recorded call, its queues built and flushed: copy them
  void RecordSegment() {
    ReplaySeg g;
    g.count = insn_queue_.count();
    size_t ib = g.count * sizeof(VTAGenericInsn);
    g.insn = VTAMemAlloc(ib, 1);
    g.uop_bytes = uop_queue_.flushed_bytes();
    if (g.uop_bytes) g.uop = VTAMemAlloc(g.uop_bytes, 1);
    if (!g.insn || (g.uop_bytes && !g.uop)) {
      if (g.insn) VTAMemFree(g.insn);
      rec_ok_ = false;
      return;
    }
    g.insn_phy = VTAMemGetPhyAddr(g.insn);
    memcpy(g.insn, insn_queue_.data(), ib);
    if (g.uop_bytes) {
      g.uop_phy = VTAMemGetPhyAddr(g.uop);
      memcpy(g.uop, uop_queue_.fpga_data(), g.uop_bytes);
      VTAFlushCache(g.uop, g.uop_phy, g.uop_bytes);
    }
    // the uop LOADs read the uop queue's buffer: point them at the copy
    const uint32_t eb = VTA_UOP_ELEM_BYTES, q = uop_queue_.dram_phy_addr() / eb;
    for (uint32_t i = 0; i < g.count; i++) {
      VTAMemInsn *m = InsnAt(g.insn, i);
      if (m->opcode == VTA_OPCODE_LOAD && m->memory_type == VTA_MEM_ID_UOP && m->x_size) {
        if (!g.uop || m->dram_base < q || (m->dram_base - q) * eb >= g.uop_bytes) rec_ok_ = false;
        m->dram_base = m->dram_base - q + g.uop_phy / eb;
      }
    }
    if (ChainOn()) ChainFormat(g, sync_keep_);   //#### JO added (2026-12-11, EVTA_CHAIN)   //#### JO: sync_keep_ (2026-12-15)
    VTAFlushCache(g.insn, g.insn_phy, ib);
    CountSegment(g);
    g.tag = seg_tag_;
    rec_->segs.push_back(g);
    rec_->bytes += ib + g.uop_bytes;
    rec_->insns += g.count;
  }
  void RunReplay(Replay &owner, void *const *bufs, int nbufs, double tb = 0) {
    CHECK_EQ((size_t)nbufs, owner.bufs.size());
    const bool ct = CallTimeOn();
    //#### JO changed (2026-11-25): the owner or a variant with these addresses (MakeVariant); else rewrite the owner
    vta_phy_addr_t a[16];
    CHECK_LE(nbufs, 16);
    for (int i = 0; i < nbufs; i++) a[i] = bufs[i] ? DataBuffer::FromHandle(bufs[i])->phy_addr() : 0;
    auto same = [&](const Replay &x) {
      for (int i = 0; i < nbufs; i++)
        if (x.bufs[i] != a[i]) return false;
      return true;
    };
    Replay *pick = same(owner) ? &owner : nullptr;
    for (size_t k = 0; !pick && k < owner.variants.size(); k++)
      if (same(*owner.variants[k])) pick = owner.variants[k];
    bool made = false, rewrote = false;
    if (!pick) WaitPending();   //#### JO added (2026-12-11, EVTA_ASYNC): the instructions may be rewritten below
    if (!pick && ReplayVariants() > 0 && !owner.relocs.empty())
      made = (pick = MakeVariant(owner, std::vector<vta_phy_addr_t>(a, a + nbufs))) != nullptr;
    if (!pick) {
      rewrote = !owner.relocs.empty();
      pick = &owner;
      if (rewrote) owner.wclip_done = false;   //#### JO added (2026-12-08): other buffers now
      for (int i = 0; i < nbufs; i++) owner.bufs[i] = a[i];
      if (!owner.relocs.empty())
      for (auto &c : owner.relocs)
        ApplyReloc(owner.segs[c.seg].insn, c, owner.bufs[c.buf]);   //#### JO: ApplyReloc (2026-12-11)
      if (!owner.relocs.empty())
        for (auto &g : owner.segs) VTAFlushCache(g.insn, g.insn_phy, g.count * sizeof(VTAGenericInsn));
    }
    //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.10, WgtClip): a replay with other buffers LOADs weights the runtime has
    //#### not seen (MobileNetV2Tf conv 29 replays conv 23's record: a -128 in its weights broke the packed GEMM's high lane):
    //#### clip each relocated wgt LOAD region once (by its DRAM address; weights written at run time are clipped where made)
    //#### JO changed (2026-12-08): once per copy and buffer set (wclip_done), not on every replay
    if (WgtClip() && !pick->wclip_done) {
      WaitPending();   //#### JO added (2026-12-11, EVTA_ASYNC): the CPU rewrites weights
      pick->wclip_done = true;
      for (auto &c : owner.relocs) {
        VTAMemInsn *m = reinterpret_cast<VTAMemInsn *>(InsnAt(owner.segs[c.seg].insn, c.idx));
        if (m->opcode != VTA_OPCODE_LOAD || m->memory_type != VTA_MEM_ID_WGT || !bufs[c.buf]) continue;
        DataBuffer *b = DataBuffer::FromHandle(bufs[c.buf]);
        const uint64_t key = (uint64_t)(b->phy_addr() / c.elem_bytes) + c.elem_offset;
        if (!ClippedWgt().insert(key).second) continue;
        ClipWgt(b, c.elem_offset, m->x_size, m->y_size, m->x_stride);
      }
    }
    Replay &r = *pick;
    CallTimeAcc *acc = nullptr;
    double tc = 0;
    if (ct) {
      CallTimes &c = CallTimesTL();
      acc = &c.by_id[r.id];
      tc = CallTimeNow();
      const double t0 = c.last_end, tm = c.mark > t0 ? c.mark : 0;
      if (t0 > 0 && tb - t0 < 3000) {
        acc->bundle += (tm ? tm : tb) - t0;
        acc->pre += tm ? tb - tm : 0;
      }
      acc->find += tc - tb;
      acc->calls++;
      acc->runs += r.segs.size();
      acc->rewrites += rewrote;
      acc->variants += made;
    }
    //#### JO added (2026-12-11, EVTA_ASYNC=1): the last run of a call without an input stream returns once started; the next run,
    //#### a Synchronize, a rewrite of instructions / weights, VTABufferInvalidate / Copy to the host, and a VTABufferAlloc / Free
    //#### that hands out / frees one of its buffers wait for it first (api.cc): the CPU work of the next call overlaps it
    const bool async = AsyncOn() && !seg_hook_;
    //#### JO added (2026-12-11, EVTA_CHAIN): a chained run (ChainFormat) is handed to fetch while the runs before it still run
    //#### (VTADeviceChainStart); nothing waits for it until WaitPending (a FINISH after the chain). The input stream's hook packs
    //#### the next run's rows before that run is started, as before
    const bool chainOn = ChainOn();
    bool bufsNoted = false;
    for (size_t s = 0; s < r.segs.size(); s++) {
      ReplaySeg &g = r.segs[s];
      if (chainOn && g.chain) {
        if (pending_ && !pend_chain_) WaitPending();   // a run with its FINISH in flight
        if (seg_hook_ && s == 0) seg_hook_(seg_hook_ctx_, g.tag);
        XclipEmu(g.insn, g.count);
        if (VTADeviceChainStart(device_, g.insn_phy, g.count)) HangExit(g);
        if (seg_hook_ && s + 1 < r.segs.size()) seg_hook_(seg_hook_ctx_, r.segs[s + 1].tag);
        pending_ = true;
        pend_chain_ = true;
        pend_seg_ = &g;
        if (!bufsNoted) pend_bufs_.insert(pend_bufs_.end(), a, a + nbufs);
        bufsNoted = true;
        auto &pq = PendingQueues();
        if (std::find(pq.begin(), pq.end(), this) == pq.end()) pq.push_back(this);
        continue;
      }
      WaitPending();   //#### JO added (2026-12-11)
      PreRunWait();
      struct timespec t0, t1;
      if (ReplayLogLevel() >= 2) clock_gettime(CLOCK_MONOTONIC, &t0);
      double ta = ct ? CallTimeNow() : 0;
      if (seg_hook_ && s == 0) seg_hook_(seg_hook_ctx_, g.tag);
      double th = ct ? CallTimeNow() : 0;
      XclipEmu(g.insn, g.count);   //#### JO added (2026-12-01)
      VTADeviceRunStart(device_, g.insn_phy, g.count);
      double ts = ct ? CallTimeNow() : 0;
      if (seg_hook_ && s + 1 < r.segs.size()) seg_hook_(seg_hook_ctx_, r.segs[s + 1].tag);
      double tw = ct ? CallTimeNow() : 0;
      if (async && s + 1 == r.segs.size()) {   //#### JO added (2026-12-11, EVTA_ASYNC)
        pending_ = true;
        pend_chain_ = false;
        pend_seg_ = &g;
        pend_bufs_.assign(a, a + nbufs);
        auto &pq = PendingQueues();
        if (std::find(pq.begin(), pq.end(), this) == pq.end()) pq.push_back(this);
        break;
      }
      int timeout = VTADeviceRunWait(device_, 1u << 31);
      if (ct) {
        const double te = CallTimeNow();
        acc->hook += (th - ta) + (tw - ts);
        acc->start += ts - th;
        acc->wait += te - tw;
      }
      if (ReplayLogLevel() >= 2) {
        clock_gettime(CLOCK_MONOTONIC, &t1);
        fprintf(stderr, "EVTA_RUN %d %u %zu %u %.1f %llu %llu %llu %llu %llu %llu %llu\n", evta_index_, r.id, s, g.count,
                (t1.tv_sec - t0.tv_sec) * 1e6 + (t1.tv_nsec - t0.tv_nsec) * 1e-3, (unsigned long long)g.gemm,
                (unsigned long long)g.alu, (unsigned long long)g.bytes[0], (unsigned long long)g.bytes[1],
                (unsigned long long)g.bytes[2], (unsigned long long)g.bytes[3], (unsigned long long)g.bytes[4]);
      }
      if (timeout) {
        char name[128];
        snprintf(name, sizeof(name), "/tmp/evta_hang_%d_%08x.insn", (int)getpid(), (unsigned)g.insn_phy);
        FILE *fp = fopen(name, "wb");
        if (fp) {
          fwrite(g.insn, sizeof(VTAGenericInsn), g.count, fp);
          fclose(fp);
          fprintf(stderr, "instructions of the replayed run saved in %s (%u x %zu bytes)\n", name, g.count,
                  sizeof(VTAGenericInsn));
        }
        fflush(stdout);
        fflush(stderr);
        _exit(5);
      }
    }
    //#### JO added (2026-12-15, EVTA_RUN_TAIL): the store tokens the recording's last run left, and the buffers it used
    tail_n_ = owner.tout_n;
    tail_info_ = owner.tout_info;
    tail_bufs_.clear();
    if (tail_n_) {
      for (int i = 0; i < nbufs; i++)
        if (owner.store_bufs >> i & 1) tail_bufs_.push_back(a[i]);
      auto &pq = PendingQueues();
      if (std::find(pq.begin(), pq.end(), this) == pq.end()) pq.push_back(this);
    }
    // the uop SRAM now holds the copies' uops
    uop_queue_.UopReset();
    if (ct) CallTimesTL().last_end = CallTimeNow();
  }
  //#### JO added (2026-12-11, EVTA_ASYNC): a started run not yet waited for (RunReplay), its buffers' DRAM addresses
  //#### JO added (2026-12-15, EVTA_RUN_TAIL): the store tokens the last run left (tail_n_, the bundle's note of them tail_info_,
  //#### the buffers of that run or empty = unknown), those set aside in the run being built, the drain run's instructions
  uint32_t tail_n_{0}, tail_set_n_{0}, drain_cap_{0};
  uint64_t tail_info_{0}, tail_set_info_{0};
  bool tail_set_{false}, sync_keep_{false};
  std::vector<vta_phy_addr_t> tail_bufs_;
  void *drain_insn_{nullptr};
  vta_phy_addr_t drain_phy_{0};
  bool pending_{false};
  bool pend_chain_{false};   //#### JO added (2026-12-11, EVTA_CHAIN): the pending runs are chained (no FINISH)
  const ReplaySeg *pend_seg_{nullptr};
  std::vector<vta_phy_addr_t> pend_bufs_;
  //#### JO added (2026-12-11, EVTA_CHAIN, docs/resnet50_optimization.md §5.12): EVTA_CHAIN=1 records the runs of a replayed
  //#### call without their FINISH and hands each to fetch as soon as fetch has read the run before (VTADeviceChainStart): the
  //#### run boundary (done poll, register writes, instruction fetch, the next run's first LOADs) overlaps the previous run's
  //#### end. Default as EVTA_ASYNC: on with a single-EVTA bitstream (gsi: Resnet50Tv 15.15 -> 15.04, MobileNetV2Tf 5.96 -> 5.84 ms,
  //#### dumps of the 7 models and 300-image output hashes identical); EVTA_CHAIN=0|1 overrides; off with EVTA_REPLAY_LOG=2 /
  //#### EVTA_CALL_TIME (they time each run)
  static bool ChainOn() {
    static const bool on = [] {
      const char *e = getenv("EVTA_CHAIN");
      if (e && *e) return atoi(e) > 0;
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      const bool ok = f && fgets(name, sizeof(name), f) && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
      return ok && !strstr(name, "evta_") && !strstr(name, "multi");
    }();
    return on && ReplayLogLevel() < 2 && !CallTimeOn();
  }
  //#### Why a run without its FINISH can follow another one directly: compute runs its instructions in order, and a recorded
  //#### run ends with the compute NOP that pops its last STORE's and its last LOAD's tokens (Synchronize). So the next run's
  //#### compute instructions come after this run's last STORE has written DRAM (the RTL store answers the token after the write
  //#### responses) and after its GEMMs (a non-GEMM drains gemm_sa). Its LOADs (load module, which may run ahead) must not
  //#### overwrite inp / wgt while this run's GEMMs read them: the run's first LOAD has to wait for a token of the run's own
  //#### compute. Most runs have that already (the bias reset GEMM pushes the first LOAD's token); else the first compute
  //#### instruction pushes one and the first LOAD pops it (both within the run: the tokens stay balanced). A run that does
  //#### not fit (no ending NOP with the STORE pop, a first compute instruction that waits for a token or pushes one already)
  //#### keeps its FINISH and runs as before.
  //#### JO changed (2026-12-15, EVTA_RUN_TAIL): + tail: the run leaves its last STOREs' tokens (no store pop in the ending NOP)
  //static void ChainFormat(ReplaySeg &g) {
  static void ChainFormat(ReplaySeg &g, bool tail = false) {
    VTAGenericInsn *p = static_cast<VTAGenericInsn *>(g.insn);
    if (g.count < 2 || p[g.count - 1].opcode != VTA_OPCODE_FINISH) return;
    auto stage = [](const VTAGenericInsn &x) {   // 0 load, 1 compute, 2 store
      if (x.opcode == VTA_OPCODE_STORE) return 2;
      if (x.opcode == VTA_OPCODE_LOAD) {
        const VTAMemInsn &m = reinterpret_cast<const VTAMemInsn &>(x);
        if (m.memory_type == VTA_MEM_ID_INP || m.memory_type == VTA_MEM_ID_WGT) return 0;
      }
      return 1;
    };
    int fl = -1, fc = -1;
    bool st = false;
    for (uint32_t i = 0; i + 1 < g.count; i++) {
      const int k = stage(p[i]);
      if (k == 0 && fl < 0) fl = (int)i;
      if (k == 1 && fc < 0) fc = (int)i;
      if (k == 2) st = true;
    }
    const VTAGenericInsn &e = p[g.count - 2];
    //if (stage(e) != 1 || (st && !e.pop_next_dep)) return;
    //if (stage(e) != 1 || (st && !e.pop_next_dep && !StoreTailNoWait())) return;   //#### JO changed (2026-12-14, timing switch)
    if (stage(e) != 1 || (st && !e.pop_next_dep && !StoreTailNoWait() && !tail)) return;
    if (fl >= 0 && !p[fl].pop_next_dep) {
      if (fc < 0 || p[fc].push_prev_dep || p[fc].pop_prev_dep || p[fc].pop_next_dep) return;
      p[fc].push_prev_dep = 1;
      p[fl].pop_next_dep = 1;
    }
    g.count--;
    g.chain = true;
  }
  //#### default: on with a single-EVTA bitstream (/tmp/evta_bitstream without "<n>evta" / "multi"): Resnet50Tv 16.07 -> 15.95,
  //#### MobileNetV2Tf 6.19 -> 6.06 ms; off with several EVTAs (multi4 a525 Resnet50Tv 89.3 -> 87.8 fps: the next call's CPU work
  //#### during the four copies' runs). EVTA_ASYNC=0|1 overrides
  static bool AsyncOn() {
    static const bool on = [] {
      const char *e = getenv("EVTA_ASYNC");
      if (e && *e) return atoi(e) > 0;
      char name[256] = {0};
      FILE *f = fopen("/tmp/evta_bitstream", "r");
      const bool ok = f && fgets(name, sizeof(name), f) && strncmp(name, "FAILED", 6);
      if (f) fclose(f);
      return ok && !strstr(name, "evta_") && !strstr(name, "multi");
    }();
    return on && ReplayLogLevel() < 2 && !CallTimeOn();
  }
  static std::vector<CommandQueue *> &PendingQueues() {
    static thread_local std::vector<CommandQueue *> q;
    return q;
  }
 public:
  void WaitPending() {
    if (!pending_) return;
    //#### JO added (2026-12-15, EVTA_INPUT_PRE): CPU work once, before the wait for chained runs (the next image's first conv0 rows
    //#### packed while this image's last runs run; VTABundle.cpp inputPreHook)
    if (pend_chain_ && pre_wait_hook_) {
      void (*h)(void *) = pre_wait_hook_;
      pre_wait_hook_ = nullptr;
      h(pre_wait_ctx_);
      if (!pending_) return;   // the hook's own buffer calls waited
    }
    pending_ = false;
    //#### JO changed (2026-12-11, EVTA_CHAIN): after chained runs a FINISH and the wait for it
    const bool ch = pend_chain_;
    pend_chain_ = false;
    pend_bufs_.clear();
    if (ch ? VTADeviceChainFence(device_, 1u << 31) : VTADeviceRunWait(device_, 1u << 31)) HangExit(*pend_seg_);
  }
  //#### JO changed (2026-12-11): the hang exit of WaitPending as a function (also for EVTA_CHAIN)
  void HangExit(const ReplaySeg &g) {
    {
      char name[128];
      snprintf(name, sizeof(name), "/tmp/evta_hang_%d_%08x.insn", (int)getpid(), (unsigned)g.insn_phy);
      FILE *fp = fopen(name, "wb");
      if (fp) {
        fwrite(g.insn, sizeof(VTAGenericInsn), g.count, fp);
        fclose(fp);
        fprintf(stderr, "instructions of the replayed run saved in %s (%u x %zu bytes)\n", name, g.count, sizeof(VTAGenericInsn));
      }
      fflush(stdout);
      fflush(stderr);
      _exit(5);
    }
  }
  //#### this thread's queues: wait for every started run (lo == 0) or for those that use an address in [lo, lo + n)
  static void WaitPendingFor(vta_phy_addr_t lo, size_t n) {
    for (CommandQueue *q : PendingQueues()) {
      if (!q->pending_) continue;
      bool hit = lo == 0;
      for (size_t i = 0; !hit && i < q->pend_bufs_.size(); i++)
        hit = q->pend_bufs_[i] >= lo && q->pend_bufs_[i] < lo + n;
      if (hit) q->WaitPending();
    }
    //#### JO added (2026-12-15, EVTA_RUN_TAIL): the STOREs a run left behind write its buffers (unknown: any)
    for (CommandQueue *q : PendingQueues()) {
      if (!q->tail_n_) continue;
      bool hit = lo == 0 || q->tail_bufs_.empty();
      for (size_t i = 0; !hit && i < q->tail_bufs_.size(); i++)
        hit = q->tail_bufs_[i] >= lo && q->tail_bufs_[i] < lo + n;
      if (hit) q->DrainTail();
    }
  }
 private:
  std::unordered_map<std::string, Replay *> replays_;
  Replay *last_replay_{nullptr};   //#### JO added (2026-11-25): the last replay run (ReplayBegin's guess)
  int seg_tag_{-1};
  void (*seg_hook_)(void *, int){nullptr};
  void *seg_hook_ctx_{nullptr};
  void (*pre_wait_hook_)(void *){nullptr};
  void *pre_wait_ctx_{nullptr};
  Replay *rec_{nullptr};
  bool rec_ok_{true};
  std::string rec_key_;
  std::vector<DataBuffer *> rec_bufs_;
  size_t replay_bytes_{0};

  //#### JO added (2026-12-01, docs/evta_dma.md §8): EVTA_UOP_MERGE (default 1). The compute module runs every uop LOAD
  //#### before the instruction after it (an HLS memcpy: DDR latency each time; DeiT about 33 per run, 2.5 ms per image).
  //#### A uop LOAD whose uops follow those of the run's previous uop LOAD in SRAM and in DRAM is merged into it: its uops
  //#### come in earlier, into SRAM entries no instruction before it uses (the uop SRAM fills upward; a wrap to 0 breaks the
  //#### contiguity). The token pops it would have carried go to the GEMM / ALU instruction that follows.
  int last_uop_ld_{-1};
  void EmitUopLoad() {
    static const bool merge = !getenv("EVTA_UOP_MERGE") || atoi(getenv("EVTA_UOP_MERGE")) != 0;
    VTAMemInsn t{};
    uop_queue_.FlushUopLoad(&t);
    if (merge && last_uop_ld_ >= 0 && (uint32_t)last_uop_ld_ < insn_queue_.count()) {
      VTAMemInsn *p = reinterpret_cast<VTAMemInsn *>(insn_queue_.data() + last_uop_ld_);
      if (p->opcode == VTA_OPCODE_LOAD && p->memory_type == VTA_MEM_ID_UOP && p->x_size && p->y_size == 1 &&
          (uint32_t)p->sram_base + p->x_size == (uint32_t)t.sram_base &&
          (uint32_t)p->dram_base + p->x_size == (uint32_t)t.dram_base && (uint32_t)p->x_size + t.x_size < 65536) {
        p->x_size += t.x_size;
        p->x_stride = p->x_size;
        return;
      }
    }
    VTAMemInsn *insn = insn_queue_.CreateMemInsn(VTA_MEM_ID_UOP);
    insn->opcode = VTA_OPCODE_LOAD;
    insn->memory_type = t.memory_type;
    insn->sram_base = t.sram_base;
    insn->dram_base = t.dram_base;
    insn->y_size = t.y_size;
    insn->x_size = t.x_size;
    insn->x_stride = t.x_stride;
    insn->y_pad_0 = insn->y_pad_1 = insn->x_pad_0 = insn->x_pad_1 = 0;
    last_uop_ld_ = (int)insn_queue_.count() - 1;
  }
  // Push GEMM uop to the command buffer
  void PushGEMMOp(UopKernel* kernel, bool from_outmem=false) {
    uop_queue_.Push(kernel,
                    [this]() { this->AutoSync(); });
    if (uop_queue_.pending()) EmitUopLoad();   //#### JO changed (2026-12-01): merged with the previous uop LOAD when contiguous
    VTAGemInsn* insn = insn_queue_.CreateGemInsn();
    insn->opcode = VTA_OPCODE_GEMM;
    //#### JO changed (2026-11-04, bias reset): VTAUopPush reset_out 2 = reset to acc[src] (bias_reset, bitstreams with
    //#### "bias" in the name; VTABiasReset() in pynq_driver.cc)
    //insn->reset_reg = kernel->reset_out_;
    insn->reset_reg = kernel->reset_out_ == 2 ? 1 : kernel->reset_out_;
    insn->bias_reset = kernel->reset_out_ == 2;
    insn->dw_win = kernel->dw_;   //#### JO added (2026-11-24, docs/evta_dw_unit.md)
    insn->out_page = out_page_;   //#### JO added (2026-12-12, "_opg")
    insn->bias_add = bias_add_; insn->bias_base = bias_base_;   //#### JO added (2026-12-12, "_bf")
    ApplyRequant(insn);   //#### JO added (2026-11-04)
    insn->uop_bgn = kernel->sram_begin_;
    insn->uop_end = kernel->sram_end_;
    insn->gemm_from_output = from_outmem;
    const std::vector<UopKernel::LoopEntry> &loop = kernel->loop();
    if (loop.size() > 0) {
      insn->iter_out = loop[0].extent;
      insn->wgt_factor_out = loop[0].wgt_factor;
      insn->src_factor_out = loop[0].src_factor;
      insn->dst_factor_out = loop[0].dst_factor;
    } else {
      insn->iter_out = 1;
      insn->wgt_factor_out = 0;
      insn->src_factor_out = 0;
      insn->dst_factor_out = 0;
    }
    if (loop.size() > 1) {
      insn->iter_in = loop[1].extent;
      insn->wgt_factor_in = loop[1].wgt_factor;
      insn->src_factor_in = loop[1].src_factor;
      insn->dst_factor_in = loop[1].dst_factor;
    } else {
      insn->iter_in = 1;
      insn->wgt_factor_in = 0;
      insn->src_factor_in = 0;
      insn->dst_factor_in = 0;
    }
  }
  // Push XP GEMM uop to the command buffer
  void PushXPGEMMOp(UopKernel* kernel, bool from_outmem=false) {
    uop_queue_.Push(kernel,
                    [this]() { this->AutoSync(); });
    if (uop_queue_.pending()) EmitUopLoad();   //#### JO changed (2026-12-01): merged with the previous uop LOAD when contiguous
    VTAGemInsn* insn = insn_queue_.CreateGemInsn();
    insn->opcode = VTA_OPCODE_XP_GEMM;
    insn->reset_reg = kernel->reset_out_;
    insn->uop_bgn = kernel->sram_begin_;
    insn->uop_end = kernel->sram_end_;
    insn->gemm_from_output = from_outmem;
    const std::vector<UopKernel::LoopEntry> &loop = kernel->loop();
    if (loop.size() > 0) {
      insn->iter_out = loop[0].extent;
      insn->wgt_factor_out = loop[0].wgt_factor;
      insn->src_factor_out = loop[0].src_factor;
      insn->dst_factor_out = loop[0].dst_factor;
    } else {
      insn->iter_out = 1;
      insn->wgt_factor_out = 0;
      insn->src_factor_out = 0;
      insn->dst_factor_out = 0;
    }
    if (loop.size() > 1) {
      insn->iter_in = loop[1].extent;
      insn->wgt_factor_in = loop[1].wgt_factor;
      insn->src_factor_in = loop[1].src_factor;
      insn->dst_factor_in = loop[1].dst_factor;
    } else {
      insn->iter_in = 1;
      insn->wgt_factor_in = 0;
      insn->src_factor_in = 0;
      insn->dst_factor_in = 0;
    }
  }
  // Push ALU uop to the command buffer
  void PushALUUop(UopKernel* kernel) {
    uop_queue_.Push(kernel,
                    [this]() { this->AutoSync(); });
    if (uop_queue_.pending()) EmitUopLoad();   //#### JO changed (2026-12-01): merged with the previous uop LOAD when contiguous
    VTAAluInsn* insn = insn_queue_.CreateAluInsn();
    insn->opcode = VTA_OPCODE_ALU;
    insn->reset_reg = kernel->reset_out_;
    insn->uop_bgn = kernel->sram_begin_;
    insn->uop_end = kernel->sram_end_;
    insn->alu_opcode = kernel->opcode_;
    //#### JO added (2026-11-11, ALU extension): operations 4-11 (VTA_ALUX_*) as alu_op_ext << 2 | alu_opcode, and lut_en
    insn->alu_op_ext = kernel->opcode_ >> VTA_ALU_OPCODE_BIT_WIDTH;
    insn->alu_op_ext2 = (kernel->opcode_ >> 4) & 1;   //#### JO (2026-11-15): operations 16-31
    insn->lut_en = alu_lut_;
    //#### JO added (2026-12-12): the ALU writes out on page 0 only: no ALU instruction while out page 1 is set
    if (out_page_) { fprintf(stderr, "vtalib: ALU instruction with out page 1 (VTASetOutPage)\n"); abort(); }
    insn->use_imm = kernel->use_imm_;
    insn->imm = kernel->imm_val_;
    ApplyRequant(insn);   //#### JO added (2026-11-04)
    insn->rq_acc = rq_.en && rq_acc_;   //#### JO added (2026-12-10)
    const std::vector<UopKernel::LoopEntry> &loop = kernel->loop();
    if (loop.size() == 0) {
      insn->iter_out = 1;
      insn->dst_factor_out = 0;
      insn->src_factor_out = 0;
      insn->iter_in = 1;
      insn->dst_factor_in = 0;
      insn->src_factor_in = 0;
    } else if (loop.size() == 1) {
      insn->iter_out = 1;
      insn->dst_factor_out = 0;
      insn->src_factor_out = 0;
      insn->iter_in = loop[0].extent;
      insn->dst_factor_in = loop[0].dst_factor;
      insn->src_factor_in = loop[0].src_factor;
    } else {
      insn->iter_out = loop[0].extent;
      insn->dst_factor_out = loop[0].dst_factor;
      insn->src_factor_out = loop[0].src_factor;
      insn->iter_in = loop[1].extent;
      insn->dst_factor_in = loop[1].dst_factor;
      insn->src_factor_in = loop[1].src_factor;
    }
  }

  void CheckInsnOverFlow() {
    // At each API call, we can at most commit:
    // one pending store, one pending load, and one uop
    if ((insn_queue_.count() + 4) * sizeof(VTAGenericInsn) >= VTA_MAX_XFER) {
      this->AutoSync();
    }
  }
  // Auto sync when instruction overflow
  void AutoSync() {
    this->Synchronize(1 << 31);
  }

  // Internal debug flag
  int debug_flag_{ 0};//VTA_DEBUG_DUMP_INSN }; // org = 0
  // The kernel we are currently recording
  UopKernel* record_kernel_{nullptr};
  // Micro op queue
  UopQueue<VTA_MAX_XFER, kBufferCoherent, kAlwaysCache> uop_queue_;
  // instruction queue
  InsnQueue<VTA_MAX_XFER, kBufferCoherent, kAlwaysCache> insn_queue_;
  // Device handle
  VTADeviceHandle device_{nullptr};

  //#### JO added (2026-11-01): EVTA_STORE_SENTINEL=1 (hang hunt): before each run, the DRAM its STOREs write is filled with
  //#### 0xA5 through /dev/mem (uncached); on a timeout every STORE reports how many of its 16-byte vectors are no longer all
  //#### 0xA5, i.e. how far the stores got. Skipped for a run whose STORE span overlaps one of its LOADs. Costs time per run.
  static int SentinelOn() {
    static int on = -1;
    if (on < 0) {
      const char *e = getenv("EVTA_STORE_SENTINEL");
      on = e ? atoi(e) : 0;
    }
    return on;
  }
  // DRAM bytes [first, last) of a LOAD / STORE
  void MemSpan(const VTAMemInsn &m, uint64_t *first, uint64_t *last) {
    uint64_t eb = m.opcode == VTA_OPCODE_STORE ? GetElemBytes(VTA_MEM_ID_OUT) : GetElemBytes(m.memory_type);
    *first = (uint64_t)m.dram_base * eb;
    *last = *first + ((uint64_t)(m.y_size ? m.y_size - 1 : 0) * m.x_stride + m.x_size) * eb;
  }
  //#### JO added (2026-12-01, docs/evta_fusion_gemm_design.md §2): EVTA_XCLIP_EMU=1 emulates the pixel-packing GEMM, whose x
  //#### (inp) operand is -127..127: before each run every byte -128 in the DRAM rows of its inp LOADs becomes -127 (through
  //#### /dev/mem, after the flushes; accuracy runs only, slow). The weights are not touched. An inp LOAD that reads what a
  //#### STORE of the same run writes is not covered (counted, EVTA_XCLIP_EMU=2 prints the count per run).
  void XclipEmu(const void *insns, uint32_t n) {
    static const int on = getenv("EVTA_XCLIP_EMU") ? atoi(getenv("EVTA_XCLIP_EMU")) : 0;
    if (!on) return;
    const VTAMemInsn *in = reinterpret_cast<const VTAMemInsn *>(insns);
    uint64_t lo = ~0ull, hi = 0, f, l, slo = ~0ull, shi = 0;
    for (uint32_t i = 0; i < n; i++) {
      if (!in[i].x_size || !in[i].y_size) continue;
      if (in[i].opcode == VTA_OPCODE_LOAD && in[i].memory_type == VTA_MEM_ID_INP) {
        MemSpan(in[i], &f, &l); lo = std::min(lo, f); hi = std::max(hi, l);
      } else if (in[i].opcode == VTA_OPCODE_STORE) {
        MemSpan(in[i], &f, &l); slo = std::min(slo, f); shi = std::max(shi, l);
      }
    }
    if (hi <= lo) return;
    if (xclip_fd_ < 0) xclip_fd_ = open("/dev/mem", O_RDWR | O_SYNC);
    CHECK(xclip_fd_ >= 0) << "EVTA_XCLIP_EMU: /dev/mem";
    uint64_t pg = getpagesize(), base = lo & ~(pg - 1), len = hi - base;
    void *mp = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, xclip_fd_, base);
    CHECK(mp != MAP_FAILED) << "EVTA_XCLIP_EMU: mmap " << len;
    volatile uint64_t *m = static_cast<volatile uint64_t *>(mp);
    std::unordered_set<uint64_t> done;
    uint64_t fixed = 0, after_store = 0, words = 0, nonzero = 0, minv = 0;
    int8_t mn = 127;
    for (uint32_t i = 0; i < n; i++) {
      if (in[i].opcode != VTA_OPCODE_LOAD || in[i].memory_type != VTA_MEM_ID_INP || !in[i].x_size) continue;
      MemSpan(in[i], &f, &l);
      if (shi > slo && f < shi && l > slo) after_store++;
      for (uint32_t y = 0; y < in[i].y_size; y++) {
        uint64_t r = f + (uint64_t)y * in[i].x_stride * VTA_INP_ELEM_BYTES;
        if (!done.insert(r * 65536 + in[i].x_size).second) continue;
        for (uint64_t a = (r - base) / 8, e = a + (uint64_t)in[i].x_size * VTA_INP_ELEM_BYTES / 8; a < e; a++) {
          uint64_t v = m[a], w = v;
          words++;
          if (v) nonzero++;
          for (int b = 0; b < 64; b += 8) {
            int8_t c = (int8_t)((w >> b) & 0xff);
            if (c < mn) mn = c;
            if (c == -127) minv++;
            if (((w >> b) & 0xff) == 0x80) w = (w & ~(0xffull << b)) | (0x81ull << b);
          }
          if (w != v) { m[a] = w; fixed++; }
        }
      }
    }
    munmap(mp, len);
    if (on >= 2) printf("EVTA_XCLIP_EMU: %u insns, %llu words fixed, %llu inp LOADs after a STORE of the run, words %llu nonzero %llu min %d n(-127) %llu\n", n,
                        (unsigned long long)fixed, (unsigned long long)after_store, (unsigned long long)words,
                        (unsigned long long)nonzero, mn, (unsigned long long)minv);
  }
  int xclip_fd_{-1};
  void StoreSentinelFill() {
    if (sent_map_) munmap(const_cast<uint64_t*>(sent_map_), sent_len_);
    sent_map_ = nullptr;
    if (!SentinelOn()) return;
    const VTAMemInsn *in = reinterpret_cast<const VTAMemInsn*>(insn_queue_.data());
    uint32_t n = insn_queue_.count();
    uint64_t lo = ~0ull, hi = 0, f, l;
    for (uint32_t i = 0; i < n; i++)
      if (in[i].opcode == VTA_OPCODE_STORE && in[i].x_size && in[i].y_size) {
        MemSpan(in[i], &f, &l);
        lo = std::min(lo, f);
        hi = std::max(hi, l);
      }
    if (hi <= lo || hi - lo > (64u << 20)) return;
    for (uint32_t i = 0; i < n; i++)
      if (in[i].opcode == VTA_OPCODE_LOAD && in[i].memory_type != VTA_MEM_ID_UOP && in[i].x_size && in[i].y_size) {
        MemSpan(in[i], &f, &l);
        if (f < hi && l > lo) return;
      }
    if (sent_fd_ < 0) sent_fd_ = open("/dev/mem", O_RDWR | O_SYNC);
    if (sent_fd_ < 0) return;
    uint64_t pg = getpagesize(), base = lo & ~(pg - 1);
    sent_len_ = hi - base;
    void *m = mmap(NULL, sent_len_, PROT_READ | PROT_WRITE, MAP_SHARED, sent_fd_, base);
    if (m == MAP_FAILED) return;
    sent_map_ = static_cast<volatile uint64_t*>(m);
    sent_base_ = base;
    //#### EVTA_STORE_SENTINEL=2: map only, no fill (which part of the fill changes the hangs)
    if (SentinelOn() == 2) {
      munmap(const_cast<uint64_t*>(sent_map_), sent_len_);
      sent_map_ = nullptr;
      return;
    }
    for (uint32_t i = 0; i < n; i++)
      if (in[i].opcode == VTA_OPCODE_STORE) {
        MemSpan(in[i], &f, &l);
        for (uint32_t y = 0; y < in[i].y_size; y++)
          for (uint32_t x = 0; x < in[i].x_size; x++) {
            uint64_t a = (f + ((uint64_t)y * in[i].x_stride + x) * VTA_INP_ELEM_BYTES - base) / 8;
            for (uint32_t k = 0; k < VTA_INP_ELEM_BYTES / 8; k++) sent_map_[a + k] = 0xA5A5A5A5A5A5A5A5ull;
          }
      }
    // the mapping stays until the next run (StoreSentinelReport reads it on a timeout)
    __sync_synchronize();
  }
  void StoreSentinelReport() {
    unsigned q = (unsigned)insn_queue_.dram_phy_addr();
    if (!sent_map_) {
      if (SentinelOn()) fprintf(stderr, "store sentinel (insn 0x%08x): not set for this run\n", q);
      return;
    }
    // one block per EVTA (the threads of a multi-EVTA executable print at the same time): the counts, then the STOREs
    // that are not complete (at most 12)
    const VTAMemInsn *in = reinterpret_cast<const VTAMemInsn*>(insn_queue_.data());
    uint32_t n = insn_queue_.count(), k = 0, full = 0, part = 0, none = 0, shown = 0;
    uint64_t f, l;
    char line[256];
    std::string det;
    for (uint32_t i = 0; i < n; i++)
      if (in[i].opcode == VTA_OPCODE_STORE) {
        MemSpan(in[i], &f, &l);
        uint32_t tot = in[i].y_size * in[i].x_size, wr = 0, firstun = tot;
        for (uint32_t y = 0; y < in[i].y_size; y++)
          for (uint32_t x = 0; x < in[i].x_size; x++) {
            uint64_t a = (f + ((uint64_t)y * in[i].x_stride + x) * VTA_INP_ELEM_BYTES - sent_base_) / 8;
            bool s = true;
            for (uint32_t j = 0; j < VTA_INP_ELEM_BYTES / 8; j++) s = s && sent_map_[a + j] == 0xA5A5A5A5A5A5A5A5ull;
            if (!s) wr++;
            else if (firstun == tot) firstun = y * in[i].x_size + x;
          }
        if (wr == tot) full++;
        else {
          wr ? part++ : none++;
          if (shown++ < 12) {
            snprintf(line, sizeof(line), "  STORE %u (insn %u, sram %u, dram 0x%08llx, %ux%u stride %u): %u of %u vectors written,"
                     " first unwritten %u\n", k, i, (unsigned)in[i].sram_base, (unsigned long long)f, (unsigned)in[i].y_size,
                     (unsigned)in[i].x_size, (unsigned)in[i].x_stride, wr, tot, firstun);
            det += line;
          }
        }
        k++;
      }
    fprintf(stderr, "store sentinel (insn 0x%08x): %u STOREs, %u written, %u partly, %u not at all\n%s", q, k, full, part,
            none, det.c_str());
  }
  //#### JO added (2026-11-01): EVTA_PRE_RUN_US=<n>: busy wait n us before each run (hang hunt: start timing only);
  //#### EVTA_PRE_RUN_MASK=<bits> (default all): only on the EVTAs whose bit is set (2026-11-02)
  //#### JO changed (2026-11-02): default 5 us (multi4 runs hung about once per 400 inferences without it,
  //#### docs/evta_runtime_compare.md 7.7); EVTA_PRE_RUN_US=0 turns it off
  //#### JO changed (2026-11-02): default 0 again (the hang was the missing dsb after the cache flush, pynq_driver.cc)
  static int PreRunAt() {
    static int at = -1;
    if (at < 0) {
      const char *e = getenv("EVTA_PRE_RUN_AT");
      at = e ? atoi(e) : 0;
    }
    return at;
  }
  static bool DoubleQueue() {
    static int on = -1;
    if (on < 0) {
      const char *e = getenv("EVTA_DOUBLE_QUEUE");
      on = e ? atoi(e) : 0;
    }
    return on;
  }
  void PreRunWait() {
    static long us = -1, mask = -1;
    if (us < 0) {
      const char *e = getenv("EVTA_PRE_RUN_US");
      us = e ? atol(e) : 0;
      e = getenv("EVTA_PRE_RUN_MASK");
      mask = e ? strtol(e, nullptr, 0) : -1;
      if (mask < 0) mask = 0x7fffffff;
    }
    if (us <= 0 || !((mask >> evta_index_) & 1)) return;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    do clock_gettime(CLOCK_MONOTONIC, &t1);
    while ((t1.tv_sec - t0.tv_sec) * 1000000L + (t1.tv_nsec - t0.tv_nsec) / 1000 < us);
  }
  int evta_index_{0};
  int sent_fd_{-1};
  volatile uint64_t *sent_map_{nullptr};
  uint64_t sent_base_{0}, sent_len_{0};
};

}

#endif
