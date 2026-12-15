#include <cassert>
#include <cstring>
#include <vector>
#include <memory>
#include <cstdlib>
#include <map>
#include <mutex>
#include <thread>
#include <map>
#include <vector>
#include <unordered_map>

#include <vta/driver.h>
#include <vta/hw_spec.h>
#include <vta/runtime.h>

#include "vta/data_buf.h"
#include "dat_queue.h"
#include "cmd_queue.h"
#include "uop_kernel.h"
#include "api.h"

//#### JO added (2026-11-01): VTABufferFree keeps the buffer in a free list by size and VTABufferAlloc of the same size
//#### takes it from there, so a bundle that allocates the same buffers in every run (activations, 23 per Resnet18 run,
//#### 2.6 ms of cma_alloc / cma_free ioctls) only calls cma_alloc in its first run. A reused buffer keeps the data of
//#### its last user (cma_alloc does not clear either). At most EVTA_BUF_POOL_MB (default 32) MB are kept, the rest is
//#### freed; EVTA_BUF_POOL_MB=0 frees at once as before. The kept buffers are released when the process exits.
//#### JO changed (2026-11-25, docs/mobilenetv2_multi4_sw.md 6): a free list per thread and size, last freed first out (was
//#### one list by size for all threads): the copies of a multi-EVTA run took each other's buffers in a different order
//#### every inference, so every replayed call found new addresses (instructions rewritten and flushed, cmd_queue.h
//#### RunReplay). A thread with no free buffer of the size takes another thread's (the first inference), else allocates.
//#### EVTA_BUF_POOL_SHARED=1: the old shared list.
static std::mutex buf_pool_mutex;
static std::map<std::pair<std::thread::id, size_t>, std::vector<vta::DataBuffer*>> buf_pool;  // free buffers
static std::unordered_map<vta::DataBuffer*, size_t> buf_size; // size of every buffer from VTABufferAlloc
static size_t buf_pool_bytes = 0;

static size_t BufPoolLimit() {
  static size_t limit = [] {
    const char* e = getenv("EVTA_BUF_POOL_MB");
    return (size_t)(e ? atoi(e) : 32) << 20;
  }();
  return limit;
}

static std::thread::id BufPoolOwner() {
  static const bool shared = getenv("EVTA_BUF_POOL_SHARED") && atoi(getenv("EVTA_BUF_POOL_SHARED")) > 0;
  return shared ? std::thread::id() : std::this_thread::get_id();
}

void* VTABufferAlloc(size_t size) {
  {
    std::lock_guard<std::mutex> lock(buf_pool_mutex);
    auto it = buf_pool.find({BufPoolOwner(), size});
    if (it == buf_pool.end() || it->second.empty())
      for (auto j = buf_pool.begin(); j != buf_pool.end(); ++j)
        if (j->first.second == size && !j->second.empty()) {
          it = j;
          break;
        }
    if (it != buf_pool.end() && !it->second.empty()) {
      vta::DataBuffer* b = it->second.back();
      it->second.pop_back();
      buf_pool_bytes -= size;
      //#### JO added (2026-12-11, EVTA_ASYNC): not while a started run still uses it (cmd_queue.h RunReplay)
      vta::CommandQueue::WaitPendingFor(b->phy_addr(), size);
      return b;
    }
  }
  vta::DataBuffer* b = vta::DataBuffer::Alloc(size);
  std::lock_guard<std::mutex> lock(buf_pool_mutex);
  buf_size[b] = size;
  return b;
}

//#### JO added (2026-11-25, docs/evta_dw_unit.md 8): called with every buffer VTABufferFree gets (VTABundle.cpp's depthwise
//#### window-weight cache drops its entry for that address; the pool can hand the address out again with other contents).
extern "C" {
void (*VTABufferFreeHook)(void *) = nullptr;
}

void VTABufferFree(void* buffer) {
  if (VTABufferFreeHook) VTABufferFreeHook(buffer);
  vta::DataBuffer* b = vta::DataBuffer::FromHandle(buffer);
  {
    std::lock_guard<std::mutex> lock(buf_pool_mutex);
    auto it = buf_size.find(b);
    if (it != buf_size.end() && buf_pool_bytes + it->second <= BufPoolLimit()) {
      buf_pool[{BufPoolOwner(), it->second}].push_back(b);
      buf_pool_bytes += it->second;
      return;
    }
    if (it != buf_size.end())
      buf_size.erase(it);
  }
  vta::CommandQueue::WaitPendingFor(0, 0);   //#### JO added (2026-12-11, EVTA_ASYNC)
  vta::DataBuffer::Free(b);
}

void VTABufferCopy(const void* from,
                   size_t from_offset,
                   void* to,
                   size_t to_offset,
                   size_t size,
                   int kind_mask) {
  vta::DataBuffer* from_buffer = nullptr;
  vta::DataBuffer* to_buffer = nullptr;
  vta::CommandQueue::WaitPendingFor(0, 0);   //#### JO added (2026-12-11, EVTA_ASYNC)

  //printf("from:%p (off:%d), to:%p (off:%d) size=%d, mask=%d\n", from,from_offset,to,to_offset,size,kind_mask);

  if (kind_mask & 2) {
    from_buffer = vta::DataBuffer::FromHandle(from);
    from = from_buffer->virt_addr();
  }
  if (kind_mask & 1) {
    to_buffer = vta::DataBuffer::FromHandle(to);
    to = to_buffer->virt_addr();
  }

  if (from_buffer) {
    // This is an FPGA to host mem transfer
    from_buffer->InvalidateCache(from_offset, size);
    from_buffer->MemCopyToHost(static_cast<char*>(to) + to_offset,
                                   static_cast<const char*>(from) + from_offset,
                                   size);
  } else if (to_buffer) {
    // This is a host to FPGA mem transfer
    to_buffer->MemCopyFromHost(static_cast<char*>(to) + to_offset,
                               static_cast<const char*>(from) + from_offset,
                               size);
    to_buffer->FlushCache(to_offset, size);
  }
}

//#### JO added (2026-11-10): a buffer handle for bytes [offset, ...) of buffer, the same memory (the EVTA reads a part of
//#### an activation in place: the DeiT query heads, matmul_evta_qk); free it with VTABufferViewFree, not VTABufferFree
void* VTABufferView(void* buffer, size_t offset) {
  return vta::DataBuffer::View(vta::DataBuffer::FromHandle(buffer), offset);
}
void VTABufferViewFree(void* view) {
  delete vta::DataBuffer::FromHandle(view);
}

void* VTABufferGetVirtAddr(const void* buffer) {
  vta::DataBuffer* from_buffer = nullptr;

  from_buffer = vta::DataBuffer::FromHandle(buffer);
  return from_buffer->virt_addr();
}

//#### JO added: explicit cache maintenance (DataBuffer skips it when kBufferCoherent)
void VTABufferFlush(void* buffer, size_t offset, size_t size) {
  vta::DataBuffer::FromHandle(buffer)->FlushCache(offset, size);
}

void VTABufferInvalidate(void* buffer, size_t offset, size_t size) {
  vta::CommandQueue::WaitPendingFor(0, 0);   //#### JO added (2026-12-11, EVTA_ASYNC): the CPU reads what a run wrote
  vta::DataBuffer::FromHandle(buffer)->InvalidateCache(offset, size);
}

VTACommandHandle VTATLSCommandHandle(uint32_t index) {
  return vta::CommandQueue::ThreadLocal(index).get();
}

void VTARuntimeShutdown(uint32_t index) {
  vta::CommandQueue::Shutdown(index);
}

void VTASetDebugMode(VTACommandHandle cmd, int debug_flag) {
  static_cast<vta::CommandQueue*>(cmd)->
      SetDebugFlag(debug_flag);
}

void* VTABufferCPUPtr(VTACommandHandle cmd, void* buffer) {
  return vta::DataBuffer::FromHandle(buffer)->virt_addr();
}

void VTAWriteBarrier(VTACommandHandle cmd,
                     void* buffer,
                     uint32_t elem_bits,
                     uint32_t start,
                     uint32_t extent) {
  static_cast<vta::CommandQueue*>(cmd)->
      WriteBarrier(buffer, elem_bits, start, extent);
}

void VTAReadBarrier(VTACommandHandle cmd,
                    void* buffer,
                    uint32_t elem_bits,
                    uint32_t start,
                    uint32_t extent) {
  static_cast<vta::CommandQueue*>(cmd)->
      ReadBarrier(buffer, elem_bits, start, extent);
}

void VTALoadBuffer2D(VTACommandHandle cmd,
                     void* src_dram_addr,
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
  static_cast<vta::CommandQueue*>(cmd)->
      LoadBuffer2D(src_dram_addr, src_elem_offset,
                   x_size, y_size, x_stride,
                   x_pad_before, y_pad_before,
                   x_pad_after, y_pad_after,
                   dst_sram_index, dst_memory_type);
}

void VTAStoreBuffer2D(VTACommandHandle cmd,
                      uint32_t src_sram_index,
                      uint32_t src_memory_type,
                      void* dst_dram_addr,
                      uint32_t dst_elem_offset,
                      uint32_t x_size,
                      uint32_t y_size,
                      uint32_t x_stride) {
  static_cast<vta::CommandQueue*>(cmd)->
      StoreBuffer2D(src_sram_index, src_memory_type,
                    dst_dram_addr, dst_elem_offset,
                    x_size, y_size, x_stride);
}

void VTAUopPush(VTACommandHandle cmd,
                uint32_t mode,
                uint32_t reset_out,
                uint32_t dst_index,
                uint32_t src_index,
                uint32_t wgt_index,
                uint32_t opcode,
                uint32_t use_imm,
                int32_t imm_val) {
    //printf("VTAuoppush");
  static_cast<vta::CommandQueue*>(cmd)->record_kernel()
      ->Push(mode, reset_out, dst_index, src_index,
             wgt_index, opcode, use_imm, imm_val);
}

//#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): a paired 32 x 16 GEMM step (bitstreams "_k2")
void VTAUopPushK2(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index) {
  static_cast<vta::CommandQueue*>(cmd)->record_kernel()->PushK2(dst_index, src_index, wgt_index, wgt2_index);
}

//#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9): an output-pair 32 x 32 GEMM step (bitstreams "_o2"), with the input pair when kp
//#### JO added (2026-12-08, docs/evta_gemm_2clk.md §10.10): the bundle clipped this whole wgt buffer (a constant): its LOADs skip
//#### the per-region scan (cmd_queue.h LoadBuffer2D)
void VTAMarkWgtClipped(const void *buf) {
  vta::CommandQueue::WgtClippedBufs().insert(buf);
}

void VTAUopPushO2(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, uint32_t kp) {
  static_cast<vta::CommandQueue*>(cmd)->record_kernel()->PushO2(dst_index, src_index, wgt_index, wgt2_index, kp != 0);
}

//#### JO added (2026-12-09, docs/evta_gemm_32x32.md §6): a depthwise window step of two channel blocks (bitstreams "_o2" + "_dw")
void VTAUopPushDwO2(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, uint32_t emit) {
  static_cast<vta::CommandQueue*>(cmd)->record_kernel()->PushDwO2(dst_index, src_index, wgt_index, wgt2_index, emit != 0);
}

//#### JO added (2026-12-09, docs/evta_gemm_32x32.md §7): a reset / bias reset step of both acc halves (bitstreams "_o2")
void VTAUopPushResetO2(VTACommandHandle cmd, uint32_t reset_out, uint32_t dst_index, uint32_t src_index) {
  static_cast<vta::CommandQueue*>(cmd)->record_kernel()->PushResetO2(reset_out, dst_index, src_index);
}

//#### JO added (2026-11-24, docs/evta_dw_unit.md): a depthwise window step (bitstreams "_dw")
void VTAUopPushDw(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t emit) {
  static_cast<vta::CommandQueue*>(cmd)->record_kernel()->PushDw(dst_index, src_index, wgt_index, emit != 0);
}

void VTAUopLoopBegin(VTACommandHandle cmd,
                     uint32_t extent,
                     uint32_t dst_factor,
                     uint32_t src_factor,
                     uint32_t wgt_factor) {
                       //printf("VTAuopLoopB");
  static_cast<vta::CommandQueue*>(cmd)->record_kernel()
      ->PushLoopBegin(extent, dst_factor, src_factor, wgt_factor);
}

void VTAUopLoopEnd(VTACommandHandle cmd) {
  //printf("VTAuopLoopE");
  static_cast<vta::CommandQueue*>(cmd)->record_kernel()
      ->PushLoopEnd();
}

int VTAPushGEMMOp(VTACommandHandle cmd,
                  void** uop_handle,
                   int (*finit)(void*,VTACommandHandle),
                  void* signature,
                  int nbytes,
                  bool from_outmem) {
	//printf("VTAPushGEMMOp %p, %p, %p, %d\n",uop_handle, finit, signature, nbytes);

  static_cast<vta::CommandQueue*>(cmd)->
      PushGEMMOp(uop_handle, finit, signature, nbytes, from_outmem);
  return 0;
}

int VTAPushXPGEMMOp(VTACommandHandle cmd,
                  void** uop_handle,
                   int (*finit)(void*,VTACommandHandle),
                  void* signature,
                  int nbytes,
                  bool from_outmem) {

  static_cast<vta::CommandQueue*>(cmd)->
      PushXPGEMMOp(uop_handle, finit, signature, nbytes, from_outmem);
  return 0;
}

int VTAPushALUOp(VTACommandHandle cmd,
                 void** uop_handle,
                 int (*finit)(void*,VTACommandHandle),
                 void* signature,
                 int nbytes) {
  static_cast<vta::CommandQueue*>(cmd)->
      PushALUUop(uop_handle, finit, signature, nbytes);
  return 0;
}

int VTADepPush(VTACommandHandle cmd, int from_qid, int to_qid) {
  static_cast<vta::CommandQueue*>(cmd)->
      DepPush(from_qid, to_qid);
  return 0;
}

int VTADepPop(VTACommandHandle cmd, int from_qid, int to_qid) {
  static_cast<vta::CommandQueue*>(cmd)->
      DepPop(from_qid, to_qid);
  return 0;
}

//#### JO added (2026-11-04, requantize)
void VTARequant(VTACommandHandle cmd, int en, int round, int shift, int lo, int hi) {
  static_cast<vta::CommandQueue*>(cmd)->SetRequant(en, round, shift, lo, hi);
}

//#### JO added (2026-12-10, "_rqa")
void VTARequantAcc(VTACommandHandle cmd, int en) { static_cast<vta::CommandQueue*>(cmd)->SetRequantAcc(en); }
//#### JO added (2026-12-12, "_opg")
void VTASetOutPage(VTACommandHandle cmd, int page) { static_cast<vta::CommandQueue*>(cmd)->SetOutPage(page); }
//#### JO added (2026-12-15, EVTA_RUN_TAIL)
int VTATailOn(VTACommandHandle cmd) { return vta::CommandQueue::TailOn(); }
uint32_t VTATailTake(VTACommandHandle cmd, uint64_t *info, int *from_prev) {
  return static_cast<vta::CommandQueue*>(cmd)->TailTake(info, from_prev);
}
void VTATailSet(VTACommandHandle cmd, uint32_t n, uint64_t info) { static_cast<vta::CommandQueue*>(cmd)->TailSet(n, info); }
//#### JO added (2026-12-12, "_bf")
void VTASetBiasAdd(VTACommandHandle cmd, int en, uint32_t base) { static_cast<vta::CommandQueue*>(cmd)->SetBiasAdd(en, base); }
//#### JO added (2026-12-11, "_sr")
//#### JO added (2026-12-13, "_sp")
void VTASetStorePool(VTACommandHandle cmd, uint32_t cfg) { static_cast<vta::CommandQueue*>(cmd)->SetStorePool(cfg); }
void VTASetStoreResidual(VTACommandHandle cmd, void *out, void *res, uint64_t cfg) {
  static_cast<vta::CommandQueue*>(cmd)->SetStoreResidual(out, res, cfg);
}

//#### JO added (2026-11-11, ALU extension)
void VTAAluLut(VTACommandHandle cmd, int en) { static_cast<vta::CommandQueue*>(cmd)->SetAluLut(en); }

void VTASynchronize(VTACommandHandle cmd, uint32_t wait_cycles) {
  static_cast<vta::CommandQueue*>(cmd)->
      Synchronize(wait_cycles);
}

int VTASynchronize_CNU(VTACommandHandle cmd, uint32_t wait_cycles,
                 char* rec_cache, int buf_size, int num_cache, int record) {
  return static_cast<vta::CommandQueue*>(cmd)->
      Synchronize_CNU(wait_cycles, rec_cache, buf_size, num_cache, record);
}

void VTAUopBufferReset(VTACommandHandle cmdH) {
  static_cast<vta::CommandQueue*>(cmdH)->ResetUopQueue();
}

//#### JO added (2026-11-02): record / replay of an EVTA call (cmd_queue.h ReplayBegin)
int VTAReplayBegin(VTACommandHandle cmdH, const void* key, int key_bytes, void* const* bufs, int nbufs) {
  return static_cast<vta::CommandQueue*>(cmdH)->ReplayBegin(key, key_bytes, bufs, nbufs);
}

void VTAReplayEnd(VTACommandHandle cmdH, int ok) {
  static_cast<vta::CommandQueue*>(cmdH)->ReplayEnd(ok != 0);
}

//#### JO added (2026-11-25): EVTA_CALL_TIME (cmd_queue.h CallTimes): the vtalib conv entry was reached now
void VTACallTimeMark() {
  if (vta::CallTimeOn()) vta::CallTimesTL().mark = vta::CallTimeNow();
}

//#### JO added (2026-11-05): CPU work while a replayed call runs (cmd_queue.h SetSegmentHook)
void VTASetSegmentTag(VTACommandHandle cmdH, int tag) {
  static_cast<vta::CommandQueue*>(cmdH)->SetSegmentTag(tag);
}

void VTASetSegmentHook(VTACommandHandle cmdH, void (*hook)(void *ctx, int tag), void *ctx) {
  static_cast<vta::CommandQueue*>(cmdH)->SetSegmentHook(hook, ctx);
}
//#### JO added (2026-12-15, EVTA_INPUT_PRE): 1 = set (chained runs: the hook is called at the next wait for them)
int VTASetPreWaitHook(VTACommandHandle cmdH, void (*hook)(void *ctx), void *ctx) {
  return static_cast<vta::CommandQueue*>(cmdH)->SetPreWaitHook(hook, ctx);
}
